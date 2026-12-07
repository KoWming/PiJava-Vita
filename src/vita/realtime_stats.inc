// Included once by j2mevm.cpp after the core window/protocol helpers.
// Default diagnostics are a fixed set of scalar/window counters, never the
// CONT/P1/JIT/M3G/hot-method diagnostic walk. Full diagnostics are opt-in.
static void emit_vita_runtime_light(const PaintStatsWindow& stats,uint64_t presents,
    const WakeStats& wake,const RuntimeProfileWindow& work,const VitaFrameDelivery::Window& delivery,
    const j2me_audio::VitaAudioSink::Diagnostics& device,const j2me_audio::VitaAudioSink::Stats& audio) {
    char line[1536];
    std::snprintf(line,sizeof(line),"WORKSTAT worker_gross_ms=%.3f worker_syncpaint_ms=%.3f worker_remaining_wall_ms=%.3f gc_ms=%.3f worker_turns=%llu worker_yields=%llu scope=wall_time remaining_scope=wall_estimate_not_cpu light=1",
        work.worker_gross_us/1000.0,work.worker_syncpaint_us/1000.0,work.remaining_wall_us()/1000.0,
        work.gc_us/1000.0,(unsigned long long)work.worker_turns,(unsigned long long)work.worker_yields);
    log_line(line);
    report_frame_window(stats.elapsed_us);
    std::snprintf(line,sizeof(line),"VITAFRAME schema=1 completed=%llu submitted=%llu superseded=%llu untracked_submits=%llu upload_failures=%llu epoch=%llu last_draw_id=%llu last_submitted_id=%llu pending_in=%llu pending_id=%llu scope=window draw_kind=RGB_completion submit_kind=upload_and_swap not_GPU_fence=1 light=1",
        (unsigned long long)delivery.completed,(unsigned long long)delivery.submitted,(unsigned long long)delivery.superseded,
        (unsigned long long)delivery.untracked_submits,(unsigned long long)delivery.upload_failures,(unsigned long long)delivery.epoch,
        (unsigned long long)delivery.last_draw_id,(unsigned long long)delivery.last_submitted_id,
        (unsigned long long)delivery.pending_in,(unsigned long long)delivery.pending_id);
    log_line(line);
    // One-second logic profile: which Java methods the worker thread is inside when
    // sampled. Checkpoint sampling, not CPU time; shares are of samples.
    if (paint_hotspots241::logic_enabled && paint_hotspots241::worker.samples) {
        auto& wk = paint_hotspots241::worker;
        std::sort(wk.hits, wk.hits + wk.used, [](const paint_hotspots241::Hit& a, const paint_hotspots241::Hit& b) { return a.count > b.count; });
        for (size_t i = 0; i < std::min<size_t>(6, wk.used); ++i) {
            const auto& h = wk.hits[i];
            std::snprintf(line, sizeof(line), "LOGICHOT rank=%llu samples=%llu pct=%.1f class=%s method=%s descriptor=%s caller=%s dropped=%llu scope=one_second_window sampling=interpreter_invocations not_method_CPU_time=1",
                (unsigned long long)(i + 1), (unsigned long long)h.count,
                100.0 * double(h.count) / double(wk.samples ? wk.samples : 1),
                VMS_CL(g_classes)[h.method->class_id].name.c_str(), h.method->name.c_str(), h.method->desc.c_str(),
                h.caller ? (VMS_CL(g_classes)[h.caller->class_id].name + "." + h.caller->name).c_str() : "none",
                (unsigned long long)wk.dropped);
            log_line(line);
        }
        paint_hotspots241::logic_samples += wk.samples;
        wk = {};
    }
    // Native M3G frontend wall time (cumulative); the per-window delta is what
    // separates "native raster is the cost" from "the game's Java logic is".
    std::snprintf(line,sizeof(line),"M3GNATIVE schema=1 native_us=%llu hits=%llu submesh_hits=%llu submesh_fb=%llu chunks=%llu visits=%llu scope=cumulative_inside_native_frontend",
        (unsigned long long)m3g_batch4::native_us_total,
        (unsigned long long)(m3g_batch4::stats.clear_hits + m3g_batch4::stats.sprite_hits +
                             m3g_batch4::stats.queue_hits + m3g_batch4::stats.submesh_hits),
        (unsigned long long)m3g_batch4::stats.submesh_hits,
        (unsigned long long)m3g_batch4::stats.submesh_fallbacks,
        (unsigned long long)m3g_row240::m3g_half_fused::chunk_groups,
        (unsigned long long)m3g_row240::m3g_half_fused::chunk_visits);
    log_line(line);
    const auto& present=VMS_PLAT(g_present_stats);
    std::snprintf(line,sizeof(line),"VITAPRESENT schema=1 calls=%llu total_us=%llu upload_us=%llu draw_us=%llu swap_us=%llu max_us=%llu scope=window_wall swap_not_GPU_only_wait=1 stages_in_total=1 light=1",
        (unsigned long long)present.count,(unsigned long long)present.total_us,(unsigned long long)present.prepare_us,
        (unsigned long long)present.submit_us,(unsigned long long)present.gpu_wait_us,(unsigned long long)present.max_us);
    log_line(line);
    std::snprintf(line,sizeof(line),"AUDIOSTAT available=%d paused=%d loaded=%llu started=%llu blocks=%llu frames=%llu mix_ms_sum=%.3f mix_max_ms=%.3f nonzero_blocks=%llu peak=%u pumps=%llu pump_gap_max_ms=%.3f released=%llu queued=%llu queued_min=%llu queue_empty_risk=%llu errors=%llu events_suppressed=%llu",
        VMS_PLAT(g_audio_sink).available()?1:0,VMS_PLAT(g_audio).paused()?1:0,
        (unsigned long long)VMS_PLAT(g_audio).loadedPlayers(),(unsigned long long)VMS_PLAT(g_audio).activePlayers(),
        (unsigned long long)audio.render_blocks,(unsigned long long)audio.render_frames,audio.total_mix_us/1000.0,audio.max_mix_us/1000.0,
        (unsigned long long)audio.nonzero_blocks,audio.peak_abs_sample,(unsigned long long)audio.pump_count,audio.max_pump_gap_us/1000.0,
        (unsigned long long)audio.released_buffers,(unsigned long long)device.owned_snapshot,(unsigned long long)audio.min_queued_buffers,
        (unsigned long long)audio.queue_empty_polls,(unsigned long long)audio.errors,(unsigned long long)VMS_PLAT(g_audio_event_suppressed));
    log_line(line);
    std::snprintf(line,sizeof(line),"STAT slice=%d window_ms=%.3f canvas_fps=%.2f paint_calls=%llu canvas_paint_avg_ms=%.3f canvas_paint_max_ms=%.3f worker_ms_sum=%.3f wake_late_max_ms=%llu speed=%d game_clock_scale=%.6f game_clock_paused=%d raw_draw_scope=draw_callbacks logic_fps=unavailable light=1",
        VMS_EXEC(g_slices),stats.elapsed_us/1000.0,stats.elapsed_us>0?presents*1000000.0/stats.elapsed_us:0.0,
        (unsigned long long)stats.canvas_paints,stats.paint_avg_ms(),stats.paint_max_us/1000.0,stats.worker_us/1000.0,
        (unsigned long long)wake.wake_late_max_ms,VMS_EXEC(g_speed_cap),VMS_EXEC(g_game_clock).scale,VMS_EXEC(g_game_clock).paused?1:0);
    log_line(line);
    report_m3g_p1b_diagnostics();
    report_m3g_primitive_fill();
    report_m3g_a2_backup();
}
static void emit_vita_realtime_observation(const j2me_audio::VitaAudioSink::Diagnostics& device,
    int64_t began,bool full,uint64_t admitted,uint64_t deferred) {
    char line[1536];
    std::snprintf(line,sizeof(line),"VITAAUDIODEV schema=1 render_calls=%llu render_us=%llu render_max_us=%llu output_calls=%llu output_us=%llu output_max_us=%llu output_errors=%llu errors=%llu underflows=%llu drain_calls=%llu drain_us=%llu drain_max_us=%llu pump_attempts=%llu attempt_gap_max_us=%llu render_gap_max_us=%llu budget_refills=%llu budget_blocks=%llu budget_skips=%llu budget_overruns=%llu budget_max_us=%llu budget_estimate_us=%llu owned=%llu queued=%llu owned_highwater=%llu queued_highwater=%llu scope=window_wall output_worker_parallel=1 render_in_pump=%d ownership_not_playable_headroom=1 underflow_not_exact_speaker_dropout=1",
        (unsigned long long)device.render.calls,(unsigned long long)device.render.total_us,(unsigned long long)device.render.max_us,
        (unsigned long long)device.output.calls,(unsigned long long)device.output.total_us,(unsigned long long)device.output.max_us,
        (unsigned long long)device.output_errors,(unsigned long long)device.errors,(unsigned long long)device.underflows,
        (unsigned long long)device.drain.calls,(unsigned long long)device.drain.total_us,(unsigned long long)device.drain.max_us,
        (unsigned long long)device.pump_attempts,(unsigned long long)device.attempt_gap.max_us,(unsigned long long)device.render_gap.max_us,
        (unsigned long long)device.budget_refills,(unsigned long long)device.budget_blocks,(unsigned long long)device.budget_skips,
        (unsigned long long)device.budget_overruns,(unsigned long long)device.budget_refill.max_us,(unsigned long long)device.budget_estimate_us,
        (unsigned long long)device.owned_snapshot,(unsigned long long)device.queued_snapshot,
        (unsigned long long)device.owned_highwater,(unsigned long long)device.queued_highwater,
        device.async_render?0:1);
    log_line(line);
    const int64_t now=paint_clock_us();
    const uint64_t elapsed=now>=began?uint64_t(now-began):0;
    const uint64_t budget=g_vita_realtime.reference?0:vita_realtime::Policy::DiagnosticBudgetUs;
    log_line("VITADIAG schema=1 mode="+std::string(g_vita_realtime.reference?"reference":full?"full":"light")+
        " report_us="+std::to_string(elapsed)+" budget_us="+std::to_string(budget)+
        " admitted="+std::to_string(admitted)+" deferred="+std::to_string(deferred)+
        " overrun_us="+std::to_string(budget&&elapsed>budget?elapsed-budget:0)+
        " drain_failures_cumulative="+std::to_string(g_vita_log_drain_failures)+
        " scope=report_wall_observation excludes_this_line_and_final_refill=1 cooperative_not_preemption=1");
    log_line(j2melog::vita_metrics_line());
}
