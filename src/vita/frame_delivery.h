#pragma once
#include <cstdint>

// Host-only diagnostics. Draws mean completed Canvas/flushGraphics RGB draws;
// "presented" means passed to the Vita upload/submission path, not a GPU fence.
struct VitaFrameDelivery {
    enum class UploadStatus : uint8_t { Skipped, Succeeded, Failed };
    struct Window {
        uint64_t completed=0, submitted=0, superseded=0, untracked_submits=0;
        uint64_t upload_attempts=0, upload_skips=0, upload_failures=0;
        uint64_t epoch=0, last_draw_id=0, last_submitted_id=0, pending_in=0, pending_id=0;
    };
    struct UploadWindow { uint64_t attempted=0, skipped=0, failed=0; };
    uint64_t epoch=1, next_id=0, pending_id=0, last_submitted_id=0, pending_in=0;
    Window window;
    UploadWindow upload_window;
    static constexpr UploadStatus upload_status(bool attempted,bool uploaded) {
        return !attempted?UploadStatus::Skipped:(uploaded?UploadStatus::Succeeded:UploadStatus::Failed);
    }
    void completed() {
        if(pending_id)++window.superseded;
        pending_id=++next_id;
        ++window.completed;
    }
    void submitted(bool dirty, UploadStatus upload) {
        if(upload==UploadStatus::Skipped) {
            ++window.upload_skips;
            ++upload_window.skipped;
        } else {
            ++window.upload_attempts;
            ++upload_window.attempted;
            if(upload==UploadStatus::Failed) {
                ++window.upload_failures;
                ++upload_window.failed;
                return;
            }
        }
        if(upload==UploadStatus::Succeeded && dirty && pending_id) {
            last_submitted_id=pending_id;
            pending_id=0;
            ++window.submitted;
        } else ++window.untracked_submits; // menu, heartbeat, skipped upload, or lifecycle-reset draw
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
    UploadWindow take_uploads() { UploadWindow out=upload_window;upload_window={};return out; }
    void reset() {const uint64_t next_epoch=epoch+1;*this={};epoch=next_epoch;}
};
