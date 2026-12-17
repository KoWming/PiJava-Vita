#ifndef J2ME_VITA_AUDIO_H
#define J2ME_VITA_AUDIO_H
// The VM thread alone renders Engine. A native SceKernel thread owns every
// blocking sceAudioOutOutput call; neither rendering nor output holds the queue
// mutex. No std::thread/pthread runtime is required by this backend.
#include "host_platform.h"
#include <psp2/audioout.h>
#include <psp2/kernel/error.h>
#include <psp2/kernel/threadmgr.h>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <new>
#include "audio_engine.h"
#include "audio_stats.h"

#if !defined(__SWITCH__)
using Result = int;
#ifndef R_FAILED
#define R_FAILED(res) ((res) < 0)
#endif
#ifndef R_SUCCEEDED
#define R_SUCCEEDED(res) ((res) >= 0)
#endif
#endif

namespace j2me_audio {
class VitaAudioSink {
public:
    static constexpr size_t Frames = 1024;
    static constexpr size_t BufferBytes = Frames * 2 * sizeof(int16_t);
    // Absolute ownership bound: 85.33 ms, including the block still held by the
    // audio service. Normal pumps target three blocks (64 ms), not a wall-clock
    // 15 ms throttle which could render faster than the 48 kHz playback clock.
    static constexpr size_t BufferCount = 4;
    static constexpr size_t TargetBuffers = 3;
    static_assert(BufferBytes % 64 == 0, "audio block must be cache-line sized");
    using Stats = SinkStats;

    struct WallTiming {
        uint64_t calls = 0, total_us = 0, max_us = 0;
        void record(uint64_t us) {
            ++calls; total_us += us;
            if (us > max_us) max_us = us;
        }
    };
    struct Diagnostics {
        // render/pump are VM-thread wall times; output/drain are worker wall
        // times. They overlap: output must NOT be added to main-thread pump.
        WallTiming render, output, pump, drain;
        uint64_t output_successes = 0, output_errors = 0, errors = 0;
        uint64_t throttled_calls = 0, throttle_skips = 0, idle_skips = 0;
        // underflows counts an observed empty worker queue followed by a
        // drain, not proof of a speaker dropout (a refill can race the drain).
        uint64_t queue_full_skips = 0, underflows = 0, flushed_buffers = 0;
        // VM entry gaps (including skipped attempts), actual render-start gaps,
        // and whole budgeted-call duration. These windows reset independently.
        WallTiming attempt_gap, render_gap, budget_refill;
        uint64_t pump_attempts = 0;
        uint64_t budget_refills = 0, budget_blocks = 0, budget_skips = 0, budget_overruns = 0;
        // Snapshots/highwaters include reserved render + driver-held ownership,
        // NOT guaranteed queued playback headroom. queued excludes both.
        uint64_t owned_snapshot = 0, queued_snapshot = 0;
        uint64_t owned_highwater = 0, queued_highwater = 0;
        uint64_t budget_estimate_us = 0;
        bool async_render = false;
    };

private:
    struct alignas(64) Block { int16_t pcm[Frames * 2]{}; };
    struct WorkerReport {
        WallTiming render, output, drain;
        uint64_t render_blocks = 0, render_frames = 0, nonzero_blocks = 0;
        uint32_t peak_abs_sample = 0;
        uint64_t successes = 0, output_errors = 0, errors = 0;
        uint64_t released = 0, underflows = 0;
        int last_error = 0;
        const char* operation = "none";
    };
    // Heap-owned independently of the sink: if the kernel refuses to join a
    // thread, even the destructor retains this allocation instead of freeing
    // memory/resources which the worker or audio driver might still reference.
    struct State {
        Block blocks[BufferCount];
        int port = -1;
        SceUID mutex = -1, engine_mutex = -1, wake = -1, thread = -1;
        Engine* async_engine = nullptr;
        bool started = false;
        size_t head = 0, tail = 0, queued = 0, owned = 0;
        WorkerReport report{};
        std::atomic<bool> stop{false}, unsafe_output{false}, worker_sleeping{false}, report_dirty{false};
        std::atomic<int> fatal{0};
        // Published before fatal (release), immutable until the worker joins.
        const char* fatal_operation = "none";
        bool fatal_unreported = false;
    };
    State* state_ = nullptr;
    bool suspended_ = false, fatal_seen_ = false, fatal_returned_ = false;
    int lastError_ = 0;
    const char* operation_ = "none";
    Stats stats_{};
    Diagnostics diagnostics_{}, cumulative_diagnostics_{};
    uint64_t last_pump_us_ = 0;
    bool pump_clock_valid_ = false;
    uint64_t last_attempt_us_ = 0, last_render_us_ = 0;
    bool attempt_clock_valid_ = false, render_clock_valid_ = false;
    // Small rolling maximum, independent of report resets; a historical slow
    // instrument must not permanently forbid extra prefill after it disappears.
    uint64_t recent_cost_us_[8]{};
    size_t recent_cost_index_ = 0;

    static uint64_t micros() {
#if defined(J2ME_VITA_AUDIO_TEST_MICROS)
        return J2ME_VITA_AUDIO_TEST_MICROS();
#else
        return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
#endif
    }
    static uint64_t elapsed(uint64_t begin, uint64_t end) { return end >= begin ? end - begin : 0; }
    static void merge(WallTiming& dst, const WallTiming& src) {
        dst.calls += src.calls; dst.total_us += src.total_us;
        if (src.max_us > dst.max_us) dst.max_us = src.max_us;
    }
    void recordTiming(WallTiming Diagnostics::* field, uint64_t us) {
        (diagnostics_.*field).record(us);
        (cumulative_diagnostics_.*field).record(us);
    }
    void count(uint64_t Diagnostics::* field, uint64_t n = 1) {
        diagnostics_.*field += n; cumulative_diagnostics_.*field += n;
    }
    // Lifecycle boundaries start a new activity epoch; reporting-window resets
    // do not. Keep the recent render-cost estimate independent of both.
    void invalidateGapHistory() { attempt_clock_valid_ = render_clock_valid_ = false; }
    void attempt() {
        count(&Diagnostics::pump_attempts);
        const uint64_t now = micros();
        if (attempt_clock_valid_) recordTiming(&Diagnostics::attempt_gap, elapsed(last_attempt_us_, now));
        last_attempt_us_ = now; attempt_clock_valid_ = true;
    }
    void observeQueueLocked() {
        Diagnostics* windows[] = {&diagnostics_, &cumulative_diagnostics_};
        for (Diagnostics* d : windows) {
            d->owned_snapshot = state_->owned; d->queued_snapshot = state_->queued;
            if (state_->owned > d->owned_highwater) d->owned_highwater = state_->owned;
            if (state_->queued > d->queued_highwater) d->queued_highwater = state_->queued;
        }
    }
    uint64_t estimatedCost() const {
        uint64_t result = 0;
        for (uint64_t us : recent_cost_us_) if (us > result) result = us;
        return result;
    }
    Result fail(int rc, const char* operation) {
        ++stats_.errors; count(&Diagnostics::errors);
        lastError_ = rc < 0 ? rc : -1; operation_ = operation;
        return lastError_;
    }
    static void fatal(State& s, int rc, const char* operation, bool unreported = false) {
        if (s.fatal.load(std::memory_order_relaxed)) return;
        s.fatal_operation = operation;
        s.fatal_unreported = unreported;
        s.fatal.store(rc < 0 ? rc : -1, std::memory_order_release);
    }
    static bool workerLock(State& s) {
        const int rc = sceKernelLockMutex(s.mutex, 1, nullptr);
        if (rc >= 0) return true;
        fatal(s, rc, "sceKernelLockMutex (audio worker)", true);
        return false;
    }
    static void workerError(State& s, int rc, const char* operation) {
        ++s.report.errors;
        s.report.last_error = rc; s.report.operation = operation;
        fatal(s, rc, operation);
    }
    // NULL output explicitly drains the final submitted block. Returning from a
    // normal Output is not treated as permission to overwrite that same block:
    // it is retained until the NEXT Output returns, or this drain succeeds.
    static bool drain(State& s, size_t& held, bool underflow) {
        if (!s.unsafe_output.load(std::memory_order_relaxed)) return true;
        const uint64_t begin = micros();
        const int rc = sceAudioOutOutput(s.port, nullptr);
        const uint64_t us = elapsed(begin, micros());
        if (rc >= 0) s.unsafe_output.store(false, std::memory_order_relaxed);
        if (!workerLock(s)) return false;
        s.report.drain.record(us);
        if (rc < 0) workerError(s, rc, "sceAudioOutOutput (drain)");
        else if (held != BufferCount) {
            --s.owned; ++s.report.released; held = BufferCount;
        }
        if (rc >= 0 && underflow) ++s.report.underflows;
        (void)sceKernelUnlockMutex(s.mutex, 1);
        return rc >= 0;
    }
#if defined(J2ME_AUDIO_ENGINE_HAS_ASYNC_LOCK)
    static void engineLockCb(void* ctx) {
        const SceUID m = *static_cast<SceUID*>(ctx);
        if (m >= 0) (void)sceKernelLockMutex(m, 1, nullptr);
    }
    static void engineUnlockCb(void* ctx) {
        const SceUID m = *static_cast<SceUID*>(ctx);
        if (m >= 0) (void)sceKernelUnlockMutex(m, 1);
    }
#endif
    static int worker(SceSize arg_size, void* arg) {
        if (arg_size != sizeof(State*) || !arg) return -1;
        State* pointer = nullptr;
        std::memcpy(&pointer, arg, sizeof(pointer));
        State& s = *pointer;
        size_t held = BufferCount;
#if defined(J2ME_AUDIO_ENGINE_HAS_ASYNC_LOCK)
        if (s.async_engine != nullptr) {
            size_t next_block = 0;
            while (!s.stop.load(std::memory_order_acquire)) {
                if (s.async_engine->idle()) {
                    if (!drain(s, held, false)) break;
                    s.worker_sleeping.store(true, std::memory_order_release);
                    if (s.stop.load(std::memory_order_acquire) || !s.async_engine->idle()) {
                        s.worker_sleeping.store(false, std::memory_order_relaxed);
                        continue;
                    }
                    SceUInt timeout = 100000;
                    const int wait_rc = sceKernelWaitSema(s.wake, 1, &timeout);
                    s.worker_sleeping.store(false, std::memory_order_relaxed);
                    if (s.stop.load(std::memory_order_acquire)) break;
                    if (wait_rc == int(SCE_KERNEL_ERROR_WAIT_TIMEOUT)) continue;
                    if (wait_rc < 0) { fatal(s, wait_rc, "sceKernelWaitSema", true); break; }
                    continue;
                }
                if (next_block == held) next_block = (next_block + 1) % BufferCount;
                const size_t index = next_block;
                next_block = (next_block + 1) % BufferCount;
                int16_t* pcm = s.blocks[index].pcm;
                const uint64_t r0 = micros();
                s.async_engine->renderAsync(pcm, Frames);
                const uint64_t r_us = elapsed(r0, micros());
                uint32_t peak = 0;
                for (size_t n = 0; n < Frames * 2; ++n) {
                    const int sample = pcm[n];
                    const uint32_t mag = uint32_t(sample < 0 ? -sample : sample);
                    if (mag > peak) peak = mag;
                }
                if (s.stop.load(std::memory_order_acquire)) break;
                const uint64_t o0 = micros();
                s.unsafe_output.store(true, std::memory_order_relaxed);
                const int rc = sceAudioOutOutput(s.port, pcm);
                const uint64_t o_us = elapsed(o0, micros());
                if (!workerLock(s)) break;
                s.report.render.record(r_us);
                ++s.report.render_blocks;
                s.report.render_frames += Frames;
                if (peak) ++s.report.nonzero_blocks;
                if (peak > s.report.peak_abs_sample) s.report.peak_abs_sample = peak;
                s.report.output.record(o_us);
                if (rc < 0) {
                    ++s.report.output_errors;
                    workerError(s, rc, "sceAudioOutOutput");
                } else {
                    ++s.report.successes;
                    if (held != BufferCount) ++s.report.released;
                    held = index;
                    s.owned = 1;
                }
                s.report_dirty.store(true, std::memory_order_release);
                (void)sceKernelUnlockMutex(s.mutex, 1);
                if (rc < 0) break;
            }
            (void)drain(s, held, false);
            return 0;
        }
#endif
        while (!s.stop.load(std::memory_order_acquire)) {
            // A bounded idle wait also lets shutdown progress if signaling the
            // semaphore fails. No render, silence loop or busy-poll on underrun.
            SceUInt timeout = 100000;
            const int wait_rc = sceKernelWaitSema(s.wake, 1, &timeout);
            if (s.stop.load(std::memory_order_acquire)) break;
            if (wait_rc == int(SCE_KERNEL_ERROR_WAIT_TIMEOUT)) continue;
            if (wait_rc < 0) { fatal(s, wait_rc, "sceKernelWaitSema", true); break; }
            if (!workerLock(s)) break;
            if (!s.queued) { (void)sceKernelUnlockMutex(s.mutex, 1); continue; }
            const size_t index = s.head;
            s.head = (s.head + 1) % BufferCount;
            --s.queued; // Still owned: Output may read it without the mutex.
            (void)sceKernelUnlockMutex(s.mutex, 1);

            const uint64_t begin = micros();
            s.unsafe_output.store(true, std::memory_order_relaxed);
            const int rc = sceAudioOutOutput(s.port, s.blocks[index].pcm);
            const uint64_t us = elapsed(begin, micros());
            if (!workerLock(s)) break;
            s.report.output.record(us);
            if (rc < 0) {
                ++s.report.output_errors;
                workerError(s, rc, "sceAudioOutOutput");
            } else {
                ++s.report.successes;
                if (held != BufferCount) { --s.owned; ++s.report.released; }
                held = index;
            }
            const bool empty = s.queued == 0;
            s.report_dirty.store(true, std::memory_order_release);
            (void)sceKernelUnlockMutex(s.mutex, 1);
            if (rc < 0) break; // No unbounded retries on a failed audio service.
            if (empty && !drain(s, held, !s.stop.load(std::memory_order_acquire))) break;
        }
        // Lifecycle discards pending blocks, never submits them. Only the
        // already-submitted block is allowed to finish before the join returns.
        (void)drain(s, held, false);
        return 0;
    }
    bool lock() {
        const int rc = sceKernelLockMutex(state_->mutex, 1, nullptr);
        if (rc >= 0) return true;
        (void)fail(rc, "sceKernelLockMutex");
        return false;
    }
    void unlock() { (void)sceKernelUnlockMutex(state_->mutex, 1); }
    void collectWorker() {
        if (!state_ || state_->mutex < 0 || !lock()) return;
        const WorkerReport r = state_->report;
        state_->report = WorkerReport{};
        state_->report_dirty.store(false, std::memory_order_relaxed);
        observeQueueLocked();
        const bool is_async = state_->async_engine != nullptr;
        unlock();
        diagnostics_.async_render = cumulative_diagnostics_.async_render = is_async;
        merge(diagnostics_.render, r.render); merge(cumulative_diagnostics_.render, r.render);
        merge(diagnostics_.output, r.output); merge(cumulative_diagnostics_.output, r.output);
        merge(diagnostics_.drain, r.drain); merge(cumulative_diagnostics_.drain, r.drain);
        count(&Diagnostics::output_successes, r.successes);
        count(&Diagnostics::output_errors, r.output_errors);
        count(&Diagnostics::errors, r.errors);
        count(&Diagnostics::underflows, r.underflows);
        stats_.render_blocks += r.render_blocks; stats_.render_frames += r.render_frames;
        stats_.total_mix_us += r.render.total_us;
        if (r.render.max_us > stats_.max_mix_us) stats_.max_mix_us = r.render.max_us;
        stats_.nonzero_blocks += r.nonzero_blocks;
        if (r.peak_abs_sample > stats_.peak_abs_sample) stats_.peak_abs_sample = r.peak_abs_sample;
        stats_.pump_count += r.successes; stats_.released_buffers += r.released;
        stats_.errors += r.errors;
        if (r.errors) { lastError_ = r.last_error; operation_ = r.operation; }
        const int rc = state_->fatal.load(std::memory_order_acquire);
        if (rc && !fatal_seen_) {
            fatal_seen_ = true;
            if (state_->fatal_unreported) (void)fail(rc, state_->fatal_operation);
        }
    }
    Result startWorker() {
        State& s = *state_;
        s.stop.store(false, std::memory_order_relaxed);
        s.worker_sleeping.store(false, std::memory_order_relaxed);
        s.report_dirty.store(false, std::memory_order_relaxed);
        s.fatal.store(0, std::memory_order_relaxed);
        s.fatal_unreported = false; fatal_seen_ = fatal_returned_ = false;
        s.head = s.tail = s.queued = s.owned = 0;
        s.wake = sceKernelCreateSema("PiJavaAudioWake", 0, 0, int(BufferCount + 2), nullptr);
        if (s.wake < 0) return fail(s.wake, "sceKernelCreateSema");
        s.thread = sceKernelCreateThread("PiJavaAudioOut", worker, 0x10000100,
            64 * 1024, 0, SCE_KERNEL_THREAD_CPU_AFFINITY_MASK_DEFAULT, nullptr);
        if (s.thread < 0) return fail(s.thread, "sceKernelCreateThread");
        State* argument = &s;
        const int rc = sceKernelStartThread(s.thread, sizeof(argument), &argument);
        if (rc < 0) return fail(rc, "sceKernelStartThread");
        s.started = true;
        return 0;
    }
    Result stopWorker() {
        invalidateGapHistory();
        if (!state_) return 0;
        State& s = *state_;
        pump_clock_valid_ = false;
        if (s.started) {
            s.stop.store(true, std::memory_order_release);
            const int signal_rc = sceKernelSignalSema(s.wake, 1);
            if (signal_rc < 0) (void)fail(signal_rc, "sceKernelSignalSema (stop)");
            const int rc = sceKernelWaitThreadEnd(s.thread, nullptr, nullptr);
            // Absolutely no delete/release/overwrite on an unconfirmed join.
            if (rc < 0) return fail(rc, "sceKernelWaitThreadEnd");
            s.started = false;
        }
        collectWorker();
        if (s.thread >= 0) {
            const int rc = sceKernelDeleteThread(s.thread);
            if (rc < 0) (void)fail(rc, "sceKernelDeleteThread");
            s.thread = -1;
        }
        if (s.wake >= 0) {
            const int rc = sceKernelDeleteSema(s.wake);
            if (rc < 0) (void)fail(rc, "sceKernelDeleteSema");
            s.wake = -1;
        }
        count(&Diagnostics::flushed_buffers, s.queued);
        s.queued = 0;
        if (s.unsafe_output.load(std::memory_order_relaxed))
            return lastError_ < 0 ? lastError_ : fail(-1, "audio drain did not return ownership");
        s.head = s.tail = s.queued = s.owned = 0;
        return 0;
    }
    Result renderAndQueue(Engine& engine, size_t limit, bool* rendered = nullptr) {
        if (rendered) *rendered = false;
        collectWorker();
        if (!state_ || !state_->started || suspended_) return 0;
        const int fatal_rc = state_->fatal.load(std::memory_order_acquire);
        if (fatal_rc) {
            // Surface an asynchronous fatal error once, then remain stopped
            // until reset/init. Repeated VM pumps must not flood the log.
            if (fatal_returned_) return 0;
            fatal_returned_ = true; return fatal_rc;
        }
        if (state_->stop.load(std::memory_order_acquire)) return 0;
        if (engine.idle()) {
            count(&Diagnostics::idle_skips);
            // Observed silence ends render-gap history, not VM service attempts.
            pump_clock_valid_ = render_clock_valid_ = false;
            return 0;
        }
        if (!lock()) return lastError_;
        observeQueueLocked();
        const size_t owned = state_->owned;
        if (owned < stats_.min_queued_buffers) stats_.min_queued_buffers = owned;
        if (pump_clock_valid_ && !owned) ++stats_.queue_empty_polls;
        if (owned >= limit) {
            unlock(); count(&Diagnostics::queue_full_skips); count(&Diagnostics::throttle_skips);
            ++stats_.skipped_release_polls;
            return 0; // Backpressure: never advance Engine for an unqueued block.
        }
        const size_t index = state_->tail;
        state_->tail = (state_->tail + 1) % BufferCount;
        ++state_->owned; // Reserve before releasing the mutex to render.
        observeQueueLocked();
        unlock();
        const uint64_t pump_begin = micros();
        if (render_clock_valid_) recordTiming(&Diagnostics::render_gap, elapsed(last_render_us_, pump_begin));
        last_render_us_ = pump_begin; render_clock_valid_ = true;
        if (pump_clock_valid_) {
            const uint64_t gap = elapsed(last_pump_us_, pump_begin);
            if (gap > stats_.max_pump_gap_us) stats_.max_pump_gap_us = gap;
        }
        last_pump_us_ = pump_begin; pump_clock_valid_ = true;
        int16_t* pcm = state_->blocks[index].pcm;
        std::memset(pcm, 0, BufferBytes);
        const uint64_t begin = micros();
        engine.render(pcm, Frames);
        if (rendered) *rendered = true;
        const uint64_t mix_us = elapsed(begin, micros());
        recordTiming(&Diagnostics::render, mix_us);
        ++stats_.render_blocks; stats_.render_frames += Frames;
        stats_.total_mix_us += mix_us;
        if (mix_us > stats_.max_mix_us) stats_.max_mix_us = mix_us;
        uint32_t peak = 0;
        for (size_t n = 0; n < Frames * 2; ++n) {
            const int sample = pcm[n];
            const uint32_t magnitude = uint32_t(sample < 0 ? -sample : sample);
            if (magnitude > peak) peak = magnitude;
        }
        if (peak) ++stats_.nonzero_blocks;
        if (peak > stats_.peak_abs_sample) stats_.peak_abs_sample = peak;
        Result result = 0;
        if (!lock()) {
            state_->stop.store(true, std::memory_order_release);
            result = lastError_;
        } else {
            ++state_->queued;
            observeQueueLocked();
            unlock();
            const int rc = sceKernelSignalSema(state_->wake, 1);
            if (rc < 0) {
                // No further rendering until lifecycle cleanup; a lost work
                // permit must not silently let the producer lap the ring.
                state_->stop.store(true, std::memory_order_release);
                result = fail(rc, "sceKernelSignalSema");
            }
        }
        const uint64_t cost_us = elapsed(pump_begin, micros());
        recent_cost_us_[recent_cost_index_] = cost_us > mix_us ? cost_us : mix_us;
        recent_cost_index_ = (recent_cost_index_ + 1) % 8;
        recordTiming(&Diagnostics::pump, cost_us);
        return result;
    }

    Result serviceAsync(Engine& engine) {
        if (!state_ || !state_->started || suspended_) return 0;
        if (state_->report_dirty.load(std::memory_order_acquire) ||
            (state_->fatal.load(std::memory_order_acquire) && !fatal_seen_)) {
            collectWorker();
        }
        const int fatal_rc = state_->fatal.load(std::memory_order_acquire);
        if (fatal_rc) {
            if (fatal_returned_) return 0;
            fatal_returned_ = true; return fatal_rc;
        }
        if (state_->stop.load(std::memory_order_acquire)) return 0;
        if (!engine.idle()) notifyActivity();
        return 0;
    }

public:
    VitaAudioSink() = default;
    VitaAudioSink(const VitaAudioSink&) = delete;
    VitaAudioSink& operator=(const VitaAudioSink&) = delete;
    ~VitaAudioSink() { (void)shutdown(); }
    Result init(Engine* async_engine = nullptr) {
        if (state_) {
            if (state_->started && !state_->stop.load(std::memory_order_acquire) &&
                !state_->fatal.load(std::memory_order_acquire)) return 0;
            const Result rc = shutdown();
            if (state_) return rc < 0 ? rc : -1;
        }
        state_ = new (std::nothrow) State;
        if (!state_) return fail(-1, "allocate audio queue");
        State& s = *state_;
        s.mutex = sceKernelCreateMutex("PiJavaAudioQueue", 0, 0, nullptr);
        if (s.mutex < 0) {
            const int rc = fail(s.mutex, "sceKernelCreateMutex");
            (void)shutdown(); return rc;
        }
#if defined(J2ME_AUDIO_ENGINE_HAS_ASYNC_LOCK)
        if (async_engine != nullptr) {
            s.engine_mutex = sceKernelCreateMutex("PiJavaAudioEng", 0, 0, nullptr);
            if (s.engine_mutex < 0) {
                const int rc = fail(s.engine_mutex, "sceKernelCreateMutex (engine)");
                (void)shutdown(); return rc;
            }
            s.async_engine = async_engine;
            async_engine->attachLock(engineLockCb, engineUnlockCb, &s.engine_mutex);
        }
#else
        (void)async_engine;
#endif
        s.port = sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_MAIN, int(Frames), 48000, SCE_AUDIO_OUT_MODE_STEREO);
        if (s.port < 0) {
            const int rc = fail(s.port, "sceAudioOutOpenPort");
            (void)shutdown(); return rc;
        }
        int volume[2] = {SCE_AUDIO_VOLUME_0DB, SCE_AUDIO_VOLUME_0DB};
        const int volume_rc = sceAudioOutSetVolume(s.port,
            static_cast<SceAudioOutChannelFlag>(SCE_AUDIO_VOLUME_FLAG_L_CH | SCE_AUDIO_VOLUME_FLAG_R_CH), volume);
        if (volume_rc < 0) (void)fail(volume_rc, "sceAudioOutSetVolume");
        const Result rc = startWorker();
        if (rc < 0) { (void)shutdown(); return rc; }
        suspended_ = false; pump_clock_valid_ = false;
        diagnostics_.async_render = cumulative_diagnostics_.async_render = (s.async_engine != nullptr);
        invalidateGapHistory();
        if (volume_rc >= 0) operation_ = "ready";
        return 0;
    }
    bool available() const { return state_ && state_->port >= 0; }
    bool asyncRenderActive() const { return state_ && state_->async_engine != nullptr; }
    bool suspended() const { return suspended_; }
    void notifyActivity() {
        if (!state_ || !state_->started || suspended_ || !state_->async_engine) return;
        if (state_->worker_sleeping.exchange(false, std::memory_order_acq_rel)) {
            (void)sceKernelSignalSema(state_->wake, 1);
        }
    }
    size_t queuedBuffers() const {
        auto& self = *const_cast<VitaAudioSink*>(this);
        if (!state_ || !self.lock()) return 0;
        const size_t result = state_->owned;
        self.unlock(); return result;
    }
    Result pump(Engine& engine) {
        if (state_ && state_->async_engine) return serviceAsync(engine);
        attempt(); return renderAndQueue(engine, BufferCount);
    }
    Result pumpFrame(Engine& engine) {
        if (state_ && state_->async_engine) return serviceAsync(engine);
        attempt(); return renderAndQueue(engine, TargetBuffers);
    }
    Result pumpThrottled(Engine& engine, bool frame = false) {
        if (state_ && state_->async_engine) return serviceAsync(engine);
        attempt();
        (void)frame; // Both paths render at most one block and share queue pacing.
        if (!state_ || !state_->started || suspended_) { collectWorker(); return 0; }
        ++stats_.throttled_calls; count(&Diagnostics::throttled_calls);
        return renderAndQueue(engine, TargetBuffers);
    }
    // VM-thread-only native-boundary prefill: no Java callbacks/end dispatch.
    // budget_us is cooperative, NOT a render preemption deadline. A positive
    // budget admits one indivisible render even if its cost estimate is larger;
    // additional renders must fit the recent maximum complete block cost.
    // Never spins to catch the worker: even max_blocks=SIZE_MAX renders <=3.
    // Success includes safe no-op (idle/full/suspended/unavailable/zero budget).
    // Async fatal errors retain the legacy once-only negative return behavior.
    Result refillBudgeted(Engine& engine, uint64_t budget_us = 2000, size_t max_blocks = 2) {
        if (state_ && state_->async_engine) return serviceAsync(engine);
        attempt(); count(&Diagnostics::budget_refills);
        const uint64_t begin = micros();
        size_t blocks = 0;
        Result result = 0;
        const size_t limit = max_blocks < TargetBuffers ? max_blocks : TargetBuffers;
        while (blocks < limit && budget_us) {
            const uint64_t spent = elapsed(begin, micros());
            if (spent >= budget_us) break;
            const uint64_t estimate = estimatedCost();
            diagnostics_.budget_estimate_us = cumulative_diagnostics_.budget_estimate_us = estimate;
            if (blocks && estimate > budget_us - spent) break;
            bool rendered = false;
            result = renderAndQueue(engine, TargetBuffers, &rendered);
            if (rendered) { ++blocks; count(&Diagnostics::budget_blocks); }
            if (result < 0 || !rendered) break;
        }
        if (!blocks) { count(&Diagnostics::budget_skips); collectWorker(); }
        diagnostics_.budget_estimate_us = cumulative_diagnostics_.budget_estimate_us = estimatedCost();
        const uint64_t us = elapsed(begin, micros());
        recordTiming(&Diagnostics::budget_refill, us);
        if (us > budget_us) count(&Diagnostics::budget_overruns);
        return result;
    }
    Result suspend(Engine& engine, bool value) {
        engine.pause(value);
        if (suspended_ == value) return 0;
        invalidateGapHistory();
        suspended_ = value; pump_clock_valid_ = false;
        if (!state_) return 0;
        if (value) {
            const Result rc = stopWorker();
            if (rc < 0 && !state_->started) (void)shutdown();
            return rc;
        }
        // A failed join remains owned and stopped; resume must not start a
        // second worker against it. Retry the join before attempting restart.
        const Result rc = stopWorker();
        if (rc < 0) return rc;
        const Result start_rc = startWorker();
        if (start_rc < 0) (void)shutdown();
        return start_rc;
    }
    Result reset(Engine& engine) {
        const Result rc = stopWorker();
        engine.reset(); engine.pause(suspended_);
        if (rc < 0) { if (state_ && !state_->started) (void)shutdown(); return rc; }
        if (!state_ || suspended_) return 0;
        const Result start_rc = startWorker();
        if (start_rc < 0) (void)shutdown();
        return start_rc;
    }
    Result shutdown() {
        if (!state_) return 0;
        const Result stop_rc = stopWorker();
        State& s = *state_;
        if (s.started) return stop_rc; // Failed join: retain everything for retry.
        if (s.port >= 0) {
            const int rc = sceAudioOutReleasePort(s.port);
            if (rc < 0) return fail(rc, "sceAudioOutReleasePort");
            s.port = -1; // Port close returns ownership even if draining failed.
        }
#if defined(J2ME_AUDIO_ENGINE_HAS_ASYNC_LOCK)
        if (s.async_engine) {
            s.async_engine->attachLock(nullptr, nullptr, nullptr);
            s.async_engine = nullptr;
        }
        if (s.engine_mutex >= 0) {
            const int rc = sceKernelDeleteMutex(s.engine_mutex);
            if (rc < 0) (void)fail(rc, "sceKernelDeleteMutex (engine)");
            s.engine_mutex = -1;
        }
#endif
        if (s.mutex >= 0) {
            const int rc = sceKernelDeleteMutex(s.mutex);
            if (rc < 0) (void)fail(rc, "sceKernelDeleteMutex");
        }
        delete state_; state_ = nullptr; pump_clock_valid_ = false;
        return stop_rc;
    }
    // Reporting APIs remain VM-thread-only. Worker deltas are folded under the
    // native mutex; neither reporting window consumes the other window.
    const Stats& metrics() const { const_cast<VitaAudioSink*>(this)->collectWorker(); return stats_; }
    Stats takeStats() { collectWorker(); const Stats r = stats_; stats_ = Stats{}; return r; }
    const Diagnostics& diagnostics() const { const_cast<VitaAudioSink*>(this)->collectWorker(); return diagnostics_; }
    const Diagnostics& cumulativeDiagnostics() const { const_cast<VitaAudioSink*>(this)->collectWorker(); return cumulative_diagnostics_; }
    Diagnostics takeDiagnostics() { collectWorker(); const Diagnostics r = diagnostics_; diagnostics_ = Diagnostics{}; return r; }
    void resetDiagnostics() { collectWorker(); diagnostics_ = Diagnostics{}; cumulative_diagnostics_ = Diagnostics{}; }
    int lastError() const { const_cast<VitaAudioSink*>(this)->collectWorker(); return lastError_; }
    const char* errorOperation() const { const_cast<VitaAudioSink*>(this)->collectWorker(); return operation_; }
};
} // namespace j2me_audio
#endif
