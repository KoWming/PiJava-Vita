#ifndef J2MEVM_RASTER_REGION_H
#define J2MEVM_RASTER_REGION_H

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

namespace raster_region {
struct Clip { bool on = false; int x = 0, y = 0, w = 0, h = 0; };

// Exact integer division by 255 for all v in [0, 65025] (zero software divides).
static inline uint8_t div255_exact(unsigned v) noexcept {
    return uint8_t((v + 1u + (v >> 8)) >> 8);
}

// Clip in source traversal coordinates so self-blits keep their original read/write
// order. All rectangle arithmetic is widened before addition/subtraction.
template<int Transform, bool Alpha>
inline void pixels(const std::vector<uint8_t>& src, const std::vector<uint8_t>& alpha,
                   int sw, std::vector<uint8_t>& dst, int dw, int sx, int sy,
                   int w, int h, int dx, int dy, int64_t xx0, int64_t xx1,
                   int64_t yy0, int64_t yy1) {
    const int64_t xstep = Transform < 4 ? ((Transform == 2 || Transform == 3) ? -3 : 3)
        : ((Transform == 6 || Transform == 7) ? -int64_t(dw) * 3 : int64_t(dw) * 3);
    for (int64_t yy = yy0; yy < yy1; ++yy) {
        int64_t ox = xx0, oy = yy;
        if constexpr (Transform == 1) oy = int64_t(h) - 1 - yy;
        if constexpr (Transform == 2) ox = int64_t(w) - 1 - xx0;
        if constexpr (Transform == 3) { ox = int64_t(w) - 1 - xx0; oy = int64_t(h) - 1 - yy; }
        if constexpr (Transform == 4) { ox = yy; oy = xx0; }
        if constexpr (Transform == 5) { ox = int64_t(h) - 1 - yy; oy = xx0; }
        if constexpr (Transform == 6) { ox = yy; oy = int64_t(w) - 1 - xx0; }
        if constexpr (Transform == 7) { ox = int64_t(h) - 1 - yy; oy = int64_t(w) - 1 - xx0; }
        size_t si = (size_t(int64_t(sy) + yy) * size_t(sw) + size_t(int64_t(sx) + xx0)) * 3;
        int64_t di = ((int64_t(dy) + oy) * dw + int64_t(dx) + ox) * 3;
        size_t ai = si / 3;
        if constexpr (Transform == 0 && Alpha) {
            const uint8_t* __restrict__ sp = src.data() + si;
            const uint8_t* __restrict__ ap = alpha.data() + ai;
            uint8_t* __restrict__ dp = dst.data() + size_t(di);
            int64_t xx = xx0;
#if defined(__ARM_NEON)
            if (&src != &dst) {
                const uint8x8_t v255_8 = vdup_n_u8(255);
                const uint8x8_t v0_8 = vdup_n_u8(0);
                const uint16x8_t v1_16 = vdupq_n_u16(1);
                while (xx + 16 <= xx1) {
                    const uint8x16_t va = vld1q_u8(ap);
                    const uint64x2_t va64 = vreinterpretq_u64_u8(va);
                    if ((vgetq_lane_u64(va64, 0) | vgetq_lane_u64(va64, 1)) == 0u) {
                        xx += 16; ap += 16; sp += 48; dp += 48; continue;
                    }
                    if ((vgetq_lane_u64(va64, 0) & vgetq_lane_u64(va64, 1)) == ~uint64_t(0)) {
                        std::memcpy(dp, sp, 48);
                        xx += 16; ap += 16; sp += 48; dp += 48; continue;
                    }
                    for (int h8 = 0; h8 < 2; ++h8) {
                        const uint8x8_t a8 = h8 == 0 ? vget_low_u8(va) : vget_high_u8(va);
                        const uint64_t a64 = vget_lane_u64(vreinterpret_u64_u8(a8), 0);
                        if (a64 == 0u) { sp += 24; dp += 24; continue; }
                        if (a64 == ~uint64_t(0)) { std::memcpy(dp, sp, 24); sp += 24; dp += 24; continue; }
                        const uint8x8_t inv = vsub_u8(v255_8, a8);
                        const uint8x8_t is0 = vceq_u8(a8, v0_8);
                        const uint8x8_t is255 = vceq_u8(a8, v255_8);
                        const uint8x8x3_t sv = vld3_u8(sp);
                        uint8x8x3_t dv = vld3_u8(dp);
                        for (int ch = 0; ch < 3; ++ch) {
                            const uint16x8_t prod = vmlal_u8(vmull_u8(sv.val[ch], a8), dv.val[ch], inv);
                            const uint8x8_t bl = vshrn_n_u16(vaddq_u16(vaddq_u16(prod, v1_16), vshrq_n_u16(prod, 8)), 8);
                            dv.val[ch] = vbsl_u8(is0, dv.val[ch], vbsl_u8(is255, sv.val[ch], bl));
                        }
                        vst3_u8(dp, dv);
                        sp += 24; dp += 24;
                    }
                    xx += 16; ap += 16;
                }
            }
#endif
            for (; xx < xx1; ) {
                const unsigned a = *ap;
                if (a == 0) { ++xx; sp += 3; ++ap; dp += 3; continue; }
                if (a != 255) {
                    const unsigned inv = 255u - a;
                    dp[0] = div255_exact(sp[0] * a + dp[0] * inv);
                    dp[1] = div255_exact(sp[1] * a + dp[1] * inv);
                    dp[2] = div255_exact(sp[2] * a + dp[2] * inv);
                    ++xx; sp += 3; ++ap; dp += 3; continue;
                }
                int64_t run = xx + 1;
                const uint8_t* ra = ap + 1;
                while (run < xx1 && *ra == 255) { ++run; ++ra; }
                const size_t nbytes = size_t(run - xx) * 3u;
                if (&src == &dst) std::memmove(dp, sp, nbytes);
                else std::memcpy(dp, sp, nbytes);
                sp += nbytes;
                ap = ra;
                dp += nbytes;
                xx = run;
            }
            continue;
        }
        if constexpr (Transform == 1 && !Alpha) {
            if (&src != &dst) {
                std::memcpy(&dst[size_t(di)], &src[si], size_t(xx1 - xx0) * 3u);
                continue;
            }
        }
#if defined(__ARM_NEON)
        if constexpr ((Transform == 2 || Transform == 3) && !Alpha) {
            if (&src != &dst) {
                const uint8_t* __restrict__ sp = src.data() + si;
                uint8_t* __restrict__ dp = dst.data() + size_t(di);
                int64_t xx = xx0;
                for (; xx + 8 <= xx1; xx += 8, sp += 24, dp -= 24) {
                    uint8x8x3_t v = vld3_u8(sp);
                    v.val[0] = vrev64_u8(v.val[0]);
                    v.val[1] = vrev64_u8(v.val[1]);
                    v.val[2] = vrev64_u8(v.val[2]);
                    vst3_u8(dp - 21, v);
                }
                for (; xx < xx1; ++xx, sp += 3, dp -= 3) {
                    dp[0] = sp[0]; dp[1] = sp[1]; dp[2] = sp[2];
                }
                continue;
            }
        }
#endif
        for (int64_t xx = xx0; xx < xx1; ++xx, si += 3, ++ai, di += xstep) {
            unsigned a = 255;
            if constexpr (Alpha) a = alpha[ai];
            if (a == 0) continue;
            if (a == 255) {
                dst[size_t(di)] = src[si]; dst[size_t(di) + 1] = src[si + 1]; dst[size_t(di) + 2] = src[si + 2];
            } else {
                const unsigned inv = 255u - a;
                dst[size_t(di)]     = div255_exact(src[si] * a + dst[size_t(di)] * inv);
                dst[size_t(di) + 1] = div255_exact(src[si + 1] * a + dst[size_t(di) + 1] * inv);
                dst[size_t(di) + 2] = div255_exact(src[si + 2] * a + dst[size_t(di) + 2] * inv);
            }
        }
    }
}

inline void draw(const std::vector<uint8_t>& src, const std::vector<uint8_t>& alpha,
                 int sw, int sh, std::vector<uint8_t>& dst, int dw, int dh,
                 int sx, int sy, int w, int h, int transform, int dx, int dy, const Clip& clip) {
    if (w <= 0 || h <= 0 || sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return;
    // Image dimensions can come from untrusted data; refuse incomplete storage.
    uint64_t source_count = uint64_t(sw) * uint64_t(sh), destination_count = uint64_t(dw) * uint64_t(dh);
    if (source_count > src.size() / 3 || destination_count > dst.size() / 3 ||
        (!alpha.empty() && source_count > alpha.size())) return;
    int64_t left = 0, top = 0, right = dw, bottom = dh;
    if (clip.on) {
        left = std::max(left, int64_t(clip.x)); top = std::max(top, int64_t(clip.y));
        right = std::min(right, int64_t(clip.x) + clip.w); bottom = std::min(bottom, int64_t(clip.y) + clip.h);
    }
    if (left >= right || top >= bottom) return;
    const bool full_identity = transform == 0 && sx >= 0 && sy >= 0 &&
        int64_t(sx) + w <= sw && int64_t(sy) + h <= sh && dx >= left && dy >= top &&
        int64_t(dx) + w <= right && int64_t(dy) + h <= bottom;
    // Keep the old pointer loop and its /256 rounding for fully visible alpha
    // sprites. Every clipped/transformed fallback continues to divide by 255.
    if (full_identity && !alpha.empty()) {
        for (int yy = 0; yy < h; ++yy) {
            const uint8_t* ss = src.data() + (size_t(sy + yy) * sw + sx) * 3;
            const uint8_t* aa = alpha.data() + size_t(sy + yy) * sw + sx;
            uint8_t* dd = dst.data() + (size_t(dy + yy) * dw + dx) * 3;
            int xx = 0;
#if defined(__ARM_NEON)
            if (&src != &dst) {
                const uint8x8_t v255_8 = vdup_n_u8(255);
                const uint8x8_t v0_8 = vdup_n_u8(0);
                while (xx + 16 <= w) {
                    const uint8x16_t va = vld1q_u8(aa + xx);
                    const uint64x2_t va64 = vreinterpretq_u64_u8(va);
                    if ((vgetq_lane_u64(va64, 0) | vgetq_lane_u64(va64, 1)) == 0u) {
                        xx += 16; ss += 48; dd += 48; continue;
                    }
                    if ((vgetq_lane_u64(va64, 0) & vgetq_lane_u64(va64, 1)) == ~uint64_t(0)) {
                        std::memcpy(dd, ss, 48);
                        xx += 16; ss += 48; dd += 48; continue;
                    }
                    for (int h8 = 0; h8 < 2; ++h8) {
                        const uint8x8_t a8 = h8 == 0 ? vget_low_u8(va) : vget_high_u8(va);
                        const uint64_t a64 = vget_lane_u64(vreinterpret_u64_u8(a8), 0);
                        if (a64 == 0u) { ss += 24; dd += 24; continue; }
                        if (a64 == ~uint64_t(0)) { std::memcpy(dd, ss, 24); ss += 24; dd += 24; continue; }
                        const uint8x8_t inv = vsub_u8(v255_8, a8);
                        const uint8x8_t is0 = vceq_u8(a8, v0_8);
                        const uint8x8_t is255 = vceq_u8(a8, v255_8);
                        const uint8x8x3_t sv = vld3_u8(ss);
                        uint8x8x3_t dv = vld3_u8(dd);
                        for (int ch = 0; ch < 3; ++ch) {
                            const uint16x8_t prod = vmlal_u8(vmull_u8(sv.val[ch], a8), dv.val[ch], inv);
                            const uint8x8_t bl = vshrn_n_u16(prod, 8);
                            dv.val[ch] = vbsl_u8(is0, dv.val[ch], vbsl_u8(is255, sv.val[ch], bl));
                        }
                        vst3_u8(dd, dv);
                        ss += 24; dd += 24;
                    }
                    xx += 16;
                }
            }
#endif
            for (; xx < w; ) {
                uint8_t a = aa[xx];
                if (a == 0) { ++xx; ss += 3; dd += 3; continue; }
                if (a != 255) {
                    const unsigned inv = 255u - a;
                    dd[0] = uint8_t((ss[0] * a + dd[0] * inv) >> 8);
                    dd[1] = uint8_t((ss[1] * a + dd[1] * inv) >> 8);
                    dd[2] = uint8_t((ss[2] * a + dd[2] * inv) >> 8);
                    ++xx; ss += 3; dd += 3; continue;
                }
                int run = xx + 1;
                while (run < w && aa[run] == 255) ++run;
                const size_t nbytes = size_t(run - xx) * 3u;
                if (&src == &dst) std::memmove(dd, ss, nbytes);
                else std::memcpy(dd, ss, nbytes);
                ss += nbytes;
                dd += nbytes;
                xx = run;
            }
        }
        return;
    }
    int64_t xx0 = std::max(int64_t(0), -int64_t(sx)), yy0 = std::max(int64_t(0), -int64_t(sy));
    int64_t xx1 = std::min(int64_t(w), int64_t(sw) - sx), yy1 = std::min(int64_t(h), int64_t(sh) - sy);
    auto xclip = [&](int64_t lo, int64_t hi) { xx0 = std::max(xx0, lo); xx1 = std::min(xx1, hi); };
    auto yclip = [&](int64_t lo, int64_t hi) { yy0 = std::max(yy0, lo); yy1 = std::min(yy1, hi); };
    switch (transform) {
    case 1: xclip(left - dx, right - dx); yclip(int64_t(dy) + h - bottom, int64_t(dy) + h - top); break;
    case 2: xclip(int64_t(dx) + w - right, int64_t(dx) + w - left); yclip(top - dy, bottom - dy); break;
    case 3: xclip(int64_t(dx) + w - right, int64_t(dx) + w - left); yclip(int64_t(dy) + h - bottom, int64_t(dy) + h - top); break;
    case 4: xclip(top - dy, bottom - dy); yclip(left - dx, right - dx); break;
    case 5: xclip(top - dy, bottom - dy); yclip(int64_t(dx) + h - right, int64_t(dx) + h - left); break;
    case 6: xclip(int64_t(dy) + w - bottom, int64_t(dy) + w - top); yclip(left - dx, right - dx); break;
    case 7: xclip(int64_t(dy) + w - bottom, int64_t(dy) + w - top); yclip(int64_t(dx) + h - right, int64_t(dx) + h - left); break;
    default: xclip(left - dx, right - dx); yclip(top - dy, bottom - dy); break;
    }
    if (xx0 >= xx1 || yy0 >= yy1) return;
    if (alpha.empty() && transform == 0 && (&src != &dst || full_identity)) {
        for (int64_t yy = yy0; yy < yy1; ++yy) {
            const uint8_t* source = src.data() + (size_t(int64_t(sy) + yy) * sw + size_t(int64_t(sx) + xx0)) * 3;
            uint8_t* destination = dst.data() + (size_t(int64_t(dy) + yy) * dw + size_t(int64_t(dx) + xx0)) * 3;
            // Preserve row-by-row self-copy order. memmove defines overlapping
            // rows where the historical full-identity memcpy was undefined.
            if (&src == &dst) std::memmove(destination, source, size_t(xx1 - xx0) * 3);
            else std::memcpy(destination, source, size_t(xx1 - xx0) * 3);
        }
        return;
    }
#define J2MEVM_RASTER_CASE(N) case N: \
    if (alpha.empty()) pixels<N, false>(src, alpha, sw, dst, dw, sx, sy, w, h, dx, dy, xx0, xx1, yy0, yy1); \
    else pixels<N, true>(src, alpha, sw, dst, dw, sx, sy, w, h, dx, dy, xx0, xx1, yy0, yy1); break
    switch (transform) {
    J2MEVM_RASTER_CASE(1); J2MEVM_RASTER_CASE(2); J2MEVM_RASTER_CASE(3); J2MEVM_RASTER_CASE(4);
    J2MEVM_RASTER_CASE(5); J2MEVM_RASTER_CASE(6); J2MEVM_RASTER_CASE(7);
    default:
        if (alpha.empty()) pixels<0, false>(src, alpha, sw, dst, dw, sx, sy, w, h, dx, dy, xx0, xx1, yy0, yy1);
        else pixels<0, true>(src, alpha, sw, dst, dw, sx, sy, w, h, dx, dy, xx0, xx1, yy0, yy1);
    }
#undef J2MEVM_RASTER_CASE
}
} // namespace raster_region
#endif
