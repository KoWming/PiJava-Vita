#!/usr/bin/env python3
"""A1 host conformance gate: production Java fromVertAndTris vs native submesh.

No VM, emulator, or game is built.  The Java side is the real Triangle.java
(and its real fallbacks) compiled from a full package copy with every native
method stubbed to force the Java path.  The native side is the production
src/m3g_submesh242.h compiled into a fake-VM host fixture.  Every Triangle
field that the unchanged raster loop consumes is compared bit-for-bit.
"""
import argparse
import hashlib
import json
import random
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
OUT_BASE = ROOT / "build/m3g-submesh242-a1-20261109"
CPP = ROOT / "tools/fixtures/m3g_submesh242.cpp"
HEADER = ROOT / "src/m3g_submesh242.h"
JAVA_M3G = ROOT / "java/javax/microedition/m3g"
LC_DUI = ROOT / "java/javax/microedition/lcdui"
sys.path.insert(0, str(ROOT / "tools"))
from test_m3g_half_conformance import method, sha  # noqa: E402

NATIVE_RE = re.compile(
    r"((?:(?:private|public|protected|static|final)\s+)*)native\s+"
    r"(\w+(?:\[\])?)\s+(\w+)\s*\(([^;]*?)\)\s*;", re.S)


def run(command, out, stem, timeout=120):
    p = subprocess.run([str(x) for x in command], cwd=ROOT,
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                       timeout=timeout)
    (out / (stem + ".stdout.txt")).write_bytes(p.stdout)
    (out / (stem + ".stderr.txt")).write_bytes(p.stderr)
    if p.returncode:
        raise RuntimeError(f"{stem}: exit {p.returncode}\n" +
                           p.stderr.decode(errors="replace")[-8000:])
    return p.stdout.decode(errors="replace")


def jni_type(java_type):
    t = java_type.strip()
    if t.endswith("[]"):
        return "[" + jni_type(t[:-2])
    base = t.split("<", 1)[0]
    prim = {"float": "F", "int": "I", "boolean": "Z", "double": "D",
            "long": "J", "byte": "B", "short": "S", "char": "C"}
    if base in prim:
        return prim[base]
    return "Ljavax/microedition/m3g/" + base + ";"


def bridge_check():
    tri = (JAVA_M3G / "Triangle.java").read_text()
    m = re.search(r"static\s+native\s+boolean\s+_submesh242\s*\(([^;]*?)\)\s*;",
                  tri, re.S)
    if not m:
        raise AssertionError("_submesh242 declaration missing")
    args = [a.strip() for a in m.group(1).split(",")]
    expected = "(" + "".join(jni_type(a.rsplit(None, 1)[0]) for a in args) + ")Z"
    bridge = (ROOT / "src/runtime/midp_bridge.inc").read_text()
    b = re.search(r'name=="_submesh242"\s*&&\s*m->desc=="([^"]+)"', bridge)
    if not b:
        raise AssertionError("_submesh242 bridge entry missing")
    actual = b.group(1)
    if actual != expected:
        raise AssertionError(
            f"_submesh242 descriptor mismatch: java={expected} bridge={actual}")
    return {"descriptor": expected, "args": len(args)}


def provenance(out):
    gfx = (JAVA_M3G / "Graphics3D.java").read_text()
    tri = (JAVA_M3G / "Triangle.java").read_text()
    recs = []
    for text, name, anchor in (
            (tri, "Triangle.java", "public static final Triangle[] fromVertAndTris("),
            (gfx, "Graphics3D.java",
             "for (int tri_id = 0; tri_id < renderableTriangles[0]; tri_id++)")):
        start, end, body = method(text, anchor)
        recs.append({
            "source": "java/javax/microedition/m3g/" + name,
            "anchor": anchor,
            "start_line": text.count("\n", 0, start) + 1,
            "end_line": text.count("\n", 0, end) + 1,
            "verbatim_sha256": sha(body.encode()),
        })
        if name == "Graphics3D.java":
            for token in ("xA(", "wC(", "iwA(", "iwC(", "sA(", "tC(",
                          "colorA(", "colorC("):
                if token not in body:
                    raise AssertionError("raster loop does not consume " + token)
    recs.append({
        "production_files": {
            str(p.relative_to(ROOT)): sha(p.read_bytes())
            for p in (HEADER, CPP, JAVA_M3G / "Triangle.java",
                      JAVA_M3G / "Graphics3D.java",
                      ROOT / "src/runtime/midp_bridge.inc")
        }
    })
    return recs


def ident16():
    return [1.0, 0.0, 0.0, 0.0,
            0.0, 1.0, 0.0, 0.0,
            0.0, 0.0, 1.0, 0.0,
            0.0, 0.0, 0.0, 1.0]


def base(name, **kw):
    n = kw.get("n", 3)
    c = {
        "name": name,
        "n": n,
        "units": 1,
        "vert": [0.0, 0.0, 0.0, 1.0,
                 1.0, 0.0, 0.0, 1.0,
                 0.0, 1.0, 0.0, 1.0],
        "texc": [[0.0, 0.0, 1.0, 0.0, 0.0, 1.0, 0.0, 1.0, 1.0, 1.0, 0.0, 1.0],
                 None, None, None],
        "colors": None,
        "default_color": 0xFFFFFFFF,
        "normals": None,
        "material": {"ambient": 0x00333333, "diffuse": 0xFFCCCCCC,
                     "specular": 0x00000000, "emissive": 0x00000000,
                     "shininess": 0.0, "tracking": False},
        "lights": [],
        "lp": [], "ld": [], "eye": [0.0, 0.0, 0.0, 1.0] * n,
        "matrix": ident16(),
        "tris": [0, 1, 2],
        "cull": 162, "clockwise": False, "perspective": False, "aa": False,
        "shade": 165, "two_side": False, "local": False, "scope": -1,
        "short_pool": False, "decline": False, "reason": "",
    }
    c.update(kw)
    return c


def light(rendering=True, scope=-1, mode=129, color=0x00FFFFFF,
          intensity=1.0, constant=1.0, linear=0.0, quadratic=0.0,
          cutoff=0.5, exponent=8.0):
    return {"rendering": rendering, "scope": scope, "mode": mode,
            "color": color, "intensity": intensity, "constant": constant,
            "linear": linear, "quadratic": quadratic,
            "cutoff": cutoff, "exponent": exponent}


def cases():
    cs = []
    cs.append(base("basic_tri", cull=162, texc=[None, None, None, None],
                   units=0))
    # Deliberate cull directions: this winding is back-facing for CULL_BACK.
    back = base("cull_back", vert=[0.0, 0.0, 0.0, 1.0,
                                   0.0, 1.0, 0.0, 1.0,
                                   1.0, 0.0, 0.0, 1.0],
                tris=[0, 1, 2], cull=160, texc=[None] * 4, units=0)
    cs.append(back)
    cs.append(base("cull_front", cull=161, texc=[None] * 4, units=0))
    cs.append(base("cull_none", cull=162, texc=[None] * 4, units=0))
    cs.append(base("frustum_reject",
                   vert=[2.0, 0.0, 0.0, 1.0, 3.0, 0.0, 0.0, 1.0,
                         4.0, 1.0, 0.0, 1.0],
                   tris=[0, 1, 2], cull=162, texc=[None] * 4, units=0))
    cs.append(base("near_clip_decline",
                   vert=[0.0, 0.0, -2.0, 1.0, 1.0, 0.0, 0.0, 1.0,
                         0.0, 1.0, 0.0, 1.0],
                   decline=True, reason="near_clip"))
    cs.append(base("nonfinite_decline",
                   vert=[float("inf"), 0.0, 0.0, 1.0, 1.0, 0.0, 0.0, 1.0,
                         0.0, 1.0, 0.0, 1.0],
                   decline=True, reason="non_finite"))
    cs.append(base("aa_decline", aa=True, decline=True, reason="aa"))
    cs.append(base("units5_decline", units=5,
                   texc=[[0.0] * 12] * 4, decline=True,
                   reason="texture_units"))
    cs.append(base("shortpool_decline", short_pool=True, decline=True,
                   reason="pool_short"))

    # Lighting, colours, normals, and material variants.
    lit = base("lighting_smooth", cull=162, texc=[None] * 4, units=0,
               normals=(1, [0, 0, 127] * 3),
               material={"ambient": 0x00202020, "diffuse": 0xFF808080,
                         "specular": 0x00404040, "emissive": 0x00000000,
                         "shininess": 32.0, "tracking": False},
               lights=[light()], lp=[0.0, 0.0, 1.0, 1.0],
               ld=[0.0, 0.0, -1.0, 0.0], perspective=True)
    cs.append(lit)
    cs.append(base("lighting_flat_2", cull=162, texc=[None] * 4, units=0,
                   normals=(2, [0, 0, 100] * 3),
                   material={"ambient": 0x00101010, "diffuse": 0xFF909090,
                             "specular": 0x00303030, "emissive": 0x00080808,
                             "shininess": 8.0, "tracking": False},
                   lights=[light(mode=129, color=0x00FF8040),
                           light(mode=130, color=0x004080FF)],
                   lp=[0.0, 0.0, 2.0, 1.0, 1.0, 1.0, 2.0, 1.0],
                   ld=[0.0, 0.0, -1.0, 0.0, -1.0, -1.0, -1.0, 0.0],
                   shade=164, perspective=True))
    cs.append(base("lighting_tracking", cull=162, texc=[None] * 4, units=0,
                   colors=(4, [10, 20, 30, 255, 40, 50, 60, 128,
                               70, 80, 90, 0]),
                   normals=(1, [0, 0, 127] * 3),
                   material={"ambient": 0x00202020, "diffuse": 0xFF808080,
                             "specular": 0x00404040, "emissive": 0x00000000,
                             "shininess": 16.0, "tracking": True},
                   lights=[light()], lp=[0.0, 0.0, 1.0, 1.0],
                   ld=[0.0, 0.0, -1.0, 0.0], perspective=True))
    cs.append(base("lighting_scope_mismatch", cull=162, texc=[None] * 4,
                   units=0, normals=(1, [0, 0, 127] * 3),
                   material={"ambient": 0x00202020, "diffuse": 0xFF808080,
                             "specular": 0x00000000, "emissive": 0x00000000,
                             "shininess": 0.0, "tracking": False},
                   lights=[light(scope=1)], lp=[0.0, 0.0, 1.0, 1.0],
                   ld=[0.0, 0.0, -1.0, 0.0], scope=2, perspective=True))
    cs.append(base("lighting_local", cull=162, texc=[None] * 4, units=0,
                   normals=(2, [0, 0, 127] * 3),
                   material={"ambient": 0x00202020, "diffuse": 0xFF808080,
                             "specular": 0x00000000, "emissive": 0x00000000,
                             "shininess": 0.0, "tracking": False},
                   lights=[light()], lp=[0.0, 0.0, 1.0, 1.0],
                   ld=[0.0, 0.0, -1.0, 0.0], local=True, perspective=True))
    cs.append(base("no_material", cull=162, texc=[None] * 4, units=0,
                   normals=(1, [0, 0, 127] * 3), material=None,
                   lights=[light()], lp=[0.0, 0.0, 1.0, 1.0],
                   ld=[0.0, 0.0, -1.0, 0.0]))
    cs.append(base("no_normals", cull=162, texc=[None] * 4, units=0,
                   normals=None, material={"ambient": 0x00202020,
                                           "diffuse": 0xFF808080,
                                           "specular": 0, "emissive": 0,
                                           "shininess": 0.0, "tracking": False},
                   lights=[light()], lp=[0.0, 0.0, 1.0, 1.0],
                   ld=[0.0, 0.0, -1.0, 0.0]))
    cs.append(base("no_lights", cull=162, texc=[None] * 4, units=0,
                   normals=(1, [0, 0, 127] * 3), lights=[]))
    cs.append(base("two_sided", cull=160, two_side=True,
                   vert=[0.0, 0.0, 0.0, 1.0, 0.0, 1.0, 0.0, 1.0,
                         1.0, 0.0, 0.0, 1.0],
                   tris=[0, 1, 2], normals=(1, [0, 0, 127] * 3),
                   material={"ambient": 0x00202020, "diffuse": 0xFF808080,
                             "specular": 0, "emissive": 0,
                             "shininess": 0.0, "tracking": False},
                   lights=[light()], lp=[0.0, 0.0, 1.0, 1.0],
                   ld=[0.0, 0.0, -1.0, 0.0], perspective=True))

    # Texture units and colour components.
    cs.append(base("tex_1unit", units=1, cull=162))
    cs.append(base("tex_4units", units=4, cull=162,
                   texc=[[0.0, 0.0, 1.0, 0.0, 0.0, 1.0, 0.0, 1.0,
                          1.0, 1.0, 0.0, 1.0],
                         [1.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0,
                          1.0, 1.0, 0.0, 1.0],
                         [0.0, 0.0, 0.0, 0.0, 1.0, 1.0, 0.0, 1.0,
                          0.0, 1.0, 0.0, 1.0],
                         [0.5, 0.5, 1.0, 0.5, 0.5, 1.0, 0.0, 1.0,
                          0.5, 0.0, 0.5, 1.0]], perspective=True))
    cs.append(base("tex_some_null", units=3, cull=162,
                   texc=[[0.0, 0.0, 1.0, 0.0, 0.0, 1.0, 0.0, 1.0,
                          1.0, 1.0, 0.0, 1.0], None,
                         [1.0, 1.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0,
                          1.0, 0.0, 0.0, 1.0], None], perspective=True,
                   decline=True, reason="null_texture_unit"))
    cs.append(base("tex0_null", units=2, cull=162,
                   texc=[None, [0.0, 0.0, 1.0, 0.0, 0.0, 1.0, 0.0, 1.0,
                               1.0, 1.0, 0.0, 1.0], None, None]))
    cs.append(base("colors_3", cull=162, texc=[None] * 4, units=0,
                   colors=(3, [1, 2, 3, 4, 5, 6, 7, 8, 9]),
                   default_color=0xFF112233))
    cs.append(base("colors_4", cull=162, texc=[None] * 4, units=0,
                   colors=(4, [255, 0, 0, 255, 0, 255, 0, 128,
                               0, 0, 255, 0])))

    # Strip reuse, degenerates, empty, all-culled, mixed.
    cs.append(base("strip_reuse", n=6, cull=162,
                   vert=[0.0, 0.0, 0.0, 1.0, 1.0, 0.0, 0.0, 1.0,
                         0.0, 1.0, 0.0, 1.0, 1.0, 1.0, 0.0, 1.0,
                         2.0, 0.0, 0.0, 1.0, 2.0, 1.0, 0.0, 1.0],
                   texc=[None] * 4, units=0,
                   colors=(4, [255, 0, 0, 255, 0, 255, 0, 255,
                               0, 0, 255, 255, 255, 255, 0, 255,
                               255, 0, 255, 255, 0, 255, 255, 255]),
                   tris=[0, 1, 2, 2, 1, 3, 2, 3, 4, 4, 3, 5]))
    cs.append(base("degenerate", n=4, cull=162, texc=[None] * 4, units=0,
                   vert=[0.0, 0.0, 0.0, 1.0, 1.0, 0.0, 0.0, 1.0,
                         0.0, 1.0, 0.0, 1.0, 2.0, 2.0, 0.0, 1.0],
                   tris=[0, 0, 1, 0, 1, 1, 0, 1, 2]))
    cs.append(base("empty", n=3, cull=162, texc=[None] * 4, units=0,
                   tris=[]))
    cs.append(base("all_culled", cull=160,
                   vert=[0.0, 0.0, 0.0, 1.0, 0.0, 1.0, 0.0, 1.0,
                         1.0, 0.0, 0.0, 1.0],
                   tris=[0, 1, 2], texc=[None] * 4, units=0))
    cs.append(base("mixed_cull", n=4, cull=160,
                   vert=[0.0, 0.0, 0.0, 1.0, 1.0, 0.0, 0.0, 1.0,
                         0.0, 1.0, 0.0, 1.0, 1.0, 1.0, 0.0, 1.0],
                   tris=[0, 1, 2, 0, 2, 1], texc=[None] * 4, units=0))
    cs.append(base("perspective_off", units=2, cull=162,
                   texc=[[0.0, 0.0, 1.0, 0.0, 0.0, 1.0, 0.0, 1.0,
                          1.0, 1.0, 0.0, 1.0],
                         [1.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0,
                          1.0, 1.0, 0.0, 1.0], None, None],
                   perspective=False))

    # Seeded randomized case with lighting, colours, and two units.
    rng = random.Random(242)
    n = 6
    vert = []
    for i in range(n):
        w = 1.0 + 0.25 * i
        x = (rng.random() - 0.5) * 1.2 * w
        y = (rng.random() - 0.5) * 1.2 * w
        z = (rng.random() - 0.5) * 1.2 * w
        if z < -w + 0.25:
            z = -w + 0.25
        vert += [x, y, z, w]
    tex = []
    for _ in range(2):
        arr = []
        for i in range(n):
            arr += [rng.random(), rng.random(), rng.random(), 1.0]
        tex.append(arr)
    cs.append(base("seeded_random", n=n, units=2, cull=162,
                   vert=vert, texc=[tex[0], tex[1], None, None],
                   colors=(4, [rng.randrange(256) for _ in range(n * 4)]),
                   normals=(1, [rng.randrange(-128, 128) for _ in range(n * 3)]),
                   material={"ambient": 0x00202020, "diffuse": 0xFF808080,
                             "specular": 0x00404040, "emissive": 0x00000000,
                             "shininess": 24.0, "tracking": True},
                   lights=[light(mode=130, color=0x00FFFFFF),
                           light(mode=129, color=0x00808080)],
                   lp=[0.0, 0.0, 2.0, 1.0, 1.0, 1.0, 1.0, 1.0],
                   ld=[0.0, 0.0, -1.0, 0.0, -1.0, -1.0, -1.0, 0.0],
                   eye=[0.0, 0.0, 0.0, 1.0] * n,
                   tris=[0, 1, 2, 2, 3, 4, 1, 4, 5], perspective=True))
    return cs


def wstr(buf, s):
    b = s.encode("utf-8")
    assert len(b) < 65536
    buf += struct.pack(">H", len(b)) + b


def wf(buf, x):
    buf += struct.pack(">f", x)


def wi(buf, x):
    buf += struct.pack(">I", x & 0xFFFFFFFF)


def wb(buf, x):
    buf += struct.pack(">B", 1 if x else 0)


def write_inputs(out, cs):
    native = bytearray()
    native += struct.pack(">I", 0x4D335332) + struct.pack(">i", 1)
    native += struct.pack(">i", len(cs))
    java = bytearray()
    java += struct.pack(">I", 0x4D335332) + struct.pack(">i", 1)
    java_cases = [c for c in cs if not c["decline"]]
    java += struct.pack(">i", len(java_cases))

    def body(buf, c, with_decline):
        wstr(buf, c["name"])
        if with_decline:
            wb(buf, c["decline"])
        wi(buf, c["n"])
        wi(buf, c["units"])
        for x in c["vert"]:
            wf(buf, x)
        for u in range(4):
            arr = c["texc"][u] if u < len(c["texc"]) else None
            wb(buf, arr is not None)
            if arr is not None:
                for x in arr:
                    wf(buf, x)
        if c["colors"] is None:
            wb(buf, 0)
            wi(buf, 0)
        else:
            comp, vals = c["colors"]
            wb(buf, 1)
            wi(buf, comp)
            for x in vals:
                buf += struct.pack(">B", x & 0xFF)
        wi(buf, c["default_color"] & 0xFFFFFFFF)
        if c["normals"] is None:
            wb(buf, 0)
            wi(buf, 0)
        else:
            typ, vals = c["normals"]
            wb(buf, 1)
            wi(buf, typ)
            for x in vals:
                wi(buf, x)
        mat = c["material"]
        wb(buf, mat is not None)
        if mat is None:
            for _ in range(4):
                wi(buf, 0)
            wf(buf, 0.0)
            wb(buf, 0)
        else:
            wi(buf, mat["ambient"])
            wi(buf, mat["diffuse"])
            wi(buf, mat["specular"])
            wi(buf, mat["emissive"])
            wf(buf, mat["shininess"])
            wb(buf, mat["tracking"])
        lights = c["lights"]
        wi(buf, len(lights))
        for l in lights:
            wb(buf, l["rendering"])
            wi(buf, l["scope"])
            wi(buf, l["mode"])
            wi(buf, l["color"])
            wf(buf, l["intensity"])
            wf(buf, l["constant"])
            wf(buf, l["linear"])
            wf(buf, l["quadratic"])
            wf(buf, l["cutoff"])
            wf(buf, l["exponent"])
        lp = c["lp"] if c["lp"] else [0.0] * (4 * len(lights))
        ld = c["ld"] if c["ld"] else [0.0] * (4 * len(lights))
        for x in lp:
            wf(buf, x)
        for x in ld:
            wf(buf, x)
        for x in c["eye"]:
            wf(buf, x)
        for x in c["matrix"]:
            wf(buf, x)
        wi(buf, len(c["tris"]) // 3)
        for x in c["tris"]:
            wi(buf, x)
        wi(buf, c["cull"])
        wb(buf, c["clockwise"])
        wb(buf, c["perspective"])
        wb(buf, c["aa"])
        wi(buf, c["shade"])
        wb(buf, c["two_side"])
        wb(buf, c["local"])
        wi(buf, c["scope"])
        wb(buf, c["short_pool"])

    for c in cs:
        body(native, c, True)
    for c in java_cases:
        body(java, c, False)
    (out / "native_cases.bin").write_bytes(native)
    (out / "java_cases.bin").write_bytes(java)
    return len(cs), len(java_cases)


def parse_output(path):
    data = Path(path).read_bytes()
    pos = 0

    def take(fmt):
        nonlocal pos
        n = struct.calcsize(fmt)
        v = struct.unpack_from(fmt, data, pos)
        pos += n
        return v

    magic, cases = take(">Ii")
    if magic != 0x4D33534F:
        raise AssertionError(f"bad output magic {magic:08x} in {path}")
    out = {}
    for _ in range(cases):
        ln, = take(">H")
        name = data[pos:pos + ln].decode()
        pos += ln
        accepted, renderable, no_write, count = take(">BiBI")
        recs = []
        for _ in range(count):
            v = list(take(">" + "f" * 12))
            iw = list(take(">" + "f" * 3))
            # Texture width is inferred by the caller, which knows units.
            recs.append({"v": v, "iw": iw, "t": [], "colors": [],
                         "sortZ": None, "hasVC": None,
                         "edges": None})
        out[name] = {"accepted": accepted, "renderable": renderable,
                     "no_write": no_write, "count": count, "recs": recs,
                     "raw_pos": pos}
    return out


def parse_output_units(path, unit_by_name):
    """Second pass: parse variable-width t[] using the case's unit count."""
    data = Path(path).read_bytes()
    pos = 0

    def take(fmt):
        nonlocal pos
        n = struct.calcsize(fmt)
        v = struct.unpack_from(fmt, data, pos)
        pos += n
        return v

    magic, cases = take(">Ii")
    if magic != 0x4D33534F:
        raise AssertionError(f"bad output magic {magic:08x}")
    out = {}
    for _ in range(cases):
        ln, = take(">H")
        name = data[pos:pos + ln].decode()
        pos += ln
        accepted, renderable, no_write, count = take(">BiBI")
        units = unit_by_name[name]
        recs = []
        for _ in range(count):
            v = list(take(">" + "f" * 12))
            iw = list(take(">" + "f" * 3))
            t = [list(take(">" + "f" * 6)) for _ in range(units)]
            colors = list(take(">" + "I" * 3))
            sortz, = take(">f")
            hasvc, = take(">B")
            edges = list(take(">" + "B" * 3))
            recs.append({"v": v, "iw": iw, "t": t, "colors": colors,
                         "sortZ": sortz, "hasVC": hasvc, "edges": edges})
        out[name] = {"accepted": accepted, "renderable": renderable,
                     "no_write": no_write, "count": count, "recs": recs}
    if pos != len(data):
        raise AssertionError("trailing output bytes")
    return out


def bits(x):
    return struct.unpack(">I", struct.pack(">f", x))[0]


def compare(native, java, cases_by_name, out):
    problems = []
    for name, ncase in native.items():
        c = cases_by_name[name]
        if c["decline"]:
            if ncase["accepted"] != 0:
                problems.append((name, -1, "accepted", 0, ncase["accepted"]))
            if ncase["no_write"] != 1:
                problems.append((name, -1, "no_write", 1, ncase["no_write"]))
            if ncase["renderable"] != 0x7FFFFFFF:
                problems.append((name, -1, "renderable_sentinel",
                                 0x7FFFFFFF, ncase["renderable"]))
            continue
        if name not in java:
            problems.append((name, -1, "missing_java", 1, 0))
            continue
        jcase = java[name]
        if ncase["accepted"] != 1:
            problems.append((name, -1, "native_accepted", 1,
                             ncase["accepted"]))
            continue
        if jcase["accepted"] != 1:
            problems.append((name, -1, "java_accepted", 1,
                             jcase["accepted"]))
            continue
        if ncase["renderable"] != jcase["renderable"]:
            problems.append((name, -1, "renderable", jcase["renderable"],
                             ncase["renderable"]))
        if ncase["count"] != jcase["count"]:
            problems.append((name, -1, "count", jcase["count"],
                             ncase["count"]))
            continue
        for i in range(min(ncase["count"], jcase["count"])):
            a, b = ncase["recs"][i], jcase["recs"][i]
            for j in range(12):
                if bits(a["v"][j]) != bits(b["v"][j]):
                    problems.append((name, i, f"v[{j}]",
                                     bits(b["v"][j]), bits(a["v"][j])))
            for j in range(3):
                if bits(a["iw"][j]) != bits(b["iw"][j]):
                    problems.append((name, i, f"invW[{j}]",
                                     bits(b["iw"][j]), bits(a["iw"][j])))
            for u in range(len(a["t"])):
                for j in range(6):
                    if bits(a["t"][u][j]) != bits(b["t"][u][j]):
                        problems.append((name, i, f"t[{u}][{j}]",
                                         bits(b["t"][u][j]),
                                         bits(a["t"][u][j])))
            for j in range(3):
                if a["colors"][j] != b["colors"][j]:
                    problems.append((name, i, f"colors[{j}]",
                                     b["colors"][j], a["colors"][j]))
            if bits(a["sortZ"]) != bits(b["sortZ"]):
                problems.append((name, i, "sortZ", bits(b["sortZ"]),
                                 bits(a["sortZ"])))
            if a["hasVC"] != b["hasVC"]:
                problems.append((name, i, "hasVertexColors", b["hasVC"],
                                 a["hasVC"]))
            for j, label in enumerate(("edgeAB", "edgeBC", "edgeCA")):
                if a["edges"][j] != b["edges"][j]:
                    problems.append((name, i, label, b["edges"][j],
                                     a["edges"][j]))
    if problems:
        first = problems[0]
        raise AssertionError(
            f"{len(problems)} field mismatch(es); first {first[0]} "
            f"tri={first[1]} field={first[2]} java={first[3]:#x} "
            f"native={first[4]:#x}")
    return len(native)


JAVA_REF = r'''
package javax.microedition.m3g;

import java.io.*;
import java.lang.reflect.*;

public class Submesh242Reference {
    static DataInputStream in;
    static DataOutputStream out;
    static Field fV, fIW, fT, fC, fZ, fHC;

    static int u8() throws IOException { return in.readUnsignedByte(); }
    static int i32() throws IOException { return in.readInt(); }
    static float f32() throws IOException { return Float.intBitsToFloat(in.readInt()); }
    static String str() throws IOException { return in.readUTF(); }

    static void resetResult() throws Exception {
        Field f = Triangle.class.getDeclaredField("result");
        f.setAccessible(true);
        f.set(null, null);
    }

    static void initReflect() throws Exception {
        fV = Triangle.class.getDeclaredField("v");
        fIW = Triangle.class.getDeclaredField("invW");
        fT = Triangle.class.getDeclaredField("t");
        fC = Triangle.class.getDeclaredField("colors");
        fZ = Triangle.class.getDeclaredField("sortZ");
        fHC = Triangle.class.getDeclaredField("hasVertexColors");
        for (Field f : new Field[]{fV, fIW, fT, fC, fZ, fHC}) f.setAccessible(true);
    }

    public static void main(String[] args) throws Exception {
        in = new DataInputStream(new BufferedInputStream(new FileInputStream(args[0])));
        out = new DataOutputStream(new BufferedOutputStream(new FileOutputStream(args[1])));
        int magic = i32();
        if (magic != 0x4D335332) throw new AssertionError("input magic");
        int version = i32();
        if (version != 1) throw new AssertionError("input version");
        int cases = i32();
        initReflect();
        out.writeInt(0x4D33534F);
        out.writeInt(cases);
        for (int k = 0; k < cases; k++) {
            String name = str();
            int n = i32();
            int units = i32();
            float[] vert = new float[n * 4];
            for (int i = 0; i < vert.length; i++) vert[i] = f32();
            float[][] texc = new float[4][];
            for (int u = 0; u < 4; u++) {
                if (u8() != 0) {
                    texc[u] = new float[n * 4];
                    for (int i = 0; i < n * 4; i++) texc[u][i] = f32();
                }
            }
            int hasColors = u8();
            int comp = i32();
            byte[] colorBytes = null;
            if (hasColors != 0) {
                colorBytes = new byte[n * comp];
                in.readFully(colorBytes);
            }
            int defaultColor = i32();
            int hasNormals = u8();
            int normalType = i32();
            int[] normalVals = null;
            if (hasNormals != 0) {
                normalVals = new int[n * 3];
                for (int i = 0; i < normalVals.length; i++) normalVals[i] = i32();
            }
            int hasMaterial = u8();
            int ambient = i32(), diffuse = i32(), specular = i32(), emissive = i32();
            float shininess = f32();
            int tracking = u8();
            int lightCount = i32();
            int[] lightI = new int[lightCount * 4];
            float[] lightF = new float[lightCount * 4];
            int[] lightScope = new int[lightCount];
            float[] lightCut = new float[lightCount];
            float[] lightExp = new float[lightCount];
            for (int l = 0; l < lightCount; l++) {
                lightI[l * 4] = u8();              // rendering
                lightScope[l] = i32();
                lightI[l * 4 + 1] = i32();         // mode
                lightI[l * 4 + 2] = i32();         // color
                lightF[l * 4] = f32();             // intensity
                lightF[l * 4 + 1] = f32();         // constant
                lightF[l * 4 + 2] = f32();         // linear
                lightF[l * 4 + 3] = f32();         // quadratic
                lightCut[l] = f32();               // cutoffCos
                lightExp[l] = f32();               // exponent
            }
            float[] lp = new float[lightCount * 4];
            float[] ld = new float[lightCount * 4];
            for (int i = 0; i < lp.length; i++) lp[i] = f32();
            for (int i = 0; i < ld.length; i++) ld[i] = f32();
            float[] eye = new float[n * 4];
            for (int i = 0; i < eye.length; i++) eye[i] = f32();
            float[] mat = new float[16];
            for (int i = 0; i < 16; i++) mat[i] = f32();
            int triCount = i32();
            int[] tris = new int[triCount * 3];
            for (int i = 0; i < tris.length; i++) tris[i] = i32();
            int cull = i32();
            boolean clockwise = u8() != 0;
            boolean perspective = u8() != 0;
            boolean aa = u8() != 0;
            int shade = i32();
            boolean twoSide = u8() != 0;
            boolean local = u8() != 0;
            int scope = i32();
            u8(); // shortPool: accepted cases only in the Java file

            Graphics3D.ACTIVE_TEXTURE_UNITS = (byte) units;
            resetResult();
            Triangle.ensurePool(tris.length / 3);
            Triangle[] seeded = Triangle.result242();
            for (Triangle t : seeded) {
                float[] v = (float[]) fV.get(t);
                for (int j = 0; j < 12; j++) v[j] = 1234.5f;
                float[] iw = (float[]) fIW.get(t);
                for (int j = 0; j < 3; j++) iw[j] = 42.0f;
                float[][] tt = (float[][]) fT.get(t);
                for (int u = 0; u < units; u++)
                    for (int j = 0; j < 6; j++) tt[u][j] = 7.25f;
                int[] cc = (int[]) fC.get(t);
                for (int j = 0; j < 3; j++) cc[j] = 0x11223344;
                fZ.setFloat(t, 99.0f);
                fHC.setBoolean(t, true);
                t.edgeABBoundary = true;
                t.edgeBCBoundary = true;
                t.edgeCABoundary = true;
            }
            VertexBuffer vb = new VertexBuffer();
            if (hasColors != 0) {
                VertexArray ca = new VertexArray(n, comp, 1);
                for (int i = 0; i < colorBytes.length; i++) ca.vertArrayByteSize[i] = colorBytes[i];
                vb.setColors(ca);
            }
            vb.setDefaultColor(defaultColor);
            VertexArray norms = null;
            if (hasNormals != 0) {
                norms = new VertexArray(n, 3, normalType);
                for (int i = 0; i < normalVals.length; i++) {
                    if (normalType == 1) norms.vertArrayByteSize[i] = (byte) normalVals[i];
                    else norms.vertArrayShortSize[i] = (short) normalVals[i];
                }
            }
            Material material = null;
            if (hasMaterial != 0) {
                material = new Material();
                material.setColor(Material.AMBIENT, ambient);
                material.setColor(Material.DIFFUSE, diffuse);
                material.setColor(Material.SPECULAR, specular);
                material.setColor(Material.EMISSIVE, emissive);
                material.setShininess(shininess);
                material.setVertexColorTrackingEnable(tracking != 0);
            }
            M3GVector<Light> lights = new M3GVector<Light>();
            for (int l = 0; l < lightCount; l++) {
                Light light = new Light();
                light.setRenderingEnable(lightI[l * 4] != 0);
                light.setScope(lightScope[l]);
                light.setMode(lightI[l * 4 + 1]);
                light.setColor(lightI[l * 4 + 2]);
                light.setIntensity(lightF[l * 4]);
                light.setAttenuation(lightF[l * 4 + 1], lightF[l * 4 + 2], lightF[l * 4 + 3]);
                light.cutoffCos = lightCut[l];
                light.setSpotExponent(lightExp[l]);
                lights.add(light);
            }
            Transform nm = new Transform();
            nm.set(mat);
            int[] renderable = new int[1];
            Triangle[] pool = Triangle.fromVertAndTris(
                vert, texc, material, shade, twoSide, local, eye, norms, nm,
                lights, lp, ld, scope, tris, renderable, cull, vb,
                clockwise, perspective, aa);
            out.writeUTF(name);
            out.writeByte(1);
            out.writeInt(renderable[0]);
            out.writeByte(1);
            out.writeInt(renderable[0]);
            for (int i = 0; i < renderable[0]; i++) {
                Triangle t = pool[i];
                float[] v = (float[]) fV.get(t);
                float[] iw = (float[]) fIW.get(t);
                float[][] tt = (float[][]) fT.get(t);
                int[] cc = (int[]) fC.get(t);
                for (int j = 0; j < 12; j++) out.writeInt(Float.floatToRawIntBits(v[j]));
                for (int j = 0; j < 3; j++) out.writeInt(Float.floatToRawIntBits(iw[j]));
                for (int u = 0; u < units; u++) {
                    for (int j = 0; j < 6; j++) {
                        float x = (u < tt.length) ? tt[u][j] : 0.0f;
                        out.writeInt(Float.floatToRawIntBits(x));
                    }
                }
                for (int j = 0; j < 3; j++) out.writeInt(cc[j]);
                out.writeInt(Float.floatToRawIntBits((Float) fZ.get(t)));
                out.writeByte(((Boolean) fHC.get(t)) ? 1 : 0);
                out.writeByte(t.edgeABBoundary ? 1 : 0);
                out.writeByte(t.edgeBCBoundary ? 1 : 0);
                out.writeByte(t.edgeCABoundary ? 1 : 0);
            }
        }
        out.close();
    }
}
'''


def build_java(out, cases):
    src = out / "java-src"
    dest = src / "javax/microedition/m3g"
    dest.mkdir(parents=True)
    for path in sorted(JAVA_M3G.glob("*.java")):
        text = path.read_text()
        def stub(m):
            mods, typ, name, args = m.groups()
            if name == "_gather242":
                body = "return -1;"
            elif typ == "boolean":
                body = "return false;"
            else:
                body = 'throw new AssertionError("UNSUPPORTED_NATIVE_' + name + '");'
            return mods + typ + " " + name + "(" + args + ") {" + body + "}"
        text = NATIVE_RE.sub(stub, text)
        if NATIVE_RE.search(text):
            raise AssertionError("native stub failed in " + path.name)
        (dest / path.name).write_text(text)
    lc = src / "javax/microedition/lcdui"
    lc.mkdir(parents=True)
    for name in ("Image.java", "Graphics.java", "Font.java"):
        (lc / name).write_bytes((LC_DUI / name).read_bytes())
    (dest / "Submesh242Reference.java").write_text(JAVA_REF)
    files = [str(p) for p in src.rglob("*.java")]
    run(["javac", "-encoding", "UTF-8", "-d", out / "classes"] + files,
        out, "javac")
    run(["java", "-cp", out / "classes",
         "javax.microedition.m3g.Submesh242Reference",
         out / "java_cases.bin", out / "java_out.bin"], out, "java")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--sanitize", action="store_true")
    ap.add_argument("--negative-control", action="store_true")
    args = ap.parse_args()
    ignored = subprocess.run(["git", "-c", f"safe.directory={ROOT}",
                              "check-ignore", str(OUT_BASE / "probe")],
                             cwd=ROOT, capture_output=True)
    if ignored.returncode != 0:
        raise RuntimeError("output dir must be git-ignored")
    OUT_BASE.mkdir(parents=True, exist_ok=True)
    out = Path(tempfile.mkdtemp(prefix="run-", dir=OUT_BASE))
    print("A1 conformance artifacts:", out, flush=True)
    (out / "driver.py").write_bytes(Path(__file__).read_bytes())
    extraction = {"bodies": provenance(out), "bridge": bridge_check()}
    (out / "extraction.json").write_text(json.dumps(extraction, indent=2))
    cs = cases()
    cases_by_name = {c["name"]: c for c in cs}
    unit_by_name = {c["name"]: c["units"] for c in cs}
    ncase, jcase = write_inputs(out, cs)
    print(f"cases: native={ncase} java={jcase}", flush=True)

    flags = ["-std=c++17", "-O1", "-g", "-fno-fast-math",
             "-ffp-contract=off"]
    if args.sanitize:
        flags += ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
    run(["g++"] + flags + ["-I", ROOT / "src", CPP, "-o", out / "submesh242_host"],
        out, "g++")
    run([out / "submesh242_host", out / "native_cases.bin",
         out / "native_out.bin"], out, "native")
    build_java(out, cs)
    native = parse_output_units(out / "native_out.bin", unit_by_name)
    java = parse_output_units(out / "java_out.bin", unit_by_name)
    matched = compare(native, java, cases_by_name, out)
    print(f"PASS: {matched} cases, all Triangle fields bit-exact", flush=True)

    # Negative control 1: mutate one expected field; the comparator must reject.
    name = next(n for n, c in cases_by_name.items() if not c["decline"]
                and native[n]["count"] > 0)
    broken = json.loads(json.dumps(native[name]))
    broken["recs"][0]["v"][0] = broken["recs"][0]["v"][0] + 1.0
    try:
        compare({name: broken}, java, cases_by_name, out)
    except AssertionError:
        pass
    else:
        raise AssertionError("negative control: comparator missed a mutated field")

    # Negative control 2: deliberately break the native sortZ kernel, compile
    # the same fixture against the broken header, and prove the gate rejects it.
    temp = out / "broken-header"
    temp.mkdir()
    text = HEADER.read_text()
    if "0.003921569f" not in text:
        raise AssertionError("negative control anchor missing")
    (temp / "m3g_submesh242.h").write_text(
        text.replace("0.003921569f", "0.5f"))
    run(["g++"] + flags + ["-I", temp, "-I", ROOT / "src", CPP,
                           "-o", out / "submesh242_broken"],
        out, "g++-broken")
    run([out / "submesh242_broken", out / "native_cases.bin",
         out / "broken_out.bin"], out, "broken")
    broken_native = parse_output_units(out / "broken_out.bin", unit_by_name)
    try:
        compare(broken_native, java, cases_by_name, out)
    except AssertionError as ex:
        print("negative control rejected broken kernel:", str(ex)[:160],
              flush=True)
    else:
        raise AssertionError("negative control: broken kernel was accepted")
    (out / "result.json").write_text(json.dumps({
        "cases": ncase, "java_cases": jcase, "matched": matched,
        "negative_controls": 2, "status": "pass",
        "headers": {"m3g_submesh242.h": sha(HEADER.read_bytes()),
                    "fixture": sha(CPP.read_bytes())},
    }, indent=2))
    print("PASS negative controls", flush=True)


if __name__ == "__main__":
    main()
