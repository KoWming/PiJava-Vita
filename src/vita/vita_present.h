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
    static constexpr int ScreenW=960, ScreenH=544, MaxSide=640;
    Presenter()=default;
    Presenter(const Presenter&)=delete;
    Presenter& operator=(const Presenter&)=delete;
    ~Presenter(){shutdown();}
    bool init() {
        if(texture_)return true;
        texture_=vita2d_create_empty_texture_format(MaxSide,MaxSide,SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR);
        if(!texture_)return false;
        void* p=vita2d_texture_get_datap(texture_);
        if(!p){shutdown();return false;}
        std::memset(p,0,size_t(vita2d_texture_get_stride(texture_))*MaxSide);
        filtering(true);return true;
    }
    void filtering(bool nearest) {
        if(texture_)vita2d_texture_set_filters(texture_,nearest?SCE_GXM_TEXTURE_FILTER_POINT:SCE_GXM_TEXTURE_FILTER_LINEAR,
            nearest?SCE_GXM_TEXTURE_FILTER_POINT:SCE_GXM_TEXTURE_FILTER_LINEAR);
    }
    bool upload(const std::vector<uint8_t>& rgb,int w,int h,vita_pipeline::UploadTiming* timing=nullptr,vita_pipeline::Clock clock=nullptr) {
        if(timing)*timing={};
        if(!texture_||w<=0||h<=0||w>MaxSide||h>MaxSide||rgb.size()!=size_t(w)*h*3)return false;
        auto* dst=static_cast<uint8_t*>(vita2d_texture_get_datap(texture_));
        if(!dst)return false;
        // GXM may still sample this texture after swap_buffers returns. Fence
        // before CPU writes; a static heartbeat can reuse it without this wait.
        const int64_t wait_start=timing&&clock?clock():0;
        vita2d_wait_rendering_done();
        const int64_t copy_start=timing&&clock?clock():0;
        const unsigned stride=vita2d_texture_get_stride(texture_);
        if(stride<size_t(w+(w<MaxSide))*4)return false;
        for(int y=0;y<h;++y) {
            uint8_t* row_bytes=dst+size_t(y)*stride;
            auto* row=reinterpret_cast<uint32_t*>(row_bytes);
            const uint8_t* src=rgb.data()+size_t(y)*w*3;
            m3g_buffer::rgb_to_abgr(row_bytes,src,size_t(w));
            // Replicate one edge texel to avoid linear-filter bleed into unused
            // storage when the logical canvas is smaller than the allocation.
            if(w<MaxSide)row[w]=row[w-1];
        }
        if(h<MaxSide)std::memcpy(dst+size_t(h)*stride,dst+size_t(h-1)*stride,size_t(w+(w<MaxSide))*4);
        if(timing&&clock){const int64_t end=clock();timing->wait_us=vita_pipeline::elapsed(wait_start,copy_start);timing->copy_us=vita_pipeline::elapsed(copy_start,end);}
        w_=w;h_=h;uploaded_=true;return true;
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
            if(!ui_uploaded_&&ui_){vita2d_free_texture(ui_);ui_=nullptr;}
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
        if(!texture_||w<=0||h<=0||w>MaxSide||h>MaxSide||pixels.size()!=size_t(w)*h)return false;
        auto* dst=static_cast<uint8_t*>(vita2d_texture_get_datap(texture_));
        if(!dst)return false;
        const int64_t wait_start=timing&&clock?clock():0;
        vita2d_wait_rendering_done();
        const int64_t copy_start=timing&&clock?clock():0;
        const unsigned stride=vita2d_texture_get_stride(texture_);
        if(stride<size_t(w+(w<MaxSide))*4)return false;
        for(int y=0;y<h;++y) {
            auto* row=reinterpret_cast<uint32_t*>(dst+size_t(y)*stride);
            std::memcpy(row,pixels.data()+size_t(y)*w,size_t(w)*4);
            if(w<MaxSide)row[w]=row[w-1];
        }
        if(h<MaxSide)std::memcpy(dst+size_t(h)*stride,dst+size_t(h-1)*stride,size_t(w+(w<MaxSide))*4);
        if(timing&&clock){const int64_t end=clock();timing->wait_us=vita_pipeline::elapsed(wait_start,copy_start);timing->copy_us=vita_pipeline::elapsed(copy_start,end);}
        w_=w;h_=h;uploaded_=true;return true;
    }
    void draw_view(const vita_frontend::Rect& r) {
        if(!uploaded_||r.w<=0||r.h<=0)return;
        // Crop to w*h! Drawing the entire 640*640 texture scales uninitialised
        // padding into view on ordinary 240*320 games.
        vita2d_draw_texture_part_scale(texture_,r.x,r.y,0,0,float(w_),float(h_),r.w/w_,r.h/h_);
    }
    void draw(bool rotate=false) {
        vita2d_clear_screen();
        if(rotate) {
            if(uploaded_)vita2d_draw_texture_part_scale_rotate(texture_,960/2.f,544/2.f,0,0,float(w_),float(h_),
                std::min(960.f/h_,544.f/w_),std::min(960.f/h_,544.f/w_),1.5707963267948966f);
        } else draw_view(vita_frontend::viewport(w_,h_,false));
    }
    void shutdown() {
        if(texture_){vita2d_wait_rendering_done();vita2d_free_texture(texture_);texture_=nullptr;}
        if(ui_){vita2d_wait_rendering_done();vita2d_free_texture(ui_);ui_=nullptr;}
        uploaded_=false;ui_uploaded_=false;w_=h_=0;
    }
    bool uploaded()const{return uploaded_;}
    int width()const{return w_;} int height()const{return h_;}
private:
    vita2d_texture* texture_=nullptr;
    vita2d_texture* ui_=nullptr;
    uint64_t ui_generation_=0;
    int w_=0,h_=0;bool uploaded_=false,ui_uploaded_=false;
};
}
#endif
