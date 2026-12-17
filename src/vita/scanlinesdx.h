#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include "../presentation/filters.h"
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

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
#if defined(__ARM_NEON)
inline void shade_row_neon(uint32_t* __restrict__ destination,
                           const uint8_t* __restrict__ row,
                           const uint16_t* __restrict__ x_offsets,
                           const uint16_t* __restrict__ gain) {
    const uint32x4_t v_2048 = vdupq_n_u32(2048u);
    const uint32x4_t v_255  = vdupq_n_u32(255u);
    const uint32x4_t v_a    = vdupq_n_u32(0xff000000u);
    for (size_t block = 0; block < display_filter::width; block += 48) {
        const uint16_t* xo = x_offsets + block;
        uint32_t* dst = destination + block;
        for (size_t phase = 0; phase < 48; phase += 4) {
            const uint8_t* p0 = row + xo[phase];
            const uint8_t* p1 = row + xo[phase + 1];
            const uint8_t* p2 = row + xo[phase + 2];
            const uint8_t* p3 = row + xo[phase + 3];
            const uint32_t r_arr[4] = {p0[0], p1[0], p2[0], p3[0]};
            const uint32_t g_arr[4] = {p0[1], p1[1], p2[1], p3[1]};
            const uint32_t b_arr[4] = {p0[2], p1[2], p2[2], p3[2]};
            const uint32x4_t vg = vmovl_u16(vld1_u16(gain + phase));
            const uint32x4_t vr = vminq_u32(vshrq_n_u32(vaddq_u32(vmulq_u32(vld1q_u32(r_arr), vg), v_2048), 12), v_255);
            const uint32x4_t vgg = vminq_u32(vshrq_n_u32(vaddq_u32(vmulq_u32(vld1q_u32(g_arr), vg), v_2048), 12), v_255);
            const uint32x4_t vb = vminq_u32(vshrq_n_u32(vaddq_u32(vmulq_u32(vld1q_u32(b_arr), vg), v_2048), 12), v_255);
            const uint32x4_t out = vorrq_u32(vorrq_u32(v_a, vr), vorrq_u32(vshlq_n_u32(vgg, 8), vshlq_n_u32(vb, 16)));
            vst1q_u32(dst + phase, out);
        }
    }
}
#endif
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
        auto render_rows = [&](size_t y0, size_t y1) {
            for(size_t y=y0;y<y1;++y) {
                const uint8_t* row=source+y_offsets_[y];
                uint32_t* destination=output+y*pitch;
                const uint16_t* gain=gains.data()+(y&63u)*48;
#if defined(__ARM_NEON)
                detail::shade_row_neon(destination, row, x_offsets_.data(), gain);
#else
                for(size_t block=0;block<width;block+=48)
                    for(size_t phase=0;phase<48;++phase)
                        destination[block+phase]=detail::shade(row+x_offsets_[block+phase],gain[phase]);
#endif
            }
        };
#if defined(J2ME_P7_WORKER_H)
        if (p7::pool().enabled()) {
            p7::pool().parallel_3way([&](int band) {
                const size_t y0 = (height * size_t(band)) / 3u;
                const size_t y1 = (height * size_t(band + 1)) / 3u;
                render_rows(y0, y1);
            });
            return true;
        }
#endif
        render_rows(0, height);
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
