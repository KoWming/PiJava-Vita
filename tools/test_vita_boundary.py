#!/usr/bin/env python3
"""Standalone host-boundary regression: compile production decisions in a fake VM.

No Vita SDK/full VM build is needed. Helpers, pending-work selection, host work
and post-present dispatch are extracted verbatim with checked delimiters; profile,
completed-paint budget and frame-delivery headers are included from production.
Java execution, audio, lifecycle effects and painting are deliberately mocked.
This checks boundary dispatch/wiring, not Java continuations or Vita GPU behavior.
"""
from pathlib import Path
import os
import re
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def excerpt(source, begin, end):
    assert source.count(begin) == 1, f"production start delimiter changed: {begin!r}"
    assert source.count(end) == 1, f"production end delimiter changed: {end!r}"
    start = source.index(begin)
    stop = source.index(end, start)
    assert start < stop
    return source[start:stop]


def main():
    vm = (ROOT / "src/j2mevm.cpp").read_text(encoding="utf-8")
    host = (ROOT / "src/vita/vita_host.inc").read_text(encoding="utf-8")
    helpers = excerpt(vm, "static bool host_boundary242_active(){", "static int sched_worker_slice_ms();")
    pending = excerpt(vm, "static bool p1_pending_work(){", "template<class Schedule,class Sleep>\n")
    work = excerpt(vm, "template<class Schedule,class Sleep>\n", "static void p1_host_post_present(")
    post = excerpt(vm, "static void p1_host_post_present(", "static void release_game_keys()")
    config = excerpt(vm, "static void p1_configure(){", "static void configure_runtime_diagnostics() {")
    vita_config = excerpt(config, '#if defined(J2ME_HOST_VITA)\n    const std::string path=j2me_paths::join("profile.enable");\n', "#else\n  #ifdef J2ME_HOST_SWITCH\n")
    assert 'p1::detail::builtin("P1-M11", VMS_DIAG(g_p1_profile));' in vita_config
    assert "VMS_RS(g_host_boundary242_enabled)=p.host_boundary;" in config
    assert "VMS_EXEC(g_completed_paint241).enabled=p.completed_handoff;" in config
    # Check actual host epilogue order, not merely existence of a helper call.
    assert "sched_present_turn(true,false,false,3,present_frame)" in host
    epilogue = excerpt(host, "        host_lifecycle_poll242();\n", "    if(s.in_game)stop_game();")
    epilogue = re.sub(r"//[^\n]*", "", epilogue)
    assert epilogue.split() == ["host_lifecycle_poll242();", "}"], \
        "Vita post-present epilogue must remain lifecycle-only"

    prefix = r'''
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <iostream>
#include <vector>
#define VMS_EXEC_ACCESSOR(...)
#define VMS_EXEC(name) name
#define VMS_RS(name) name
#define VMS_PLAT(name) name
#define S0_HOOK(...)
#define P23_HOOK(...)
#include "p1_host_turn.h"
#include "p1_profile.h"
#include "completed_paint241.h"
#include "vita/frame_delivery.h"
enum class MidletState {Active, Paused, Destroyed};
static MidletState g_midlet_state=MidletState::Active;
static bool g_host_boundary242_enabled=true,g_fb_dirty=false,g_host_paused=false;
static bool g_host_frozen236=false,g_repaint=false;
static bool runnable=true,incomplete=false,ahead=false,startup_wait=false,ends=false;
static bool notify_pause=false,resume=false,last_callbacks=true;
static int callbacks=0,lifecycle_polls=0,advance_calls=0,audio_calls=0,present_calls=0;
static int64_t period=0,g_last_slice_us=0,paint_us=2000;
static std::vector<int> g_serial_calls;
static CompletedPaintBudget241 g_completed_paint241;
static VitaFrameDelivery delivery;
struct CityHostSpan { explicit CityHostSpan(const char*) {} };
static int64_t speed_period_us(){return period;}
static bool speed_group_incomplete(){return incomplete;}
static bool speed_ahead(){return ahead;}
static bool game_runnable(){return runnable;}
static int64_t idle_sleep_ms(){return 4;}
static bool farm_startup_paint_waiting243(){return startup_wait;}
static bool p7_pending_ends(){return ends;}
static void host_events(bool ordinary=true){
    ++lifecycle_polls;last_callbacks=ordinary;
    if(notify_pause){g_midlet_state=MidletState::Paused;notify_pause=false;}
    if(resume){g_midlet_state=MidletState::Active;resume=false;}
    if(ordinary && g_midlet_state==MidletState::Active)++callbacks;
}
static void audio_pump_frame(){++audio_calls;}
static void p1_present(){++present_calls;}
static void p1_host_decision(int,const p1::Turn&){}
static void p1_flush(const char*){}
// Mock only the effect of a completed paint. Production dispatch chooses whether
// this runs; production budget and delivery objects account for it.
static void advance_game_frame(){
    ++advance_calls;g_completed_paint241.begin(period==0);
    delivery.completed();g_fb_dirty=true;
    g_completed_paint241.painted(paint_us);
    g_completed_paint241.end(1,!g_serial_calls.empty(),false);
}
'''
    tests = r'''
static p1::Work work_turn(){
    return p1_host_work_turn(false,false,
        [](bool){advance_game_frame();},[](int64_t){});
}
static void reset(const char* profile){
    p1::Profile p;assert(p1::detail::builtin(profile,p));
    g_host_boundary242_enabled=p.host_boundary;
    g_completed_paint241=CompletedPaintBudget241{};
    g_completed_paint241.enabled=p.completed_handoff;
    delivery=VitaFrameDelivery{};g_fb_dirty=false;g_repaint=false;
    g_host_paused=false;g_host_frozen236=false;g_midlet_state=MidletState::Active;
    g_serial_calls.clear();runnable=true;incomplete=false;ahead=false;
    startup_wait=false;ends=false;notify_pause=false;resume=false;
    callbacks=lifecycle_polls=advance_calls=audio_calls=present_calls=0;
    period=0;g_last_slice_us=0;paint_us=2000;
}
static void complete_existing(int64_t us){
    g_completed_paint241.begin(true);delivery.completed();g_fb_dirty=true;
    g_completed_paint241.painted(us);g_completed_paint241.end(1,false,false);
}
static void test_upload_accounting(){
    using Status=VitaFrameDelivery::UploadStatus;
    static_assert(VitaFrameDelivery::upload_status(false,false)==Status::Skipped);
    static_assert(VitaFrameDelivery::upload_status(false,true)==Status::Skipped);
    static_assert(VitaFrameDelivery::upload_status(true,false)==Status::Failed);
    static_assert(VitaFrameDelivery::upload_status(true,true)==Status::Succeeded);
    VitaFrameDelivery frames;frames.completed();
    const auto initial=frames.take();
    assert(initial.completed==1 && initial.pending_id==1 && initial.pending_in==0);

    // A failed upload is attempted, but cannot consume/submit the pending draw.
    frames.submitted(true,Status::Failed);
    const auto failed=frames.take();
    assert(failed.upload_attempts==1 && failed.upload_failures==1 && failed.upload_skips==0);
    assert(failed.submitted==0 && failed.untracked_submits==0 && failed.pending_id==1);
    assert(failed.last_submitted_id==0 && failed.pending_in==1);

    frames.submitted(true,Status::Skipped);
    const auto skipped=frames.take();
    assert(skipped.upload_attempts==0 && skipped.upload_failures==0 && skipped.upload_skips==1);
    assert(skipped.submitted==0 && skipped.untracked_submits==1 && skipped.pending_id==1);
    // Even a successful heartbeat upload must not claim a pending dirty draw.
    frames.submitted(false,Status::Succeeded);
    assert(frames.pending_id==1 && frames.last_submitted_id==0);
    frames.submitted(true,Status::Succeeded);
    frames.submitted(false,Status::Skipped);
    const auto submitted=frames.take();
    assert(submitted.upload_attempts==2 && submitted.upload_failures==0 && submitted.upload_skips==1);
    assert(submitted.submitted==1 && submitted.untracked_submits==2);
    assert(submitted.pending_id==0 && submitted.last_submitted_id==1 && submitted.pending_in==1);

    // Runtime-stat take() calls must not erase the separate periodic-upload window.
    const auto uploads=frames.take_uploads();
    assert(uploads.attempted==3 && uploads.skipped==2 && uploads.failed==1);
    const auto empty=frames.take_uploads();
    assert(empty.attempted==0 && empty.skipped==0 && empty.failed==0);
    const uint64_t epoch=frames.epoch;
    frames.submitted(false,Status::Failed);frames.reset();
    assert(frames.epoch==epoch+1 && frames.pending_id==0 && frames.last_submitted_id==0);
    const auto reset_uploads=frames.take_uploads();
    assert(reset_uploads.attempted==0 && reset_uploads.skipped==0 && reset_uploads.failed==0);
}
int main(){
    test_upload_accounting();
    reset("P1-M11");assert(host_boundary242_active());
    delivery.completed();g_fb_dirty=true;g_repaint=true;g_serial_calls.push_back(1);
    assert(p1_pending_work());
    assert(work_turn()==p1::Work::Ready);
    assert(advance_calls==0 && audio_calls==1 && g_serial_calls.size()==1);
    assert(delivery.pending_id==1 && delivery.window.superseded==0);

    reset("P1-M11");complete_existing(200000);
    delivery.submitted(true,VitaFrameDelivery::UploadStatus::Succeeded);p1_host_post_present(true,false);
    assert(!host_speculation_allowed242() && advance_calls==0 && !g_fb_dirty);
    assert(present_calls==1);

    reset("P1-M11");complete_existing(2000);
    delivery.submitted(true,VitaFrameDelivery::UploadStatus::Succeeded);p1_host_post_present(true,false);
    assert(advance_calls==1 && g_fb_dirty && delivery.pending_id==2);
    g_serial_calls.push_back(1);g_repaint=true;
    assert(work_turn()==p1::Work::Ready && advance_calls==1);
    assert(delivery.pending_id==2 && delivery.window.superseded==0);
    delivery.submitted(true,VitaFrameDelivery::UploadStatus::Succeeded);
    assert(delivery.last_submitted_id==2);

    reset("P1-M01");complete_existing(2000);
    delivery.submitted(true,VitaFrameDelivery::UploadStatus::Succeeded);p1_host_post_present(true,false);
    assert(advance_calls==1 && delivery.pending_id==2);
    g_serial_calls.push_back(1);g_repaint=true;
    assert(work_turn()==p1::Work::Advance && advance_calls==2);
    assert(delivery.pending_id==3 && delivery.window.superseded==1);

    // Execute the extracted lifecycle-only helper: its mock callee still handles
    // pause/resume, while ordinary queued callbacks must remain suppressed.
    reset("P1-M11");g_serial_calls.push_back(1);notify_pause=true;
    host_lifecycle_poll242();
    assert(!last_callbacks && callbacks==0 && g_midlet_state==MidletState::Paused);
    resume=true;host_lifecycle_poll242();
    assert(!last_callbacks && callbacks==0 && g_midlet_state==MidletState::Active);
    assert(lifecycle_polls==2 && g_serial_calls.size()==1);
    g_completed_paint241.reset();assert(g_completed_paint241.enabled);

    // Preserve existing cap/group behavior: boundary protection is native-only.
    period=16667;assert(!host_boundary242_active());
    host_lifecycle_poll242();assert(last_callbacks);
    period=0;g_fb_dirty=true;incomplete=true;
    assert(!host_frame_ready242());
    assert(work_turn()==p1::Work::Advance);
    std::cout << "PASS: production Vita boundary dispatch, M11 preservation, "
                 "slow-paint handoff, M01 overwrite control, lifecycle epilogue, "
                 "three-state uploads and independent upload windows\n";
}
'''
    with tempfile.TemporaryDirectory(prefix="pijava-vita-boundary-") as tmp:
        cpp = Path(tmp) / "boundary.cpp"
        binary = Path(tmp) / "boundary"
        cpp.write_text(prefix + helpers + pending + work + post + tests, encoding="utf-8")
        compiler = shlex.split(os.environ.get("CXX", "g++"))
        # The shared production should_show predicate intentionally ignores gpu.
        subprocess.run(compiler + ["-std=c++17", "-Wall", "-Wextra", "-Werror",
                                   "-Wno-unused-parameter", "-I" + str(ROOT / "src"),
                                   str(cpp), "-o", str(binary)], check=True)
        subprocess.run([str(binary)], check=True)
    print("PASS: actual Vita M11 configuration and lifecycle-only epilogue source wiring")


if __name__ == "__main__":
    main()
