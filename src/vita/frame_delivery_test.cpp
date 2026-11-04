#include <algorithm>
#include <cassert>
#include <cstdint>
#include <iostream>
#include "frame_delivery.h"
#include "../p1_host_turn.h"
#define VMS_EXEC_ACCESSOR(name, type)
#include "../completed_paint241.h"
#undef VMS_EXEC_ACCESSOR
#include "../presentation_pixels.h"

int main() {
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
    delivery.submitted(true);
    auto w=delivery.take();
    assert(w.completed==1 && w.submitted==1 && w.superseded==0);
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
    delivery.submitted(true);
    w=delivery.take();
    assert(w.submitted==1 && w.superseded==0 && w.pending_id==0);
    // The diagnostic detects old behaviour without claiming same-content draws.
    delivery.completed();
    delivery.completed();
    delivery.submitted(true);
    delivery.submitted(false);
    w=delivery.take();
    assert(w.completed==2 && w.superseded==1 && w.submitted==1 && w.untracked_submits==1);
    assert(w.last_draw_id==4 && w.last_submitted_id==4);
    // A window drain retains an unpublished draw; lifecycle reset clears it.
    delivery.completed();
    assert(delivery.take().pending_id==5);
    delivery.submitted(true,false);
    w=delivery.take();
    assert(w.upload_failures==1 && w.submitted==0 && w.pending_in==5 && w.pending_id==5);
    delivery.submitted(true);
    w=delivery.take();
    assert(w.last_submitted_id==5 && w.pending_in==5 && w.pending_id==0);
    assert(w.pending_in!=0 && w.completed==0 && w.submitted==1);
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
