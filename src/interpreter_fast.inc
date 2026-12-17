// 0.2.34: bounded, non-safepoint bytecode batches. This is still an interpreter,
// not JIT or game-specific replacement code. It never calls Java/native methods,
// allocates Java objects, enters monitors, collects garbage or changes clocks.
// Unresolved members and operations that can throw return BEFORE consuming any
// operands, so the existing slow interpreter owns initialization and exceptions.
 VMS_EXEC_ACCESSOR(g_fast_ops, uint64_t) VMS_EXEC_ACCESSOR(g_fast_blocks, uint64_t) VMS_EXEC_ACCESSOR(g_slow_ops, uint64_t)
 VMS_EXEC_ACCESSOR(g_fast_float241_enabled, bool)
 VMS_EXEC_ACCESSOR(g_fast_float241_ops, uint64_t)
static bool g_interpreter_fast3_reference = false;
#if J2ME_OPT_FAST_DISPATCH
template<bool CachedPC>
static int execute_fast_batch_impl(Frame& fr, int budget) {
    int cached_pc=fr.pc,cached_op_pc=fr.op_pc;
    int& cursor=CachedPC?cached_pc:fr.pc;
    int& completed_op_pc=CachedPC?cached_op_pc:fr.op_pc;
    // Publish on every exit, including refusals before any completed opcode.
    struct PublishPC {
        Frame& frame;int& pc;int& op_pc;
        ~PublishPC(){if constexpr(CachedPC){frame.pc=pc;frame.op_pc=op_pc;}}
    } publish{fr,cached_pc,cached_op_pc};
    auto& stack=fr.stack;
    auto& locals=fr.locals;
    const auto& code=fr.method->code;
    int done=0;
    while(done<budget) {
        const int pc=cursor;
        if(pc<0 || size_t(pc)>=code.size())break;
        const unsigned op=code[size_t(pc)];
#ifdef J2ME_VM_ARRAY_STORAGE_H
        if(VMS_EXEC(g_timing_on)) ++VMS_EXEC(g_op_hist).c[op];
#endif
        const size_t n=stack.size();
        int next=pc+1;
        auto have=[&](size_t extra){return size_t(pc)+extra<code.size();};
        auto push=[&](Value v){stack.push_back(v);};
        if(op>=26 && op<=45) {
            const unsigned slot=(op-26)%4;
            if(slot>=locals.size())break;
            push(locals[slot]);
        } else if(op>=59 && op<=78) {
            const unsigned slot=(op-59)%4;
            if(!n || slot>=locals.size())break;
            locals[slot]=stack.back();stack.pop_back();
        } else switch(op) {
        case 0:break;
        case 1:push(Value::of_ref(0));break;
        case 2:case 3:case 4:case 5:case 6:case 7:case 8:push(Value::of_i(int(op)-3));break;
        case 9:case 10:push(Value::of_l(int(op)-9));break;
        case 11:case 12:case 13:
            if(!VMS_EXEC(g_fast_float241_enabled))return done;
            push(Value::of_i(f_bits(float(op-11))));++VMS_EXEC(g_fast_float241_ops);break;
        case 16:
            if(!have(1))return done;
            push(Value::of_i(int8_t(code[pc+1])));next+=1;break;
        case 17:
            if(!have(2))return done;
            push(Value::of_i(rs16(code.data()+pc+1)));next+=2;break;
        case 18:case 19:case 20: {
            if(!have(op==18?1:2))return done;
            const unsigned idx=op==18?code[pc+1]:ru16(code.data()+pc+1);
            const auto& cp=VMS_CL(g_classes)[fr.method->class_id].cp;
            if(idx>=cp.size())return done;
            const auto& e=cp[idx];
            if(op==20) {
                if(e.tag!=5 && e.tag!=6)return done;
                push(Value::of_l(e.l));
            } else {
                if(e.tag!=3 && e.tag!=4)return done;
                push(Value::of_i(e.a));
            }
            next+=op==18?1:2;break;
        }
        case 21:case 22:case 23:case 24:case 25: {
            if(!have(1) || code[pc+1]>=locals.size())return done;
            push(locals[code[pc+1]]);next+=1;break;
        }
        case 54:case 55:case 56:case 57:case 58:
            if(!n || !have(1) || code[pc+1]>=locals.size())return done;
            locals[code[pc+1]]=stack.back();stack.pop_back();next+=1;break;
        case 46:case 47:case 48:case 49:case 50:case 51:case 52:case 53: {
            if(n<2)return done;
            const int ref=stack[n-2].ref,idx=stack[n-1].i;
            if(ref<=0 || size_t(ref)>=VMS_HEAP(g_heap).size() || idx<0 || size_t(idx)>=VMS_HEAP(g_heap)[ref].elems.size())return done;
            const Value v=VMS_HEAP(g_heap)[ref].elems.get(size_t(idx));
            stack[n-2]=v;stack.pop_back();break;
        }
        case 79:case 80:case 81:case 82:case 84:case 85:case 86: {
            if(n<3)return done;
            const int ref=stack[n-3].ref,idx=stack[n-2].i;
            if(ref<=0 || size_t(ref)>=VMS_HEAP(g_heap).size() || idx<0 || size_t(idx)>=VMS_HEAP(g_heap)[ref].elems.size())return done;
            // aastore intentionally remains slow: it can resolve component
            // classes and throw ArrayStoreException before storing a reference.
            Value v=stack[n-1];
            if(op==84)v.i=VMS_HEAP(g_heap)[ref].array_desc=="[Z"?(v.i&1):int8_t(v.i);
            else if(op==85)v.i=uint16_t(v.i);
            else if(op==86)v.i=int16_t(v.i);
            VMS_HEAP(g_heap)[ref].elems.set(size_t(idx),v);stack.resize(n-3);break;
        }
        case 87:
            if(!n)return done;stack.pop_back();break;
        case 88:
            if(!n || (!stack.back().is_long && n<2))return done;
            stack.resize(n-(stack.back().is_long?1:2));break;
        case 89: {
            if(!n)return done;const Value v=stack.back();push(v);break;
        }
        case 90: {
            if(n<2)return done;const Value v=stack[n-1],w=stack[n-2];
            stack[n-2]=v;stack[n-1]=w;push(v);break;
        }
        case 95:
            if(n<2)return done;std::swap(stack[n-1],stack[n-2]);break;
        case 96:case 100:case 104:case 108:case 112:
        case 120:case 122:case 124:case 126:case 128:case 130: {
            if(n<2)return done;
            const int32_t a=stack[n-2].i,b=stack[n-1].i;
            int32_t v=0;
            switch(op) {
            case 96:v=int_bits(uint32_t(a)+uint32_t(b));break;
            case 100:v=int_bits(uint32_t(a)-uint32_t(b));break;
            case 104:v=int_bits(uint32_t(a)*uint32_t(b));break;
            case 108:if(!b)return done;v=a==INT32_MIN&&b==-1?INT32_MIN:a/b;break;
            case 112:if(!b)return done;v=a==INT32_MIN&&b==-1?0:a%b;break;
            case 120:v=int_bits(uint32_t(a)<<(b&31));break;
            case 122:v=a>>(b&31);break;
            case 124:v=int_bits(uint32_t(a)>>(b&31));break;
            case 126:v=a&b;break;
            case 128:v=a|b;break;
            case 130:v=a^b;break;
            }
            stack[n-2]=Value::of_i(v);stack.pop_back();break;
        }
        // Stage241: float arithmetic stays interpreted, but no longer tears
        // down a fast block. Values are rounded to binary32 on every opcode;
        // no FMA fusion, fast-math, Java allocation/callback or new safepoint.
        case 98:case 102:case 106:case 110:case 114: {
            if(!VMS_EXEC(g_fast_float241_enabled)||n<2)return done;
            // Preserve the slow path's raw NaN payload selection as well as
            // numerical results. Non-finite operands are rare in normal 3D.
            if((uint32_t(stack[n-2].i)&0x7f800000u)==0x7f800000u ||
               (uint32_t(stack[n-1].i)&0x7f800000u)==0x7f800000u)return done;
            float a=bits_f(stack[n-2].i),b=bits_f(stack[n-1].i);
#if defined(__arm__)||defined(__aarch64__)||defined(__x86_64__)
            // These targets round every single-precision operation to binary32
            // anyway, so the volatile store/load that forces x87 narrowing is a
            // pure memory round-trip per execute opcode here.
            float v;
#else
            volatile float v;
#endif
            switch(op){case 98:v=a+b;break;case 102:v=a-b;break;case 106:v=a*b;break;
                case 110:v=a/b;break;default:v=std::fmod(a,b);break;}
            stack[n-2]=Value::of_i(f_bits(v));stack.pop_back();++VMS_EXEC(g_fast_float241_ops);break;
        }
        case 118:
            if(!VMS_EXEC(g_fast_float241_enabled)||!n)return done;
            stack.back()=Value::of_i(f_bits(-bits_f(stack.back().i)));++VMS_EXEC(g_fast_float241_ops);break;
        case 134:
            if(!VMS_EXEC(g_fast_float241_enabled)||!n)return done;
            stack.back()=Value::of_i(f_bits(float(stack.back().i)));++VMS_EXEC(g_fast_float241_ops);break;
        case 139:
            if(!VMS_EXEC(g_fast_float241_enabled)||!n)return done;
            stack.back()=Value::of_i(java_fp_integer<int32_t>(bits_f(stack.back().i)));++VMS_EXEC(g_fast_float241_ops);break;
        case 149:case 150: {
            if(!VMS_EXEC(g_fast_float241_enabled)||n<2)return done;
            int v=fcmp(bits_f(stack[n-2].i),bits_f(stack[n-1].i),op==149?-1:1);
            stack[n-2]=Value::of_i(v);stack.pop_back();++VMS_EXEC(g_fast_float241_ops);break;
        }
        case 116:
            if(!n)return done;stack.back()=Value::of_i(int_bits(0u-uint32_t(stack.back().i)));break;
        case 132:
            if(!have(2) || code[pc+1]>=locals.size())return done;
            locals[code[pc+1]].i=int_bits(uint32_t(locals[code[pc+1]].i)+uint32_t(int32_t(int8_t(code[pc+2]))));next+=2;break;
        case 133:if(!n)return done;stack.back()=Value::of_l(stack.back().i);break;
        case 136:if(!n)return done;stack.back()=Value::of_i(int_bits(uint32_t(as_long(stack.back()))));break;
        case 145:if(!n)return done;stack.back()=Value::of_i(int8_t(stack.back().i));break;
        case 146:if(!n)return done;stack.back()=Value::of_i(uint16_t(stack.back().i));break;
        case 147:if(!n)return done;stack.back()=Value::of_i(int16_t(stack.back().i));break;
        case 153:case 154:case 155:case 156:case 157:case 158:case 198:case 199: {
            if(!n || !have(2))return done;
            const int32_t original=op>=198?stack.back().ref:stack.back().i;
            const int32_t v=(op==157||op==158)&&fr.method->has_rechecked_deadline?speed_rechecked_branch(fr,pc,original):original;
            const bool take=op==156&&!fr.method->cached_elapsed_gates.empty()?speed_cached_elapsed_branch(fr,pc,v):op==153||op==198?v==0:op==154||op==199?v!=0:op==155?v<0:op==156?v>=0:op==157?v>0:v<=0;
            next=take?pc+rs16(code.data()+pc+1):pc+3;stack.pop_back();break;
        }
        case 159:case 160:case 161:case 162:case 163:case 164:case 165:case 166: {
            if(n<2 || !have(2))return done;
            const int32_t a=op>=165?stack[n-2].ref:stack[n-2].i,b=op>=165?stack[n-1].ref:stack[n-1].i;
            const bool take=op==159||op==165?a==b:op==160||op==166?a!=b:op==161?a<b:op==162?a>=b:op==163?a>b:a<=b;
            next=take?pc+rs16(code.data()+pc+1):pc+3;stack.resize(n-2);break;
        }
        case 167:
            if(!have(2))return done;next=pc+rs16(code.data()+pc+1);break;
        case 178:case 179:case 180:case 181: {
            if(!have(2) || size_t(pc)>=fr.method->quick.size())return done;
            const auto& site=fr.method->quick[pc];
            if(site.kind!=1 || site.a<0 || size_t(site.a)>=VMS_CL(g_classes).size() || site.b<0)return done;
            const bool stat=op<=179,write=op==179||op==181;
            if(n<(stat?(write?1u:0u):(write?2u:1u)))return done;
            Value* field=nullptr;
            if(stat) {
                auto& cls=VMS_CL(g_classes)[site.a];
                if(cls.init_state!=2 || size_t(site.b)>=cls.statics.size())return done;
                field=&cls.statics[site.b];
            } else {
                const int ref=stack[n-(write?2:1)].ref;
                if(ref<=0 || size_t(ref)>=VMS_HEAP(g_heap).size() || size_t(site.b)>=VMS_HEAP(g_heap)[ref].fields.size())return done;
                field=&VMS_HEAP(g_heap)[ref].fields[site.b];
            }
            if(write){
                if(!stat && VMS_HEAP(g_heap)[stack[n-2].ref].indexed_key)++VMS_NATIVE(g_index_key_epoch);
                *field=stack.back();stack.resize(n-(stat?1:2));
            }
            else if(stat)push(*field);
            else stack.back()=*field;
            next+=2;break;
        }
        case 190: {
            if(!n)return done;const int ref=stack.back().ref;
            if(ref<=0 || size_t(ref)>=VMS_HEAP(g_heap).size())return done;
            stack.back()=Value::of_i(int32_t(VMS_HEAP(g_heap)[ref].elems.size()));break;
        }
        default:return done;
        }
        P61_OP(fr.method,pc,op);completed_op_pc=pc;cursor=next;++done;
    }
    return done;
}
#if defined(__GNUC__) && !defined(__STRICT_ANSI__) && !defined(J2ME_P61_PROF) && defined(J2ME_VM_ARRAY_STORAGE_H)
// Batch 3 + Wave 2: single noinline computed-goto threaded fast interpreter
// operating directly on fr.stack (zero-copy), with typed array ops, batched
// resver/float counters, O(1) vm_type::assignable cast/instanceof/aastore, and
// register-resident pc/sp/rem. Cold/diagnostic modes stay on execute_fast_batch_impl.
static uint8_t classify_read_leaf(const Method& m);
static bool execute_read_leaf(Method* m, const Value* args, int count, unsigned budget, Value& result, unsigned& executed);

[[gnu::noinline, gnu::optimize("no-gcse", "no-crossjumping")]]
static int execute_fast_batch_threaded(Frame& fr, int budget) {
    if (budget <= 0) return 0;
    auto& stack = fr.stack;
    const size_t init_sp = stack.size();
    const size_t need_cap = std::max<size_t>(size_t(fr.method->max_stack) + 4u, init_sp + 16u);
    if (stack.capacity() < need_cap) stack.reserve(need_cap);
    Value* const st = stack.data();
    const size_t sp_cap = stack.capacity();
    size_t sp = init_sp;

    const auto& code = fr.method->code;
    const uint8_t* const code_ptr = code.data();
    const size_t code_len = code.size();
    auto& locals = fr.locals;
    Value* const loc_ptr = locals.data();
    const size_t loc_len = locals.size();
    auto& heap = VMS_HEAP(g_heap);
    auto& classes = VMS_CL(g_classes);
    const auto& owner_cp = classes[fr.method->class_id].cp;
    const CpEntry* const cp_ptr = owner_cp.data();
    const size_t cp_len = owner_cp.size();
    const auto& quick = fr.method->quick;
    const QuickSite* const quick_ptr = quick.data();
    const size_t quick_len = quick.size();

    int pc = fr.pc;
    int last_op_pc = fr.op_pc;
    int rem = budget;

    static const void* const kDispatch[256] = {
        /* 0..15 */
        &&op_nop, &&op_aconst_null,
        &&op_iconst_m1, &&op_iconst_0, &&op_iconst_1, &&op_iconst_2, &&op_iconst_3, &&op_iconst_4, &&op_iconst_5,
        &&op_lconst_0, &&op_lconst_1,
        &&op_fconst_0, &&op_fconst_1, &&op_fconst_2,
        &&op_dconst_0, &&op_dconst_1,
        /* 16..31 */
        &&op_bipush, &&op_sipush, &&op_ldc, &&op_ldc_w, &&op_ldc2_w,
        &&op_load_idx, &&op_load_idx, &&op_load_idx, &&op_load_idx, &&op_load_idx,
        &&op_load_0, &&op_load_1, &&op_load_2, &&op_load_3,
        &&op_load_0, &&op_load_1,
        /* 32..47 */
        &&op_load_2, &&op_load_3,
        &&op_load_0, &&op_load_1, &&op_load_2, &&op_load_3,
        &&op_load_0, &&op_load_1, &&op_load_2, &&op_load_3,
        &&op_load_0, &&op_load_1, &&op_load_2, &&op_load_3,
        &&op_iaload, &&op_laload,
        /* 48..63 */
        &&op_iaload, &&op_laload, &&op_aaload, &&op_baload, &&op_caload, &&op_saload,
        &&op_store_idx, &&op_store_idx, &&op_store_idx, &&op_store_idx, &&op_store_idx,
        &&op_store_0, &&op_store_1, &&op_store_2, &&op_store_3,
        &&op_store_0,
        /* 64..79 */
        &&op_store_1, &&op_store_2, &&op_store_3,
        &&op_store_0, &&op_store_1, &&op_store_2, &&op_store_3,
        &&op_store_0, &&op_store_1, &&op_store_2, &&op_store_3,
        &&op_store_0, &&op_store_1, &&op_store_2, &&op_store_3,
        &&op_iastore,
        /* 80..95 */
        &&op_lastore, &&op_iastore, &&op_lastore, &&op_aastore,
        &&op_bastore, &&op_castore, &&op_sastore,
        &&op_pop, &&op_pop2, &&op_dup, &&op_dup_x1, &&op_exit, &&op_dup2, &&op_exit, &&op_exit, &&op_swap,
        /* 96..111 */
        &&op_iadd, &&op_ladd, &&op_fadd, &&op_exit,
        &&op_isub, &&op_lsub, &&op_fsub, &&op_exit,
        &&op_imul, &&op_lmul, &&op_fmul, &&op_exit,
        &&op_idiv, &&op_exit, &&op_fdiv, &&op_exit,
        /* 112..127 */
        &&op_irem, &&op_exit, &&op_frem, &&op_exit,
        &&op_ineg, &&op_lneg, &&op_fneg, &&op_exit,
        &&op_ishl, &&op_lshl, &&op_ishr, &&op_lshr, &&op_iushr, &&op_lushr,
        &&op_iand, &&op_land,
        /* 128..143 */
        &&op_ior, &&op_lor, &&op_ixor, &&op_lxor,
        &&op_iinc, &&op_i2l, &&op_i2f, &&op_i2d,
        &&op_l2i, &&op_l2f, &&op_l2d, &&op_f2i,
        &&op_f2l, &&op_f2d, &&op_d2i, &&op_d2l,
        /* 144..159 */
        &&op_d2f, &&op_i2b, &&op_i2c, &&op_i2s,
        &&op_lcmp, &&op_fcmpl, &&op_fcmpg, &&op_exit, &&op_exit,
        &&op_ifeq, &&op_ifne, &&op_iflt, &&op_ifge, &&op_ifgt, &&op_ifle,
        &&op_if_icmpeq,
        /* 160..175 */
        &&op_if_icmpne, &&op_if_icmplt, &&op_if_icmpge, &&op_if_icmpgt, &&op_if_icmple,
        &&op_if_acmpeq, &&op_if_acmpne, &&op_goto,
        &&op_exit, &&op_exit, &&op_tableswitch, &&op_lookupswitch,
        &&op_exit, &&op_exit, &&op_exit, &&op_exit,
        /* 176..191 */
        &&op_exit, &&op_exit, &&op_getstatic, &&op_putstatic, &&op_getfield, &&op_putfield,
        &&op_invoke_fast, &&op_invoke_fast, &&op_invoke_fast, &&op_exit, &&op_exit, &&op_exit, &&op_exit, &&op_exit,
        &&op_arraylength, &&op_exit,
        /* 192..207 */
        &&op_checkcast, &&op_instanceof, &&op_exit, &&op_exit, &&op_exit, &&op_exit, &&op_ifnull, &&op_ifnonnull,
        &&op_exit, &&op_exit, &&op_exit, &&op_exit, &&op_exit, &&op_exit, &&op_exit, &&op_exit,
        /* 208..223 */
        &&op_exit, &&op_exit, &&op_exit, &&op_exit, &&op_exit, &&op_exit, &&op_exit, &&op_exit,
        &&op_exit, &&op_exit, &&op_exit, &&op_exit, &&op_exit, &&op_exit, &&op_exit, &&op_exit,
        /* 224..239 */
        &&op_exit, &&op_exit, &&op_exit, &&op_exit, &&op_exit, &&op_exit, &&op_exit, &&op_exit,
        &&op_exit, &&op_exit, &&op_exit, &&op_exit, &&op_exit, &&op_exit, &&op_exit, &&op_exit,
        /* 240..255 */
        &&op_exit, &&op_exit, &&op_exit, &&op_exit, &&op_exit, &&op_exit, &&op_exit, &&op_exit,
        &&op_exit, &&op_exit, &&op_exit, &&op_exit, &&op_exit, &&op_exit, &&op_exit, &&op_exit,
    };

// Single computed-goto dispatch target keeps GCC abnormal CFG edges linear
// (1 x N instead of K x N) so ARM32 LRA keeps pc/sp/rem/code_ptr/loc_ptr in
// registers and the whole hot loop stays compact inside Cortex-A9 32 KiB L1I.
#define T_ARR_STAMP(E) do { \
    (E).stamp_content_version(resver::tick()); \
    ++resver::g_stats.array_content; \
} while (0)
#define T_STEP(next_pc) do { \
    last_op_pc = pc; \
    pc = (next_pc); \
    --rem; \
    goto dispatch; \
} while (0)
#define T_HOT(next_pc) T_STEP(next_pc)

dispatch:
    if (rem <= 0 || pc < 0 || size_t(pc) >= code_len) goto exit_batch;
    goto *kDispatch[code_ptr[size_t(pc)]];

op_nop:
    T_STEP(pc + 1);

op_aconst_null:
    if (sp >= sp_cap) goto exit_batch;
    st[sp++] = Value::of_ref(0);
    T_STEP(pc + 1);

op_iconst_m1:
    if (sp >= sp_cap) goto exit_batch;
    st[sp++] = Value::of_i(-1);
    T_STEP(pc + 1);
op_iconst_0:
    if (sp >= sp_cap) goto exit_batch;
    st[sp++] = Value::of_i(0);
    T_STEP(pc + 1);
op_iconst_1:
    if (sp >= sp_cap) goto exit_batch;
    st[sp++] = Value::of_i(1);
    T_STEP(pc + 1);
op_iconst_2:
    if (sp >= sp_cap) goto exit_batch;
    st[sp++] = Value::of_i(2);
    T_STEP(pc + 1);
op_iconst_3:
    if (sp >= sp_cap) goto exit_batch;
    st[sp++] = Value::of_i(3);
    T_STEP(pc + 1);
op_iconst_4:
    if (sp >= sp_cap) goto exit_batch;
    st[sp++] = Value::of_i(4);
    T_STEP(pc + 1);
op_iconst_5:
    if (sp >= sp_cap) goto exit_batch;
    st[sp++] = Value::of_i(5);
    T_STEP(pc + 1);

op_lconst_0:
    if (sp >= sp_cap) goto exit_batch;
    st[sp++] = Value::of_l(0);
    T_STEP(pc + 1);
op_lconst_1:
    if (sp >= sp_cap) goto exit_batch;
    st[sp++] = Value::of_l(1);
    T_STEP(pc + 1);

op_fconst_0:
    if (sp >= sp_cap) goto exit_batch;
    st[sp++] = Value::of_i(f_bits(0.0f));
    ++VMS_EXEC(g_fast_float241_ops);
    T_STEP(pc + 1);
op_fconst_1:
    if (sp >= sp_cap) goto exit_batch;
    st[sp++] = Value::of_i(f_bits(1.0f));
    ++VMS_EXEC(g_fast_float241_ops);
    T_STEP(pc + 1);
op_fconst_2:
    if (sp >= sp_cap) goto exit_batch;
    st[sp++] = Value::of_i(f_bits(2.0f));
    ++VMS_EXEC(g_fast_float241_ops);
    T_STEP(pc + 1);

op_dconst_0:
    if (sp >= sp_cap) goto exit_batch;
    st[sp++] = Value::of_l(d_bits(0.0));
    T_STEP(pc + 1);
op_dconst_1:
    if (sp >= sp_cap) goto exit_batch;
    st[sp++] = Value::of_l(d_bits(1.0));
    T_STEP(pc + 1);

op_bipush:
    if (sp >= sp_cap || size_t(pc) + 1 >= code_len) goto exit_batch;
    st[sp++] = Value::of_i(int8_t(code_ptr[pc + 1]));
    T_STEP(pc + 2);
op_sipush:
    if (sp >= sp_cap || size_t(pc) + 2 >= code_len) goto exit_batch;
    st[sp++] = Value::of_i(rs16(code_ptr + pc + 1));
    T_STEP(pc + 3);

op_ldc: {
    if (sp >= sp_cap || size_t(pc) + 1 >= code_len) goto exit_batch;
    const unsigned idx = code_ptr[pc + 1];
    if (idx >= cp_len) goto exit_batch;
    const auto& e = cp_ptr[idx];
    if (e.tag != 3 && e.tag != 4) goto exit_batch;
    st[sp++] = Value::of_i(e.a);
    T_STEP(pc + 2);
}
op_ldc_w: {
    if (sp >= sp_cap || size_t(pc) + 2 >= code_len) goto exit_batch;
    const unsigned idx = ru16(code_ptr + pc + 1);
    if (idx >= cp_len) goto exit_batch;
    const auto& e = cp_ptr[idx];
    if (e.tag != 3 && e.tag != 4) goto exit_batch;
    st[sp++] = Value::of_i(e.a);
    T_STEP(pc + 3);
}
op_ldc2_w: {
    if (sp >= sp_cap || size_t(pc) + 2 >= code_len) goto exit_batch;
    const unsigned idx = ru16(code_ptr + pc + 1);
    if (idx >= cp_len) goto exit_batch;
    const auto& e = cp_ptr[idx];
    if (e.tag != 5 && e.tag != 6) goto exit_batch;
    st[sp++] = Value::of_l(e.l);
    T_STEP(pc + 3);
}

op_load_idx: {
    if (sp >= sp_cap || size_t(pc) + 1 >= code_len) goto exit_batch;
    const unsigned slot = code_ptr[pc + 1];
    if (slot >= loc_len) goto exit_batch;
    st[sp++] = loc_ptr[slot];
    T_HOT(pc + 2);
}
op_load_0:
    if (sp >= sp_cap || 0u >= loc_len) goto exit_batch;
    st[sp++] = loc_ptr[0];
    T_HOT(pc + 1);
op_load_1:
    if (sp >= sp_cap || 1u >= loc_len) goto exit_batch;
    st[sp++] = loc_ptr[1];
    T_HOT(pc + 1);
op_load_2:
    if (sp >= sp_cap || 2u >= loc_len) goto exit_batch;
    st[sp++] = loc_ptr[2];
    T_HOT(pc + 1);
op_load_3:
    if (sp >= sp_cap || 3u >= loc_len) goto exit_batch;
    st[sp++] = loc_ptr[3];
    T_HOT(pc + 1);

op_store_idx: {
    if (!sp || size_t(pc) + 1 >= code_len) goto exit_batch;
    const unsigned slot = code_ptr[pc + 1];
    if (slot >= loc_len) goto exit_batch;
    loc_ptr[slot] = st[--sp];
    T_HOT(pc + 2);
}
op_store_0:
    if (!sp || 0u >= loc_len) goto exit_batch;
    loc_ptr[0] = st[--sp];
    T_HOT(pc + 1);
op_store_1:
    if (!sp || 1u >= loc_len) goto exit_batch;
    loc_ptr[1] = st[--sp];
    T_HOT(pc + 1);
op_store_2:
    if (!sp || 2u >= loc_len) goto exit_batch;
    loc_ptr[2] = st[--sp];
    T_HOT(pc + 1);
op_store_3:
    if (!sp || 3u >= loc_len) goto exit_batch;
    loc_ptr[3] = st[--sp];
    T_HOT(pc + 1);

op_iaload: {
    if (sp < 2) goto exit_batch;
    const int ref = st[sp - 2].ref, idx = st[sp - 1].i;
    if (ref <= 0 || size_t(ref) >= heap.size()) goto exit_batch;
    const auto& elems = heap[size_t(ref)].elems;
    const char k = elems.kind();
    if ((k != 'I' && k != 'F') || idx < 0 || size_t(idx) >= elems.size()) goto exit_batch;
    int32_t v;
    std::memcpy(&v, elems.raw_data() + size_t(idx) * 4u, 4);
    st[sp - 2] = Value::of_i(v);
    --sp;
    T_HOT(pc + 1);
}
op_laload: {
    if (sp < 2) goto exit_batch;
    const int ref = st[sp - 2].ref, idx = st[sp - 1].i;
    if (ref <= 0 || size_t(ref) >= heap.size()) goto exit_batch;
    const auto& elems = heap[size_t(ref)].elems;
    const char k = elems.kind();
    if ((k != 'J' && k != 'D') || idx < 0 || size_t(idx) >= elems.size()) goto exit_batch;
    int64_t v;
    std::memcpy(&v, elems.raw_data() + size_t(idx) * 8u, 8);
    st[sp - 2] = Value::of_l(v);
    --sp;
    T_STEP(pc + 1);
}
op_aaload: {
    if (sp < 2) goto exit_batch;
    const int ref = st[sp - 2].ref, idx = st[sp - 1].i;
    if (ref <= 0 || size_t(ref) >= heap.size()) goto exit_batch;
    const auto& elems = heap[size_t(ref)].elems;
    if (elems.kind() != 'R' || idx < 0 || size_t(idx) >= elems.size()) goto exit_batch;
    int32_t v;
    std::memcpy(&v, elems.raw_data() + size_t(idx) * 4u, 4);
    st[sp - 2] = Value::of_ref(v);
    --sp;
    T_HOT(pc + 1);
}
op_baload: {
    if (sp < 2) goto exit_batch;
    const int ref = st[sp - 2].ref, idx = st[sp - 1].i;
    if (ref <= 0 || size_t(ref) >= heap.size()) goto exit_batch;
    const auto& elems = heap[size_t(ref)].elems;
    const char k = elems.kind();
    if (idx < 0 || size_t(idx) >= elems.size()) goto exit_batch;
    if (k == 'B') st[sp - 2] = Value::of_i(int8_t(elems.raw_data()[size_t(idx)]));
    else if (k == 'Z') st[sp - 2] = Value::of_i(elems.raw_data()[size_t(idx)] & 1u);
    else goto exit_batch;
    --sp;
    T_HOT(pc + 1);
}
op_caload: {
    if (sp < 2) goto exit_batch;
    const int ref = st[sp - 2].ref, idx = st[sp - 1].i;
    if (ref <= 0 || size_t(ref) >= heap.size()) goto exit_batch;
    const auto& elems = heap[size_t(ref)].elems;
    if (elems.kind() != 'C' || idx < 0 || size_t(idx) >= elems.size()) goto exit_batch;
    uint16_t v;
    std::memcpy(&v, elems.raw_data() + size_t(idx) * 2u, 2);
    st[sp - 2] = Value::of_i(v);
    --sp;
    T_STEP(pc + 1);
}
op_saload: {
    if (sp < 2) goto exit_batch;
    const int ref = st[sp - 2].ref, idx = st[sp - 1].i;
    if (ref <= 0 || size_t(ref) >= heap.size()) goto exit_batch;
    const auto& elems = heap[size_t(ref)].elems;
    if (elems.kind() != 'S' || idx < 0 || size_t(idx) >= elems.size()) goto exit_batch;
    int16_t v;
    std::memcpy(&v, elems.raw_data() + size_t(idx) * 2u, 2);
    st[sp - 2] = Value::of_i(v);
    --sp;
    T_STEP(pc + 1);
}

op_iastore: {
    if (sp < 3) goto exit_batch;
    const int ref = st[sp - 3].ref, idx = st[sp - 2].i;
    if (ref <= 0 || size_t(ref) >= heap.size()) goto exit_batch;
    auto& elems = heap[size_t(ref)].elems;
    const char k = elems.kind();
    if ((k != 'I' && k != 'F') || idx < 0 || size_t(idx) >= elems.size()) goto exit_batch;
    const int32_t v = st[sp - 1].i;
    std::memcpy(elems.raw_data_untracked() + size_t(idx) * 4u, &v, 4);
    T_ARR_STAMP(elems);
    sp -= 3;
    T_STEP(pc + 1);
}
op_lastore: {
    if (sp < 3) goto exit_batch;
    const int ref = st[sp - 3].ref, idx = st[sp - 2].i;
    if (ref <= 0 || size_t(ref) >= heap.size()) goto exit_batch;
    auto& elems = heap[size_t(ref)].elems;
    const char k = elems.kind();
    if ((k != 'J' && k != 'D') || idx < 0 || size_t(idx) >= elems.size()) goto exit_batch;
    const int64_t v = st[sp - 1].l;
    std::memcpy(elems.raw_data_untracked() + size_t(idx) * 8u, &v, 8);
    T_ARR_STAMP(elems);
    sp -= 3;
    T_STEP(pc + 1);
}
op_aastore: {
    if (sp < 3) goto exit_batch;
    const int ref = st[sp - 3].ref, idx = st[sp - 2].i;
    if (ref <= 0 || size_t(ref) >= heap.size()) goto exit_batch;
    auto& aobj = heap[size_t(ref)];
    auto& elems = aobj.elems;
    if (elems.kind() != 'R' || idx < 0 || size_t(idx) >= elems.size()) goto exit_batch;
    const int vref = st[sp - 1].ref;
    if (vref != 0) {
        if (vref < 0 || size_t(vref) >= heap.size()) goto exit_batch;
        const auto& vobj = heap[size_t(vref)];
        if (vobj.is_array) {
            if (aobj.array_desc != "[Ljava/lang/Object;") goto exit_batch;
        } else {
            const int ecls = aobj.elem_cls;
            if (ecls < 0 || size_t(ecls) >= classes.size()) goto exit_batch;
            const int vcls = vobj.cls;
            if (vcls != ecls &&
                (vcls < 0 || size_t(vcls) >= classes.size() || !vm_type::assignable(classes, vcls, ecls))) {
                goto exit_batch;
            }
        }
    }
    const int32_t rv = vref;
    std::memcpy(elems.raw_data_untracked() + size_t(idx) * 4u, &rv, 4);
    elems.bump_ref_write(size_t(idx));
    T_ARR_STAMP(elems);
    sp -= 3;
    T_STEP(pc + 1);
}
op_bastore: {
    if (sp < 3) goto exit_batch;
    const int ref = st[sp - 3].ref, idx = st[sp - 2].i;
    if (ref <= 0 || size_t(ref) >= heap.size()) goto exit_batch;
    auto& elems = heap[size_t(ref)].elems;
    const char k = elems.kind();
    if (idx < 0 || size_t(idx) >= elems.size()) goto exit_batch;
    if (k == 'B') elems.raw_data_untracked()[size_t(idx)] = uint8_t(st[sp - 1].i);
    else if (k == 'Z') elems.raw_data_untracked()[size_t(idx)] = uint8_t(st[sp - 1].i) & 1u;
    else goto exit_batch;
    T_ARR_STAMP(elems);
    sp -= 3;
    T_STEP(pc + 1);
}
op_castore: {
    if (sp < 3) goto exit_batch;
    const int ref = st[sp - 3].ref, idx = st[sp - 2].i;
    if (ref <= 0 || size_t(ref) >= heap.size()) goto exit_batch;
    auto& elems = heap[size_t(ref)].elems;
    if (elems.kind() != 'C' || idx < 0 || size_t(idx) >= elems.size()) goto exit_batch;
    const uint16_t v = uint16_t(st[sp - 1].i);
    std::memcpy(elems.raw_data_untracked() + size_t(idx) * 2u, &v, 2);
    T_ARR_STAMP(elems);
    sp -= 3;
    T_STEP(pc + 1);
}
op_sastore: {
    if (sp < 3) goto exit_batch;
    const int ref = st[sp - 3].ref, idx = st[sp - 2].i;
    if (ref <= 0 || size_t(ref) >= heap.size()) goto exit_batch;
    auto& elems = heap[size_t(ref)].elems;
    if (elems.kind() != 'S' || idx < 0 || size_t(idx) >= elems.size()) goto exit_batch;
    const uint16_t v = uint16_t(st[sp - 1].i);
    std::memcpy(elems.raw_data_untracked() + size_t(idx) * 2u, &v, 2);
    T_ARR_STAMP(elems);
    sp -= 3;
    T_STEP(pc + 1);
}

op_pop:
    if (!sp) goto exit_batch;
    --sp;
    T_STEP(pc + 1);
op_pop2:
    if (!sp || (!st[sp - 1].is_long && sp < 2)) goto exit_batch;
    sp -= st[sp - 1].is_long ? 1u : 2u;
    T_STEP(pc + 1);
op_dup:
    if (!sp || sp >= sp_cap) goto exit_batch;
    st[sp] = st[sp - 1];
    ++sp;
    T_STEP(pc + 1);
op_dup_x1: {
    if (sp < 2 || sp >= sp_cap) goto exit_batch;
    const Value v = st[sp - 1], w = st[sp - 2];
    st[sp - 2] = v; st[sp - 1] = w; st[sp] = v;
    ++sp;
    T_STEP(pc + 1);
}
op_dup2:
    if (!sp) goto exit_batch;
    if (st[sp - 1].is_long) {
        if (sp >= sp_cap) goto exit_batch;
        st[sp] = st[sp - 1];
        ++sp;
    } else {
        if (sp < 2 || sp + 2u > sp_cap) goto exit_batch;
        st[sp] = st[sp - 2];
        st[sp + 1] = st[sp - 1];
        sp += 2;
    }
    T_STEP(pc + 1);
op_swap:
    if (sp < 2) goto exit_batch;
    std::swap(st[sp - 1], st[sp - 2]);
    T_STEP(pc + 1);

op_iadd:
    if (sp < 2) goto exit_batch;
    st[sp - 2] = Value::of_i(int_bits(uint32_t(st[sp - 2].i) + uint32_t(st[sp - 1].i)));
    --sp;
    T_STEP(pc + 1);
op_isub:
    if (sp < 2) goto exit_batch;
    st[sp - 2] = Value::of_i(int_bits(uint32_t(st[sp - 2].i) - uint32_t(st[sp - 1].i)));
    --sp;
    T_STEP(pc + 1);
op_imul:
    if (sp < 2) goto exit_batch;
    st[sp - 2] = Value::of_i(int_bits(uint32_t(st[sp - 2].i) * uint32_t(st[sp - 1].i)));
    --sp;
    T_STEP(pc + 1);
op_idiv: {
    if (sp < 2) goto exit_batch;
    const int32_t a = st[sp - 2].i, b = st[sp - 1].i;
    if (!b) goto exit_batch;
    st[sp - 2] = Value::of_i(a == INT32_MIN && b == -1 ? INT32_MIN : a / b);
    --sp;
    T_STEP(pc + 1);
}
op_irem: {
    if (sp < 2) goto exit_batch;
    const int32_t a = st[sp - 2].i, b = st[sp - 1].i;
    if (!b) goto exit_batch;
    st[sp - 2] = Value::of_i(a == INT32_MIN && b == -1 ? 0 : a % b);
    --sp;
    T_STEP(pc + 1);
}
op_ineg:
    if (!sp) goto exit_batch;
    st[sp - 1] = Value::of_i(int_bits(0u - uint32_t(st[sp - 1].i)));
    T_STEP(pc + 1);
op_ishl:
    if (sp < 2) goto exit_batch;
    st[sp - 2] = Value::of_i(int_bits(uint32_t(st[sp - 2].i) << (st[sp - 1].i & 31)));
    --sp;
    T_STEP(pc + 1);
op_ishr:
    if (sp < 2) goto exit_batch;
    st[sp - 2] = Value::of_i(st[sp - 2].i >> (st[sp - 1].i & 31));
    --sp;
    T_STEP(pc + 1);
op_iushr:
    if (sp < 2) goto exit_batch;
    st[sp - 2] = Value::of_i(int_bits(uint32_t(st[sp - 2].i) >> (st[sp - 1].i & 31)));
    --sp;
    T_STEP(pc + 1);
op_iand:
    if (sp < 2) goto exit_batch;
    st[sp - 2] = Value::of_i(st[sp - 2].i & st[sp - 1].i);
    --sp;
    T_STEP(pc + 1);
op_ior:
    if (sp < 2) goto exit_batch;
    st[sp - 2] = Value::of_i(st[sp - 2].i | st[sp - 1].i);
    --sp;
    T_STEP(pc + 1);
op_ixor:
    if (sp < 2) goto exit_batch;
    st[sp - 2] = Value::of_i(st[sp - 2].i ^ st[sp - 1].i);
    --sp;
    T_STEP(pc + 1);

op_ladd:
    if (sp < 2) goto exit_batch;
    st[sp - 2] = Value::of_l(long_bits(uint64_t(as_long(st[sp - 2])) + uint64_t(as_long(st[sp - 1]))));
    --sp;
    T_STEP(pc + 1);
op_lsub:
    if (sp < 2 || !fr.method->compensated_sleep_patterns.empty()) goto exit_batch;
    st[sp - 2] = Value::of_l(long_bits(uint64_t(as_long(st[sp - 2])) - uint64_t(as_long(st[sp - 1]))));
    --sp;
    T_STEP(pc + 1);
op_lmul:
    if (sp < 2) goto exit_batch;
    st[sp - 2] = Value::of_l(long_bits(uint64_t(as_long(st[sp - 2])) * uint64_t(as_long(st[sp - 1]))));
    --sp;
    T_STEP(pc + 1);
op_lneg:
    if (!sp) goto exit_batch;
    st[sp - 1] = Value::of_l(long_bits(0ull - uint64_t(as_long(st[sp - 1]))));
    T_STEP(pc + 1);
op_lshl: {
    if (sp < 2) goto exit_batch;
    const int b = int(as_long(st[sp - 1]) & 63);
    st[sp - 2] = Value::of_l(long_bits(uint64_t(as_long(st[sp - 2])) << b));
    --sp;
    T_STEP(pc + 1);
}
op_lshr: {
    if (sp < 2) goto exit_batch;
    const int b = int(as_long(st[sp - 1]) & 63);
    st[sp - 2] = Value::of_l(as_long(st[sp - 2]) >> b);
    --sp;
    T_STEP(pc + 1);
}
op_lushr: {
    if (sp < 2) goto exit_batch;
    const int b = int(as_long(st[sp - 1]) & 63);
    st[sp - 2] = Value::of_l(int64_t(uint64_t(as_long(st[sp - 2])) >> b));
    --sp;
    T_STEP(pc + 1);
}
op_land:
    if (sp < 2) goto exit_batch;
    st[sp - 2] = Value::of_l(as_long(st[sp - 2]) & as_long(st[sp - 1]));
    --sp;
    T_STEP(pc + 1);
op_lor:
    if (sp < 2) goto exit_batch;
    st[sp - 2] = Value::of_l(as_long(st[sp - 2]) | as_long(st[sp - 1]));
    --sp;
    T_STEP(pc + 1);
op_lxor:
    if (sp < 2) goto exit_batch;
    st[sp - 2] = Value::of_l(as_long(st[sp - 2]) ^ as_long(st[sp - 1]));
    --sp;
    T_STEP(pc + 1);
op_lcmp: {
    if (sp < 2) goto exit_batch;
    const int64_t a = as_long(st[sp - 2]), b = as_long(st[sp - 1]);
    st[sp - 2] = Value::of_i(a > b ? 1 : a < b ? -1 : 0);
    --sp;
    T_STEP(pc + 1);
}

#define T_FLOAT_BINOP(EXPR) do { \
    if (sp < 2) goto exit_batch; \
    if ((uint32_t(st[sp - 2].i) & 0x7f800000u) == 0x7f800000u || \
        (uint32_t(st[sp - 1].i) & 0x7f800000u) == 0x7f800000u) goto exit_batch; \
    const float a = bits_f(st[sp - 2].i), b = bits_f(st[sp - 1].i); \
    const float v = (EXPR); \
    st[sp - 2] = Value::of_i(f_bits(v)); \
    --sp; \
    ++VMS_EXEC(g_fast_float241_ops); \
    T_STEP(pc + 1); \
} while (0)

op_fadd: T_FLOAT_BINOP(a + b);
op_fsub: T_FLOAT_BINOP(a - b);
op_fmul: T_FLOAT_BINOP(a * b);
op_fdiv: T_FLOAT_BINOP(a / b);
op_frem: T_FLOAT_BINOP(std::fmod(a, b));
#undef T_FLOAT_BINOP

op_fneg:
    if (!sp) goto exit_batch;
    st[sp - 1] = Value::of_i(f_bits(-bits_f(st[sp - 1].i)));
    ++VMS_EXEC(g_fast_float241_ops);
    T_STEP(pc + 1);
op_i2f:
    if (!sp) goto exit_batch;
    st[sp - 1] = Value::of_i(f_bits(float(st[sp - 1].i)));
    ++VMS_EXEC(g_fast_float241_ops);
    T_STEP(pc + 1);
op_f2i:
    if (!sp) goto exit_batch;
    st[sp - 1] = Value::of_i(java_fp_integer<int32_t>(bits_f(st[sp - 1].i)));
    ++VMS_EXEC(g_fast_float241_ops);
    T_STEP(pc + 1);
op_fcmpl:
    if (sp < 2) goto exit_batch;
    st[sp - 2] = Value::of_i(fcmp(bits_f(st[sp - 2].i), bits_f(st[sp - 1].i), -1));
    --sp;
    ++VMS_EXEC(g_fast_float241_ops);
    T_STEP(pc + 1);
op_fcmpg:
    if (sp < 2) goto exit_batch;
    st[sp - 2] = Value::of_i(fcmp(bits_f(st[sp - 2].i), bits_f(st[sp - 1].i), 1));
    --sp;
    ++VMS_EXEC(g_fast_float241_ops);
    T_STEP(pc + 1);

op_iinc: {
    if (size_t(pc) + 2 >= code_len) goto exit_batch;
    const unsigned slot = code_ptr[pc + 1];
    if (slot >= loc_len) goto exit_batch;
    loc_ptr[slot].i = int_bits(uint32_t(loc_ptr[slot].i) + uint32_t(int32_t(int8_t(code_ptr[pc + 2]))));
    T_STEP(pc + 3);
}
op_i2l:
    if (!sp) goto exit_batch;
    st[sp - 1] = Value::of_l(st[sp - 1].i);
    T_STEP(pc + 1);
op_i2d:
    if (!sp) goto exit_batch;
    st[sp - 1] = Value::of_l(d_bits(double(st[sp - 1].i)));
    T_STEP(pc + 1);
op_l2i:
    if (!sp) goto exit_batch;
    st[sp - 1] = Value::of_i(int_bits(uint32_t(as_long(st[sp - 1]))));
    T_STEP(pc + 1);
op_l2f:
    if (!sp) goto exit_batch;
    st[sp - 1] = Value::of_i(f_bits(float(as_long(st[sp - 1]))));
    T_STEP(pc + 1);
op_l2d:
    if (!sp) goto exit_batch;
    st[sp - 1] = Value::of_l(d_bits(double(as_long(st[sp - 1]))));
    T_STEP(pc + 1);
op_f2l:
    if (!sp) goto exit_batch;
    st[sp - 1] = Value::of_l(java_fp_integer<int64_t>(bits_f(st[sp - 1].i)));
    T_STEP(pc + 1);
op_f2d:
    if (!sp) goto exit_batch;
    st[sp - 1] = Value::of_l(d_bits(double(bits_f(st[sp - 1].i))));
    T_STEP(pc + 1);
op_d2i:
    if (!sp) goto exit_batch;
    st[sp - 1] = Value::of_i(java_fp_integer<int32_t>(bits_d(as_long(st[sp - 1]))));
    T_STEP(pc + 1);
op_d2l:
    if (!sp) goto exit_batch;
    st[sp - 1] = Value::of_l(java_fp_integer<int64_t>(bits_d(as_long(st[sp - 1]))));
    T_STEP(pc + 1);
op_d2f:
    if (!sp) goto exit_batch;
    st[sp - 1] = Value::of_i(f_bits(float(bits_d(as_long(st[sp - 1])))));
    T_STEP(pc + 1);
op_i2b:
    if (!sp) goto exit_batch;
    st[sp - 1] = Value::of_i(int8_t(st[sp - 1].i));
    T_STEP(pc + 1);
op_i2c:
    if (!sp) goto exit_batch;
    st[sp - 1] = Value::of_i(uint16_t(st[sp - 1].i));
    T_STEP(pc + 1);
op_i2s:
    if (!sp) goto exit_batch;
    st[sp - 1] = Value::of_i(int16_t(st[sp - 1].i));
    T_STEP(pc + 1);

#define T_IF1(COND) do { \
    if (!sp || size_t(pc) + 2 >= code_len) goto exit_batch; \
    const int32_t v = st[--sp].i; \
    T_STEP((COND) ? pc + rs16(code_ptr + pc + 1) : pc + 3); \
} while (0)
op_ifeq: T_IF1(v == 0);
op_ifne: T_IF1(v != 0);
op_iflt: T_IF1(v < 0);
op_ifge: T_IF1(v >= 0);
op_ifgt: T_IF1(v > 0);
op_ifle: T_IF1(v <= 0);
#undef T_IF1

op_ifnull:
    if (!sp || size_t(pc) + 2 >= code_len) goto exit_batch;
    T_STEP(st[--sp].ref == 0 ? pc + rs16(code_ptr + pc + 1) : pc + 3);
op_ifnonnull:
    if (!sp || size_t(pc) + 2 >= code_len) goto exit_batch;
    T_STEP(st[--sp].ref != 0 ? pc + rs16(code_ptr + pc + 1) : pc + 3);

#define T_IF2(COND) do { \
    if (sp < 2 || size_t(pc) + 2 >= code_len) goto exit_batch; \
    const int32_t a = st[sp - 2].i, b = st[sp - 1].i; \
    sp -= 2; \
    T_STEP((COND) ? pc + rs16(code_ptr + pc + 1) : pc + 3); \
} while (0)
op_if_icmpeq: T_IF2(a == b);
op_if_icmpne: T_IF2(a != b);
op_if_icmplt: T_IF2(a < b);
op_if_icmpge: T_IF2(a >= b);
op_if_icmpgt: T_IF2(a > b);
op_if_icmple: T_IF2(a <= b);
#undef T_IF2

op_if_acmpeq: {
    if (sp < 2 || size_t(pc) + 2 >= code_len) goto exit_batch;
    const int32_t a = st[sp - 2].ref, b = st[sp - 1].ref;
    sp -= 2;
    T_STEP(a == b ? pc + rs16(code_ptr + pc + 1) : pc + 3);
}
op_if_acmpne: {
    if (sp < 2 || size_t(pc) + 2 >= code_len) goto exit_batch;
    const int32_t a = st[sp - 2].ref, b = st[sp - 1].ref;
    sp -= 2;
    T_STEP(a != b ? pc + rs16(code_ptr + pc + 1) : pc + 3);
}
op_goto:
    if (size_t(pc) + 2 >= code_len) goto exit_batch;
    T_STEP(pc + rs16(code_ptr + pc + 1));

op_tableswitch: {
    const size_t pad = (size_t(pc) + 1u + 3u) & ~size_t(3u);
    if (!sp || pad + 12u > code_len) goto exit_batch;
    const int32_t def = int32_t(ru32(code_ptr + pad));
    const int32_t low = int32_t(ru32(code_ptr + pad + 4u));
    const int32_t high = int32_t(ru32(code_ptr + pad + 8u));
    if (high < low) goto exit_batch;
    const uint64_t span = uint64_t(int64_t(high) - int64_t(low) + 1);
    if (span > (code_len - (pad + 12u)) / 4u) goto exit_batch;
    const int32_t key = st[--sp].i;
    const int32_t off = (key >= low && key <= high)
        ? int32_t(ru32(code_ptr + pad + 12u + size_t(int64_t(key) - int64_t(low)) * 4u))
        : def;
    T_STEP(pc + off);
}
op_lookupswitch: {
    const size_t pad = (size_t(pc) + 1u + 3u) & ~size_t(3u);
    if (!sp || pad + 8u > code_len) goto exit_batch;
    const int32_t def = int32_t(ru32(code_ptr + pad));
    const int32_t np = int32_t(ru32(code_ptr + pad + 4u));
    if (np < 0 || uint64_t(np) > (code_len - (pad + 8u)) / 8u) goto exit_batch;
    const uint8_t* const base_pair = code_ptr + pad + 8u;
    int32_t off = def;
    if (np >= 64) {
        if (size_t(pc) >= quick_len) goto exit_batch;
        const int proof = quick_ptr[size_t(pc)].a;
        if (proof == 0) goto exit_batch; // Let slow path prove/cache sortedness or uniform stride once.
        const int32_t key = st[--sp].i;
        if (proof != -1) {
            const int32_t first = int32_t(ru32(base_pair));
            if (key == first) {
                off = int32_t(ru32(base_pair + 4));
            } else if (key > first && key <= int32_t(ru32(base_pair + size_t(np - 1) * 8u))) {
                if (proof > 0) {
                    const uint32_t delta = uint32_t(key) - uint32_t(first);
                    if ((delta % uint32_t(proof)) == 0u) {
                        off = int32_t(ru32(base_pair + size_t(delta / uint32_t(proof)) * 8u + 4u));
                    }
                } else {
                    int32_t lo = 1, hi = np;
                    while (lo < hi) {
                        const int32_t mid = lo + ((hi - lo) >> 1);
                        const int32_t val = int32_t(ru32(base_pair + size_t(mid) * 8u));
                        if (key == val) { off = int32_t(ru32(base_pair + size_t(mid) * 8u + 4u)); break; }
                        if (key < val) hi = mid; else lo = mid + 1;
                    }
                }
            }
        } else {
            const uint8_t* pair = base_pair;
            for (int32_t i = 0; i < np; ++i, pair += 8) {
                if (int32_t(ru32(pair)) == key) { off = int32_t(ru32(pair + 4)); break; }
            }
        }
    } else {
        const int32_t key = st[--sp].i;
        const uint8_t* pair = base_pair;
        for (int32_t i = 0; i < np; ++i, pair += 8) {
            if (int32_t(ru32(pair)) == key) { off = int32_t(ru32(pair + 4)); break; }
        }
    }
    T_STEP(pc + off);
}

op_getstatic: {
    if (sp >= sp_cap || size_t(pc) + 2 >= code_len || size_t(pc) >= quick_len) goto exit_batch;
    const auto& site = quick_ptr[size_t(pc)];
    if (site.kind != 1 || site.a < 0 || size_t(site.a) >= classes.size() || site.b < 0) goto exit_batch;
    auto& cls = classes[size_t(site.a)];
    if (cls.init_state != 2 || size_t(site.b) >= cls.statics.size()) goto exit_batch;
    st[sp++] = cls.statics[size_t(site.b)];
    T_STEP(pc + 3);
}
op_putstatic: {
    if (!sp || size_t(pc) + 2 >= code_len || size_t(pc) >= quick_len) goto exit_batch;
    const auto& site = quick_ptr[size_t(pc)];
    if (site.kind != 1 || site.a < 0 || size_t(site.a) >= classes.size() || site.b < 0) goto exit_batch;
    auto& cls = classes[size_t(site.a)];
    if (cls.init_state != 2 || size_t(site.b) >= cls.statics.size()) goto exit_batch;
    cls.statics[size_t(site.b)] = st[--sp];
    T_STEP(pc + 3);
}
op_getfield: {
    if (!sp || size_t(pc) + 2 >= code_len || size_t(pc) >= quick_len) goto exit_batch;
    const auto& site = quick_ptr[size_t(pc)];
    if (site.kind != 1 || site.a < 0 || size_t(site.a) >= classes.size() || site.b < 0) goto exit_batch;
    const int ref = st[sp - 1].ref;
    if (ref <= 0 || size_t(ref) >= heap.size()) goto exit_batch;
    auto& fields = heap[size_t(ref)].fields;
    if (size_t(site.b) >= fields.size()) goto exit_batch;
    st[sp - 1] = fields[size_t(site.b)];
    T_HOT(pc + 3);
}
op_putfield: {
    if (sp < 2 || size_t(pc) + 2 >= code_len || size_t(pc) >= quick_len) goto exit_batch;
    const auto& site = quick_ptr[size_t(pc)];
    if (site.kind != 1 || site.a < 0 || size_t(site.a) >= classes.size() || site.b < 0) goto exit_batch;
    const int ref = st[sp - 2].ref;
    if (ref <= 0 || size_t(ref) >= heap.size()) goto exit_batch;
    auto& obj = heap[size_t(ref)];
    if (size_t(site.b) >= obj.fields.size()) goto exit_batch;
    if (obj.indexed_key) ++VMS_NATIVE(g_index_key_epoch);
    obj.fields[size_t(site.b)] = st[sp - 1];
    sp -= 2;
    T_HOT(pc + 3);
}
op_arraylength: {
    if (!sp) goto exit_batch;
    const int ref = st[sp - 1].ref;
    if (ref <= 0 || size_t(ref) >= heap.size()) goto exit_batch;
    st[sp - 1] = Value::of_i(int32_t(heap[size_t(ref)].elems.size()));
    T_STEP(pc + 1);
}

op_checkcast: {
    if (!sp || size_t(pc) + 2 >= code_len) goto exit_batch;
    const int ref = st[sp - 1].ref;
    if (ref == 0) T_HOT(pc + 3);
    if (ref < 0 || size_t(ref) >= heap.size() || size_t(pc) >= quick_len) goto exit_batch;
    const auto& site = quick_ptr[size_t(pc)];
    if (site.kind != 5 || site.a < 0 || size_t(site.a) >= classes.size()) goto exit_batch;
    const auto& obj = heap[size_t(ref)];
    if (obj.is_array) goto exit_batch;
    const int cid = obj.cls;
    if (cid == site.a || vm_type::assignable(classes, cid, site.a)) T_HOT(pc + 3);
    goto exit_batch;
}
op_instanceof: {
    if (!sp || size_t(pc) + 2 >= code_len || size_t(pc) >= quick_len) goto exit_batch;
    const auto& site = quick_ptr[size_t(pc)];
    if (site.kind != 5 || site.a < 0 || size_t(site.a) >= classes.size()) goto exit_batch;
    const int ref = st[sp - 1].ref;
    if (ref == 0) {
        st[sp - 1] = Value::of_i(0);
        T_HOT(pc + 3);
    }
    if (ref < 0 || size_t(ref) >= heap.size()) goto exit_batch;
    const auto& obj = heap[size_t(ref)];
    if (obj.is_array) goto exit_batch;
    const int cid = obj.cls;
    const bool ok = (cid == site.a || vm_type::assignable(classes, cid, site.a));
    st[sp - 1] = Value::of_i(ok ? 1 : 0);
    T_HOT(pc + 3);
}
op_invoke_fast: {
    if (r4::state.active ||
#if J2ME_ENABLE_JIT
        VMS_NATIVE(g_native_jit).enabled ||
#endif
        paint_hotspots241::logic_enabled || p2_probe_active())
        goto exit_batch;
    if (size_t(pc) + 2 >= code_len || size_t(pc) >= quick_len) goto exit_batch;
    const unsigned iop = code_ptr[size_t(pc)];
    const auto& site = quick_ptr[size_t(pc)];
    Method* mm = nullptr;
    unsigned n_args = 0;
    const bool is_stat = (iop == 184);
    if (iop == 182) {
        if (site.kind != 4) goto exit_batch;
        n_args = unsigned(site.argc) + 1u;
        if (sp < n_args) goto exit_batch;
        const int self_r = st[sp - n_args].ref;
        if (self_r <= 0 || size_t(self_r) >= heap.size() || heap[size_t(self_r)].cls != site.vclass)
            goto exit_batch;
        if (site.va < 0 || size_t(site.va) >= classes.size()) goto exit_batch;
        auto& mcls = classes[size_t(site.va)];
        if (site.vb < 0 || size_t(site.vb) >= mcls.methods.size()) goto exit_batch;
        mm = &mcls.methods[size_t(site.vb)];
    } else {
        if (site.kind != 3 || site.a < 0 || size_t(site.a) >= classes.size()) goto exit_batch;
        auto& mcls = classes[size_t(site.a)];
        if (is_stat && mcls.init_state != 2) goto exit_batch;
        n_args = unsigned(site.argc) + (is_stat ? 0u : 1u);
        if (sp < n_args) goto exit_batch;
        if (!is_stat) {
            const int self_r = st[sp - n_args].ref;
            if (self_r <= 0 || size_t(self_r) >= heap.size()) goto exit_batch;
        }
        if (site.b < 0 || size_t(site.b) >= mcls.methods.size()) goto exit_batch;
        mm = &mcls.methods[size_t(site.b)];
    }
    const bool is_void = (site.flags & 1u) != 0;
    if (!is_void && (sp - n_args) >= sp_cap) goto exit_batch;
    Value* call_args = n_args ? &st[sp - n_args] : nullptr;

    if ((site.intrinsic >= 22 && site.intrinsic <= 39) ||
        (site.intrinsic >= 43 && site.intrinsic <= 60)) {
        Value res{};
        if (m3g_batch4::intrinsic_leaf_batch5(site.intrinsic, mm, call_args, res)) {
            sp -= n_args;
            if (!is_void) st[sp++] = res;
            T_HOT(pc + 3);
        }
        goto exit_batch;
    }
    if (site.intrinsic != 0) goto exit_batch;
    if (site.library_intrinsic != 0) {
        Value res{};
        if (library_intrinsic_dispatch(site.library_intrinsic, mm, call_args, res)) {
            sp -= n_args;
            if (!is_void) st[sp++] = res;
            T_HOT(pc + 3);
        }
        goto exit_batch;
    }
    if (!mm->native && !(mm->flags & 0x0020)) {
        // Ultra-fast 1-op empty void method (e.g. default hook `void f() {}`)
        if (is_void && mm->handlers.empty() && mm->code.size() == 1 && mm->code[0] == 177 &&
            !city_method_traced_name(mm)) {
            sp -= n_args;
            T_HOT(pc + 3);
        }
        // Direct 1-field setter fast path (`aload_0; xload_1; putfield #k; return`)
        if (is_void && !is_stat && n_args == 2 && mm->handlers.empty() && mm->code.size() == 6 &&
            mm->code[0] == 42 &&
            (mm->code[1] == 27 || mm->code[1] == 31 || mm->code[1] == 35 ||
             mm->code[1] == 39 || mm->code[1] == 43) &&
            mm->code[2] == 181 && mm->code[5] == 177 &&
            mm->quick.size() >= 3 && mm->quick[2].kind == 1 &&
            !city_method_traced_name(mm)) {
            const int slot = mm->quick[2].b;
            auto& target_obj = heap[size_t(call_args[0].ref)];
            if (slot >= 0 && size_t(slot) < target_obj.fields.size() && rem > 4) {
                if (target_obj.indexed_key) ++VMS_NATIVE(g_index_key_epoch);
                target_obj.fields[size_t(slot)] = call_args[1];
                sp -= 2;
                last_op_pc = pc;
                pc += 3;
                rem -= 5;
                goto dispatch;
            }
        }
        if (!is_void && (!is_stat || J2ME_OPT_MATH_LEAF)) {
            if (!mm->read_leaf_kind) {
                const uint8_t rk = classify_read_leaf(*mm);
                mm->read_leaf_kind = rk ? rk : 2;
            }
            if (mm->read_leaf_kind == 1 || mm->read_leaf_kind == 3 || mm->read_leaf_kind == 4) {
                // Direct 1-field getter fast path (`aload_0; getfield #k; xreturn`)
                if (!is_stat && n_args == 1 && mm->code.size() == 5 &&
                    mm->code[0] == 42 && mm->code[1] == 180 &&
                    (mm->code[4] == 172 || mm->code[4] == 174 || mm->code[4] == 176) &&
                    mm->quick.size() >= 2 && mm->quick[1].kind == 1) {
                    const int slot = mm->quick[1].b;
                    const auto& fvec = heap[size_t(call_args[0].ref)].fields;
                    if (slot >= 0 && size_t(slot) < fvec.size() && rem > 3) {
                        st[sp - 1] = fvec[size_t(slot)];
                        ++mm->read_leaf_calls;
                        last_op_pc = pc;
                        pc += 3;
                        rem -= 4;
                        goto dispatch;
                    }
                }
                if (rem > 1) {
                    Value leaf_res{};
                    unsigned leaf_exec = 0;
                    if (execute_read_leaf(mm, call_args, int(n_args), unsigned(rem), leaf_res, leaf_exec)) {
                        sp -= n_args;
                        st[sp++] = leaf_res;
                        last_op_pc = pc;
                        pc += 3;
                        rem -= int(leaf_exec);
                        goto dispatch;
                    }
                }
            }
        }
    }
    goto exit_batch;
}

op_exit:
exit_batch:
#undef T_ARR_STAMP
#undef T_STEP
#undef T_HOT
    const int done = budget - rem;
    if (done > 0) {
        fr.pc = pc;
        fr.op_pc = last_op_pc;
        stack.set_size_raw(sp);
    }
    return done;
}
#endif

static int execute_fast_batch(Frame& fr, int budget) {
#if defined(__GNUC__) && !defined(__STRICT_ANSI__) && !defined(J2ME_P61_PROF) && defined(J2ME_VM_ARRAY_STORAGE_H)
    if (!g_interpreter_fast3_reference &&
        !VMS_EXEC(g_timing_on) &&
        VMS_EXEC(g_fast_float241_enabled) &&
        !fr.method->has_rechecked_deadline &&
        fr.method->cached_elapsed_gates.empty()) {
        return execute_fast_batch_threaded(fr, budget);
    }
#endif
#if J2ME_OPT_BATCH_PC && !defined(J2ME_P61_PROF)
    // Clock/recheck helpers may inspect Frame; retain per-op publication there.
    if(!fr.method->has_rechecked_deadline && fr.method->cached_elapsed_gates.empty())
        return execute_fast_batch_impl<true>(fr,budget);
#endif
    return execute_fast_batch_impl<false>(fr,budget);
}
#include "read_leaf.inc"
#endif
