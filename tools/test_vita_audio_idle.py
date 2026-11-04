#!/usr/bin/env python3
"""Exercise the REAL audio Engine and VitaAudioSink without Vita hardware.

Run: python3 tools/test_vita_audio_idle.py
Requires Python 3 and a C++17 host compiler (CXX may override c++). Fake only
sceAudioOut and the sink clock; audio parsing, rendering, player time, rates,
loops, pause/stop semantics and end-event queues use production audio_engine.h.
SDK headers, the C++ unit and its executable are temporary; no VM build needed.
"""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile


SDK_HEADER = r"""
#pragma once
#define SCE_AUDIO_OUT_PORT_TYPE_MAIN 0
#define SCE_AUDIO_OUT_MODE_STEREO 1
#define SCE_AUDIO_VOLUME_0DB 32768
#define SCE_AUDIO_VOLUME_FLAG_L_CH 1
#define SCE_AUDIO_VOLUME_FLAG_R_CH 2
enum SceAudioOutChannelFlag { FakeChannels = 3 };
int sceAudioOutOpenPort(int, int, int, int);
int sceAudioOutSetVolume(int, SceAudioOutChannelFlag, int*);
int sceAudioOutOutput(int, const void*);
int sceAudioOutReleasePort(int);
"""

UNIT = r"""
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>
#define J2ME_HOST_VITA 1
// Include the REAL engine before clock substitution. Its production renderer,
// WAV parser and p7 instrumentation remain intact and use their normal clock.
#include "audio_engine.h"

namespace fake {
uint64_t now_us = 1000000;
size_t opens = 0, outputs = 0, releases = 0;
std::vector<int16_t> last_pcm;
struct Clock {
    using time_point = std::chrono::time_point<Clock, std::chrono::microseconds>;
    static time_point now() { return time_point(std::chrono::microseconds(now_us)); }
};
}
namespace std { namespace chrono { using VitaIdleTestClock = ::fake::Clock; } }
#define steady_clock VitaIdleTestClock
#include "vita/vita_audio.h"
#undef steady_clock

int sceAudioOutOpenPort(int kind, int frames, int rate, int mode) {
    assert(kind == SCE_AUDIO_OUT_PORT_TYPE_MAIN && frames == 1024);
    assert(rate == 48000 && mode == SCE_AUDIO_OUT_MODE_STEREO);
    ++fake::opens;
    return 7;
}
int sceAudioOutSetVolume(int port, SceAudioOutChannelFlag flags, int* volume) {
    assert(port == 7 && int(flags) == 3);
    assert(volume[0] == SCE_AUDIO_VOLUME_0DB && volume[1] == SCE_AUDIO_VOLUME_0DB);
    return 0;
}
int sceAudioOutOutput(int port, const void* data) {
    assert(port == 7 && data);
    const auto* samples = static_cast<const int16_t*>(data);
    fake::last_pcm.assign(samples, samples + 2048);
    ++fake::outputs;
    fake::now_us += 1000; // Deliberately shorter than the 15ms throttle interval.
    return 0;
}
int sceAudioOutReleasePort(int port) {
    assert(port == 7);
    ++fake::releases;
    return 0;
}

using Engine = j2me_audio::Engine;
using Sink = j2me_audio::VitaAudioSink;
static void le16(std::vector<uint8_t>& bytes, unsigned value) {
    bytes.push_back(uint8_t(value)); bytes.push_back(uint8_t(value >> 8));
}
static void le32(std::vector<uint8_t>& bytes, uint32_t value) {
    le16(bytes, value & 65535); le16(bytes, value >> 16);
}
static void tag(std::vector<uint8_t>& bytes, const char* text) {
    bytes.insert(bytes.end(), text, text + 4);
}
static std::vector<uint8_t> wav(size_t frames, int16_t sample) {
    std::vector<uint8_t> bytes;
    tag(bytes, "RIFF"); le32(bytes, uint32_t(36 + frames * 2)); tag(bytes, "WAVE");
    tag(bytes, "fmt "); le32(bytes, 16); le16(bytes, 1); le16(bytes, 1);
    le32(bytes, 48000); le32(bytes, 96000); le16(bytes, 2); le16(bytes, 16);
    tag(bytes, "data"); le32(bytes, uint32_t(frames * 2));
    for (size_t n = 0; n < frames; ++n) le16(bytes, uint16_t(sample));
    return bytes;
}
static uint64_t frame(const Engine& engine, int handle) {
    for (const auto& player : engine.capture()) if (player.handle == handle) return player.frame;
    assert(false && "missing player");
    return 0;
}
static bool silent() {
    return std::all_of(fake::last_pcm.begin(), fake::last_pcm.end(), [](int16_t x) { return x == 0; });
}
struct Fixture {
    Engine engine;
    Sink sink;
    Fixture() { assert(sink.init() == 0); }
    int load(size_t frames, int16_t sample = 12000) {
        std::string error;
        const int handle = engine.load(wav(frames, sample), "audio/wav", error);
        assert(handle > 0 && error.empty());
        return handle;
    }
    void submit(bool throttled = false) {
        const auto before = fake::outputs;
        const auto begin = fake::now_us;
        const auto rendered = sink.diagnostics().render.calls;
        assert((throttled ? sink.pumpThrottled(engine) : sink.pump(engine)) == 0);
        assert(fake::outputs == before + 1 && fake::now_us == begin + 1000);
        assert(sink.diagnostics().render.calls == rendered + 1);
    }
    void idle(bool throttled = false) {
        const auto before = fake::outputs;
        const auto begin = fake::now_us;
        const auto diag = sink.diagnostics();
        assert(engine.idle());
        assert((throttled ? sink.pumpThrottled(engine) : sink.pump(engine)) == 0);
        assert(fake::outputs == before && fake::now_us == begin);
        const auto after = sink.diagnostics();
        assert(after.idle_skips == diag.idle_skips + 1);
        assert(after.render.calls == diag.render.calls && after.output.calls == diag.output.calls);
        assert(after.pump.calls == diag.pump.calls && after.throttle_skips == diag.throttle_skips);
    }
    void ended_once(int handle) {
        assert(engine.state(handle) == Engine::Prefetched && engine.pendingEnds());
        // Inactive fast paths must not consume pending events before Java polls.
        idle(); idle(true);
        assert(engine.pendingEnds());
        int ended = -1;
        assert(engine.pollEnd(ended) && ended == handle);
        assert(!engine.pollEnd(ended) && !engine.pendingEnds());
        idle();
        assert(!engine.pollEnd(ended));
    }
};

static void inactive_sources() {
    Fixture f;
    f.idle(); f.idle(true);
    const int handle = f.load(8192);
    assert(f.engine.loadedPlayers() == 1 && f.engine.activePlayers() == 0);
    f.idle(); f.idle(true); // Loaded but never started.
    assert(frame(f.engine, handle) == 0 && !f.engine.pendingEnds());
    assert(f.engine.start(handle));
    f.submit();
    assert(frame(f.engine, handle) == 1024 && !silent());
    assert(f.engine.stop(handle));
    f.idle(); f.idle(true);
    assert(frame(f.engine, handle) == 1024 && !f.engine.pendingEnds());
    assert(f.engine.close(handle));
    f.idle();
    const auto diag = f.sink.diagnostics();
    assert(diag.render.calls == 1 && diag.output.calls == 1 && diag.pump.calls == 1);
    assert(diag.output.total_us == 1000 && diag.output.max_us == 1000);
    assert(diag.pump.total_us == 1000 && diag.errors == 0);
}

static void silent_and_muted_sources() {
    {
        Fixture f;
        const int handle = f.load(1536, 0);
        assert(f.engine.start(handle) && !f.engine.idle());
        f.submit(true);
        assert(silent() && frame(f.engine, handle) == 1024);
        assert(f.engine.state(handle) == Engine::Started && !f.engine.pendingEnds());
        fake::now_us += 15000;
        f.submit(true);
        assert(silent() && frame(f.engine, handle) == 1536);
        f.ended_once(handle);
        assert(f.sink.metrics().render_blocks == 2 && f.sink.metrics().nonzero_blocks == 0);
    }
    {
        Fixture f;
        const int handle = f.load(1536, 12000);
        assert(f.engine.volume(handle, 0) == 0 && f.engine.start(handle));
        f.submit();
        assert(silent() && frame(f.engine, handle) == 1024 && !f.engine.idle());
        f.submit();
        assert(silent() && frame(f.engine, handle) == 1536);
        f.ended_once(handle);
        // Restart clears the delivered end state; unmuting restores real PCM.
        assert(f.engine.start(handle) && frame(f.engine, handle) == 0);
        assert(f.engine.volume(handle, 100) == 100);
        f.submit(true);
        assert(!silent() && frame(f.engine, handle) == 1024);
    }
    {
        Fixture f;
        const int tone = f.engine.playTone(69, 10, 0); // Real MIDI synth path, muted.
        assert(tone > 0 && !f.engine.idle());
        f.submit(true);
        assert(silent() && f.engine.time(tone) == 10000);
        f.ended_once(tone);
    }
}

static void loops_and_rates() {
    for (const int rate : {50000, 123456, 125000, 200000}) {
        Fixture f;
        const int handle = f.load(8192, 0);
        assert(f.engine.rate(handle, rate) == rate && f.engine.start(handle));
        f.submit();
        const uint64_t expected = uint64_t(1024) * uint64_t(rate) / 100000;
        assert(frame(f.engine, handle) == expected && !f.engine.idle());
        assert(f.engine.time(handle) == int64_t(expected * 1000000 / 48000));
        assert(!f.engine.pendingEnds() && silent());
        f.submit(); // Preserve fractional-rate carry between blocks as well.
        assert(frame(f.engine, handle) == uint64_t(2048) * uint64_t(rate) / 100000);
    }
    {
        Fixture f;
        const int handle = f.load(1024, 0);
        assert(f.engine.loop(handle, 3) && f.engine.rate(handle, 50000) == 50000);
        assert(f.engine.start(handle));
        for (int n = 0; n < 6; ++n) {
            f.submit();
            if (n < 5) assert(!f.engine.idle() && !f.engine.pendingEnds());
        }
        assert(frame(f.engine, handle) == 1024);
        f.ended_once(handle); // Exactly three plays at half speed, not endless silence.
    }
    {
        Fixture f;
        const int handle = f.load(100, 0);
        assert(f.engine.loop(handle, 3) && f.engine.rate(handle, 200000) == 200000);
        assert(f.engine.start(handle));
        f.submit(); // A single block consumes several short finite loops.
        assert(frame(f.engine, handle) == 100);
        f.ended_once(handle);
    }
    {
        Fixture f;
        const int handle = f.load(100, 0);
        assert(f.engine.loop(handle, -1) && f.engine.rate(handle, 200000) == 200000);
        assert(f.engine.start(handle));
        for (int n = 1; n <= 4; ++n) {
            f.submit();
            assert(frame(f.engine, handle) == uint64_t(n * 2048 % 100));
            assert(!f.engine.idle() && !f.engine.pendingEnds() && silent());
        }
        assert(f.engine.stop(handle));
        f.idle(true);
        assert(!f.engine.pendingEnds());
    }
}

static void throttle_and_reactivation() {
    Fixture f;
    const int handle = f.load(48000);
    assert(f.engine.start(handle));
    f.submit(true);
    // The normal active throttle is still effective, with no player progress.
    const auto before = fake::outputs;
    const auto skips = f.sink.diagnostics().throttle_skips;
    assert(f.sink.pumpThrottled(f.engine) == 0 && fake::outputs == before);
    assert(frame(f.engine, handle) == 1024);
    assert(f.sink.diagnostics().throttle_skips == skips + 1);
    // Observe idle after stopping, then restart within 1ms of the old submit.
    assert(f.engine.stop(handle));
    f.idle(true);
    assert(f.engine.start(handle));
    f.submit(true);
    assert(frame(f.engine, handle) == 2048);
    // Both ordinary and throttled idle paths clear the previous deadline.
    assert(f.engine.stop(handle));
    f.idle();
    assert(f.engine.start(handle));
    f.submit(true);
    assert(frame(f.engine, handle) == 3072);
    // Direct Engine pause is idle too; no output, time or event changes.
    f.engine.pause(true);
    f.idle(); f.idle(true);
    assert(frame(f.engine, handle) == 3072 && !f.engine.pendingEnds());
    f.engine.pause(false);
    f.submit(true);
    assert(frame(f.engine, handle) == 4096);
    // Sink suspension bypasses its idle check: transitions must reset pacing.
    assert(f.sink.suspend(f.engine, true) == 0 && f.engine.paused());
    const auto suspended_diag = f.sink.diagnostics();
    const auto suspended_outputs = fake::outputs;
    assert(f.sink.pump(f.engine) == 0 && f.sink.pumpThrottled(f.engine) == 0);
    assert(fake::outputs == suspended_outputs && frame(f.engine, handle) == 4096);
    assert(f.sink.diagnostics().idle_skips == suspended_diag.idle_skips);
    assert(f.sink.suspend(f.engine, false) == 0 && !f.engine.paused());
    f.submit(true);
    assert(frame(f.engine, handle) == 5120);
    // No intermediate idle pump: reset itself must discard the old deadline.
    assert(f.sink.reset(f.engine) == 0 && f.engine.loadedPlayers() == 0);
    const int replacement = f.load(48000);
    assert(f.engine.start(replacement));
    f.submit(true);
    assert(frame(f.engine, replacement) == 1024);
    // Shutdown/reinit must also permit an immediate still-active source refill.
    assert(f.sink.shutdown() == 0 && f.sink.init() == 0);
    f.submit(true);
    assert(frame(f.engine, replacement) == 2048);
    // Reset during suspension must keep the replacement paused until resume.
    assert(f.sink.suspend(f.engine, true) == 0);
    assert(f.sink.reset(f.engine) == 0 && f.engine.paused());
    const int paused_replacement = f.load(48000);
    assert(f.engine.start(paused_replacement));
    const auto outputs_before_resume = fake::outputs;
    assert(f.sink.pumpThrottled(f.engine) == 0 && fake::outputs == outputs_before_resume);
    assert(frame(f.engine, paused_replacement) == 0);
    assert(f.sink.suspend(f.engine, false) == 0 && !f.engine.paused());
    f.submit(true);
    assert(frame(f.engine, paused_replacement) == 1024);
    // All transitions occurred below the original 15ms interval: no wall sleep.
    assert(f.sink.diagnostics().errors == 0);
}

int main() {
    inactive_sources();
    silent_and_muted_sources();
    loops_and_rates();
    throttle_and_reactivation();
    assert(fake::opens == fake::releases);
    std::cout << "Vita idle integration: PASS (real Engine, silent/muted progress, finite ends, loops/rates, lifecycle throttle)\n";
}
"""


def main():
    src = Path(__file__).resolve().parents[1] / "src"
    with tempfile.TemporaryDirectory(prefix="vita-audio-idle-") as directory:
        temporary = Path(directory)
        sdk = temporary / "psp2"
        sdk.mkdir()
        (sdk / "audioout.h").write_text(SDK_HEADER, encoding="utf-8")
        unit = temporary / "vita_audio_idle.cpp"
        unit.write_text(UNIT, encoding="utf-8")
        binary = temporary / "vita_audio_idle"
        command = shlex.split(os.environ.get("CXX", "c++")) + [
            "-std=c++17", "-fno-exceptions", "-O2", "-pthread",
            "-I" + str(temporary), "-I" + str(src), str(unit), "-o", str(binary),
        ]
        subprocess.run(command, check=True)
        subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
