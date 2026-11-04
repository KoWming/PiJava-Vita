#!/usr/bin/env python3
"""Test actual successful-fast fallthrough block in a synthetic guard/fuel VM.

Compiles only extracted production accounting/dispatch code, not the full VM.
The model proves guard, counters, fuel, and checkpoint eligibility at an early
stop; it does not model opcode execution, Java exceptions, monitors or GC.
"""
from pathlib import Path
import os
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def extract(text, begin, end):
    assert text.count(begin) == 1, f"ambiguous/missing begin: {begin!r}"
    assert text.count(end) == 1, f"ambiguous/missing end: {end!r}"
    start = text.index(begin)
    stop = text.index(end, start)
    return text[start:stop]


def main():
    text = (ROOT / "src/runtime/interpreter.inc").read_text(encoding="utf-8")
    block = extract(text, "        if(fast) {\n", "#endif\n        if(r4::state.active){r4::state.charge(1,use_thread);--r4_quantum;}")
    assert block.count("#if J2ME_OPT_FAST_FALLTHROUGH && !defined(J2ME_P61_PROF)") == 1
    remaining = extract(text, "        const int remaining=r4::state.active?", "        // P6.2 T2:")
    slow = extract(text, "        if(r4::state.active){r4::state.charge(1,use_thread);--r4_quantum;}\n", "        const auto& code = fr.method->code;")
    checkpoint = next(line.strip() for line in text.splitlines()
                      if line.strip().startswith("if (!r4::state.active && (guard >"))
    assert checkpoint.endswith(" {")
    checkpoint = checkpoint[:-2] + " return true;\nreturn false;"
    source = r'''
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <iostream>
#define VMS_EXEC(n) n
#define VMS_NATIVE(n) n
struct Jit {bool enabled=false;} g_native_jit;
static int g_slice_ms=4;
static uint64_t g_fast_ops=0,g_fast_blocks=0,g_slow_ops=0;
static int64_t now_ms=0;
static int64_t monotonic_ms(){return now_ms;}
namespace r4 {struct State {
    bool active=false;
    int left=0,charged=0;uint64_t fast_ops=0;
    int available(bool,int quantum)const{return std::min(left,quantum);}
    void charge(int n,bool){assert(n>=0 && n<=left);left-=n;charged+=n;}
} state;}
struct Outcome {
    int guard,quantum,left,charged;uint64_t ops,blocks,r4ops,slowops;bool fell;
};
static int allowance(int guard,int r4_quantum,bool use_thread){
'''+remaining+r'''
return remaining;
}
static bool checkpoint_due(int guard,int64_t slice_deadline){
'''+checkpoint+r'''
}
'''
    source += "static void slow_charge(int& r4_quantum,bool use_thread){\n" + slow + "}\n"
    # Each function contains the production successful-fast block verbatim. Only
    # macro definitions differ, compiling rollback/on and P61 paths independently.
    for enabled in (0, 1):
        for diagnostic in (0, 1):
            source += f"\n#define J2ME_OPT_FAST_FALLTHROUGH {enabled}\n"
            if diagnostic:
                source += "#define J2ME_P61_PROF\n"
            source += f"template<bool ProfileMethods> static Outcome run_{enabled}_{diagnostic}(int guard,int fast,int remaining,int r4_quantum,bool use_thread) {{\n"
            source += "(void)remaining;bool fell=false;do {\n" + block + "fell=true;\n}while(false);\n"
            source += "return {guard,r4_quantum,r4::state.left,r4::state.charged,g_fast_ops,g_fast_blocks,r4::state.fast_ops,g_slow_ops,fell};}\n"
            source += "#undef J2ME_OPT_FAST_FALLTHROUGH\n"
            if diagnostic:
                source += "#undef J2ME_P61_PROF\n"
    source += r'''
static uint64_t checks=0,falls=0;
static void prepare(bool active,int left,bool jit,int slice){
    r4::state={};r4::state.active=active;r4::state.left=left;
    g_native_jit.enabled=jit;g_slice_ms=slice;g_fast_ops=17;g_fast_blocks=3;g_slow_ops=29;
    r4::state.fast_ops=11;
}
template<bool ProfileMethods,bool Diagnostic>
static void check(int guard,int fast,int remaining,bool active,int fuel,bool jit,int slice,bool thread){
    prepare(active,fuel,jit,slice);
    Outcome old=Diagnostic?run_0_1<ProfileMethods>(guard,fast,remaining,fuel,thread):run_0_0<ProfileMethods>(guard,fast,remaining,fuel,thread);
    prepare(active,fuel,jit,slice);
    Outcome opt=Diagnostic?run_1_1<ProfileMethods>(guard,fast,remaining,fuel,thread):run_1_0<ProfileMethods>(guard,fast,remaining,fuel,thread);
    bool expected=fast>0 && fast<remaining && !ProfileMethods && !Diagnostic && !jit;
    // A zero fast result already fell through in the baseline; not a new skip.
    assert(old.fell==(fast==0));assert(opt.fell==(fast==0 || expected));
    assert(old.ops==opt.ops && old.blocks==opt.blocks && old.r4ops==opt.r4ops);
    assert(old.quantum==opt.quantum && old.left==opt.left && old.charged==opt.charged);
    assert(old.ops==uint64_t(17+fast) && old.blocks==uint64_t(3+(fast!=0)));
    assert(old.charged==(active?fast:0));
    if(expected){
        assert(opt.guard==old.guard+1);
        assert(!checkpoint_due(opt.guard,now_ms)); // deadline is due right now
        assert((opt.guard&1023)!=0 || active);
        assert(!active || (opt.left>0 && opt.quantum>0));
        // Baseline re-enters once, increments guard, finds fast stopped at the
        // same opcode, then charges one slow opcode. New path does exactly that.
        ++old.guard;
        auto slow_path=[&](Outcome& out){
            r4::state.active=active;r4::state.left=out.left;r4::state.charged=out.charged;
            g_slow_ops=out.slowops;slow_charge(out.quantum,thread);
            out.left=r4::state.left;out.charged=r4::state.charged;out.slowops=g_slow_ops;
        };
        slow_path(old);slow_path(opt);
        assert(old.guard==opt.guard && old.quantum==opt.quantum && old.left==opt.left && old.charged==opt.charged);
        assert(old.slowops==opt.slowops && old.slowops==30);
        ++falls;
    }else assert(old.guard==opt.guard);
    ++checks;
}
static void variants(int guard,int fast,int remaining,bool active,int fuel,int slice){
    for(bool jit:{false,true})for(bool thread:{false,true}){
        check<false,false>(guard,fast,remaining,active,fuel,jit,slice,thread);
        check<true,false>(guard,fast,remaining,active,fuel,jit,slice,thread);
        check<false,true>(guard,fast,remaining,active,fuel,jit,slice,thread);
        check<true,true>(guard,fast,remaining,active,fuel,jit,slice,thread);
    }
}
int main(){
    for(int slice:{4,16}){
        g_slice_ms=slice;const int cap=slice<=4?250000:1000000;
        // guard here is after the original loop's increment/checkpoint. At the
        // cap itself only one opcode remains; taking it must never fall through.
        for(int guard:{1,2,1019,1020,1021,1022,1023,1024,1025,2047,2048,
                       cap-1025,cap-1024,cap-1023,cap-3,cap-2,cap-1,cap}){
            prepare(false,0,false,slice);
            const int remaining=allowance(guard,0,false);assert(remaining>=1 && remaining<=1024);
            for(int fast=0;fast<=remaining;++fast)variants(guard,fast,remaining,false,0,slice);
        }
    }
    // Exhaustively check every legal early stop in R4 windows 1..1024, including
    // zero-fast and exact-fuel outcomes. Checkpoint modulus is irrelevant in R4.
    for(int fuel=1;fuel<=1024;++fuel){
        prepare(true,fuel,false,16);const int remaining=allowance(1023,fuel,true);
        assert(remaining==fuel);
        for(int fast=0;fast<=remaining;++fast)variants(1023,fast,remaining,true,fuel,16);
    }
    std::cout<<"PASS extracted fast-fallthrough guard/counters/fuel checks="<<checks
             <<" early_stops="<<falls<<" P61/ProfileMethods/JIT/rollback gates checked\n";
}
'''
    with tempfile.TemporaryDirectory(prefix="pijava-fast-fallthrough-") as tmp:
        cpp, binary = Path(tmp) / "test.cpp", Path(tmp) / "test"
        cpp.write_text(source, encoding="utf-8")
        subprocess.run(shlex.split(os.environ.get("CXX", "g++")) + [
            "-std=c++17", "-O2", "-Wall", "-Wextra", "-Werror", str(cpp), "-o", str(binary)
        ], check=True)
        subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
