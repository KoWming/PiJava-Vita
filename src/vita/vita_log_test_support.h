#ifndef J2ME_VITA_LOG_TEST_SUPPORT_H
#define J2ME_VITA_LOG_TEST_SUPPORT_H
// Host-only SceKernel model. Production vita_log.h is included unchanged by the
// tests; only the SDK transport primitives are replaced by these real threads.
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <cassert>
#include <functional>
using SceUID = int;
using SceUInt = unsigned int;
using SceSize = unsigned int;
using SceInt64 = long long;
using SceKernelThreadEntry = int(*)(SceSize, void*);
static constexpr int SCE_KERNEL_ERROR_WAIT_TIMEOUT = -1001;
static constexpr int SCE_KERNEL_ERROR_SEMA_OVF = -1002;
static constexpr int SCE_KERNEL_ERROR_MUTEX_FAILED_TO_OWN = -1003;
static constexpr int SCE_KERNEL_THREAD_CPU_AFFINITY_MASK_DEFAULT = 0;
namespace log_test_kernel {
struct Mutex { std::timed_mutex value; };
struct Sema { std::mutex mutex; std::condition_variable cv; int value = 0, maximum = 1; };
struct Thread {
    SceKernelThreadEntry entry = nullptr;
    std::thread value;
    std::mutex mutex;
    std::condition_variable cv;
    bool finished = false;
    std::vector<char> argument;
};
inline std::mutex registry;
inline int next = 1;
inline std::map<int, std::shared_ptr<Mutex>> mutexes;
inline std::map<int, std::shared_ptr<Sema>> semas;
inline std::map<int, std::shared_ptr<Thread>> threads;
inline std::atomic<const char*> fail{nullptr};
inline std::atomic<int> fault_count{0}, deletes{0}, io_under_lock{0};
inline std::mutex launch_mutex;
inline std::condition_variable launch_cv;
inline bool launch_paused = false;
inline void pause_launch(bool pause) {
    std::lock_guard<std::mutex> lock(launch_mutex); launch_paused = pause; if (!pause) launch_cv.notify_all();
}
inline thread_local int held = 0;
// VM-thread-only deterministic instrumentation; the worker retains real time.
inline thread_local SceInt64 clock_override = -1, clock_step = 0;
inline thread_local bool track_locks = false;
inline thread_local std::vector<SceUInt> lock_timeouts;
inline thread_local std::function<void()> before_lock;
inline bool fails(const char* operation) {
    const char* current = fail.load();
    if (current && std::strcmp(current, operation) == 0 && fail.compare_exchange_strong(current, nullptr)) {
        ++fault_count; return true;
    }
    return false;
}
template<class T> std::shared_ptr<T> get(std::map<int, std::shared_ptr<T>>& map, int id) {
    std::lock_guard<std::mutex> lock(registry); auto it = map.find(id); assert(it != map.end()); return it->second;
}
inline void check_io() { if (held) ++io_under_lock; }
inline void inject(const char* operation) { assert(!fail.load()); fail.store(operation); }
inline size_t live() { std::lock_guard<std::mutex> lock(registry); return mutexes.size() + semas.size() + threads.size(); }
inline std::shared_ptr<Mutex> queue_mutex() {
    std::lock_guard<std::mutex> lock(registry); assert(mutexes.size() == 1); return mutexes.begin()->second;
}
// Test cleanup only: the production object must retain its State/handles on
// failed join/I/O. Tear down the host thread model after observing retention.
inline void clear_retained() {
    std::vector<std::shared_ptr<Thread>> copy;
    { std::lock_guard<std::mutex> lock(registry); for (auto& p : threads) copy.push_back(p.second); }
    for (auto& t : copy) if (t->value.joinable()) t->value.join();
    std::lock_guard<std::mutex> lock(registry); threads.clear(); semas.clear(); mutexes.clear();
}
}
inline SceUID sceKernelGetThreadId() {
    static std::atomic<int> next_thread{10000};
    static thread_local int id = next_thread.fetch_add(1); return id;
}
inline int sceKernelDelayThread(SceUInt) {
    if (log_test_kernel::fails("delay")) return -77;
    std::this_thread::yield(); return 0;
}
inline SceInt64 sceKernelGetSystemTimeWide() {
    if (log_test_kernel::clock_override >= 0) {
        const SceInt64 result = log_test_kernel::clock_override;
        log_test_kernel::clock_override += log_test_kernel::clock_step; return result;
    }
    return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
inline int sceKernelCreateMutex(const char*, unsigned, int, const void*) {
    if (log_test_kernel::fails("create_mutex")) return -77;
    std::lock_guard<std::mutex> lock(log_test_kernel::registry); const int id = log_test_kernel::next++;
    log_test_kernel::mutexes[id] = std::make_shared<log_test_kernel::Mutex>(); return id;
}
inline int sceKernelTryLockMutex(int id, int) {
    if (log_test_kernel::fails("try_lock")) return -77;
    if (log_test_kernel::fails("try_busy")) return SCE_KERNEL_ERROR_MUTEX_FAILED_TO_OWN;
    if (!log_test_kernel::get(log_test_kernel::mutexes, id)->value.try_lock()) return SCE_KERNEL_ERROR_MUTEX_FAILED_TO_OWN;
    ++log_test_kernel::held; return 0;
}
inline int sceKernelLockMutex(int id, int, SceUInt* timeout) {
    if (log_test_kernel::track_locks) {
        log_test_kernel::lock_timeouts.push_back(timeout ? *timeout : 0);
        if (log_test_kernel::before_lock) log_test_kernel::before_lock();
    }
    if (log_test_kernel::fails("lock")) return -77;
    if (log_test_kernel::fails("lock_timeout")) return SCE_KERNEL_ERROR_WAIT_TIMEOUT;
    auto m = log_test_kernel::get(log_test_kernel::mutexes, id);
    if (timeout) { if (!m->value.try_lock_for(std::chrono::microseconds(*timeout))) return SCE_KERNEL_ERROR_WAIT_TIMEOUT; }
    else m->value.lock();
    ++log_test_kernel::held; return 0;
}
inline int sceKernelUnlockMutex(int id, int) {
    --log_test_kernel::held; log_test_kernel::get(log_test_kernel::mutexes, id)->value.unlock();
    if (log_test_kernel::fails("unlock")) return -77;
    return 0;
}
inline int sceKernelDeleteMutex(int id) {
    if (log_test_kernel::fails("delete_mutex")) return -77;
    std::lock_guard<std::mutex> lock(log_test_kernel::registry); log_test_kernel::mutexes.erase(id); ++log_test_kernel::deletes; return 0;
}
inline int sceKernelCreateSema(const char* name, unsigned, int initial, int maximum, const void*) {
    if (log_test_kernel::fails("create_sema") || (std::strcmp(name, "PiJavaLogDone") == 0 && log_test_kernel::fails("create_done"))) return -77;
    auto s = std::make_shared<log_test_kernel::Sema>(); s->value = initial; s->maximum = maximum;
    std::lock_guard<std::mutex> lock(log_test_kernel::registry); const int id = log_test_kernel::next++;
    log_test_kernel::semas[id] = s; return id;
}
inline int sceKernelSignalSema(int id, int n) {
    if (log_test_kernel::fails("signal")) return -77;
    auto s = log_test_kernel::get(log_test_kernel::semas, id); std::lock_guard<std::mutex> lock(s->mutex);
    if (s->value + n > s->maximum) return SCE_KERNEL_ERROR_SEMA_OVF;
    s->value += n; s->cv.notify_one(); return 0;
}
inline int sceKernelWaitSema(int id, int n, SceUInt* timeout) {
    if (log_test_kernel::fails("wait_sema")) return -77;
    auto s = log_test_kernel::get(log_test_kernel::semas, id); std::unique_lock<std::mutex> lock(s->mutex);
    auto ready = [&] { return s->value >= n; };
    if (timeout) { if (!s->cv.wait_for(lock, std::chrono::microseconds(*timeout), ready)) return SCE_KERNEL_ERROR_WAIT_TIMEOUT; }
    else s->cv.wait(lock, ready);
    s->value -= n; return 0;
}
inline int sceKernelDeleteSema(int id) {
    if (log_test_kernel::fails("delete_sema")) return -77;
    std::lock_guard<std::mutex> lock(log_test_kernel::registry); log_test_kernel::semas.erase(id); ++log_test_kernel::deletes; return 0;
}
inline int sceKernelCreateThread(const char*, SceKernelThreadEntry entry, int, SceSize, unsigned, int, const void*) {
    if (log_test_kernel::fails("create_thread")) return -77;
    auto t = std::make_shared<log_test_kernel::Thread>(); t->entry = entry;
    std::lock_guard<std::mutex> lock(log_test_kernel::registry); const int id = log_test_kernel::next++;
    log_test_kernel::threads[id] = t; return id;
}
inline int sceKernelStartThread(int id, SceSize size, const void* argument) {
    if (log_test_kernel::fails("start_thread")) return -77;
    auto t = log_test_kernel::get(log_test_kernel::threads, id);
    t->argument.resize(size); std::memcpy(t->argument.data(), argument, size);
    t->value = std::thread([t, size] {
        { std::unique_lock<std::mutex> lock(log_test_kernel::launch_mutex);
          log_test_kernel::launch_cv.wait(lock, [] { return !log_test_kernel::launch_paused; }); }
        t->entry(size, t->argument.data());
        std::lock_guard<std::mutex> lock(t->mutex); t->finished = true; t->cv.notify_all();
    }); return 0;
}
inline int sceKernelWaitThreadEnd(int id, int*, SceUInt* timeout) {
    if (log_test_kernel::fails("join")) return -77;
    auto t = log_test_kernel::get(log_test_kernel::threads, id); std::unique_lock<std::mutex> lock(t->mutex);
    if (timeout) { if (!t->cv.wait_for(lock, std::chrono::microseconds(*timeout), [&] { return t->finished; })) return SCE_KERNEL_ERROR_WAIT_TIMEOUT; }
    else t->cv.wait(lock, [&] { return t->finished; });
    lock.unlock(); if (t->value.joinable()) t->value.join(); return 0;
}
inline int sceKernelDeleteThread(int id) {
    if (log_test_kernel::fails("delete_thread")) return -77;
    auto t = log_test_kernel::get(log_test_kernel::threads, id); assert(!t->value.joinable());
    std::lock_guard<std::mutex> lock(log_test_kernel::registry); log_test_kernel::threads.erase(id); ++log_test_kernel::deletes; return 0;
}
#endif
