#pragma once
// Hardware-independent Vita geometry/input policy, shared by SDK host and tests.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace vita_frontend {
struct Rect {
    float x=0, y=0, w=0, h=0;
    bool contains(int px,int py) const {return px>=x && py>=y && px<x+w && py<y+h;}
};
inline Rect viewport(int w,int h,bool keypad,bool integer_scale=false) {
    if(w<=0||h<=0||w>640||h>640)return {};
    const float available=keypad?680.f:960.f;
    float scale=std::min(available/w,544.f/h);
    if(integer_scale&&scale>=1.f)scale=std::floor(scale);
    return {(available-w*scale)/2,(544-h*scale)/2,w*scale,h*scale};
}
inline bool to_game(const Rect& r,int w,int h,int x,int y,int& gx,int& gy) {
    if(w<=0||h<=0||r.w<=0||r.h<=0||!r.contains(x,y))return false;
    gx=std::min(w-1,int((x-r.x)*w/r.w)); gy=std::min(h-1,int((y-r.y)*h/r.h));return true;
}
// Front panel reports 1920x1088 coordinates on Vita; allow panel calibration.
inline int panel_axis(int value,int min,int max,int screen) {
    if(max<=min||screen<=0)return 0;
    return std::max(0,std::min(screen-1,int(int64_t(value-min)*screen/(int64_t(max)-min+1))));
}
struct Key {Rect rect; int code; const char* label;};
inline const std::vector<Key>& keypad() {
    static const std::vector<Key> keys={
        {{704,108,112,48},-6,"Soft L"},{{824,108,112,48},-7,"Soft R"},
        {{704,172,72,64},49,"1"},{{784,172,72,64},50,"2"},{{864,172,72,64},51,"3"},
        {{704,244,72,64},52,"4"},{{784,244,72,64},53,"5"},{{864,244,72,64},54,"6"},
        {{704,316,72,64},55,"7"},{{784,316,72,64},56,"8"},{{864,316,72,64},57,"9"},
        {{704,388,72,64},42,"*"},{{784,388,72,64},48,"0"},{{864,388,72,64},35,"#"}};
    return keys;
}
inline int keypad_hit(int x,int y) {for(const auto& k:keypad())if(k.rect.contains(x,y))return k.code;return 0;}
// Multiple physical sources may map to one Java key: release only on last source.
// Worker-polled Canvas/FullCanvas games (e.g. 15 FPS Thread.sleep(60) RPGs) clear
// keyDown on keyReleased, so poll_latched holds sub-tick taps across worker wakeups.
class Keys {
    struct LatchedKey {
        int code=0;
        int64_t press_us=0;
        unsigned frame_turns=0;
    };
    std::vector<int> held_;
    std::vector<int> prev_physical_;
    std::vector<LatchedKey> latched_;
    uint64_t last_guest_frames_=0;
    bool has_guest_frames_=false;
    static void normalize(std::vector<int>& codes) {
        codes.erase(std::remove(codes.begin(),codes.end(),0),codes.end());
        std::sort(codes.begin(),codes.end());codes.erase(std::unique(codes.begin(),codes.end()),codes.end());
    }
public:
    static constexpr int64_t kTapHoldMaxUs=90000;
    static constexpr unsigned kTapHoldFrameTurns=2;
    template<class Emit> void update(std::vector<int> wanted,Emit emit) {
        normalize(wanted);
        for(int code:held_)if(!std::binary_search(wanted.begin(),wanted.end(),code))emit(code,true);
        for(int code:wanted)if(!std::binary_search(held_.begin(),held_.end(),code))emit(code,false);
        held_.swap(wanted);
    }
    template<class Deliver> void poll_latched(std::vector<int> physical,bool enable_latch,int64_t now_us,
                                              uint64_t guest_frames,Deliver&& deliver) {
        normalize(physical);
        if(!enable_latch) {
            latched_.clear();prev_physical_=physical;has_guest_frames_=false;
            deliver(std::move(physical));return;
        }
        const bool frame_advanced=has_guest_frames_&&guest_frames!=last_guest_frames_;
        last_guest_frames_=guest_frames;has_guest_frames_=true;
        if(frame_advanced)for(auto& entry:latched_)++entry.frame_turns;
        bool any_new_press=false,repress_latched_held=false;
        for(int code:physical) {
            if(!std::binary_search(prev_physical_.begin(),prev_physical_.end(),code)) {
                any_new_press=true;
                if(std::binary_search(held_.begin(),held_.end(),code))repress_latched_held=true;
            }
        }
        if(repress_latched_held) {
            std::vector<int> still_physical;
            for(int code:prev_physical_)
                if(std::binary_search(physical.begin(),physical.end(),code))still_physical.push_back(code);
            latched_.erase(std::remove_if(latched_.begin(),latched_.end(),[&](const LatchedKey& e){
                return !std::binary_search(still_physical.begin(),still_physical.end(),e.code);
            }),latched_.end());
            deliver(std::move(still_physical));
        }
        if(any_new_press) {
            latched_.erase(std::remove_if(latched_.begin(),latched_.end(),[&](const LatchedKey& e){
                return !std::binary_search(physical.begin(),physical.end(),e.code);
            }),latched_.end());
        }
        for(int code:physical) {
            auto it=std::find_if(latched_.begin(),latched_.end(),[code](const LatchedKey& e){return e.code==code;});
            if(it==latched_.end())latched_.push_back({code,now_us,0});
            else if(!std::binary_search(prev_physical_.begin(),prev_physical_.end(),code)){it->press_us=now_us;it->frame_turns=0;}
        }
        latched_.erase(std::remove_if(latched_.begin(),latched_.end(),[&](const LatchedKey& e){
            if(std::binary_search(physical.begin(),physical.end(),e.code))return false;
            const int64_t elapsed=now_us>=e.press_us?(now_us-e.press_us):kTapHoldMaxUs;
            return elapsed>=kTapHoldMaxUs||e.frame_turns>=kTapHoldFrameTurns;
        }),latched_.end());
        prev_physical_=physical;
        std::vector<int> effective=std::move(physical);
        for(const auto& e:latched_)effective.push_back(e.code);
        normalize(effective);
        deliver(std::move(effective));
    }
    template<class Emit> void clear(Emit emit){
        latched_.clear();prev_physical_.clear();has_guest_frames_=false;update({},emit);
    }
    void forget(){held_.clear();latched_.clear();prev_physical_.clear();has_guest_frames_=false;}
};
struct Repeat {
    uint32_t held=0;int64_t due=0;
    uint32_t poll(uint32_t now,uint32_t directional,int64_t ms) {
        uint32_t pressed=now&~held;
        if(now!=held)due=ms+360;
        else if((now&directional)&&ms>=due){pressed|=now&directional;due=ms+90;}
        held=now;return pressed;
    }
};
struct Settings {bool keypad=false, nearest=true, integer_scale=false, numeric_dpad=false, show_fps=true;int speed=0;};
} // namespace vita_frontend
