# Vita vm3: exact native Float raw-bit fastcalls

Build `0.2.114-keyui5-gpuf5-vm3`, on top of vm2. Audio, pixel algorithms,
frame scheduling and game clocks are unchanged. Still interpreter-only.

## Enabled change: J2ME_OPT_FLOAT_BITS=1

Only the exact native methods `java/lang/Float.floatToRawIntBits(F)I` and
`java/lang/Float.intBitsToFloat(I)F` bypass generic native bridge setup.
The existing native implementation returns `arg(0).i` without transformation;
the new path returns `Value::of_i(a[0].i)`, preserving all 32 bits, including
signaling/quiet NaN payloads, signed zero, subnormals and infinities. It avoids
building a temporary native Frame, copying locals and routing the same payload
through the generic native dispatcher. No arithmetic/rounding is substituted.

Static class initialization still runs before this shortcut. Only static,
non-synchronized native definitions with those exact signatures are admitted.
ProfileMethods, P61, active R4 and enabled JIT retain original dispatch. Original
invoke fuel accounting remains unchanged: native internals did not charge Java
bytecodes before, and do not now. Set `-DJ2ME_OPT_FLOAT_BITS=0` for rollback.

Unlike vm2's no-call read-leaf path, this applies to the nested native Float
calls inside ordinary methods such as fastReciprocal. It does NOT execute the
whole Java helper natively or remove its original bytecodes/calls/checkpoints.

## Measurements and verification

```sh
python3 tools/test_vm_batch_pc.py --float-bits
python3 tools/test_vm_batch_pc.py --float-bits --benchmark
python3 tools/test_vm_math_calls.py
python3 tools/test_vita_audio_idle.py
python3 tools/test_vita_boundary.py
```

The full VM fixture compiles rollback and optimized runtimes separately with
JIT disabled, compares identical Java loops/fields/arrays/calls/caught errors,
raw-edge roundtrips and exact fast/slow/batch/float counts. Seven alternating
host O2 benchmark pairs for a concentrated Float native-call loop had medians
259830us vs110388us (2.354x for THAT fixture, not whole game/Vita FPS). Single
short benchmark results vary; target device log/scene comparisons remain needed.
Host O2 emits existing write_png/vector-insert warnings outside this change.

## Rejected experiments: default disabled

1. `J2ME_OPT_BATCH_PC=0`: cached local bytecode cursors. Isolated host tests were
roughly tied/+2–3%; a full VM sample regressed93109us→138646us. Correctness passed
212 programs/4122 complete fake-state comparisons, including profile/timing
metadata fallback. Left opt-in only, NOT enabled in vm3.
2. `J2ME_OPT_FAST_FALLTHROUGH=0`: direct existing slow dispatch after a short
fast prefix. Exact full VM counts/checksums and8642048 guard/counter/fuel model
checks passed, but seven alternating full VM timings showed no benefit:
median142617us→148625us. Left opt-in only, NOT enabled in vm3.

Their isolated and complete-runtime tests remain available:

```sh
python3 tools/test_batch_pc.py
python3 tools/test_batch_pc.py --profile
python3 tools/test_fast_fallthrough.py
python3 tools/test_vm_batch_pc.py --fallthrough --benchmark
```

## Runtime comparison

Confirm BOOT vm3 and `VMBATCH cached_pc=0 early_slow=0 float_bits=1`. VMBATCH is
compile configuration, NOT per-method hit counts. Compare matching active game
scenes to vm2, same sound settings/input route, excluding loading/pause/menu
windows. Inspect paint latency/canvas_fps, VMSTAT and VITAFRAME conservation;
separate audio-idle vs active periods. No specific FPS gain is promised. Known
pause/exit redundant redraw and active audio output waits are not fixed here.
