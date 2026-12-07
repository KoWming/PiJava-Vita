#!/usr/bin/env python3
"""HOST A2 backup gate: real scalar vs packed raster, fake VM storage.

Uses the current Java fixture to serialize scenes and their initial state.
The oracle for this backup change is the production scalar backup, not the
Java raster output or the frozen atomicity gate. All artifacts live in /tmp.
"""
import argparse
from copy import deepcopy
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
import test_m3g_half_fused as half

gate = half.g
ROOT = gate.ROOT

# Inserted after the real headers and fixture helpers. The replacement is only
# linked into this HOST executable and forwards every non-injected allocation.
ADAPTER = r'''
#include <new>

namespace {
struct AllocationProbe {
    bool fail;
    size_t calls = 0, bytes = 0, injected = 0;
};
thread_local AllocationProbe* active_probe = nullptr;
struct ProbeScope {
    explicit ProbeScope(AllocationProbe& probe) { active_probe = &probe; }
    ~ProbeScope() { active_probe = nullptr; }
};
}  // namespace

void* operator new[](size_t size, const std::nothrow_t&) noexcept {
    if (active_probe) {
        // Only probe the snapshot phase. Fused half scratch can also issue
        // nothrow array allocations, but runs after A2 records the capture.
        const auto& backup = m3g_submesh242::backup_policy;
        if (backup.packed_captures == 0 && backup.legacy_captures == 0) {
            ++active_probe->calls;
            active_probe->bytes += size;
            if (active_probe->fail && active_probe->calls == 1) {
                ++active_probe->injected;
                return nullptr;
            }
        }
    }
    try { return ::operator new[](size); }
    catch (...) { return nullptr; }
}

static void backup_case(Writer& out, const std::string& name, const Meta& m,
                        int gfxCid, int app, int texCoordsRef, int vb, int poolRef) {
    const char* env = std::getenv("M3G_A2_BACKUP_HOST_MODE");
    const std::string mode = env ? env : "scalar";
    auto& policy = m3g_submesh242::backup_policy;
    policy = {};
    policy.packed = mode != "scalar";
    policy.observing = true;
    const char* dry_env = std::getenv("J2ME_M3G_A2_DRYRUN");
    policy.dryrun = dry_env && dry_env[0] == '1';
    const char* undo_env = std::getenv("J2ME_M3G_A2_ROWUNDO");
    policy.row_undo = undo_env && undo_env[0] == '1';

    const auto& s = m3g_row240::stats;
    const auto calls = s.calls, color = s.color_writes, depth = s.depth_writes;
    const auto coord = s.declines[m3g_span239::Coordinate];
    using namespace m3g_row240::m3g_half_fused;
    const auto fh = halves, fd = declines, fb = batch_fallbacks;

    bool accepted;
    // No fixture allocation runs while the allocator probe is armed.
    AllocationProbe probe{mode == "null"};
    {
        ProbeScope scope(probe);
        accepted = m3g_submesh242::raster(triCid, gfx, app, texCoordsRef, vb,
            &arr(poolRef), m.triCount, m.hasTexture != 0, m.perspective != 0,
            m.units, m.defColor);
    }
    bool canaries = true;
    for (const auto& o : g_heap) {
        if (o.is_array && !o.elems.canaries()) canaries = false;
    }
    write_snapshot(out, gfx, gfxCid, m.units, accepted, canaries);
    for (int i = 0; i < 4; ++i) out.u(0); // Unused legacy fixture probe slots.
    std::cout << "A2_BACKUP " << name
        << " packed=" << policy.packed_captures << " legacy=" << policy.legacy_captures
        << " allocation_failures=" << policy.allocation_failures
        << " color_bytes=" << policy.color_bytes << " depth_bytes=" << policy.depth_bytes
        << " rollbacks=" << policy.rollbacks
        << " dry_skips=" << policy.dry_skips << " dry_rejects=" << policy.dry_rejects
        << " direct=" << m3g_row240::m3g_half_fused::direct_halves
        << " row_undo=" << int(policy.row_undo)
        << " undo_cells=" << policy.undo_cells << " undo_rollbacks=" << policy.undo_rollbacks
        << " nothrow_calls=" << probe.calls << " nothrow_bytes=" << probe.bytes
        << " injected=" << probe.injected
        << " calls=" << s.calls - calls << " color_writes=" << s.color_writes - color
        << " depth_writes=" << s.depth_writes - depth
        << " coordinates=" << s.declines[m3g_span239::Coordinate] - coord
        << " fused_halves=" << halves - fh << " fused_declines=" << declines - fd
        << " batch_fallbacks=" << batch_fallbacks - fb << '\n';
}
'''


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def cases():
    """(scene, expected backup rows, outcome); widths come from the clip."""
    span = {c["name"]: c for c in half.scenes()}
    full = span["span-full-canvas"]
    full["tris"][0]["v"][1] = gate.ndc(0, 0)[1]  # Top half starts on row zero.
    no_depth = deepcopy(full)
    no_depth.update(name="span-full-canvas-color", depth_enabled=False)
    clip = span["span-clip-edges"]
    test_only = deepcopy(clip)
    test_only.update(name="span-clip-depth-test-only", depth_write=False)
    base = next(c for c in gate.scenes() if c["name"] == "nofog-mip-1-units")
    out = [(full, 14, "accept"), (no_depth, 14, "accept"),
           (clip, 4, "accept"), (test_only, 4, "accept"),
           (span["span-mip-lod-both"], 7, "accept"),
           (span["span-depth-off-dither"], 8, "accept"),
           (span["span-alpha-threshold"], 0, "early")]
    for geom, prefix_rows, late_rows in (("clip", 7, 8), ("full", 14, 14)):
        prefix = deepcopy(base)
        prefix.update(name=f"prefix-{geom}-depth", tris=prefix["tris"][:1],
                      depth_enabled=True, depth_test=True, depth_write=True)
        if geom == "full":
            prefix.update(clip=(0, 24, 0, 14), origin=(0, 0))
            prefix["tris"][0]["v"][1] = gate.ndc(0, 0)[1]
            prefix["tris"][0]["v"][9] = gate.ndc(0, 15.5)[1]
        out.append((prefix, prefix_rows, "accept"))
        late = deepcopy(prefix)
        late.update(name=f"late-{geom}-depth")
        late["tris"].append(deepcopy(base["tris"][1]))
        # Same natural probe shape as test_m3g_submesh_atomicity: keep the
        # first triangle valid and use finite, out-of-range UVs on triangle 2.
        late["tris"][1]["t"][:6] = [float(1 << 40)] * 6
        out.append((late, late_rows, "late"))
        late_color = deepcopy(late)
        late_color.update(name=f"late-{geom}-color", depth_enabled=False)
        out.append((late_color, late_rows, "late"))
    return out


def replace_one(text, old, new):
    require(text.count(old) == 1, f"fixture adapter anchor changed: {old}")
    return text.replace(old, new)


def run(stage, *cmd, env=None):
    p = subprocess.run(cmd, cwd=stage, env=env, text=True, timeout=180,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    require(p.returncode == 0, f"exit {p.returncode}: {cmd}\n{p.stdout}")
    return p.stdout


def stage_inputs(stage, scene_list):
    # The old fused writer predates the depthEnabled field; reuse the current
    # serializer and set only origins and clip coordinates in its scene header.
    buf = bytearray(struct.pack(">2I", 0x4D335232, len(scene_list)))
    one = stage / "one-scene.bin"
    for c, _, _ in scene_list:
        gate.write_scene(one, [c])
        record = bytearray(one.read_bytes()[8:])
        name_len, = struct.unpack_from(">H", record)
        meta = 2 + name_len
        struct.pack_into(">2i", record, meta + 2 * 4, *c.get("origin", (1, 1)))
        struct.pack_into(">4i", record, meta + 8 * 4, *c.get("clip", (3, 21, 2, 12)))
        buf.extend(record)
    (stage / "scenes.bin").write_bytes(buf)
    (stage / "Graphics3D.java").write_text(gate.fixture_java(gate.extract()))
    pipelines = ROOT / "java/javax/microedition/m3g/Graphics3DPipelines.java"
    (stage / pipelines.name).write_text("\n".join(
        line for line in pipelines.read_text().splitlines() if not line.startswith("package ")))
    run(stage, "javac", "-encoding", "UTF-8", "-d", "classes", "Graphics3D.java", pipelines.name)
    run(stage, "java", "-cp", "classes", "Graphics3D", "scenes.bin",
        "inputs.bin", "java-reference.bin", "initials.bin")


def parse_probes(output, names):
    records = {}
    for line in output.splitlines():
        if line.startswith("A2_BACKUP "):
            _, name, *fields = line.split()
            require(name not in records, f"duplicate case: {name}")
            records[name] = {key: int(value) for key, value in (f.split("=", 1) for f in fields)}
    require(list(records) == names, f"incomplete/misordered probe telemetry:\n{output}")
    return records


def verify(stage, scene_list, modes, fused):
    init = (stage / "initials.bin").read_bytes()
    names = [c["name"] for c, _, _ in scene_list]
    clean_skips = set()
    ref_stream = None
    ref_raster = {}
    for mode in modes:
        label = f"fused={int(fused)} backup={mode}"
        env = os.environ.copy()
        env.update(M3G_A2_BACKUP_HOST_MODE=mode, ASAN_OPTIONS="detect_leaks=0:abort_on_error=1",
                   )
        env.pop("J2ME_M3G_HALF_FUSED", None)
        if fused:
            env["J2ME_M3G_HALF_FUSED"] = "1"
        output = run(stage, "./host", "inputs.bin", f"{mode}.bin", env=env)
        probes = parse_probes(output, names)
        data = (stage / f"{mode}.bin").read_bytes()
        entries = half.parse_stream(data, len(scene_list))
        init_off, native_off = 0, 8
        for (c, rows, outcome), e in zip(scene_list, entries):
            name = c["name"]
            where = f"{label} {name}"
            p = probes[name]
            initial, end = gate.read_initial(init, init_off)
            size = end - init_off
            raw = data[native_off + 8:native_off + 8 + size]
            require(e["accepted"] == (outcome == "accept") and e["canaries"] == 1,
                    f"{where}: wrong acceptance or damaged canary: {e['accepted']}/{e['canaries']}")
            depth_on = c["depth_enabled"] and c["depth_test"] and c["depth_write"]
            cl, cr, _, _ = c.get("clip", (3, 21, 2, 12))
            cells = rows * (cr - cl)
            # A clean dry sweep removes the capture entirely; a late decline must
            # keep it, otherwise the rollback could not restore what it wrote.
            undo_on = fused and p["row_undo"] == 1
            skip = (fused and p["dry_skips"] >= 1) or undo_on
            if undo_on and outcome == "late":
                require(p["undo_rollbacks"] >= 1,
                        f"{where}: late decline did not replay the undo log: {p}")
            if undo_on and outcome == "accept":
                require(p["undo_cells"] > 0,
                        f"{where}: accepted submesh recorded no undo cells: {p}")
            packed = bool(rows) and mode == "packed" and not skip
            inject = bool(rows) and mode == "null" and not skip
            alloc = packed or inject
            expected = dict(packed=int(packed), legacy=int(bool(rows) and not packed and not skip),
                            allocation_failures=int(inject),
                            color_bytes=0 if skip else 4 * cells,
                            depth_bytes=0 if skip else 2 * cells * depth_on,
                            rollbacks=int(outcome == "late"),
                            nothrow_calls=int(alloc), nothrow_bytes=alloc * cells * (4 + 2 * depth_on),
                            injected=int(inject))
            if skip and not undo_on:
                require(outcome == "accept",
                        f"{where}: skipped the capture on a declining submesh")
            if skip and undo_on and outcome == "early":
                # An early decline wrote nothing, so the log is legitimately empty.
                require(p["undo_cells"] == 0 or p["undo_rollbacks"] >= 1,
                        f"{where}: early decline left unlogged writes: {p}")
            require(all(p[k] == v for k, v in expected.items()),
                    f"{where}: backup telemetry: expected {expected}, got {p}")
            calls, color, depth = (p[k] for k in ("calls", "color_writes", "depth_writes"))
            raster = {k: p[k] for k in ("calls", "color_writes", "depth_writes", "coordinates",
                                       "fused_halves", "fused_declines", "batch_fallbacks")}
            if mode == "scalar":
                ref_raster[name] = raster
            else:
                require(raster == ref_raster[name], f"{where}: raster counters changed: {raster}")
            if outcome == "accept":
                require(e["snap"]["pixels"] != initial["pixels"] and
                        (e["snap"]["depths"] != initial["depths"]) == depth_on,
                        f"{where}: accepted case did not exercise expected writes")
            else:
                require(raw == init[init_off:end],
                        f"{where}: rollback/decline changed framebuffer, depth, or 21 transients:"
                        f" dry_skips={p['dry_skips']} dry_rejects={p['dry_rejects']}"
                        f" halves={p['fused_halves']} declines={p['fused_declines']}"
                        f" fb={p['batch_fallbacks']} calls={p['calls']}")
            if outcome == "early":
                require(calls == color == depth == 0, f"{where}: guard allowed a commit")
            else:
                require(calls > 0 and color > 0 and (depth > 0) == depth_on,
                        f"{where}: missing committed color/depth writes: {raster}")
            require(p["coordinates"] == int(outcome == "late") and p["batch_fallbacks"] == 0 and
                    p["fused_halves"] == (calls if fused else 0) and
                    p["fused_declines"] == int(fused and outcome == "late"),
                    f"{where}: wrong half route or missing late Coordinate decline: {raster}")
            dry_on = os.environ.get("J2ME_M3G_A2_DRYRUN", "0") == "1"
            if fused and dry_on and outcome == "late":
                # The only sound way to skip the capture is for the dry sweep to
                # see the same decline before any write lands.
                require(p["dry_rejects"] >= 1,
                        f"{where}: late Coordinate decline was not caught by the dry sweep: {raster}")
            if fused and dry_on and outcome == "accept" and p["dry_skips"] >= 1:
                clean_skips.add(name)
            if name.startswith("late-") and depth_on:
                prefix = probes[name.replace("late-", "prefix-", 1)]
                # The later triangle can commit an empty half before its
                # visible half hits Coordinate. No extra writes may commit.
                require(calls >= prefix["calls"] and color == prefix["color_writes"] and
                        depth == prefix["depth_writes"],
                        f"{where}: writes differ from the first triangle alone: "
                        f"late={raster}, prefix={prefix}")
            if outcome == "late":
                print(f"{where}: committed halves={calls} color={color} depth={depth}; restored")
            init_off = end
            native_off += 8 + size + 16
        require(init_off == len(init) and native_off == len(data), f"{label}: extra snapshot data")
        if mode == "scalar":
            ref_stream = data
        else:
            require(data == ref_stream, f"{label}: full native stream differs from scalar reference")
        print(f"{label}: captures packed={sum(p['packed'] for p in probes.values())} "
              f"legacy={sum(p['legacy'] for p in probes.values())} "
              f"nulls={sum(p['injected'] for p in probes.values())}")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--sanitizers", action="store_true", help="use ASan + UBSan instead of -O2")
    args = ap.parse_args()
    scene_list = cases()
    with tempfile.TemporaryDirectory(prefix="m3g-a2-backup-", dir="/tmp") as tmp:
        stage = Path(tmp)
        stage_inputs(stage, scene_list)
        main_anchor = "int main(int argc, char** argv) {"
        call_anchor = "        bool accepted = m3g_submesh242::raster(triCid, gfx, app, texCoordsRef, vb, &arr(poolRef), m.triCount,"
        text = replace_one(gate.CPP.read_text(), main_anchor, ADAPTER + "\n" + main_anchor)
        text = replace_one(text, call_anchor, "        backup_case(out, name, m, gfxCid, app, texCoordsRef, vb, poolRef);\n"
                           "        continue;\n" + call_anchor)
        (stage / "host.cpp").write_text(text)
        flags = ["-O2"]
        if args.sanitizers:
            flags = ["-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                     "-fno-omit-frame-pointer", "-fno-pie", "-no-pie"]
        run(stage, "g++", "-std=c++17", "-fno-fast-math", "-ffp-contract=off", *flags,
            "-I", str(ROOT / "src"), "host.cpp", "-o", "host")
        for fused in (False, True):
            verify(stage, scene_list, ("scalar", "packed", "null"), fused)
    print(f"PASS: {len(scene_list)} HOST scenes; scalar vs packed vs allocation-null, both half routes;"
          )


if __name__ == "__main__":
    main()
