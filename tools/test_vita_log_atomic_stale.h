// Additional native-header stale-report failure proof. Included by main harness.
static void stale_report_failure() {
    Writer w; Buffer b; b.hold_write(); std::ostream out(&b); Gate gate;
    log_hook = [&](const char* event, void*, size_t) {
        if (std::strcmp(event, "worker_write_result") == 0) gate.stop_once();
    };
    begin(w, out, "failing-disk"); b.await_write();
    // Prime a coherent healthy report, then suspend its mutex owner. Actual I/O
    // failure must become visible through atomic fatal before report publication.
    CHECK(w.snapshot().errors == 0);
    std::promise<void> held, release; auto ready = held.get_future(); auto permission = release.get_future();
    auto mutex = k::queue_mutex();
    std::thread holder([&]{mutex->value.lock(); held.set_value(); permission.wait(); mutex->value.unlock();});
    ready.wait(); b.fail_write(); b.release_write(); gate.await();
    k::track_locks = true; k::lock_timeouts.clear();
    const auto stale = w.snapshot(); CHECK(stale.writes == 0); //Explicitly CACHED worker report.
    CHECK(stale.errors >= 1); CHECK(stale.last_error == -1); CHECK(std::string(stale.status) == "failed");
    CHECK(!w.request_flush()); CHECK(!w.drain()); CHECK(!w.enqueue("lost-key", 8, true));
    const auto latest = w.snapshot(); CHECK(latest.keydrops == 1); CHECK(latest.contention == 0);
    CHECK(k::lock_timeouts.empty()); k::track_locks = false;
    release.set_value(); holder.join(); gate.open(); CHECK(!w.shutdown());
    const auto final = w.snapshot(); CHECK(final.write_errors == 1); CHECK(final.writes == 1);
    CHECK(final.flush_ack == 0); CHECK(k::live() == 4); k::clear_retained(); log_hook = {};
}
