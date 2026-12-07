// Included after reviewed loading bindings and codec helpers. Observation ONLY.
static bool p2_probe_active() {
    auto& s=p2_alloc::state;
    if(!s.enabled) return false;
    if(r4::state.active) { s.r4_gap=true; return false; }
    // Ages count observed GCs only. An unobserved R4 interval cannot be
    // retroactively labelled first-GC survival on return to observation.
    if(s.r4_gap) { s.invalidate(); s.r4_gap=false; }
    return true;
}
static void p2_probe_epoch() { p2_alloc::state.heap_epoch(resver::g_epoch); }
static void p2_probe_heap_replaced() {
    if(!p2_alloc::state.enabled) return;
    p2_probe_epoch();
    // Invalidate AGAIN after restore's last assignment: class loading between
    // its two assignments can publish temporary generation-0 literal Strings.
    p2_alloc::state.invalidate();
}
static void p2_probe_bind(int cid,const std::vector<uint8_t>& bytes) {
    if(!p2_alloc::state.enabled) return;
    p2_probe_epoch();
    if(cid<0 || size_t(cid)>=VMS_CL(g_classes).size()) return;
    const auto& c=VMS_CL(g_classes)[cid];
    if(c.loading_class==LoadingObject) p2_alloc::state.dependencies[0]=cid;
    if(c.loading_class==LoadingString) p2_alloc::state.dependencies[1]=cid;
    if(c.loading_class==LoadingStringBuilder) p2_alloc::state.dependencies[2]=cid;
    if(c.name!="javax/microedition/lcdui/Graphics") return;
    p2_alloc::state.graphics_class=-1;
    if(rms_jar_identity(bytes.data(),bytes.size())!="6329be081ea6cec03cc1386a061b290bc59fea1f702a0e317e42dc89aed22a92") return;
    if(c.instance_fields!=1 || c.fields.size()!=10 || c.super_id<0 ||
        size_t(c.super_id)>=VMS_CL(g_classes).size() ||
        VMS_CL(g_classes)[c.super_id].loading_class!=LoadingObject) return;
    // Full class SHA pins field and method bytecode. Instance-slot check also
    // pins the linked runtime layout rather than trusting the name alone.
    for(const auto& f:c.fields) if(!f.is_static &&
        (f.name!="strokeStyle" || f.desc!="I" || f.slot!=0 || f.owner!=cid)) return;
    p2_alloc::state.graphics_class=cid;
}
static p2_alloc::Reason p2_probe_wrapper_reason(Method* m,const Value* a,int n,unsigned kind,bool profile) {
    using namespace p2_alloc;
    if(r4::state.active) return R4;
    if(profile || VMS_NATIVE(g_native_jit).enabled) return Profile;
    if(!m || !a || kind>=3 || n!=(kind==0?5:7) || (m->flags&0x0028) || m->native) return Unknown;
    if(m->class_id!=state.graphics_class || state.graphics_class<0) return Untrusted;
    const int expected[]={LoadingObject,LoadingString,LoadingStringBuilder};
    for(unsigned i=0;i<3;++i) {
        int cid=state.dependencies[i];
        if(!loading_intrinsics::valid_class(cid) || VMS_CL(g_classes)[cid].loading_class!=expected[i]) return Untrusted;
        if(VMS_CL(g_classes)[cid].init_state!=2) return Init;
    }
    const auto& c=VMS_CL(g_classes)[m->class_id];
    if(c.init_state!=2) return Init;
    if(!loading_intrinsics::valid_ref(a[0].ref)) return Receiver;
    const auto& receiver=VMS_HEAP(g_heap)[a[0].ref];
    if(receiver.is_array || receiver.cls!=m->class_id || receiver.fields.size()!=size_t(c.instance_fields)) return Receiver;
    const int anchor=a[n-1].i;
    // Conservative future-elision subset: bounded ASCII only. No encoding,
    // Java allocations, virtual method calls, initialization or exceptions.
    if(kind==0) { if(a[1].i<0 || a[1].i>127) return EncodingBound; }
    else {
        if(!loading_intrinsics::valid_ref(a[1].ref)) return Type;
        const auto& input=VMS_HEAP(g_heap)[a[1].ref];
        size_t length=0;
        if(kind==1) {
            if(!input.is_array || input.array_desc!="[C") return Type;
            length=input.elems.size();
        } else {
            if(!loading_intrinsics::exact(a[1].ref,LoadingString)) return Type;
            if(input.text.size()>4096) return EncodingBound;
            for(unsigned char ch:input.text) if(ch>127) return EncodingBound;
            length=input.text.size();
        }
        int off=a[2].i,len=a[3].i;
        if(off<0 || len<0 || size_t(off)>length || size_t(len)>length-size_t(off)) return Range;
        if(len>4096) return EncodingBound;
        if(kind==1) for(int i=0;i<len;++i) { int ch=input.elems.get(size_t(off)+size_t(i)).i; if(ch<0 || ch>127) return EncodingBound; }
    }
    int horizontal=anchor&(1|4|8),vertical=anchor&(2|16|32|64);
    if(anchor!=0 && ((anchor&~127) || (horizontal!=1&&horizontal!=4&&horizontal!=8) ||
        (vertical!=16&&vertical!=32&&vertical!=64))) return Anchor;
    return Eligible;
}
static void p2_probe_wrapper_entry(Method* m,const Value* a,int n,bool profile) {
    if(!p2_alloc::state.enabled || !m || m->class_id<0 || size_t(m->class_id)>=VMS_CL(g_classes).size()) return;
    // Names only SELECT observations; they NEVER establish eligibility.
    if(VMS_CL(g_classes)[m->class_id].name!="javax/microedition/lcdui/Graphics") return;
    int kind=m->name=="drawChar"&&m->desc=="(CIII)V"?0:
        m->name=="drawChars"&&m->desc=="([CIIIII)V"?1:
        m->name=="drawSubstring"&&m->desc=="(Ljava/lang/String;IIIII)V"?2:-1;
    if(kind<0) return;
    p2_probe_epoch();
    ++p2_alloc::state.wrappers[kind][p2_probe_wrapper_reason(m,a,n,unsigned(kind),profile)];
}
