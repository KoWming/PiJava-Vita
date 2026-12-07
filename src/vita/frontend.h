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
class Keys {
    std::vector<int> held_;
public:
    template<class Emit> void update(std::vector<int> wanted,Emit emit) {
        wanted.erase(std::remove(wanted.begin(),wanted.end(),0),wanted.end());
        std::sort(wanted.begin(),wanted.end());wanted.erase(std::unique(wanted.begin(),wanted.end()),wanted.end());
        for(int code:held_)if(!std::binary_search(wanted.begin(),wanted.end(),code))emit(code,true);
        for(int code:wanted)if(!std::binary_search(held_.begin(),held_.end(),code))emit(code,false);
        held_.swap(wanted);
    }
    template<class Emit> void clear(Emit emit){update({},emit);}
    void forget(){held_.clear();}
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
