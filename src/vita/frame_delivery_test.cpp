#include <algorithm>
#include <cassert>
#include <cstdint>
#include <iostream>
#include "frame_delivery.h"
#include "perf_identity.h"
#include "../p1_host_turn.h"
#define VMS_EXEC_ACCESSOR(name, type)
#include "../completed_paint241.h"
#undef VMS_EXEC_ACCESSOR
#include "../presentation_pixels.h"

int main() {
    vita_perf::LaunchIdentity identity;
    identity.session_id=17;identity.launch_id=3;identity.game_sha256=std::string(64,'a');
    identity.logical_width=240;identity.logical_height=320;identity.speed_fps=60;identity.filter_id=2;
    identity.build_fingerprint=std::string(64,'b');
    assert(VitaFrameDelivery::upload_status(false,false)==VitaFrameDelivery::UploadStatus::Skipped);
    assert(VitaFrameDelivery::upload_status(true,true)==VitaFrameDelivery::UploadStatus::Succeeded);
    assert(VitaFrameDelivery::upload_status(true,false)==VitaFrameDelivery::UploadStatus::Failed);
    const std::string identity_record=vita_perf::launch_line(identity,"cold_start",1234);
    assert(identity_record.find("session_id=17 launch_id=3 mono_us=1234 stage=cold_start")!=std::string::npos);
    assert(identity_record.find("game_sha256="+std::string(64,'a'))!=std::string::npos);
    assert(identity_record.find("logical_width=240 logical_height=320 speed_fps=60 filter_id=2")!=std::string::npos);
    assert(identity_record.find("build_fingerprint_kind=source_inputs build_fingerprint="+std::string(64,'b'))!=std::string::npos);
    assert(vita_perf::stage_line(17,3,"pause",2345).find("mono_us=2345 stage=pause")!=std::string::npos);
    VitaFrameDelivery delivery;
    CompletedPaintBudget241 budget;
    budget.begin(true);
    delivery.completed();
    budget.painted(200000);
    assert(budget.exhausted());
    budget.end(1,false,false);
    // A slow paint suppresses post-present speculation.
    assert(!p1::speculate(true,false,true,false,
        budget.completed_us<CompletedPaintBudget241::BudgetUs));
    delivery.submitted(true,VitaFrameDelivery::UploadStatus::Succeeded);
    auto w=delivery.take();
    assert(w.completed==1 && w.submitted==1 && w.superseded==0);
    assert(w.upload_attempts==1 && w.upload_skips==0 && w.upload_failures==0);
    auto uploads=delivery.take_uploads();
    assert(uploads.attempted==1 && uploads.skipped==0 && uploads.failed==0);
    assert(w.last_draw_id==1 && w.last_submitted_id==1 && w.pending_id==0);
    // A cheap turn can speculate; the following work turn must present Ready
    // even if runnable Java/serial work is also pending.
    budget.begin(true);
    budget.painted(2000);
    budget.end(1,false,false);
    assert(p1::speculate(true,false,true,false,
        budget.completed_us<CompletedPaintBudget241::BudgetUs));
    delivery.completed();
    p1::Turn turn;
    turn.dirty=true; turn.runnable=true; turn.pending=true;
    turn.boundary_ready=true;
    assert(p1::decide(turn)==p1::Work::Ready);
    assert(p1::should_show(true,false,false,true,3,false,false));
    delivery.submitted(true,VitaFrameDelivery::UploadStatus::Succeeded);
    w=delivery.take();
    assert(w.submitted==1 && w.superseded==0 && w.pending_id==0);
    assert(w.upload_attempts==1 && w.upload_skips==0 && w.upload_failures==0);
    uploads=delivery.take_uploads();
    assert(uploads.attempted==1 && uploads.skipped==0 && uploads.failed==0);
    // The diagnostic detects old behaviour without claiming same-content draws.
    delivery.completed();
    delivery.completed();
    delivery.submitted(true,VitaFrameDelivery::UploadStatus::Succeeded);
    delivery.submitted(false,VitaFrameDelivery::UploadStatus::Skipped);
    w=delivery.take();
    assert(w.completed==2 && w.superseded==1 && w.submitted==1 && w.untracked_submits==1);
    assert(w.upload_attempts==1 && w.upload_skips==1 && w.upload_failures==0);
    assert(w.last_draw_id==4 && w.last_submitted_id==4);
    uploads=delivery.take_uploads();
    assert(uploads.attempted==1 && uploads.skipped==1 && uploads.failed==0);
    // A window drain retains an unpublished draw; lifecycle reset clears it.
    delivery.completed();
    assert(delivery.take().pending_id==5);
    delivery.submitted(true,VitaFrameDelivery::upload_status(true,false));
    w=delivery.take();
    assert(w.upload_attempts==1 && w.upload_skips==0 && w.upload_failures==1);
    assert(w.submitted==0 && w.pending_in==5 && w.pending_id==5);
    uploads=delivery.take_uploads();
    assert(uploads.attempted==1 && uploads.skipped==0 && uploads.failed==1);
    delivery.submitted(true,VitaFrameDelivery::UploadStatus::Succeeded);
    w=delivery.take();
    assert(w.last_submitted_id==5 && w.pending_in==5 && w.pending_id==0);
    assert(w.pending_in!=0 && w.completed==0 && w.submitted==1);
    uploads=delivery.take_uploads();
    assert(uploads.attempted==1 && uploads.skipped==0 && uploads.failed==0);
    // Negative control: a heartbeat that intentionally skips texture upload
    // must not be counted as an attempted failure or consume the pending draw.
    delivery.completed();
    delivery.submitted(true,VitaFrameDelivery::upload_status(false,false));
    w=delivery.take();
    assert(w.upload_attempts==0 && w.upload_skips==1 && w.upload_failures==0);
    assert(w.submitted==0 && w.pending_in==0 && w.pending_id==6);
    uploads=delivery.take_uploads();
    assert(uploads.attempted==0 && uploads.skipped==1 && uploads.failed==0);
    const auto epoch=w.epoch;
    delivery.reset();
    assert(delivery.take().epoch==epoch+1);
    assert(delivery.take().last_draw_id==0);
    // Caps/grouped rendering retains incomplete groups.
    assert(p1::decide(p1::Turn{false,true,false,true,false,false,true,0,0})==p1::Work::Advance);
    assert(!p1::should_show(true,false,false,true,3,false,true));
    assert(!p1::speculate(true,true,true,false,true));
    PresentStats timings;
    timings.add(100,0,20,30,50);
    assert(timings.count==1 && timings.total_us==timings.prepare_us+timings.submit_us+timings.gpu_wait_us);
    std::cout << "Vita frame delivery/budget/decision tests passed\n";
}
