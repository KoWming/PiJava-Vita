#!/usr/bin/env python3
"""Full interpreter regression for read-only float calls (desktop, JIT disabled).
Builds the actual composition unit once, then compares rollback and optimized
execution with identical Java bytecode. Requires host C++/C and javac.
"""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
JAVA = r'''
public final class FloatCallFixture {
    float x;
    float[] a = new float[1];
    FloatCallFixture(float value) { x=value; a[0]=value; }
    float get() { return x; }
    float at(int i) { return a[i]; }
    float identity(float value) { return value; }
    public static float run(float value) {
        FloatCallFixture f=new FloatCallFixture(value);
        float result=f.get();
        for(int i=0;i<100;i++) result=f.identity(f.at(0));
        try { f.at(-1); throw new RuntimeException("missed bounds"); }
        catch(ArrayIndexOutOfBoundsException expected) {}
        FloatCallFixture absent=null;
        try { absent.get(); throw new RuntimeException("missed null"); }
        catch(NullPointerException expected) {}
        return result;
    }
}
'''
CPP = r'''
#define main pijava_desktop_main
#include "j2mevm.cpp"
#undef main
#include <cassert>
int main(int argc,char** argv) {
    assert(argc==2);
    VMS_CL(g_classpath).push_back(argv[1]);
    VMS_CL(g_classpath).push_back("romfs/classes");
    const int cid=ensure_class("FloatCallFixture");
    Method* method=find_method(cid,"run","(F)F",false);
    assert(method);
    for(uint32_t bits : {0u,0x80000000u,0x3f800000u,0x7f800000u,0xff800000u,0x7fc12345u,0x7f812345u,1u}) {
        for(bool enabled : {false,true,false,true}) {
            VMS_EXEC(g_fast_float241_enabled)=enabled;
            const Value result=run(method,{Value::of_i(int_bits(bits))});
            assert(!VMS_EXEC(g_thrown));
            assert(uint32_t(result.i)==bits && !result.is_long);
        }
    }
    uint64_t float_calls=0;
    for(const auto& c:VMS_CL(g_classes))for(const auto& m:c.methods)
        if(m.read_leaf_kind==3)float_calls+=m.read_leaf_calls;
    assert(float_calls>1000);
    std::cout<<"PASS full VM float getters, NaN/signed-zero bits, null/bounds exceptions, rollback toggles; float_calls="<<float_calls<<"\n";
}
'''

def main():
    with tempfile.TemporaryDirectory(prefix="pijava-vm-float-") as tmp:
        tmp=Path(tmp)
        (tmp/"FloatCallFixture.java").write_text(JAVA)
        (tmp/"test.cpp").write_text(CPP)
        subprocess.run(["javac","-source","8","-target","8","-encoding","UTF-8","-d",str(tmp),str(tmp/"FloatCallFixture.java")],check=True)
        subprocess.run(shlex.split(os.environ.get("CC","cc"))+["-c",str(ROOT/"src/puff.c"),"-o",str(tmp/"puff.o")],check=True)
        subprocess.run(shlex.split(os.environ.get("CXX","c++"))+[
            "-std=c++17","-O0","-g0","-fno-exceptions","-fno-rtti",
            "-DJ2ME_ENABLE_JIT=0","-DJ2ME_ENABLE_FFMPEG=0","-I"+str(ROOT/"src"),
            str(tmp/"test.cpp"),str(tmp/"puff.o"),"-pthread","-lm","-o",str(tmp/"test")],check=True,cwd=ROOT)
        subprocess.run([str(tmp/"test"),str(tmp)],check=True,cwd=ROOT)

if __name__=="__main__":
    main()
