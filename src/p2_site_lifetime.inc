// Default-off numeric join; no allocation policy, root, clock, or Java callback.
static bool g_p2_site_r4_gap=false;
static bool p2_site_observe() {
    auto& life=p2_site::state;
    if(!life.enabled) return false;
    if(r4::state.active) { g_p2_site_r4_gap=true; return false; }
    if(g_p2_site_r4_gap) { life.invalidate(); g_p2_site_r4_gap=false; }
    p2_multiarray_epoch();
    life.sync(resver::g_epoch,resver::g_stats.epochs,p2_multi::state.generation);
    return true;
}
static void p2_site_heap_replaced() {
    if(p2_site::state.enabled) p2_site::state.invalidate();
}
static void p2_site_reused(size_t slot) {
    if(p2_site_observe()) p2_site::state.reuse(slot);
}
static void p2_site_publication(unsigned depth,uint32_t length,int ref,uint32_t generation,uint8_t kind,uint64_t payload) {
    if(!p2_site_observe()) return;
    const auto& census=p2_multi::state;
    const auto& active=census.active;
    int row=-1;
    if(ref>0 && !census.saturated && !census.generation_exhausted &&
       census.active_depth==1 && !census.active_unattributed && !census.active_depth_exhausted &&
       active.started && active.attributed && active.generation==census.generation &&
       depth<active.id.rank && depth<active.id.dims) {
        for(size_t i=0;i<std::min(census.used,p2_multi::Capacity);++i) {
            const auto& e=census.entries[i];
            if(e.used && p2_multi::Census::same(e.id,active.id) && e.depth==depth && e.length==length && e.kind==kind) {
                row=int(i); break;
            }
        }
    }
    p2_site::state.publication(size_t(ref),generation,row,payload);
}
static void configure_p2_site_lifetime() {
    bool requested=false;
    const char* source="J2ME_P2_SITE_LIFETIME";
#if defined(J2ME_HOST_VITA)
    const std::string path=j2me_paths::join("p2-site-lifetime.enable");
    source=path.c_str(); requested=j2me_paths::root_entry_stat("p2-site-lifetime.enable")==0;
#elif defined(__SWITCH__)
    source="sdmc:/switch/j2me/p2-site-lifetime.enable";
    struct stat st{}; requested=stat(source,&st)==0;
#else
    const char* flag=std::getenv(source); requested=flag && std::strcmp(flag,"1")==0;
#endif
    p2_site::state.configure(requested && p2_multi::state.enabled);
    if(p2_site::state.enabled) (void)p2_site_observe();
    log_line("P2SITE_LIFE_CONFIG schema=1 requested="+std::to_string(requested)+
        " enabled="+std::to_string(p2_site::state.enabled)+" source="+source+
        " requires_case197_census=1 independent_M0=1 slot_cap=32768 row_cap=64 sidecar_bytes="+
        std::to_string(sizeof(p2_site::Storage)+sizeof(p2_site::State))+
        " measurement_only=1 roots=none gc_policy_unchanged=1 serialized=0 clocks=none"
        " coverage=partial publication=successful_alloc_array_return_not_ctor_success"
        " first=first_observed_GC_after_birth r4=gap_censored restore=baseline_unknown");
}
static bool p2_site_line(char* line,int written,size_t capacity) {
    if(written<0 || size_t(written)>=capacity) {
        auto& s=p2_site::state; s.add(s.format_failures);
        log_line("P2SITE_LIFE_FORMAT_ERROR schema=1 failures="+std::to_string(s.format_failures));
        return false;
    }
    log_line(line); return true;
}
static void report_p2_site_lifetime() {
    if(!p2_site_observe()) return;
    const auto& s=p2_site::state; const auto& c=s.totals;
    char line[2048];
    const int n=std::snprintf(line,sizeof(line),
        "P2SITE_LIFE schema=1 epoch=%u epoch_changes=%llu table_generation=%llu life_scope=%llu publications=%llu bound=%llu unknown=%llu survived_first=%llu survived_later_visits=%llu died_first=%llu died_later=%llu pending_first=%llu pending_later=%llu lost_before_first=%llu lost_after_first=%llu invalidations=%llu slot_overflow=%llu generation_mismatch=%llu stale_or_vacant=%llu duplicate_publications=%llu payload_mismatch=%llu unknown_scope=%llu accounting_errors=%llu format_failures=%llu saturated=%u saturation_events=%llu accounting_failed=%u scope=process_cumulative_counts rows=current_life_scope_not_process first_survival=unique later_live=repeated_visits unknown_and_lost_not_deaths=1 coverage=partial elision=0",
        s.epoch,(unsigned long long)s.epoch_changes,(unsigned long long)s.table_generation,(unsigned long long)s.scope_changes,
        (unsigned long long)c.publications,(unsigned long long)c.bound,(unsigned long long)c.unknown,
        (unsigned long long)c.survived_first,(unsigned long long)c.survived_later_visits,
        (unsigned long long)c.died_first,(unsigned long long)c.died_later,
        (unsigned long long)c.pending_first,(unsigned long long)c.pending_later,
        (unsigned long long)c.lost_before_first,(unsigned long long)c.lost_after_first,
        (unsigned long long)s.invalidations,(unsigned long long)s.slot_overflow,(unsigned long long)s.generation_mismatch,
        (unsigned long long)s.stale_or_vacant,(unsigned long long)s.duplicate_publications,
        (unsigned long long)s.payload_mismatch,(unsigned long long)s.unknown_scope,
        (unsigned long long)s.accounting_errors,(unsigned long long)s.format_failures,
        unsigned(s.saturated),(unsigned long long)s.saturation_events,unsigned(s.accounting_failed));
    (void)p2_site_line(line,n,sizeof(line));
}
static void report_p2_site_lifetime_row(size_t row,uint64_t cycle) {
    const auto& s=p2_site::state;
    if(!s.enabled || !s.epoch_known || r4::state.active || g_p2_site_r4_gap || row>=p2_site::Capacity) return;
    const auto& r=s.rows[row]; const auto& c=r.counts;
    char line[2048];
    const int n=std::snprintf(line,sizeof(line),
        "P2SITE_LIFE_ROW schema=1 epoch=%u epoch_changes=%llu table_generation=%llu life_scope=%llu scan_cycle=%llu row=%u publications=%llu bound=%llu unknown=%llu survived_first=%llu survived_later_visits=%llu died_first=%llu died_later=%llu pending_first=%llu pending_later=%llu lost_before_first=%llu lost_after_first=%llu payload_known=%u bytes_per_bound_publication=%llu scope=current_life_scope_cumulative snapshot=non_simultaneous_live_rows bytes=logical_birth_payload_not_RSS elision=0",
        s.epoch,(unsigned long long)s.epoch_changes,(unsigned long long)s.table_generation,(unsigned long long)s.scope_changes,
        (unsigned long long)cycle,unsigned(row),
        (unsigned long long)c.publications,(unsigned long long)c.bound,(unsigned long long)c.unknown,
        (unsigned long long)c.survived_first,(unsigned long long)c.survived_later_visits,
        (unsigned long long)c.died_first,(unsigned long long)c.died_later,
        (unsigned long long)c.pending_first,(unsigned long long)c.pending_later,
        (unsigned long long)c.lost_before_first,(unsigned long long)c.lost_after_first,
        unsigned(r.payload_known),(unsigned long long)r.payload_bytes);
    (void)p2_site_line(line,n,sizeof(line));
}
