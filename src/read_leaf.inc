// Execute bounded, acyclic, read-only methods with the SAME fast
// interpreter. No Java allocation/call/write/monitor/clock read can occur.
// The scratch frame is not published. On any unresolved member, null/bounds
// check or insufficient budget, discard it and perform the ordinary invocation;
// the real Java frame then owns exceptions and their original stack trace.
// 1 integer/reference leaf, 3 raw-binary32 transport, 4 float math; 0 ineligible.
// The caller completes static class initialization before caching eligibility.
// Float eligibility is structural; its runtime rollback flag is checked per call.
#if defined(__GNUC__)
[[gnu::noinline]]
#endif
static uint8_t classify_read_leaf(const Method& m) {
#ifdef J2ME_P61_PROF
    (void)m;
    return false; // retain per-op diagnostic hook accounting
#else
    if(m.native || (m.flags&(0x0020|0x0100|0x0400)) || !m.handlers.empty() ||
       m.code.empty() || m.code.size()>96 || m.max_locals>8 || m.max_stack>8 ||
       m.has_rechecked_deadline || !m.cached_elapsed_gates.empty() ||
       m.name=="<init>" || m.name=="<clinit>" || city_method_traced_name(&m))return false;
#if !J2ME_OPT_MATH_LEAF
    if(m.flags&0x0008)return false;
#endif
    // Wide arguments need JVM two-local-slot layout, which this path excludes.
    const size_t close=m.desc.find(')');
    if(close==std::string::npos || close+1>=m.desc.size() || m.desc.find('J')!=std::string::npos || m.desc.find('D')!=std::string::npos)return false;
    const char ret=m.desc[close+1];if(ret!='I' && ret!='B' && ret!='C' && ret!='S' && ret!='Z' && ret!='L' && ret!='[' && ret!='F')return false;
    bool raw_float=ret=='F',float_math=false;
    for(size_t i=1;i<close;++i) {
        if(m.desc[i]=='L') {const size_t end=m.desc.find(';',i);if(end==std::string::npos||end>=close)return false;i=end;}
        else if(m.desc[i]=='F')raw_float=true;
    }
    bool start[96]={};
    for(size_t pc=0;pc<m.code.size();) {
        start[pc]=true;const int op=m.code[pc],len=jvm_op_length(m.code,int(pc));
        if(len<=0 || pc+size_t(len)>m.code.size())return false;
        const bool float_transport=op==23||(op>=34&&op<=37)||op==48||op==56||
            (op>=67&&op<=70)||op==174;
        // Exactly the float operations implemented by execute_fast_batch.
        const bool float_op=J2ME_OPT_MATH_LEAF && ((op>=11&&op<=13)||op==98||op==102||
            op==106||op==110||op==114||op==118||op==134||op==139||op==149||op==150);
        raw_float=raw_float||float_transport;float_math=float_math||float_op;
        const bool allowed=float_op || float_transport || op<=8 || op==16 || op==17 || op==18 || op==19 || op==21 || op==25 ||
            (op>=26&&op<=29)||(op>=42&&op<=45)||op==46||(op>=50&&op<=54)||op==58||
            (op>=59&&op<=62)||(op>=75&&op<=78)||op==87||op==89||op==95||op==96||op==100||op==104||op==116||
            op==120||op==122||op==124||op==126||op==128||op==130||op==132||(op>=145&&op<=147)||
            (op>=153&&op<=167)||op==172||op==176||op==180||op==190||op==198||op==199;
        if(!allowed)return false;
        pc+=size_t(len);
    }
    for(size_t pc=0;pc<m.code.size();) {
        const int op=m.code[pc],len=jvm_op_length(m.code,int(pc));
        if((op>=153&&op<=167)||op==198||op==199) {
            const int target=int(pc)+rs16(m.code.data()+pc+1);
            if(target<=int(pc) || target>=int(m.code.size()) || !start[target])return false;
        }
        pc+=size_t(len);
    }
    return float_math?4:raw_float?3:1;
#endif
}
#if defined(__GNUC__)
[[gnu::noinline]]
#endif
static bool execute_read_leaf(Method* m,const Value* args,int count,unsigned budget,Value& result,unsigned& executed) {
    executed=0;
    if(!m || count<0 || count>8 || count>m->max_locals || !budget || (count && !args))return false;
    // These branch hooks can be discovered after a previously cached success.
    // Never enter clock/recheck helpers with the unpublished scratch frame.
    if(m->has_rechecked_deadline || !m->cached_elapsed_gates.empty())return false;
    const bool stat=(m->flags&0x0008)!=0;
#if !J2ME_OPT_MATH_LEAF
    if(stat)return false;
#endif
    if(!stat && (count<1 || args[0].ref<=0 || size_t(args[0].ref)>=VMS_HEAP(g_heap).size()))return false;
    if(!m->read_leaf_kind) {const uint8_t kind=classify_read_leaf(*m);m->read_leaf_kind=kind?kind:2;}
    if(m->read_leaf_kind!=1 && m->read_leaf_kind!=3 && m->read_leaf_kind!=4)return false;
#if !J2ME_OPT_MATH_LEAF
    if(m->read_leaf_kind==4)return false;
#endif
    if((m->read_leaf_kind==3 || m->read_leaf_kind==4) && !VMS_EXEC(g_fast_float241_enabled))return false;
    // Direct stack-local Frame avoids thread_local (__emutls_get_address on Vita)
    // and buffer swaps; max_locals/max_stack <= 8 always fit in SmallValueVec<16>.
    Frame frame;
    frame.method=m;
    const int nloc=std::max<int>(m->max_locals,count);
#ifdef J2ME_VM_ARRAY_STORAGE_H
    frame.locals.reserve(size_t(nloc));
    for(int i=0;i<count;++i)frame.locals.data()[i]=args[i];
    for(int i=count;i<nloc;++i)frame.locals.data()[i]=Value{};
    frame.locals.set_size_raw(size_t(nloc));
    frame.stack.reserve(size_t(m->max_stack));
#else
    frame.locals.resize(size_t(nloc));
    for(int i=0;i<count;++i)frame.locals[size_t(i)]=args[i];
    frame.stack.reserve(size_t(m->max_stack));
#endif
    // Arithmetic can advance the shared float counter before a later opcode
    // declines (nonfinite operand, unresolved read, or fuel). The ordinary
    // invocation will execute that prefix again, so speculation must not count.
    const uint64_t float_ops=VMS_EXEC(g_fast_float241_ops);
    const int done=execute_fast_batch(frame,int(std::min<unsigned>(budget,96)));
    if(done>=int(budget) || frame.pc<0 || size_t(frame.pc)>=m->code.size() ||
       (m->code[frame.pc]!=172 && m->code[frame.pc]!=174 && m->code[frame.pc]!=176) || frame.stack.size()!=1 || frame.stack.back().is_long) {
        VMS_EXEC(g_fast_float241_ops)=float_ops;
        ++m->read_leaf_fallbacks;return false;
    }
    result=frame.stack.back();executed=unsigned(done)+1;++m->read_leaf_calls;return true;
}
