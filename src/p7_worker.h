// P7.2 (0.2.66-p7.6): background worker base and per-thread timing counters.
//
// Worker pool: OFF by default. Switch: sdmc:/switch/j2me/p7-worker.enable ; desktop: J2ME_P7_WORKER=1.
//   Switch workers are libnx threads pinned to cores 1 and 2 (threadCreate cpuid); desktop uses std::thread.
//   API: submit / wait / drain / epoch_clear / shutdown. P7.2 moves NO work onto the workers: the only task ever
//   submitted is the startup self-test that records which core each worker runs on. Tasks are never serialized,
//   never touch the Java heap, and are drained before any J2S5 save/restore and cleared on every heap epoch change.
//   The VM builds with -fno-exceptions: misuse (submit while disabled) is a logged fatal abort, never ignored.
//
// Counters: always compiled in. Exclusive (self) time per category per host thread, accumulated with one tick read
//   per scope boundary; reported only to the log ("P7COUNT ...") at game stop/reset. They never feed back into
//   scheduling, pacing, draw counts or any game-visible state.
#pragma once
#define J2ME_P7_WORKER_H 1
#include "host_platform.h"
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <cstdlib>
#include <string>
#include <vector>
#ifdef J2ME_HOST_SWITCH
#include <condition_variable>
#include <mutex>
#include <switch.h>
#elif defined(J2ME_HOST_VITA)
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/cpu.h>
#else
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <pthread.h>
#include <time.h>
#include <sched.h>
#endif

namespace p7 {

// ---------------------------------------------------------------- counters
enum Cat : int { Interp = 0, AudioMix, AudioOut, AudioWait, Gc, GcWait, Decode, Present, PresentWait, Idle, Worker, CatCount };
inline const char* cat_name(int c) {
    static const char* n[CatCount] = {"java_exec", "audio_mix_midi", "audio_out", "audio_wait", "gc", "gc_wait", "decode", "present_blit", "present_wait", "idle_sleep", "worker_task"};
    return n[c];
}
constexpr int MaxSlots = 3; // slot 0 = main host thread, 1..2 = workers

inline uint64_t ticks() {
#ifdef __SWITCH__
    return armGetSystemTick();
#elif defined(J2ME_HOST_VITA)
    return uint64_t(sceKernelGetSystemTimeWide()) * 1000ull;
#else
    return (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
#endif
}
inline uint64_t ticks_to_us(uint64_t t) {
#ifdef __SWITCH__
    return armTicksToNs(t) / 1000;
#else
    return t / 1000;
#endif
}

struct Slot {
    std::atomic<uint64_t> t[CatCount];
    std::atomic<uint64_t> n[CatCount];
    // single writer (owning thread); relaxed load+store keeps the hot path free of RMW atomics and race-free for readers
    void add(int c, uint64_t d) { t[c].store(t[c].load(std::memory_order_relaxed) + d, std::memory_order_relaxed); }
    void hit(int c) { n[c].store(n[c].load(std::memory_order_relaxed) + 1, std::memory_order_relaxed); }
};
inline Slot g_slots[MaxSlots + 1] = {};
inline std::atomic<uint64_t> g_window_start{0};
inline bool g_scope_on = false; // P8.2: scopes tick when P7COUNT or P8FRAME is on
inline bool g_count_on = false; // P7.3: counters default OFF (p7-count.enable / J2ME_P7_COUNT=1); set once at startup

// On arm-vita-eabi newlib without pthread_create, __emutls_get_address falls
// back to a single global slot across SceKernel threads. Index per-thread scope
// state by SceUID slot on Vita so worker and audio scopes never alias main/each other.
#ifdef J2ME_HOST_VITA
inline SceUID g_vita_thid[MaxSlots + 1] = {-1, -1, -1, -1};
inline int g_vita_cur[MaxSlots + 1] = {-1, -1, -1, -1};
inline uint64_t g_vita_mark[MaxSlots + 1] = {0, 0, 0, 0};
inline int current_slot() {
    const SceUID self = sceKernelGetThreadId();
    if (self >= 0) {
        if (self == g_vita_thid[1]) return 1;
        if (self == g_vita_thid[2]) return 2;
        if (self == g_vita_thid[3]) return 3;
    }
    return 0;
}
inline void bind_audio_thread() {
    const SceUID self = sceKernelGetThreadId();
    if (self >= 0 && g_vita_thid[3] != self) g_vita_thid[3] = self;
}
inline int& slot_cur(int s) { return g_vita_cur[s]; }
inline uint64_t& slot_mark(int s) { return g_vita_mark[s]; }
#else
inline thread_local int t_slot = 0;
inline thread_local int t_cur = -1;
inline thread_local uint64_t t_mark = 0;
inline int current_slot() { return t_slot; }
inline void bind_audio_thread() { t_slot = 1; }
inline int& slot_cur(int) { return t_cur; }
inline uint64_t& slot_mark(int) { return t_mark; }
#endif

// P7.3: per-thread CPU time (the P7 acceptance metric is main-thread workload). Registered once per thread.
#ifdef __SWITCH__
inline Handle g_thread_handle[3] = {0, 0, 0};   // slot 0 is read only from the main thread via CUR_THREAD_HANDLE
#elif !defined(J2ME_HOST_VITA)
inline clockid_t g_thread_clock[3] = {};
inline bool g_thread_clock_ok[3] = {false, false, false};
#endif
inline uint64_t g_cpu_start_us[3] = {0, 0, 0};
inline void register_thread_clock(int slot) {
#ifdef J2ME_HOST_VITA
    g_vita_thid[slot] = sceKernelGetThreadId();
#elif defined(J2ME_HOST_SWITCH)
    (void)slot;   // read through the platform handle, not a POSIX CPU clock
#else
    g_thread_clock_ok[slot] = pthread_getcpuclockid(pthread_self(), &g_thread_clock[slot]) == 0;
#endif
}
inline uint64_t thread_cpu_us(int slot) {
#ifdef __SWITCH__
    u64 ticks = 0;
    const Handle h = slot == 0 ? CUR_THREAD_HANDLE : g_thread_handle[slot];
    if (!h || R_FAILED(svcGetInfo(&ticks, InfoType_ThreadTickCount, h, -1))) return 0;
    return armTicksToNs(ticks) / 1000;
#elif defined(J2ME_HOST_VITA)
    const SceUID th = (slot >= 0 && slot < MaxSlots) ? g_vita_thid[slot] : -1;
    if (th < 0) return 0;
    SceKernelThreadInfo info{};
    info.size = sizeof(info);
    if (sceKernelGetThreadInfo(th, &info) < 0) return 0;
    return uint64_t(info.runClocks);
#else
    if (!g_thread_clock_ok[slot]) return 0;
    timespec ts{}; if (clock_gettime(g_thread_clock[slot], &ts) != 0) return 0;
    return uint64_t(ts.tv_sec) * 1000000ull + uint64_t(ts.tv_nsec) / 1000ull;
#endif
}

struct Scope {
    int prev;
    int slot;
    // Same-category nesting (run() inside thread_resume(), nested run()) is already being timed by the outer
    // scope: skip all bookkeeping, no tick read. prev == -2 marks such a pass-through scope.
    explicit Scope(int c) {
        if (!g_scope_on) { prev = -2; slot = 0; return; }
        slot = current_slot();
        int& cur = slot_cur(slot);
        if (cur == c) { prev = -2; return; }
        const uint64_t now = ticks();
        uint64_t& mk = slot_mark(slot);
        Slot& s = g_slots[slot];
        if (cur >= 0) s.add(cur, now - mk);
        prev = cur; cur = c; mk = now; s.hit(c);
    }
    ~Scope() {
        if (prev == -2) return;
        const uint64_t now = ticks();
        int& cur = slot_cur(slot);
        uint64_t& mk = slot_mark(slot);
        g_slots[slot].add(cur, now - mk);
        cur = prev; mk = now;
    }
    Scope(const Scope&) = delete; Scope& operator=(const Scope&) = delete;
};

inline void counters_reset() {
    if (!g_count_on) return; // window stays 0: no P7COUNT line when counters are off
    for (int s = 0; s < MaxSlots; ++s) g_cpu_start_us[s] = thread_cpu_us(s);
    for (auto& s : g_slots) for (int c = 0; c < CatCount; ++c) { s.t[c].store(0, std::memory_order_relaxed); s.n[c].store(0, std::memory_order_relaxed); }
    // an open main-thread scope keeps accumulating from now on
    if (slot_cur(0) >= 0) slot_mark(0) = ticks();
    g_window_start.store(ticks(), std::memory_order_relaxed);
}

// One log line; shares are of the main-thread wall window since the last reset.
inline std::string counters_summary(const char* reason) {
    const uint64_t start = g_window_start.load(std::memory_order_relaxed);
    const uint64_t now = ticks();
    if (slot_cur(0) >= 0) { g_slots[0].add(slot_cur(0), now - slot_mark(0)); slot_mark(0) = now; } // flush the open scope
    const uint64_t wall = start ? ticks_to_us(now - start) : 0;
    char buf[160];
    std::snprintf(buf, sizeof buf, "P7COUNT schema=2 reason=%s wall_us=%llu", reason, (unsigned long long)wall);
    std::string out = buf;
    uint64_t main_sum = 0;
    for (int c = 0; c < CatCount; ++c) {
        const uint64_t us = ticks_to_us(g_slots[0].t[c].load(std::memory_order_relaxed));
        main_sum += us;
        const unsigned long long pm = wall ? (unsigned long long)(us * 1000ull / wall) : 0ull;
        std::snprintf(buf, sizeof buf, " %s=%lluus/%llu/%llu.%llu%%", cat_name(c), (unsigned long long)us,
                      (unsigned long long)g_slots[0].n[c].load(std::memory_order_relaxed), pm / 10, pm % 10);
        out += buf;
    }
    const uint64_t other = wall > main_sum ? wall - main_sum : 0;
    std::snprintf(buf, sizeof buf, " host_other=%lluus", (unsigned long long)other); out += buf;
    // P7.3 acceptance view: CPU time per host thread in this window (main, worker1, worker2, total)
    uint64_t total = 0;
    for (int s = 0; s < MaxSlots; ++s) {
        const uint64_t now_cpu = thread_cpu_us(s), cpu = now_cpu > g_cpu_start_us[s] ? now_cpu - g_cpu_start_us[s] : 0;
        total += cpu;
        const unsigned long long pm = wall ? (unsigned long long)(cpu * 1000ull / wall) : 0ull;
        std::snprintf(buf, sizeof buf, " cpu_%s=%lluus/%llu.%llu%%", s == 0 ? "main" : (s == 1 ? "w1" : "w2"), (unsigned long long)cpu, pm / 10, pm % 10);
        out += buf;
    }
    std::snprintf(buf, sizeof buf, " cpu_total=%lluus", (unsigned long long)total); out += buf;
    for (int s = 1; s < MaxSlots; ++s) {
        for (int c = 0; c < CatCount; ++c) {
            const uint64_t n = g_slots[s].n[c].load(std::memory_order_relaxed);
            if (!n && c != Worker) continue;
            std::snprintf(buf, sizeof buf, " w%d_%s=%lluus/%llu", s, cat_name(c),
                          (unsigned long long)ticks_to_us(g_slots[s].t[c].load(std::memory_order_relaxed)), (unsigned long long)n);
            out += buf;
        }
    }
    return out;
}

inline int current_core() {
#ifdef J2ME_HOST_SWITCH
    return (int)svcGetCurrentProcessorNumber();
#elif defined(J2ME_HOST_VITA)
    const int cpu = sceKernelGetCpuId();
    if (cpu >= 0) return cpu;
    const int mask = sceKernelGetThreadCpuAffinityMask(sceKernelGetThreadId());
    if (mask > 0) {
        if (mask & SCE_KERNEL_CPU_MASK_USER_2) return 2;
        if (mask & SCE_KERNEL_CPU_MASK_USER_1) return 1;
    }
    return 0;
#else
    return sched_getcpu();
#endif
}

// ---------------------------------------------------------------- worker pool
class Pool {
public:
    using Task = std::function<void()>;
    using FastFn = void (*)(void* ctx, int band);
    static constexpr int Workers = 2;

    Pool() = default;
    // Process teardown without an explicit shutdown() (tests, abnormal host exit paths) must not leave workers
    // blocked on their condition variables: glibc's condition-variable destructor would wait for them forever.
    ~Pool() { shutdown(); }
    Pool(const Pool&) = delete; Pool& operator=(const Pool&) = delete;
    bool enabled() const { return enabled_; }
    const std::string& status() const { return status_; }

    // Starts workers (cores 1 and 2 on Switch / PS Vita). Returns false (pool stays disabled) if the platform refuses a thread;
    // the reason is kept in status() and logged by the caller - nothing is silently ignored.
    bool start() {
        if (enabled_) return true;
        stop_ = false; stop_atomic_.store(false, std::memory_order_relaxed);
        fast_busy_.store(false, std::memory_order_relaxed);
        fast_rem_.store(0, std::memory_order_relaxed);
        for (int i = 0; i < Workers; ++i) {
            w_[i].fast_state.store(0, std::memory_order_relaxed);
            w_[i].fast_sleeping.store(false, std::memory_order_relaxed);
            w_[i].has_queued.store(false, std::memory_order_relaxed);
        }
        started_ = 0;
#ifdef J2ME_HOST_VITA
        mu_ = sceKernelCreateMutex("PiJavaP7Mu", 0, 0, nullptr);
        done_sema_ = mu_ >= 0 ? sceKernelCreateSema("PiJavaP7Done", 0, 0, 4096, nullptr) : -1;
        if (done_sema_ < 0) {
            destroy_vita_sync();
            status_ = "sceKernelCreateSync_failed";
            return false;
        }
        for (int i = 0; i < Workers; ++i) {
            W& w = w_[i]; w.pool = this; w.index = i;
            w.sema = sceKernelCreateSema(i == 0 ? "PiJavaP7W1" : "PiJavaP7W2", 0, 0, 4096, nullptr);
            if (w.sema < 0) { status_ = "sceKernelCreateSema_failed w=" + std::to_string(i); break; }
            const int mask = (i == 0) ? SCE_KERNEL_CPU_MASK_USER_1 : SCE_KERNEL_CPU_MASK_USER_2;
            const char* tname = (i == 0) ? "PiJavaWorker1" : "PiJavaWorker2";
            w.thread = sceKernelCreateThread(tname, &Pool::vita_entry, 0x10000100, 256 * 1024, 0, mask, nullptr);
            if (w.thread < 0) {
                w.thread = sceKernelCreateThread(tname, &Pool::vita_entry, 0x10000100, 256 * 1024, 0,
                                                 SCE_KERNEL_THREAD_CPU_AFFINITY_MASK_DEFAULT, nullptr);
            }
            if (w.thread < 0) {
                (void)sceKernelDeleteSema(w.sema); w.sema = -1;
                status_ = "sceKernelCreateThread_failed w=" + std::to_string(i);
                break;
            }
            W* wp = &w;
            if (sceKernelStartThread(w.thread, sizeof(wp), &wp) < 0) {
                (void)sceKernelDeleteThread(w.thread); w.thread = -1;
                (void)sceKernelDeleteSema(w.sema); w.sema = -1;
                status_ = "sceKernelStartThread_failed w=" + std::to_string(i);
                break;
            }
            ++started_;
        }
        if (started_ != Workers) { join_all(); destroy_vita_sync(); return false; }
#else
        for (int i = 0; i < Workers; ++i) {
            W& w = w_[i]; w.pool = this; w.index = i;
#ifdef __SWITCH__
            Result rc = threadCreate(&w.thread, &Pool::entry, &w, nullptr, 0x10000, 0x2C, i + 1);
            if (R_FAILED(rc)) { status_ = "threadCreate_failed core=" + std::to_string(i + 1) + " rc=" + std::to_string(rc); break; }
            rc = threadStart(&w.thread);
            if (R_FAILED(rc)) { threadClose(&w.thread); status_ = "threadStart_failed core=" + std::to_string(i + 1) + " rc=" + std::to_string(rc); break; }
#else
            w.thread = std::thread(&Pool::entry, &w); // -fno-exceptions: a failed create terminates loudly
#endif
#ifdef __SWITCH__
            g_thread_handle[1 + i] = w.thread.handle;
#endif
            ++started_;
        }
        if (started_ != Workers) { join_all(); return false; }
#endif
        enabled_ = true; status_ = "running";
        return true;
    }

    // Queue a task on worker `which` (-1: round robin). Returns a ticket for wait(). Pool must be enabled.
    uint64_t submit(Task fn, int which = -1) {
        if (!enabled_) { std::fprintf(stderr, "P7WORKER fatal submit_while_disabled\n"); std::abort(); }
        lock_pool();
        if (which < 0) which = int(rr_++ % Workers);
        const uint64_t ticket = ++next_ticket_;
        w_[which].q.push_back(Item{ticket, epoch_, std::move(fn)});
        w_[which].has_queued.store(true, std::memory_order_release);
        ++pending_;
        unlock_pool();
        wake_worker(which); // only the target worker wakes
        return ticket;
    }

    // Lock-free synchronous 3-core fork-join: runs fn(0) on Core 0 and fn(1), fn(2)
    // on workers 0 & 1 via atomic dispatch + short worker spin (~150 us), avoiding
    // kernel mutex/sema/GetThreadId syscalls on hot 3D frames while sleeping at 0% CPU when idle.
    template <class Fn>
    void parallel_3way(Fn&& fn) {
        if (!enabled_ || stop_atomic_.load(std::memory_order_relaxed) ||
            fast_busy_.exchange(true, std::memory_order_acquire)) {
            fn(0); fn(1); fn(2);
            return;
        }
        auto thunk = [](void* p, int band) { (*static_cast<std::remove_reference_t<Fn>*>(p))(band); };
        void* ctx = static_cast<void*>(&fn);
        ++parallel_3way_calls_;
        fast_fn_ = thunk;
        fast_ctx_ = ctx;
        fast_rem_.store(Workers, std::memory_order_relaxed);
        for (int i = 0; i < Workers; ++i) {
            w_[i].fast_state.store(1, std::memory_order_seq_cst);
        }
        for (int i = 0; i < Workers; ++i) {
            if (w_[i].fast_sleeping.load(std::memory_order_seq_cst)) {
#ifdef J2ME_HOST_VITA
                if (w_[i].fast_sleeping.exchange(false, std::memory_order_seq_cst)) wake_worker(i);
#else
                lock_pool();
                unlock_pool();
                wake_worker(i);
#endif
            }
        }

        // Main thread immediately executes band 0 while workers 0 & 1 execute bands 1 & 2.
        fn(0);

        // Steal any band not yet claimed by a sleeping/preempted worker.
        for (int i = 0; i < Workers; ++i) {
            int expected = 1;
            if (w_[i].fast_state.compare_exchange_strong(expected, 2, std::memory_order_acq_rel)) {
                ++fast_steals_;
                fn(1 + i);
                w_[i].fast_state.store(0, std::memory_order_relaxed);
                fast_rem_.fetch_sub(1, std::memory_order_acq_rel);
            }
        }

        // Wait for any in-flight worker band to finish.
        int spins = 0;
        while (fast_rem_.load(std::memory_order_acquire) != 0) {
            if (++spins < 1024) cpu_relax();
            else {
#ifdef J2ME_HOST_VITA
                sceKernelDelayThread(50);
#else
                std::this_thread::yield();
#endif
            }
        }
        fast_fn_ = nullptr;
        fast_ctx_ = nullptr;
        fast_busy_.store(false, std::memory_order_release);
    }

    // Wait until `ticket` finished (or was dropped by epoch_clear).
    void wait(uint64_t ticket) {
        lock_pool();
        wait_done_step_locked([&] { return done_through(ticket); });
        unlock_pool();
    }

    // If `ticket` is still queued (no worker has started it), remove it and hand it to the caller to run inline.
    // Returns false if it is running or finished. Used by the P7.3 audio fence: running a not-yet-started job on the
    // fencing thread keeps the exact operation order and avoids waiting for a worker wake-up.
    bool steal(uint64_t ticket, Task& out) {
        lock_pool();
        for (auto& w : w_)
            for (auto it = w.q.begin(); it != w.q.end(); ++it)
                if (it->ticket == ticket) {
                    out = std::move(it->fn); w.q.erase(it); --pending_; ++steals_;
                    notify_done_locked(); unlock_pool(); return true;
                }
        unlock_pool();
        return false;
    }
    uint64_t steals() const { return steals_; }
    uint64_t parallel_3way_calls() const { return parallel_3way_calls_; }
    uint64_t fast_steals() const { return fast_steals_; }
    // Wait until every queued and running task is finished.
    void drain() {
        if (!enabled_) return;
        lock_pool();
        wait_done_step_locked([&] { return pending_ == 0; });
        ++drains_;
        unlock_pool();
    }

    // Heap epoch changed (launch / suite switch / snapshot restore): drop queued tasks of older epochs, wait for the
    // running ones, then adopt the new epoch. Returns the number of tasks dropped.
    size_t epoch_clear(uint32_t new_epoch) {
        if (!enabled_) { epoch_ = new_epoch; return 0; }
        lock_pool();
        size_t dropped = 0;
        for (auto& w : w_) {
            for (auto it = w.q.begin(); it != w.q.end();) {
                if (it->epoch != new_epoch) { it = w.q.erase(it); ++dropped; --pending_; }
                else ++it;
            }
        }
        epoch_ = new_epoch;
        notify_done_locked();
        wait_done_step_locked([&] { return running_ == 0; });
        ++epoch_clears_;
        unlock_pool();
        return dropped;
    }

    void shutdown() {
        if (!enabled_) return;
        drain();
        lock_pool(); stop_ = true; unlock_pool();
        for (int i = 0; i < Workers; ++i) wake_worker(i);
        join_all();
#ifdef J2ME_HOST_VITA
        destroy_vita_sync();
#endif
        enabled_ = false; status_ = "stopped";
    }

    int core_of(int i) const { return w_[i].core.load(std::memory_order_acquire); }
    uint64_t drains() const { return drains_; }
    uint64_t epoch_clears() const { return epoch_clears_; }

private:
    struct Item { uint64_t ticket; uint32_t epoch; Task fn; };
    struct W {
        Pool* pool = nullptr; int index = 0; std::deque<Item> q; std::atomic<int> core{-1};
        alignas(64) std::atomic<int> fast_state{0};
        std::atomic<bool> fast_sleeping{false};
        std::atomic<bool> has_queued{false};
#ifdef J2ME_HOST_VITA
        SceUID sema = -1, thread = -1;
#elif defined(__SWITCH__)
        std::condition_variable cv;
        Thread thread{};
#else
        std::condition_variable cv;
        std::thread thread;
#endif
    };
    static inline void cpu_relax() {
#if defined(__arm__) || defined(__aarch64__)
        __asm__ volatile("yield" ::: "memory");
#elif defined(__x86_64__) || defined(__i386__)
        __asm__ volatile("pause" ::: "memory");
#else
        std::this_thread::yield();
#endif
    }

    void lock_pool() {
#ifdef J2ME_HOST_VITA
        if (mu_ >= 0) (void)sceKernelLockMutex(mu_, 1, nullptr);
#else
        m_.lock();
#endif
    }
    void unlock_pool() {
#ifdef J2ME_HOST_VITA
        if (mu_ >= 0) (void)sceKernelUnlockMutex(mu_, 1);
#else
        m_.unlock();
#endif
    }
    void wake_worker(int i) {
#ifdef J2ME_HOST_VITA
        if (w_[i].sema >= 0) (void)sceKernelSignalSema(w_[i].sema, 1);
#else
        w_[i].cv.notify_one();
#endif
    }
    void notify_done_locked() {
#ifdef J2ME_HOST_VITA
        if (done_waiters_ > 0 && done_sema_ >= 0) (void)sceKernelSignalSema(done_sema_, done_waiters_);
#else
        cv_done_.notify_all();
#endif
    }
    template <class Pred>
    void wait_done_step_locked(Pred&& pred) {
#ifdef J2ME_HOST_VITA
        while (!pred()) {
            ++done_waiters_;
            unlock_pool();
            SceUInt timeout = 50000;
            if (done_sema_ >= 0) (void)sceKernelWaitSema(done_sema_, 1, &timeout);
            lock_pool();
            --done_waiters_;
        }
#else
        std::unique_lock<std::mutex> lk(m_, std::adopt_lock);
        cv_done_.wait(lk, pred);
        lk.release();
#endif
    }
#ifdef J2ME_HOST_VITA
    void destroy_vita_sync() {
        if (done_sema_ >= 0) { (void)sceKernelDeleteSema(done_sema_); done_sema_ = -1; }
        if (mu_ >= 0) { (void)sceKernelDeleteMutex(mu_); mu_ = -1; }
    }
#endif

    bool done_through(uint64_t ticket) const {
        for (auto& w : w_) for (auto& it : w.q) if (it.ticket == ticket) return false;
        for (uint64_t r : running_tickets_) if (r == ticket) return false;
        return true;
    }
#ifdef J2ME_HOST_VITA
    static int vita_entry(SceSize arg_size, void* arg) {
        if (arg_size != sizeof(W*) || !arg) return -1;
        W* wp = nullptr;
        std::memcpy(&wp, arg, sizeof(wp));
        if (wp && wp->pool) wp->pool->loop(*wp);
        return 0;
    }
#elif defined(__SWITCH__)
    static void entry(void* arg) { static_cast<W*>(arg)->pool->loop(*static_cast<W*>(arg)); }
#else
    static void entry(W* w) { w->pool->loop(*w); }
#endif
    void loop(W& w) {
        const int slot = 1 + w.index;
#ifndef J2ME_HOST_VITA
        t_slot = slot;
#endif
        slot_cur(slot) = -1;
        register_thread_clock(slot);
        w.core.store(current_core(), std::memory_order_release);
        auto try_run_fast = [&]() -> bool {
            int expected = 1;
            if (!w.fast_state.compare_exchange_strong(expected, 2, std::memory_order_acq_rel)) return false;
            FastFn fn = fast_fn_;
            void* ctx = fast_ctx_;
            { Scope s(Worker); fn(ctx, 1 + w.index); }
            w.fast_state.store(0, std::memory_order_relaxed);
            fast_rem_.fetch_sub(1, std::memory_order_acq_rel);
            return true;
        };
        for (;;) {
            // Hot lock-free fast path + brief 150 us spin window across consecutive 3D draws.
            if (w.fast_state.load(std::memory_order_acquire) == 1 && try_run_fast()) {
            hot_spin:
                const uint64_t spin_until = ticks() + 150000ull;
                while (!stop_atomic_.load(std::memory_order_relaxed) &&
                       !w.has_queued.load(std::memory_order_relaxed)) {
                    if (w.fast_state.load(std::memory_order_acquire) == 1 && try_run_fast()) goto hot_spin;
                    if (ticks() >= spin_until) break;
                    cpu_relax();
                }
                continue;
            }
            if (w.has_queued.load(std::memory_order_acquire) || stop_atomic_.load(std::memory_order_acquire)) {
                lock_pool();
                if (!w.q.empty()) {
                    Item item = std::move(w.q.front()); w.q.pop_front();
                    if (w.q.empty()) w.has_queued.store(false, std::memory_order_relaxed);
                    ++running_; running_tickets_.push_back(item.ticket);
                    unlock_pool();
                    { Scope s(Worker); item.fn(); }
                    lock_pool();
                    --running_; --pending_;
                    for (auto it = running_tickets_.begin(); it != running_tickets_.end(); ++it)
                        if (*it == item.ticket) { running_tickets_.erase(it); break; }
                    notify_done_locked();
                    unlock_pool();
                    continue;
                }
                if (stop_) { unlock_pool(); return; }
                w.has_queued.store(false, std::memory_order_relaxed);
                unlock_pool();
            }
            // Publish sleeping before re-checking fast_state (Dekker seq_cst fence).
            w.fast_sleeping.store(true, std::memory_order_seq_cst);
            if (w.fast_state.load(std::memory_order_seq_cst) == 1) {
                w.fast_sleeping.store(false, std::memory_order_relaxed);
                continue;
            }
#ifdef J2ME_HOST_VITA
            if (!stop_atomic_.load(std::memory_order_seq_cst) && !w.has_queued.load(std::memory_order_seq_cst)) {
                SceUInt timeout = 100000;
                if (w.sema >= 0) (void)sceKernelWaitSema(w.sema, 1, &timeout);
            }
            w.fast_sleeping.store(false, std::memory_order_relaxed);
#else
            {
                std::unique_lock<std::mutex> lk(m_);
                w.cv.wait(lk, [&] {
                    return stop_ || !w.q.empty() || w.fast_state.load(std::memory_order_seq_cst) == 1;
                });
            }
            w.fast_sleeping.store(false, std::memory_order_relaxed);
#endif
        }
    }
    void join_all() {
        stop_atomic_.store(true, std::memory_order_seq_cst);
        lock_pool(); stop_ = true; unlock_pool();
        for (int i = 0; i < started_; ++i) wake_worker(i);
        for (int i = 0; i < started_; ++i) {
#ifdef J2ME_HOST_VITA
            if (w_[i].thread >= 0) {
                (void)sceKernelWaitThreadEnd(w_[i].thread, nullptr, nullptr);
                (void)sceKernelDeleteThread(w_[i].thread);
                w_[i].thread = -1;
            }
            if (w_[i].sema >= 0) {
                (void)sceKernelDeleteSema(w_[i].sema);
                w_[i].sema = -1;
            }
            g_vita_thid[1 + i] = -1;
#elif defined(__SWITCH__)
            threadWaitForExit(&w_[i].thread); threadClose(&w_[i].thread);
#else
            if (w_[i].thread.joinable()) w_[i].thread.join();
#endif
        }
        started_ = 0;
    }

    W w_[Workers];
#ifdef J2ME_HOST_VITA
    SceUID mu_ = -1, done_sema_ = -1;
    int done_waiters_ = 0;
#else
    std::mutex m_;
    std::condition_variable cv_done_;
#endif
    std::vector<uint64_t> running_tickets_;
    uint64_t next_ticket_ = 0, rr_ = 0, drains_ = 0, epoch_clears_ = 0, steals_ = 0;
    uint64_t parallel_3way_calls_ = 0, fast_steals_ = 0;
    size_t pending_ = 0, running_ = 0;
    FastFn fast_fn_ = nullptr;
    void* fast_ctx_ = nullptr;
    std::atomic<bool> fast_busy_{false}, stop_atomic_{false};
    std::atomic<int> fast_rem_{0};
    uint32_t epoch_ = 0;
    int started_ = 0;
    bool stop_ = false, enabled_ = false;
    std::string status_ = "off";
};

inline Pool& pool() { static Pool p; return p; }

// Startup: read the switch, start workers, run the core self-test. Returns the log line.
inline std::string configure(bool requested, uint32_t epoch) {
    register_thread_clock(0); // main thread
    if (!requested) return "P7WORKER schema=1 requested=0 enabled=0 reason=disabled";
    Pool& p = pool();
    if (!p.start()) return "P7WORKER schema=1 requested=1 enabled=0 reason=" + p.status();
    p.epoch_clear(epoch);
    std::atomic<int> seen[Pool::Workers];
    uint64_t t[Pool::Workers];
    for (int i = 0; i < Pool::Workers; ++i) { seen[i].store(-1); t[i] = p.submit([&seen, i] { seen[i].store(current_core()); }, i); }
    for (int i = 0; i < Pool::Workers; ++i) p.wait(t[i]);
    std::string line = "P7WORKER schema=1 requested=1 enabled=1 workers=" + std::to_string(Pool::Workers) + " cores=";
    bool ok = true;
    for (int i = 0; i < Pool::Workers; ++i) {
        line += (i ? "," : "") + std::to_string(seen[i].load());
#ifdef __SWITCH__
        ok = ok && seen[i].load() == i + 1;
#else
        ok = ok && seen[i].load() >= 0;
#endif
    }
    line += std::string(" main_core=") + std::to_string(current_core()) + " selftest=" + (ok ? "pass" : "fail") + " moved_work=none";
    if (!ok) { p.shutdown(); line += " action=disabled_after_selftest_fail"; }
    return line;
}

} // namespace p7
#define P7_CAT2(a, b) a##b
#define P7_CAT(a, b) P7_CAT2(a, b)
#define P7_SCOPE(cat) ::p7::Scope P7_CAT(p7_scope_, __COUNTER__)(::p7::cat)
