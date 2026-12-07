// Native derived controls/counters: no Java/API or J2S5 wire-format edits.
// Appending the POD row Stats tail DOES change RuntimeState extent/ABI/binding.
// Half-compact controls are cold-host configuration, never read by a kernel.
#include "m3g_field_cache.h"
#include "paint_split.h"
// R69: reference switch for the native M3G row/half path. Disabling it at cold
// configuration time exercises the Java fallback that shipped before this path
// existed, which is what `r4_certified` was missing: until now nothing ever set
// VMS_RS(g_m3g_row240_enabled) to false on a real run.
// R72: runtime strategy switch for binary32 narrowing (see m3g_float_rounding.h).
// Default keeps the platform default; the marker forces the volatile variant so
// the two can be compared inside one binary.
static void configure_m3g_float_rounding() {
    bool reference=false;std::string source="none";
#if defined(J2ME_HOST_VITA)
    source=j2me_paths::join("m3g-float-rounding.reference.enable");
    reference=j2me_paths::root_entry_stat("m3g-float-rounding.reference.enable")==0;
#elif defined(__SWITCH__)
    source=std::string("sdmc:/switch/j2me/m3g-float-rounding.reference.enable");
    struct stat file{};
    reference=stat(source.c_str(),&file)==0;
#else
    source="J2ME_M3G_FLOAT_ROUNDING_REFERENCE";
    const char* value=std::getenv(source.c_str());
    reference=value&&std::strcmp(value,"1")==0;
#endif
    if(reference)m3g_float_rounding::plain=false;
    m3g_float_rounding::reference_requested=reference;
    log_line("M3GFLOATROUND schema=1 reference="+std::to_string(reference)+
             " plain="+std::to_string(m3g_float_rounding::plain)+
             " reference_source="+source+
             " scope=cold_host_configuration affects=m3g_texture238_helpers fallback=x87_volatile_narrowing"
             " performance_certified=0");
}

static void configure_m3g_row240_reference() {
    bool reference=false;std::string source="none";
#if defined(J2ME_HOST_VITA)
    source=j2me_paths::join("m3g-row240.reference.enable");
    reference=j2me_paths::root_entry_stat("m3g-row240.reference.enable")==0;
#elif defined(__SWITCH__)
    source=std::string("sdmc:/switch/j2me/m3g-row240.reference.enable");
    struct stat file{};
    reference=stat(source.c_str(),&file)==0;
#else
    source="J2ME_M3G_ROW240_REFERENCE";
    const char* value=std::getenv(source.c_str());
    reference=value&&std::strcmp(value,"1")==0;
#endif
    if(reference)VMS_RS(g_m3g_row240_enabled)=false;
    log_line("M3GROW240_CONFIG schema=1 reference="+std::to_string(reference)+
        " enabled="+std::to_string(VMS_RS(g_m3g_row240_enabled))+" reference_source="+source+
        " scope=cold_host_configuration affects=row_and_half_native_paths"
        " fallback=java_rasterizer performance_certified=0");
}
static void configure_m3g_texture_units() {
    bool reference=false;std::string source="none";
#if defined(J2ME_HOST_VITA)
    source=j2me_paths::join("m3g-texunit-cache.reference.enable");
    reference=j2me_paths::root_entry_stat("m3g-texunit-cache.reference.enable")==0;
#elif defined(__SWITCH__)
    source=std::string("sdmc:/switch/j2me/m3g-texunit-cache.reference.enable");
    struct stat file{};
    reference=stat(source.c_str(),&file)==0;
#else
    source="J2ME_M3G_TEXUNIT_CACHE_REFERENCE";
    const char* value=std::getenv(source.c_str());
    reference=value&&std::strcmp(value,"1")==0;
#endif
    m3g_span239::unit_cache_reference=reference;
    for(auto& entry:m3g_span239::unit_cache)entry=m3g_span239::UnitCacheEntry{};
    log_line("M3GTEXUNIT_CONFIG schema=1 reference="+std::to_string(reference)+
        " effective="+std::to_string(!reference)+" reference_source="+source+
        " ownership=vm_local_metadata_table serialized=0 java_roots=0 entries=16"
        " validates=enum_refs,tex_image,mip_level_refs,live_pixel_array,blend_colour,repeat,alias"
        " scope=cold_host_configuration performance_certified=0");
}
static void configure_m3g_field_cache() {
    bool reference=false;std::string source="none";
#if defined(J2ME_HOST_VITA)
    source=j2me_paths::join("m3g-field-cache.reference.enable");
    reference=j2me_paths::root_entry_stat("m3g-field-cache.reference.enable")==0;
#elif defined(__SWITCH__)
    source=std::string("sdmc:/switch/j2me/m3g-field-cache.reference.enable");
    struct stat file{};
    reference=stat(source.c_str(),&file)==0;
#else
    source="J2ME_M3G_FIELD_CACHE_REFERENCE";
    const char* value=std::getenv(source.c_str());
    reference=value&&std::strcmp(value,"1")==0;
#endif
    m3g_field_cache::reference=reference;
    m3g_field_cache::clear();
    log_line("M3GFIELDCACHE_CONFIG schema=1 reference="+std::to_string(reference)+
        " effective="+std::to_string(!reference)+" reference_source="+source+
        " ownership=vm_local_metadata_table serialized=0 java_roots=0 buckets="+std::to_string(m3g_field_cache::Buckets)+
        " invalidates_on=pointer_or_content_mismatch scope=cold_host_configuration performance_certified=0");
}

static void configure_paint_split() {
    bool enabled=false;std::string source="none";
#if defined(J2ME_HOST_VITA)
    source=j2me_paths::join("m3g-paint-split.enable");
    enabled=j2me_paths::root_entry_stat("m3g-paint-split.enable")==0;
#elif defined(__SWITCH__)
    source=std::string("sdmc:/switch/j2me/m3g-paint-split.enable");
    struct stat file{};
    enabled=stat(source.c_str(),&file)==0;
#else
    source="J2ME_M3G_PAINT_SPLIT";
    const char* value=std::getenv(source.c_str());
    enabled=value&&std::strcmp(value,"1")==0;
#endif
    paint_split::enabled=enabled;
    paint_split::clear();
    log_line("PAINTSPLIT_CONFIG schema=1 enabled="+std::to_string(enabled)+" source="+source+
        " scope=cold_host_configuration diagnostic_only=1 clock=wall_not_cpu"
        " renderer_unchanged=1 ownership=vm_local_metadata serialized=0"
        " java_roots=0 performance_certified=0");
}
static void report_paint_split() {
    if(!paint_split::enabled)return;
    using namespace paint_split;
    char line[1024];
    const int n=std::snprintf(line,sizeof(line),
        "PAINTSPLIT schema=1 fill_rect_calls=%llu fill_rect_us=%llu draw_image_calls=%llu draw_image_us=%llu"
        " draw_region_calls=%llu draw_region_us=%llu draw_rgb_calls=%llu draw_rgb_us=%llu"
        " draw_string_calls=%llu draw_string_us=%llu draw_line_calls=%llu draw_line_us=%llu"
        " triangles_calls=%llu triangles_us=%llu other_calls=%llu other_us=%llu"
        " scope=process_cumulative clock=wall_not_cpu includes=graphics_native_entry_only"
        " excludes=java_interpretation_outside_graphics_native paint_callbacks_not_frames",
        (unsigned long long)calls[FillRect],(unsigned long long)wall_us[FillRect],
        (unsigned long long)calls[DrawImage],(unsigned long long)wall_us[DrawImage],
        (unsigned long long)calls[DrawRegion],(unsigned long long)wall_us[DrawRegion],
        (unsigned long long)calls[DrawRGB],(unsigned long long)wall_us[DrawRGB],
        (unsigned long long)calls[DrawString],(unsigned long long)wall_us[DrawString],
        (unsigned long long)calls[DrawLine],(unsigned long long)wall_us[DrawLine],
        (unsigned long long)calls[Triangles],(unsigned long long)wall_us[Triangles],
        (unsigned long long)calls[OtherGraphics],(unsigned long long)wall_us[OtherGraphics]);
    if(n<0||size_t(n)>=sizeof(line)){log_line("PAINTSPLIT_ERROR schema=1 reason=report_format_overflow");return;}
    log_line(line);
}
static void configure_m3g_half_compact() {
    auto flag=[](const char* marker,const char* environment,std::string& source){
#if defined(J2ME_HOST_VITA)
        (void)environment;
        source=j2me_paths::join(marker);
        return j2me_paths::root_entry_stat(marker)==0;
#elif defined(__SWITCH__)
        (void)environment;
        source=std::string("sdmc:/switch/j2me/")+marker;
        struct stat file{};
        return stat(source.c_str(),&file)==0;
#else
        (void)marker;
        source=environment;
        const char* value=std::getenv(environment);
        return value&&std::strcmp(value,"1")==0;
#endif
    };
    auto& control=m3g_row240::stats.compact.control;
    std::string enable_source,reference_source,diagnostics_source;
    control.requested_enable=flag("m3g-half-compact.enable","J2ME_M3G_HALF_COMPACT_ENABLE",enable_source);
    control.reference=flag("m3g-half-compact.reference","J2ME_M3G_HALF_COMPACT_REFERENCE",reference_source);
    control.diagnostics=flag("m3g-half-compact.diagnostics","J2ME_M3G_HALF_COMPACT_DIAGNOSTICS",diagnostics_source);
    log_line("M3GHALFCOMPACT_CONFIG schema=1 layout_version=1 requested_enable="+
        std::to_string(control.requested_enable)+" reference="+std::to_string(control.reference)+
        " effective_enable="+std::to_string(control.effective_enable())+
        " diagnostics="+std::to_string(control.diagnostics)+
        " enable_source="+enable_source+" reference_source="+reference_source+
        " diagnostics_source="+diagnostics_source+
        " scope=cold_host_configuration default_enable=0 reference_wins=1"
        " ownership=runtime_state_row_stats_pod abi_extent_changed=1"
        " p1b_work_scope=baseline_logical_rectangle new_work_scope=actual_payload_and_completed_commit_tests"
        " production_certified=0");
}
// Cold, VM-owned experimental control. No file/environment reads in a kernel.
static void configure_m3g_commit_span() {
    auto flag=[](const char* marker,const char* environment,std::string& source){
#if defined(J2ME_HOST_VITA)
        (void)environment;
        source=j2me_paths::join(marker);
        return j2me_paths::root_entry_stat(marker)==0;
#elif defined(__SWITCH__)
        (void)environment;
        source=std::string("sdmc:/switch/j2me/")+marker;
        struct stat file{};
        return stat(source.c_str(),&file)==0;
#else
        (void)marker;
        source=environment;
        const char* value=std::getenv(environment);
        return value&&std::strcmp(value,"1")==0;
#endif
    };
    auto& control=m3g_row240::stats.commit_span;
    std::string enable_source,reference_source;
    control.requested_enable=flag("m3g-commit-span.enable","J2ME_M3G_COMMIT_SPAN_ENABLE",enable_source);
    control.reference=flag("m3g-commit-span.reference.enable","J2ME_M3G_COMMIT_SPAN_REFERENCE",reference_source);
    log_line("M3GCOMMITSPAN_CONFIG schema=1 requested_enable="+
        std::to_string(control.requested_enable)+" reference="+std::to_string(control.reference)+
        " effective_enable="+std::to_string(control.effective_enable())+
        " enable_source="+enable_source+" reference_source="+reference_source+
        " scope=cold_host_configuration default_enable=0 reference_wins=1"
        " ownership=runtime_state_row_stats_pod serialized=0 abi_extent_changed=1"
        " route_scope=default_rectangular_half_only compact_route_unchanged=1"
        " default_bounds=original_rectangle experimental_bounds=replayed_f32_span"
        " performance_certified=0");
}
static void configure_m3g_p1b_diagnostics() {
    bool enabled = false;
    std::string source;
#if defined(J2ME_HOST_VITA)
    source = j2me_paths::join("m3g-p1b-diagnostics.enable");
    enabled = j2me_paths::root_entry_stat("m3g-p1b-diagnostics.enable") == 0;
#elif defined(__SWITCH__)
    source = "sdmc:/switch/j2me/m3g-p1b-diagnostics.enable";
    struct stat file{};
    enabled = stat(source.c_str(), &file) == 0;
#else
    source = "J2ME_M3G_P1B_DIAGNOSTICS";
    const char* flag = std::getenv(source.c_str());
    enabled = flag && std::strcmp(flag, "1") == 0;
#endif
    m3g_row240::stats.p1b.enabled = enabled;
    m3g_row240::stats.half_call.enabled = enabled; // same cold opt-in, distinct schema/sampler
    if (enabled) VMS_EXEC(g_timing_on) = true;     // R104: same-marker gate for window clocks
    configure_m3g_half_compact(); // existing caller is already after p1_configure()
    configure_m3g_commit_span();
    configure_m3g_field_cache();
    configure_m3g_texture_units();
    configure_m3g_float_rounding();
    configure_m3g_row240_reference();
    configure_paint_split();
    const bool compact=m3g_row240::stats.compact.control.effective_enable();
    const bool span=m3g_row240::stats.commit_span.effective_enable();
    log_line("M3GP1B_CONFIG schema=1 enabled=" + std::to_string(enabled) +
        " source=" + source + " scope=process_configuration diagnostic_only=1"
        " renderer_unchanged="+std::to_string(!compact&&!span)+
        " renderer_variant=half_compact_layout_v1 compact_effective_enable="+std::to_string(compact)+
        " commit_span_effective_enable="+std::to_string(span)+
        " work_scope=baseline_logical_rectangle sample_period=64 r4_certified=0");
}

static void report_m3g_half_compact() {
    const auto& state=m3g_row240::stats.compact;
    if(!state.control.diagnostics)return;
    const auto& c=state.counters;
    using R=m3g_half_compact::Route;
    auto route=[&](R r){return (unsigned long long)c.routes[unsigned(r)];};
    char line[2048];
    const int n=std::snprintf(line,sizeof(line),
        "M3GHALFCOMPACT schema=1 layout_version=1 effective_enable=%u reference=%u"
        " half_attempts=%llu native_disabled=%llu admitted=%llu"
        " route_off=%llu route_reference=%llu route_small_budget=%llu route_invalid_spans=%llu route_budget=%llu"
        " null_metadata=%llu null_out=%llu null_depth=%llu null_plan=%llu route_compact=%llu"
        " compact_successes=%llu compact_declines=%llu logical_rectangle_slots=%llu metadata_rows_visited=%llu"
        " selected_rectangle_slots=%llu selected_compact_slots=%llu"
        " metadata_value_init_bytes=%llu compact_value_init_bytes=%llu old_value_init_bytes=%llu"
        " actual_commit_tests=%llu compact_commit_tests=%llu"
        " scope=process_cumulative init_scope=successful_payload_including_abandoned_candidate"
        " selected_scope=allocated_geometry_including_late_declines"
        " commit_scope=completed_inner_loop_tests_not_stores p1b_work_scope=baseline_logical_rectangle"
        " allocator_peak_proven=0 clock=none production_certified=0",
        unsigned(state.control.effective_enable()),unsigned(state.control.reference),
        (unsigned long long)c.half_attempts,(unsigned long long)c.native_disabled,(unsigned long long)c.admitted,
        route(R::Off),route(R::Reference),route(R::SmallBudget),route(R::InvalidSpans),route(R::Budget),
        route(R::NullMetadata),route(R::NullOut),route(R::NullDepth),route(R::NullPlan),route(R::Compact),
        (unsigned long long)c.compact_successes,(unsigned long long)c.compact_declines,
        (unsigned long long)c.logical_rectangle_slots,(unsigned long long)c.metadata_rows_visited,
        (unsigned long long)c.selected_rectangle_slots,(unsigned long long)c.selected_compact_slots,
        (unsigned long long)c.metadata_value_init_bytes,(unsigned long long)c.compact_value_init_bytes,
        (unsigned long long)c.old_value_init_bytes,(unsigned long long)c.actual_commit_tests,
        (unsigned long long)c.compact_commit_tests);
    if(n<0||size_t(n)>=sizeof(line)){
        log_line("M3GHALFCOMPACT_ERROR schema=1 reason=report_format_overflow");return;
    }
    log_line(line);
}
// Legacy fused P1B opens AFTER prepare/prescan/scratch allocation, unlike old
// draw_half. Keep its fields/schema verbatim for history, not renderer speedup.
// Only this new outer-scope record has the same complete boundary on both paths.
static void report_m3g_half_call() {
    const auto& s=m3g_row240::stats.half_call;
    if(!s.enabled||(s.attempts==0&&s.native_disabled==0))return;
    char line[2048];
    const int n=std::snprintf(line,sizeof(line),
        "M3GHALFCALL schema=1 attempts=%llu successes=%llu declines=%llu native_disabled=%llu"
        " sampled_attempts=%llu sampled_successes=%llu sampled_declines=%llu"
        " sample_success_wall_us=%llu sample_decline_wall_us=%llu"
        " max_sample_success_us=%llu max_sample_decline_us=%llu clock_backwards=%llu"
        " scope=complete_draw_half_including_prepare_allocation_free aggregation=process_cumulative"
        " sample_period=64 sampling=independent_native_enabled_draw_half_attempts"
        " native_disabled_sampled=0 max_scope=sampled_only clock=wall_not_CPU"
        " includes=fused_refusal_old_fallback_prescan_commit_scratch_free"
        " excludes=direct_batch_run_half_calls estimator=none"
        " legacy_fused_p1b_scope=excludes_prepare_prescan_scratch_allocation_and_free"
        " legacy_cross_renderer_speedup_valid=0 control=existing_p1b_diagnostics_default_off"
        " ownership=runtime_state_row_stats_pod abi_extent_changed=1 historical_artifact_revalidated=0",
        (unsigned long long)s.attempts,(unsigned long long)s.successes,
        (unsigned long long)s.declines,(unsigned long long)s.native_disabled,
        (unsigned long long)s.sampled_attempts,(unsigned long long)s.sampled_successes,
        (unsigned long long)s.sampled_declines,(unsigned long long)s.sample_success_wall_us,
        (unsigned long long)s.sample_decline_wall_us,(unsigned long long)s.max_success_us,
        (unsigned long long)s.max_decline_us,(unsigned long long)s.clock_backwards);
    if(n<0||size_t(n)>=sizeof(line)){
        log_line("M3GHALFCALL_ERROR schema=1 reason=report_format_overflow");return;
    }
    log_line(line);
}
// Sub-phase split of prepare (sampled 1/64) plus the post-prepare allocation gap.
// Clocks only run when the cold P1B opt-in is on; default renderer is unchanged.
static void report_m3g_half_prep() {
    const auto& s=m3g_row240::stats;
    if(!s.half_call.enabled||s.prep_marks==0)return;
    char line[1024];
    const int n=std::snprintf(line,sizeof(line),
        "M3GHALFPREP schema=1 marks=%llu fields_us=%llu texture_us=%llu shade_us=%llu alloc_us=%llu"
        " tex_resolve_us=%llu tex_units_us=%llu tex_arrays_us=%llu"
        " scope=sampled_subset_of_prepare_and_allocation aggregation=process_cumulative"
        " sample_period=64 clock=wall_not_CPU fields=guards_class_and_field_lookups"
        " texture=prepare_texture_pixels_batch tex_resolve=field_and_array_resolution"
        " tex_units=per_unit_sampler_and_levels tex_arrays=row_start_s_t_array_reads"
        " shade=color_and_blend_setup_plus_finite_checks"
        " alloc=between_prepared_and_scratch_ready_incl_three_buffers free_scope=excluded"
        " additive_with_halfcall=0 control=existing_p1b_diagnostics_default_off"
        " abi_extent_changed=1 performance_certified=0",
        (unsigned long long)s.prep_marks,(unsigned long long)s.prep_fields_us,
        (unsigned long long)s.prep_texture_us,(unsigned long long)s.prep_shade_us,
        (unsigned long long)s.prep_alloc_us,(unsigned long long)s.prep_tex_resolve_us,
        (unsigned long long)s.prep_tex_units_us,(unsigned long long)s.prep_tex_arrays_us);
    if(n<0||size_t(n)>=sizeof(line)){
    log_line("M3GHALFPREP_ERROR schema=1 reason=report_format_overflow");return;
    }
    log_line(line);
    log_line(std::string("M3GTEXUNIT schema=1 hits=")+std::to_string((unsigned long long)m3g_span239::unit_cache_stats.hits)+
        " misses="+std::to_string((unsigned long long)m3g_span239::unit_cache_stats.misses)+
        " stores="+std::to_string((unsigned long long)m3g_span239::unit_cache_stats.stores)+
        " reference="+std::to_string(m3g_span239::unit_cache_reference?1:0)+
        " scope=process_cumulative clock=none");
    log_line(std::string("M3GFIELDCACHE schema=1 hits=")+std::to_string((unsigned long long)m3g_field_cache::hits)+
        " misses="+std::to_string((unsigned long long)m3g_field_cache::misses)+
        " rejects="+std::to_string((unsigned long long)m3g_field_cache::rejects)+
        " stores="+std::to_string((unsigned long long)m3g_field_cache::stores)+
        " bypass="+std::to_string((unsigned long long)m3g_field_cache::bypass)+
        " reference="+std::to_string(m3g_field_cache::reference)+
        " scope=process_cumulative_of_exported_rows performance_certified=0");
}
// Level-entry budget: named-jar image decode vs decoded-image cache copy.
// Silent unless p1b diagnostics are enabled (default off), and silent in
// windows where nothing was loaded, so production rows are unchanged.
static void report_image_budget() {
    static uint64_t last_decode=0,last_copy=0;
    const uint64_t decode=VMS_RS(g_image_decode_us),copy=VMS_RS(g_image_copy_us);
    if(decode==last_decode&&copy==last_copy)return;
    // The engine zeroes these counters on an epoch change, so a decrease is a
    // new epoch rather than a negative delta; never let it wrap.
    const uint64_t window_decode=decode>=last_decode?decode-last_decode:decode;
    const uint64_t window_copy=copy>=last_copy?copy-last_copy:copy;
    last_decode=decode;last_copy=copy;
    log_line(std::string("IMGBUDGET schema=1 decode_us=")+std::to_string((unsigned long long)window_decode)+
        " copy_us="+std::to_string((unsigned long long)window_copy)+
        " total_decode_us="+std::to_string((unsigned long long)decode)+
        " total_copy_us="+std::to_string((unsigned long long)copy)+
        " scope=window_wall_since_previous_report clock=paint_clock_us"
        " counted=named_jar_images_only cache_copy=decoded_image_cache_hits"
        " excludes=png_chunk_parse_without_cache_lookup performance_certified=0");
}
static void report_m3g_p1b_diagnostics() {
    report_m3g_half_compact(); // independent of legacy P1B diagnostic enable
    report_m3g_half_call(); // same cold enable; silent until draw_half is observed
    report_m3g_half_prep(); // prepare sub-phases; silent unless sampled
    report_paint_split(); // graphics entry breakdown; silent unless enabled
    report_image_budget(); // level-entry decode/copy deltas; silent unless loads
    const auto& state = m3g_row240::stats.p1b;
    if (!state.enabled) return;
    auto emit = [](const char* kind, const m3g_p1b::KindStats& p) {
        char line[2048];
        const int n = std::snprintf(line, sizeof(line),
            "M3GP1B schema=1 kind=%s attempts=%llu successes=%llu"
            " decline_shape=%llu decline_callback=%llu decline_alias=%llu decline_coordinate=%llu"
            " bypasses=%llu sampled_attempts=%llu sampled_successes=%llu sampled_declines=%llu"
            " sample_prepare_us=%llu sample_scratch_us=%llu sample_raster_us=%llu sample_commit_us=%llu"
            " sample_success_wall_us=%llu sample_decline_wall_us=%llu"
            " max_sample_success_us=%llu max_sample_decline_us=%llu clock_backwards=%llu"
            " scratch_slots=%llu actual_span_pixels=%llu commit_scan_slots=%llu"
            " scope=process_cumulative sample_period=64 sampling=independent_kind_attempts"
            " phase_samples_include_declines=1 max_scope=sampled_only"
            " wall_scope=kernel_phase_excludes_scratch_free_and_legacy_tail"
            " span_pixels_scope=encountered_geometry_not_executed_pixels clock=wall_not_CPU"
            " scratch_slots_scope=baseline_logical_rectangle commit_scan_slots_scope=baseline_logical_rectangle",
            kind, (unsigned long long)p.attempts, (unsigned long long)p.successes,
            (unsigned long long)p.declines[0], (unsigned long long)p.declines[1],
            (unsigned long long)p.declines[2], (unsigned long long)p.declines[3],
            (unsigned long long)p.bypasses, (unsigned long long)p.sampled_attempts,
            (unsigned long long)p.sampled_successes, (unsigned long long)p.sampled_declines,
            (unsigned long long)p.sample_prepare_us, (unsigned long long)p.sample_scratch_us,
            (unsigned long long)p.sample_raster_us, (unsigned long long)p.sample_commit_us,
            (unsigned long long)p.sample_success_wall_us, (unsigned long long)p.sample_decline_wall_us,
            (unsigned long long)p.max_success_us, (unsigned long long)p.max_decline_us,
            (unsigned long long)p.clock_backwards, (unsigned long long)p.scratch_slots,
            (unsigned long long)p.actual_span_pixels, (unsigned long long)p.commit_scan_slots);
        if (n < 0 || size_t(n) >= sizeof(line)) {
            log_line("M3GP1B_ERROR schema=1 reason=report_format_overflow");
            return;
        }
        log_line(line);
    };
    emit("half", state.half);
    emit("row", state.row);
}
