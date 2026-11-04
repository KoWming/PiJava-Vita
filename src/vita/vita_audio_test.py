#!/usr/bin/env python3
"""Standalone VitaAudioSink contract test; needs Python 3 and a host C++ compiler.

Run: python3 src/vita/vita_audio_test.py
All fake SDK headers, translation units and binaries live in a temporary folder.
The unit substitutes the engine and clock, not VitaAudioSink or its diagnostics.
No Vita SDK or full VM build is required.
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
#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <vector>

namespace fake {
uint64_t now_us = 1000000;
uint64_t render_us = 700, output_us = 21000;
int open_rc = 7, volume_rc = 0, output_rc = 0, release_rc = 0;
size_t renders = 0, outputs = 0, releases = 0;
struct Clock {
    using time_point = std::chrono::time_point<Clock, std::chrono::microseconds>;
    static time_point now() { return time_point(std::chrono::microseconds(now_us)); }
};
}
// Preload chrono before replacing the clock token only in the header under test.
// Keep the actual microsecond conversion and elapsed arithmetic in production.
namespace std { namespace chrono { using VitaTestClock = ::fake::Clock; } }
#define steady_clock VitaTestClock
#define J2ME_AUDIO_ENGINE_H
#define J2ME_OPT_AUDIO_POLL 1
#define J2ME_HOST_VITA 1
namespace j2me_audio {
class Engine {
public:
    bool paused = false, active = true;
    bool idle() const { return paused || !active; }
    void render(int16_t* pcm, size_t frames) {
        assert(frames == 1024);
        ++fake::renders;
        fake::now_us += fake::render_us;
        pcm[0] = -32768;
        pcm[1] = 16384;
    }
    void pause(bool value) { paused = value; }
    void reset() {}
};
}
#include "vita_audio.h"
#undef steady_clock

int sceAudioOutOpenPort(int kind, int frames, int rate, int mode) {
    assert(kind == SCE_AUDIO_OUT_PORT_TYPE_MAIN);
    assert(frames == 1024 && rate == 48000 && mode == SCE_AUDIO_OUT_MODE_STEREO);
    return fake::open_rc;
}
int sceAudioOutSetVolume(int port, SceAudioOutChannelFlag flags, int* volume) {
    assert(port == 7 && int(flags) == 3);
    assert(volume[0] == SCE_AUDIO_VOLUME_0DB && volume[1] == SCE_AUDIO_VOLUME_0DB);
    return fake::volume_rc;
}
int sceAudioOutOutput(int port, const void* pcm) {
    assert(port == 7 && pcm);
    assert(static_cast<const int16_t*>(pcm)[0] == -32768);
    ++fake::outputs;
    fake::now_us += fake::output_us;
    return fake::output_rc;
}
int sceAudioOutReleasePort(int port) {
    assert(port == 7);
    ++fake::releases;
    return fake::release_rc;
}

using Sink = j2me_audio::VitaAudioSink;
static void timing(const Sink::WallTiming& t, uint64_t calls, uint64_t sum, uint64_t max) {
    assert(t.calls == calls && t.total_us == sum && t.max_us == max);
}
int main() {
    Sink sink;
    j2me_audio::Engine engine;
    assert(sink.pump(engine) == 0);
    assert(sink.pumpThrottled(engine) == 0);
    assert(sink.diagnostics().pump.calls == 0);
    assert(sink.diagnostics().throttled_calls == 0);

    // Open failure is an error, never a render/output/pump attempt.
    fake::open_rc = -11;
    assert(sink.init() == -11 && !sink.available());
    assert(sink.diagnostics().errors == 1 && sink.lastError() == -11);
    assert(std::strcmp(sink.errorOperation(), "sceAudioOutOpenPort") == 0);
    assert(sink.diagnostics().output_errors == 0);
    sink.resetDiagnostics();
    assert(sink.diagnostics().errors == 0 && sink.cumulativeDiagnostics().errors == 0);
    assert(sink.metrics().errors == 1); // Generic statistics stay independent.
    sink.takeStats();
    fake::open_rc = 7;
    assert(sink.init() == 0 && sink.available());
    assert(sink.pump(engine) == 0);
    const auto first = sink.takeDiagnostics();
    timing(first.render, 1, 700, 700);
    timing(first.output, 1, 21000, 21000);
    timing(first.pump, 1, 21700, 21700);
    assert(first.output_successes == 1 && first.output_errors == 0 && first.errors == 0);
    assert(sink.diagnostics().pump.calls == 0);
    timing(sink.cumulativeDiagnostics().pump, 1, 21700, 21700);
    auto generic = sink.takeStats();
    assert(generic.render_blocks == 1 && generic.render_frames == 1024);
    assert(generic.total_mix_us == 700 && generic.max_mix_us == 700);
    assert(generic.pump_count == 1 && generic.nonzero_blocks == 1);
    assert(generic.peak_abs_sample == 32768 && generic.errors == 0);

    // Negative output is timed once but never counted as a successful pump.
    fake::render_us = 300;
    fake::output_us = 40000;
    fake::output_rc = -23;
    assert(sink.pumpFrame(engine) == -23);
    timing(sink.diagnostics().render, 1, 300, 300);
    timing(sink.diagnostics().output, 1, 40000, 40000);
    timing(sink.diagnostics().pump, 1, 40300, 40300);
    assert(sink.diagnostics().output_errors == 1 && sink.diagnostics().errors == 1);
    assert(sink.diagnostics().output_successes == 0);
    assert(sink.lastError() == -23);
    assert(std::strcmp(sink.errorOperation(), "sceAudioOutOutput") == 0);
    generic = sink.takeStats();
    assert(generic.errors == 1 && generic.pump_count == 0 && generic.render_blocks == 1);
    // Taking SinkStats does not consume the Vita window.
    assert(sink.diagnostics().output.calls == 1);
    timing(sink.cumulativeDiagnostics().render, 2, 1000, 700);
    timing(sink.cumulativeDiagnostics().output, 2, 61000, 40000);
    timing(sink.cumulativeDiagnostics().pump, 2, 62000, 40300);
    assert(sink.cumulativeDiagnostics().output_successes == 1);
    assert(sink.cumulativeDiagnostics().output_errors == 1);

    // Suspended and throttled-out calls do not claim render/output wall time.
    sink.resetDiagnostics();
    assert(sink.suspend(engine, true) == 0 && engine.paused);
    assert(sink.pump(engine) == 0 && sink.pumpThrottled(engine) == 0);
    assert(sink.diagnostics().pump.calls == 0);
    assert(sink.suspend(engine, false) == 0 && !engine.paused);
    fake::render_us = 100;
    fake::output_us = 1000;
    fake::output_rc = 0;
    assert(sink.pumpThrottled(engine) == 0);
    assert(sink.pumpThrottled(engine, true) == 0);
    assert(sink.diagnostics().throttled_calls == 2 && sink.diagnostics().throttle_skips == 1);
    timing(sink.diagnostics().pump, 1, 1100, 1100);
    fake::now_us += 15000;
    assert(sink.pumpThrottled(engine) == 0);
    assert(sink.diagnostics().output_successes == 2);
    timing(sink.diagnostics().output, 2, 2000, 1000);
    assert(sink.reset(engine) == 0); // Engine reset must not discard diagnostics.
    assert(sink.diagnostics().output.calls == 2);

    // Existing entry-anchored cadence is preserved: a slow successful call does
    // not impose an additional 15ms silent wait after completion.
    fake::now_us += 15000;
    fake::output_us = 22000;
    assert(sink.pumpThrottled(engine) == 0);
    assert(sink.pumpThrottled(engine) == 0);
    assert(sink.diagnostics().output.calls == 4);

    // Inactive sources bypass even the output call; no fake player or clock
    // progress is introduced. Reactivation bypasses the old 15ms deadline.
    fake::output_us = 1000;
    fake::now_us += 15000;
    assert(sink.pumpThrottled(engine) == 0);
    const auto old_outputs=fake::outputs, old_renders=fake::renders;
    const auto old_time=fake::now_us;
    engine.active=false;
    assert(sink.pump(engine) == 0 && sink.pumpThrottled(engine) == 0);
    assert(fake::outputs==old_outputs && fake::renders==old_renders && fake::now_us==old_time);
    assert(sink.diagnostics().idle_skips==2);
    engine.active=true;
    assert(sink.pumpThrottled(engine) == 0 && fake::outputs==old_outputs+1);
    assert(fake::renders==old_renders+1);

    // Nonfatal set-volume/release errors are visible, once, with no fake output errors.
    assert(sink.shutdown() == 0);
    sink.resetDiagnostics();
    fake::volume_rc = -31;
    assert(sink.init() == 0 && sink.available());
    assert(sink.diagnostics().errors == 1 && sink.lastError() == -31);
    assert(std::strcmp(sink.errorOperation(), "sceAudioOutSetVolume") == 0);
    fake::release_rc = -41;
    assert(sink.shutdown() == 0 && !sink.available());
    assert(sink.diagnostics().errors == 2 && sink.lastError() == -41);
    assert(sink.diagnostics().output_errors == 0);
    assert(std::strcmp(sink.errorOperation(), "sceAudioOutReleasePort") == 0);
    const size_t releases = fake::releases;
    assert(sink.shutdown() == 0 && fake::releases == releases);
    assert(sink.diagnostics().errors == 2);
    sink.takeDiagnostics();
    assert(sink.diagnostics().errors == 0 && sink.cumulativeDiagnostics().errors == 2);
    sink.resetDiagnostics();
    assert(sink.cumulativeDiagnostics().errors == 0);
    std::cout << "VitaAudioSink diagnostics: PASS (exact fake-clock wall times, window/totals, errors, cadence)\n";
}
"""


def main():
    src = Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory(prefix="vita-audio-test-") as directory:
        temporary = Path(directory)
        sdk = temporary / "psp2"
        sdk.mkdir()
        (sdk / "audioout.h").write_text(SDK_HEADER, encoding="utf-8")
        unit = temporary / "vita_audio_test.cpp"
        unit.write_text(UNIT, encoding="utf-8")
        binary = temporary / "vita_audio_test"
        command = shlex.split(os.environ.get("CXX", "c++")) + [
            "-std=c++11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
            "-O2", "-I" + str(temporary), "-I" + str(src),
            "-I" + str(src / "vita"), str(unit), "-o", str(binary),
        ]
        subprocess.run(command, check=True)
        subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
