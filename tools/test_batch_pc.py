#!/usr/bin/env python3
"""Differential test of production cached-PC fast batches in a minimal fake VM.

Extracts only the fake-VM prefix from test_read_leaf.py (without executing it),
uses the production opcode-length decoder and includes interpreter_fast.inc
unchanged. Value is that fixture's noncompact mock, NOT production Value. This
checks fast-batch behavior/publication, not full-VM exception/GC semantics.
--benchmark compiles once and runs both implementations in one process, with
alternating repeated timings, executed opcode counts and state checksums. Host
microbenchmarks do not predict FPS or Vita performance.
"""
from pathlib import Path
import argparse
import ast
import os
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def fake_vm_prefix():
    tree = ast.parse((ROOT / "tools/test_read_leaf.py").read_text(encoding="utf-8"))
    main = next(node for node in tree.body if isinstance(node, ast.FunctionDef) and node.name == "main")
    assignments = [node for node in main.body if isinstance(node, ast.Assign)
                   and any(isinstance(target, ast.Name) and target.id == "prefix" for target in node.targets)]
    if len(assignments) != 1:
        raise RuntimeError("expected one literal fake-VM prefix in test_read_leaf.main")
    prefix = ast.literal_eval(assignments[0].value)
    # Watch publication only when testing the wrapper; explicit true/false calls
    # intentionally bypass the wrapper's metadata/profile eligibility decisions.
    prefix = prefix.replace("#define P61_OP(...)", """#ifdef J2ME_P61_PROF
#define P61_OP(method, pc, op) batch_profile(fr, pc, op)
#else
#define P61_OP(...)
#endif""")
    prefix = prefix.replace("static int32_t speed_rechecked_branch(Frame&,int,int32_t v){return v;}",
                            "static int32_t speed_rechecked_branch(Frame&,int,int32_t);")
    prefix = prefix.replace("static bool speed_cached_elapsed_branch(Frame&,int,int32_t v){return v>=0;}",
                            "static bool speed_cached_elapsed_branch(Frame&,int,int32_t);")
    return prefix


HARNESS = r'''
#include <array>
#include <cstdlib>
#include <iomanip>
#include <numeric>
#include <sstream>
#include <stdexcept>
#define J2ME_OPT_BATCH_PC 1
static bool watch_publication=false;
static uint64_t observed_helpers=0,observed_profile=0;
static void require(bool ok,const std::string& message){
    if(!ok)throw std::runtime_error(message);
}
static void batch_profile(Frame& fr,int pc,unsigned){
    if(watch_publication){++observed_profile;require(fr.pc==pc,"P61 saw unpublished Frame.pc");}
}
static int32_t speed_rechecked_branch(Frame& fr,int pc,int32_t v){
    if(watch_publication){++observed_helpers;require(fr.pc==pc,"deadline helper saw unpublished Frame.pc");}
    return v;
}
static bool speed_cached_elapsed_branch(Frame& fr,int pc,int32_t v){
    if(watch_publication){++observed_helpers;require(fr.pc==pc,"elapsed helper saw unpublished Frame.pc");}
    return v>=0;
}
#include "interpreter_fast.inc"

struct Code {
    std::vector<uint8_t> bytes;
    std::vector<std::pair<std::string,int>> labels;
    std::vector<std::pair<int,std::string>> fixups;
    void emit(std::initializer_list<int> ops){for(int op:ops)bytes.push_back(uint8_t(op));}
    void mark(const std::string& name){labels.push_back({name,int(bytes.size())});}
    void jump(int op,const std::string& name){fixups.push_back({int(bytes.size()),name});emit({op,0,0});}
    std::vector<uint8_t> finish(){
        for(const auto& fix:fixups){
            auto it=std::find_if(labels.begin(),labels.end(),[&](const auto& item){return item.first==fix.second;});
            require(it!=labels.end(),"missing branch label");
            int delta=it->second-fix.first;require(delta>=-32768&&delta<=32767,"branch offset overflow");
            bytes[fix.first+1]=uint8_t(uint16_t(delta)>>8);bytes[fix.first+2]=uint8_t(delta);
        }
        return bytes;
    }
};
struct State {
    Frame frame;
    std::vector<Obj> heap;
    std::vector<Class> classes;
    uint64_t fast_ops=0,fast_blocks=0,slow_ops=0,float_ops=0,index_epoch=0;
    bool float_enabled=true;
};
static State capture(const Frame& frame){
    return {frame,g_heap,g_classes,g_fast_ops,g_fast_blocks,g_slow_ops,g_fast_float241_ops,
            g_index_key_epoch,g_fast_float241_enabled};
}
static void restore(const State& state){
    g_heap=state.heap;g_classes=state.classes;g_fast_ops=state.fast_ops;
    g_fast_blocks=state.fast_blocks;g_slow_ops=state.slow_ops;
    g_fast_float241_ops=state.float_ops;g_index_key_epoch=state.index_epoch;
    g_fast_float241_enabled=state.float_enabled;
}
static bool equal_value(const Value& a,const Value& b){
    return a.i==b.i&&a.ref==b.ref&&a.l==b.l&&a.is_long==b.is_long;
}
static bool equal_values(const std::vector<Value>& a,const std::vector<Value>& b){
    return a.size()==b.size()&&std::equal(a.begin(),a.end(),b.begin(),equal_value);
}
static bool equal_state(const State& a,const State& b){
    if(a.frame.method!=b.frame.method||a.frame.pc!=b.frame.pc||a.frame.op_pc!=b.frame.op_pc||
       !equal_values(a.frame.locals,b.frame.locals)||!equal_values(a.frame.stack,b.frame.stack)||
       a.fast_ops!=b.fast_ops||a.fast_blocks!=b.fast_blocks||a.slow_ops!=b.slow_ops||
       a.float_ops!=b.float_ops||a.index_epoch!=b.index_epoch||a.float_enabled!=b.float_enabled||
       a.heap.size()!=b.heap.size()||a.classes.size()!=b.classes.size())return false;
    for(size_t i=0;i<a.heap.size();++i){
        const auto& x=a.heap[i];const auto& y=b.heap[i];
        if(x.indexed_key!=y.indexed_key||x.array_desc!=y.array_desc||
           !equal_values(x.fields,y.fields)||!equal_values(x.elems.values,y.elems.values))return false;
    }
    for(size_t i=0;i<a.classes.size();++i){
        const auto& x=a.classes[i];const auto& y=b.classes[i];
        if(x.init_state!=y.init_state||!equal_values(x.statics,y.statics)||x.cp.size()!=y.cp.size())return false;
        for(size_t j=0;j<x.cp.size();++j)
            if(x.cp[j].tag!=y.cp[j].tag||x.cp[j].a!=y.cp[j].a||x.cp[j].l!=y.cp[j].l)return false;
    }
    return true;
}
static uint64_t checksum(const State& state){
    uint64_t sum=1469598103934665603ull;
    auto mix=[&](uint64_t x){sum=(sum^x)*1099511628211ull;};
    auto values=[&](const std::vector<Value>& xs){mix(xs.size());for(const auto& v:xs){
        mix(uint32_t(v.i));mix(uint32_t(v.ref));mix(uint64_t(v.l));mix(v.is_long);}};
    mix(uint32_t(state.frame.pc));mix(uint32_t(state.frame.op_pc));
    values(state.frame.locals);values(state.frame.stack);
    mix(state.fast_ops);mix(state.fast_blocks);mix(state.slow_ops);mix(state.float_ops);mix(state.index_epoch);
    mix(state.float_enabled);
    for(const auto& obj:state.heap){mix(obj.indexed_key);for(char c:obj.array_desc)mix(uint8_t(c));
        values(obj.fields);values(obj.elems.values);}
    for(const auto& cls:state.classes){mix(cls.init_state);values(cls.statics);
        for(const auto& cp:cls.cp){mix(cp.tag);mix(uint32_t(cp.a));mix(uint64_t(cp.l));}}
    return sum;
}
struct Test {std::string name;Method method;State initial;};
static Test test(std::string name,std::vector<uint8_t> code,bool valid=true){
    Test t;t.name=std::move(name);t.method.code=std::move(code);t.method.quick.resize(t.method.code.size());
    t.method.max_locals=16;t.method.max_stack=16;
    if(valid){
        std::vector<bool> starts(t.method.code.size());
        for(size_t pc=0;pc<t.method.code.size();){
            starts[pc]=true;int length=jvm_op_length(t.method.code,int(pc));
            require(length>0&&pc+size_t(length)<=t.method.code.size(),"bad bytecode length: "+t.name);
            pc+=size_t(length);
        }
        for(size_t pc=0;pc<t.method.code.size();pc+=jvm_op_length(t.method.code,int(pc))){
            unsigned op=t.method.code[pc];
            if((op>=153&&op<=167)||op==198||op==199){
                int target=int(pc)+rs16(t.method.code.data()+pc+1);
                require(target>=0&&size_t(target)<starts.size()&&starts[target],"bad branch target: "+t.name);
            }
            if(op>=178&&op<=181)t.method.quick[pc]={1,0,0};
        }
    }
    auto& s=t.initial;s.frame.locals.resize(16);s.frame.stack.reserve(16);s.frame.op_pc=12345;
    s.frame.locals[0]=Value::of_ref(1);s.frame.locals[1]=Value::of_i(9);
    s.frame.locals[2]=Value::of_ref(2);s.frame.locals[3]=Value::of_i(f_bits(1.25f));
    s.heap.resize(4);s.heap[1].indexed_key=true;s.heap[1].fields={Value::of_i(17),Value::of_ref(2)};
    s.heap[2].array_desc="[I";s.heap[2].elems.values={Value::of_i(3),Value::of_i(7),Value::of_i(11)};
    s.classes.resize(1);s.classes[0].statics={Value::of_i(23)};s.classes[0].cp.resize(4);
    s.classes[0].cp[1]={3,29,0};s.classes[0].cp[2]={4,f_bits(0.125f),0};s.classes[0].cp[3]={5,0,INT64_C(1234567890123)};
    s.fast_ops=31;s.fast_blocks=7;s.slow_ops=11;s.float_ops=13;s.index_epoch=19;
    return t;
}
static Code loop_code(int kind){
    Code c;c.mark("loop");
    if(kind==0)c.emit({27,6,104,16,7,96,60}); // int accumulator = accumulator*3+7
    else if(kind==1)c.emit({37,18,2,98,70}); // binary32 accumulator += 0.125
    else {
        c.emit({42,89,180,0,1,4,96,181,0,1}); // indexed-key field increment
        c.emit({44,3,44,3,46,4,96,79});       // array[0] increment
        c.emit({178,0,1,4,96,179,0,1});     // static increment
    }
    c.emit({132,4,255,21,4});c.jump(157,"loop");c.emit({177});return c;
}
static std::vector<Test> programs(){
    std::vector<Test> tests;
    auto add=[&](const std::string& name,std::initializer_list<uint8_t> ops)->Test&{
        tests.push_back(test(name,std::vector<uint8_t>(ops)));return tests.back();};
    add("constants-locals-wide",{0,1,75,2,59,16,128,54,5,17,127,255,54,6,18,1,54,7,
        19,0,2,56,8,20,0,3,55,9,22,9,136,54,10,9,88,10,88,177});
    add("stack-shuffles",{4,5,90,95,89,87,88,87,177});
    add("integer-overflow-shift",{18,1,2,96,16,31,120,116,4,124,2,126,7,128,8,130,145,146,147,133,136,177});
    add("fields-statics-epoch",{42,89,180,0,1,4,96,181,0,1,178,0,1,5,104,179,0,1,177});
    for(int kind=0;kind<3;++kind){auto code=loop_code(kind);tests.push_back(test("backloop-"+std::to_string(kind),code.finish()));tests.back().initial.frame.locals[4]=Value::of_i(23);}
    for(int op=153;op<=166;++op)for(int input:{-1,0,1}){
        Code c;if(op<=158)c.emit({27});else if(op>=165)c.emit({42,44});else c.emit({27,3});
        c.jump(op,"taken");c.emit({4,60});c.jump(167,"end");c.mark("taken");c.emit({5,60});c.mark("end");c.emit({177});
        tests.push_back(test("branch-"+std::to_string(op)+"-"+std::to_string(input),c.finish()));
        tests.back().initial.frame.locals[1]=Value::of_i(input);
    }
    for(int op:{198,199})for(int ref:{0,1}){
        Code c;c.emit({42});c.jump(op,"end");c.emit({4,60});c.mark("end");c.emit({177});
        tests.push_back(test("nullbranch-"+std::to_string(op)+"-"+std::to_string(ref),c.finish()));
        tests.back().initial.frame.locals[0]=Value::of_ref(ref);
    }
    for(int op=46;op<=53;++op)add("array-read-"+std::to_string(op),{44,4,uint8_t(op),177});
    for(int op:{79,80,81,82,84,85,86}){
        auto& t=add("array-write-"+std::to_string(op),{44,4,17,255,254,uint8_t(op),44,190,177});
        if(op==80||op==82)t.initial.frame.stack={};
    }
    auto& boolean_array=add("boolean-store",{44,3,8,84,177});boolean_array.initial.heap[2].array_desc="[Z";
    for(int ref:{0,-1,99}){
        auto& t=add("bad-array-ref-"+std::to_string(ref),{44,3,46,177});t.initial.frame.locals[2]=Value::of_ref(ref);
        auto& u=add("bad-field-ref-"+std::to_string(ref),{42,180,0,1,177});u.initial.frame.locals[0]=Value::of_ref(ref);
    }
    for(int idx:{-1,3,99}){
        auto& t=add("array-bounds-read-"+std::to_string(idx),{44,27,46,177});t.initial.frame.locals[1]=Value::of_i(idx);
        auto& u=add("array-bounds-write-"+std::to_string(idx),{44,27,8,79,177});u.initial.frame.locals[1]=Value::of_i(idx);
    }
    for(int op:{108,112})for(int divisor:{0,-1,3}){
        auto& t=add("division-"+std::to_string(op)+"-"+std::to_string(divisor),{26,27,uint8_t(op),177});
        t.initial.frame.locals[0]=Value::of_i(INT32_MIN);t.initial.frame.locals[1]=Value::of_i(divisor);
    }
    for(int op:{178,179,180,181})for(int failure=0;failure<6;++failure){
        Code c;if(op>=180)c.emit({42});if(op==179||op==181)c.emit({4});
        int pc=int(c.bytes.size());c.emit({op,0,1,177});
        tests.push_back(test("unresolved-"+std::to_string(op)+"-"+std::to_string(failure),c.finish()));
        auto& t=tests.back();auto& site=t.method.quick[pc];
        switch(failure){case 0:site.kind=0;break;case 1:site.a=-1;break;case 2:site.a=99;break;
            case 3:site.b=-1;break;case 4:site.b=99;break;case 5:t.method.quick.clear();break;}
    }
    auto& uninit=add("static-uninitialized",{178,0,1,177});uninit.initial.classes[0].init_state=0;
    for(int op:{98,102,106,110,114,149,150})for(uint32_t bits:{0u,0x80000000u,0x3fc00000u,0x7f7fffffu,0x7f800000u,0xff800000u,0x7fc12345u,0x7f812345u}){
        auto& t=add("float-"+std::to_string(op)+"-"+std::to_string(bits),{35,36,uint8_t(op),177});
        t.initial.frame.locals[1]=Value::of_i(int_bits(bits));t.initial.frame.locals[2]=Value::of_i(f_bits(2.0f));
    }
    for(int op:{118,139})for(uint32_t bits:{0u,0x80000000u,0x3fc00000u,0x7f800000u,0xff800000u,0x7fc12345u}){
        auto& t=add("float-unary-"+std::to_string(op)+"-"+std::to_string(bits),{35,uint8_t(op),177});
        t.initial.frame.locals[1]=Value::of_i(int_bits(bits));
    }
    add("float-constants-conversion",{11,12,98,13,106,118,139,134,177});
    auto& disabled=add("float-disabled",{0,12,177});disabled.initial.float_enabled=false;
    add("float-zero-divisor",{12,11,110,177});
    auto& overflow=add("float-overflow-result",{35,36,106,177});
    overflow.initial.frame.locals[1]=Value::of_i(f_bits(3.4e38f));
    overflow.initial.frame.locals[2]=Value::of_i(f_bits(2.0f));
    for(auto ops:std::vector<std::vector<uint8_t>>{{16},{17,0},{21},{132,0},{167,0},{180,0},{18},{19,0},{20,0}})
        tests.push_back(test("truncated-"+std::to_string(tests.size()),ops,false));
    for(auto ops:std::vector<std::vector<uint8_t>>{{87},{88},{89},{90},{95},{96},{46},{79},{181,0,1},{153,0,0},{159,0,0},{54,0}})
        tests.push_back(test("underflow-"+std::to_string(tests.size()),ops));
    add("unsupported-invoke",{0,184,0,1,177});add("unsupported-aastore",{44,3,42,83,177});
    auto& no_local=add("invalid-local",{21,255,177});(void)no_local;
    auto& bad_cp=add("invalid-constant",{18,255,177});(void)bad_cp;
    for(int pc:{-1,999}){auto& t=add("invalid-entry-pc-"+std::to_string(pc),{0,177});t.initial.frame.pc=pc;}
    auto& initial_stack=add("initial-stack-and-op-pc",{96,59,177});initial_stack.initial.frame.stack={Value::of_i(5),Value::of_i(8)};
    return tests;
}
using Batch=int(*)(Frame&,int);
static uint64_t comparisons=0;
static void differential(Test& t){
    t.initial.frame.method=&t.method;
    for(int budget:{0,1,2,7,64,1024}){
        restore(t.initial);Frame old=t.initial.frame;int old_done=execute_fast_batch_impl<false>(old,budget);State expected=capture(old);
        restore(t.initial);Frame cached=t.initial.frame;int cached_done=execute_fast_batch_impl<true>(cached,budget);State actual=capture(cached);
        require(old_done==cached_done&&equal_state(expected,actual),t.name+" mismatch budget="+std::to_string(budget));
        require(cached_done>=0&&cached_done<=budget,t.name+" invalid fuel");
        if(budget==0)require(equal_state(actual,t.initial),t.name+" zero-budget mutated state");
        ++comparisons;
        // Repeated small batches additionally check handoff from published state.
        restore(t.initial);old=t.initial.frame;cached=t.initial.frame;State old_state=t.initial,cached_state=t.initial;
        if(budget)for(int round=0;round<32;++round){
            restore(old_state);old_done=execute_fast_batch_impl<false>(old,budget);old_state=capture(old);
            restore(cached_state);cached_done=execute_fast_batch_impl<true>(cached,budget);cached_state=capture(cached);
            require(old_done==cached_done&&equal_state(old_state,cached_state),t.name+" resumed mismatch budget="+std::to_string(budget));
            ++comparisons;if(!old_done)break;
        }
    }
}
static void wrapper_checks(){
    for(int mode=0;mode<3;++mode){
        auto t=test("wrapper",{0,27,uint8_t(mode==2?156:157),0,3,177});
        t.method.has_rechecked_deadline=mode==1;if(mode==2)t.method.cached_elapsed_gates={2};
        t.initial.frame.method=&t.method;restore(t.initial);Frame expected=t.initial.frame;
        int a=execute_fast_batch_impl<false>(expected,64);auto state=capture(expected);
        restore(t.initial);Frame actual=t.initial.frame;watch_publication=true;
        int b=execute_fast_batch(actual,64);watch_publication=false;
        require(a==b&&equal_state(state,capture(actual)),"wrapper differs from baseline");
    }
    require(observed_helpers==2,"metadata fallback helpers not reached");
#ifdef J2ME_P61_PROF
    require(observed_profile>0,"diagnostic P61 fallback not observed");
#endif
    auto mutation=test("epoch",{42,4,181,0,1,177});mutation.initial.frame.method=&mutation.method;
    restore(mutation.initial);Frame fr=mutation.initial.frame;
    require(execute_fast_batch_impl<true>(fr,64)==3&&g_index_key_epoch==20&&g_heap[1].fields[0].i==1,
            "field write/index epoch fixture did not execute");
}
struct Sample{double ns_per_op;uint64_t ops,hash;};
static Sample timed(Test& t,Batch execute){
    restore(t.initial);Frame fr=t.initial.frame;uint64_t ops=0;
    auto begin=std::chrono::steady_clock::now();
    for(;;){int n=execute(fr,1024);ops+=unsigned(n);if(n<1024)break;}
    auto end=std::chrono::steady_clock::now();
    require(fr.pc>=0&&size_t(fr.pc)<t.method.code.size()&&t.method.code[fr.pc]==177,"benchmark stopped before return");
    require(fr.locals[4].i==0,"benchmark loop failed to terminate");
    require(ops>0,"empty benchmark");
    return {std::chrono::duration<double,std::nano>(end-begin).count()/double(ops),ops,checksum(capture(fr))};
}
static void benchmark(int iterations,int repeats){
    volatile uint64_t sink=0;
    for(int kind=0;kind<3;++kind){
        Code code=loop_code(kind);auto t=test(kind==0?"int-loop":kind==1?"float-loop":"fields-array-mix",code.finish());
        t.initial.frame.method=&t.method;t.initial.frame.locals[4]=Value::of_i(iterations);
        auto warm_old=timed(t,execute_fast_batch_impl<false>),warm_new=timed(t,execute_fast_batch_impl<true>);
        require(warm_old.ops==warm_new.ops&&warm_old.hash==warm_new.hash,"benchmark warmup differential");
        std::array<std::vector<double>,2> timings;
        for(int repeat=0;repeat<repeats;++repeat){
            Sample samples[2];for(int slot=0;slot<2;++slot){int which=slot^(repeat&1);
                samples[which]=timed(t,which?execute_fast_batch_impl<true>:execute_fast_batch_impl<false>);
                sink^=samples[which].hash+uint64_t(repeat+which);
            }
            require(samples[0].ops==samples[1].ops&&samples[0].hash==samples[1].hash,"benchmark differential");
            for(int which=0;which<2;++which)timings[which].push_back(samples[which].ns_per_op);
            std::cout<<"sample workload="<<t.name<<" repeat="<<repeat<<" order="<<(repeat&1?"cached,baseline":"baseline,cached")
                <<" ops="<<samples[0].ops<<" baseline_ns/op="<<samples[0].ns_per_op
                <<" cached_ns/op="<<samples[1].ns_per_op<<" checksum="<<samples[0].hash<<"\n";
        }
        for(auto& times:timings)std::sort(times.begin(),times.end());
        double old=timings[0][timings[0].size()/2],cached=timings[1][timings[1].size()/2];
        std::cout<<"summary workload="<<t.name<<" baseline_median_ns/op="<<old<<" cached_median_ns/op="<<cached
            <<" baseline_over_cached="<<old/cached<<" checksum="<<warm_old.hash<<"\n";
    }
    std::cout<<"host-only minimal-mock benchmark sink="<<sink<<"; not full VM, FPS, or Vita performance\n";
}
int main(int argc,char** argv){
    try{
        auto tests=programs();for(auto& t:tests)differential(t);wrapper_checks();
        std::cout<<"batch_pc differential PASS programs="<<tests.size()<<" state_comparisons="<<comparisons
            <<" budgets=0,1,2,7,64,1024 mock_Value=noncompact production_include=unchanged";
#ifdef J2ME_P61_PROF
        std::cout<<" profile_fallback=checked";
#endif
        std::cout<<"\n"<<std::fixed<<std::setprecision(3);
        if(argc>1)benchmark(std::stoi(argv[1]),std::stoi(argv[2]));
    }catch(const std::exception& error){std::cerr<<"FAIL: "<<error.what()<<"\n";return 1;}
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--benchmark", action="store_true", help="run alternating host-only timed workloads")
    parser.add_argument("--iterations", type=int, default=250000, help="loop iterations per benchmark sample (default: 250000)")
    parser.add_argument("--repeats", type=int, default=7, help="alternating timed pairs per workload (default: 7)")
    parser.add_argument("--profile", action="store_true", help="compile with P61 diagnostics and verify wrapper publication fallback")
    options = parser.parse_args()
    if not 1 <= options.iterations <= 100000000 or not 2 <= options.repeats <= 100:
        parser.error("iterations must be 1..100000000 and repeats 2..100")
    native = (ROOT / "src/runtime/native_jit.inc").read_text(encoding="utf-8")
    begin, end = "static int jvm_op_length(", "#if J2ME_ENABLE_JIT"
    if native.count(begin) != 1 or native.count(end) != 1:
        raise RuntimeError("production opcode decoder extraction markers changed")
    lengths = native[native.index(begin):native.index(end)]
    with tempfile.TemporaryDirectory(prefix="pijava-batch-pc-") as tmp:
        source, binary = Path(tmp) / "test.cpp", Path(tmp) / "test"
        source.write_text(fake_vm_prefix() + lengths + HARNESS, encoding="utf-8")
        command = shlex.split(os.environ.get("CXX", "g++")) + [
            "-std=gnu++17", "-O3", "-Wall", "-Wextra", "-Wno-misleading-indentation",
            "-Wno-unused-function", "-Wno-unused-variable", "-I", str(ROOT / "src"),
            str(source), "-o", str(binary),
        ]
        if options.profile:
            command.append("-DJ2ME_P61_PROF")
        print("compile:", shlex.join(command), flush=True)
        subprocess.run(command, check=True)
        args = [str(binary)]
        if options.benchmark:
            args += [str(options.iterations), str(options.repeats)]
        subprocess.run(args, check=True)


if __name__ == "__main__":
    main()
