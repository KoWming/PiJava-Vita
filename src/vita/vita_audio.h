#ifndef J2ME_VITA_AUDIO_H
#define J2ME_VITA_AUDIO_H
// PCM output through sceAudioOut. The engine already renders 48 kHz stereo S16,
// which is exactly what a MAIN port requires, so nothing is resampled here.
//
// First version: the host turn renders one block and submits it synchronously.
// sceAudioOutOutput blocks until the port accepts the buffer, which bounds the
// frame rate near the block period. Moving submission to its own thread is V5.2;
// until then the block is 1024 frames (21.33 ms).
#include "host_platform.h"
#include <psp2/audioout.h>
#include <chrono>
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <vector>
#include "audio_engine.h"
#include "audio_stats.h"
#include "optimization_config.h"

#if !defined(__SWITCH__)
// The audio glue in j2mevm.cpp is written against the libnx result spelling.
// VitaSDK has no Result or R_FAILED, so the same shapes are declared locally.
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
    static_assert(BufferBytes % 64 == 0, "sceAudioOut expects a cache-line aligned block");
    using Stats = SinkStats;

    // Main-thread wall time, not CPU time or proof of speaker playback. Each
    // attempted call (including failures) contributes exactly once; unavailable,
    // suspended and throttle-skipped calls do not count as pump attempts. pump
    // covers buffer clearing, rendering, peak scanning and synchronous output; render
    // and output are measured separately, so their sum can be less than pump.
    struct WallTiming {
        uint64_t calls = 0;
        uint64_t total_us = 0;
        uint64_t max_us = 0;
        void record(uint64_t us) {
            ++calls;
            total_us += us;
            if (us > max_us) max_us = us;
        }
    };
    struct Diagnostics {
        WallTiming render, output, pump;
        uint64_t output_successes = 0, output_errors = 0;
        // All negative SDK returns / internal failures, once per failed call;
        // includes output_errors as well as nonfatal volume/release failures.
        uint64_t errors = 0;
        uint64_t throttled_calls = 0, throttle_skips = 0, idle_skips = 0;
    };

private:
    int port_ = -1;
    bool running_ = false, suspended_ = false;
    uint64_t last_submit_us_ = 0;
    int lastError_ = 0;
    const char* operation_ = "none";
    Stats stats_{};
    Diagnostics diagnostics_{}, cumulative_diagnostics_{};
    std::vector<int16_t> pcm_;

    void recordTiming(WallTiming Diagnostics::* field, uint64_t us) {
        (diagnostics_.*field).record(us);
        (cumulative_diagnostics_.*field).record(us);
    }
    void count(uint64_t Diagnostics::* field) {
        ++(diagnostics_.*field);
        ++(cumulative_diagnostics_.*field);
    }

    bool skip_idle(const Engine& engine) {
        // Engine::idle() promises render would only zero-fill, with no player
        // time/loop/end-event changes. Do NOT inspect peak/volume: active silent
        // streams still need to render and progress normally.
        if (!engine.idle()) return false;
        count(&Diagnostics::idle_skips);
        // The next started source must not inherit an old throttle deadline.
        last_submit_us_ = 0;
        return true;
    }

    static uint64_t micros() {
        return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
    }
    static uint64_t elapsed(uint64_t begin, uint64_t end) { return end >= begin ? end - begin : 0; }
    Result fail(int rc, const char* operation) {
        ++stats_.errors;
        count(&Diagnostics::errors);
        lastError_ = rc;
        operation_ = operation;
        return rc < 0 ? rc : -1;
    }
    Result render_and_submit(Engine& engine) {
        const uint64_t pump_begin = micros();
        if (pcm_.empty()) {
            const Result rc = fail(-1, "audio buffer not allocated");
            recordTiming(&Diagnostics::pump, elapsed(pump_begin, micros()));
            return rc;
        }
        std::memset(pcm_.data(), 0, BufferBytes);
        const uint64_t begin = micros();
        engine.render(pcm_.data(), Frames);
        const uint64_t mix_us = elapsed(begin, micros());
        recordTiming(&Diagnostics::render, mix_us);
        ++stats_.render_blocks;
        stats_.render_frames += Frames;
        stats_.total_mix_us += mix_us;
        if (mix_us > stats_.max_mix_us) stats_.max_mix_us = mix_us;
        uint32_t peak = 0;
        for (size_t n = 0; n < Frames * 2; ++n) {
            const int sample = pcm_[n];
            const uint32_t magnitude = uint32_t(sample < 0 ? -sample : sample);
            if (magnitude > peak) peak = magnitude;
        }
        if (peak) ++stats_.nonzero_blocks;
        if (peak > stats_.peak_abs_sample) stats_.peak_abs_sample = peak;
        const uint64_t output_begin = micros();
        const int rc = sceAudioOutOutput(port_, pcm_.data());
        recordTiming(&Diagnostics::output, elapsed(output_begin, micros()));
        Result result = 0;
        if (rc < 0) {
            count(&Diagnostics::output_errors);
            result = fail(rc, "sceAudioOutOutput");
        } else {
            count(&Diagnostics::output_successes);
            ++stats_.pump_count;
        }
        recordTiming(&Diagnostics::pump, elapsed(pump_begin, micros()));
        return result;
    }

public:
    VitaAudioSink() = default;
    VitaAudioSink(const VitaAudioSink&) = delete;
    VitaAudioSink& operator=(const VitaAudioSink&) = delete;
    ~VitaAudioSink() { (void)shutdown(); }

    Result init() {
        if (port_ >= 0) return 0;
        pcm_.assign(BufferBytes / sizeof(int16_t), 0);
        port_ = sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_MAIN, int(Frames),
                                    48000, SCE_AUDIO_OUT_MODE_STEREO);
        if (port_ < 0) {
            const int rc = port_;
            port_ = -1;
            pcm_.clear();
            return fail(rc, "sceAudioOutOpenPort");
        }
        int volume[2] = {SCE_AUDIO_VOLUME_0DB, SCE_AUDIO_VOLUME_0DB};
        const int volume_rc = sceAudioOutSetVolume(port_, static_cast<SceAudioOutChannelFlag>(SCE_AUDIO_VOLUME_FLAG_L_CH | SCE_AUDIO_VOLUME_FLAG_R_CH), volume);
        // Preserve the existing nonfatal volume policy, but do not hide errors.
        if (volume_rc < 0) (void)fail(volume_rc, "sceAudioOutSetVolume");
        running_ = true;
        suspended_ = false;
        if (volume_rc >= 0) operation_ = "ready";
        return 0;
    }
    bool available() const { return port_ >= 0; }
    bool suspended() const { return suspended_; }
    // The port holds no queue of ours: one submitted block is the whole backlog.
    size_t queuedBuffers() const { return running_ ? 1 : 0; }
    Result pump(Engine& engine) {
        if (port_ < 0 || suspended_) return 0;
        if (skip_idle(engine)) return 0;
        return render_and_submit(engine);
    }
    Result pumpFrame(Engine& engine) { return pump(engine); }
    Result pumpThrottled(Engine& engine, bool frame = false) {
        if (port_ < 0 || suspended_) return 0;
        ++stats_.throttled_calls;
        count(&Diagnostics::throttled_calls);
        if (skip_idle(engine)) return 0;
        // 1024 frames @ 48kHz is ~21.3ms of audio playback.
        // If an audio block was submitted less than 15ms ago, skip this pump call
        // to prevent sceAudioOutOutput from stalling the main thread and killing the framerate.
        const uint64_t now = micros();
        if (last_submit_us_ != 0 && now >= last_submit_us_ && now - last_submit_us_ < 15000) {
            count(&Diagnostics::throttle_skips);
            return 0;
        }
        Result rc = render_and_submit(engine);
        if (rc >= 0) last_submit_us_ = now;
        return rc;
    }
    Result suspend(Engine& engine, bool value) {
        engine.pause(value);
        if (suspended_ == value) return 0;
        suspended_ = value;
        last_submit_us_ = 0;
        return 0;
    }
    Result reset(Engine& engine) {
        last_submit_us_ = 0;
        engine.reset();
        engine.pause(suspended_);
        return 0;
    }
    Result shutdown() {
        if (port_ >= 0) {
            const int rc = sceAudioOutReleasePort(port_);
            if (rc < 0) (void)fail(rc, "sceAudioOutReleasePort");
            port_ = -1;
        }
        running_ = false;
        last_submit_us_ = 0;
        pcm_.clear();
        return 0;
    }
    const Stats& metrics() const { return stats_; }
    Stats takeStats() {
        const Stats result = stats_;
        stats_ = Stats{};
        return result;
    }
    // Independent of SinkStats: taking either reporting window never resets
    // the other. Totals span init/shutdown/reset until explicitly cleared here.
    // These APIs, like pump, must only be used on the owning main thread.
    const Diagnostics& diagnostics() const { return diagnostics_; }
    const Diagnostics& cumulativeDiagnostics() const { return cumulative_diagnostics_; }
    Diagnostics takeDiagnostics() {
        const Diagnostics result = diagnostics_;
        diagnostics_ = Diagnostics{};
        return result;
    }
    void resetDiagnostics() {
        diagnostics_ = Diagnostics{};
        cumulative_diagnostics_ = Diagnostics{};
    }
    int lastError() const { return lastError_; }
    const char* errorOperation() const { return operation_; }
};

} // namespace j2me_audio
#endif
