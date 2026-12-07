#ifndef J2ME_M3G_HALF_TIMING_H
#define J2ME_M3G_HALF_TIMING_H
// SPDX-License-Identifier: GPL-3.0-or-later
// Opt-in COMPLETE draw_half observation, separate from the legacy P1B phases.
// State is a new RuntimeState-owned POD tail (source/ABI extent changes); no
// heap/Java references, allocation, I/O, callbacks, roots or serialized state.
#include <cstdint>
#include <type_traits>
namespace m3g_half_timing {
constexpr uint64_t SamplePeriod=64;
// Value-initialize State{}; enabled mirrors the existing cold P1B switch. A
// separate default-OFF bit also leaves legacy header-only P1B probes unchanged.
struct State {
    bool enabled;
    uint64_t attempts,successes,declines,native_disabled;
    uint64_t sampled_attempts,sampled_successes,sampled_declines;
    uint64_t sample_success_wall_us,sample_decline_wall_us;
    uint64_t max_success_us,max_decline_us,clock_backwards;
};
static_assert(std::is_trivial<State>::value&&std::is_standard_layout<State>::value,
              "complete half-call state must remain plain POD");

// Declare FIRST in draw_half, before fused dispatch. Reverse destruction order
// closes this scope only AFTER all local scratch, probes and called functions
// have returned/freed, including a rejected fused attempt followed by old code.
// The existing P1B success counter supplies the result without changing returns,
// guards or pixel code. Both observers share the same cold enable in production;
// no VM re-entry/callback is permitted in the measured function.
// Native-disabled entries are counted separately, with no clock or sample stride.
// Native-enabled attempts sample 1,65,129,... independently of legacy phase probes.
class Invocation {
public:
    using Clock=int64_t (*)();
    Invocation(State& state,bool native_enabled,const uint64_t& successes,Clock clock) noexcept {
        if(!state.enabled)return;
        if(!native_enabled){++state.native_disabled;return;}
        state_=&state;successes_=&successes;successes_before_=successes;clock_=clock;
        sampled_=(++state.attempts&(SamplePeriod-1))==1;
        if(sampled_){++state.sampled_attempts;start_=clock_();}
    }
    Invocation(const Invocation&)=delete;
    Invocation& operator=(const Invocation&)=delete;
    ~Invocation() noexcept {
        if(!state_)return;
        uint64_t wall=0;
        if(sampled_){
            const int64_t end=clock_();
            if(end<start_)++state_->clock_backwards;
            else wall=uint64_t(end)-uint64_t(start_);
        }
        const bool success=*successes_!=successes_before_;
        if(success)++state_->successes;
        else ++state_->declines;
        if(!sampled_)return;
        if(success){
            ++state_->sampled_successes;
            state_->sample_success_wall_us+=wall;
            if(wall>state_->max_success_us)state_->max_success_us=wall;
        }else{
            ++state_->sampled_declines;
            state_->sample_decline_wall_us+=wall;
            if(wall>state_->max_decline_us)state_->max_decline_us=wall;
        }
    }
private:
    State* state_=nullptr;
    const uint64_t* successes_=nullptr;
    uint64_t successes_before_=0;
    Clock clock_=nullptr;
    bool sampled_=false;
    int64_t start_=0;
};
} // namespace m3g_half_timing
#endif
