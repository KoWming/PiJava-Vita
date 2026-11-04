#!/usr/bin/env python3
"""Differential full-VM leaf test: compile rollback and optimized runtimes.
Same Java fixture and deterministic raw inputs; checks results, exceptions,
class initialization and observed optimization coverage. No Vita SDK required.
"""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
JAVA = r'''
public final class MathCallFixture {
    static int initialized;
    static class Box {
        static int value=initialize();
        static int initialize() { initialized++; return 17; }
        static int constant() { return 23; }
    }
    static class Broken {
        static int value=fail();
        static int fail() { throw new RuntimeException("init failure"); }
        static int constant() { return 99; }
    }
    static float add(float a,float b) { return a+b; }
    static float sub(float a,float b) { return a-b; }
    static float mul(float a,float b) { return a*b; }
    static float div(float a,float b) { return a/b; }
    static float rem(float a,float b) { return a%b; }
    static float max(float a,float b) { return a>b?a:b; }
    static float neg(float a,float ignored) { return -a; }
    static float blend(float a,float b) { return (a+b)*0.5f; }
    static float convert(float a,float ignored) { return (float)(int)a; }
    static int abs(int a) { return a<0?-a:a; }
    static int choose(int a,int b) { return a-((a-b)&((a-b)>>31)); }
    static int fixed() { return 41; }
    static float array(float[] a,int i) { return a[i]*0.5f; }
    static synchronized float locked(float a) { return a+1.0f; }
    public static float run(float a,float b,int op) {
        switch(op) {
        case 0:return add(a,b); case 1:return sub(a,b); case 2:return mul(a,b);
        case 3:return div(a,b); case 4:return rem(a,b); case 5:return max(a,b);
        case 6:return neg(a,b); case 7:return blend(a,b); case 8:return convert(a,b);
        default:return locked(a);
        }
    }
    public static float bundled(float a,int op) {
        switch(op) {
        case 0:return javax.microedition.m3g.M3GMath.toRadians(a);
        case 1:return javax.microedition.m3g.M3GMath.toDegrees(a);
        case 2:return javax.microedition.m3g.M3GMath.acos(a);
        case 3:return javax.microedition.m3g.M3GMath.roundPositive(a);
        case 4:return javax.microedition.m3g.M3GMath.roundNegative(a);
        default:return javax.microedition.m3g.M3GMath.abs(a);
        }
    }
    public static int checkFailure() {
        try { Broken.constant(); return -1; }
        catch(ExceptionInInitializerError expected) { return 321; }
        catch(NoClassDefFoundError expected) { return 321; }
    }
    public static int check() {
        // constant() reads no statics: class initialization still MUST precede leaf.
        int v=Box.constant();
        if(initialized!=1 || Box.value!=17 || v!=23 || Box.constant()!=23) return -1;
        if(fixed()!=41 || abs(-7)!=7 || choose(7,11)!=11) return -2;
        try { array(null,0); return -3; } catch(NullPointerException expected) {}
        try { array(new float[1],1); return -4; } catch(ArrayIndexOutOfBoundsException expected) {}
        return 123;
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
    int cid=ensure_class("MathCallFixture");
    Method* check=find_method(cid,"check","()I",false);
    Method* method=find_method(cid,"run","(FFI)F",false);
    assert(check&&method);
    for(int i=0;i<2;++i) {const auto v=run(check,{});assert(v.i==123&&!VMS_EXEC(g_thrown));}
    Method* failure=find_method(cid,"checkFailure","()I",false);
    for(int i=0;i<2;++i){const auto v=run(failure,{});assert(v.i==321&&!VMS_EXEC(g_thrown));}
    uint64_t checksum=1469598103934665603ull;
    auto exercise=[&](uint32_t a,uint32_t b) {
        for(int op=0;op<10;++op) {
            VMS_EXEC(g_fast_float241_enabled)=false;
            const Value ref=run(method,{Value::of_i(int_bits(a)),Value::of_i(int_bits(b)),Value::of_i(op)});
            assert(!VMS_EXEC(g_thrown));
            VMS_EXEC(g_fast_float241_enabled)=true;
            const Value opt=run(method,{Value::of_i(int_bits(a)),Value::of_i(int_bits(b)),Value::of_i(op)});
            assert(!VMS_EXEC(g_thrown));
            if(uint32_t(ref.i)!=uint32_t(opt.i)) {
                std::cerr<<"float mismatch op="<<op<<" a="<<a<<" b="<<b<<" ref="<<uint32_t(ref.i)<<" opt="<<uint32_t(opt.i)<<"\n";
                std::abort();
            }
            checksum^=uint32_t(opt.i);checksum*=1099511628211ull;
        }
    };
    const uint32_t edges[]={0,0x80000000u,1u,0x007fffffu,0x00800000u,0x3f800000u,
        0xbf800000u,0x7f7fffffu,0xff7fffffu,0x7f800000u,0xff800000u,0x7fc12345u,0x7f812345u};
    for(uint32_t a:edges)for(uint32_t b:edges)exercise(a,b);
    // Exercise actual bundled helpers without replacing any Java implementation.
    Method* bundled=find_method(cid,"bundled","(FI)F",false);assert(bundled);
    for(int op=0;op<6;++op)for(uint32_t bits:edges){
        VMS_EXEC(g_fast_float241_enabled)=false;const Value ref=run(bundled,{Value::of_i(int_bits(bits)),Value::of_i(op)});
        VMS_EXEC(g_fast_float241_enabled)=true;const Value opt=run(bundled,{Value::of_i(int_bits(bits)),Value::of_i(op)});
        assert(ref.i==opt.i&&!VMS_EXEC(g_thrown));checksum^=uint32_t(opt.i);checksum*=1099511628211ull;
    }
    uint32_t seed=0x12345678u;
    for(int i=0;i<256;++i){seed=1664525u*seed+1013904223u;const uint32_t a=seed;seed=1664525u*seed+1013904223u;exercise(a,seed);}
    uint64_t math_calls=0,static_calls=0;
    for(const auto& c:VMS_CL(g_classes))for(const auto& m:c.methods) {
        if(m.read_leaf_kind==4)math_calls+=m.read_leaf_calls;
        if(m.flags&8)static_calls+=m.read_leaf_calls;
        if(m.name=="locked")assert(m.read_leaf_calls==0);
    }
#if J2ME_OPT_MATH_LEAF
    assert(math_calls>100 && static_calls>math_calls);
#else
    assert(math_calls==0 && static_calls==0);
#endif
    std::cout<<"CHECKSUM "<<checksum<<"\n";
    std::cout<<"PASS full VM math leaf="<<J2ME_OPT_MATH_LEAF<<" math_calls="<<math_calls<<" static_calls="<<static_calls<<"\n";
}
'''

def main():
    with tempfile.TemporaryDirectory(prefix="pijava-vm-math-") as td:
        td=Path(td)
        (td/"MathCallFixture.java").write_text(JAVA)
        (td/"test.cpp").write_text(CPP)
        subprocess.run(["javac","-source","8","-target","8","-encoding","UTF-8","-classpath",str(ROOT/"romfs/classes"),"-d",str(td),str(td/"MathCallFixture.java")],check=True)
        subprocess.run(shlex.split(os.environ.get("CC","cc"))+["-c",str(ROOT/"src/puff.c"),"-o",str(td/"puff.o")],check=True)
        checks=[]
        for enabled in (0,1):
            binary=td/("test"+str(enabled))
            subprocess.run(shlex.split(os.environ.get("CXX","c++"))+[
                "-std=c++17","-O0","-g0","-fno-exceptions","-fno-rtti",
                "-DJ2ME_ENABLE_JIT=0","-DJ2ME_ENABLE_FFMPEG=0","-DJ2ME_OPT_MATH_LEAF="+str(enabled),
                "-I"+str(ROOT/"src"),str(td/"test.cpp"),str(td/"puff.o"),"-pthread","-lm","-o",str(binary)],check=True,cwd=ROOT)
            result=subprocess.run([str(binary),str(td)],check=True,cwd=ROOT,text=True,stdout=subprocess.PIPE)
            print(result.stdout,end="")
            checks.append(next(line for line in result.stdout.splitlines() if line.startswith("CHECKSUM ")))
        assert checks[0]==checks[1],checks
        print("PASS rollback and optimized full-runtime checksums match")

if __name__=="__main__":
    main()
