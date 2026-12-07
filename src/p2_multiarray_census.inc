// VM adapter: no ensure_class, Java execution, allocation, clocks or root walks in observers.
static void p2_multiarray_epoch() {
    p2_multi::state.sync_epoch(resver::g_epoch,resver::g_stats.epochs);
}
static void p2_multiarray_rejected() {
    if(!p2_multi::state.enabled) return;
    p2_multiarray_epoch(); p2_multi::state.reject(r4::state.active);
}
static p2_multi::Context p2_multiarray_begin(const Class& owner,const Method* method,int op_pc,
                                           int cp_index,int dims,const std::string& descriptor) {
    auto& s=p2_multi::state;
    if(!s.enabled) return {};
    p2_multiarray_epoch();
    if(r4::state.active) { auto c=s.begin({},false,true); s.activate(c); return c; }
    p2_multi::Identity id;
    bool valid=method && method->class_id>=0 && size_t(method->class_id)<VMS_CL(g_classes).size();
    if(valid) {
        id.class_id=method->class_id;
        valid=&VMS_CL(g_classes)[size_t(id.class_id)]==&owner && !owner.methods.empty();
    }
    if(valid) {
        // Integer range/difference only: never subtract/order unrelated C++ pointers.
        const uintptr_t base=reinterpret_cast<uintptr_t>(owner.methods.data());
        const uintptr_t address=reinterpret_cast<uintptr_t>(method);
        valid=address>=base && (address-base)%sizeof(Method)==0 &&
            (address-base)/sizeof(Method)<owner.methods.size();
        if(valid) id.method_index=int32_t((address-base)/sizeof(Method));
    }
    unsigned rank=0;
    while(rank<descriptor.size() && rank<256 && descriptor[rank]=='[') ++rank;
    valid=valid && rank>0 && rank<=255 && dims>0 && unsigned(dims)<=rank && rank<descriptor.size();
    if(valid) {
        id.op_pc=op_pc; id.cp_index=cp_index; id.rank=uint16_t(rank); id.dims=uint16_t(dims);
        valid=op_pc>=0 && size_t(op_pc)<method->code.size() && method->code.size()-size_t(op_pc)>=4 &&
            method->code[size_t(op_pc)]==197 &&
            ((int(method->code[size_t(op_pc)+1])<<8)|method->code[size_t(op_pc)+2])==cp_index &&
            int(method->code[size_t(op_pc)+3])==dims && cp_index>0 && size_t(cp_index)<owner.cp.size();
    }
    if(valid) {
        const auto& cp=owner.cp[size_t(cp_index)];
        // descriptor is the original cp_class result already used by case197;
        // CP identity suffices. No second hot-path string comparison/hash/copy.
        valid=cp.tag==7 && cp.a>0 && size_t(cp.a)<owner.cp.size() &&
            owner.cp[size_t(cp.a)].tag==1;
    }
    auto c=s.begin(id,valid,false); s.activate(c); return c; // Bad metadata NEVER rejects the VM operation.
}
static void p2_multiarray_published(unsigned depth,uint32_t length,int ref) {
    auto& s=p2_multi::state;
    if(!s.enabled || r4::state.active) return; // Off never even reads the published payload.
    const auto& published=VMS_HEAP(g_heap)[ref];
    const uint8_t kind=published.elems.references()?'R':uint8_t(published.array_desc[1]);
    s.publish_active(depth,length,kind,published.elems.payload_bytes());
#ifdef J2ME_P2_SITE_LIFETIME_OBSERVER
    p2_site_publication(depth,length,ref,published.generation,kind,published.elems.payload_bytes());
#endif
}
static void p2_multiarray_complete(const p2_multi::Context& context) {
    p2_multi::state.finish_active(context);
}
static void configure_p2_multiarray_census() {
    bool enabled=false;
    const char* source="J2ME_P2_MULTIARRAY_CENSUS";
#if defined(J2ME_HOST_VITA)
    const std::string path=j2me_paths::join("p2-multiarray-census.enable");
    source=path.c_str(); enabled=j2me_paths::root_entry_stat("p2-multiarray-census.enable")==0;
#elif defined(__SWITCH__)
    source="sdmc:/switch/j2me/p2-multiarray-census.enable";
    struct stat st{}; enabled=stat(source,&st)==0;
#else
    const char* flag=std::getenv(source); enabled=flag && std::strcmp(flag,"1")==0;
#endif
    p2_multi::state.enabled=enabled;
    if(enabled) p2_multiarray_epoch();
    log_line("P2MULTI_CONFIG schema=1 enabled="+std::to_string(enabled)+" source="+source+
        " capacity=64 rows_per_report=4 measurement_only=1 scope=case197_only independent_M0=1"
        " publication=successful_alloc_array_return completed=after_original_push r4=skipped"
        " bytes=logical_not_capacity_or_RSS table_epoch=resource_epoch_plus_bump_count"
        " allocation_failure=fatal_may_prevent_final_report fatal_control_flow=exit_or_host_longjmp counters=saturating_u64"
        " generation_exhaustion=permanent_unattributed cycle_exhaustion=no_SITE_until_epoch"
        " active=numeric_sidecar no_extra_lambda_capture=1 abandoned_prefix=report_or_epoch_boundary elision=0");
}
// Only reporting encodes borrowed metadata, into bounded stack buffers; no hot-path strings/copies.
static bool p2_multiarray_hex(const std::string& text,char* output,size_t size) {
    static constexpr char digits[]="0123456789abcdef";
    const size_t count=std::min(text.size(),(size-1)/2);
    for(size_t i=0;i<count;++i) {
        const unsigned c=static_cast<unsigned char>(text[i]);
        output[i*2]=digits[c>>4]; output[i*2+1]=digits[c&15];
    }
    output[count*2]=0; return count!=text.size();
}
static bool p2_multiarray_log_line(const char* line,int written,size_t capacity,const char* kind) {
    if(written<0 || size_t(written)>=capacity) {
        auto& s=p2_multi::state; s.add(s.format_failures);
        char failure[160];
        std::snprintf(failure,sizeof(failure),"P2MULTI_FORMAT_ERROR schema=1 kind=%s format_failures=%llu",
            kind,(unsigned long long)s.format_failures);
        log_line(failure); return false; // Never emit an unmarked partial protocol line.
    }
    log_line(line); return true;
}
static void report_p2_multiarray_census() {
    auto& s=p2_multi::state;
    if(!s.enabled) return;
    p2_multiarray_epoch(); // Also invalidate on restore with NO subsequent case197 invocation.
    // Called only outside callback-free case197; leftover scratch is a fatal/longjmp prefix.
    s.abandon_active();
#ifdef J2ME_P2_SITE_LIFETIME_OBSERVER
    report_p2_site_lifetime();
#endif
    char line[2048];
    const size_t begin=s.cursor;
    const size_t count=s.scan_cycle_exhausted?0:std::min(p2_multi::RowsPerReport,s.used-begin);
    const bool cycle_complete=s.used>0 && begin+count==s.used;
    const uint64_t cycle=s.scan_cycle;
    const int summary_size=std::snprintf(line,sizeof(line),
        "P2MULTI schema=1 epoch=%u epoch_changes=%llu table_generation=%llu invalidations=%llu started=%llu completed=%llu rejected_before_begin=%llu r4_skipped=%llu publications=%llu bytes=%llu outer=%llu children=%llu unattributed=%llu unattributed_bytes=%llu overflow=%llu overflow_bytes=%llu invalid_metadata_operations=%llu stale_context_publications=%llu epoch_publications=%llu epoch_bytes=%llu epoch_unattributed=%llu epoch_overflow=%llu table_used=%u capacity=64 cursor=%u rows_this_report=%u scan_cycle=%llu cycle_complete=%u rows_emitted_before_batch=%llu saturated=%u saturation_events=%llu generation_exhausted=%u generation_exhausted_operations=%llu generation_exhausted_publications=%llu cycle_exhausted=%u format_failures=%llu active_depth=%u active_depth_exhausted=%u active_overlap_operations=%llu active_unattributed_publications=%llu abandoned_active_scopes=%llu active_completions_without_begin=%llu scope=process_cumulative table_scope=current_epoch cycle_scope=non_simultaneous_live_rows partial=started_minus_completed_successful_prefix_only case197_only=1 clocks=none format_truncated=0",
        s.epoch,(unsigned long long)s.epoch_changes,(unsigned long long)s.generation,(unsigned long long)s.invalidations,
        (unsigned long long)s.started,(unsigned long long)s.completed,(unsigned long long)s.rejected_before_begin,
        (unsigned long long)s.r4_skipped,(unsigned long long)s.publications,(unsigned long long)s.bytes,
        (unsigned long long)s.outer,(unsigned long long)s.children,(unsigned long long)s.unattributed,
        (unsigned long long)s.unattributed_bytes,(unsigned long long)s.overflow,(unsigned long long)s.overflow_bytes,
        (unsigned long long)s.invalid_metadata_operations,(unsigned long long)s.stale_context_publications,
        (unsigned long long)s.epoch_publications,(unsigned long long)s.epoch_bytes,
        (unsigned long long)s.epoch_unattributed,(unsigned long long)s.epoch_overflow,
        unsigned(s.used),unsigned(begin),unsigned(count),(unsigned long long)cycle,unsigned(cycle_complete),(unsigned long long)s.rows_emitted,
        unsigned(s.saturated),(unsigned long long)s.saturation_events,unsigned(s.generation_exhausted),
        (unsigned long long)s.generation_exhausted_operations,(unsigned long long)s.generation_exhausted_publications,
        unsigned(s.scan_cycle_exhausted),(unsigned long long)s.format_failures,
        s.active_depth,unsigned(s.active_depth_exhausted),(unsigned long long)s.active_overlap_operations,
        (unsigned long long)s.active_unattributed_publications,(unsigned long long)s.abandoned_active_scopes,
        (unsigned long long)s.active_completions_without_begin);
    if(!p2_multiarray_log_line(line,summary_size,sizeof(line),"summary")) return;
    for(size_t i=begin;i<begin+count;++i) {
        const auto& e=s.entries[i];
        bool valid=e.id.class_id>=0 && size_t(e.id.class_id)<VMS_CL(g_classes).size();
        const Class* c=valid?&VMS_CL(g_classes)[size_t(e.id.class_id)]:nullptr;
        valid=valid && e.id.method_index>=0 && size_t(e.id.method_index)<c->methods.size() &&
            e.id.cp_index>0 && size_t(e.id.cp_index)<c->cp.size();
        const Method* m=valid?&c->methods[size_t(e.id.method_index)]:nullptr;
        int utf=valid?c->cp[size_t(e.id.cp_index)].a:0;
        valid=valid && c->cp[size_t(e.id.cp_index)].tag==7 && utf>0 && size_t(utf)<c->cp.size() &&
            c->cp[size_t(utf)].tag==1;
        char class_hex[97]{},method_hex[97]{},method_desc_hex[161]{},array_hex[193]{};
        bool truncated=false;
        if(valid) {
            truncated=p2_multiarray_hex(c->name,class_hex,sizeof(class_hex));
            truncated=p2_multiarray_hex(m->name,method_hex,sizeof(method_hex))||truncated;
            truncated=p2_multiarray_hex(m->desc,method_desc_hex,sizeof(method_desc_hex))||truncated;
            truncated=p2_multiarray_hex(c->cp[size_t(utf)].utf,array_hex,sizeof(array_hex))||truncated;
        }
        const int site_size=std::snprintf(line,sizeof(line),
            "P2MULTI_SITE schema=1 table_generation=%llu scan_cycle=%llu row=%u epoch=%u class_id=%d method_index=%d op_pc=%d cp_index=%d rank=%u dims=%u depth=%u length=%u storage_kind=%u publications=%llu bytes=%llu metadata_valid=%u metadata_truncated=%u class_hex=%s method_hex=%s method_desc_hex=%s declared_array_hex=%s scope=current_epoch_cumulative snapshot=non_simultaneous_live_rows format_truncated=0",
            (unsigned long long)s.generation,(unsigned long long)cycle,unsigned(i),s.epoch,
            e.id.class_id,e.id.method_index,e.id.op_pc,e.id.cp_index,unsigned(e.id.rank),unsigned(e.id.dims),
            unsigned(e.depth),e.length,unsigned(e.kind),(unsigned long long)e.publications,(unsigned long long)e.bytes,
            unsigned(valid),unsigned(truncated),class_hex,method_hex,method_desc_hex,array_hex);
        if(!p2_multiarray_log_line(line,site_size,sizeof(line),"site")) return;
        s.add(s.rows_emitted);
#ifdef J2ME_P2_SITE_LIFETIME_OBSERVER
        report_p2_site_lifetime_row(i,cycle);
#endif
    }
    if(cycle_complete) { s.cursor=0; s.next_cycle(); } else s.cursor=begin+count;
}
