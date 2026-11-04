#!/usr/bin/env python3
"""Compile actual read-leaf classifier/fast interpreter in a minimal fake VM.

No SDK or full VM build: test static/int/raw float/math leaves, rollback,
precise fuel and fallback isolation. Production fast-batch include is used
unchanged and opcode length decoding is extracted verbatim.
"""
from pathlib import Path
import argparse
import os
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--benchmark", action="store_true", help="also time warm getter vs fresh-frame interpreter setup (host-only microbenchmark)")
    options = parser.parse_args()
    native = (ROOT / "src/runtime/native_jit.inc").read_text(encoding="utf-8")
    begin = "static int jvm_op_length("
    end = "#if J2ME_ENABLE_JIT"
    assert native.count(begin) == native.count(end) == 1
    lengths = native[native.index(begin):native.index(end)]
    prefix = r'''
#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <string>
#include <utility>
#include <vector>
#define VMS_EXEC_ACCESSOR(...)
#define VMS_EXEC(n) n
#define VMS_CL(n) n
#define VMS_HEAP(n) n
#define VMS_NATIVE(n) n
#define J2ME_OPT_FAST_DISPATCH 1
#ifndef J2ME_OPT_MATH_LEAF
#define J2ME_OPT_MATH_LEAF 1
#endif
#define P61_OP(...)
struct Value {
    int32_t i=0,ref=0;int64_t l=0;bool is_long=false;
    static Value of_i(int32_t x){Value v;v.i=x;return v;}
    static Value of_ref(int x){Value v;v.ref=x;return v;}
    static Value of_l(int64_t x){Value v;v.l=x;v.is_long=true;return v;}
};
static int32_t int_bits(uint32_t x){int32_t v;std::memcpy(&v,&x,4);return v;}
static int32_t f_bits(float x){int32_t v;std::memcpy(&v,&x,4);return v;}
static float bits_f(int32_t x){float v;std::memcpy(&v,&x,4);return v;}
static int64_t as_long(Value x){return x.is_long?x.l:x.i;}
static uint16_t ru16(const uint8_t* p){return uint16_t((p[0]<<8)|p[1]);}
static int16_t rs16(const uint8_t* p){return int16_t(ru16(p));}
static int fcmp(float a,float b,int nan){return std::isnan(a)||std::isnan(b)?nan:a<b?-1:a>b?1:0;}
template<class T> static T java_fp_integer(float x){
    if(std::isnan(x))return 0;
    if(x>=float(std::numeric_limits<T>::max()))return std::numeric_limits<T>::max();
    if(x<=float(std::numeric_limits<T>::min()))return std::numeric_limits<T>::min();
    return T(x);
}
struct QuickSite{int kind=0,a=0,b=0;};
struct CpEntry{int tag=0,a=0;int64_t l=0;};
struct Method {
    bool native=false,has_rechecked_deadline=false;uint16_t flags=0,max_locals=4,max_stack=4;
    std::string name="get",desc="()F";std::vector<uint8_t> code;
    std::vector<int> handlers,cached_elapsed_gates;std::vector<QuickSite> quick;
    uint8_t read_leaf_kind=0;uint64_t read_leaf_calls=0,read_leaf_fallbacks=0;int class_id=0;
};
struct Frame{Method* method=nullptr;std::vector<Value> locals,stack;int pc=0,op_pc=0;};
struct Array{std::vector<Value> values;size_t size()const{return values.size();}
    Value get(size_t i)const{return values.at(i);}void set(size_t i,Value v){values.at(i)=v;}};
struct Obj{bool indexed_key=false;std::string array_desc="[F";std::vector<Value> fields;Array elems;};
struct Class{int init_state=2;std::vector<Value> statics;std::vector<CpEntry> cp;};
static std::vector<Obj> g_heap(3);static std::vector<Class> g_classes(1);
static uint64_t g_fast_ops=0,g_fast_blocks=0,g_slow_ops=0,g_fast_float241_ops=0,g_index_key_epoch=0;
static bool g_fast_float241_enabled=true;
static bool city_method_traced_name(const Method*){return false;}
static int32_t speed_rechecked_branch(Frame&,int,int32_t v){return v;}
static bool speed_cached_elapsed_branch(Frame&,int,int32_t v){return v>=0;}
'''
    tests = r'''
#include "interpreter_fast.inc"
static Method method(std::vector<uint8_t> code,std::string desc="()F"){
    Method m;m.code=code;m.desc=desc;m.quick.resize(code.size());return m;
}
static void success(Method& m,const std::vector<Value>& args,uint32_t bits,unsigned cost){
    Value result=Value::of_i(123);unsigned executed=99;
    assert(execute_read_leaf(&m,args.data(),int(args.size()),cost,result,executed));
    assert(uint32_t(result.i)==bits&&!result.is_long&&result.ref==0&&executed==cost);
}
static void fallback(Method& m,const std::vector<Value>& args,unsigned budget=96){
    Value result=Value::of_i(123);unsigned executed=99;
    const auto calls=m.read_leaf_calls,float_ops=g_fast_float241_ops;
    assert(!execute_read_leaf(&m,args.data(),int(args.size()),budget,result,executed));
    assert(result.i==123&&executed==0&&m.read_leaf_calls==calls);
    assert(g_fast_float241_ops==float_ops); // All failed speculation is invisible.
}
#if defined(__GNUC__)
__attribute__((noinline))
#endif
static Value fresh_frame_getter(Method& m,const Value* args){
    Frame frame;frame.method=&m;frame.locals.assign(std::max<int>(m.max_locals,3),Value{});
    frame.stack.reserve(m.max_stack);frame.locals[0]=args[0];
    const int done=execute_fast_batch(frame,96);assert(done==2&&m.code[frame.pc]==174);
    return frame.stack.back();
}
static void benchmark(Method& getter,const std::vector<Value>& self){
    constexpr unsigned iterations=1000000;volatile uint64_t sink=0;
    auto run=[&](bool leaf){
        const auto begin=std::chrono::steady_clock::now();
        for(unsigned i=0;i<iterations;++i){
            g_heap[1].fields[0]=Value::of_i(int_bits(0x3f000000u+(i&65535)));
            Value value;unsigned executed;
            if(leaf){const bool ok=execute_read_leaf(&getter,self.data(),1,96,value,executed);assert(ok);}
            else value=fresh_frame_getter(getter,self.data());
            sink+=uint32_t(value.i);
        }
        return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-begin).count()/double(iterations);
    };
    const double fresh=run(false),leaf=run(true);
    std::cout<<"host-only getter microbenchmark fresh_frame_ns="<<fresh<<" warm_leaf_ns="<<leaf
        <<" ratio="<<fresh/leaf<<" checksum="<<sink<<" (not full VM/Vita performance)\n";
}
int main(){
    const std::vector<Value> self{Value::of_ref(1)};
    auto getter=method({42,180,0,1,174});getter.quick[1]={1,0,0};
    g_heap[1].fields={Value::of_i(0)};
#ifdef J2ME_P61_PROF
    assert(!classify_read_leaf(getter));fallback(getter,self);
    std::cout<<"read_leaf diagnostic fallback PASS\n";
#else
    assert(classify_read_leaf(getter)==3);
    for(uint32_t bits:{0u,0x80000000u,0x3f800000u,0x7f800000u,0xff800000u,0x7fc12345u,0x7f812345u,1u}){
        g_heap[1].fields[0]=Value::of_i(int_bits(bits));success(getter,self,bits,3);
        fallback(getter,self,2);fallback(getter,self,0);
    }
    // Eligibility survives flag toggling, but execution must obey rollback.
    g_fast_float241_enabled=false;fallback(getter,self);assert(getter.read_leaf_kind==3);
    g_fast_float241_enabled=true;success(getter,self,1,3);
    auto cold=method({42,180,0,1,174});g_fast_float241_enabled=false;fallback(cold,self);
    g_fast_float241_enabled=true;cold.quick[1]={1,0,0};success(cold,self,1,3);
    auto unresolved=getter;unresolved.quick.clear();fallback(unresolved,self);
    unresolved=getter;unresolved.quick[1]={};fallback(unresolved,self);
    fallback(getter,{Value::of_ref(0)});fallback(getter,{Value::of_ref(99)});
    // Raw fload/fstore compact and indexed forms; no float arithmetic required.
    for(auto code:std::vector<std::vector<uint8_t>>{{35,69,36,174},{23,1,56,2,23,2,174}}){
        auto identity=method(code,"(F)F");success(identity,{self[0],Value::of_i(int_bits(0x7fa12345u))},0x7fa12345u,4);
    }
    auto array=method({42,180,0,1,27,48,174},"(I)F");array.quick[1]={1,0,0};
    g_heap[1].fields[0]=Value::of_ref(2);g_heap[2].elems.values={Value::of_i(int_bits(0xffc12345u))};
    success(array,{self[0],Value::of_i(0)},0xffc12345u,5);
    fallback(array,{self[0],Value::of_i(-1)});fallback(array,{self[0],Value::of_i(1)});
    g_heap[1].fields[0]=Value::of_ref(0);fallback(array,{self[0],Value::of_i(0)});
    g_heap[1].fields[0]=Value::of_ref(2);
    assert(g_heap[2].elems.values[0].i==int_bits(0xffc12345u));
    // Forward branches use only executed-path fuel, and count freturn itself.
    auto branch=method({27,153,0,5,36,174,37,174},"(IFF)F");
    success(branch,{self[0],Value::of_i(0),Value::of_i(44),Value::of_i(55)},55,4);
    success(branch,{self[0],Value::of_i(1),Value::of_i(44),Value::of_i(55)},44,4);
    fallback(branch,{self[0],Value::of_i(0),Value::of_i(44),Value::of_i(55)},3);
    // Existing ldc raw float constants already travel through Value::of_i.
    auto constant=method({18,1,174});g_classes[0].cp.resize(2);
    g_classes[0].cp[1]={4,int_bits(0x7fc45678u),0};success(constant,self,0x7fc45678u,2);
    auto integer=method({4,172},"()I");assert(classify_read_leaf(integer)==1);
    g_fast_float241_enabled=false;success(integer,self,1,2);g_fast_float241_enabled=true;
    auto object_arg=method({4,172},"(Lpkg/Foo;)I");assert(classify_read_leaf(object_arg)==1);
    auto reference=method({42,176},"()Ljava/lang/Object;");
    {Value result;unsigned executed;assert(execute_read_leaf(&reference,self.data(),1,2,result,executed));assert(result.ref==1&&executed==2);}
    // 96-byte structural limit and exact final return fuel.
    auto longest=method(std::vector<uint8_t>(94,0));longest.code.insert(longest.code.end(),{35,174});
    success(longest,{self[0],Value::of_i(77)},77,96);fallback(longest,{self[0],Value::of_i(77)},95);
    longest.code.insert(longest.code.begin(),0);assert(!classify_read_leaf(longest));
    // No calls, heap writes, static reads, loops, handlers, monitors or wide values.
    for(auto code:std::vector<std::vector<uint8_t>>{{42,182,0,1,174},{184,0,1,174},
        {42,181,0,1,174},{179,0,1,174},{178,0,1,174},
        {42,3,35,81,174},{167,0,0},{42,194,35,174},{42,180,0},
        {167,0,2,174},{167,255,255}}){
        auto rejected=method(code);assert(!classify_read_leaf(rejected));fallback(rejected,self);
    }
    for(const std::string desc:{"()J","()D","(J)F","(D)F"}){
        auto rejected=method({35,174},desc);assert(!classify_read_leaf(rejected));
    }
    for(uint16_t flag:{uint16_t(0x20),uint16_t(0x100),uint16_t(0x400)}){
        auto rejected=getter;rejected.flags=flag;assert(!classify_read_leaf(rejected));
    }
    auto handled=getter;handled.handlers={1};assert(!classify_read_leaf(handled));
    auto wide=getter;wide.max_locals=9;assert(!classify_read_leaf(wide));
    auto native=getter;native.native=true;assert(!classify_read_leaf(native));
    auto constructor=getter;constructor.name="<init>";assert(!classify_read_leaf(constructor));
    auto clocked=getter;clocked.has_rechecked_deadline=true;assert(!classify_read_leaf(clocked));
    clocked=getter;clocked.cached_elapsed_gates={1};assert(!classify_read_leaf(clocked));
    auto tall=getter;tall.max_stack=9;assert(!classify_read_leaf(tall));
    fallback(integer,{});fallback(integer,std::vector<Value>(9,Value::of_i(0)));
    auto narrow=integer;narrow.max_locals=0;fallback(narrow,self);
    {Value value;unsigned executed=99;assert(!execute_read_leaf(&integer,nullptr,1,96,value,executed)&&executed==0);}
    assert(g_fast_float241_ops==0); // Raw transport never counts as float math.
    auto statint=method({8,172},"()I");statint.flags=8;statint.max_locals=0;statint.max_stack=1;
    auto statfloat=method({12,174});statfloat.flags=8;statfloat.max_locals=0;statfloat.max_stack=1;
#if J2ME_OPT_MATH_LEAF
    assert(classify_read_leaf(statint)==1);success(statint,{},5,2);
    fallback(statint,self); // Must not grow the local limit to accept bogus arguments.
    g_fast_float241_enabled=false;success(statint,{},5,2);fallback(statfloat,{});
    g_fast_float241_enabled=true;assert(classify_read_leaf(statfloat)==4);
    auto before=g_fast_float241_ops;success(statfloat,{},uint32_t(f_bits(1.0f)),2);
    assert(g_fast_float241_ops==before+1);
    fallback(statfloat,{},1); // fconst executes, freturn has no fuel: roll it back.
    for(int op:{11,12,13}){
        auto constant=method({uint8_t(op),174});assert(classify_read_leaf(constant)==4);
        success(constant,self,uint32_t(f_bits(float(op-11))),2);
    }
    const std::vector<Value> two{self[0],Value::of_i(f_bits(7.5f)),Value::of_i(f_bits(2.0f))};
    for(auto pair:std::vector<std::pair<int,float>>{{98,9.5f},{102,5.5f},{106,15.0f},{110,3.75f},{114,1.5f}}){
        auto math=method({35,36,uint8_t(pair.first),174},"(FF)F");assert(classify_read_leaf(math)==4);
        before=g_fast_float241_ops;success(math,two,uint32_t(f_bits(pair.second)),4);
        assert(g_fast_float241_ops==before+1);fallback(math,two,3);
        g_fast_float241_enabled=false;fallback(math,two);g_fast_float241_enabled=true;
    }
    auto neg=method({35,118,174},"(F)F");
    success(neg,{self[0],Value::of_i(0)},0x80000000u,3);
    success(neg,{self[0],Value::of_i(int_bits(0x80000000u))},0,3);
    auto mul=method({35,36,106,174},"(FF)F");
    success(mul,{self[0],Value::of_i(int_bits(0x80000000u)),Value::of_i(f_bits(2))},0x80000000u,4);
    auto itof=method({27,134,174},"(I)F");assert(classify_read_leaf(itof)==4);
    success(itof,{self[0],Value::of_i(16777217)},uint32_t(f_bits(16777216.0f)),3);
    auto ftoi=method({35,139,172},"(F)I");assert(classify_read_leaf(ftoi)==4);
    for(auto pair:std::vector<std::pair<uint32_t,int32_t>>{{uint32_t(f_bits(-3.9f)),-3},
        {0x7f800000u,INT32_MAX},{0xff800000u,INT32_MIN},{0x7fc12345u,0}})
        success(ftoi,{self[0],Value::of_i(int_bits(pair.first))},uint32_t(pair.second),3);
    for(int op:{149,150}){
        auto cmp=method({35,36,uint8_t(op),172},"(FF)I");assert(classify_read_leaf(cmp)==4);
        success(cmp,two,1,4);
        success(cmp,{self[0],Value::of_i(0),Value::of_i(int_bits(0x80000000u))},0,4);
        success(cmp,{self[0],Value::of_i(int_bits(0x7fc12345u)),two[2]},uint32_t(op==149?-1:1),4);
    }
    // One speculative fconst succeeds before fadd declines a nonfinite input.
    auto nonfinite=method({12,35,98,174},"(F)F");
    for(uint32_t bits:{0x7f800000u,0xff800000u,0x7fc12345u,0x7f812345u})
        fallback(nonfinite,{self[0],Value::of_i(int_bits(bits))});
    // Overflow result is allowed by the SAME batch, but a later arithmetic op
    // sees that nonfinite operand and declines after the earlier ops counted.
    auto overflow=method({35,36,106,12,98,174},"(FF)F");
    fallback(overflow,{self[0],Value::of_i(int_bits(0x7f7fffffu)),Value::of_i(f_bits(2))});
    // Retry through ordinary fast batches counts the prefix exactly once.
    before=g_fast_float241_ops;fallback(nonfinite,{self[0],Value::of_i(int_bits(0x7f800000u))});
    Frame slow;slow.method=&nonfinite;slow.locals={self[0],Value::of_i(int_bits(0x7f800000u))};
    assert(execute_fast_batch(slow,96)==2&&slow.pc==2&&g_fast_float241_ops==before+1);
    auto unresolved_math=method({12,87,42,180,0,1,174});fallback(unresolved_math,self);
    auto statarg=method({26,27,96,172},"(II)I");statarg.flags=8;statarg.max_locals=2;
    success(statarg,{Value::of_i(6),Value::of_i(7)},13,4);
#else
    assert(!classify_read_leaf(statint));fallback(statint,{});
    assert(!classify_read_leaf(statfloat));fallback(statfloat,{});
    for(auto code:std::vector<std::vector<uint8_t>>{{11,174},{35,36,98,174},
        {35,118,174},{27,134,174},{35,139,172},{35,36,149,172},{35,36,150,172}}){
        auto math=method(code);assert(!classify_read_leaf(math));fallback(math,self);
    }
    assert(g_fast_float241_ops==0);
#endif
    std::cout<<"read_leaf transport/static/math/fallback/budget/rollback PASS math="<<J2ME_OPT_MATH_LEAF<<"\n";
#ifdef READ_LEAF_BENCHMARK
    benchmark(getter,self);
#endif
#endif
}
'''
    with tempfile.TemporaryDirectory(prefix="pijava-read-leaf-") as tmp:
        source = Path(tmp) / "test.cpp"
        source.write_text(prefix + lengths + tests, encoding="utf-8")
        for mode in ("normal", "rollback", "diagnostic"):
            binary = Path(tmp) / mode
            command = shlex.split(os.environ.get("CXX", "c++")) + [
                "-std=c++17", "-O2", "-Wall", "-Wextra", "-Wno-misleading-indentation",
                "-Wno-unused-function", "-Wno-unused-variable", "-I", str(ROOT / "src"),
                str(source), "-o", str(binary),
            ]
            if mode == "diagnostic":
                command.append("-DJ2ME_P61_PROF")
            elif mode == "rollback":
                command.append("-DJ2ME_OPT_MATH_LEAF=0")
            elif options.benchmark:
                command.append("-DREAD_LEAF_BENCHMARK")
            subprocess.run(command, check=True)
            subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
