# Vita global1: frame delivery boundary and trustworthy wall-time telemetry

Build: `0.2.114-keyui5-gpuf5-global1`.

## Runtime changes

- Vita selects builtin `P1-M11` instead of `P1-M01`: the same native CPU M3G,
  float batching and completed-paint handoff settings, with `host_boundary=1`.
  At Native speed, a completed dirty frame wins the next host work decision.
  Slow completed paints suppress post-present speculative execution. Cheap
  speculative execution is retained, but a completed dirty result is submitted
  before another ordinary host work turn.
- The Vita host epilogue calls `host_lifecycle_poll242()` rather than ordinary
  `host_events()`. Pause/destroy/resume/visibility remain serviced; normal queued
  serial/repaint callbacks run inside the advance/completed-paint budget.
- No game clock, fixed FPS cap, JIT, pixel raster arithmetic, audio cadence or
  audio threading changes are part of this release. Blocking Java paint remains
  run-to-completion; this is not paint preemption and cannot eliminate multiple
  explicit synchronous paints within one Java call.

## New telemetry (one reporting window)

### VITAFRAME

- `completed`: Canvas/flushGraphics RGB draw completions, not game logic ticks.
- `submitted`: tracked pending draw IDs passed through successful Vita texture
  upload and swap. This does not assert GPU-fence completion or physical scanout.
- `superseded`: a new RGB completion arrived while an older tracked draw remained
  pending submission. It does not assert same-content duplication or that dropping
  that completion would have preserved Java semantics.
- `untracked_submits`: successful uploads without a new tracked completion;
  includes menu/heartbeat/lifecycle-reset frames, NOT a content-equality test.
- `upload_failures`: failed uploads, which never consume a pending tracked ID.
- `last_draw_id`, `last_submitted_id`: IDs in the current `epoch`.
- `pending_in`, `pending_id`: pending ID at the beginning/end of the reporting
  window. Pending draws carry across reporting drains. Within an epoch:
  `completed + bool(pending_in) = submitted + superseded + bool(pending_id)`.
- Runtime/lifecycle statistics resets start another epoch and reset draw IDs;
  compare IDs only within the same epoch. An old framebuffer surviving a reset is
  deliberately not attributed to a newly completed draw.

### VITAAUDIO

All durations are synchronous main-thread **wall** microseconds:

- `render_us` / `render_max_us`: `engine.render()` mix only.
- `output_us` / `output_max_us`: `sceAudioOutOutput()` execution and waiting.
- `pump_us` / `pump_max_us`: full attempted render/submit, including clear/peak
  scanning and instrumentation; render and output are subsets, not additive on
  top of pump. Each stage has a call count, including failed output attempts.
- `errors` includes `output_errors` plus other negative SDK/internal failures.
- Throttle skips do not count as actual render/output attempts.

Audio pumping can occur inside paint and worker scopes: **do not add pump wall
on top of paint/worker wall**. The 15ms existing throttle is unchanged; shifting
it to output completion without redesign could create audio gaps.

### VITAPRESENT

`upload_us`, `draw_us`, `swap_us` partition `total_us`. `max_us` is maximum complete
presentation duration, not maximum individual stage. These measure upload,
vita2d draw/end, and swap API wall time respectively. Swap wall time is **not a
GPU-only fence measurement**. Generic presentation statistics are now populated;
its `gpu_wait_avg_ms` maps to swap wall on Vita (use the explicit VITAPRESENT
record to avoid ambiguous cross-platform naming).

## Existing telemetry repaired

19 unsupported `%zu` fields in MEMSTAT/IMAGECACHE/LIBSTAT/HOTSPOT/AUDIOSTAT were
replaced with `%llu` and explicitly matching unsigned-long-long arguments. This
prevents unconsumed size arguments from shifting subsequent varargs on Vita.

CPUSTAT may still report unavailable: these changes do not turn wall time into
CPU time. M3GROW remains a deterministic 1/64 sampled cumulative half/row record;
difference cumulative counters between windows before extrapolation, and do not
claim exact exclusive time from that extrapolation.

## Verification

Run from the repository root:

```sh
g++ -std=c++17 -O2 -Wall -Wextra -Werror -Wno-unused-parameter \
  src/vita/frame_delivery_test.cpp -o /tmp/pijava-frame-delivery-test
/tmp/pijava-frame-delivery-test
python3 src/vita/vita_audio_test.py
python3 tools/test_vita_boundary.py
g++ -std=c++17 -fno-exceptions -Isrc -fsyntax-only \
  -Wformat=2 -Werror=format src/j2mevm.cpp
VITASDK=/path/to/vitasdk python3 tools/build.py --vita
```

The fake-SDK audio test exercises actual production sink code using a controlled
clock, success/error returns, reporting drains and unchanged throttle cadence.
Delivery/budget tests cover pending carry, upload failure, reset epochs, slow vs
cheap paint and grouped/incomplete frame policy. Build/package checks do not
replace Vita3K or hardware runtime testing.

## Device test

1. Install global1 and confirm the BOOT build suffix plus effective
   `host_boundary=1 completed_handoff=1`.
2. Use the same game/level and settings as half2; observe 30–60 seconds gameplay,
   then pause/resume and check keypad input and audio.
3. Collect the complete runtime log. First compare `superseded` and successful
   tracked submissions, using pending carry/epoch correctly. Then compare
   `canvas_fps`, `paint_fps`, and paint latency in matching scenes.
4. Examine measured audio output and present wall times before choosing the next
   optimization. No specific FPS gain is claimed without this runtime evidence.
