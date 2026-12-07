// Independent default-off M0, after built-in profile configuration.
static void configure_p2_allocation_probe() {
    bool enabled=false;
    const char* source="J2ME_P2_ALLOCATION_DIAGNOSTICS";
#if defined(J2ME_HOST_VITA)
    const std::string path=j2me_paths::join("p2-allocation-diagnostics.enable");
    source=path.c_str(); enabled=j2me_paths::root_entry_stat("p2-allocation-diagnostics.enable")==0;
#elif defined(__SWITCH__)
    source="sdmc:/switch/j2me/p2-allocation-diagnostics.enable";
    struct stat st{}; enabled=stat(source,&st)==0;
#else
    const char* flag=std::getenv(source); enabled=flag && std::strcmp(flag,"1")==0;
#endif
    p2_alloc::state.enabled=enabled;
    // Configuration does NOT reset process counters or turn baseline objects into newborns.
    log_line("P2ALLOC_CONFIG schema=1 enabled="+std::to_string(enabled)+" source="+source+
        " measurement_only=1 gc_policy_unchanged=1 r4_allocation_observation=off cohort_cap=65536"
        " sidecar_bytes=524288 fixed_BSS_even_off=1 payload_scope=logical_not_RSS"
        " wrapper_scope=resolved_interpreter_invokes_ascii_4096_not_all_entry_paths");
}
static void report_p2_allocation_probe() {
    if(!p2_probe_active()) return;
    p2_probe_epoch();
    const auto& s=p2_alloc::state;
    // Every record is scalar and bounded. No heap/class/root walk at reporting time.
    auto emit=[](const char* text) { log_line(text); };
    char line[2048];
    std::snprintf(line,sizeof(line),
        "P2ALLOC schema=1 attempts=%llu reserved=%llu reused=%llu new_slots=%llu objects=%llu arrays=%llu field_bytes=%llu array_bytes=%llu make_string_finishes=%llu make_string_bytes=%llu overflow_publications=%llu invalidations=%llu generation_mismatch=%llu gc_calls=%llu survived_first=%llu survived_later=%llu died_first=%llu died_later=%llu untracked_sweep_slot_visits=%llu last_gc_live=%llu last_gc_freed=%llu last_gc_slots=%llu scope=process_cumulative publication=native_object_or_array_not_Java_ctor_success payload=logical_not_capacity_or_RSS string_bytes=make_string_only image_bytes=unmeasured cohort=tracked_generation_partial baseline=unknown_after_restore_or_R4_gap cohort_age=observed_GCs clocks=wall_not_CPU",
        (unsigned long long)s.attempts,(unsigned long long)s.reserved,(unsigned long long)s.reused,(unsigned long long)s.new_slots,
        (unsigned long long)s.published[0],(unsigned long long)s.published[1],(unsigned long long)s.logical_bytes[0],(unsigned long long)s.logical_bytes[1],
        (unsigned long long)s.string_finishes,(unsigned long long)s.string_bytes,(unsigned long long)s.overflow_publications,
        (unsigned long long)s.invalidations,(unsigned long long)s.generation_mismatch,(unsigned long long)s.gc_calls,
        (unsigned long long)s.survived_first,(unsigned long long)s.survived_later,(unsigned long long)s.died_first,(unsigned long long)s.died_later,
        (unsigned long long)s.baseline_or_untracked,(unsigned long long)s.last_gc_live,(unsigned long long)s.last_gc_freed,(unsigned long long)s.last_gc_slots);
    emit(line);
    static const char* const categories[]={"diag","native","classes","heap_frames","exec","platform","render"};
    for(unsigned i=0;i<7;++i) {
        const auto& r=s.roots[i];
        std::snprintf(line,sizeof(line),"P2ROOT schema=1 category=%s attempts=%llu valid_handle_range=%llu newly_marked_at_root_visit=%llu scope=process_cumulative trace_delayed_until_all_roots=1 includes_duplicate_visits=1 not_total_transitive_edges=1",
            categories[i],(unsigned long long)r.attempts,(unsigned long long)r.valid,(unsigned long long)r.newly_marked_at_root_visit);
        emit(line);
    }
    static const char* const phases[]={"scratch","roots","trace_including_optional_P7_verify","weak_indexes_and_sweep"};
    for(unsigned i=0;i<4;++i) {
        const auto& w=s.phases[i];
        std::snprintf(line,sizeof(line),"P2GCWALL schema=1 phase=%s calls=%llu us=%llu max_us=%llu backwards=%llu scope=process_cumulative nonoverlapping=1 not_total_GC=1 clock=wall_not_CPU max_scope=all_observed_calls",
            phases[i],(unsigned long long)w.calls,(unsigned long long)w.us,(unsigned long long)w.max_us,(unsigned long long)s.backwards);
        emit(line);
    }
    static const char* const methods[]={"drawChar","drawChars","drawSubstring"};
    for(unsigned i=0;i<3;++i) {
        const auto* w=s.wrappers[i];
        std::snprintf(line,sizeof(line),"P2WRAPPER schema=1 method=%s eligible=%llu r4=%llu profile_or_jit=%llu untrusted=%llu init=%llu receiver=%llu type=%llu range=%llu anchor=%llu encoding_bound=%llu unknown=%llu scope=resolved_interpreter_invokes conservative_subset=ASCII_4096 elision=0",
            methods[i],(unsigned long long)w[0],(unsigned long long)w[1],(unsigned long long)w[2],(unsigned long long)w[3],
            (unsigned long long)w[4],(unsigned long long)w[5],(unsigned long long)w[6],(unsigned long long)w[7],(unsigned long long)w[8],(unsigned long long)w[9],(unsigned long long)w[10]);
        emit(line);
    }
}
