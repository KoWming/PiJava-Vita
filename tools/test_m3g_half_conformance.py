#!/usr/bin/env python3
"""Bounded HOST old-half vs independently executed production-Java oracle.

No VM/SDK/emulator/game is built or run. Outputs and exact source-extraction
provenance live only in ignored build/m3g-half-conformance-20261107/run-*.
A current-production mismatch is a retained finding, never an oracle tolerance.
"""
import argparse
import hashlib
import json
import re
import struct
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tools/fixtures/m3g_half_conformance.java.in"
CPP = ROOT / "tools/fixtures/m3g_half_conformance.cpp"
JAVA_ROOT = ROOT / "java/javax/microedition/m3g"


def sha(data):
    return hashlib.sha256(data).hexdigest()


def method(text, anchor):
    start = text.index(anchor)
    brace = text.index("{", start)
    depth = 1
    pos = brace + 1
    while depth:
        depth += (text[pos] == "{") - (text[pos] == "}")
        pos += 1
    return start, pos, text[start:pos]


def extract(out):
    records = []
    sources = {}

    def source(name):
        path = JAVA_ROOT / name
        raw = path.read_bytes()
        sources[str(path.relative_to(ROOT))] = sha(raw)
        return raw.decode("utf-8")

    def take(text, source_name, anchor):
        start, end, body = method(text, anchor)
        records.append({"source": "java/javax/microedition/m3g/" + source_name,
                        "anchor": anchor, "start_character": start, "end_character_exclusive": end,
                        "start_line": text.count("\n", 0, start) + 1,
                        "end_line": text.count("\n", 0, end) + 1,
                        "verbatim_sha256": sha(body.encode())})
        return body

    gfx = source("Graphics3D.java")
    half = take(gfx, "Graphics3D.java", "private void renderTriangleHalf(")
    adaptations = []
    for old in ("_spanEnabled239()", "_rowEnabled240()"):
        assert half.count(old) == 1
        half = half.replace(old, "false")
        adaptations.append({"replace": old, "with": "false", "count": 1})
    # Capture the ORIGINAL bridge arguments after the ORIGINAL Java preparation.
    # The capture serializes only; it does not modify any numerical oracle state.
    s, e, native_half = method(half, "if (nativeRows240 && _rasterHalf242(")
    args_start = native_half.index("_rasterHalf242(") + len("_rasterHalf242(")
    args_end = native_half.index("))\n")
    args = native_half[args_start:args_end]
    half = half[:s] + "captureHalf(" + args + ");" + half[e:]
    adaptations.append({"remove_native_block": "_rasterHalf242", "replacement": "captureHalf(original arguments);", "original_sha256": sha(native_half.encode())})
    for anchor in ("if (nativeRows240 && _rasterRow240(", "if (nativeSpans239 && (x == ixL"):
        s, e, block = method(half, anchor)
        half = half[:s] + half[e:]
        adaptations.append({"remove_native_block": anchor, "original_sha256": sha(block.encode())})
    helpers = ["private final Graphics3DPipelines.CompositingBlender getCompositingBlender(",
               "private final Graphics3DPipelines.TextureBlender getTextureBlender(",
               "public Graphics3DPipelines.TextureWrapper getCoordWrapper(",
               "public Graphics3DPipelines.MipmapMode getMipmapMode(",
               "public TexturingMode getTexturingMode(",
               "public TextureFilter getTextureFilter("]
    methods = half + "\n" + "\n".join(take(gfx, "Graphics3D.java", a) for a in helpers)
    start = gfx.index("interface TexturingMode {")
    end = gfx.rindex("\n}")
    textures = gfx[start:end]
    records.append({"source": "java/javax/microedition/m3g/Graphics3D.java", "anchor": "interface TexturingMode through TextureFilters",
                    "start_character": start, "end_character_exclusive": end, "start_line": gfx.count("\n", 0, start)+1,
                    "end_line": gfx.count("\n", 0, end)+1, "verbatim_sha256": sha(textures.encode())})
    for count in ("1", "ACTIVE_TEXTURE_UNITS"):
        old = f"if (_applyTexture238(invPw, x, y, {count})) {{ return; }}"
        assert textures.count(old) == 1
        textures = textures.replace(old, "")
        adaptations.append({"remove_native_guard": old, "count": 1})
    assert not re.search(r"_(?:raster|applyTexture|rowEnabled|spanEnabled)\w*\(", methods + textures)
    math = source("M3GMath.java")
    maths = "\n".join(take(math, "M3GMath.java", a) for a in ("public static float exp(float val)", "public static final float fastReciprocal(float x)"))
    tex = source("Texture2D.java")
    accessors = "\n".join(take(tex, "Texture2D.java", a) for a in ("public int getBlendColor()", "public Image2D getImage()", "public final Image2D getImageForLOD(int lod)"))
    wrapper = FIXTURE.read_text()
    for key, val in (("METHODS", methods), ("TEXTURES", textures), ("MATH", maths), ("TEXTURE_ACCESSORS", accessors)):
        marker = "/* EXTRACTED_" + key + " */"
        assert wrapper.count(marker) == 1
        wrapper = wrapper.replace(marker, val)
    (out / "Graphics3D.java").write_text(wrapper)
    pipelines = source("Graphics3DPipelines.java")
    assert pipelines.count("package javax.microedition.m3g;") == 1
    (out / "Graphics3DPipelines.java").write_text(pipelines.replace("package javax.microedition.m3g;", ""))
    adaptations.append({"source": "Graphics3DPipelines.java", "replace": "package javax.microedition.m3g;", "with": "", "count": 1})
    return {"reference_marker": "java-pure-scanline-source-extract-v1", "source_sha256": sources, "extractions": records,
            "adaptations": adaptations, "fixture_sha256": sha(FIXTURE.read_bytes()), "adapter_sha256": sha(CPP.read_bytes()),
            "host_adapter_notes": ["Default-package strictfp fixture, typed field/array holders and primitive accessors only; no C++ algorithm is used in Java.",
                                   "Original half edge preparation, scalar loop, texel/filter/LOD/packed blend/fog math and source helper factories execute on ordinary host JVM.",
                                   "Textures and manually supplied valid mip image arrays are synthetic tagged inputs; mipmap generation and full renderSubmesh/transform/triangle assembly are not covered.",
                                   "The input capture is at the removed half native-call site, serializing original Java bridge arguments/shared fields without mutating oracle state.",
                                   "Second native invocation keeps its own target/depth/paint/curS/curT from first invocation; it receives new render preparation fields, not oracle target output.",
                                   "Private delta/curS/sL endpoint equality is diagnostic only, because existing native half intentionally does not publish all Java DDA transients.",
                                   "Image2D.getWidth host accessor increments a fixture-only level-tag counter; it still returns the unmodified source field. This traces the actual source filter's selected images, not a predicted C++ LOD.",
                                   "Physical target margins are independently checked against initial.bin outside W24/origin(1,1)/clipX[3,21)/clipY[2,6), and all adapter arrays have four prefix/suffix canary elements."]}


def run(command, out, stem, timeout=30):
    p = subprocess.run([str(x) for x in command], cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=timeout)
    (out / (stem + ".stdout.txt")).write_bytes(p.stdout)
    (out / (stem + ".stderr.txt")).write_bytes(p.stderr)
    if p.returncode:
        raise RuntimeError(f"{stem}: exit {p.returncode}\n" + p.stderr.decode(errors="replace")[-5000:])
    return p.stdout.decode()


class Snapshots:
    def __init__(self, path):
        self.data = path.read_bytes()
        self.pos = 0

    def get(self, fmt):
        size = struct.calcsize(fmt)
        val = struct.unpack_from(fmt, self.data, self.pos)
        self.pos += size
        return val

    def snapshot(self):
        n, = self.get(">I")
        colors = list(self.get(">" + "I" * n))
        depth = list(self.get(">" + "h" * n))
        transient = list(self.get(">" + "I" * 21))
        return {"argb": colors, "depth": depth, "transient_raw": transient}


def compare(a, b):
    assert all(len(a[k]) == len(b[k]) for k in ("argb", "depth", "transient_raw"))
    return {key: [{"index": i, "java": x, "native": y} for i, (x, y) in enumerate(zip(a[key], b[key])) if x != y]
            for key in ("argb", "depth", "transient_raw")}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sanitize", action="store_true", help="compile the SAME production-header adapter under ASan+UBSan")
    parser.add_argument("--negative-control", action="store_true", help="also flip one output bit and prove exact comparator rejection")
    args = parser.parse_args()
    base = ROOT / "build/m3g-half-conformance-20261107"
    ignored = subprocess.run(["git", "-c", f"safe.directory={ROOT}", "check-ignore", str(base / "probe")], cwd=ROOT, capture_output=True)
    if ignored.returncode != 0:
        raise RuntimeError("Output directory must be git-ignored; refusing any output")
    base.mkdir(parents=True, exist_ok=True)
    out = Path(tempfile.mkdtemp(prefix="run-", dir=base))
    print("Conformance artifacts:", out, flush=True)
    (out / "driver.py").write_bytes(Path(__file__).read_bytes())
    (out / "host_adapter.cpp").write_bytes(CPP.read_bytes())
    manifest = extract(out)
    manifest["driver_sha256"] = sha((out / "driver.py").read_bytes())
    manifest["production_header_sha256"] = {p: sha((ROOT/p).read_bytes()) for p in ("src/m3g_texture238.h", "src/m3g_span239.h", "src/m3g_row240.h", "src/m3g_p1b_stats.h")}
    manifest["tools"] = {"javac": run(["javac", "-version"], out, "javac-version"), "java": run(["java", "-version"], out, "java-version"), "g++": run(["g++", "--version"], out, "g++-version")}
    (out / "extraction.json").write_text(json.dumps(manifest, ensure_ascii=False, indent=2))
    run(["javac", "-d", out, out / "Graphics3D.java", out / "Graphics3DPipelines.java"], out, "javac")
    java_log = run(["java", "-cp", out, "Graphics3D", out / "inputs.bin", out / "reference.bin", out / "initial.bin"], out, "java-reference")
    selected_levels = {}
    for name, pass_id, counts in re.findall(r"JAVA_LEVELS (\S+) pass=(\d+) selected=(\[[^\]]+\])", java_log):
        selected_levels[(name, pass_id)] = json.loads(counts)
    assert selected_levels, "No independently traced Java sample levels"
    flags = ["-std=c++17", "-O1", "-g", "-fno-fast-math", "-ffp-contract=off", "-I", ROOT / "src"]
    if args.sanitize:
        flags += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-fno-omit-frame-pointer"]
    manifest["compile_flags"] = [str(x) for x in flags]
    (out / "extraction.json").write_text(json.dumps(manifest, ensure_ascii=False, indent=2))
    run(["g++", *flags, out / "host_adapter.cpp", "-o", out / "host"], out, "g++")
    log = run([out / "host", out / "inputs.bin", out / "native.bin"], out, "native")
    ref, native = Snapshots(out / "reference.bin"), Snapshots(out / "native.bin")
    initial_stream = Snapshots(out / "initial.bin")
    results, first_accepted = [], None
    for line in log.splitlines():
        pieces = line.split()
        info = {k: v for k, v in (p.split("=", 1) for p in pieces[1:])}
        a, b = ref.snapshot(), native.snapshot()
        diffs = compare(a, b)
        if info["pass"] == "0":
            initial = initial_stream.snapshot()
        # Physical guard margins around both renders: W24, origin(1,1),
        # logical clip [3,21), y[2,6). Source fixture never admits other writes.
        canary_indices = [i for i in range(len(a["argb"]))
                          if not (2 <= i // 24 - 1 < 6 and 3 <= i % 24 - 1 < 21)]
        for key in ("argb", "depth"):
            assert all(a[key][i] == initial[key][i] == b[key][i] for i in canary_indices), "outside-clip/target canary write"
        assert info["guards"] == "1", line
        accepted = info["accepted"] == "1"
        if not accepted:
            assert info["no_write"] == "1", line
        if accepted and first_accepted is None:
            first_accepted = a, b
        results.append({"case": pieces[0], **info, "java_selected_lod_counts": selected_levels[(pieces[0], info["pass"])],
                        "outside_clip_canary_slots": len(canary_indices), "exact_color_depth_match": not diffs["argb"] and not diffs["depth"], "diffs": diffs})
    assert ref.pos == len(ref.data) and native.pos == len(native.data) and initial_stream.pos == len(initial_stream.data)
    assert any(sum(x["java_selected_lod_counts"][1:]) > 0 and x["case"].split("-", 2)[-1].split(":")[0] == "210" for x in results), "No actual non-base NEAREST mip sample"
    if args.negative_control:
        assert first_accepted
        a, b = first_accepted
        mutated = {k: list(v) for k, v in b.items()}
        mutated["argb"][0] ^= 1
        assert compare(a, mutated)["argb"], "Exact production-output comparator missed ARGB mutant"
        mutated = {k: list(v) for k, v in b.items()}
        mutated["depth"][0] ^= 1
        assert compare(a, mutated)["depth"], "Exact production-output comparator missed depth mutant"
    mismatches = [x for x in results if x["accepted"] == "1" and not x["exact_color_depth_match"]]
    unexpected_declines = [x for x in results if x["accepted"] == "0" and not x["case"].endswith(":8")]
    summary = {"reference_marker": manifest["reference_marker"], "renders": len(results), "accepted": sum(x["accepted"] == "1" for x in results),
               "declined_atomic": sum(x["accepted"] == "0" for x in results), "accepted_mismatch_renders": len(mismatches),
               "unexpected_decline_renders": len(unexpected_declines), "mip_samples_seen": max(int(x["mip_samples"]) for x in results),
               "negative_control": args.negative_control, "sanitized": args.sanitize,
               "status": "BASELINE_MISMATCH_RETAINED" if mismatches or unexpected_declines else "BOUNDED_CORPUS_MATCH", "results": results}
    (out / "results.json").write_text(json.dumps(summary, indent=2))
    (out / "README.md").write_text("# Independent old-half conformance\n\n" +
        "Reference: independently executed source-extracted Java scanline; native: actual production texture238/span239/row240.\n\n" +
        "Extraction hashes, source ranges and all bounded adaptations: extraction.json. Complete initial/checkpoint inputs: inputs.bin; all ARGB/signed-short depth and diagnostic DDA transients: reference.bin/native.bin. Results include exact index/value differences, no tolerance.\n\n" +
        "Second render retains the native's own first target/depth and observable paint/cur state. Private DDA endpoint equality is NOT required. Current baseline mismatches, if any, are findings, not permission to edit production.\n\n" +
        "Synthetic tagged mip levels test selection/sampling, not mip generation, M3G transforms/triangle assembly, full JSR184 compliance, actual game coverage or performance. No VM/SDK/emulator/game/RMS activity.\n\n" +
        json.dumps({k: v for k, v in summary.items() if k != "results"}, indent=2) + "\n")
    print(json.dumps({k: v for k, v in summary.items() if k != "results"}, indent=2))
    return 1 if mismatches or unexpected_declines else 0


if __name__ == "__main__":
    raise SystemExit(main())
