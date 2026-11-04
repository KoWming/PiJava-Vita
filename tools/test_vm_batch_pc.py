#!/usr/bin/env python3
"""Full-VM cursor-cache rollback regression; optional host-only loop benchmark.
Builds two actual JIT-disabled runtimes and runs identical Java bytecode.
"""
import argparse
import os
from pathlib import Path
import shlex
import statistics
import re
import subprocess
import tempfile

ROOT=Path(__file__).resolve().parents[1]
JAVA=r'''
public final class BatchLoopFixture {
    int field=7;
    static int result;
    float value=1.5f;
    static int integerLoop(int n) {
        int s=17;
        for(int i=0;i<n;i++) { s=(s*31+i)^(s>>>3); }
        return s;
    }
    static float floatLoop(int n) {
        float s=0.125f;
        for(int i=0;i<n;i++) { s=(s+0.0078125f)*0.5f; }
        return s;
    }
    static int heapLoop(int n) {
        BatchLoopFixture o=new BatchLoopFixture();
        int[] a=new int[16];
        int sum=0;
        for(int i=0;i<n;i++) {
            int k=i&15;
            a[k]=a[k]+o.field;
            o.field=(o.field+i)&255;
            sum^=a[k]+o.field;
        }
        result=sum;
        return sum;
    }
    static int callsAndErrors(int n) {
        BatchLoopFixture o=new BatchLoopFixture();
        int sum=0;
        for(int i=0;i<n;i++) sum+=o.get(i);
        try { int[] a=null; sum+=a.length; return -1; }
        catch(NullPointerException expected) {sum+=3;}
        try { int[] a=new int[1]; sum+=a[2]; return -2; }
        catch(ArrayIndexOutOfBoundsException expected) {sum+=5;}
        try { int z=0; sum+=n/z; return -3; }
        catch(ArithmeticException expected) {sum+=7;}
        return sum;
    }
    int get(int i) {return i+field;}
    public static int rawEdge(int bits) {
        return Float.floatToRawIntBits(Float.intBitsToFloat(bits));
    }
    public static int bitsLoop(int n) {
        int s=0x12345678;
        for(int i=0;i<n;i++) {
            s=Float.floatToRawIntBits(Float.intBitsToFloat(s));
            s=s*1664525+1013904223;
        }
        return s;
    }
    public static long run(int n) {
        long h=integerLoop(n);
        h=h*31+Float.floatToRawIntBits(floatLoop(n));
        h=h*31+heapLoop(n);
        h=h*31+callsAndErrors(n/8);
        return h;
    }
}
'''
CPP=r'''
#define main pijava_desktop_main
#include "j2mevm.cpp"
#undef main
#include <cassert>
int main(int argc,char** argv) {
    assert(argc==3);
    VMS_CL(g_classpath).push_back(argv[1]);
    VMS_CL(g_classpath).push_back("romfs/classes");
    const int cid=ensure_class("BatchLoopFixture");
    Method* method=find_method(cid,"run","(I)J",false);assert(method);
    uint64_t checksum=0;
    Method* bits=find_method(cid,"bitsLoop","(I)I",false);assert(bits);
    for(int n:{0,1,2,7,31,64,257,1024,2048,4096}) {
        const auto v=run(method,{Value::of_i(n)});assert(!VMS_EXEC(g_thrown)&&v.is_long);
        checksum=checksum*33+uint64_t(v.l);
        const auto raw=run(bits,{Value::of_i(n)});assert(!VMS_EXEC(g_thrown));
        checksum=checksum*33+uint32_t(raw.i);
    }
    Method* edge=find_method(cid,"rawEdge","(I)I",false);assert(edge);
    for(uint32_t u:{0u,0x80000000u,1u,0x7f800000u,0xff800000u,0x7fc12345u,0x7fa12345u,0xffa12345u,0x7f7fffffu}) {
        int32_t input;std::memcpy(&input,&u,sizeof(input));
        const auto got=run(edge,{Value::of_i(input)});assert(!VMS_EXEC(g_thrown)&&uint32_t(got.i)==u);
        checksum=checksum*33+uint32_t(got.i);
    }
    std::cout<<"CHECKSUM "<<checksum<<"\n";
    std::cout<<"OPCOUNTS "<<VMS_EXEC(g_fast_ops)<<" "<<VMS_EXEC(g_slow_ops)<<" "<<VMS_EXEC(g_fast_blocks)<<" "<<VMS_EXEC(g_fast_float241_ops)<<"\n";
    if(std::string(argv[2])=="bench") {
        const auto start=std::chrono::steady_clock::now();
        for(int i=0;i<10;++i) {
#ifdef TEST_FLOAT_BITS
            checksum^=uint32_t(run(bits,{Value::of_i(20000)}).i);
#else
            checksum^=uint64_t(run(method,{Value::of_i(20000)}).l);
#endif
        }
        auto us=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-start).count();
        std::cout<<"HOST_BENCH batch_pc="<<J2ME_OPT_BATCH_PC<<" fast_fallthrough="<<J2ME_OPT_FAST_FALLTHROUGH<<" float_bits="<<J2ME_OPT_FLOAT_BITS<<" elapsed_us="<<us<<" checksum="<<checksum<<" not_Vita_FPS=1\n";
    }
    std::cout<<"PASS full VM loops, fields, arrays, calls, exceptions batch_pc="<<J2ME_OPT_BATCH_PC<<"\n";
}
'''

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--benchmark',action='store_true')
    parser.add_argument('--fallthrough',action='store_true',help='compare early-stop fallthrough instead; keep cached PC disabled')
    parser.add_argument('--float-bits',action='store_true',help='compare exact native Float raw-payload calls; other experiments off')
    args=parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='pijava-batch-vm-') as name:
        td=Path(name)
        (td/'BatchLoopFixture.java').write_text(JAVA)
        (td/'test.cpp').write_text(CPP)
        subprocess.run(['javac','-source','8','-target','8','-encoding','UTF-8','-d',str(td),str(td/'BatchLoopFixture.java')],check=True)
        subprocess.run(shlex.split(os.environ.get('CC','cc'))+['-c',str(ROOT/'src/puff.c'),'-o',str(td/'puff.o')],check=True)
        checks=[]
        for enabled in (0,1):
            binary=td/('test'+str(enabled))
            subprocess.run(shlex.split(os.environ.get('CXX','c++'))+[
                '-std=c++17','-O2' if args.benchmark else '-O0','-g0','-fno-exceptions','-fno-rtti',
                '-DJ2ME_ENABLE_JIT=0','-DJ2ME_ENABLE_FFMPEG=0',
                '-DJ2ME_OPT_BATCH_PC='+str(0 if (args.fallthrough or args.float_bits) else enabled),
                '-DJ2ME_OPT_FAST_FALLTHROUGH='+str(enabled if args.fallthrough else 0),
                '-DJ2ME_OPT_FLOAT_BITS='+str(enabled if args.float_bits else 0),
                *(['-DTEST_FLOAT_BITS=1'] if args.float_bits else []),
                '-I'+str(ROOT/'src'),str(td/'test.cpp'),str(td/'puff.o'),'-pthread','-lm','-o',str(binary)],check=True,cwd=ROOT)
        timings={0:[],1:[]}
        rounds=7 if args.benchmark else 1
        for repeat in range(rounds):
            for enabled in ((0,1) if repeat%2==0 else (1,0)):
                binary=td/('test'+str(enabled))
                result=subprocess.run([str(binary),str(td),'bench' if args.benchmark else 'test'],check=True,cwd=ROOT,stdout=subprocess.PIPE,stderr=subprocess.PIPE,text=True)
                out=result.stdout
                print(out,end='')
                signature=tuple(s for s in out.splitlines() if s.startswith(('CHECKSUM ','OPCOUNTS ')))
                checks.append(signature)
                if args.benchmark:
                    timings[enabled].append(int(re.search(r'elapsed_us=(\d+)',out).group(1)))
        assert all(c==checks[0] for c in checks),checks
        print('PASS reference/experimental complete-runtime checksums and opcounts match')
        if args.benchmark:
            a,b=statistics.median(timings[0]),statistics.median(timings[1])
            print('ALTERNATING_MEDIAN reference_us=',a,'experimental_us=',b,'ratio=',a/b,'samples=',timings,'not_Vita_FPS=1')

if __name__=='__main__': main()
