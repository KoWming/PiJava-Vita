#pragma once
#include <algorithm>
#include <cstdint>
#include <string>

// Calling-thread wall observations only. GPU work and native PCM output may
// overlap these intervals; no field is a CPU-utilization measurement.
namespace vita_pipeline {
using Clock = int64_t (*)();
inline uint64_t elapsed(int64_t before, int64_t after) {
    return before>=0 && after>=before ? uint64_t(after)-uint64_t(before) : 0;
}
struct UploadTiming { uint64_t wait_us=0, copy_us=0; };
struct Sample {
    uint64_t filter_us=0, game_upload_us=0, game_wait_us=0, game_copy_us=0;
    uint64_t chrome_us=0, ui_upload_us=0, ui_wait_us=0, ui_copy_us=0;
    uint64_t total_us=0;
    bool fast=false, reference=false, declined=false;
};
struct Window {
    uint64_t calls=0, fast_frames=0, reference_frames=0, declined_frames=0;
    uint64_t filter_us=0, game_upload_us=0, game_wait_us=0, game_copy_us=0;
    uint64_t chrome_us=0, ui_upload_us=0, ui_wait_us=0, ui_copy_us=0;
    uint64_t total_us=0, max_us=0, filter_max_us=0;
    void add(const Sample& s) {
        ++calls; fast_frames+=s.fast; reference_frames+=s.reference; declined_frames+=s.declined;
        filter_us+=s.filter_us; game_upload_us+=s.game_upload_us;
        game_wait_us+=s.game_wait_us; game_copy_us+=s.game_copy_us;
        chrome_us+=s.chrome_us; ui_upload_us+=s.ui_upload_us;
        ui_wait_us+=s.ui_wait_us; ui_copy_us+=s.ui_copy_us;
        total_us+=s.total_us; max_us=std::max(max_us,s.total_us);
        filter_max_us=std::max(filter_max_us,s.filter_us);
    }
    Window take() { const Window result=*this; *this=Window{}; return result; }
    std::string line() const {
        return "VITAPIPE schema=1 calls="+std::to_string(calls)+
            " fast_frames="+std::to_string(fast_frames)+" reference_frames="+std::to_string(reference_frames)+
            " declined_frames="+std::to_string(declined_frames)+" filter_us="+std::to_string(filter_us)+
            " filter_max_us="+std::to_string(filter_max_us)+" game_upload_us="+std::to_string(game_upload_us)+
            " game_wait_us="+std::to_string(game_wait_us)+" game_copy_us="+std::to_string(game_copy_us)+
            " chrome_us="+std::to_string(chrome_us)+" ui_upload_us="+std::to_string(ui_upload_us)+
            " ui_wait_us="+std::to_string(ui_wait_us)+" ui_copy_us="+std::to_string(ui_copy_us)+
            " total_us="+std::to_string(total_us)+" max_us="+std::to_string(max_us)+
            " scope=window_wall independent_windows=1 wait_and_copy_in_upload=1 not_CPU_time=1";
    }
};
}
