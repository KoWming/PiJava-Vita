// Included after the common Buffer/put helpers in test_vita_log.py's C++ test.
// Every scheduling test uses native-thread barriers; never sleep/retry-until-pass.
struct Gate {
    std::promise<void> arrived, released;
    std::future<void> arrival = arrived.get_future(), release = released.get_future();
    std::atomic<bool> once{false};
    void stop_once() { if (!once.exchange(true)) { arrived.set_value(); release.wait(); } }
    void await() { CHECK(arrival.wait_for(std::chrono::seconds(3)) == std::future_status::ready); }
    void open() { released.set_value(); }
};
static std::shared_ptr<k::Thread> native_worker() {
    std::lock_guard<std::mutex> lock(k::registry); CHECK(k::threads.size() == 1); return k::threads.begin()->second;
}
static void await_exit(const std::shared_ptr<k::Thread>& worker) {
    std::unique_lock<std::mutex> lock(worker->mutex);
    CHECK(worker->cv.wait_for(lock, std::chrono::seconds(3), [&]{return worker->finished;}));
}
static void contention() {
    Writer w; Buffer b; b.hold_write(); std::ostream out(&b); begin(w, out, "held"); b.await_write();
    std::promise<void> held, release; auto ready = held.get_future(); auto permission = release.get_future();
    auto mutex = k::queue_mutex();
    std::thread holder([&]{mutex->value.lock(); held.set_value(); permission.wait(); mutex->value.unlock();});
    ready.wait(); const auto start = std::chrono::steady_clock::now();
    k::track_locks = true; k::lock_timeouts.clear();
    // A permanently suspended report-mutex owner no longer loses key OR HF.
    put(w, "key-on-contention", true); put(w, "hf-on-contention"); CHECK(w.request_flush());
    const auto during = w.snapshot(); CHECK(during.records == 3); CHECK(during.bytes == 40);
    CHECK(k::lock_timeouts.empty()); CHECK(during.drops == 0); CHECK(during.keydrops == 0);
    CHECK(during.contention == 0); CHECK(during.errors == 0);
    k::track_locks = false;
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::milliseconds(100));
    release.set_value(); holder.join(); b.release_write(); CHECK(w.shutdown());
    CHECK(b.output() == "held\nkey-on-contention\nhf-on-contention\n");
}
static void transient_contention() { contention(); } //Stronger no-lock recovery regression.
static void producer_budget() {
    // Replaces obsolete1000us wait-bound test: enqueue makes ZERO timed locks,
    // including slow clock/syscall paths. No timeout resetting or zero waits.
    Writer w; Buffer b; std::ostream out(&b); k::pause_launch(true); CHECK(w.start(out));
    k::clock_override = 1000000; k::clock_step = 100000;
    k::track_locks = true; k::lock_timeouts.clear(); put(w, "budget", true); CHECK(w.request_flush());
    CHECK(k::lock_timeouts.empty()); k::track_locks = false; k::clock_override = -1; k::clock_step = 0;
    const auto s = w.snapshot(); CHECK(s.errors == 0); CHECK(s.contention == 0); CHECK(s.keydrops == 0);
    k::pause_launch(false); CHECK(w.shutdown()); CHECK(b.output() == "budget\n");
}
static void producer_failure() {
    // Native report-lock errors remain fatal/retained, but there is no producer
    // lock error anymore. Snapshot owns the native TryLock failure surface.
    Writer w; Buffer b; std::ostream out(&b); k::pause_launch(true); CHECK(w.start(out));
    k::inject("try_lock"); auto s = w.snapshot(); CHECK(s.errors > 0); CHECK(s.last_error == -77);
    CHECK(!w.enqueue("native-error", 12, true)); s = w.snapshot();
    CHECK(s.contention == 0); CHECK(s.keydrops == 1); CHECK(std::string(s.status) == "failed");
    k::pause_launch(false); CHECK(!w.shutdown()); CHECK(k::live() == 4); k::clear_retained();
}
static void producer_fatal_recheck() {
    Writer w; Buffer b; b.hold_write(); std::ostream out(&b); begin(w, out, "failing"); b.await_write();
    auto worker = native_worker();
    log_hook = [&](const char* event, void*, size_t) {
        if (std::strcmp(event, "producer_before_publish") == 0) {
            b.fail_write(); b.release_write(); await_exit(worker);
        }
    };
    CHECK(!w.enqueue("must-not-accept-after-fatal", 27, true));
    auto s = w.snapshot(); CHECK(s.enqueued == 1); CHECK(s.written == 0); CHECK(s.keydrops == 1);
    CHECK(s.records == 0); CHECK(s.bytes == 0); CHECK(s.contention == 0); CHECK(s.write_errors == 1);
    CHECK(!w.shutdown()); k::clear_retained(); log_hook = {};
}
static void epoch() {
    Writer w; Buffer b; std::ostream out(&b); Gate gate;
    log_hook = [&](const char* event, void*, size_t index) {
        if (std::strcmp(event, "worker_scan") == 0 && index == 0) gate.stop_once();
    };
    CHECK(w.start(out)); gate.await(); //Worker captured ceiling0 and passed slot0.
    put(w, "ticket99", true); put(w, "ticket100", true); gate.open();
    CHECK(w.shutdown()); CHECK(b.output() == "ticket99\nticket100\n"); log_hook = {};
}
static void aba() {
    Writer w; Buffer b; std::ostream out(&b); Gate gate;
    log_hook = [&](const char* event, void*, size_t) {
        if (std::strcmp(event, "worker_candidate") == 0) gate.stop_once();
    };
    k::pause_launch(true); CHECK(w.start(out)); put(w, "old-hf"); k::pause_launch(false); gate.await();
    std::string expected;
    for (size_t i = 1; i < Writer::RecordCap; ++i) {
        std::string line = "hf" + std::to_string(i); put(w, line); expected += line + "\n";
    }
    put(w, "replacement-key", true); //Evicts selected old-hf and reuses SAME slot.
    gate.open(); CHECK(w.shutdown()); CHECK(b.output() == expected + "replacement-key\n");
    const auto s = w.snapshot(); CHECK(s.drops == 1); CHECK(s.keydrops == 0); CHECK(s.written == Writer::RecordCap);
    log_hook = {};
}
static void claim_validation() {
    Writer w; Buffer b; std::ostream out(&b); std::atomic<bool> once{false};
    log_hook = [&](const char* event, void* pointer, size_t) {
        if (std::strcmp(event, "worker_claimed") == 0 && !once.exchange(true))
            static_cast<std::atomic<uint32_t>*>(pointer)->fetch_add(8); //Injected invalid native descriptor, NOT a legal interleaving.
    };
    k::pause_launch(true); CHECK(w.start(out)); put(w, "never-write-corrupted-claim", true); k::pause_launch(false);
    CHECK(!w.shutdown()); CHECK(b.output().empty()); CHECK(w.snapshot().last_error == Writer::ArbitrationError);
    k::clear_retained(); log_hook = {};
}
static void reserved() {
    Writer w; Buffer b; std::ostream out(&b); unsigned reservations = 0;
    log_hook = [&](const char* event, void* pointer, size_t) {
        if (std::strcmp(event, "producer_reserved") == 0) {
            ++reservations; const auto& credits = *static_cast<Writer::Snapshot*>(pointer);
            CHECK(credits.records == reservations); CHECK(credits.bytes == reservations * 8192);
            CHECK(credits.bytes <= Writer::ByteCap); CHECK(credits.records <= Writer::RecordCap);
        }
    };
    k::pause_launch(true); CHECK(w.start(out)); const std::string large(8191, 'r');
    for (size_t i = 0; i < Writer::ByteCap / Writer::LineBytes; ++i) put(w, large);
    CHECK(reservations == 32); k::pause_launch(false); CHECK(w.shutdown()); log_hook = {};
}
static void done_reuse() {
    Writer w; Buffer b; std::ostream out(&b); Gate gate;
    log_hook = [&](const char* event, void*, size_t) {
        if (std::strcmp(event, "worker_done") == 0) gate.stop_once();
    };
    k::pause_launch(true); CHECK(w.start(out)); put(w, "complete-before-reuse"); k::pause_launch(false); gate.await();
    const auto done = w.snapshot(); CHECK(done.records == 0); CHECK(done.bytes == 0); CHECK(done.written == 1);
    put(w, "reused-after-acquire"); gate.open(); CHECK(w.shutdown());
    CHECK(b.output() == "complete-before-reuse\nreused-after-acquire\n"); log_hook = {};
}
static void owner_and_reentry() {
    Writer w; Buffer b; std::ostream out(&b); k::pause_launch(true); CHECK(w.start(out));
    auto foreign = std::async(std::launch::async, [&] {
        CHECK(!w.enqueue("wrong-owner", 11, true)); CHECK(!w.request_flush()); CHECK(!w.drain());
        CHECK(!w.shutdown()); CHECK(!w.start(out)); CHECK(w.snapshot().last_error == Writer::OwnerError);
    }); foreign.get();
    auto s = w.snapshot(); CHECK(s.last_error == Writer::OwnerError); CHECK(s.keydrops == 1); CHECK(s.errors >= 1);
    bool nested = false;
    log_hook = [&](const char* event, void*, size_t) {
        if (std::strcmp(event, "enqueue_enter") == 0 && !nested) {
            nested = true; CHECK(!w.enqueue("nested-key", 10, true)); CHECK(!w.request_flush());
            CHECK(!w.drain()); CHECK(!w.shutdown()); CHECK(!w.start(out));
            CHECK(w.snapshot().last_error == Writer::ReentryError);
        }
    };
    put(w, "owner-survives", true); s = w.snapshot();
    CHECK(s.last_error == Writer::ReentryError); CHECK(s.errors >= 2); CHECK(s.drops == 2); CHECK(s.keydrops == 2);
    CHECK(s.contention == 0); k::pause_launch(false); CHECK(w.shutdown());
    CHECK(b.output() == "owner-survives\n"); log_hook = {};
}
static void limits(bool request) {
    Writer w; Buffer b; std::ostream out(&b);
    log_hook = [&](const char* event, void* pointer, size_t) {
        if (std::strcmp(event, request ? "start_request" : "start_ticket") == 0)
            *static_cast<uint32_t*>(pointer) = request ? UINT32_MAX : Writer::TicketLimit;
    };
    k::pause_launch(true); CHECK(w.start(out));
    if (request) CHECK(!w.request_flush()); else CHECK(!w.enqueue("no-wrap", 7, true));
    const auto s = w.snapshot(); CHECK(s.errors > 0); CHECK(s.last_error == (request ? Writer::RequestError : Writer::TicketError));
    CHECK(s.oversized == 0); CHECK(s.contention == 0); CHECK(s.enqueued == 0); CHECK(s.records == 0);
    CHECK(s.keydrops == unsigned(!request)); k::pause_launch(false); CHECK(!w.shutdown());
    CHECK(k::live() == 4); CHECK(!w.start(out)); CHECK(b.output().empty()); k::clear_retained(); log_hook = {};
}
static void request_ordering() {
    Writer w; Buffer b; std::ostream out(&b); unsigned checks = 0;
    log_hook = [&](const char* event, void* pointer, size_t generation) {
        if (std::strcmp(event, "request_target") == 0) {
            ++checks; CHECK(static_cast<std::atomic<uint32_t>*>(pointer)->load() < generation);
        }
    };
    k::pause_launch(true); CHECK(w.start(out)); put(w, "request-before-write", true);
    CHECK(w.request_flush()); k::pause_launch(false); CHECK(w.drain()); CHECK(checks == 2);
    CHECK(w.snapshot().flush_ack == 2); CHECK(w.shutdown()); log_hook = {};
}
static void controlled_family_burst() {
    // Retained UI/ASQX/Snake losses were under14records/<5KiB, not capacity.
    // The historical discarded KEY payload is UNKNOWN. These are explicitly
    // synthetic known records, not invented reconstruction of those bytes.
    Writer w; Buffer b; b.hold_write(); std::ostream out(&b); begin(w, out, "held"); b.await_write();
    std::promise<void> held, release; auto ready = held.get_future(); auto permission = release.get_future();
    auto mutex = k::queue_mutex();
    std::thread holder([&]{mutex->value.lock(); held.set_value(); permission.wait(); mutex->value.unlock();}); ready.wait();
    const std::vector<std::pair<std::string,bool>> burst = {
        {"VITAPRESENT controlled",false}, {"AUDIOSTAT controlled",false}, {"STAT controlled",false},
        {"STRINGHASH controlled",false}, {"LOADINGSTATS controlled",true}, {"LOGCOST controlled",true},
        {"LOAD controlled-known-key",true}, {"VITAPERF controlled-known-identity",true}};
    std::string expected = "held\n";
    for (const auto& record : burst) { put(w, record.first, record.second); expected += record.first + "\n"; }
    CHECK(w.request_flush()); auto s = w.snapshot(); CHECK(s.drops == 0); CHECK(s.keydrops == 0);
    CHECK(s.contention == 0); CHECK(s.errors == 0); CHECK(s.max_records <= 14); CHECK(s.max_bytes < 5000);
    release.set_value(); holder.join(); b.release_write(); CHECK(w.shutdown()); CHECK(b.output() == expected);
}
