#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include "optimization_config.h"
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

namespace rgb_fill {
// Validated, clipped RGB24 rectangle. Populate one row (using NEON vst3q_u8 on
// ARMv7), then copy it instead of re-running three stores per pixel on every row.
inline void fill_row(uint8_t* row, size_t width, uint8_t red, uint8_t green, uint8_t blue) {
    size_t x = 0;
#if defined(__ARM_NEON)
    if (width >= 16) {
        uint8x16x3_t v;
        v.val[0] = vdupq_n_u8(red);
        v.val[1] = vdupq_n_u8(green);
        v.val[2] = vdupq_n_u8(blue);
        for (; x + 16 <= width; x += 16, row += 48) vst3q_u8(row, v);
    }
#endif
    for (; x < width; ++x) { *row++ = red; *row++ = green; *row++ = blue; }
}
inline void rectangle(uint8_t* destination, size_t stride, size_t width,
                      size_t height, uint8_t red, uint8_t green, uint8_t blue) {
    if (!width || !height) return;
    const size_t row_bytes = width * 3;
#if J2ME_OPT_RGB_FILL
    if (red == green && green == blue) {
        if (row_bytes == stride) { std::memset(destination, red, row_bytes*height); return; }
        for (size_t y = 0; y < height; ++y) std::memset(destination+y*stride,red,row_bytes);
        return;
    }
    if (row_bytes >= 24 && height >= 2) {
        fill_row(destination, width, red, green, blue);
        for (size_t y = 1; y < height; ++y) std::memcpy(destination+y*stride,destination,row_bytes);
        return;
    }
#endif
    for (size_t y = 0; y < height; ++y) fill_row(destination + y * stride, width, red, green, blue);
}
}
