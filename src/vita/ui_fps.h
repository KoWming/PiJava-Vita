#ifndef J2ME_VITA_UI_FPS_H
#define J2ME_VITA_UI_FPS_H
#include "../host_font.h"
#include "../host_menu.h"
#include <array>
#include <cstring>

namespace vita_ui_fps {
constexpr int Width=1280,Height=720,Rows=64;
struct Rect { int x=0,y=0,w=0,h=0; };
inline bool valid(const Rect& r,int height=Rows) {
    return r.x>=0&&r.y>=0&&r.w>0&&r.h>0&&int64_t(r.x)+r.w<=Width&&int64_t(r.y)+r.h<=height;
}
inline Rect unite(const Rect& a,const Rect& b) {
    if(a.w<=0||a.h<=0)return b;
    if(b.w<=0||b.h<=0)return a;
    const int x=std::min(a.x,b.x),y=std::min(a.y,b.y);
    return {x,y,int(std::max(int64_t(a.x)+a.w,int64_t(b.x)+b.w)-x),
                int(std::max(int64_t(a.y)+a.h,int64_t(b.y)+b.h)-y)};
}
inline bool supported(const std::string& value) {
    if(value=="--")return true;
    if(value.empty()||value.size()>20)return false;
    for(char c:value)if(c<'0'||c>'9')return false;
    return true;
}
// Same metrics and placement as the reference host render; no fixed "88" crop.
struct Layout {
    host_font::Font::Measure prefix,tens,slot,num;
    host_menu::FpsPlace place;
    Layout(host_font::Font& font,const std::string& value) {
        prefix=font.measure("FPS ",host_menu::fps_font);tens=font.measure("8",host_menu::fps_font);
        slot=font.measure("FPS 88",host_menu::fps_font);num=font.measure(value,host_menu::fps_font);
        place=host_menu::place_fps(value,num.ok?num.x:0,prefix.ok?prefix.advance:0,tens.ok?tens.advance:0,
            slot.ok?slot.w:0,slot.ok?slot.h:0,slot.ok?slot.x:0,slot.ok?slot.y:0);
    }
    void render(uint32_t* frame,size_t pitch,int bezel,const std::string& value,const host_menu::Text& text) const {
        host_menu::render_fps(frame,pitch,bezel,value,text,num.ok?num.x:0,prefix.ok?prefix.advance:0,
            tens.ok?tens.advance:0,slot.ok?slot.w:0,slot.ok?slot.h:0,slot.ok?slot.x:0,slot.ok?slot.y:0);
    }
    bool bounds(host_font::Font& font,const std::string& value,Rect& result) const {
        if(!supported(value)||!prefix.ok||!tens.ok||!slot.ok||!num.ok)return false;
        const auto& p=place;
        // Reject unusual placements before clipping; the reference still handles them.
        if(p.x<0||p.y<0||p.w<=0||p.h<=0||int64_t(p.x)+p.w>Width||int64_t(p.y)+p.h>Rows)return false;
        const auto a=font.draw_bounds(p.prefix_x,p.text_y,"FPS ",host_menu::fps_font,p.max_width);
        const auto b=font.draw_bounds(p.number_x,p.text_y,value,host_menu::fps_font,p.max_width);
        if(!a.ok||!b.ok)return false;
        result=unite(unite({p.x,p.y,p.w,p.h},{a.x,a.y,a.w,a.h}),{b.x,b.y,b.w,b.h});
        return valid(result);
    }
};

// Put this object in static State, never in a 320 KiB automatic local. No heap
// underlay, no allocation-failure path, exactly 327680 extra pixel bytes.
class Cache {
public:
    static constexpr size_t PixelBytes=size_t(Width)*Rows*sizeof(uint32_t);
    void invalidate(){base_valid_=committed_=false;}
    void capture(const std::vector<uint32_t>& base) {
        invalidate();if(base.size()!=size_t(Width)*Height)return;
        std::memcpy(base_.data(),base.data(),PixelBytes);base_valid_=true;
    }
    bool prepare(std::vector<uint32_t>& chrome,host_font::Font& font,int bezel,const std::string& value,
                 uint64_t texture_generation,const host_menu::Text& text,Rect& damage) const {
        if(!base_valid_||!committed_||!texture_generation||texture_generation!=texture_generation_||
           font.generation()!=font_generation_||bezel!=bezel_||chrome.size()!=size_t(Width)*Height||!supported(value))return false;
        Layout layout(font,value);Rect next;
        if(!layout.bounds(font,value,next))return false;
        damage=unite(old_,next);if(!valid(damage))return false;
        for(int y=damage.y;y<damage.y+damage.h;++y)
            std::memcpy(chrome.data()+size_t(y)*Width+damage.x,base_.data()+size_t(y)*Width+damage.x,size_t(damage.w)*4);
        layout.render(chrome.data(),Width,bezel,value,text);return true;
    }
    // Called only after successful full or partial upload. Pending text changes
    // never replace the footprint of the pixels actually stored on the GPU.
    void commit(host_font::Font& font,int bezel,const std::string& value,uint64_t texture_generation) {
        committed_=false;if(!base_valid_||!texture_generation||!supported(value))return;
        Layout layout(font,value);if(!layout.bounds(font,value,old_))return;
        font_generation_=font.generation();texture_generation_=texture_generation;bezel_=bezel;committed_=true;
    }
private:
    std::array<uint32_t,size_t(Width)*Rows> base_{};
    Rect old_{};
    size_t font_generation_=0;
    uint64_t texture_generation_=0;
    int bezel_=0;
    bool base_valid_=false,committed_=false;
};
static_assert(Cache::PixelBytes==327680,"bounded pre-FPS underlay");
// Optional process-cumulative scalar observer. No clocks, pixel scans or reset
// on report windows/SaveRestore. Saturation keeps arbitrarily long sessions bounded.
struct Observer {
    uint64_t fps_only_eligible=0,full_uploads=0,partial_uploads=0,cache_bounds_declines=0,gpu_declines=0;
    uint64_t partial_pixels=0,partial_bytes=0,partial_rows=0,partial_max_pixels=0,partial_max_bytes=0;
    static void add(uint64_t& total,uint64_t amount=1) {
        total=amount>UINT64_MAX-total?UINT64_MAX:total+amount;
    }
    void attempt(bool eligible,bool cache_declined) {
        if(eligible)add(fps_only_eligible);
        if(cache_declined)add(cache_bounds_declines);
    }
    void uploaded(bool partial,const Rect& damage) {
        if(!partial){add(full_uploads);return;}
        add(partial_uploads);
        const uint64_t pixels=uint64_t(damage.w)*uint64_t(damage.h),bytes=pixels*4;
        add(partial_pixels,pixels);add(partial_bytes,bytes);add(partial_rows,uint64_t(damage.h));
        partial_max_pixels=std::max(partial_max_pixels,pixels);partial_max_bytes=std::max(partial_max_bytes,bytes);
    }
    std::string line() const {
        return "VITAUIFPSOBS schema=1 fps_only_eligible="+std::to_string(fps_only_eligible)+
            " full_uploads="+std::to_string(full_uploads)+" partial_uploads="+std::to_string(partial_uploads)+
            " cache_bounds_declines="+std::to_string(cache_bounds_declines)+" gpu_declines="+std::to_string(gpu_declines)+
            " partial_pixels="+std::to_string(partial_pixels)+" partial_bytes="+std::to_string(partial_bytes)+
            " partial_rows="+std::to_string(partial_rows)+" partial_max_pixels="+std::to_string(partial_max_pixels)+
            " partial_max_bytes="+std::to_string(partial_max_bytes)+
            " scope=process_cumulative uploads=successful_only not_GPU_time=1 not_whole_FPS_gain=1";
    }
};
static_assert(sizeof(Observer)==10*sizeof(uint64_t),"bounded scalar-only observer");
} // namespace vita_ui_fps
#endif
