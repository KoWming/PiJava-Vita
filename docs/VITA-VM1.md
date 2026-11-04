# Vita vm1: read-only float calls and idle audio

Build: `0.2.114-keyui5-gpuf5-vm1`.

## Changes

1. Extend existing bounded read-leaf interpreter to raw float transport: float
   field/array getters, float argument/local loads/stores and freturn. Reuses
   scratch locals/operand vectors rather than creating full Java call frames.
   This remains interpretation, NOT JIT or a replacement renderer. A method must
   be an instance method, <=96 bytecode bytes, <=8 locals/stack slots, acyclic,
   without handlers/synchronization/calls/writes. Float arithmetic is not added.
   Eligibility kind 3 is cached structurally; runtime float flag is checked on
   every call, even after eligibility has been cached. Unresolved fields,
   null/bounds, insufficient fuel and unsupported operations fall back to normal
   invocation with original exception semantics. Completed bytecodes plus return
   are charged exactly. Raw binary32 bits including NaN payload and signed zero
   travel unchanged.
2. Vita audio skips render/output only when existing Engine::idle() promises
   render would merely zero-fill without changing playback state. Active silent
   or muted sources still render/advance/loop/end. Pending end events are not
   consumed by idle checks. Observed idle, suspend transitions, reset and shutdown
   clear the throttle timestamp so reactivation does not inherit an old deadline.
   Normal active audio throttle/cadence, threads and sample rate are unchanged.
3. READLEAF now reports float_calls/float_methods/float_fallbacks (subsets of total
   calls/methods/fallbacks). VITAAUDIO adds idle_skips (window counts). Existing
   frame delivery and stage-wall counters from global1 remain in place.

The global frame pool stays disabled: prior call-heavy host benchmark regressed,
and there is no Vita A/B evidence to justify enabling it. No game clocks, pixel
math, JIT, frame caps or Java bytecode are changed.

## Verification

```sh
python3 tools/test_read_leaf.py
python3 tools/test_vm_float_calls.py
python3 tools/test_vita_audio_idle.py
python3 src/vita/vita_audio_test.py
python3 tools/test_vita_boundary.py
```

- Read-leaf test compiles actual production fast-batch and classifier against
  minimal VM state: exact raw bits, forward branches, fuel, unresolved/null/bounds
  fallback, rollback flags, rejection of side effects and profiler fallback.
- Full-VM test compiles the actual runtime composition unit and a Java fixture;
  repeats optimized/reference toggles on identical bytecode, exercises Java
  exception handlers, and confirms float-leaf calls occur. JIT is compiled out.
- Audio integration test uses REAL Engine and production sink, fake SDK/clock;
  parsed WAV/muted MIDI, loops/rates, end queues and rapid reactivation covered.
- Optional getter microbenchmark is host-only isolated setup measurement, not a
  full-VM or Vita FPS forecast.

## Runtime check

Use same level, sound settings and scene as global1. Run gameplay 30–60s, then
pause/resume and return to menu. Collect complete runtime log:

- BOOT must end vm1; P1CONFIG should still be M11/boundary=1.
- When started=0, VITAAUDIO idle_skips should grow and output_calls/output_us
  should collapse (not necessarily all zero if sources started during window).
- Active muted/silent sources should still output and advance; do not use PCM
  silence alone to infer inactivity.
- READLEAF float_calls/float_methods show whether float-getter optimization
  actually covers this title. Calls alone do not measure speedup.
- Compare paint time and canvas_fps in matching scenes, with VITAFRAME pending
  carry/epochs accounted for. Transition supersedes may remain inside blocking
  Java calls; vm1 does not preempt them.

Physical audio drain/click behavior is not established by fake-SDK tests. Generic
queued=1 is nominal port state, not measured hardware backlog. CPUSTAT may remain
unavailable; wall times are not CPU percentages. No fixed FPS gain is promised.
