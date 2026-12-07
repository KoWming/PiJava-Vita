#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

#if defined(__ARM_NEON) && (defined(__ARMEL__) || defined(__AARCH64EL__) || (defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__))
#include <arm_neon.h>
#define J2ME_M3G_BUFFER_NEON 1
#else
#define J2ME_M3G_BUFFER_NEON 0
#endif

namespace m3g_buffer {
inline constexpr bool neon = J2ME_M3G_BUFFER_NEON != 0;

// The VM stores primitive payloads as bytes. Byte stores (including NEON's
// .8 stores) do not require a uint32_t/uint16_t object or alignment there.
template <class T>
inline void fill(uint8_t* dst, std::size_t count, T value) {
    static_assert(sizeof(T) == 2 || sizeof(T) == 4);
#if J2ME_M3G_BUFFER_NEON
    constexpr std::size_t lanes = 16 / sizeof(T);
    uint8x16_t pattern;
    if constexpr (sizeof(T) == 4) pattern = vreinterpretq_u8_u32(vdupq_n_u32(value));
    else pattern = vreinterpretq_u8_u16(vdupq_n_u16(value));
    while (count >= 4 * lanes) {
        vst1q_u8(dst, pattern);
        vst1q_u8(dst + 16, pattern);
        vst1q_u8(dst + 32, pattern);
        vst1q_u8(dst + 48, pattern);
        dst += 64;
        count -= 4 * lanes;
    }
    while (count >= lanes) {
        vst1q_u8(dst, pattern);
        dst += 16;
        count -= lanes;
    }
#endif
    while (count != 0) {
        std::memcpy(dst, &value, sizeof(T));
        dst += sizeof(T);
        --count;
    }
}

// Non-overlapping, already bounds-checked spans. Use native uint32_t byte
// representation for the Java ints, which is B,G,R,A on the Vita.
template <bool HasAlpha>
inline void rgb_to_argb(uint8_t* argb, const uint8_t* rgb, const uint8_t* alpha,
                        std::size_t count) {
    std::size_t i = 0;
#if J2ME_M3G_BUFFER_NEON
    const uint8x16_t opaque16 = vdupq_n_u8(255);
    for (; count - i >= 16; i += 16) {
        const uint8x16x3_t r = vld3q_u8(rgb + i * 3);
        const uint8x16x4_t a{{r.val[2], r.val[1], r.val[0],
                              HasAlpha ? vld1q_u8(alpha + i) : opaque16}};
        vst4q_u8(argb + i * 4, a);
    }
    for (; count - i >= 8; i += 8) {
        const uint8x8x3_t r = vld3_u8(rgb + i * 3);
        const uint8x8x4_t a{{r.val[2], r.val[1], r.val[0],
                             HasAlpha ? vld1_u8(alpha + i) : vdup_n_u8(255)}};
        vst4_u8(argb + i * 4, a);
    }
#endif
    for (; i < count; ++i) {
        const uint32_t a = HasAlpha ? alpha[i] : 255u;
        const uint32_t pixel = (a << 24) | (uint32_t(rgb[3 * i]) << 16) |
                               (uint32_t(rgb[3 * i + 1]) << 8) | rgb[3 * i + 2];
        std::memcpy(argb + i * 4, &pixel, sizeof(pixel));
    }
}

inline void argb_to_rgb(uint8_t* rgb, const uint8_t* argb, std::size_t count) {
    std::size_t i = 0;
#if J2ME_M3G_BUFFER_NEON
    for (; count - i >= 16; i += 16) {
        const uint8x16x4_t a = vld4q_u8(argb + i * 4);
        const uint8x16x3_t r{{a.val[2], a.val[1], a.val[0]}};
        vst3q_u8(rgb + i * 3, r);
    }
    for (; count - i >= 8; i += 8) {
        const uint8x8x4_t a = vld4_u8(argb + i * 4);
        const uint8x8x3_t r{{a.val[2], a.val[1], a.val[0]}};
        vst3_u8(rgb + i * 3, r);
    }
#endif
    for (; i < count; ++i) {
        uint32_t pixel;
        std::memcpy(&pixel, argb + i * 4, sizeof(pixel));
        rgb[3 * i] = uint8_t(pixel >> 16);
        rgb[3 * i + 1] = uint8_t(pixel >> 8);
        rgb[3 * i + 2] = uint8_t(pixel);
    }
}

// Convert packed RGB888 rows to Vita GXM SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR
// (little-endian bytes R, G, B, 0xFF = 0xff000000 | R | (G<<8) | (B<<16)).
inline void rgb_to_abgr(uint8_t* abgr, const uint8_t* rgb, std::size_t count) {
    std::size_t i = 0;
#if J2ME_M3G_BUFFER_NEON
    const uint8x16_t opaque16 = vdupq_n_u8(255);
    for (; count - i >= 16; i += 16) {
        const uint8x16x3_t r = vld3q_u8(rgb + i * 3);
        const uint8x16x4_t a{{r.val[0], r.val[1], r.val[2], opaque16}};
        vst4q_u8(abgr + i * 4, a);
    }
    const uint8x8_t opaque = vdup_n_u8(255);
    for (; count - i >= 8; i += 8) {
        const uint8x8x3_t r = vld3_u8(rgb + i * 3);
        const uint8x8x4_t a{{r.val[0], r.val[1], r.val[2], opaque}};
        vst4_u8(abgr + i * 4, a);
    }
#endif
    for (; i < count; ++i) {
        const uint32_t pixel = 0xff000000u | uint32_t(rgb[3 * i]) |
                               (uint32_t(rgb[3 * i + 1]) << 8) |
                               (uint32_t(rgb[3 * i + 2]) << 16);
        std::memcpy(abgr + i * 4, &pixel, sizeof(pixel));
    }
}
} // namespace m3g_buffer

#undef J2ME_M3G_BUFFER_NEON
