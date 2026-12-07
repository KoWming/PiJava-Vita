#ifndef J2ME_M3G_P1B_STATS_H
#define J2ME_M3G_P1B_STATS_H
// SPDX-License-Identifier: GPL-3.0-or-later
// Opt-in observation only. No heap references, allocation, logging or VM calls.
// Counters are process-cumulative host diagnostics, never serialized Java state.
#include <cstdint>
namespace m3g_p1b {
constexpr uint64_t SamplePeriod=64;
enum class Kind { Row, Half };
struct KindStats {
    uint64_t attempts=0,successes=0,declines[4]={},bypasses=0;
    uint64_t sampled_attempts=0,sampled_successes=0,sampled_declines=0;
    // Sampled phase sums include successes AND declines; commit is success-only.
    uint64_t sample_prepare_us=0,sample_scratch_us=0,sample_raster_us=0,sample_commit_us=0;
    uint64_t sample_success_wall_us=0,sample_decline_wall_us=0;
    uint64_t max_success_us=0,max_decline_us=0,clock_backwards=0;
    // All admitted calls, not sampled estimates. Span pixels are encountered
    // geometric row widths (a declined row can be only partially executed).
    uint64_t scratch_slots=0,actual_span_pixels=0,commit_scan_slots=0;
};
struct Stats { bool enabled=false; KindStats row{},half{}; };

// Clock must be a monotonic wall-microsecond reader. Regressions clamp to the
// preceding high-water mark and are counted, never cast to huge unsigned time.
// Independent per-kind attempt strides sample 1,65,129,... . Native-disabled
// calls are bypasses, not attempts; disabled observation does not read a clock.
class Invocation {
public:
    using Clock=int64_t (*)();
    Invocation(Stats& stats,Kind kind,bool native_enabled,Clock clock) : clock_(clock) {
        if(!stats.enabled)return;
        KindStats& value=kind==Kind::Row?stats.row:stats.half;
        if(!native_enabled){++value.bypasses;return;}
        stats_=&value;
        sampled_=(++value.attempts&(SamplePeriod-1))==1;
        if(sampled_){++value.sampled_attempts;last_=clock_();}
    }
    void prepared(uint64_t slots) {
        if(!stats_)return;
        stats_->scratch_slots+=slots;
        advance(Scratch);
    }
    void scratch_ready(){advance(Raster);}
    void span(uint64_t pixels){if(stats_)stats_->actual_span_pixels+=pixels;}
    void raster_done(uint64_t scan_slots) {
        if(!stats_)return;
        stats_->commit_scan_slots+=scan_slots;
        advance(Commit);
    }
    void committed(){advance(Done);}
    void success(){finish(true,0);}
    void decline(int reason){finish(false,reason);}
private:
    enum Phase { Prepare, Scratch, Raster, Commit, Done };
    KindStats* stats_=nullptr;
    Clock clock_;
    bool sampled_=false,finished_=false;
    Phase phase_=Prepare;
    int64_t last_=0;
    uint64_t phases_[4]={};
    void advance(Phase next) {
        if(!stats_||finished_||phase_==Done)return;
        if(sampled_){
            const int64_t now=clock_();
            if(now<last_)++stats_->clock_backwards;
            else {phases_[phase_]+=uint64_t(now)-uint64_t(last_);last_=now;}
        }
        phase_=next;
    }
    void finish(bool success,int reason) {
        if(!stats_||finished_)return;
        advance(Done);
        finished_=true;
        if(success)++stats_->successes;
        else ++stats_->declines[reason>=0&&reason<4?reason:0];
        if(!sampled_)return;
        stats_->sample_prepare_us+=phases_[Prepare];
        stats_->sample_scratch_us+=phases_[Scratch];
        stats_->sample_raster_us+=phases_[Raster];
        const uint64_t wall=phases_[Prepare]+phases_[Scratch]+phases_[Raster]+phases_[Commit];
        if(success){
            ++stats_->sampled_successes;
            stats_->sample_commit_us+=phases_[Commit];
            stats_->sample_success_wall_us+=wall;
            if(wall>stats_->max_success_us)stats_->max_success_us=wall;
        }else{
            ++stats_->sampled_declines;
            stats_->sample_decline_wall_us+=wall;
            if(wall>stats_->max_decline_us)stats_->max_decline_us=wall;
        }
    }
};
} // namespace m3g_p1b
#endif
