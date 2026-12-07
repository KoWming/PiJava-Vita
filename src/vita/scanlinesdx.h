#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include "../presentation/filters.h"

// CPU-only specialization of display_filter::Filter::ScanlinesDX. The shared
// renderer remains the formula/gain-table authority and the caller's fallback.
namespace vita_scanlinesdx {
namespace detail {
inline uint32_t shade(const uint8_t* rgb,unsigned gainQ12) {
    const unsigned r=std::min(255u,(unsigned(rgb[0])*gainQ12+2048u)>>12);
    const unsigned g=std::min(255u,(unsigned(rgb[1])*gainQ12+2048u)>>12);
    const unsigned b=std::min(255u,(unsigned(rgb[2])*gainQ12+2048u)>>12);
    return 0xff000000u|r|(g<<8)|(b<<16);
}
}

// Retain one Plan per rendering owner (not concurrently shared). No heap storage
// or frame allocations, including on a logical-size change. Output is always
// 480x640 ABGR with opaque alpha; source is tightly packed RGB888. Pitch is in
// uint32_t pixels. Callers provide the full buffers; overlapping spans are rejected.
class Plan {
public:
    static constexpr int min_source=16,max_source=640;

    // False means unsupported input: no source reads or destination writes occur,
    // and an already prepared plan remains usable. The original renderer can be
    // selected externally for same-VPK reference-marker comparisons.
    bool render(uint32_t* output,size_t pitch,const uint8_t* source,int w,int h) {
        constexpr size_t width=display_filter::width,height=display_filter::height;
        constexpr size_t max_pixels=size_t(std::numeric_limits<std::ptrdiff_t>::max())/sizeof(uint32_t);
        if(!output||!source||w<min_source||w>max_source||h<min_source||h>max_source||
           pitch<width||pitch>(max_pixels-width)/(height-1))return false;
        const size_t output_bytes=((height-1)*pitch+width)*sizeof(uint32_t);
        const size_t source_bytes=size_t(w)*size_t(h)*3;
        const uintptr_t out_address=reinterpret_cast<uintptr_t>(output);
        const uintptr_t src_address=reinterpret_cast<uintptr_t>(source);
        const uintptr_t max_address=std::numeric_limits<uintptr_t>::max();
        if(out_address>max_address-output_bytes||src_address>max_address-source_bytes||
           (out_address<src_address+source_bytes&&src_address<out_address+output_bytes))return false;
        prepare(w,h);
        const auto& gains=display_filter::detail::scanlinesdx_gains();
        for(size_t y=0;y<height;++y) {
            const uint8_t* row=source+y_offsets_[y];
            uint32_t* destination=output+y*pitch;
            const uint16_t* gain=gains.data()+(y&63u)*48;
            // The 480-pixel viewport is ten complete gain periods. No modulo,
            // coordinate division, filter selection or edge branch per pixel.
            for(size_t block=0;block<width;block+=48)
                for(size_t phase=0;phase<48;++phase)
                    destination[block+phase]=detail::shade(row+x_offsets_[block+phase],gain[phase]);
        }
        return true;
    }

private:
    void prepare(int w,int h) {
        if(w==w_&&h==h_)return;
        // Bounds above make all these products fit even 32-bit unsigned int.
        // Positive integer division exactly matches the reference's int64 centers.
        for(unsigned x=0;x<x_offsets_.size();++x)
            x_offsets_[x]=uint16_t(((2*x+1)*unsigned(w)/960u)*3u);
        for(unsigned y=0;y<y_offsets_.size();++y)
            y_offsets_[y]=((2*y+1)*unsigned(h)/1280u)*unsigned(w)*3u;
        w_=w;h_=h;
    }

    std::array<uint16_t,display_filter::width> x_offsets_{};
    std::array<uint32_t,display_filter::height> y_offsets_{};
    int w_=0,h_=0;
};
}
