#!/usr/bin/env python3
"""A2 host gate: production native `_submesh242` raster vs the REAL Java
renderSubmesh raster loop.

No VM/emulator/game is built or run.  The Java oracle is extracted verbatim
from java/javax/microedition/m3g/Graphics3D.java (raster section of
renderSubmesh, renderTriangleHalf, TexturingMode, M3GMath helpers) and compiled
under `strictfp` together with the real Graphics3DPipelines singletons.  The
native side is tools/fixtures/m3g_submesh242_raster.cpp, which includes the
production headers and a fake VM, and calls m3g_submesh242::raster() directly.

Comparison is bit-exact on the full ARGB buffer, the full depth buffer and the
21 Java transients (paintPixel, deltaA/R/G/B, curS[4], curT[4], sL[4], tL[4]).
Mismatches are reported, never tolerated.  --negative-control corrupts one
native pixel bit in a copy and requires the comparator to reject it.
"""
import argparse
import hashlib
import json
import struct
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
GFX = ROOT / "java/javax/microedition/m3g/Graphics3D.java"
TEMPLATE = ROOT / "tools/fixtures/m3g_submesh242_raster.java.in"
CPP = ROOT / "tools/fixtures/m3g_submesh242_raster.cpp"
OUT_ROOT = ROOT / "build/m3g-submesh242-a2-20261109"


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


def named_method(text, anchor):
    start, end, body = method(text, anchor)
    return body


def extract():
    raw = GFX.read_bytes()
    text = raw.decode("utf-8")
    records = [{"source": "java/javax/microedition/m3g/Graphics3D.java",
                "source_sha256": sha(raw)}]

    start = text.index("\t\tif (renderableTriangles[0] == 0) { return; }")
    end = text.index("\n\t\tif (doAntiAlias)", start)
    raster = text[start:end]
    records.append({"artifact": "raster-section", "start_line": text.count("\n", 0, start) + 1,
                    "end_line": text.count("\n", 0, end) + 1, "verbatim_sha256": sha(raster.encode())})

    half = named_method(text, "private void renderTriangleHalf(")
    adaptations = []
    for old in ("_spanEnabled239()", "_rowEnabled240()"):
        assert half.count(old) == 1
        half = half.replace(old, "false")
        adaptations.append({"replace": old, "with": "false"})
    for anchor in ("if (nativeRows240 && _rasterHalf242(",
                   "if (nativeRows240 && _rasterRow240(",
                   "if (nativeSpans239 && (x == ixL"):
        s, e, block = method(half, anchor)
        half = half[:s] + half[e:]
        adaptations.append({"remove_native_block": anchor, "verbatim_sha256": sha(block.encode())})

    tex = text[text.index("interface TexturingMode"):].rstrip()
    assert tex.endswith("}"), "TexturingMode section must end with the class brace"
    tex = tex[:-1]  # drop the Graphics3D class closing brace; the fixture adds it
    for guard in ("if (_applyTexture238(invPw, x, y, 1)) { return; }",
                  "if (_applyTexture238(invPw, x, y, ACTIVE_TEXTURE_UNITS)) { return; }"):
        assert tex.count(guard) == 1
        tex = tex.replace(guard, "if (false) { return; }")
        adaptations.append({"replace": guard, "with": "if (false) { return; }"})

    helper = named_method(text, "public TextureFilter getTextureFilter(")
    helper += "\n" + named_method(text, "public TexturingMode getTexturingMode(")

    math_src = (ROOT / "java/javax/microedition/m3g/M3GMath.java").read_text()
    math_parts = []
    for anchor in ("public static float invSqrt(", "public static float sqrt(",
                   "public static int max(", "public static int min(",
                   "public static float exp(float", "public static final float fastReciprocal("):
        math_parts.append(named_method(math_src, anchor))
    math = "    static final float EPSILON = 0.0001f;\n" + "\n".join(math_parts)
    records.append({"math_sha256": sha(math.encode()), "parts": len(math_parts)})
    return {"raster": raster, "half": half, "tex": tex, "helper": helper, "math": math,
            "adaptations": adaptations, "records": records}


def fixture_java(ext):
    body = TEMPLATE.read_text()
    body = body.replace("    /* EXTRACTED_RASTER */", "\n".join("    " + l for l in ext["raster"].splitlines()))
    body = body.replace("    /* EXTRACTED_METHODS */", ext["half"] + "\n" + ext["helper"])
    body = body.replace("    /* EXTRACTED_TEXTURES */", ext["tex"])
    body = body.replace("/* EXTRACTED_MATH */", ext["math"])
    assert "/* EXTRACTED" not in body
    return body


def fixture_cpp():
    return CPP.read_text()


# ---------------------------------------------------------------------------
# Scene generation.  Screen-space coordinates are authored first and inverted
# through the production viewport formula so every triangle lands where the
# case intends: sx = x*vieww/2 + vieww/2, sy = -y*viewh/2 + viewh/2.
# ---------------------------------------------------------------------------
VIEWW, VIEWH = 20, 16


def ndc(sx, sy):
    # Production viewport: x' = x*vieww/2 + vieww/2, y' = -y*viewh/2 + viewh/2
    # (postTranslate(1,-1) is scaled by the preceding postScale).
    return ((sx - VIEWW * 0.5) / (VIEWW * 0.5), (VIEWH * 0.5 - sy) / (VIEWH * 0.5))


def tri(spec, units):
    """spec = [(sx,sy,z,invW,[(s,t),...],color) * 3]"""
    v, iw, tt, colors = [], [], [], []
    for (sx, sy, z, w, uvs, color) in spec:
        x, y = ndc(sx, sy)
        v += [x, y, z, 1.0]
        iw.append(w)
        colors.append(color)
    for u in range(units):
        for k in range(3):
            s, t = spec[k][4][u]
            tt += [s, t]
    return {"v": v, "invW": iw, "t": tt, "colors": colors}


T1 = [(4.0, 3.2, -0.0001, 1.0), (18.0, 4.8, -0.00012, 0.9), (11.0, 10.5, -0.00014, 0.7)]
T2 = [(3.5, 2.2, -0.0001, 1.1), (20.5, 11.2, -0.00013, 0.8), (6.5, 6.0, -0.00011, 1.2)]
T3 = [(5.0, 4.0, -0.0001, 1.0), (10.0, 7.0, -0.0001, 1.0), (15.0, 10.0, -0.0001, 1.0)]
T4 = [(5.0, -4.0, -0.0001, 1.0), (12.0, -3.0, -0.0001, 1.0), (8.0, -2.0, -0.0001, 1.0)]
T5 = [(5.0, 3.0, -0.0001, 1.0), (17.0, 6.0, -0.0001, 1.0), (6.0, 9.0, -0.0001, 1.0)]
T6 = [(2.0, 5.0, -0.0002, 0.6), (9.0, 5.6, -0.0002, 1.0), (15.0, 5.2, -0.0002, 0.5)]
T7 = [(7.0, 2.5, -0.00005, 1.0), (7.5, 6.0, -0.00005, 1.0), (8.0, 9.5, -0.00005, 1.0)]


def tex_spec(unit):
    if unit == 0:
        return {"mip_kind": 2, "filter_kind": 1, "wrap_kind": 0, "blend_kind": 8,
                "blend_color": 0x6B96C437, "mips": [(8, 8), (4, 4), (2, 2), (1, 1)]}
    return {"mip_kind": 1, "filter_kind": 0, "wrap_kind": 1, "blend_kind": 3,
            "blend_color": 0x40A03020, "mips": [(4, 4), (2, 2), (1, 1)]}


def tex_pixels(w, h, unit, level):
    alpha = [0, 64, 128, 255]
    out = []
    for y in range(h):
        for x in range(w):
            a = alpha[(x + 2 * y + unit + level) & 3]
            r = (x * 41 + level * 67 + unit * 23) & 255
            g = (y * 53 + level * 29 + unit * 37) & 255
            b = (x * 17 + y * 31 + level * 91 + unit * 11) & 255
            out.append((a << 24) | (r << 16) | (g << 8) | b)
    return out


def make_case(name, tris, units=0, fog=True, fog_mode=81, hints=0, perspective=True,
              depth_test=True, depth_write=True, color_write=True, blending=64,
              alpha_threshold=0.0, depth_units=0.0, depth_factor=0.0,
              curr_alpha=256, vertex_colors=True, def_color=0x80FFFFFF,
              near=1.0, far=10.0, depth_enabled=True):
    return {
        "name": name, "tris": tris, "units": units, "fog": fog, "fog_mode": fog_mode,
        "hints": hints, "perspective": perspective, "depth_test": depth_test,
        "depth_enabled": depth_enabled,
        "depth_write": depth_write, "color_write": color_write, "blending": blending,
        "alpha_threshold": alpha_threshold, "depth_units": depth_units,
        "depth_factor": depth_factor, "curr_alpha": curr_alpha,
        "vertex_colors": vertex_colors, "def_color": def_color, "near": near, "far": far,
        "fog_near": 1.0, "fog_far": 20.0, "fog_density": 0.27, "fog_color": 0x639BC4,
    }


def scenes():
    out = []
    col = [0xD08040C0, 0x40FFFFFF, 0xFF2040FF]
    uv = lambda k: (1.5 - 0.25 * k, -0.5 + 0.125 * k)
    out.append(make_case("linear-fog-3tris", [
        tri([(T1[i][0], T1[i][1], T1[i][2], T1[i][3], [uv(i) for k in range(1)], col[i]) for i in range(3)], 0),
        tri([(T5[i][0], T5[i][1], T5[i][2], T5[i][3], [uv(i) for k in range(1)], col[i]) for i in range(3)], 0),
        tri([(T3[i][0], T3[i][1], T3[i][2], T3[i][3], [uv(i) for k in range(1)], col[i]) for i in range(3)], 0),
        tri([(T4[i][0], T4[i][1], T4[i][2], T4[i][3], [uv(i) for k in range(1)], col[i]) for i in range(3)], 0),
    ]))
    out.append(make_case("exp-fog-mip-linear", [
        tri([(T2[i][0], T2[i][1], T2[i][2], T2[i][3], [uv(i), uv(i + 1)], col[i]) for i in range(3)], 2),
        tri([(T6[i][0], T6[i][1], T6[i][2], T6[i][3], [uv(i), uv(i + 1)], col[i]) for i in range(3)], 2),
        tri([(T7[i][0], T7[i][1], T7[i][2], T7[i][3], [uv(i), uv(i + 1)], [0x00401020, 0x80402010, 0xFF808080][i]) for i in range(3)], 2),
    ], units=2, fog_mode=82, curr_alpha=137, alpha_threshold=0.0, blending=66))
    out.append(make_case("dither-clamp-nomip-nodepth", [
        tri([(T5[i][0], T5[i][1], T5[i][2], T5[i][3], [uv(i + 2)], col[i]) for i in range(3)], 1),
        tri([(T1[i][0], T1[i][1], T1[i][2], T1[i][3], [uv(i + 2)], col[i]) for i in range(3)], 1),
    ], units=1, fog=False, hints=4, depth_test=False, perspective=False, blending=65,
        vertex_colors=False, def_color=0xA0C02040))
    out.append(make_case("two-unit-depthoffset", [
        tri([(T1[i][0], T1[i][1], T1[i][2], T1[i][3], [uv(i), uv(i + 1)], col[i]) for i in range(3)], 2),
        tri([(T2[i][0], T2[i][1], T2[i][2], T2[i][3], [uv(i), uv(i + 1)], col[i]) for i in range(3)], 2),
        tri([(T5[i][0], T5[i][1], T5[i][2], T5[i][3], [uv(i), uv(i + 1)], col[i]) for i in range(3)], 2),
    ], units=2, fog=True, depth_units=3.0, depth_factor=0.5, blending=66))
    mesh = []
    base = [(4.0 + 0.9 * i, 2.5 + 0.4 * ((i * 7) % 5)) for i in range(9)]
    for i in range(8):
        a = base[i]
        b = base[(i + 1) % 9]
        c = base[(i + 3) % 9]
        mesh.append(tri([(a[0], a[1], -0.0001 - 0.00001 * i, 1.0, [uv(i)], col[i % 3]),
                         (b[0], b[1], -0.0001 - 0.00001 * i, 0.9, [uv(i + 1)], col[(i + 1) % 3]),
                         (c[0], c[1] + 1.5, -0.0001 - 0.00001 * i, 1.1, [uv(i + 2)], col[(i + 2) % 3])], 1))
    out.append(make_case("multi-tri-mesh", mesh, units=1, fog_mode=82, curr_alpha=200,
                         alpha_threshold=0.1))
    # 3dperf1: alphaThreshold>0 must now decline (Java raster owns it); keep the
    # same multi-triangle geometry on the native path with threshold 0.
    out.append(make_case("multi-tri-mesh-alpha0", mesh, units=1, fog_mode=82, curr_alpha=200,
                         alpha_threshold=0.0))
    out.append(make_case("replace-blend-nofog", [
        tri([(T1[i][0], T1[i][1], T1[i][2], T1[i][3], [uv(i) for k in range(1)], col[i]) for i in range(3)], 0),
        tri([(T5[i][0], T5[i][1], T5[i][2], T5[i][3], [uv(i) for k in range(1)], col[i]) for i in range(3)], 0),
    ], fog=False, hints=4, blending=68, alpha_threshold=0.0, vertex_colors=True))
    out.append(make_case("dither-notex-nodepth", [
        tri([(T2[i][0], T2[i][1], T2[i][2], T2[i][3], [uv(i) for k in range(1)], [0x10203040, 0x50607080, 0x90A0B0C0][i]) for i in range(3)], 0),
        tri([(T6[i][0], T6[i][1], T6[i][2], T6[i][3], [uv(i) for k in range(1)], [0x10203040, 0x50607080, 0x90A0B0C0][i]) for i in range(3)], 0),
    ], fog=False, hints=4, perspective=False, depth_test=False, depth_write=False,
        blending=64, alpha_threshold=0.0, vertex_colors=True))
    # Production Snake subset: _drawTriangle must reject mip filtering even
    # without fog/dither.  The Java loop then uses integer-coordinate halves.
    for units in (1, 2):
        out.append(make_case("nofog-mip-%d-units" % units, [
            tri([(T1[i][0], T1[i][1], T1[i][2], T1[i][3],
                  [uv(i + u) for u in range(units)], col[i]) for i in range(3)], units),
            tri([(T5[i][0], T5[i][1], T5[i][2], T5[i][3],
                  [uv(i + u + 1) for u in range(units)], col[(i + 1) % 3]) for i in range(3)], units),
        ], units=units, fog=False, hints=0, blending=66))
    import copy
    disabled = copy.deepcopy(out[0])
    disabled["name"] = "explicit-depth-buffer-disabled"
    disabled["depth_enabled"] = False
    out.append(disabled)
    return out


def write_scene(path, case_list):
    buf = bytearray()
    buf += struct.pack(">II", 0x4D335232, len(case_list))
    for c in case_list:
        name = c["name"].encode()
        buf += struct.pack(">H", len(name)) + name
        units = c["units"]
        meta = [24, 14, 1, 1, 0, 0, VIEWW, VIEWH, 3, 21, 2, 12,
                c["hints"], c["curr_alpha"]]
        buf += struct.pack(">" + "I" * len(meta), *meta)
        buf += struct.pack(">ff", c["near"], c["far"])
        buf += struct.pack(">I", int(c["depth_enabled"]))
        buf += struct.pack(">7I", int(c["depth_test"]), int(c["depth_write"]), int(c["color_write"]),
                           c["blending"], struct.unpack(">I", struct.pack(">f", c["alpha_threshold"]))[0],
                           struct.unpack(">I", struct.pack(">f", c["depth_units"]))[0],
                           struct.unpack(">I", struct.pack(">f", c["depth_factor"]))[0])
        buf += struct.pack(">6I", int(c["fog"]), c["fog_mode"], c["fog_color"],
                           *[struct.unpack(">I", struct.pack(">f", x))[0]
                             for x in (c["fog_near"], c["fog_far"], c["fog_density"])])
        buf += struct.pack(">5I", int(c["perspective"]), units, int(units > 0),
                           int(c["vertex_colors"]), c["def_color"])
        buf += struct.pack(">I", len(c["tris"]))
        for t in c["tris"]:
            for f in t["v"]:
                buf += struct.pack(">f", f)
            for f in t["invW"]:
                buf += struct.pack(">f", f)
            for f in t["t"]:
                buf += struct.pack(">f", f)
            for x in t["colors"]:
                buf += struct.pack(">I", x & 0xFFFFFFFF)
        for u in range(units):
            spec = tex_spec(u)
            buf += struct.pack(">8I", spec["mip_kind"], spec["filter_kind"], spec["wrap_kind"], spec["wrap_kind"],
                               spec["blend_kind"], 0, spec["blend_color"], len(spec["mips"]))
            for (w, h) in spec["mips"]:
                buf += struct.pack(">II", w, h)
                for p in tex_pixels(w, h, u, spec["mips"].index((w, h))):
                    buf += struct.pack(">I", p & 0xFFFFFFFF)
    path.write_bytes(buf)


def run(cmd, cwd=None):
    p = subprocess.run(cmd, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if p.returncode != 0:
        raise SystemExit("command failed (%d): %s\n%s" % (p.returncode, " ".join(map(str, cmd)), p.stdout[-8000:]))
    return p.stdout


def read_snapshot(data, off):
    (rlen,) = struct.unpack_from(">I", data, off); off += 4
    pixels = list(struct.unpack_from(">" + "I" * rlen, data, off)); off += 4 * rlen
    (dlen,) = struct.unpack_from(">I", data, off); off += 4
    depths = list(struct.unpack_from(">" + "H" * dlen, data, off)); off += 2 * dlen
    (paint,) = struct.unpack_from(">I", data, off); off += 4
    deltas = list(struct.unpack_from(">4i", data, off)); off += 16
    arrays = []
    for _ in range(4):
        arrays.append(list(struct.unpack_from(">4f", data, off))); off += 16
    return {"pixels": pixels, "depths": depths, "paint": paint, "deltas": deltas,
            "arrays": arrays}, off


def read_initial(data, off):
    (rlen,) = struct.unpack_from(">I", data, off); off += 4
    pixels = list(struct.unpack_from(">" + "I" * rlen, data, off)); off += 4 * rlen
    (dlen,) = struct.unpack_from(">I", data, off); off += 4
    depths = list(struct.unpack_from(">" + "H" * dlen, data, off)); off += 2 * dlen
    (paint,) = struct.unpack_from(">I", data, off); off += 4
    deltas = struct.unpack_from(">4i", data, off); off += 16
    arrays = []
    for _ in range(4):
        arrays.append(struct.unpack_from(">4f", data, off)); off += 16
    return {"pixels": pixels, "depths": depths, "paint": paint, "deltas": deltas, "arrays": arrays}, off


def bits(f):
    return struct.unpack(">I", struct.pack(">f", f))[0]


def compare(java, native, label):
    findings = []
    if java["pixels"] != native["pixels"]:
        for i, (a, b) in enumerate(zip(java["pixels"], native["pixels"])):
            if a != b:
                findings.append("%s pixel[%d] java=0x%08x native=0x%08x" % (label, i, a, b))
                break
    if java["depths"] != native["depths"]:
        for i, (a, b) in enumerate(zip(java["depths"], native["depths"])):
            if a != b:
                findings.append("%s depth[%d] java=%d native=%d" % (label, i, a, b))
                break
    if java["paint"] != native["paint"]:
        findings.append("%s paintPixel java=0x%08x native=0x%08x" % (label, java["paint"], native["paint"]))
    names = ["deltaA", "deltaR", "deltaG", "deltaB"]
    for i, n in enumerate(names):
        if java["deltas"][i] != native["deltas"][i]:
            findings.append("%s %s java=%d native=%d" % (label, n, java["deltas"][i], native["deltas"][i]))
    anames = ["curS", "curT", "sL", "tL"]
    for a, n in enumerate(anames):
        for u in range(4):
            if bits(java["arrays"][a][u]) != bits(native["arrays"][a][u]):
                findings.append("%s %s[%d] java=%.9g(0x%08x) native=%.9g(0x%08x)" % (
                    label, n, u, java["arrays"][a][u], bits(java["arrays"][a][u]),
                    native["arrays"][a][u], bits(native["arrays"][a][u])))
    return findings


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--negative-control", action="store_true")
    ap.add_argument("--keep", action="store_true")
    args = ap.parse_args()

    stamp = time.strftime("%Y%m%d-%H%M%S")
    out = OUT_ROOT / ("run-" + stamp)
    out.mkdir(parents=True, exist_ok=True)

    ext = extract()
    (out / "extraction.json").write_text(json.dumps({
        "records": ext["records"], "adaptations": ext["adaptations"],
        "fixture_java_sha256": sha(fixture_java(ext).encode()),
        "fixture_cpp_sha256": sha(fixture_cpp().encode()),
    }, indent=2, sort_keys=True))

    java_dir = out / "java"
    java_dir.mkdir()
    (java_dir / "Graphics3D.java").write_text(fixture_java(ext))
    pipelines = (ROOT / "java/javax/microedition/m3g/Graphics3DPipelines.java").read_text()
    pipelines = "\n".join(l for l in pipelines.splitlines() if not l.startswith("package "))
    (java_dir / "Graphics3DPipelines.java").write_text(pipelines)

    cases = scenes()
    write_scene(out / "scenes.bin", cases)
    run(["javac", "-encoding", "UTF-8", "-d", str(out / "classes"),
         str(java_dir / "Graphics3D.java"), str(java_dir / "Graphics3DPipelines.java")])
    run(["java", "-cp", str(out / "classes"), "Graphics3D",
         str(out / "scenes.bin"), str(out / "inputs.bin"),
         str(out / "reference.bin"), str(out / "initials.bin")])
    run(["g++", "-std=c++17", "-O1", "-g", "-fno-fast-math", "-ffp-contract=off",
         "-I", str(ROOT / "src"), "-o", str(out / "native"),
         str(CPP)])
    run([str(out / "native"), str(out / "inputs.bin"), str(out / "native.bin")])

    ref = (out / "reference.bin").read_bytes()
    ini = (out / "initials.bin").read_bytes()
    nat = (out / "native.bin").read_bytes()
    (nmagic, ncases) = struct.unpack_from(">II", nat, 0)
    assert nmagic == 0x4D335232 and ncases == len(cases), (hex(nmagic), ncases)
    off_ref = off_ini = 0
    off_nat = 8
    findings = []
    expected_declines = 0
    transient_changes = 0
    pixels_changed = 0
    depth_changed = 0
    for i, c in enumerate(cases):
        j, off_ref = read_snapshot(ref, off_ref)
        ini_case, off_ini = read_initial(ini, off_ini)
        accepted, canaries = struct.unpack_from(">II", nat, off_nat); off_nat += 8
        n, off_nat = read_snapshot(nat, off_nat)
        d1, c1, d2, c2 = struct.unpack_from(">4I", nat, off_nat); off_nat += 16
        if accepted == 1:
            if not d1 or not c1:
                findings.append("%s: colour-write-off decline probe failed (decline=%d clean=%d)" % (c["name"], d1, c1))
            if not d2 or not c2:
                findings.append("%s: mid-stage decline/rollback probe failed (decline=%d clean=%d)" % (c["name"], d2, c2))
        if c["alpha_threshold"] > 0.0:
            # 3dperf1 safety decline: native must refuse before touching pixels.
            if accepted == 1:
                findings.append("%s: alphaThreshold>0 was accepted (expected decline)" % c["name"])
            elif n["pixels"] != ini_case["pixels"]:
                findings.append("%s: declined but native touched pixels" % c["name"])
            else:
                expected_declines += 1
            continue
        if accepted != 1:
            findings.append("%s: native declined the raster path" % c["name"])
            continue
        if canaries != 1:
            findings.append("%s: fake-VM array canaries destroyed" % c["name"])
        f = compare(j, n, c["name"])
        findings += f
        if j["pixels"] != ini_case["pixels"]:
            pixels_changed += 1
        transients = [j["paint"], *j["deltas"], *[bits(v) for a in j["arrays"] for v in a]]
        old = [ini_case["paint"], *ini_case["deltas"], *[bits(v) for a in ini_case["arrays"] for v in a]]
        if transients != old:
            transient_changes += 1
        if j["pixels"] == ini_case["pixels"] and transients == old:
            findings.append("%s: scene is vacuous (neither pixels nor transients changed)" % c["name"])
        if j["depths"] != ini_case["depths"]:
            depth_changed += 1
            if not (c["depth_enabled"] and c["depth_test"] and c["depth_write"]):
                findings.append("%s: depth changed while depth writes are disabled" % c["name"])
    if pixels_changed == 0:
        findings.append("oracle produced no pixel change in any case; gate would be vacuous")
    if transient_changes == 0:
        findings.append("oracle produced no transient change in any case; gate would be vacuous")
    if depth_changed == 0:
        findings.append("oracle produced no depth writes; depth validation would be vacuous")

    # Exact-buffer assertions on the Java side itself.
    for c in cases:
        if not c["fog"] and not (c["hints"] & 4):
            # New acceptance is restricted to known mip-filtered textures;
            # BASE_LEVEL-only scenes must continue using _drawTriangle.
            if not c["units"] or not any(tex_spec(u)["mip_kind"] in (1, 2)
                                         for u in range(c["units"])):
                findings.append("%s: scene has no proven original native decline" % c["name"])

    conclusion = "BIT_EXACT" if not findings else "MISMATCH"
    result = {
        "conclusion": conclusion,
        "cases": len(cases),
        "pixels_changed_cases": pixels_changed,
        "depth_changed_cases": depth_changed,
        "scene_depth_enabled_explicit": True,
        "production_bridge_argument_kinds": {"owner": "Triangle", "texture_coords": "[[F", "viewport": "Graphics3D.tr"},
        "transient_changed_cases": transient_changes,
        "findings": findings,
        "output": str(out),
    }

    if args.negative_control:
        corrupt = bytearray(nat)
        (accepted,) = struct.unpack_from(">I", corrupt, 8)
        assert accepted == 1
        pix_start = 8 + 8 + 4
        p = struct.unpack_from(">I", corrupt, pix_start)[0]
        struct.pack_into(">I", corrupt, pix_start, p ^ 1)
        # Re-parse the corrupted stream to prove the comparator notices it.
        off2 = 8
        accepted, canaries = struct.unpack_from(">II", corrupt, off2); off2 += 8
        n2, _ = read_snapshot(corrupt, off2)
        j0 = read_snapshot(ref, 0)[0]
        detected = bool(compare(j0, n2, "negative-control"))
        result["negative_control_detected"] = detected
        if not detected:
            findings.append("negative control was NOT detected")
            conclusion = "MISMATCH"

    (out / "results.json").write_text(json.dumps(result, indent=2, sort_keys=True))
    print("A2 gate output: %s" % out)
    print("cases=%d pixels_changed=%d transients_changed=%d" % (len(cases), pixels_changed, transient_changes))
    if args.negative_control:
        print("negative_control_detected=%s" % result.get("negative_control_detected"))
    if findings:
        print("CONCLUSION: MISMATCH (%d finding(s))" % len(findings))
        for f in findings[:20]:
            print("  " + f)
        return 1
    print("CONCLUSION: BIT_EXACT on ARGB + depth + 21 transients for %d accepted cases; %d alphaThreshold>0 case(s) declined untouched as required" % (len(cases) - expected_declines, expected_declines))
    return 0


if __name__ == "__main__":
    sys.exit(main())
