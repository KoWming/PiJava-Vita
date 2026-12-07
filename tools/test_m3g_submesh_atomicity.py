#!/usr/bin/env python3
"""HOST-only A2 whole-submesh late-decline atomicity gate.

Adds no production hooks. A generated adapter reuses (never edits) the pinned
nine-scene fixture and production raster, changing only finite input UVs/origins.
Both fused routes must commit a half before a natural Coordinate decline, then
restore every framebuffer/depth element and all 21 Java transients. An actual
compiled source mutant omitting pixel rollback must fail the same assertion.
No SDK, Java/VM invocation, native device, or performance claim is involved.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import resource
import struct
import subprocess
import time

ROOT = Path(__file__).resolve().parents[1]
BASE = ROOT / "build/m3g-submesh242-a2-20261109/run-20261113-173642"
PINS = {
    "tools/fixtures/m3g_submesh242_raster.cpp": "509d57d9fa3741d97100da35b356062febf22d52d809f39391ddafed14e0feec",
    "src/m3g_submesh242.h": "beb137610b89ba648b04f1746fe6a0352b85fc4375a7975341bc50c64a20379a",
    "src/m3g_row240.h": "340be88e2d296f04ced16f180b91175e53ebd9ca7c43aef789047f9947065e0c",
    "src/m3g_half_fused.h": "824b4cb231d2d5a634f65efaa6952d96150602ae15bf6ba6cb2343200a76e84f",
    str(BASE.relative_to(ROOT) / "inputs.bin"): "febe4653547284ecc403e9621166a0a635fcfe054b9fbd3ebd424bf67e9134dc",
    str(BASE.relative_to(ROOT) / "reference.bin"): "52680bbc0ebfc30bbd6f9bb12e8e6edfb4b252c80d92f29461fa73240dac8ba4",
    str(BASE.relative_to(ROOT) / "initials.bin"): "24a0e64bd1cdc3a5b1684d50c31a2b11ce831245089dc3e4310978117e36c36c",
}

HELPER = r'''
// Generated HOST-only probes; production headers are unmodified.
static std::vector<int32_t> atomic_snapshot(int gcid) {
    std::vector<int32_t> s;
    for (const char* n : {"rasterData", "depthBuffer"}) {
        auto* a = m3g_array(m3g_ref(gfx,n,n[0]=='r'?"[I":"[S"), n[0]=='r'?"[I":"[S",0);
        if (!a) throw std::runtime_error("missing target");
        s.push_back(int(a->size()));
        for(size_t i=0;i<a->size();++i)s.push_back(a->get(i).i);
    }
    s.push_back(m3g_texture238::stat(gcid,1,"paintPixel","I")->i);
    for(const char* n:{"deltaA","deltaR","deltaG","deltaB"})s.push_back(m3g_field(gfx,n,"I")->i);
    for(int j=0;j<4;++j){
        const char* n=j==0?"curS":j==1?"curT":j==2?"sL":"tL";
        Value* v=j<2?m3g_texture238::stat(gcid,4+j,n,"[F"):m3g_field(gfx,n,"[F");
        auto* a=m3g_array(v->ref,"[F",4);
        for(int u=0;u<4;++u)s.push_back(a->get(u).i);
    }
    return s;
}
static void atomic_canaries(){
    for(const auto& o:g_heap)if(o.is_array&&!o.elems.canaries())
        throw std::runtime_error("ATOMICITY_CANARY");
}
static void atomic_probes(const std::string& name, const Meta& m, int gcid,
                          int app,int tr,int vb,int pool) {
    if(triCid==gcid || m.units<1 || m.triCount<2)
        throw std::runtime_error("atomicity fixture lacks production owners/triangles");
    if(!g_heap[size_t(tr)].is_array || g_heap[size_t(tr)].array_desc!="[[F" ||
       !m3g_texture238::exact_class(m3g_ref(gfx,"tr","Ljavax/microedition/m3g/Transform;"),
                                   "javax/microedition/m3g/Transform"))
        throw std::runtime_error("fixture hid texcoords/viewport owner contract");
    // Existing Java Scene.read never assigns depthEnabled; keep its nine-case
    // oracle untouched, but make this independent transaction probe nonvacuous
    // for BOTH color and depth rollback using legitimate Graphics3D state.
    put(gfx,"depthEnabled",1);
    const int comp=m3g_ref(app,"compositingMode","Ljavax/microedition/m3g/CompositingMode;");
    put(comp,"depthTest",1);put(comp,"depthWrite",1);
    const auto seed_heap=g_heap;
    const auto seed_classes=g_classes;
    auto restore=[&](){g_heap=seed_heap;g_classes=seed_classes;};
    auto raster=[&](){return m3g_submesh242::raster(triCid,gfx,app,tr,vb,&arr(pool),m.triCount,
                          m.hasTexture!=0,m.perspective!=0,m.units,m.defColor);};
    // Predeclared finite search: at most (triCount-1)*12 candidates. Only unit0
    // UVs in one later triangle change; all other serialized fields stay fixed.
    const int exponents[]={20,23,24,28,40,60};
    bool witnessed=false;
    int attempts=0;
    for(int ti=m.triCount-1;ti>=1&&!witnessed;--ti)
      for(int exponent:exponents)for(int sign:{1,-1}){
        if(witnessed)break;
        restore();++attempts;
        const int tri=arr(pool).get(size_t(ti)).ref;
        const int uvref=arr(m3g_ref(tri,"t","[[F")).get(0).ref;
        const float mag=std::ldexp(float(sign),exponent);
        if(!std::isfinite(mag))throw std::runtime_error("nonfinite search input");
        for(int k=0;k<6;++k)setf(uvref,size_t(k),mag);
        const auto before=atomic_snapshot(gcid);
        const auto c0=m3g_row240::stats.calls, w0=m3g_row240::stats.color_writes;
        const auto d0=m3g_row240::stats.depth_writes;
        const auto q0=m3g_row240::stats.declines[m3g_span239::Coordinate];
        const auto f0=m3g_row240::m3g_half_fused::halves;
        const auto fd0=m3g_row240::m3g_half_fused::declines;
        const auto fb0=m3g_row240::m3g_half_fused::batch_fallbacks;
        const bool accepted=raster();
        const auto calls=m3g_row240::stats.calls-c0, writes=m3g_row240::stats.color_writes-w0;
        const auto depths=m3g_row240::stats.depth_writes-d0;
        const auto coords=m3g_row240::stats.declines[m3g_span239::Coordinate]-q0;
        const auto fused=m3g_row240::m3g_half_fused::halves-f0;
        const auto fused_declines=m3g_row240::m3g_half_fused::declines-fd0;
        const auto batch_fallbacks=m3g_row240::m3g_half_fused::batch_fallbacks-fb0;
        atomic_canaries();
        if(!accepted&&calls>0&&writes>0&&depths>0&&coords>0){
            // Calls/color_writes are incremented ONLY after a successful half's
            // private scratch has committed. A planning refusal cannot qualify.
            if(g_m3g_half_fused_enabled ? (fused==0||fused_declines==0||batch_fallbacks!=0) : fused!=0)
                throw std::runtime_error("required fused route not exercised");
            if(atomic_snapshot(gcid)!=before)
                throw std::runtime_error("ATOMICITY_STATE_MISMATCH after committed half");
            std::cout<<"WITNESS scene="<<name<<" tri="<<ti<<" exponent="<<exponent
                <<" sign="<<sign<<" uv_bits="<<uint32_t(f_bits(mag))<<" attempts="<<attempts
                <<" calls="<<calls<<" color_writes="<<writes<<" depth_writes="<<depths
                <<" coordinate_declines="<<coords<<" fused_halves="<<fused
                <<" fused_declines="<<fused_declines<<" batch_fallbacks="<<batch_fallbacks
                <<" depthEnabled=1 depthTest=1 depthWrite=1 full_state_clean=1\n";
            std::cout<<"WITNESS_FIELDS v_bits=";
            for(int k=0;k<12;++k)std::cout<<(k?",":"")<<uint32_t(arr(m3g_ref(tri,"v","[F")).get(size_t(k)).i);
            std::cout<<" iw_bits=";
            for(int k=0;k<3;++k)std::cout<<(k?",":"")<<uint32_t(arr(m3g_ref(tri,"invW","[F")).get(size_t(k)).i);
            std::cout<<" unit0_uv_before_bits=";
            for(int k=0;k<6;++k)std::cout<<(k?",":"")<<uint32_t(seed_heap[size_t(uvref)].elems.get(size_t(k)).i);
            std::cout<<" unit0_uv_after_bits=";
            for(int k=0;k<6;++k)std::cout<<(k?",":"")<<uint32_t(arr(uvref).get(size_t(k)).i);
            std::cout<<"\n";
            witnessed=true;
        }
      }
    if(!witnessed)throw std::runtime_error("NO_NATURAL_LATE_DECLINE_WITNESS finite search exhausted");
    // Widen-before-add bounds and negative address checks. No raster output may
    // change, no half may commit, and every array guard must remain intact.
    const int origins[][4]={{INT_MAX,0,1,0},{0,INT_MAX,0,1},
        {-m.canvasW*2,0,0,0},{0,-m.canvasH*2,0,0},
        {INT_MIN,0,-1,0},{0,INT_MIN,0,-1}};
    for(int oi=0;oi<6;++oi){
        restore();
        put(gfx,"originX",origins[oi][0]);put(gfx,"originY",origins[oi][1]);
        put(gfx,"viewx",origins[oi][2]);put(gfx,"viewy",origins[oi][3]);
        const auto before=atomic_snapshot(gcid);const auto c0=m3g_row240::stats.calls;
        if(raster()||atomic_snapshot(gcid)!=before||m3g_row240::stats.calls!=c0)
            throw std::runtime_error("ORIGIN_DECLINE_NOT_ATOMIC index="+std::to_string(oi));
        atomic_canaries();
        std::cout<<"ORIGIN index="<<oi<<" decline=1 full_state_clean=1 no_half_commit=1\n";
    }
    restore();
}
'''


def sha(data):
    return hashlib.sha256(data).hexdigest()


def checked_replace(text, old, new):
    if text.count(old) != 1:
        raise RuntimeError(f"unique adapter/source anchor changed: {old[:90]!r}")
    return text.replace(old, new)


def pins():
    for rel, expected in PINS.items():
        actual = sha((ROOT / rel).read_bytes())
        if actual != expected:
            raise RuntimeError(f"pinned input changed: {rel}: {actual} != {expected}")


def closure(path, result=None):
    result = {} if result is None else result
    if str(path.relative_to(ROOT)) in result:
        return result
    data = path.read_bytes()
    result[str(path.relative_to(ROOT))] = sha(data)
    for name in re.findall(rb'^\s*#include\s+"([^"]+)"', data, re.M):
        target = path.parent / name.decode()
        if not target.exists():
            target = ROOT / "src" / name.decode()
        if target.exists():
            closure(target, result)
    return result


def run(cmd, logfile, env=None, expect=0):
    p = subprocess.run(list(map(str, cmd)), cwd=ROOT, env=env, text=True,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=180)
    logfile.write_text(p.stdout)
    if p.returncode != expect:
        raise RuntimeError(f"command exit {p.returncode}, wanted {expect}: {cmd}\n{p.stdout[-6000:]}")
    return p.stdout


def snapshot(data, off):
    start = off
    n, = struct.unpack_from(">I", data, off)
    off += 4 + n * 4
    n, = struct.unpack_from(">I", data, off)
    off += 4 + n * 2 + 21 * 4
    if off > len(data):
        raise RuntimeError("truncated snapshot")
    return data[start:off], off


def nine_oracle(native):
    ref = (BASE / "reference.bin").read_bytes()
    initial = (BASE / "initials.bin").read_bytes()
    magic, count = struct.unpack_from(">II", native)
    if magic != 0x4D335232 or count != 9:
        raise RuntimeError("not the pinned nine cases")
    nr, rr, ir = 8, 0, 0
    for ci in range(9):
        accepted, canaries = struct.unpack_from(">II", native, nr)
        nr += 8
        ns, nr = snapshot(native, nr)
        rs, rr = snapshot(ref, rr)
        ins, ir = snapshot(initial, ir)
        probes = struct.unpack_from(">4I", native, nr)
        nr += 16
        if (accepted, canaries) != (1, 1) or ns != rs or ns == ins or probes != (1, 1, 1, 1):
            raise RuntimeError(f"nine-case oracle changed: case {ci}")
    if (nr, rr, ir) != (len(native), len(ref), len(initial)):
        raise RuntimeError("trailing oracle bytes")


def main():
    # Expected source-mutant assertion aborts must not create workspace cores.
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--sanitizers", action="store_true", help="ASan+UBSan on all HOST invocations")
    args = ap.parse_args()
    pins()
    out = ROOT / "build/fused-followup-20261113/atomicity" / ("run-" + str(time.time_ns()))
    out.mkdir(parents=True, exist_ok=False)
    # Freeze full serialized input and original Java oracle alongside witness.
    for name in ("inputs.bin", "reference.bin", "initials.bin"):
        (out / name).write_bytes((BASE / name).read_bytes())
    fixture = ROOT / "tools/fixtures/m3g_submesh242_raster.cpp"
    manifest = closure(fixture)
    text = fixture.read_text()
    text = checked_replace(text, "int main(int argc, char** argv) {", HELPER + "\nint main(int argc, char** argv) {")
    anchor = "        bool accepted = m3g_submesh242::raster(triCid, gfx, app, texCoordsRef, vb, &arr(poolRef), m.triCount,"
    text = checked_replace(text, anchor, '''        if (getenv("J2ME_ATOMICITY_PROBE")) {
            if(name=="nofog-mip-1-units") atomic_probes(name,m,gfxCid,app,texCoordsRef,vb,poolRef);
            continue;
        }
''' + anchor)
    adapter = out / "adapter.cpp"
    adapter.write_text(text)
    header = (ROOT / "src/m3g_submesh242.h").read_text()
    mutations = {
        "pixel": (
            "                dst[base + c] = snap.px[size_t(r) * size_t(snap.cols) + size_t(c)];",
            "                (void)dst; // negative control: omit production pixel rollback"),
        "depth": (
            "                if (snap.has_depth) ddst[base + c] = snap.dep[size_t(r) * size_t(snap.cols) + size_t(c)];",
            "                (void)ddst; // negative control: omit production depth rollback"),
        "viewport-binding": (
            '    const int trRef = m3g_ref(g, "tr", "Ljavax/microedition/m3g/Transform;");',
            '    const int trRef = texture_coords_ref; // negative control: bridge [[F is not a Transform'),
    }
    variants = [("normal", [])]
    mutant_hashes = {}
    for label, (old, new) in mutations.items():
        shadow = out / ("mutant-" + label + "-src")
        shadow.mkdir()
        bad = checked_replace(header, old, new)
        (shadow / "m3g_submesh242.h").write_text(bad)
        mutant_hashes[label] = sha(bad.encode())
        variants.append(("mutant-" + label, ["-I", str(shadow)]))
    flags = ["g++", "-std=c++17", "-O1", "-g", "-fno-fast-math", "-ffp-contract=off"]
    if args.sanitizers:
        flags += ["-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-fno-omit-frame-pointer"]
    for label, include in variants:
        run(flags + include + ["-I", str(ROOT / "src"), str(adapter), "-o", str(out / label)],
            out / (label + "-compile.log"))
    records = []
    for fused in (False, True):
        env = os.environ.copy()
        for k in ("J2ME_M3G_HALF_FUSED", "J2ME_ATOMICITY_PROBE"):
            env.pop(k, None)
        if fused:
            env["J2ME_M3G_HALF_FUSED"] = "1"
        env["ASAN_OPTIONS"] = "detect_leaks=0:abort_on_error=1"
        route = "on" if fused else "off"
        golden = out / (route + "-nine.bin")
        run([out / "normal", BASE / "inputs.bin", golden], out / (route + "-nine.log"), env)
        nine_oracle(golden.read_bytes())
        env["J2ME_ATOMICITY_PROBE"] = "1"
        output = run([out / "normal", BASE / "inputs.bin", out / (route + "-probe.bin")],
                     out / (route + "-probe.log"), env)
        witnesses = [line for line in output.splitlines() if line.startswith("WITNESS ")]
        origins = [line for line in output.splitlines() if line.startswith("ORIGIN ")]
        fields = [line for line in output.splitlines() if line.startswith("WITNESS_FIELDS ")]
        if len(witnesses) != 1 or len(origins) != 6 or len(fields) != 1:
            raise RuntimeError("missing nonvacuous witness/origin proof")
        witness = dict(item.split("=", 1) for item in witnesses[0].split()[1:])
        witness_fields = {key: [int(v) for v in values.split(",")]
                          for key, values in (item.split("=", 1) for item in fields[0].split()[1:])}
        (out / (route + "-witness.json")).write_text(json.dumps({"counters_and_mutation": witness,
            "fields": witness_fields, "inputs_sha256": PINS[str(BASE.relative_to(ROOT) / "inputs.bin")]},
            indent=2, sort_keys=True) + "\n")
        # Source mutant executes exactly the same finite search/comparison;
        # it must fail the state assertion, not compilation, a sanitizer, or exit0.
        killed = {}
        for label in ("pixel", "depth"):
            cmd = [str(out / ("mutant-" + label)), str(BASE / "inputs.bin"),
                   str(out / (route + "-mutant-" + label + ".bin"))]
            p = subprocess.run(cmd, cwd=ROOT, env=env, text=True, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, timeout=180)
            (out / (route + "-mutant-" + label + ".log")).write_text(p.stdout)
            if p.returncode == 0 or "ATOMICITY_STATE_MISMATCH after committed half" not in p.stdout:
                raise RuntimeError(f"{label} rollback source mutant not killed correctly: {p.returncode}\n{p.stdout}")
            killed[label] = {"exit": p.returncode, "killed_by_state_assertion": True}
        binding_env = env.copy()
        binding_env.pop("J2ME_ATOMICITY_PROBE")
        binding_bin = out / (route + "-mutant-viewport-binding.bin")
        binding_log = run([out / "mutant-viewport-binding", BASE / "inputs.bin", binding_bin],
                          out / (route + "-mutant-viewport-binding.log"), binding_env)
        try:
            nine_oracle(binding_bin.read_bytes())
        except RuntimeError as exc:
            if str(exc) != "nine-case oracle changed: case 0":
                raise
        else:
            raise RuntimeError("viewport binding source mutant was not killed")
        if "NATIVE_CASE nofog-mip-1-units accepted=0" not in binding_log:
            raise RuntimeError("binding mutant did not reject production-style [[F argument")
        killed["viewport-binding"] = {"exit": 0, "killed_by_nine_case_acceptance_assertion": True}
        records.append({"fused": fused, "nine_case_oracle": "BIT_EXACT_DEPTH_OFF", "witness": witnesses[0],
                        "origin_checks": len(origins), "rollback_source_mutants": killed})
        print(witnesses[0], "fused=" + route)
    pins()
    if closure(fixture) != manifest:
        raise RuntimeError("production source dependency changed during gate")
    result = {"conclusion": "PASS", "scope": "HOST fake-VM storage / real production raster, no arbitrary alias claim",
              "pins": PINS, "source_closure": manifest, "adapter_sha256": sha(adapter.read_bytes()),
              "mutant_header_sha256": mutant_hashes, "sanitizers": args.sanitizers,
              "nine_case_oracle_depth_enabled": False,
              "probe_depth_state_override": {"depthEnabled": 1, "depthTest": 1, "depthWrite": 1},
              "probe_is_java_depth_oracle": False,
              "routes": records, "output": str(out)}
    (out / "results.json").write_text(json.dumps(result, indent=2, sort_keys=True) + "\n")
    print("PASS", out)


if __name__ == "__main__":
    main()
