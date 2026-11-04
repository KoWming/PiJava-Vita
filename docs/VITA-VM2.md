# Vita vm2: bounded static and arithmetic leaf calls

Build `0.2.114-keyui5-gpuf5-vm2` changes interpreter call eligibility only, on top
of vm1. Audio sink/cadence, pixel rasterizers, game clocks and frame scheduling
are unchanged. This is NOT JIT or whole-method native translation.

## Scope

The existing scratch-frame leaf path now accepts static methods and the same
float arithmetic/conversion/comparison bytecodes already supported by the fast
interpreter. It remains limited to <=96 code bytes, <=8 locals/stack slots,
forward branches only, read-only access, no handlers/monitors/calls/allocation.
Static fields are deliberately excluded, including reads that could initialize
another class. Caller class-initialization checks execute before leaf dispatch,
including initialization failure/wait and legal same-context recursive cases.

Scratch execution has no safepoint, callback or retained Java pointer. Methods
with timing-branch metadata are excluded. Unresolved/null/bounds/nonfinite
arithmetic or insufficient remaining bytecode budget discards scratch execution
and invokes the ordinary method, which owns exceptions and stack traces. The
shared float-op count is restored on a failed speculative prefix. Successful
execution charges exactly executed bytecodes including the return.

Eligibility kinds: 1 integer/reference, 3 raw float transport (vm1), 4 float
arithmetic/constants/conversion/comparison. Runtime float enable gates 3/4 on
every invocation. Compile with `-DJ2ME_OPT_MATH_LEAF=0` to reject static and kind4
leaves and retain vm1 coverage. Existing P61/method profiling keeps its ordinary
fallback. The default frame-buffer pool remains disabled.

## Expected coverage and limitations

Small helpers such as integer/float min/max, rounding and angle conversion are
eligible candidates. They are not replaced by host formulas: original Java
bytecodes still execute with binary32 rounding and existing fallback semantics.
`M3GMath.fastReciprocal`, invSqrt and related methods containing Float conversion
invocations are NOT covered by this no-call path; neither are loops, lighting
traversals, renderSubmesh as a whole or arbitrary game methods.

## Diagnostics

READLEAF adds:

- `math_enabled`: compile-time optimization switch.
- `math_calls`, `math_methods`, `math_fallbacks`: kind4 subsets.
- `static_calls`, `static_methods`: eligible static-method subsets.
- Existing `float_*` now includes kinds3+4. `static_calls` overlaps float/math;
  don't add these counters as disjoint totals. Counters remain suite-cumulative.

Count recognized methods/calls to establish coverage, not CPU percentage or
speedup. CPU timing may remain unavailable. Existing native timings are sampled
wall time and already overlap paint, as before.

## Verification

```sh
python3 tools/test_read_leaf.py
python3 tools/test_vm_math_calls.py
python3 tools/test_vm_float_calls.py
python3 tools/test_vita_audio_idle.py
python3 tools/test_vita_boundary.py
```

The isolated test includes production fast interpreter/classifier and checks
static zero arguments, raw bits, all admitted math opcodes, exact fuel, rollback
counter isolation and no-side-effect rejection under enabled/disabled/profiler
builds. The full-runtime test separately compiles JIT-disabled rollback and
optimized VMs, runs identical Java fixture bytecode, and compares checksums. It
also toggles runtime float fast execution, covers signed zero/NaN/infinity/
subnormal inputs, overflow and 0/0, randomized inputs, null/bounds exceptions,
synchronized-method rejection, class initialization success/failure, and Java
wrappers invoking actual bundled M3GMath helpers. These are host checks, not a
Vita3K/hardware run or a guaranteed frame-rate gain.

## Runtime comparison with vm1

Use same game/level, input route and sound settings; run 30–60s. Confirm BOOT vm2,
then inspect READLEAF math/static coverage, paint time, canvas_fps and retained
VITAFRAME conservation. Split audio-idle vs active windows using VITAAUDIO and
AUDIOSTAT: no audio change was introduced, but source activity can still dominate
comparison. Do not compare a quiet/simple scene to active-audio/complex geometry
and attribute all differences to interpreter optimization.
