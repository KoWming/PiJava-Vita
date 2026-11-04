#pragma once
#include <cstdint>

// Host-only diagnostics. Draws mean completed Canvas/flushGraphics RGB draws;
// "presented" means passed to the Vita upload/submission path, not a GPU fence.
struct VitaFrameDelivery {
    struct Window {
        uint64_t completed=0, submitted=0, superseded=0, untracked_submits=0, upload_failures=0;
        uint64_t epoch=0, last_draw_id=0, last_submitted_id=0, pending_in=0, pending_id=0;
    };
    uint64_t epoch=1, next_id=0, pending_id=0, last_submitted_id=0, pending_in=0;
    Window window;
    void completed() {
        if(pending_id)++window.superseded;
        pending_id=++next_id;
        ++window.completed;
    }
    void submitted(bool dirty, bool uploaded=true) {
        if(!uploaded) {++window.upload_failures;return;}
        if(dirty && pending_id) {
            last_submitted_id=pending_id;
            pending_id=0;
            ++window.submitted;
        } else ++window.untracked_submits; // menu, heartbeat, or lifecycle-reset draw
    }
    Window take() {
        Window out=window;
        out.epoch=epoch;
        out.pending_in=pending_in;
        out.last_draw_id=next_id;
        out.last_submitted_id=last_submitted_id;
        out.pending_id=pending_id;
        window={};
        pending_in=pending_id;
        return out;
    }
    void reset() {const uint64_t next_epoch=epoch+1;*this={};epoch=next_epoch;}
};
