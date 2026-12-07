#ifndef J2ME_VITA_LOG_H
#define J2ME_VITA_LOG_H
// Native Vita log transport. Public calls belong to the captured VM thread.
// Worker owns only captured State/buffers/stream, never VM/context accessors.
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/error.h>
#include <atomic>
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <new>
#include <ostream>

namespace j2me_vita_log {
class Writer {
public:
    static constexpr size_t RecordCap = 256, ByteCap = 256 * 1024, LineBytes = 8192;
    static constexpr SceUInt LifecycleTimeoutUs = 2000000;
    // Existing schema1 errors/last_error report these transport contract faults.
    // Owner/reentry reject only that call; ticket/request/arbitration exhaustion
    // fails closed and retains State/stream. None is fabricated contention.
    enum Error { OwnerError = -20, ReentryError = -21, TicketError = -22,
                 RequestError = -23, ArbitrationError = -24 };
    static constexpr uint32_t TicketLimit = 0x1fffffffU; //29-bit tag, NEVER wraps.
    struct Snapshot {
        uint64_t enqueued = 0, written = 0, written_bytes = 0;
        uint64_t drops = 0, keydrops = 0, oversized = 0, contention = 0;
        uint64_t bytes = 0, max_bytes = 0, records = 0, max_records = 0;
        uint64_t write_us = 0, write_max_us = 0, flush_us = 0, flush_max_us = 0;
        uint64_t writes = 0, flushes = 0, errors = 0, write_errors = 0, flush_errors = 0;
        uint64_t flush_request = 0, flush_ack = 0;
        int last_error = 0;
        bool native_enabled = false;
        const char* status = "stopped";
    };
private:
    static_assert(ATOMIC_INT_LOCK_FREE == 2 && sizeof(uint32_t) == 4 &&
                  std::atomic<uint32_t>::is_always_lock_free,
                  "Vita log descriptors require native lock-free32 atomics");
    enum Phase : uint32_t { Free = 0, Reserved = 1, Ready = 2, Writing = 3, Done = 4 };
    static uint32_t word(uint32_t ticket, Phase phase) { return (ticket << 3) | phase; }
    static uint32_t ticket(uint32_t value) { return value >> 3; }
    static Phase phase(uint32_t value) { return Phase(value & 7); }
    struct Slot {
        std::atomic<uint32_t> control{Free}; //Atomic ticket AND state: no plain-data ABA race.
        char data[LineBytes];
        size_t size = 0;
        bool key = false;
    };
    struct State {
        Slot slots[RecordCap];
        std::ostream* stream = nullptr;
        std::atomic<uint64_t>* compatibility_bytes = nullptr;
        SceUID mutex = -1, wake = -1, done = -1, thread = -1;
        bool started = false;
        std::atomic<bool> stop{false};
        std::atomic<int> fatal{0};
        // Report-only mutex: ENQUEUE/REQUEST/DRAIN NEVER acquire it. Worker
        // publishes timings/errors here, no I/O while held; VM snapshot TryLocks.
        Snapshot report{};
        Snapshot producer{}; //VM-only admission credits, includes DONE until reaped.
        uint32_t next_ticket = 0, next_request = 0;
        std::atomic<uint32_t> published{0}, target{0}, requested{0}, acknowledged{0};
    };
    State* state_ = nullptr;
    Snapshot previous_{}, cached_{}; //cached_ contains worker report only.
    uint64_t vm_drops_ = 0, vm_keydrops_ = 0, vm_oversized_ = 0, vm_errors_ = 0;
    int vm_error_ = 0;
    const char* status_ = "stopped";
    std::atomic<int> owner_{0}, entered_{0}, misuse_{0};
    std::atomic<unsigned> refused_{0}, refused_keys_{0}, refused_errors_{0};

    static void hook(const char* event, void* argument, size_t index = 0) {
#ifdef J2ME_VITA_LOG_TEST_HOOK
        J2ME_VITA_LOG_TEST_HOOK(event, argument, index);
#else
        (void)event; (void)argument; (void)index;
#endif
    }
    static uint64_t now() { return uint64_t(sceKernelGetSystemTimeWide()); }
    static uint64_t elapsed(uint64_t begin) { const uint64_t end = now(); return end >= begin ? end - begin : 0; }
    static void timing(uint64_t us, uint64_t& total, uint64_t& maximum) {
        total += us; if (us > maximum) maximum = us;
    }
    void error(int rc) { ++vm_errors_; vm_error_ = rc < 0 ? rc : -1; }
    void drop(bool key, bool oversized = false) {
        ++vm_drops_; if (key) ++vm_keydrops_; if (oversized) ++vm_oversized_;
    }
    class Entry {
        Writer& writer_; bool ok_ = false;
    public:
        Entry(Writer& writer, bool bind = false) : writer_(writer) {
            const int actual = sceKernelGetThreadId();
            int owner = writer.owner_.load(std::memory_order_acquire);
            if (!owner && bind) {
                (void)writer.owner_.compare_exchange_strong(owner, actual, std::memory_order_acq_rel);
                owner = writer.owner_.load(std::memory_order_acquire);
            }
            int zero = 0;
            if (owner && owner != actual) writer.misuse_.store(OwnerError, std::memory_order_release);
            else if (!writer.entered_.compare_exchange_strong(zero, 1, std::memory_order_acquire))
                writer.misuse_.store(ReentryError, std::memory_order_release);
            else {
                ok_ = true;
                const int misuse = writer.misuse_.exchange(0, std::memory_order_acq_rel);
                writer.vm_errors_ += writer.refused_errors_.exchange(0, std::memory_order_acq_rel);
                if (misuse) writer.vm_error_ = misuse;
                writer.vm_drops_ += writer.refused_.exchange(0, std::memory_order_acq_rel);
                writer.vm_keydrops_ += writer.refused_keys_.exchange(0, std::memory_order_acq_rel);
            }
            if (!ok_) writer.refused_errors_.fetch_add(1, std::memory_order_relaxed);
        }
        ~Entry() { if (ok_) writer_.entered_.store(0, std::memory_order_release); }
        explicit operator bool() const { return ok_; }
    };
    static bool signal(SceUID sema) {
        const int rc = sceKernelSignalSema(sema, 1);
        return rc >= 0 || rc == int(SCE_KERNEL_ERROR_SEMA_OVF);
    }
    static void fatal(State& s, int rc) {
        int zero = 0;
        s.fatal.compare_exchange_strong(zero, rc < 0 ? rc : -1, std::memory_order_release);
        (void)signal(s.done);
    }
    static bool worker_lock(State& s) {
        SceUInt timeout = 200000;
        const int rc = sceKernelLockMutex(s.mutex, 1, &timeout);
        if (rc >= 0) return true;
        fatal(s, rc); return false;
    }
    static bool unlock(State& s) {
        const int rc = sceKernelUnlockMutex(s.mutex, 1);
        if (rc >= 0) return true;
        fatal(s, rc); return false;
    }
    bool try_report() {
        const int rc = sceKernelTryLockMutex(state_->mutex, 1);
        if (rc >= 0) return true;
        if (rc != int(SCE_KERNEL_ERROR_MUTEX_FAILED_TO_OWN)) { error(rc); fatal(*state_, rc); }
        return false;
    }
    bool wake() {
        if (signal(state_->wake)) return true;
        error(-2); fatal(*state_, -2); return false;
    }
    static void release_credit(State& s, Slot& slot) {
        s.producer.bytes -= slot.size + 1; --s.producer.records;
        slot.control.store(Free, std::memory_order_release);
    }
    static void reap(State& s) {
        for (Slot& slot : s.slots)
            if (phase(slot.control.load(std::memory_order_acquire)) == Done) release_credit(s, slot);
    }
    struct Candidate { size_t index = RecordCap; uint32_t control = 0; };
    static Candidate oldest(State& s, uint32_t ceiling) {
        Candidate candidate;
        for (size_t i = 0; i < RecordCap; ++i) {
            const uint32_t control = s.slots[i].control.load(std::memory_order_acquire);
            hook("worker_scan", &s.slots[i].control, i);
            // Ceiling is the publication epoch. A new publication in an already
            // scanned slot cannot belong to this round (the99/100 scan race).
            if (phase(control) == Ready && ticket(control) <= ceiling &&
                (candidate.index == RecordCap || ticket(control) < ticket(candidate.control)))
                candidate = {i, control};
        }
        return candidate;
    }
    static int worker(SceSize size, void* argument) {
        if (size != sizeof(State*) || !argument) return -1;
        State* pointer = nullptr; std::memcpy(&pointer, argument, sizeof(pointer));
        State& s = *pointer;
        bool dirty = false;
        size_t since_flush = 0;
        uint64_t last_flush = now();
        for (;;) {
            if (s.fatal.load(std::memory_order_acquire)) return -1;
            const bool stopping = s.stop.load(std::memory_order_acquire);
            // target BEFORE generation on publisher; generation BEFORE target
            // here: older generation/newer target is conservative, never reverse.
            const uint32_t generation = s.requested.load(std::memory_order_acquire);
            const uint32_t target = s.target.load(std::memory_order_acquire);
            const uint32_t ceiling = s.published.load(std::memory_order_acquire);
            bool progressed = false;
            for (size_t attempt = 0; attempt < RecordCap; ++attempt) {
                const Candidate candidate = oldest(s, ceiling);
                const bool empty = candidate.index == RecordCap;
                const bool request_ready = generation > s.acknowledged.load(std::memory_order_relaxed) &&
                    (empty || ticket(candidate.control) > target);
                const bool final_flush = stopping && empty;
                const bool do_flush = request_ready || final_flush ||
                    (dirty && (since_flush >= 32 || elapsed(last_flush) >= 1000000));
                // Capture generation BEFORE actual flush. Concurrent requests do
                // not inherit earlier I/O; acknowledgment requires success.
                const uint32_t acknowledgement = request_ready ? generation : 0;
                if (do_flush) {
                    const uint64_t begin = now(); s.stream->flush();
                    const uint64_t us = elapsed(begin); const bool ok = bool(*s.stream);
                    if (!ok) fatal(s, -1); //Fresh failure visible even if report publication is delayed.
                    hook("worker_flush_result", &s.fatal);
                    if (!worker_lock(s)) return -1;
                    ++s.report.flushes; timing(us, s.report.flush_us, s.report.flush_max_us);
                    if (!ok) { ++s.report.errors; ++s.report.flush_errors; s.report.last_error = -1; }
                    if (!unlock(s)) return -1;
                    if (!ok) { fatal(s, -1); return -1; }
                    if (acknowledgement) s.acknowledged.store(acknowledgement, std::memory_order_release);
                    if (!signal(s.done)) { fatal(s, -2); return -1; }
                    dirty = false; since_flush = 0; last_flush = now();
                    if (final_flush) return 0;
                    progressed = true; break;
                }
                if (empty) {
                    SceUInt timeout = 200000;
                    const int rc = sceKernelWaitSema(s.wake, 1, &timeout);
                    if (rc < 0 && rc != int(SCE_KERNEL_ERROR_WAIT_TIMEOUT)) { fatal(s, rc); return -1; }
                    progressed = true; break;
                }
                Slot& slot = s.slots[candidate.index];
                uint32_t expected = candidate.control;
                hook("worker_candidate", &slot.control, candidate.index);
                if (!slot.control.compare_exchange_strong(expected, word(ticket(candidate.control), Writing),
                        std::memory_order_acq_rel)) continue; //Exact tagged CAS defeats READY/evict/READY ABA.
                hook("worker_claimed", &slot.control, candidate.index);
                // All preclaim metadata came from atomic control. Validate again
                // AFTER claim before touching payload, never a plain-data seqlock.
                if (slot.control.load(std::memory_order_acquire) != word(ticket(candidate.control), Writing)) {
                    fatal(s, ArbitrationError); return -1;
                }
                if (s.fatal.load(std::memory_order_acquire)) return -1;
                const uint64_t begin = now();
                s.stream->write(slot.data, std::streamsize(slot.size)); s.stream->put('\n');
                const bool ok = bool(*s.stream); const uint64_t us = elapsed(begin);
                if (!ok) fatal(s, -1); //Do not hide I/O failure behind the report mutex.
                hook("worker_write_result", &s.fatal);
                if (!worker_lock(s)) return -1;
                ++s.report.writes; timing(us, s.report.write_us, s.report.write_max_us);
                if (ok) {
                    ++s.report.written; s.report.written_bytes += slot.size + 1;
                    if (s.compatibility_bytes) s.compatibility_bytes->fetch_add(slot.size + 1, std::memory_order_relaxed);
                } else { ++s.report.errors; ++s.report.write_errors; s.report.last_error = -1; }
                if (!unlock(s)) return -1;
                // DONE still owns its credits until the VM acquire-reaps it.
                slot.control.store(word(ticket(candidate.control), Done), std::memory_order_release);
                hook("worker_done", &slot.control, candidate.index);
                if (!ok) { fatal(s, -1); return -1; }
                dirty = true; ++since_flush; progressed = true; break;
            }
            if (!progressed) {
                // A fixed ceiling limits cancellation retries to64. New traffic
                // cannot cause endless epoch validation; yield after a lost round.
                const int rc = sceKernelDelayThread(50);
                if (rc < 0) { fatal(s, rc); return -1; }
            }
        }
    }
    bool publish_request() {
        State& s = *state_;
        if (s.next_request == UINT32_MAX) { error(RequestError); fatal(s, RequestError); return false; }
        s.target.store(s.next_ticket, std::memory_order_release);
        hook("request_target", &s.requested, size_t(s.next_request) + 1);
        s.requested.store(++s.next_request, std::memory_order_release);
        return wake();
    }
    bool cleanup_unstarted() {
        State& s = *state_;
        if (s.thread >= 0) { const int rc = sceKernelDeleteThread(s.thread); if (rc < 0) { error(rc); return false; } s.thread = -1; }
        if (s.done >= 0) { const int rc = sceKernelDeleteSema(s.done); if (rc < 0) { error(rc); return false; } s.done = -1; }
        if (s.wake >= 0) { const int rc = sceKernelDeleteSema(s.wake); if (rc < 0) { error(rc); return false; } s.wake = -1; }
        if (s.mutex >= 0) { const int rc = sceKernelDeleteMutex(s.mutex); if (rc < 0) { error(rc); return false; } s.mutex = -1; }
        delete state_; state_ = nullptr; return true;
    }
    Snapshot current(bool joined = false) {
        if (!state_) return Snapshot{};
        State& s = *state_;
        reap(s);
        if (joined) cached_ = s.report;
        else if (s.mutex >= 0 && try_report()) { cached_ = s.report; (void)unlock(s); }
        Snapshot result = combine(cached_, s.producer);
        result.flush_request = s.requested.load(std::memory_order_acquire);
        result.flush_ack = s.acknowledged.load(std::memory_order_acquire);
        return result;
    }
public:
    Writer() = default;
    Writer(const Writer&) = delete;
    Writer& operator=(const Writer&) = delete;
    // Deliberately nonowning destructor: failed join/I/O retains State+stream.
    bool start(std::ostream& stream, std::atomic<uint64_t>* compatibility_bytes = nullptr) {
        Entry entry(*this, true); if (!entry) return false;
        if (state_) return false;
        state_ = new(std::nothrow) State;
        if (!state_) { error(-3); status_ = "degraded"; return false; }
        State& s = *state_; s.stream = &stream; s.compatibility_bytes = compatibility_bytes;
        hook("start_ticket", &s.next_ticket); hook("start_request", &s.next_request);
        s.mutex = sceKernelCreateMutex("PiJavaLogReport", 0, 0, nullptr);
        int rc = s.mutex;
        if (rc >= 0) { s.wake = sceKernelCreateSema("PiJavaLogWake", 0, 0, 1, nullptr); rc = s.wake; }
        if (rc >= 0) { s.done = sceKernelCreateSema("PiJavaLogDone", 0, 0, 1, nullptr); rc = s.done; }
        if (rc >= 0) {
            s.thread = sceKernelCreateThread("PiJavaLogWriter", worker, 0x10000110,
                16 * 1024, 0, SCE_KERNEL_THREAD_CPU_AFFINITY_MASK_DEFAULT, nullptr); rc = s.thread;
        }
        if (rc >= 0) { State* argument = &s; rc = sceKernelStartThread(s.thread, sizeof(argument), &argument); }
        if (rc < 0) { error(rc); status_ = "degraded"; (void)cleanup_unstarted(); return false; }
        s.started = true; status_ = "running"; return true;
    }
    bool enqueue(const char* data, size_t size, bool key) {
        Entry entry(*this);
        if (!entry) { refused_.fetch_add(1, std::memory_order_relaxed); if (key) refused_keys_.fetch_add(1, std::memory_order_relaxed); return false; }
        hook("enqueue_enter", nullptr);
        if (size >= LineBytes || size >= ByteCap) { drop(key, true); return false; }
        if (!state_ || !state_->started || state_->stop.load(std::memory_order_acquire) || state_->fatal.load(std::memory_order_acquire)) {
            drop(key); return false;
        }
        State& s = *state_;
        if (s.next_ticket == TicketLimit) { error(TicketError); fatal(s, TicketError); drop(key); return false; }
        //64 scans x64 atomic descriptors, <=63 distinct victim attempts. Each
        // attempt eliminates one READY (consumer never republishes). By scan64
        // <=1 READY+1 WRITING remain; their credits+incoming <=3*8192<ByteCap.
        // DONE is conservatively charged until acquire-reaped. See model proof.
        for (size_t pass = 0; pass < RecordCap; ++pass) {
            size_t free = RecordCap; Candidate hf, key_candidate;
            for (size_t i = 0; i < RecordCap; ++i) {
                Slot& slot = s.slots[i];
                uint32_t control = slot.control.load(std::memory_order_acquire);
                if (phase(control) == Done) { release_credit(s, slot); control = Free; }
                if (phase(control) == Free) { if (free == RecordCap) free = i; }
                else if (phase(control) == Ready) {
                    Candidate& candidate = slot.key ? key_candidate : hf; //VM-owned immutable until cancellation/reap.
                    if (candidate.index == RecordCap || ticket(control) < ticket(candidate.control)) candidate = {i, control};
                }
            }
            if (s.fatal.load(std::memory_order_acquire)) { drop(key); return false; }
            if (s.producer.records < RecordCap && s.producer.bytes + size + 1 <= ByteCap) {
                if (free == RecordCap) break;
                Slot& slot = s.slots[free];
                slot.control.store(word(s.next_ticket + 1, Reserved), std::memory_order_release);
                ++s.producer.records; s.producer.bytes += size + 1;
                if (s.producer.bytes > s.producer.max_bytes) s.producer.max_bytes = s.producer.bytes;
                if (s.producer.records > s.producer.max_records) s.producer.max_records = s.producer.records;
                hook("producer_reserved", &s.producer, free);
                std::memcpy(slot.data, data, size); slot.size = size; slot.key = key;
                hook("producer_before_publish", &slot.control, free);
                // A worker failure while copying must not turn into a new accepted
                // publication; roll back this VM-only RESERVED ownership safely.
                if (s.fatal.load(std::memory_order_acquire)) { release_credit(s, slot); drop(key); return false; }
                ++s.next_ticket; ++s.producer.enqueued;
                slot.control.store(word(s.next_ticket, Ready), std::memory_order_release);
                s.published.store(s.next_ticket, std::memory_order_release);
                return wake();
            }
            const Candidate victim = hf.index != RecordCap ? hf : key ? key_candidate : Candidate{};
            if (victim.index == RecordCap) { drop(key); return false; }
            Slot& slot = s.slots[victim.index]; uint32_t expected = victim.control;
            if (slot.control.compare_exchange_strong(expected, word(ticket(victim.control), Reserved), std::memory_order_acq_rel)) {
                drop(slot.key); release_credit(s, slot);
            }
        }
        error(ArbitrationError); fatal(s, ArbitrationError); drop(key); return false;
    }
    bool request_flush() {
        Entry entry(*this); if (!entry) return false;
        if (!state_ || !state_->started || state_->stop.load(std::memory_order_acquire) || state_->fatal.load(std::memory_order_acquire)) return false;
        return publish_request();
    }
    bool drain() {
        Entry entry(*this); if (!entry) return false;
        if (!state_ || !state_->started) return state_ == nullptr && status_ != "degraded";
        State& s = *state_; if (s.fatal.load(std::memory_order_acquire)) return false;
        const uint64_t begin = now(); if (!publish_request()) return false;
        const uint32_t request = s.next_request;
        for (;;) {
            reap(s);
            if (s.fatal.load(std::memory_order_acquire)) return false;
            if (s.acknowledged.load(std::memory_order_acquire) >= request) return true;
            const uint64_t spent = elapsed(begin);
            if (spent >= LifecycleTimeoutUs) { error(int(SCE_KERNEL_ERROR_WAIT_TIMEOUT)); return false; }
            SceUInt timeout = SceUInt(LifecycleTimeoutUs - spent);
            hook("drain_wait", &s.acknowledged);
            const int rc = sceKernelWaitSema(s.done, 1, &timeout);
            if (rc < 0) { error(rc); return false; }
        }
    }
    bool shutdown() {
        Entry entry(*this); if (!entry) return false;
        if (!state_) { if (status_ != "degraded") status_ = "stopped"; return true; }
        State& s = *state_;
        if (s.started) {
            // Entry guard prevents publication/reservation overlapping stop. Once
            // stop is release-visible worker sees all earlier publications.
            s.stop.store(true, std::memory_order_release); hook("shutdown_stop", &s.stop); (void)wake();
            SceUInt timeout = LifecycleTimeoutUs;
            const int rc = sceKernelWaitThreadEnd(s.thread, nullptr, &timeout);
            if (rc < 0) { error(rc); status_ = "join_failed"; return false; }
            s.started = false;
        }
        if (s.fatal.load(std::memory_order_acquire)) { status_ = "failed"; return false; }
        const Snapshot final = current(true);
        if (!cleanup_unstarted()) { status_ = "cleanup_failed"; return false; }
        previous_ = combine(previous_, final); cached_ = Snapshot{};
        status_ = "stopped"; return true;
    }
    static Snapshot combine(Snapshot a, const Snapshot& b) {
        a.enqueued += b.enqueued; a.written += b.written; a.written_bytes += b.written_bytes;
        a.drops += b.drops; a.keydrops += b.keydrops;
        a.bytes = b.bytes; a.records = b.records;
        if (b.max_bytes > a.max_bytes) a.max_bytes = b.max_bytes;
        if (b.max_records > a.max_records) a.max_records = b.max_records;
        a.write_us += b.write_us; if (b.write_max_us > a.write_max_us) a.write_max_us = b.write_max_us;
        a.flush_us += b.flush_us; if (b.flush_max_us > a.flush_max_us) a.flush_max_us = b.flush_max_us;
        a.writes += b.writes; a.flushes += b.flushes; a.errors += b.errors;
        a.write_errors += b.write_errors; a.flush_errors += b.flush_errors;
        a.flush_request = b.flush_request; a.flush_ack = b.flush_ack;
        if (b.last_error) a.last_error = b.last_error;
        return a;
    }
    Snapshot snapshot() {
        Entry entry(*this);
        if (!entry) { Snapshot rejected; rejected.errors = 1; rejected.last_error = misuse_.load(std::memory_order_acquire); rejected.status = "failed"; return rejected; }
        Snapshot result = combine(previous_, current());
        result.drops += vm_drops_; result.keydrops += vm_keydrops_; result.oversized = vm_oversized_;
        result.errors += vm_errors_; if (vm_error_) result.last_error = vm_error_;
        result.native_enabled = state_ && state_->started; result.status = status_;
        if (state_) {
            const int rc = state_->fatal.load(std::memory_order_acquire);
            if (rc) {
                if (!cached_.last_error && vm_error_ != rc) ++result.errors;
                result.last_error = rc; result.status = "failed";
            }
        }
        return result;
    }
};
} //namespace j2me_vita_log
#endif
