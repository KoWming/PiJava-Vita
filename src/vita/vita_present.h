#ifndef J2ME_VITA_PRESENT_H
#define J2ME_VITA_PRESENT_H
#include "host_platform.h"
#include "frontend.h"
#include "present_pipeline.h"
#include "../m3g_buffer_ops.h"
#include <vita2d.h>
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <vector>
#include <limits>

namespace j2me_present_vita {
class Presenter {
public:
    static constexpr int ScreenW=960, ScreenH=544, MaxSide=640, MaxRingSlots=3;
    Presenter()=default;
    Presenter(const Presenter&)=delete;
    Presenter& operator=(const Presenter&)=delete;
    ~Presenter(){shutdown();}
    bool init() { return init_ring(1); }
    // Opt-in multi-slot GXM game texture ring (default init() keeps 1 slot for
    // deterministic fence-before-write contract tests). With 3 slots on Vita's
    // double-buffered swapchain, steady-state uploads skip vita2d_wait_rendering_done().
    bool init_ring(int requested_slots) {
        const int target=requested_slots<1?1:(requested_slots>MaxRingSlots?MaxRingSlots:requested_slots);
        if(slot_count_>0)return true;
        for(int i=0;i<target;++i) {
            vita2d_texture* tex=vita2d_create_empty_texture_format(MaxSide,MaxSide,SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR);
            if(!tex){shutdown();return false;}
            void* p=vita2d_texture_get_datap(tex);
            if(!p){textures_[slot_count_++]=tex;shutdown();return false;}
            std::memset(p,0,size_t(vita2d_texture_get_stride(tex))*MaxSide);
            textures_[slot_count_++]=tex;
            slot_drawn_seq_[i]=0;
        }
        write_slot_=0;draw_slot_=0;present_seq_=0;
        filtering(true);return true;
    }
    void on_swap_buffers() { ++present_seq_; }
    int ring_slots() const { return slot_count_; }
    void filtering(bool nearest) {
        const auto f=nearest?SCE_GXM_TEXTURE_FILTER_POINT:SCE_GXM_TEXTURE_FILTER_LINEAR;
        for(int i=0;i<slot_count_;++i)if(textures_[i])vita2d_texture_set_filters(textures_[i],f,f);
    }
    bool upload(const std::vector<uint8_t>& rgb,int w,int h,vita_pipeline::UploadTiming* timing=nullptr,vita_pipeline::Clock clock=nullptr) {
        if(timing)*timing={};
        if(slot_count_<=0||w<=0||h<=0||w>MaxSide||h>MaxSide||rgb.size()!=size_t(w)*h*3)return false;
        const int next=slot_count_>1?(write_slot_+1)%slot_count_:0;
        vita2d_texture* tex=textures_[next];
        if(!tex)return false;
        auto* dst=static_cast<uint8_t*>(vita2d_texture_get_datap(tex));
        if(!dst)return false;
        const unsigned stride=vita2d_texture_get_stride(tex);
        if(stride<size_t(w+(w<MaxSide))*4)return false;
        // Fence only if GXM may still sample this ring slot (always true for 1 slot).
        const bool need_fence=slot_count_<=1||(slot_drawn_seq_[next]!=0&&present_seq_<slot_drawn_seq_[next]+2u);
        const int64_t wait_start=timing&&clock?clock():0;
        if(need_fence)vita2d_wait_rendering_done();
        const int64_t copy_start=timing&&clock?clock():0;
        const bool pad_x=w<MaxSide;
        for(int y=0;y<h;++y) {
            uint8_t* row_bytes=dst+size_t(y)*stride;
            const uint8_t* src=rgb.data()+size_t(y)*w*3;
            m3g_buffer::rgb_to_abgr(row_bytes,src,size_t(w));
            // Write edge texel from cached source RAM (never read back uncached CDRAM).
            if(pad_x) {
                const uint8_t* last=src+size_t(w-1)*3;
                reinterpret_cast<uint32_t*>(row_bytes)[w]=0xff000000u|uint32_t(last[0])|(uint32_t(last[1])<<8)|(uint32_t(last[2])<<16);
            }
        }
        if(h<MaxSide) {
            uint8_t* bot_bytes=dst+size_t(h)*stride;
            const uint8_t* last_src=rgb.data()+size_t(h-1)*w*3;
            m3g_buffer::rgb_to_abgr(bot_bytes,last_src,size_t(w));
            if(pad_x) {
                const uint8_t* last=last_src+size_t(w-1)*3;
                reinterpret_cast<uint32_t*>(bot_bytes)[w]=0xff000000u|uint32_t(last[0])|(uint32_t(last[1])<<8)|(uint32_t(last[2])<<16);
            }
        }
        if(timing&&clock){const int64_t end=clock();timing->wait_us=vita_pipeline::elapsed(wait_start,copy_start);timing->copy_us=vita_pipeline::elapsed(copy_start,end);}
        write_slot_=next;draw_slot_=next;w_=w;h_=h;uploaded_=true;return true;
    }
    // Shared original UI is composed only on menu/chrome changes. Keep it on
    // a separate texture so a new Java frame never re-rasterizes the launcher.
    bool upload_ui(const std::vector<uint32_t>& pixels,vita_pipeline::UploadTiming* timing=nullptr,vita_pipeline::Clock clock=nullptr) {
        if(timing)*timing={};
        constexpr int width=1280,height=720;
        if(pixels.size()!=size_t(width)*height)return false;
        if(!ui_) {
            ui_=vita2d_create_empty_texture_format(width,height,SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR);
            if(!ui_)return false;
            ++ui_generation_;ui_uploaded_=false;
            vita2d_texture_set_filters(ui_,SCE_GXM_TEXTURE_FILTER_LINEAR,SCE_GXM_TEXTURE_FILTER_LINEAR);
        }
        auto* dst=static_cast<uint8_t*>(vita2d_texture_get_datap(ui_));
        const unsigned stride=dst?vita2d_texture_get_stride(ui_):0;
        if(!dst||stride<size_t(width)*4||stride>std::numeric_limits<size_t>::max()/height) {
            if(!ui_uploaded_&&ui_){vita2d_wait_rendering_done();vita2d_free_texture(ui_);ui_=nullptr;}
            return false;
        }
        const int64_t wait_start=timing&&clock?clock():0;
        vita2d_wait_rendering_done();
        const int64_t copy_start=timing&&clock?clock():0;
        for(int y=0;y<height;++y)std::memcpy(dst+size_t(y)*stride,pixels.data()+size_t(y)*width,width*4);
        ui_uploaded_=true;
        if(timing&&clock){const int64_t end=clock();timing->wait_us=vita_pipeline::elapsed(wait_start,copy_start);timing->copy_us=vita_pipeline::elapsed(copy_start,end);}
        return true;
    }
    // A patch is valid only after a complete upload to this texture generation.
    // Source is still the complete 1280x720 CPU chrome; GPU row padding is not.
    uint64_t ui_generation() const {return ui_uploaded_?ui_generation_:0;}
    struct UiRect { int x=0,y=0,w=0,h=0; };
    bool upload_ui_regions(const std::vector<uint32_t>& pixels,const UiRect* rects,size_t count,
                           vita_pipeline::UploadTiming* timing=nullptr,vita_pipeline::Clock clock=nullptr) {
        if(timing)*timing={};
        constexpr int width=1280,height=720;
        if(!ui_||!ui_uploaded_||pixels.size()!=size_t(width)*height||!rects||count==0)return false;
        for(size_t i=0;i<count;++i) {
            const UiRect& r=rects[i];
            if(r.x<0||r.y<0||r.w<=0||r.h<=0||int64_t(r.x)+r.w>width||int64_t(r.y)+r.h>height)return false;
        }
        auto* dst=static_cast<uint8_t*>(vita2d_texture_get_datap(ui_));
        const unsigned stride=vita2d_texture_get_stride(ui_);
        if(!dst||stride<size_t(width)*4||stride>std::numeric_limits<size_t>::max()/height)return false;
        const int64_t wait_start=timing&&clock?clock():0;
        vita2d_wait_rendering_done();
        const int64_t copy_start=timing&&clock?clock():0;
        for(size_t i=0;i<count;++i) {
            const UiRect& r=rects[i];
            for(int row=r.y;row<r.y+r.h;++row)
                std::memcpy(dst+size_t(row)*stride+size_t(r.x)*4,pixels.data()+size_t(row)*width+r.x,size_t(r.w)*4);
        }
        if(timing&&clock){const int64_t end=clock();timing->wait_us=vita_pipeline::elapsed(wait_start,copy_start);timing->copy_us=vita_pipeline::elapsed(copy_start,end);}
        return true;
    }
    bool upload_ui_region(const std::vector<uint32_t>& pixels,int x,int y,int w,int h,
                          vita_pipeline::UploadTiming* timing=nullptr,vita_pipeline::Clock clock=nullptr) {
        const UiRect r{x,y,w,h};
        return upload_ui_regions(pixels,&r,1,timing,clock);
    }
    void draw_ui() {if(ui_&&ui_uploaded_)vita2d_draw_texture_scale(ui_,0,2,.75f,.75f);}
    bool upload_rgba(const std::vector<uint32_t>& pixels,int w,int h,vita_pipeline::UploadTiming* timing=nullptr,vita_pipeline::Clock clock=nullptr) {
        if(timing)*timing={};
        if(slot_count_<=0||w<=0||h<=0||w>MaxSide||h>MaxSide||pixels.size()!=size_t(w)*h)return false;
        const int next=slot_count_>1?(write_slot_+1)%slot_count_:0;
        vita2d_texture* tex=textures_[next];
        if(!tex)return false;
        auto* dst=static_cast<uint8_t*>(vita2d_texture_get_datap(tex));
        if(!dst)return false;
        const unsigned stride=vita2d_texture_get_stride(tex);
        if(stride<size_t(w+(w<MaxSide))*4)return false;
        const bool need_fence=slot_count_<=1||(slot_drawn_seq_[next]!=0&&present_seq_<slot_drawn_seq_[next]+2u);
        const int64_t wait_start=timing&&clock?clock():0;
        if(need_fence)vita2d_wait_rendering_done();
        const int64_t copy_start=timing&&clock?clock():0;
        const bool pad_x=w<MaxSide;
        for(int y=0;y<h;++y) {
            auto* row=reinterpret_cast<uint32_t*>(dst+size_t(y)*stride);
            const uint32_t* src=pixels.data()+size_t(y)*w;
            std::memcpy(row,src,size_t(w)*4);
            if(pad_x)row[w]=src[w-1];
        }
        if(h<MaxSide) {
            auto* bot=reinterpret_cast<uint32_t*>(dst+size_t(h)*stride);
            const uint32_t* last_src=pixels.data()+size_t(h-1)*w;
            std::memcpy(bot,last_src,size_t(w)*4);
            if(pad_x)bot[w]=last_src[w-1];
        }
        if(timing&&clock){const int64_t end=clock();timing->wait_us=vita_pipeline::elapsed(wait_start,copy_start);timing->copy_us=vita_pipeline::elapsed(copy_start,end);}
        write_slot_=next;draw_slot_=next;w_=w;h_=h;uploaded_=true;return true;
    }
    void draw_view(const vita_frontend::Rect& r,int rotation=0) {
        if(!uploaded_||slot_count_<=0||r.w<=0||r.h<=0)return;
        vita2d_texture* tex=textures_[draw_slot_];
        if(!tex)return;
        slot_drawn_seq_[draw_slot_]=present_seq_+1u;
        const int rot=((rotation%4)+4)%4;
        if(rot==0) {
            // Crop to w*h! Drawing the entire 640*640 texture scales uninitialised
            // padding into view on ordinary 240*320 games.
            vita2d_draw_texture_part_scale(tex,r.x,r.y,0,0,float(w_),float(h_),r.w/w_,r.h/h_);
            return;
        }
        // Zero-CPU-copy GXM hardware rotation centered in the fitted viewport.
        const float cx=r.x+r.w*0.5f,cy=r.y+r.h*0.5f;
        const float sx=((rot&1)?r.h:r.w)/float(w_);
        const float sy=((rot&1)?r.w:r.h)/float(h_);
        const float rad=float(rot)*1.5707963267948966f;
        vita2d_draw_texture_part_scale_rotate(tex,cx,cy,0,0,float(w_),float(h_),sx,sy,rad);
    }
    void draw(bool rotate=false) {
        vita2d_clear_screen();
        if(rotate) {
            if(uploaded_&&slot_count_>0&&textures_[draw_slot_]) {
                slot_drawn_seq_[draw_slot_]=present_seq_+1u;
                vita2d_draw_texture_part_scale_rotate(textures_[draw_slot_],960/2.f,544/2.f,0,0,float(w_),float(h_),
                    std::min(960.f/h_,544.f/w_),std::min(960.f/h_,544.f/w_),1.5707963267948966f);
            }
        } else draw_view(vita_frontend::viewport(w_,h_,false));
    }
    void shutdown() {
        for(int i=0;i<slot_count_;++i) {
            if(textures_[i]){vita2d_wait_rendering_done();vita2d_free_texture(textures_[i]);textures_[i]=nullptr;}
            slot_drawn_seq_[i]=0;
        }
        slot_count_=0;write_slot_=0;draw_slot_=0;present_seq_=0;
        if(ui_){vita2d_wait_rendering_done();vita2d_free_texture(ui_);ui_=nullptr;}
        uploaded_=false;ui_uploaded_=false;w_=h_=0;
    }
    bool uploaded()const{return uploaded_;}
    int width()const{return w_;} int height()const{return h_;}
private:
    vita2d_texture* textures_[MaxRingSlots]={nullptr,nullptr,nullptr};
    uint64_t slot_drawn_seq_[MaxRingSlots]={0,0,0};
    uint64_t present_seq_=0;
    int slot_count_=0,write_slot_=0,draw_slot_=0;
    vita2d_texture* ui_=nullptr;
    uint64_t ui_generation_=0;
    int w_=0,h_=0;bool uploaded_=false,ui_uploaded_=false;
};
}
#endif
