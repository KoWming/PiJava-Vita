#!/usr/bin/env python3
"""Run the real Vita sink against a threaded, ownership-checking VitaSDK stub.

No VM build or Vita hardware. Tests block the fake device while VM pumping keeps
running, retain buffers past Output returns, and inject native lifecycle errors.
"""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
from vita_audio_test_support import write_sdk

UNIT = r"""
#include "sdk_support.h"
#include <iostream>
#define J2ME_HOST_VITA 1
#define J2ME_AUDIO_ENGINE_H
namespace j2me_audio {
class Engine {
public:
    size_t renders = 0, resets = 0;
    bool paused = false, active = true;
    bool idle() const { fake::mainOnly(); return paused || !active; }
    void render(int16_t* pcm, size_t frames) {
        fake::mainOnly(); assert(frames == 1024); ++renders;
        pcm[0] = int16_t(renders); pcm[1] = -32768;
    }
    void pause(bool value) { fake::mainOnly(); paused = value; }
    void reset() { fake::mainOnly(); ++resets; renders = 0; }
};
}
#include "vita_audio.h"
using Sink = j2me_audio::VitaAudioSink;
using Engine = j2me_audio::Engine;

static void bounded_ownership() {
    fake::reset(); Sink sink; Engine engine;
    assert(sink.pump(engine) == 0 && sink.init() == 0 && sink.init() == 0);
    assert(sink.queuedBuffers() == 0 && fake::opens == 1);
    assert(sink.pumpThrottled(engine) == 0); fake::waitEntered(1);
    // Output is deliberately blocked. All calls below must still return on the
    // VM thread; the fake device times out if a synchronous pump slips back in.
    assert(sink.pumpThrottled(engine) == 0 && sink.pumpThrottled(engine, true) == 0);
    for (int n = 0; n < 50; ++n) assert(sink.pumpThrottled(engine) == 0);
    assert(engine.renders == Sink::TargetBuffers && sink.queuedBuffers() == 3);
    assert(sink.pump(engine) == 0 && sink.pump(engine) == 0);
    assert(engine.renders == Sink::BufferCount && sink.queuedBuffers() == 4);
    assert(sink.diagnostics().output.calls == 0); // Worker has not returned.
    fake::allow(); fake::waitEntered(2);
    // The first block is STILL held until the second Output finishes.
    assert(sink.queuedBuffers() == 4 && sink.pump(engine) == 0 && engine.renders == 4);
    fake::allow(); fake::waitEntered(3);
    assert(sink.queuedBuffers() == 3 && sink.pump(engine) == 0 && engine.renders == 5);
    // Main-thread lifecycle waits for in-flight output, discards blocks 4/5,
    // drains retained storage, joins, THEN releases the port and native objects.
    auto release = fake::releaseOnJoin();
    assert(sink.shutdown() == 0); release.join();
    assert(!sink.available() && sink.queuedBuffers() == 0);
    assert(fake::outputs() == 3 && fake::releases == 1);
    assert((fake::first_samples == std::vector<int16_t>{1, 2, 3}));
    const auto stats = sink.takeStats();
    assert(stats.render_blocks == 5 && stats.render_frames == 5120);
    assert(stats.pump_count == 3 && stats.released_buffers == 3 && stats.errors == 0);
    assert(stats.nonzero_blocks == 5 && stats.peak_abs_sample == 32768);
    const auto diagnostics = sink.takeDiagnostics();
    assert(diagnostics.render.calls == 5 && diagnostics.pump.calls == 5);
    assert(diagnostics.output.calls == 3 && diagnostics.output_successes == 3);
    assert(diagnostics.flushed_buffers == 2 && diagnostics.errors == 0);
    assert(diagnostics.queue_full_skips >= 52 && diagnostics.throttle_skips >= 52);
    assert(sink.diagnostics().pump.calls == 0 && sink.cumulativeDiagnostics().pump.calls == 5);
    assert(sink.takeStats().render_blocks == 0); // Independent reporting windows.
    sink.resetDiagnostics(); assert(sink.cumulativeDiagnostics().output.calls == 0);
    assert(sink.shutdown() == 0 && fake::releases == 1); fake::emptyResources();
}

static void lifecycle() {
    fake::reset(); Sink sink; Engine engine;
    assert(sink.init() == 0);
    engine.active = false;
    assert(sink.pump(engine) == 0 && sink.pumpThrottled(engine) == 0);
    assert(engine.renders == 0 && fake::outputs() == 0 && sink.diagnostics().idle_skips == 2);
    engine.active = true;
    assert(sink.pump(engine) == 0); fake::waitEntered(1);
    assert(sink.pump(engine) == 0);
    auto release = fake::releaseOnJoin();
    assert(sink.suspend(engine, true) == 0 && engine.paused); release.join();
    assert(sink.queuedBuffers() == 0 && fake::outputs() == 1 && fake::releases == 0);
    assert(sink.pump(engine) == 0 && sink.pumpThrottled(engine) == 0);
    assert(engine.renders == 2);
    assert(sink.reset(engine) == 0 && engine.resets == 1 && engine.paused);
    assert(sink.suspend(engine, false) == 0 && !engine.paused);
    assert(sink.pumpFrame(engine) == 0); fake::waitEntered(2);
    assert(sink.pump(engine) == 0);
    release = fake::releaseOnJoin();
    assert(sink.reset(engine) == 0 && engine.resets == 2); release.join();
    assert(fake::outputs() == 2 && sink.queuedBuffers() == 0);
    fake::autoOutput(true);
    assert(sink.pumpThrottled(engine) == 0); fake::waitDrained(3);
    assert(sink.suspend(engine, true) == 0);
    assert(sink.queuedBuffers() == 0 && sink.diagnostics().underflows >= 1);
    const auto snapshot = sink.takeDiagnostics();
    assert(snapshot.output_successes == 3 && snapshot.output_errors == 0);
    assert(sink.takeStats().pump_count == 3 && sink.diagnostics().output.calls == 0);
    assert(sink.cumulativeDiagnostics().output.calls == 3);
    assert(sink.shutdown() == 0); fake::emptyResources();
}

static void failures() {
    // Every partial init stage releases only objects actually created. Native
    // start failure must delete a dormant thread, never wait on an unstarted one.
    for (const char* stage : {"mutex", "open", "sema", "thread", "start"}) {
        fake::reset(); Sink sink; fake::fail_stage = stage;
        assert(sink.init() == fake::fail_code && !sink.available());
        assert(sink.metrics().errors == 1 && sink.diagnostics().errors == 1);
        assert(sink.shutdown() == 0); fake::emptyResources();
        fake::fail_stage.clear(); assert(sink.init() == 0 && sink.shutdown() == 0);
    }
    fake::reset();
    {
        Sink sink; Engine engine; fake::fail_stage = "volume";
        assert(sink.init() == 0 && sink.available() && sink.diagnostics().errors == 1);
        fake::fail_stage.clear(); fake::output_rc = -123; fake::autoOutput(true);
        assert(sink.pump(engine) == 0); fake::waitDrained(1);
        // Drain follows the output-error publication. Asynchronous failures
        // return once, never a per-interpreter-slice log/retry flood.
        assert(sink.pump(engine) == -123 && sink.pump(engine) == 0 && engine.renders == 1);
        assert(sink.suspend(engine, true) == 0);
        assert(sink.diagnostics().output_errors == 1 && sink.metrics().errors == 2);
        assert(sink.lastError() == -123 && std::strcmp(sink.errorOperation(), "sceAudioOutOutput") == 0);
        assert(sink.diagnostics().output.calls == 1 && sink.metrics().pump_count == 0);
        fake::output_rc = 0;
        assert(sink.suspend(engine, false) == 0 && sink.pump(engine) == 0);
        fake::waitDrained(2); assert(sink.shutdown() == 0);
    }
    fake::emptyResources(); fake::reset();
    {
        Sink sink; Engine engine; assert(sink.init() == 0 && sink.pump(engine) == 0);
        fake::waitEntered(1); fake::join_failures = 1;
        assert(sink.shutdown() == -155 && sink.available() && fake::releases == 0);
        // Failed join retains storage, port, thread, semaphore and mutex. A
        // second shutdown retries the real join; no stale pointer is freed.
        fake::allow(); assert(sink.shutdown() == 0 && !sink.available());
    }
    fake::emptyResources(); fake::reset();
    {
        Sink sink; Engine engine; assert(sink.init() == 0);
        fake::signal_failures = 1;
        assert(sink.pump(engine) == -145);
        assert(sink.pump(engine) == 0 && engine.renders == 1);
        assert(sink.shutdown() == 0 && fake::outputs() == 0);
    }
    fake::emptyResources(); fake::reset();
    {
        Sink sink; Engine engine; fake::autoOutput(true); fake::drain_rc = -166;
        assert(sink.init() == 0 && sink.pump(engine) == 0); fake::waitDrained(1);
        assert(sink.shutdown() == -166 && !sink.available());
        // Even an unsuccessful drain cannot free PCM before port close.
        assert(fake::releases == 1 && sink.diagnostics().errors >= 1);
    }
    fake::emptyResources(); fake::reset();
    {
        Sink sink; assert(sink.init() == 0); fake::fail_stage = "release";
        assert(sink.shutdown() == fake::fail_code && sink.available());
        fake::fail_stage.clear(); assert(sink.shutdown() == 0 && !sink.available());
    }
    fake::emptyResources();
}
int main() {
    bounded_ownership(); lifecycle(); failures();
    std::cout << "Vita native audio worker: PASS (nonblocking VM, bounded ring, retained PCM, lifecycle fences, SDK failures, independent stats)\n";
}
"""


def main():
    src = Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory(prefix="vita-audio-test-") as directory:
        temporary = Path(directory)
        write_sdk(temporary)
        unit = temporary / "vita_audio_test.cpp"
        unit.write_text(UNIT, encoding="utf-8")
        binary = temporary / "vita_audio_test"
        command = shlex.split(os.environ.get("CXX", "c++")) + [
            "-std=c++17", "-Wall", "-Wextra", "-Werror", "-O2", "-pthread",
            "-I" + str(temporary), "-I" + str(src), "-I" + str(src / "vita"),
            str(unit), "-o", str(binary),
        ]
        command[1:1] = shlex.split(os.environ.get("VITA_AUDIO_TEST_FLAGS", ""))
        subprocess.run(command, check=True)
        subprocess.run([str(binary)], check=True, timeout=30)


if __name__ == "__main__":
    main()
