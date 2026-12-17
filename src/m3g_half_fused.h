// SPDX-License-Identifier: GPL-3.0-or-later
// StageHalfFused: the fused batch half kernel shared by BOTH draw_half callers —
// the _rasterHalf242 Java bridge (bp==nullptr) and the A2 submesh batch loop
// (bp!=nullptr, values pre-resolved once per submesh by m3g_submesh242::raster).
// Included from inside namespace m3g_row240 (after HalfIn, before draw_half);
// it has no includes of its own and relies on m3g_row240.h's include chain
// (m3g_p1b_stats.h, m3g_half_compact.h, diag_probe.h, m3g_span239.h).
// The kernel replicates m3g_row240::draw_half's per-pixel arithmetic literally
// (expressions copied line-for-line; no math substitutions), reuses a bounded
// per-VM scratch buffer across halves (zero per-half heap allocation and zero
// wasted out/depth zero-init), hoists PlainFloat outside the pixel loop, and
// skips dead framebuffer reads when comp == 0 (REPLACE).
// Discipline: every check that can fail runs BEFORE the m3g_p1b::Invocation is
// opened and touches no observable state (reads only). Any such failure returns
// 0 so the caller falls back to the untouched draw_half body, which re-runs the
// identical checks and produces the identical decline. After the probe opens,
// the only reachable failure mirrors draw_half's post-scratch Coordinate
// declines (sample_unit / non-finite unit step) and returns -1.
// Not compiled into the m3g_p1b_stats legacy twin (-DM3G_P1B_BASELINE).
#ifndef J2ME_M3G_HALF_FUSED_H
#define J2ME_M3G_HALF_FUSED_H
#ifndef M3G_P1B_BASELINE  // The m3g_p1b_stats legacy twin has no p1b chain; skip the kernel.
namespace m3g_half_fused {
// Process-cumulative fused accounting lives in m3g_row240.h's forward block
// (inline variables, C++17; shared ledger for both callers, one definition).
// Per-submesh resolved state supplied by the batch caller; nullptr selects the
// bridge mode that re-reads every Graphics3D field exactly like draw_half does.
struct BatchParams {
    m3g_a2_backup::UndoLog* undo = nullptr; // optional only-touched-cells rollback log
    int canvas_w=0,ox=0,oy=0,vx=0,vy=0,cl=0,cr=0;
    int raster_ref=0,depth_ref=0;
    int alpha_factor=0,comp=0;
    Value* paint=nullptr;
    float inv_span[9]={};
    TextureBatch batch;            // prepare_texture result (sampler metadata)
    float sl[MaxUnits]={},tl[MaxUnits]={},ds[MaxUnits]={},dt[MaxUnits]={};   // row starts + dy steps
    float ss[MaxUnits]={},ts[MaxUnits]={},sx[MaxUnits]={},tx[MaxUnits]={},sy[MaxUnits]={},ty[MaxUnits]={};
    float dwdx=0,dwdy=0;
    float ax=0,ay=0;               // color anchor (v[0],v[1] published by raster())
    float step_x[4]={},step_y[4]={};
    bool has_anchor_color=false;
    uint32_t anchor_color=0;
};

// Bounded reusable scratch buffer for run_half: eliminates 4x new[]/delete[]
// and 3x wasted zero-fill (spans/out/depth) on every triangle half while
// preserving full transactional commit/rollback semantics and OOM safety.
struct ReusableScratch {
    static constexpr size_t RetainCap = 65536;
    m3g_half_compact::RowSpan spans[m3g_half_compact::MaxRows];
    std::unique_ptr<uint32_t[]> out;
    std::unique_ptr<int32_t[]> depth;
    std::unique_ptr<uint8_t[]> plan;
    size_t cap = 0;
    bool in_use = false;

    bool ensure_pixels(size_t count) noexcept {
        if (!count) return true;
        if (count > m3g_half_compact::MaxSlots) return false;
        if (count > cap) {
            const size_t rounded = count <= RetainCap
                ? std::min<size_t>(RetainCap, (count + 4095u) & ~size_t(4095u))
                : count;
            std::unique_ptr<uint32_t[]> nout(new(std::nothrow) uint32_t[rounded]);
            if (!nout) return false;
            std::unique_ptr<int32_t[]> ndep(new(std::nothrow) int32_t[rounded]);
            if (!ndep) return false;
            std::unique_ptr<uint8_t[]> nplan(new(std::nothrow) uint8_t[rounded]);
            if (!nplan) return false;
            out = std::move(nout);
            depth = std::move(ndep);
            plan = std::move(nplan);
            cap = rounded;
        }
        std::memset(plan.get(), 0, count);
        return true;
    }
    void release() noexcept {
        plan.reset();
        depth.reset();
        out.reset();
        cap = 0;
    }
};

inline ReusableScratch& shared_scratch() noexcept {
    static ReusableScratch scratch;
    return scratch;
}
inline void release_scratch() noexcept {
    ReusableScratch& s = shared_scratch();
    if (!s.in_use) s.release();
}

template <bool Plain>
static inline float java_exp_t(float f) {
    using m3g_texture238::add_t;
    using m3g_texture238::mul_t;
    return bits_f(java_f2i(add_t<Plain>(mul_t<Plain>(12102203.0f, f), float(1064866805))));
}

// P1 (00.76): arithmetic right shift matching m3g_texture238::sar(uint32_t(v), sh)
// bit-for-bit across all int32 values and shifts. Compiles to a single ARM `asr`
// instruction on GCC/Clang instead of the 13-instruction branchy software shift.
static inline int32_t sar_i32(int32_t v, unsigned sh) noexcept {
#if defined(__GNUC__) || defined(__clang__)
    return v >> (sh & 31u);
#else
    return m3g_texture238::sar(uint32_t(v), sh);
#endif
}

struct FastMipLevel {
    const int32_t* pixels;
    uint32_t w_mask;
    uint32_t h_mask;
    uint16_t row_shift;
    uint16_t coord_shift;
};
static_assert(sizeof(void*) != 4 || sizeof(FastMipLevel) == 16,
              "FastMipLevel should be 16 bytes on 32-bit ARM for shift addressing");

// Dedicated noinline ARMv7-friendly hot kernel for the common opaque 1-tex POT
// perspective mip-nearest REPLACE case with PackedRect backup (undo == nullptr).
struct BandStats {
    uint64_t dr = 0, cwn = 0, px = 0, max_count = 0;
    uint64_t groups = 0, visits = 0, fast_groups = 0, fast_visits = 0, fast_zrej = 0, neon_c = 0;
    uint64_t last_write_seq = 0;
    uint32_t last_p = 0;
};

// Keeps exact IEEE-754 float expression order for bit-exact parity, but hoists
// all per-pixel bounds/NaN/Inf guards to a conservative chunk-level safe envelope
// (falling back to the per-pixel checked loop for any unsafe chunk), eliminates
// per-pixel 64-bit memory counters, splits has_depth_write outside the pixel loop,
// and performs Early-Z before LOD/texel fetch.
template <typename UnitT>
#if defined(__GNUC__)
[[gnu::noinline]]
#endif
static bool run_half_mip_pot_fast(
    const HalfIn& hin, int canvas_w, int cl, int cr, int64_t row_base,
    int32_t* __restrict__ raw_pixels, int16_t* __restrict__ raw_depths,
    bool has_depth_write, float s_row0, float t_row0, float s_dy0, float t_dy0,
    float s_step0, float t_step0, const UnitT& u0, float b_wx, float b_wy,
    uint32_t& p_last, uint64_t& dr, uint64_t& tsn, uint64_t& msn,
    uint64_t& cwn, uint64_t& dwn, uint64_t& px, uint64_t& max_count,
    m3g_p1b::Invocation& probe,
    int band = 0, int num_bands = 1, int band_y0 = 0,
    uint64_t half_seq_base = 0, BandStats* bstats = nullptr) {
    const int u0_lcnt = u0.level_count;
    const int u0_bshift = u0.base.shift;
    FastMipLevel flv[12];
    for (int j = 0; j < u0_lcnt; ++j) {
        const auto& lv = u0.levels[j];
        flv[j].pixels = lv.raw_pixels;
        flv[j].w_mask = uint32_t(lv.w - 1);
        flv[j].h_mask = uint32_t(lv.h - 1);
        flv[j].row_shift = uint16_t(lv.shift);
        flv[j].coord_shift = uint16_t(u0_bshift - lv.shift);
    }
    const float z_step = hin.z_step, pw_step = hin.pw_step;
    const float u0ds = u0.ds, u0dt = u0.dt;
    const float u0_sx = u0.sx, u0_tx = u0.tx, u0_sy = u0.sy, u0_ty = u0.ty;
    const bool deriv_safe =
        std::fabs(u0_sx) < 1.0e7f && std::fabs(u0_tx) < 1.0e7f &&
        std::fabs(u0_sy) < 1.0e7f && std::fabs(u0_ty) < 1.0e7f &&
        std::fabs(b_wx) < 1.0e5f && std::fabs(b_wy) < 1.0e5f &&
        std::fabs(u0ds) < 1.0e6f && std::fabs(u0dt) < 1.0e6f &&
        std::fabs(z_step) < 1.0e8f;
    const float abs_z_step = std::fabs(z_step);
    const float abs_u0ds = std::fabs(u0ds);
    const float abs_u0dt = std::fabs(u0dt);
    const int max_lod = u0_lcnt - 1;

    float xL = hin.xl, xR = hin.xr, zL = hin.zl, pwL = hin.pwl;
    float sr = s_row0, tr = t_row0;
    uint32_t local_p_last = p_last;
    uint32_t local_cwn = 0, local_dr = 0;
    uint32_t local_groups = 0, local_visits = 0;
    uint32_t local_fast_groups = 0, local_fast_visits = 0, local_fast_zrej = 0;
    uint32_t local_neon_chunks = 0;
#if defined(__ARM_NEON)
    const float32x4_t v_u0_sx = vdupq_n_f32(u0_sx);
    const float32x4_t v_u0_tx = vdupq_n_f32(u0_tx);
    const float32x4_t v_u0_sy = vdupq_n_f32(u0_sy);
    const float32x4_t v_u0_ty = vdupq_n_f32(u0_ty);
    const float32x4_t v_b_wx = vdupq_n_f32(b_wx);
    const float32x4_t v_b_wy = vdupq_n_f32(b_wy);
    const uint32x4_t v_exp_bias = vdupq_n_u32(0x3f800000u);
    const uint32x4_t v_max_lod = vdupq_n_u32(uint32_t(max_lod));
    auto neon_quad_uv_lod = [&](float32x4_t sv, float32x4_t tv, float32x4_t iv,
                                int32_t out_fs[4], int32_t out_ft[4], uint32_t out_lod[4]) {
        const float32x4_t fs = vmulq_f32(sv, iv);
        const float32x4_t ft = vmulq_f32(tv, iv);
        const float32x4_t dx = vmulq_f32(vsubq_f32(v_u0_sx, vmulq_f32(fs, v_b_wx)), iv);
        const float32x4_t tx = vmulq_f32(vsubq_f32(v_u0_tx, vmulq_f32(ft, v_b_wx)), iv);
        const float32x4_t dy = vmulq_f32(vsubq_f32(v_u0_sy, vmulq_f32(fs, v_b_wy)), iv);
        const float32x4_t ty = vmulq_f32(vsubq_f32(v_u0_ty, vmulq_f32(ft, v_b_wy)), iv);
        const float32x4_t xx = vaddq_f32(vmulq_f32(dx, dx), vmulq_f32(tx, tx));
        const float32x4_t yy = vaddq_f32(vmulq_f32(dy, dy), vmulq_f32(ty, ty));
        const float32x4_t meas = vmaxq_f32(xx, yy);
        const uint32x4_t raw = vsubq_u32(vreinterpretq_u32_f32(meas), v_exp_bias);
        const uint32x4_t sign_mask = vreinterpretq_u32_s32(vshrq_n_s32(vreinterpretq_s32_u32(raw), 31));
        const uint32x4_t lod = vminq_u32(vshrq_n_u32(vbicq_u32(raw, sign_mask), 24), v_max_lod);
        vst1q_s32(out_fs, vcvtq_s32_f32(fs));
        vst1q_s32(out_ft, vcvtq_s32_f32(ft));
        vst1q_u32(out_lod, lod);
    };
#endif

    for (int y = hin.y_start; y < hin.y_end;
         ++y, xL += hin.dxl_dy, xR += hin.dxr_dy, zL += hin.dzl_dy, pwL += hin.dpwl_dy) {
        if (y != hin.y_start) { sr += s_dy0; tr += t_dy0; }
        if (num_bands > 1 && ((unsigned(y - band_y0) >> 3u) % unsigned(num_bands)) != unsigned(band)) continue;
        int ixL = java_f2i(xL + 0.999999f), ixR = java_f2i(xR + 0.999999f);
        if (ixL < cl) ixL = cl;
        if (ixR > cr) ixR = cr;
        if (ixL >= ixR) continue;
        const uint32_t row_cwn_before = local_cwn;
        const int index = int(row_base + int64_t(y) * canvas_w) + ixL;
        const int count = ixR - ixL;
        const float diffX = float(ixL) - xL;
        float pw = pwL + diffX * pw_step;
        float inv = fast_recip242_t<true>(pw);
        float z = hin.uses_depth ? ((zL + diffX * z_step) + hin.depth_offset) : -32768.0f;
        float u0s = sr + diffX * s_step0;
        float u0t = tr + diffX * t_step0;
        int16_t* __restrict__ const row_dep = raw_depths + size_t(index);
        int32_t* __restrict__ const row_pix = raw_pixels + size_t(index);

        px += uint64_t(count);
        if (uint64_t(count) > max_count) max_count = uint64_t(count);
        probe.span(uint64_t(count));

        int k = 0;
        while (k < count) {
            const int len = std::min(count - k, 8 - ((ixL + k) & 7));
            const float flen = float(len);
            const float denom = pw * (pw + pw_step * flen);
            float inv_denom = bits_f(int_bits(0x7ef127eau - uint32_t(f_bits(denom))));
            inv_denom = inv_denom * (2.0f - denom * inv_denom);
            const float inv_step = -pw_step * inv_denom;
            const int k_end = k + len;
            ++local_groups;

            const float z_hi = std::fabs(z) + abs_z_step * flen;
            const float inv_hi = std::fabs(inv) + std::fabs(inv_step) * flen;
            const float s_hi = std::fabs(u0s) + abs_u0ds * flen;
            const float t_hi = std::fabs(u0t) + abs_u0dt * flen;
            const bool chunk_safe = deriv_safe &&
                z_hi < 1.0e9f && inv_hi < 1.0e4f &&
                s_hi < 1.0e6f && t_hi < 1.0e6f &&
                (s_hi * inv_hi) < 7.5e6f && (t_hi * inv_hi) < 7.5e6f;

            if (chunk_safe) {
                ++local_fast_groups;
                local_fast_visits += uint32_t(len);
                local_visits += uint32_t(len);
#if defined(__ARM_NEON)
                if (neon_raster_enabled && len == 8 &&
                    std::fabs(inv) > 1.0e-20f && std::fabs(inv + inv_step * 7.0f) > 1.0e-20f) {
                    ++local_neon_chunks;
                    alignas(16) float zbuf[8];
                    zbuf[0] = z;
                    zbuf[1] = zbuf[0] + z_step;
                    zbuf[2] = zbuf[1] + z_step;
                    zbuf[3] = zbuf[2] + z_step;
                    zbuf[4] = zbuf[3] + z_step;
                    zbuf[5] = zbuf[4] + z_step;
                    zbuf[6] = zbuf[5] + z_step;
                    zbuf[7] = zbuf[6] + z_step;
                    const int16x4_t d0 = vmovn_s32(vcvtq_s32_f32(vld1q_f32(zbuf)));
                    const int16x4_t d1 = vmovn_s32(vcvtq_s32_f32(vld1q_f32(zbuf + 4)));
                    const int16x8_t dv = vcombine_s16(d0, d1);
                    const int16x8_t cur_dep = vld1q_s16(row_dep + k);
                    const uint16x8_t pass = vcgeq_s16(cur_dep, dv);
                    const uint32x2_t p0_32 = vreinterpret_u32_u16(vget_low_u16(pass));
                    const uint32x2_t p1_32 = vreinterpret_u32_u16(vget_high_u16(pass));
                    const uint32_t any0 = vget_lane_u32(p0_32, 0) | vget_lane_u32(p0_32, 1);
                    const uint32_t any1 = vget_lane_u32(p1_32, 0) | vget_lane_u32(p1_32, 1);
                    if ((any0 | any1) == 0u) {
                        local_dr += 8u;
                        local_fast_zrej += 8u;
                        for (int j = 0; j < 8; ++j) { u0s += u0ds; u0t += u0dt; }
                        for (int j = 0; j < 7; ++j) { pw += pw_step; inv += inv_step; }
                        z = zbuf[7];
                        k = k_end;
                    } else {
                        if (has_depth_write) vst1q_s16(row_dep + k, vbslq_s16(pass, dv, cur_dep));
                        alignas(16) float sbuf[8], tbuf[8], ibuf[8];
                        alignas(16) uint16_t pbuf[8];
                        vst1q_u16(pbuf, pass);
                        sbuf[0] = u0s; tbuf[0] = u0t; ibuf[0] = inv;
                        for (int j = 1; j < 8; ++j) {
                            sbuf[j] = sbuf[j - 1] + u0ds;
                            tbuf[j] = tbuf[j - 1] + u0dt;
                            ibuf[j] = ibuf[j - 1] + inv_step;
                            pw += pw_step;
                        }
                        u0s = sbuf[7] + u0ds;
                        u0t = tbuf[7] + u0dt;
                        inv = ibuf[7];
                        z = zbuf[7];
                        alignas(16) int32_t fs0[4], ft0[4], fs1[4], ft1[4];
                        alignas(16) uint32_t lod0[4], lod1[4];
                        // Compute BOTH quads' NEON pipelines before reading quad 0 from stack
                        // so Cortex-A9 store-buffer drains without forwarding stalls!
                        if (any0) neon_quad_uv_lod(vld1q_f32(sbuf), vld1q_f32(tbuf), vld1q_f32(ibuf), fs0, ft0, lod0);
                        if (any1) neon_quad_uv_lod(vld1q_f32(sbuf + 4), vld1q_f32(tbuf + 4), vld1q_f32(ibuf + 4), fs1, ft1, lod1);
                        if (any0) {
                            for (int j = 0; j < 4; ++j) {
                                if (pbuf[j]) {
                                    const FastMipLevel& lv = flv[lod0[j]];
                                    const unsigned sh = lv.coord_shift;
                                    const uint32_t isx = uint32_t(sar_i32(fs0[j], sh)) & lv.w_mask;
                                    const uint32_t isy = uint32_t(sar_i32(ft0[j], sh)) & lv.h_mask;
                                    uint32_t pix = uint32_t(lv.pixels[(size_t(isy) << lv.row_shift) + size_t(isx)]);
                                    if ((pix >> 24) == 0u) pix |= 0xff000000u;
                                    row_pix[k + j] = int32_t(pix);
                                    ++local_cwn;
                                    local_p_last = pix;
                                } else {
                                    ++local_dr;
                                    ++local_fast_zrej;
                                }
                            }
                        } else {
                            local_dr += 4u;
                            local_fast_zrej += 4u;
                        }
                        if (any1) {
                            for (int j = 0; j < 4; ++j) {
                                if (pbuf[4 + j]) {
                                    const FastMipLevel& lv = flv[lod1[j]];
                                    const unsigned sh = lv.coord_shift;
                                    const uint32_t isx = uint32_t(sar_i32(fs1[j], sh)) & lv.w_mask;
                                    const uint32_t isy = uint32_t(sar_i32(ft1[j], sh)) & lv.h_mask;
                                    uint32_t pix = uint32_t(lv.pixels[(size_t(isy) << lv.row_shift) + size_t(isx)]);
                                    if ((pix >> 24) == 0u) pix |= 0xff000000u;
                                    row_pix[k + 4 + j] = int32_t(pix);
                                    ++local_cwn;
                                    local_p_last = pix;
                                } else {
                                    ++local_dr;
                                    ++local_fast_zrej;
                                }
                            }
                        } else {
                            local_dr += 4u;
                            local_fast_zrej += 4u;
                        }
                        k = k_end;
                    }
                } else if (neon_raster_enabled && len >= 4 &&
                           std::fabs(inv) > 1.0e-20f && std::fabs(inv + inv_step * 3.0f) > 1.0e-20f) {
                    ++local_neon_chunks;
                    alignas(16) float zbuf[4];
                    zbuf[0] = z; zbuf[1] = zbuf[0] + z_step;
                    zbuf[2] = zbuf[1] + z_step; zbuf[3] = zbuf[2] + z_step;
                    const int16x4_t dv = vmovn_s32(vcvtq_s32_f32(vld1q_f32(zbuf)));
                    const int16x4_t cur_dep = vld1_s16(row_dep + k);
                    const uint16x4_t pass = vcge_s16(cur_dep, dv);
                    const uint32x2_t p32 = vreinterpret_u32_u16(pass);
                    const uint32_t any = vget_lane_u32(p32, 0) | vget_lane_u32(p32, 1);
                    if (any == 0u) {
                        local_dr += 4u;
                        local_fast_zrej += 4u;
                        for (int j = 0; j < 4; ++j) { u0s += u0ds; u0t += u0dt; }
                        for (int j = 0; j < 3; ++j) { pw += pw_step; inv += inv_step; }
                        z = zbuf[3];
                    } else {
                        if (has_depth_write) vst1_s16(row_dep + k, vbsl_s16(pass, dv, cur_dep));
                        alignas(16) float sbuf[4], tbuf[4], ibuf[4];
                        alignas(8) uint16_t pbuf[4];
                        vst1_u16(pbuf, pass);
                        sbuf[0] = u0s; tbuf[0] = u0t; ibuf[0] = inv;
                        for (int j = 1; j < 4; ++j) {
                            sbuf[j] = sbuf[j - 1] + u0ds;
                            tbuf[j] = tbuf[j - 1] + u0dt;
                            ibuf[j] = ibuf[j - 1] + inv_step;
                            pw += pw_step;
                        }
                        u0s = sbuf[3] + u0ds; u0t = tbuf[3] + u0dt; inv = ibuf[3]; z = zbuf[3];
                        alignas(16) int32_t fs0[4], ft0[4];
                        alignas(16) uint32_t lod0[4];
                        neon_quad_uv_lod(vld1q_f32(sbuf), vld1q_f32(tbuf), vld1q_f32(ibuf), fs0, ft0, lod0);
                        for (int j = 0; j < 4; ++j) {
                            if (pbuf[j]) {
                                const FastMipLevel& lv = flv[lod0[j]];
                                const unsigned sh = lv.coord_shift;
                                const uint32_t isx = uint32_t(sar_i32(fs0[j], sh)) & lv.w_mask;
                                const uint32_t isy = uint32_t(sar_i32(ft0[j], sh)) & lv.h_mask;
                                uint32_t pix = uint32_t(lv.pixels[(size_t(isy) << lv.row_shift) + size_t(isx)]);
                                if ((pix >> 24) == 0u) pix |= 0xff000000u;
                                row_pix[k + j] = int32_t(pix);
                                ++local_cwn;
                                local_p_last = pix;
                            } else {
                                ++local_dr;
                                ++local_fast_zrej;
                            }
                        }
                    }
                    k += 4;
                    if (k < k_end) {
                        z += z_step; pw += pw_step; inv += inv_step;
                        for (;;) {
                            const int32_t zi = int32_t(z);
                            const int32_t depth = int32_t((uint32_t(zi) & 0xffffu) ^ 0x8000u) - 0x8000;
                            if (int32_t(row_dep[k]) >= depth) {
                                const float fs = u0s * inv, ft = u0t * inv;
                                const float dx = (u0_sx - fs * b_wx) * inv, tx = (u0_tx - ft * b_wx) * inv;
                                const float dy = (u0_sy - fs * b_wy) * inv, ty = (u0_ty - ft * b_wy) * inv;
                                const float xx = dx * dx + tx * tx, yy = dy * dy + ty * ty;
                                const float measure = xx > yy ? xx : yy;
                                const uint32_t raw = uint32_t(f_bits(measure)) - 0x3f800000u;
                                int lod = int((raw & ~uint32_t(sar_i32(int32_t(raw), 31))) >> 24);
                                if (lod > max_lod) lod = max_lod;
                                const FastMipLevel& lv = flv[lod];
                                const unsigned sh = lv.coord_shift;
                                const uint32_t isx = uint32_t(sar_i32(int32_t(fs), sh)) & lv.w_mask;
                                const uint32_t isy = uint32_t(sar_i32(int32_t(ft), sh)) & lv.h_mask;
                                uint32_t pix = uint32_t(lv.pixels[(size_t(isy) << lv.row_shift) + size_t(isx)]);
                                if ((pix >> 24) == 0u) pix |= 0xff000000u;
                                if (has_depth_write) row_dep[k] = int16_t(depth);
                                row_pix[k] = int32_t(pix);
                                ++local_cwn;
                                local_p_last = pix;
                            } else {
                                ++local_dr;
                                ++local_fast_zrej;
                            }
                            u0s += u0ds; u0t += u0dt;
                            ++k;
                            if (k >= k_end) break;
                            z += z_step; pw += pw_step; inv += inv_step;
                        }
                    }
                } else
#endif
                if (has_depth_write) {
                    for (;;) {
                        const int32_t zi = int32_t(z);
                        const int32_t depth = int32_t((uint32_t(zi) & 0xffffu) ^ 0x8000u) - 0x8000;
                        if (int32_t(row_dep[k]) >= depth) {
                            const float fs = u0s * inv, ft = u0t * inv;
                            const float dx = (u0_sx - fs * b_wx) * inv, tx = (u0_tx - ft * b_wx) * inv;
                            const float dy = (u0_sy - fs * b_wy) * inv, ty = (u0_ty - ft * b_wy) * inv;
                            const float xx = dx * dx + tx * tx, yy = dy * dy + ty * ty;
                            const float measure = xx > yy ? xx : yy;
                            const uint32_t raw = uint32_t(f_bits(measure)) - 0x3f800000u;
                            int lod = int((raw & ~uint32_t(sar_i32(int32_t(raw), 31))) >> 24);
                            if (lod > max_lod) lod = max_lod;
                            const FastMipLevel& lv = flv[lod];
                            const unsigned sh = lv.coord_shift;
                            const uint32_t isx = uint32_t(sar_i32(int32_t(fs), sh)) & lv.w_mask;
                            const uint32_t isy = uint32_t(sar_i32(int32_t(ft), sh)) & lv.h_mask;
                            uint32_t pix = uint32_t(lv.pixels[(size_t(isy) << lv.row_shift) + size_t(isx)]);
                            if ((pix >> 24) == 0u) pix |= 0xff000000u;
                            row_dep[k] = int16_t(depth);
                            row_pix[k] = int32_t(pix);
                            ++local_cwn;
                            local_p_last = pix;
                        } else {
                            ++local_dr;
                            ++local_fast_zrej;
                        }
                        u0s += u0ds; u0t += u0dt;
                        ++k;
                        if (k >= k_end) break;
                        z += z_step; pw += pw_step; inv += inv_step;
                    }
                } else {
                    for (;;) {
                        const int32_t zi = int32_t(z);
                        const int32_t depth = int32_t((uint32_t(zi) & 0xffffu) ^ 0x8000u) - 0x8000;
                        if (int32_t(row_dep[k]) >= depth) {
                            const float fs = u0s * inv, ft = u0t * inv;
                            const float dx = (u0_sx - fs * b_wx) * inv, tx = (u0_tx - ft * b_wx) * inv;
                            const float dy = (u0_sy - fs * b_wy) * inv, ty = (u0_ty - ft * b_wy) * inv;
                            const float xx = dx * dx + tx * tx, yy = dy * dy + ty * ty;
                            const float measure = xx > yy ? xx : yy;
                            const uint32_t raw = uint32_t(f_bits(measure)) - 0x3f800000u;
                            int lod = int((raw & ~uint32_t(sar_i32(int32_t(raw), 31))) >> 24);
                            if (lod > max_lod) lod = max_lod;
                            const FastMipLevel& lv = flv[lod];
                            const unsigned sh = lv.coord_shift;
                            const uint32_t isx = uint32_t(sar_i32(int32_t(fs), sh)) & lv.w_mask;
                            const uint32_t isy = uint32_t(sar_i32(int32_t(ft), sh)) & lv.h_mask;
                            uint32_t pix = uint32_t(lv.pixels[(size_t(isy) << lv.row_shift) + size_t(isx)]);
                            if ((pix >> 24) == 0u) pix |= 0xff000000u;
                            row_pix[k] = int32_t(pix);
                            ++local_cwn;
                            local_p_last = pix;
                        } else {
                            ++local_dr;
                            ++local_fast_zrej;
                        }
                        u0s += u0ds; u0t += u0dt;
                        ++k;
                        if (k >= k_end) break;
                        z += z_step; pw += pw_step; inv += inv_step;
                    }
                }
            } else {
                // Conservative per-pixel checked fallback: preserves exact decline
                // and chunk_visits accounting for extreme/non-finite/overflowing chunks.
                for (;;) {
                    ++local_visits;
                    const int depth = depth_short(z);
                    if (row_dep[k] >= int16_t(depth)) {
                        const float fs = u0s * inv, ft = u0t * inv;
                        if (!bounded(fs) || !bounded(ft)) {
                            p_last = local_p_last;
                            chunk_groups += local_groups;
                            chunk_visits += local_visits;
                            chunk_fast_groups += local_fast_groups;
                            chunk_fast_visits += local_fast_visits;
                            chunk_fast_zrejects += local_fast_zrej;
                            neon_chunks += local_neon_chunks;
                            return false;
                        }
                        const float dx = (u0_sx - fs * b_wx) * inv, tx = (u0_tx - ft * b_wx) * inv;
                        const float dy = (u0_sy - fs * b_wy) * inv, ty = (u0_ty - ft * b_wy) * inv;
                        const float xx = dx * dx + tx * tx, yy = dy * dy + ty * ty;
                        const float measure = xx > yy ? xx : yy;
                        if (!std::isfinite(measure)) {
                            p_last = local_p_last;
                            chunk_groups += local_groups;
                            chunk_visits += local_visits;
                            chunk_fast_groups += local_fast_groups;
                            chunk_fast_visits += local_fast_visits;
                            chunk_fast_zrejects += local_fast_zrej;
                            neon_chunks += local_neon_chunks;
                            return false;
                        }
                        const uint32_t raw = uint32_t(f_bits(measure)) - 0x3f800000u;
                        int lod = int((raw & ~uint32_t(sar_i32(int32_t(raw), 31))) >> 24);
                        if (lod < 0) {
                            p_last = local_p_last;
                            chunk_groups += local_groups;
                            chunk_visits += local_visits;
                            chunk_fast_groups += local_fast_groups;
                            chunk_fast_visits += local_fast_visits;
                            chunk_fast_zrejects += local_fast_zrej;
                            neon_chunks += local_neon_chunks;
                            return false;
                        }
                        if (lod > max_lod) lod = max_lod;
                        const FastMipLevel& lv = flv[lod];
                        const unsigned sh = lv.coord_shift;
                        const uint32_t isx = uint32_t(sar_i32(int32_t(fs), sh)) & lv.w_mask;
                        const uint32_t isy = uint32_t(sar_i32(int32_t(ft), sh)) & lv.h_mask;
                        uint32_t pix = uint32_t(lv.pixels[(size_t(isy) << lv.row_shift) + size_t(isx)]);
                        if ((pix >> 24) == 0u) pix |= 0xff000000u;
                        if (has_depth_write) row_dep[k] = int16_t(depth);
                        row_pix[k] = int32_t(pix);
                        ++local_cwn;
                        local_p_last = pix;
                    } else {
                        ++local_dr;
                    }
                    u0s += u0ds; u0t += u0dt;
                    if (!std::isfinite(u0s) || !std::isfinite(u0t)) {
                        p_last = local_p_last;
                        chunk_groups += local_groups;
                        chunk_visits += local_visits;
                        chunk_fast_groups += local_fast_groups;
                        chunk_fast_visits += local_fast_visits;
                        chunk_fast_zrejects += local_fast_zrej;
                        neon_chunks += local_neon_chunks;
                        return false;
                    }
                    ++k;
                    if (k >= k_end) break;
                    z += z_step; pw += pw_step; inv += inv_step;
                }
            }
            if (k < count) { z += z_step; pw += pw_step; inv += inv_step; }
        }
        if (bstats && local_cwn != row_cwn_before) {
            bstats->last_write_seq = half_seq_base | uint64_t(uint32_t(y));
            bstats->last_p = local_p_last;
        }
    }

    p_last = local_p_last;
    if (bstats) {
        bstats->groups += local_groups;
        bstats->visits += local_visits;
        bstats->fast_groups += local_fast_groups;
        bstats->fast_visits += local_fast_visits;
        bstats->fast_zrej += local_fast_zrej;
        bstats->neon_c += local_neon_chunks;
        bstats->dr += local_dr;
        bstats->cwn += local_cwn;
        return true;
    }
    chunk_groups += local_groups;
    chunk_visits += local_visits;
    chunk_fast_groups += local_fast_groups;
    chunk_fast_visits += local_fast_visits;
    chunk_fast_zrejects += local_fast_zrej;
    neon_chunks += local_neon_chunks;
    dr += local_dr;
    tsn += local_cwn;
    msn += local_cwn;
    cwn += local_cwn;
    if (has_depth_write) dwn += local_cwn;
    return true;
}

// P1 (00.85): Shaded/modulated/clamped/blended POT mip-nearest 1-tex kernel.
// Shares exact IEEE-754 UV+LOD math and NEON quad Early-Z/LOD pipeline with
// run_half_mip_pot_fast while supporting Gouraud vertex colors (has_colors),
// POT_REPEAT/CLAMP wrapping (wrapper 1..2), all Texture2D blenders (0..10,
// fast-inlining REPLACE/MODULATE_RGBA/MODULATE_RGB), currAlphaFactor (0..256),
// and CompositingMode blenders (0..5, fast-inlining REPLACE/ALPHA) when
// alpha_threshold == 0, !fog, !dither. Eliminates mid-frame QueueBatch splits
// and PackedRect backups on lit MorphingMesh / modulated / alpha submeshes.
template <typename UnitT>
#if defined(__GNUC__)
[[gnu::noinline]]
#endif
static bool run_half_mip_pot_general(
    const HalfIn& hin, int canvas_w, int cl, int cr, int64_t row_base,
    int32_t* __restrict__ raw_pixels, int16_t* __restrict__ raw_depths,
    bool has_depth_write, bool has_colors, int comp, int alpha_factor,
    float anchor_x, float anchor_y, uint32_t anchor_color,
    const float step_x[4], const float step_y[4],
    float s_row0, float t_row0, float s_dy0, float t_dy0,
    float s_step0, float t_step0, const UnitT& u0, float b_wx, float b_wy,
    uint32_t& p_last, uint64_t& dr, uint64_t& tsn, uint64_t& msn,
    uint64_t& cwn, uint64_t& dwn, uint64_t& px, uint64_t& max_count,
    m3g_p1b::Invocation& probe,
    int band = 0, int num_bands = 1, int band_y0 = 0,
    uint64_t half_seq_base = 0, BandStats* bstats = nullptr) {
    const int u0_lcnt = u0.level_count;
    const int u0_bshift = u0.base.shift;
    FastMipLevel flv[12];
    for (int j = 0; j < u0_lcnt; ++j) {
        const auto& lv = u0.levels[j];
        flv[j].pixels = lv.raw_pixels;
        flv[j].w_mask = uint32_t(lv.w - 1);
        flv[j].h_mask = uint32_t(lv.h - 1);
        flv[j].row_shift = uint16_t(lv.shift);
        flv[j].coord_shift = uint16_t(u0_bshift - lv.shift);
    }
    const bool wrap_pot_repeat = (u0.sampler.wrapper == 1);
    const int tex_blend = u0.sampler.blend;
    const uint32_t def_color = uint32_t(hin.def_color);
    uint32_t step_c[4] = {};
    if (has_colors) {
        for (int c = 0; c < 4; ++c)
            step_c[c] = uint32_t(java_f2i(step_x[c] * 65536.0f));
    }
    const float z_step = hin.z_step, pw_step = hin.pw_step;
    const float u0ds = u0.ds, u0dt = u0.dt;
    const float u0_sx = u0.sx, u0_tx = u0.tx, u0_sy = u0.sy, u0_ty = u0.ty;
    const bool deriv_safe =
        std::fabs(u0_sx) < 1.0e7f && std::fabs(u0_tx) < 1.0e7f &&
        std::fabs(u0_sy) < 1.0e7f && std::fabs(u0_ty) < 1.0e7f &&
        std::fabs(b_wx) < 1.0e5f && std::fabs(b_wy) < 1.0e5f &&
        std::fabs(u0ds) < 1.0e6f && std::fabs(u0dt) < 1.0e6f &&
        std::fabs(z_step) < 1.0e8f;
    const float abs_z_step = std::fabs(z_step);
    const float abs_u0ds = std::fabs(u0ds);
    const float abs_u0dt = std::fabs(u0dt);
    const int max_lod = u0_lcnt - 1;

    float xL = hin.xl, xR = hin.xr, zL = hin.zl, pwL = hin.pwl;
    float sr = s_row0, tr = t_row0;
    uint32_t local_p_last = p_last;
    uint32_t local_cwn = 0, local_dr = 0;
    uint32_t local_groups = 0, local_visits = 0;
    uint32_t local_fast_groups = 0, local_fast_visits = 0, local_fast_zrej = 0;
    uint32_t local_neon_chunks = 0;

    auto shade_and_store = [&](int32_t* __restrict__ rpix, int pos, int32_t fs_i, int32_t ft_i,
                               uint32_t lod_u, uint32_t colors[4]) {
        uint32_t p = has_colors
            ? ((((colors[0] >> 16) & 255u) << 24) | (((colors[1] >> 16) & 255u) << 16) |
               (((colors[2] >> 16) & 255u) << 8)  | ((colors[3] >> 16) & 255u))
            : def_color;
        if (has_colors) {
            colors[0] += step_c[0]; colors[1] += step_c[1];
            colors[2] += step_c[2]; colors[3] += step_c[3];
        }
        const FastMipLevel& lv = flv[lod_u];
        const unsigned sh = lv.coord_shift;
        const int32_t sx_i = sar_i32(fs_i, sh);
        const int32_t sy_i = sar_i32(ft_i, sh);
        uint32_t isx, isy;
        if (wrap_pot_repeat) {
            isx = uint32_t(sx_i) & lv.w_mask;
            isy = uint32_t(sy_i) & lv.h_mask;
        } else {
            isx = sx_i < 0 ? 0u : (uint32_t(sx_i) >= lv.w_mask ? lv.w_mask : uint32_t(sx_i));
            isy = sy_i < 0 ? 0u : (uint32_t(sy_i) >= lv.h_mask ? lv.h_mask : uint32_t(sy_i));
        }
        const uint32_t fg = uint32_t(lv.pixels[(size_t(isy) << lv.row_shift) + size_t(isx)]);
        if (tex_blend == 0) {
            p = fg;
        } else if (tex_blend == 9) {
            const int ba = int(p >> 24), fa = int(fg >> 24);
            const uint32_t a = uint32_t((ba * fa + ba) >> 8) << 24;
            const uint32_t r = uint32_t((int((p >> 16) & 255u) * int((fg >> 16) & 255u) + 128) >> 8) << 16;
            const uint32_t g2 = uint32_t((int((p >> 8) & 255u) * int((fg >> 8) & 255u) + 128) >> 8) << 8;
            const uint32_t b2 = uint32_t((int(p & 255u) * int(fg & 255u) + 128) >> 8);
            p = a | r | g2 | b2;
        } else if (tex_blend == 10) {
            const uint32_t r = uint32_t((int((p >> 16) & 255u) * int((fg >> 16) & 255u)) >> 8) << 16;
            const uint32_t g2 = uint32_t((int((p >> 8) & 255u) * int((fg >> 8) & 255u)) >> 8) << 8;
            const uint32_t b2 = uint32_t((int(p & 255u) * int(fg & 255u)) >> 8);
            p = (p & 0xff000000u) | r | g2 | b2;
        } else {
            p = m3g_texture238::blend(p, fg, u0.sampler);
        }
        const int alpha = int(((p >> 24) * uint32_t(alpha_factor)) >> 8);
        if (alpha == 0) p |= 0xff000000u;
        if (comp == 0) {
            rpix[pos] = int32_t(p);
        } else if (comp == 1) {
            if (alpha >= 255) {
                rpix[pos] = int32_t(p);
            } else if (alpha > 0) {
                const uint32_t bg = uint32_t(rpix[pos]);
                const uint32_t inv_a = uint32_t(255 - alpha);
                const uint32_t rb = (((p & 0x00ff00ffu) * uint32_t(alpha) + (bg & 0x00ff00ffu) * inv_a) >> 8) & 0x00ff00ffu;
                const uint32_t g2 = ((((p >> 8) & 255u) * uint32_t(alpha) + ((bg >> 8) & 255u) * inv_a) >> 8) & 255u;
                const uint32_t a2 = uint32_t(alpha) + (((bg >> 24) * inv_a) >> 8);
                rpix[pos] = int32_t((a2 << 24) | (g2 << 8) | rb);
            }
        } else {
            rpix[pos] = int32_t(m3g_span239::composite(uint32_t(rpix[pos]), p, alpha, comp));
        }
        ++local_cwn;
        local_p_last = p;
    };

#if defined(__ARM_NEON)
    const float32x4_t v_u0_sx = vdupq_n_f32(u0_sx);
    const float32x4_t v_u0_tx = vdupq_n_f32(u0_tx);
    const float32x4_t v_u0_sy = vdupq_n_f32(u0_sy);
    const float32x4_t v_u0_ty = vdupq_n_f32(u0_ty);
    const float32x4_t v_b_wx = vdupq_n_f32(b_wx);
    const float32x4_t v_b_wy = vdupq_n_f32(b_wy);
    const uint32x4_t v_exp_bias = vdupq_n_u32(0x3f800000u);
    const uint32x4_t v_max_lod = vdupq_n_u32(uint32_t(max_lod));
    auto neon_quad_uv_lod = [&](float32x4_t sv, float32x4_t tv, float32x4_t iv,
                                int32_t out_fs[4], int32_t out_ft[4], uint32_t out_lod[4]) {
        const float32x4_t fs = vmulq_f32(sv, iv);
        const float32x4_t ft = vmulq_f32(tv, iv);
        const float32x4_t dx = vmulq_f32(vsubq_f32(v_u0_sx, vmulq_f32(fs, v_b_wx)), iv);
        const float32x4_t tx = vmulq_f32(vsubq_f32(v_u0_tx, vmulq_f32(ft, v_b_wx)), iv);
        const float32x4_t dy = vmulq_f32(vsubq_f32(v_u0_sy, vmulq_f32(fs, v_b_wy)), iv);
        const float32x4_t ty = vmulq_f32(vsubq_f32(v_u0_ty, vmulq_f32(ft, v_b_wy)), iv);
        const float32x4_t xx = vaddq_f32(vmulq_f32(dx, dx), vmulq_f32(tx, tx));
        const float32x4_t yy = vaddq_f32(vmulq_f32(dy, dy), vmulq_f32(ty, ty));
        const float32x4_t meas = vmaxq_f32(xx, yy);
        const uint32x4_t raw = vsubq_u32(vreinterpretq_u32_f32(meas), v_exp_bias);
        const uint32x4_t sign_mask = vreinterpretq_u32_s32(vshrq_n_s32(vreinterpretq_s32_u32(raw), 31));
        const uint32x4_t lod = vminq_u32(vshrq_n_u32(vbicq_u32(raw, sign_mask), 24), v_max_lod);
        vst1q_s32(out_fs, vcvtq_s32_f32(fs));
        vst1q_s32(out_ft, vcvtq_s32_f32(ft));
        vst1q_u32(out_lod, lod);
    };
#endif

    for (int y = hin.y_start; y < hin.y_end;
         ++y, xL += hin.dxl_dy, xR += hin.dxr_dy, zL += hin.dzl_dy, pwL += hin.dpwl_dy) {
        if (y != hin.y_start) { sr += s_dy0; tr += t_dy0; }
        if (num_bands > 1 && ((unsigned(y - band_y0) >> 3u) % unsigned(num_bands)) != unsigned(band)) continue;
        int ixL = java_f2i(xL + 0.999999f), ixR = java_f2i(xR + 0.999999f);
        if (ixL < cl) ixL = cl;
        if (ixR > cr) ixR = cr;
        if (ixL >= ixR) continue;
        uint32_t colors[4] = {};
        if (has_colors) {
            const float dx = float(ixL) - anchor_x, dyv = float(y) - anchor_y;
            const unsigned sh[4] = {24u, 16u, 8u, 0u};
            for (int c = 0; c < 4; ++c)
                colors[c] = uint32_t(java_f2i(((float(uint32_t(anchor_color >> sh[c]) & 255u) + (dx * step_x[c])) + (dyv * step_y[c])) * 65536.0f));
        }
        const uint32_t row_cwn_before = local_cwn;
        const int index = int(row_base + int64_t(y) * canvas_w) + ixL;
        const int count = ixR - ixL;
        const float diffX = float(ixL) - xL;
        float pw = pwL + diffX * pw_step;
        float inv = fast_recip242_t<true>(pw);
        float z = hin.uses_depth ? ((zL + diffX * z_step) + hin.depth_offset) : -32768.0f;
        float u0s = sr + diffX * s_step0;
        float u0t = tr + diffX * t_step0;
        int16_t* __restrict__ const row_dep = raw_depths + size_t(index);
        int32_t* __restrict__ const row_pix = raw_pixels + size_t(index);

        px += uint64_t(count);
        if (uint64_t(count) > max_count) max_count = uint64_t(count);
        probe.span(uint64_t(count));

        int k = 0;
        while (k < count) {
            const int len = std::min(count - k, 8 - ((ixL + k) & 7));
            const float flen = float(len);
            const float denom = pw * (pw + pw_step * flen);
            float inv_denom = bits_f(int_bits(0x7ef127eau - uint32_t(f_bits(denom))));
            inv_denom = inv_denom * (2.0f - denom * inv_denom);
            const float inv_step = -pw_step * inv_denom;
            const int k_end = k + len;
            ++local_groups;

            const float z_hi = std::fabs(z) + abs_z_step * flen;
            const float inv_hi = std::fabs(inv) + std::fabs(inv_step) * flen;
            const float s_hi = std::fabs(u0s) + abs_u0ds * flen;
            const float t_hi = std::fabs(u0t) + abs_u0dt * flen;
            const bool chunk_safe = deriv_safe &&
                z_hi < 1.0e9f && inv_hi < 1.0e4f &&
                s_hi < 1.0e6f && t_hi < 1.0e6f &&
                (s_hi * inv_hi) < 7.5e6f && (t_hi * inv_hi) < 7.5e6f;

            if (chunk_safe) {
                ++local_fast_groups;
                local_fast_visits += uint32_t(len);
                local_visits += uint32_t(len);
#if defined(__ARM_NEON)
                if (neon_raster_enabled && len == 8 &&
                    std::fabs(inv) > 1.0e-20f && std::fabs(inv + inv_step * 7.0f) > 1.0e-20f) {
                    ++local_neon_chunks;
                    alignas(16) float zbuf[8];
                    zbuf[0] = z;
                    for (int j = 1; j < 8; ++j) zbuf[j] = zbuf[j - 1] + z_step;
                    const int16x4_t d0 = vmovn_s32(vcvtq_s32_f32(vld1q_f32(zbuf)));
                    const int16x4_t d1 = vmovn_s32(vcvtq_s32_f32(vld1q_f32(zbuf + 4)));
                    const int16x8_t dv = vcombine_s16(d0, d1);
                    const int16x8_t cur_dep = vld1q_s16(row_dep + k);
                    const uint16x8_t pass = vcgeq_s16(cur_dep, dv);
                    const uint32x2_t p0_32 = vreinterpret_u32_u16(vget_low_u16(pass));
                    const uint32x2_t p1_32 = vreinterpret_u32_u16(vget_high_u16(pass));
                    const uint32_t any0 = vget_lane_u32(p0_32, 0) | vget_lane_u32(p0_32, 1);
                    const uint32_t any1 = vget_lane_u32(p1_32, 0) | vget_lane_u32(p1_32, 1);
                    if ((any0 | any1) == 0u) {
                        local_dr += 8u;
                        local_fast_zrej += 8u;
                        if (has_colors) for (int c = 0; c < 4; ++c) colors[c] += 8u * step_c[c];
                        for (int j = 0; j < 8; ++j) { u0s += u0ds; u0t += u0dt; }
                        for (int j = 0; j < 7; ++j) { pw += pw_step; inv += inv_step; }
                        z = zbuf[7];
                        k = k_end;
                    } else {
                        if (has_depth_write) vst1q_s16(row_dep + k, vbslq_s16(pass, dv, cur_dep));
                        alignas(16) float sbuf[8], tbuf[8], ibuf[8];
                        alignas(16) uint16_t pbuf[8];
                        vst1q_u16(pbuf, pass);
                        sbuf[0] = u0s; tbuf[0] = u0t; ibuf[0] = inv;
                        for (int j = 1; j < 8; ++j) {
                            sbuf[j] = sbuf[j - 1] + u0ds;
                            tbuf[j] = tbuf[j - 1] + u0dt;
                            ibuf[j] = ibuf[j - 1] + inv_step;
                            pw += pw_step;
                        }
                        u0s = sbuf[7] + u0ds;
                        u0t = tbuf[7] + u0dt;
                        inv = ibuf[7];
                        z = zbuf[7];
                        alignas(16) int32_t fs0[4], ft0[4], fs1[4], ft1[4];
                        alignas(16) uint32_t lod0[4], lod1[4];
                        if (any0) neon_quad_uv_lod(vld1q_f32(sbuf), vld1q_f32(tbuf), vld1q_f32(ibuf), fs0, ft0, lod0);
                        if (any1) neon_quad_uv_lod(vld1q_f32(sbuf + 4), vld1q_f32(tbuf + 4), vld1q_f32(ibuf + 4), fs1, ft1, lod1);
                        if (any0) {
                            for (int j = 0; j < 4; ++j) {
                                if (pbuf[j]) {
                                    shade_and_store(row_pix, k + j, fs0[j], ft0[j], lod0[j], colors);
                                } else {
                                    if (has_colors) for (int c = 0; c < 4; ++c) colors[c] += step_c[c];
                                    ++local_dr;
                                    ++local_fast_zrej;
                                }
                            }
                        } else {
                            if (has_colors) for (int c = 0; c < 4; ++c) colors[c] += 4u * step_c[c];
                            local_dr += 4u;
                            local_fast_zrej += 4u;
                        }
                        if (any1) {
                            for (int j = 0; j < 4; ++j) {
                                if (pbuf[4 + j]) {
                                    shade_and_store(row_pix, k + 4 + j, fs1[j], ft1[j], lod1[j], colors);
                                } else {
                                    if (has_colors) for (int c = 0; c < 4; ++c) colors[c] += step_c[c];
                                    ++local_dr;
                                    ++local_fast_zrej;
                                }
                            }
                        } else {
                            if (has_colors) for (int c = 0; c < 4; ++c) colors[c] += 4u * step_c[c];
                            local_dr += 4u;
                            local_fast_zrej += 4u;
                        }
                        k = k_end;
                    }
                } else if (neon_raster_enabled && len >= 4 &&
                           std::fabs(inv) > 1.0e-20f && std::fabs(inv + inv_step * 3.0f) > 1.0e-20f) {
                    ++local_neon_chunks;
                    alignas(16) float zbuf[4];
                    zbuf[0] = z; zbuf[1] = zbuf[0] + z_step;
                    zbuf[2] = zbuf[1] + z_step; zbuf[3] = zbuf[2] + z_step;
                    const int16x4_t dv = vmovn_s32(vcvtq_s32_f32(vld1q_f32(zbuf)));
                    const int16x4_t cur_dep = vld1_s16(row_dep + k);
                    const uint16x4_t pass = vcge_s16(cur_dep, dv);
                    const uint32x2_t p32 = vreinterpret_u32_u16(pass);
                    const uint32_t any = vget_lane_u32(p32, 0) | vget_lane_u32(p32, 1);
                    if (any == 0u) {
                        local_dr += 4u;
                        local_fast_zrej += 4u;
                        if (has_colors) for (int c = 0; c < 4; ++c) colors[c] += 4u * step_c[c];
                        for (int j = 0; j < 4; ++j) { u0s += u0ds; u0t += u0dt; }
                        for (int j = 0; j < 3; ++j) { pw += pw_step; inv += inv_step; }
                        z = zbuf[3];
                    } else {
                        if (has_depth_write) vst1_s16(row_dep + k, vbsl_s16(pass, dv, cur_dep));
                        alignas(16) float sbuf[4], tbuf[4], ibuf[4];
                        alignas(8) uint16_t pbuf[4];
                        vst1_u16(pbuf, pass);
                        sbuf[0] = u0s; tbuf[0] = u0t; ibuf[0] = inv;
                        for (int j = 1; j < 4; ++j) {
                            sbuf[j] = sbuf[j - 1] + u0ds;
                            tbuf[j] = tbuf[j - 1] + u0dt;
                            ibuf[j] = ibuf[j - 1] + inv_step;
                            pw += pw_step;
                        }
                        u0s = sbuf[3] + u0ds; u0t = tbuf[3] + u0dt; inv = ibuf[3]; z = zbuf[3];
                        alignas(16) int32_t fs0[4], ft0[4];
                        alignas(16) uint32_t lod0[4];
                        neon_quad_uv_lod(vld1q_f32(sbuf), vld1q_f32(tbuf), vld1q_f32(ibuf), fs0, ft0, lod0);
                        for (int j = 0; j < 4; ++j) {
                            if (pbuf[j]) {
                                shade_and_store(row_pix, k + j, fs0[j], ft0[j], lod0[j], colors);
                            } else {
                                if (has_colors) for (int c = 0; c < 4; ++c) colors[c] += step_c[c];
                                ++local_dr;
                                ++local_fast_zrej;
                            }
                        }
                    }
                    k += 4;
                    if (k < k_end) {
                        z += z_step; pw += pw_step; inv += inv_step;
                        for (;;) {
                            const int32_t zi = int32_t(z);
                            const int32_t depth = int32_t((uint32_t(zi) & 0xffffu) ^ 0x8000u) - 0x8000;
                            if (int32_t(row_dep[k]) >= depth) {
                                const float fs = u0s * inv, ft = u0t * inv;
                                const float dx = (u0_sx - fs * b_wx) * inv, tx = (u0_tx - ft * b_wx) * inv;
                                const float dy = (u0_sy - fs * b_wy) * inv, ty = (u0_ty - ft * b_wy) * inv;
                                const float xx = dx * dx + tx * tx, yy = dy * dy + ty * ty;
                                const float measure = xx > yy ? xx : yy;
                                const uint32_t raw = uint32_t(f_bits(measure)) - 0x3f800000u;
                                int lod = int((raw & ~uint32_t(sar_i32(int32_t(raw), 31))) >> 24);
                                if (lod > max_lod) lod = max_lod;
                                if (has_depth_write) row_dep[k] = int16_t(depth);
                                shade_and_store(row_pix, k, int32_t(fs), int32_t(ft), uint32_t(lod), colors);
                            } else {
                                if (has_colors) for (int c = 0; c < 4; ++c) colors[c] += step_c[c];
                                ++local_dr;
                                ++local_fast_zrej;
                            }
                            u0s += u0ds; u0t += u0dt;
                            ++k;
                            if (k >= k_end) break;
                            z += z_step; pw += pw_step; inv += inv_step;
                        }
                    }
                } else
#endif
                {
                    for (;;) {
                        const int32_t zi = int32_t(z);
                        const int32_t depth = int32_t((uint32_t(zi) & 0xffffu) ^ 0x8000u) - 0x8000;
                        if (int32_t(row_dep[k]) >= depth) {
                            const float fs = u0s * inv, ft = u0t * inv;
                            const float dx = (u0_sx - fs * b_wx) * inv, tx = (u0_tx - ft * b_wx) * inv;
                            const float dy = (u0_sy - fs * b_wy) * inv, ty = (u0_ty - ft * b_wy) * inv;
                            const float xx = dx * dx + tx * tx, yy = dy * dy + ty * ty;
                            const float measure = xx > yy ? xx : yy;
                            const uint32_t raw = uint32_t(f_bits(measure)) - 0x3f800000u;
                            int lod = int((raw & ~uint32_t(sar_i32(int32_t(raw), 31))) >> 24);
                            if (lod > max_lod) lod = max_lod;
                            if (has_depth_write) row_dep[k] = int16_t(depth);
                            shade_and_store(row_pix, k, int32_t(fs), int32_t(ft), uint32_t(lod), colors);
                        } else {
                            if (has_colors) for (int c = 0; c < 4; ++c) colors[c] += step_c[c];
                            ++local_dr;
                            ++local_fast_zrej;
                        }
                        u0s += u0ds; u0t += u0dt;
                        ++k;
                        if (k >= k_end) break;
                        z += z_step; pw += pw_step; inv += inv_step;
                    }
                }
            } else {
                for (;;) {
                    ++local_visits;
                    const int depth = depth_short(z);
                    if (row_dep[k] >= int16_t(depth)) {
                        const float fs = u0s * inv, ft = u0t * inv;
                        if (!bounded(fs) || !bounded(ft)) {
                            p_last = local_p_last;
                            chunk_groups += local_groups;
                            chunk_visits += local_visits;
                            chunk_fast_groups += local_fast_groups;
                            chunk_fast_visits += local_fast_visits;
                            chunk_fast_zrejects += local_fast_zrej;
                            neon_chunks += local_neon_chunks;
                            return false;
                        }
                        const float dx = (u0_sx - fs * b_wx) * inv, tx = (u0_tx - ft * b_wx) * inv;
                        const float dy = (u0_sy - fs * b_wy) * inv, ty = (u0_ty - ft * b_wy) * inv;
                        const float xx = dx * dx + tx * tx, yy = dy * dy + ty * ty;
                        const float measure = xx > yy ? xx : yy;
                        if (!std::isfinite(measure)) {
                            p_last = local_p_last;
                            chunk_groups += local_groups;
                            chunk_visits += local_visits;
                            chunk_fast_groups += local_fast_groups;
                            chunk_fast_visits += local_fast_visits;
                            chunk_fast_zrejects += local_fast_zrej;
                            neon_chunks += local_neon_chunks;
                            return false;
                        }
                        const uint32_t raw = uint32_t(f_bits(measure)) - 0x3f800000u;
                        int lod = int((raw & ~uint32_t(sar_i32(int32_t(raw), 31))) >> 24);
                        if (lod < 0) {
                            p_last = local_p_last;
                            chunk_groups += local_groups;
                            chunk_visits += local_visits;
                            chunk_fast_groups += local_fast_groups;
                            chunk_fast_visits += local_fast_visits;
                            chunk_fast_zrejects += local_fast_zrej;
                            neon_chunks += local_neon_chunks;
                            return false;
                        }
                        if (lod > max_lod) lod = max_lod;
                        if (has_depth_write) row_dep[k] = int16_t(depth);
                        shade_and_store(row_pix, k, int32_t(fs), int32_t(ft), uint32_t(lod), colors);
                    } else {
                        if (has_colors) for (int c = 0; c < 4; ++c) colors[c] += step_c[c];
                        ++local_dr;
                    }
                    u0s += u0ds; u0t += u0dt;
                    if (!std::isfinite(u0s) || !std::isfinite(u0t)) {
                        p_last = local_p_last;
                        chunk_groups += local_groups;
                        chunk_visits += local_visits;
                        chunk_fast_groups += local_fast_groups;
                        chunk_fast_visits += local_fast_visits;
                        chunk_fast_zrejects += local_fast_zrej;
                        neon_chunks += local_neon_chunks;
                        return false;
                    }
                    ++k;
                    if (k >= k_end) break;
                    z += z_step; pw += pw_step; inv += inv_step;
                }
            }
            if (k < count) { z += z_step; pw += pw_step; inv += inv_step; }
        }
        if (bstats && local_cwn != row_cwn_before) {
            bstats->last_write_seq = half_seq_base | uint64_t(uint32_t(y));
            bstats->last_p = local_p_last;
        }
    }

    p_last = local_p_last;
    if (bstats) {
        bstats->groups += local_groups;
        bstats->visits += local_visits;
        bstats->fast_groups += local_fast_groups;
        bstats->fast_visits += local_fast_visits;
        bstats->fast_zrej += local_fast_zrej;
        bstats->neon_c += local_neon_chunks;
        bstats->dr += local_dr;
        bstats->cwn += local_cwn;
        return true;
    }
    chunk_groups += local_groups;
    chunk_visits += local_visits;
    chunk_fast_groups += local_fast_groups;
    chunk_fast_visits += local_fast_visits;
    chunk_fast_zrejects += local_fast_zrej;
    neon_chunks += local_neon_chunks;
    dr += local_dr;
    tsn += local_cwn;
    msn += local_cwn;
    cwn += local_cwn;
    if (has_depth_write) dwn += local_cwn;
    return true;
}

// 1 = drawn (probe counted success), 0 = pre-probe fallback (no state touched),
// -1 = post-probe decline (probe counted decline, identical to draw_half's).
template <bool Plain>
#if defined(__GNUC__)
[[gnu::noinline]]
#endif
static int run_half_impl(int g,int cid,int tri,const HalfIn& hin,const BatchParams* bp,bool dry=false){
    using m3g_texture238::add_t;
    using m3g_texture238::sub_t;
    using m3g_texture238::mul_t;
    if(!VMS_RS(g_m3g_row240_enabled))return 0; // disabled: old body counts the bypass
    if(hin.y_start<0||hin.y_end>1024||hin.y_start>hin.y_end||hin.flags<0||(hin.flags&~63))return 0;
    const int flags=hin.flags;
    int canvas_w=0,ox=0,oy=0,vx=0,vy=0,cl=0,cr=0;
    int alpha_factor=0,comp=0,tex=0;
    float inv_span[9]={};
    Value* paint=nullptr;
    ArrayStorage* pixels=nullptr;
    ArrayStorage* depths=nullptr;
    if(bp){
        canvas_w=bp->canvas_w;ox=bp->ox;oy=bp->oy;vx=bp->vx;vy=bp->vy;cl=bp->cl;cr=bp->cr;
        alpha_factor=bp->alpha_factor;comp=bp->comp;tex=1;
        for(int i=0;i<9;++i)inv_span[i]=bp->inv_span[i];
        paint=bp->paint;
    }else{
        if(!exact_class(g,"javax/microedition/m3g/Graphics3D"))return 0;
        if(!m3g_int(g,"canvasWidth","I",canvas_w)||!m3g_int(g,"originX","I",ox)||!m3g_int(g,"originY","I",oy)||
           !m3g_int(g,"viewx","I",vx)||!m3g_int(g,"viewy","I",vy)||
           !m3g_int(g,"viewClipL","I",cl)||!m3g_int(g,"viewClipR","I",cr))return 0;
        paint=stat(cid,1,"paintPixel","I");
        if(!paint)return 0;
        if(hin.perspective){
            auto* table=stat(cid,19,"INV_SPAN_TABLE","[F");
            auto* values=table?m3g_array(table->ref,"[F",9):nullptr;
            if(!values)return 0;
            for(int i=1;i<=8;++i)inv_span[i]=bits_f(values->get(i).i);
        }
        if(!m3g_int(g,"currAlphaFactor","I",alpha_factor))return 0;
        const char* cn[]={"ALPHA","ALPHA_ADD","MODULATE","MODULATE_X2","PASSTHROUGH"};
        comp=kind(m3g_ref(g,"compBlender","Ljavax/microedition/m3g/Graphics3DPipelines$CompositingBlender;"),"javax/microedition/m3g/Graphics3DPipelines$CompositingBlenders","Ljavax/microedition/m3g/Graphics3DPipelines$CompositingBlender;",cn,5);
        const char* tn[]={"NO_UNIT","SINGLE_UNIT","MULTI_UNIT"};
        tex=kind(m3g_ref(g,"texMode","Ljavax/microedition/m3g/Graphics3D$TexturingMode;"),"javax/microedition/m3g/Graphics3D$TexturingModes","Ljavax/microedition/m3g/Graphics3D$TexturingMode;",tn,3);
    }
    if(canvas_w<1||canvas_w>MaxPixels||cl<0||cr>canvas_w||cl>=cr)return 0;
    const int64_t row0=int64_t(oy)+int64_t(vy)+int64_t(hin.y_start);
    const int64_t row1=hin.y_end>hin.y_start?(int64_t(oy)+int64_t(vy)+int64_t(hin.y_end)-1):row0;
    const int64_t col0=int64_t(ox)+int64_t(vx)+int64_t(cl);
    const int64_t col1=int64_t(ox)+int64_t(vx)+int64_t(cr);
    const int64_t first_idx=row0*int64_t(canvas_w)+col0;
    const int64_t last_idx=row1*int64_t(canvas_w)+col1;
    if(row0<0||col0<0||first_idx<0||last_idx<0||first_idx>last_idx||last_idx>=int64_t(MaxPixels)*1024)return 0;
    if(bp){
        pixels=m3g_array(bp->raster_ref,"[I",size_t(last_idx)+1);
        depths=m3g_array(bp->depth_ref,"[S",size_t(last_idx)+1);
    }else{
        pixels=m3g_array(m3g_ref(g,"rasterData","[I"),"[I",size_t(last_idx)+1);
        depths=m3g_array(m3g_ref(g,"depthBuffer","[S"),"[S",size_t(last_idx)+1);
    }
    if(!pixels||!depths)return 0;
    if(alpha_factor<0||alpha_factor>256)return 0;
    if(comp<0||tex<=0)return 0;
    float s_row[MaxUnits]={},t_row[MaxUnits]={},s_step[MaxUnits]={},t_step[MaxUnits]={},s_dy[MaxUnits]={},t_dy[MaxUnits]={};
    TextureBatch batch;
    if(flags&Texture){
        if(bp){
            batch=bp->batch;
            const int un=batch.count;
            for(int u=0;u<un;++u){
                auto& unit=batch.units[u];
                unit.s=bp->sl[u]; unit.t=bp->tl[u];
                unit.ds=bp->ss[u]; unit.dt=bp->ts[u];
                unit.sx=bp->sx[u]; unit.tx=bp->tx[u];
                unit.sy=bp->sy[u]; unit.ty=bp->ty[u];
                s_row[u]=bp->sl[u]; t_row[u]=bp->tl[u];
                s_step[u]=bp->ss[u]; t_step[u]=bp->ts[u];
                s_dy[u]=bp->ds[u]; t_dy[u]=bp->dt[u];
                // Same finite gate draw_half applies to the six arrays plus the
                // four stepX/stepY params prepare_texture checked.
                if(!std::isfinite(s_row[u])||!std::isfinite(t_row[u])||
                   !std::isfinite(s_step[u])||!std::isfinite(t_step[u])||
                   !std::isfinite(s_dy[u])||!std::isfinite(t_dy[u])||
                   !std::isfinite(unit.sx)||!std::isfinite(unit.sy)||
                   !std::isfinite(unit.tx)||!std::isfinite(unit.ty))return 0;
            }
            batch.wx=bp->dwdx; batch.wy=bp->dwdy;
            if(!std::isfinite(batch.wx)||!std::isfinite(batch.wy))return 0;
        }else{
            auto* active=stat(cid,0,"ACTIVE_TEXTURE_UNITS","B");if(!active)return 0;
            if((tex==2&&active->i!=1)||(tex==3&&(active->i<2||active->i>4))||tex==1)return 0;
            int reason=Shape; // pre-probe: the fallback body re-declines with its own reason
            if(!prepare_texture(cid,active->i,pixels,batch,reason))return 0;
            // Row-start s/t live in the same float[] fields the fallback loop uses.
            const int units=batch.count;
            auto* sl=m3g_array(m3g_ref(g,"sL","[F"),"[F",size_t(units));
            auto* tl=m3g_array(m3g_ref(g,"tL","[F"),"[F",size_t(units));
            auto* ss=m3g_array(m3g_ref(g,"stepS","[F"),"[F",size_t(units));
            auto* ts=m3g_array(m3g_ref(g,"stepT","[F"),"[F",size_t(units));
            auto* sdy=m3g_array(m3g_ref(g,"dsL_dy","[F"),"[F",size_t(units));
            auto* tdy=m3g_array(m3g_ref(g,"dtL_dy","[F"),"[F",size_t(units));
            if(!sl||!tl||!ss||!ts||!sdy||!tdy)return 0;
            for(int u=0;u<units;++u){
                s_row[u]=bits_f(sl->get(u).i);t_row[u]=bits_f(tl->get(u).i);
                s_step[u]=bits_f(ss->get(u).i);t_step[u]=bits_f(ts->get(u).i);
                s_dy[u]=bits_f(sdy->get(u).i);t_dy[u]=bits_f(tdy->get(u).i);
                if(!std::isfinite(s_row[u])||!std::isfinite(t_row[u])||!std::isfinite(s_step[u])||
                   !std::isfinite(t_step[u])||!std::isfinite(s_dy[u])||!std::isfinite(t_dy[u]))return 0;
            }
        }
    }
    float anchor_x=0,anchor_y=0,step_x[4]={},step_y[4]={};uint32_t anchor_color=0,step_c[4]={};
    if(flags&Colors){
        if(bp&&bp->has_anchor_color){
            anchor_color=bp->anchor_color;
        }else{
            auto* cols=m3g_array(m3g_ref(tri,"colors","[I"),"[I",1);
            if(!cols)return 0;
            anchor_color=uint32_t(cols->get(0).i);
        }
        if(bp){
            anchor_x=bp->ax;anchor_y=bp->ay;
            for(int c=0;c<4;++c){step_x[c]=bp->step_x[c];step_y[c]=bp->step_y[c];}
        }else{
            auto* v=m3g_array(m3g_ref(tri,"v","[F"),"[F",2);
            if(!v)return 0;
            anchor_x=bits_f(v->get(0).i);anchor_y=bits_f(v->get(1).i);
            const char* xn[]={"aStepX","rStepX","gStepX","bStepX"};
            const char* yn[]={"aStepY","rStepY","gStepY","bStepY"};
            for(int c=0;c<4;++c){
                Value* sx=m3g_field(g,xn[c],"F"),*sy=m3g_field(g,yn[c],"F");
                if(!sx||!sy)return 0;
                step_x[c]=bits_f(sx->i);step_y[c]=bits_f(sy->i);
            }
        }
        for(int c=0;c<4;++c){
            if(!std::isfinite(step_x[c])||!std::isfinite(step_y[c]))return 0;
            // Java line ~1076: stepA..B = (int)(xStep * 65536.0f), once per triangle.
            step_c[c]=uint32_t(java_f2i(mul_t<Plain>(step_x[c],65536.0f)));
        }
    }
    // Every float consumed by scan conversion must be finite up front so the
    // buffered pixel body can never fail after validation.
    {
        const float checks[]={hin.xl,hin.xr,hin.zl,hin.pwl,hin.dxl_dy,hin.dxr_dy,hin.dzl_dy,hin.dpwl_dy,
                              hin.z_step,hin.pw_step,hin.depth_offset,hin.fog_far_norm,hin.inv_fog_div,hin.fog_density};
        for(const float v:checks)if(!std::isfinite(v))return 0;
    }
    const int rows=hin.y_end-hin.y_start;
    const int64_t total=int64_t(rows)*canvas_w;
    if(total>524288)return 0; // Giant half: the per-row path amortizes fine.

    // Batch 3: when called from A2 (bp != nullptr), A2 already owns full
    // transactional rollback over [drawY0..drawY1) x [drawX0..drawX1). Every
    // (x, y) pixel inside one half has a strictly unique buffer index (y
    // strictly increasing, x strictly increasing), so writing directly into
    // raw_pixels/raw_depths eliminates the span prepass, ReusableScratch
    // memset(plan), temporary out/zout/plan stores, and the entire commit pass.
    const bool direct_write = (bp != nullptr) && !dry && !direct_write_reference &&
        (static_cast<const ArrayStorage*>(pixels)->int_data() != nullptr) &&
        (static_cast<const ArrayStorage*>(depths)->short_data() != nullptr);

    if (direct_write) {
        diag_probe::HalfScope diag_half_scope;
        bool diag_half_ok=false;
        struct DiagHalfOutcome {
            bool& ok;
            ~DiagHalfOutcome(){ diag_probe::half_outcome(ok); }
        } diag_half_outcome{diag_half_ok};
        auto& stats=m3g_row240::stats;
        m3g_p1b::Invocation probe(stats.p1b,m3g_p1b::Kind::Half,VMS_RS(g_m3g_row240_enabled),paint_clock_us);
        const bool timed=(++stats.attempts&63u)==1u;
        int64_t start=timed?paint_clock_us():0,prepared=0,rendered=0;
        int reason=Coordinate;
        auto decline=[&](){++stats.declines[reason];probe.decline(reason);++declines;return -1;};
        probe.prepared(0);
        if(timed)prepared=paint_clock_us();
        probe.scratch_ready();
        int32_t* const raw_pixels=pixels->int_data();
        int16_t* const raw_depths=depths->short_data();
        const bool has_colors=(flags&Colors)!=0;
        const bool has_tex=(flags&Texture)!=0;
        const bool has_depth_write=(flags&DepthWrite)!=0;
        const bool has_color_write=(flags&ColorWrite)!=0;
        const bool has_fog=(flags&Fog)!=0;
        const bool has_dither=(flags&Dither)!=0;
        const bool has_persp=hin.perspective!=0;
        const int unit_count=batch.count;
        const bool fast_opaque_1tex=(!has_dither && comp==0 && has_color_write &&
                                     unit_count==1 && alpha_factor==256 && hin.alpha_threshold==0);
        bool chunk_mip_pot = false;
        bool chunk_mip_pot_general = false;
        if constexpr (Plain) {
            if (batch5_raster_enabled && has_tex && has_persp && !has_fog && !has_dither &&
                has_color_write && unit_count == 1 && hin.alpha_threshold == 0 &&
                comp >= 0 && comp <= 5 && alpha_factor >= 0 && alpha_factor <= 256) {
                const auto& u = batch.units[0];
                bool levels_ok = u.mip == 1 && !u.sampler.linear &&
                    (u.sampler.wrapper == 1 || u.sampler.wrapper == 2) &&
                    u.sampler.blend >= 0 && u.sampler.blend <= 10 &&
                    u.level_count > 0 && u.level_count <= 12 &&
                    u.base.shift >= 0 && u.base.shift <= 15;
                for (int j = 0; levels_ok && j < u.level_count; ++j) {
                    const auto& lv = u.levels[j];
                    levels_ok = lv.raw_pixels && lv.w > 0 && lv.h > 0 &&
                        (lv.w & (lv.w - 1)) == 0 && (lv.h & (lv.h - 1)) == 0 &&
                        lv.shift >= 0 && lv.shift <= u.base.shift && (1 << lv.shift) == lv.w;
                }
                if (levels_ok) {
                    if (fast_opaque_1tex && !has_colors && u.sampler.wrapper == 1 && u.sampler.blend == 0) {
                        chunk_mip_pot = true;
                    } else {
                        chunk_mip_pot_general = true;
                    }
                }
            }
        }
        float xL=hin.xl,xR=hin.xr,zL=hin.zl,pwL=hin.pwl;
        uint32_t fog=65535u;int fog_step=0;
        const int64_t row_base=int64_t(oy+vy)*canvas_w+ox+vx;
        uint32_t p_last=uint32_t(paint->i);
        uint64_t dr=0,ar=0,tsn=0,msn=0,cwn=0,dwn=0,px=0,max_count=0;
        bool fast_done=false;
        if constexpr (Plain) {
            if (chunk_mip_pot && batch5_chunk_fast_enabled && (!bp || bp->undo == nullptr)) {
                fast_done=run_half_mip_pot_fast(hin,canvas_w,cl,cr,row_base,raw_pixels,raw_depths,
                    has_depth_write,s_row[0],t_row[0],s_dy[0],t_dy[0],s_step[0],t_step[0],
                    batch.units[0],batch.wx,batch.wy,p_last,dr,tsn,msn,cwn,dwn,px,max_count,probe);
                if(!fast_done)return decline();
            } else if (chunk_mip_pot_general && batch5_chunk_fast_enabled && (!bp || bp->undo == nullptr)) {
                fast_done=run_half_mip_pot_general(hin,canvas_w,cl,cr,row_base,raw_pixels,raw_depths,
                    has_depth_write,has_colors,comp,alpha_factor,anchor_x,anchor_y,anchor_color,step_x,step_y,
                    s_row[0],t_row[0],s_dy[0],t_dy[0],s_step[0],t_step[0],
                    batch.units[0],batch.wx,batch.wy,p_last,dr,tsn,msn,cwn,dwn,px,max_count,probe);
                if(!fast_done)return decline();
            }
        }
        for(int y=hin.y_start;!fast_done&&y<hin.y_end;++y,xL=add_t<Plain>(xL,hin.dxl_dy),xR=add_t<Plain>(xR,hin.dxr_dy),zL=add_t<Plain>(zL,hin.dzl_dy),pwL=add_t<Plain>(pwL,hin.dpwl_dy)){
            if(y!=hin.y_start&&has_tex)for(int u=0;u<unit_count;++u){s_row[u]=add_t<Plain>(s_row[u],s_dy[u]);t_row[u]=add_t<Plain>(t_row[u],t_dy[u]);}
            int ixL=java_f2i(add_t<Plain>(xL,0.999999f)),ixR=java_f2i(add_t<Plain>(xR,0.999999f));
            if(ixL<cl)ixL=cl;
            if(ixR>cr)ixR=cr;
            if(ixL>=ixR)continue;
            uint32_t colors[4]={};
            if(has_colors){
                const float dx=sub_t<Plain>(float(ixL),anchor_x),dyv=sub_t<Plain>(float(y),anchor_y);
                const unsigned sh[4]={24u,16u,8u,0u};
                for(int c=0;c<4;++c)
                    colors[c]=uint32_t(java_f2i(mul_t<Plain>(add_t<Plain>(add_t<Plain>(float(uint32_t(anchor_color>>sh[c])&255u),mul_t<Plain>(dx,step_x[c])),mul_t<Plain>(dyv,step_y[c])),65536.0f)));
            }
            const int index=int(row_base+int64_t(y)*canvas_w)+ixL,count=ixR-ixL;
            const float diffX=sub_t<Plain>(float(ixL),xL);
            float pw=has_persp?add_t<Plain>(pwL,mul_t<Plain>(diffX,hin.pw_step)):0.0f;
            float inv=has_persp?fast_recip242_t<Plain>(pw):1.0f;
            float inv_step=0.0f;
            float z=hin.uses_depth?add_t<Plain>(add_t<Plain>(zL,mul_t<Plain>(diffX,hin.z_step)),hin.depth_offset):-32768.0f;
            if(has_tex)for(int u=0;u<unit_count;++u){
                batch.units[u].s=add_t<Plain>(s_row[u],mul_t<Plain>(diffX,s_step[u]));
                batch.units[u].t=add_t<Plain>(t_row[u],mul_t<Plain>(diffX,t_step[u]));
            }
            int16_t* __restrict__ const row_dep=raw_depths+size_t(index);
            int32_t* __restrict__ const row_pix=raw_pixels+size_t(index);
            m3g_a2_backup::UndoLog* const undo=bp?bp->undo:nullptr;
            uint32_t p=uint32_t(paint->i);
            int next_perspective=0;
            px+=uint64_t(count);max_count=std::max(max_count,uint64_t(count));
            probe.span(uint64_t(count));
            if(fast_opaque_1tex){
                auto& u0=batch.units[0];
                const bool u0_mip=u0.mip!=0;
                if constexpr (Plain) {
                    if(chunk_mip_pot){
                        // Specialize control flow, NOT safety: all scalar
                        // coordinate/LOD checks remain, and A2 retains rollback.
                        // Batch 5 bit-exact fast path: outer 8-pixel perspective chunk +
                        // VFP register-promoted coordinates/derivatives + POT shift indexing.
                        const float z_step=hin.z_step, pw_step=hin.pw_step;
                        const float u0ds=u0.ds, u0dt=u0.dt;
                        const float u0_sx=u0.sx, u0_tx=u0.tx, u0_sy=u0.sy, u0_ty=u0.ty;
                        const float b_wx=batch.wx, b_wy=batch.wy;
                        const Level* const u0_levels=u0.levels;
                        const int u0_lcnt=u0.level_count, u0_bshift=u0.base.shift;
                        float u0s=u0.s, u0t=u0.t;
                        int k=0;
                        while(k<count){
                            const int len=std::min(count-k,8-((ixL+k)&7));
                            const float denom=pw*(pw+pw_step*float(len));
                            float inv_denom=bits_f(int_bits(0x7ef127eau-uint32_t(f_bits(denom))));
                            inv_denom=inv_denom*(2.0f-denom*inv_denom);
                            inv_step=-pw_step*inv_denom;
                            const int k_end=k+len;
                            ++chunk_groups;
                            for(;;){
                                ++chunk_visits;
                                const int depth=depth_short(z);
                                if(row_dep[k]>=int16_t(depth)){
                                    const float fs=u0s*inv, ft=u0t*inv;
                                    if(!bounded(fs)||!bounded(ft))return decline();
                                    const float dx=(u0_sx-fs*b_wx)*inv, tx=(u0_tx-ft*b_wx)*inv;
                                    const float dy=(u0_sy-fs*b_wy)*inv, ty=(u0_ty-ft*b_wy)*inv;
                                    const float xx=dx*dx+tx*tx, yy=dy*dy+ty*ty;
                                    const float measure=xx>yy?xx:yy;
                                    if(!std::isfinite(measure))return decline();
                                    const uint32_t raw=uint32_t(f_bits(measure))-0x3f800000u;
                                    int lod=int((raw&~uint32_t(sar_i32(int32_t(raw),31)))>>24);
                                    if(lod<0)return decline();
                                    if(lod>=u0_lcnt)lod=u0_lcnt-1;
                                    const Level& lv=u0_levels[lod];
                                    const unsigned sh=unsigned(u0_bshift-lv.shift);
                                    const int32_t isx=sar_i32(int32_t(fs),sh);
                                    const int32_t isy=sar_i32(int32_t(ft),sh);
                                    uint32_t pix=uint32_t(lv.raw_pixels[(size_t(uint32_t(isy)&uint32_t(lv.h-1))<<lv.shift)+
                                                                        size_t(uint32_t(isx)&uint32_t(lv.w-1))]);
                                    ++tsn; ++msn;
                                    if((pix>>24)==0u)pix|=0xff000000u;
                                    if(has_depth_write){
                                        if(undo)undo->save(int64_t(size_t(index)+size_t(k)),int32_t(row_pix[k]),row_dep[k]);
                                        row_dep[k]=int16_t(depth);++dwn;
                                    }
                                    if(!has_depth_write&&undo)undo->save(int64_t(size_t(index)+size_t(k)),row_pix[k],row_dep[k]);
                                    row_pix[k]=int32_t(pix); ++cwn;
                                    p_last=pix;
                                }else{
                                    ++dr;
                                }
                                u0s+=u0ds; u0t+=u0dt;
                                if(!std::isfinite(u0s)||!std::isfinite(u0t))return decline();
                                ++k;
                                if(k>=k_end)break;
                                z+=z_step; pw+=pw_step; inv+=inv_step;
                            }
                            if(k<count){z+=z_step; pw+=pw_step; inv+=inv_step;}
                        }
                        continue;
                    }
                }
                for(int k=0;k<count;++k){
                    if(k){z=add_t<Plain>(z,hin.z_step);pw=add_t<Plain>(pw,hin.pw_step);inv=add_t<Plain>(inv,inv_step);fog+=uint32_t(fog_step);}
                    if(has_persp&&k==next_perspective){
                        const int len=std::min(count-k,8-((ixL+k)&7));
                        const float denom=mul_t<Plain>(pw,add_t<Plain>(pw,mul_t<Plain>(hin.pw_step,float(len))));
                        float inv_denom=bits_f(int_bits(0x7ef127eau-uint32_t(f_bits(denom))));
                        inv_denom=mul_t<Plain>(inv_denom,sub_t<Plain>(2.0f,mul_t<Plain>(denom,inv_denom)));
                        inv_step=mul_t<Plain>(-hin.pw_step,inv_denom);
                        if(has_fog){
                            const float end=add_t<Plain>(inv,mul_t<Plain>(inv_step,float(len)));
                            float fs,fe;
                            if(hin.fog_mode==81){
                                fs=mul_t<Plain>(sub_t<Plain>(hin.fog_far_norm,mul_t<Plain>(inv,hin.inv_fog_div)),256.0f);
                                fe=mul_t<Plain>(sub_t<Plain>(hin.fog_far_norm,mul_t<Plain>(end,hin.inv_fog_div)),256.0f);
                            }else{
                                fs=mul_t<Plain>(java_exp_t<Plain>(mul_t<Plain>(-hin.fog_density,inv)),256.0f);
                                fe=mul_t<Plain>(java_exp_t<Plain>(mul_t<Plain>(-hin.fog_density,end)),256.0f);
                            }
                            fog=uint32_t(java_f2i(mul_t<Plain>(clamp_fog(fs),256.0f)));
                            fog_step=java_f2i(mul_t<Plain>(mul_t<Plain>(sub_t<Plain>(clamp_fog(fe),mul_t<Plain>(float(int_bits(fog)),0.00390625f)),inv_span[len]),256.0f));
                        }
                        next_perspective+=len;
                    }
                    const int depth=depth_short(z);
                    const bool rejected=row_dep[k]<int16_t(depth);
                    if(has_colors){
                        if(!rejected){
                            p=(((colors[0]>>16)&255)<<24)|(((colors[1]>>16)&255)<<16)|
                              (((colors[2]>>16)&255)<<8)|((colors[3]>>16)&255);
                        }
                        colors[0]+=step_c[0];colors[1]+=step_c[1];colors[2]+=step_c[2];colors[3]+=step_c[3];
                    }else if(!rejected)p=uint32_t(hin.def_color);
                    if(!rejected){
                        if(!sample_unit_t<Plain>(u0,batch,inv,ixL+k,y,p))return decline();
                        ++tsn;if(u0_mip)++msn;
                    }
                    u0.s=add_t<Plain>(u0.s,u0.ds);u0.t=add_t<Plain>(u0.t,u0.dt);
                    if(!std::isfinite(u0.s)||!std::isfinite(u0.t))return decline();
                    if(rejected){++dr;continue;}
                    if((p>>24)==0u)p|=0xff000000u;
                    if(has_depth_write){if(undo)undo->save(int64_t(size_t(index)+size_t(k)),int32_t(row_pix[k]),row_dep[k]);row_dep[k]=int16_t(depth);++dwn;}
                    if(has_fog){
                        uint32_t amount=uint32_t(sar(fog,8));
                        uint32_t rb=(uint32_t(hin.fog_rb)+uint32_t(sar(((p&0x00ff00ffu)-uint32_t(hin.fog_rb))*amount,8)))&0x00ff00ffu;
                        uint32_t gg=uint32_t(hin.fog_g)+uint32_t(sar((((p>>8)&255)-uint32_t(hin.fog_g))*amount,8));
                        p=(p&0xff000000u)|rb|(gg<<8);
                    }
                    if(!has_depth_write&&undo)undo->save(int64_t(size_t(index)+size_t(k)),row_pix[k],row_dep[k]);
                    row_pix[k]=int32_t(p);++cwn;
                    p_last=p;
                }
            }else{
                for(int k=0;k<count;++k){
                    if(k){z=add_t<Plain>(z,hin.z_step);pw=add_t<Plain>(pw,hin.pw_step);inv=add_t<Plain>(inv,inv_step);fog+=uint32_t(fog_step);}
                    if(has_persp&&k==next_perspective){
                        const int len=std::min(count-k,8-((ixL+k)&7));
                        const float denom=mul_t<Plain>(pw,add_t<Plain>(pw,mul_t<Plain>(hin.pw_step,float(len))));
                        float inv_denom=bits_f(int_bits(0x7ef127eau-uint32_t(f_bits(denom))));
                        inv_denom=mul_t<Plain>(inv_denom,sub_t<Plain>(2.0f,mul_t<Plain>(denom,inv_denom)));
                        inv_step=mul_t<Plain>(-hin.pw_step,inv_denom);
                        if(has_fog){
                            const float end=add_t<Plain>(inv,mul_t<Plain>(inv_step,float(len)));
                            float fs,fe;
                            if(hin.fog_mode==81){
                                fs=mul_t<Plain>(sub_t<Plain>(hin.fog_far_norm,mul_t<Plain>(inv,hin.inv_fog_div)),256.0f);
                                fe=mul_t<Plain>(sub_t<Plain>(hin.fog_far_norm,mul_t<Plain>(end,hin.inv_fog_div)),256.0f);
                            }else{
                                fs=mul_t<Plain>(java_exp_t<Plain>(mul_t<Plain>(-hin.fog_density,inv)),256.0f);
                                fe=mul_t<Plain>(java_exp_t<Plain>(mul_t<Plain>(-hin.fog_density,end)),256.0f);
                            }
                            fog=uint32_t(java_f2i(mul_t<Plain>(clamp_fog(fs),256.0f)));
                            fog_step=java_f2i(mul_t<Plain>(mul_t<Plain>(sub_t<Plain>(clamp_fog(fe),mul_t<Plain>(float(int_bits(fog)),0.00390625f)),inv_span[len]),256.0f));
                        }
                        next_perspective+=len;
                    }
                    const int depth=depth_short(z);
                    const bool rejected=row_dep[k]<int16_t(depth);
                    if(has_colors){
                        if(!rejected){
                            p=(((colors[0]>>16)&255)<<24)|(((colors[1]>>16)&255)<<16)|
                              (((colors[2]>>16)&255)<<8)|((colors[3]>>16)&255);
                        }
                        colors[0]+=step_c[0];colors[1]+=step_c[1];colors[2]+=step_c[2];colors[3]+=step_c[3];
                    }else if(!rejected)p=uint32_t(hin.def_color);
                    if(unit_count){
                        for(int u=0;u<unit_count;++u){
                            auto& unit=batch.units[u];
                            if(!rejected){
                                if(!sample_unit_t<Plain>(unit,batch,inv,ixL+k,y,p))return decline();
                                ++tsn;if(unit.mip)++msn;
                            }
                            unit.s=add_t<Plain>(unit.s,unit.ds);unit.t=add_t<Plain>(unit.t,unit.dt);
                            if(!std::isfinite(unit.s)||!std::isfinite(unit.t))return decline();
                        }
                    }
                    if(rejected){++dr;continue;}
                    const int alpha=int(((p>>24)*uint32_t(alpha_factor))>>8);
                    if(alpha<hin.alpha_threshold){++ar;continue;}
                    if(alpha==0)p|=0xff000000u;
                    if(has_depth_write){if(undo)undo->save(int64_t(size_t(index)+size_t(k)),int32_t(row_pix[k]),row_dep[k]);row_dep[k]=int16_t(depth);++dwn;}
                    if(!has_color_write)continue;
                    if(has_fog){
                        uint32_t amount=uint32_t(sar(fog,8));
                        uint32_t rb=(uint32_t(hin.fog_rb)+uint32_t(sar(((p&0x00ff00ffu)-uint32_t(hin.fog_rb))*amount,8)))&0x00ff00ffu;
                        uint32_t gg=uint32_t(hin.fog_g)+uint32_t(sar((((p>>8)&255)-uint32_t(hin.fog_g))*amount,8));
                        p=(p&0xff000000u)|rb|(gg<<8);
                    }
                    if(has_dither){
                        uint32_t x=uint32_t(ixL+k),yy=uint32_t(y);
                        int d=int((((x^yy)&1)<<3)|((yy&1)<<2)|(((x^yy)&2)<<1)|((yy&2)>>1));
                        uint32_t o=p&0xff000000u;
                        for(unsigned sh:{16u,8u,0u}){int v=int((p>>sh)&255)+d;v=(v|sar(uint32_t(255-v),31))&255;o|=uint32_t(v)<<sh;}
                        p=o;
                    }
                    if(!has_depth_write&&undo)undo->save(int64_t(size_t(index)+size_t(k)),row_pix[k],row_dep[k]);
                    if(comp==0){
                        row_pix[k]=int32_t(p);
                    }else{
                        row_pix[k]=int32_t(composite(uint32_t(row_pix[k]),p,alpha,comp));
                    }
                    ++cwn;
                    p_last=p;
                }
            }
            fog+=uint32_t(fog_step);
        }
        if(timed)rendered=paint_clock_us();
        probe.raster_done(px);
        span_slots+=px;
        commit_slots+=px;
        *paint=Value::of_i(int_bits(p_last));
        probe.committed();
        ++stats.calls;stats.pixels+=px;stats.max_pixels=std::max(stats.max_pixels,max_count);
        if(timed){const int64_t end=paint_clock_us();++stats.timed_calls;
            stats.prepare_us+=uint64_t(prepared-start);stats.raster_us+=uint64_t(rendered-prepared);stats.commit_us+=uint64_t(end-rendered);
            stats.max_sample_us=std::max(stats.max_sample_us,uint64_t(end-start));}
        stats.texture_samples+=tsn;stats.mip_samples+=msn;
        stats.depth_rejects+=dr;stats.alpha_rejects+=ar;stats.color_writes+=cwn;stats.depth_writes+=dwn;
        probe.success();
        ++halves;
        ++direct_halves;
        diag_half_ok=true;
        return 1;
    }

    ReusableScratch& pool=shared_scratch();
    const bool use_pool=!pool.in_use;
    struct PoolGuard {
        ReusableScratch* p;
        ~PoolGuard() {
            if (!p) return;
            p->in_use = false;
            if (p->cap > ReusableScratch::RetainCap) p->release();
        }
    } pool_guard{use_pool ? &pool : nullptr};
    if (use_pool) pool.in_use = true;

    m3g_half_compact::Scratch fallback_scratch;
    m3g_half_compact::RowSpan* span_buf = nullptr;
    if (use_pool) {
        if (size_t(rows) > m3g_half_compact::MaxRows) return 0;
        span_buf = pool.spans;
    } else {
        if (fallback_scratch.allocate_metadata(size_t(rows), nullptr) != m3g_half_compact::AllocationFailure::None) return 0;
        span_buf = fallback_scratch.spans();
    }

    size_t local_slots=0;
    {
        // Literal copy of draw_half's compact prepass (m3g_row240.h:323-334).
        bool valid=true;
        float left=hin.xl,right=hin.xr;
        for(int row=0;valid&&row<rows;++row,left=add_t<Plain>(left,hin.dxl_dy),right=add_t<Plain>(right,hin.dxr_dy)){
            int l=java_f2i(add_t<Plain>(left,0.999999f)),r=java_f2i(add_t<Plain>(right,0.999999f));
            if(l<cl)l=cl;
            if(r>cr)r=cr;
            const int count=l<r?r-l:0;
            if(count&&(l<cl||r>cr||count>canvas_w)){valid=false;break;}
            if(size_t(count)>size_t(total)-local_slots){valid=false;break;}
            span_buf[size_t(row)]={uint32_t(local_slots),uint16_t(count?l:cl),uint16_t(count)};
            local_slots+=size_t(count);
        }
        if(!valid)return 0;
    }
    uint32_t* out=nullptr;
    int32_t* zout=nullptr;
    uint8_t* plan=nullptr;
    if (use_pool) {
        if (!pool.ensure_pixels(local_slots)) return 0;
        out = pool.out.get();
        zout = pool.depth.get();
        plan = pool.plan.get();
    } else {
        if (fallback_scratch.allocate_pixels(local_slots, nullptr) != m3g_half_compact::AllocationFailure::None) return 0;
        out = fallback_scratch.out();
        zout = fallback_scratch.depth();
        plan = fallback_scratch.plan();
    }
    const auto* spans=span_buf;
    span_slots+=uint64_t(local_slots);
    // Everything below is accounted exactly like m3g_row240::draw_half.
    diag_probe::HalfScope diag_half_scope;
    bool diag_half_ok=false;
    struct DiagHalfOutcome {
        bool& ok;
        ~DiagHalfOutcome(){ diag_probe::half_outcome(ok); }
    } diag_half_outcome{diag_half_ok};
    auto& stats=m3g_row240::stats;
    m3g_p1b::Invocation probe(stats.p1b,m3g_p1b::Kind::Half,VMS_RS(g_m3g_row240_enabled),paint_clock_us);
    const bool timed=(++stats.attempts&63u)==1u;
    int64_t start=timed?paint_clock_us():0,prepared=0,rendered=0;
    int reason=Coordinate;
    auto decline=[&](){++stats.declines[reason];probe.decline(reason);++declines;return -1;};
    probe.prepared(uint64_t(local_slots)); // fused: actual span area, not the rectangle
    if(timed)prepared=paint_clock_us();
    probe.scratch_ready();
    int32_t* raw_pixels=pixels->int_data();
    int16_t* raw_depths=depths->short_data();
    const bool has_colors=(flags&Colors)!=0;
    const bool has_tex=(flags&Texture)!=0;
    const bool has_depth_write=(flags&DepthWrite)!=0;
    const bool has_color_write=(flags&ColorWrite)!=0;
    const bool has_fog=(flags&Fog)!=0;
    const bool has_dither=(flags&Dither)!=0;
    const bool has_persp=hin.perspective!=0;
    const int unit_count=batch.count;
    float xL=hin.xl,xR=hin.xr,zL=hin.zl,pwL=hin.pwl;
    uint32_t fog=65535u;int fog_step=0;
    const int64_t row_base=int64_t(oy+vy)*canvas_w+ox+vx;
    uint32_t p_last=uint32_t(paint->i);
    uint64_t dr=0,ar=0,tsn=0,msn=0,cwn=0,dwn=0,px=0,max_count=0;
    for(int y=hin.y_start;y<hin.y_end;++y,xL=add_t<Plain>(xL,hin.dxl_dy),xR=add_t<Plain>(xR,hin.dxr_dy),zL=add_t<Plain>(zL,hin.dzl_dy),pwL=add_t<Plain>(pwL,hin.dpwl_dy)){
        if(y!=hin.y_start&&has_tex)for(int u=0;u<unit_count;++u){s_row[u]=add_t<Plain>(s_row[u],s_dy[u]);t_row[u]=add_t<Plain>(t_row[u],t_dy[u]);}
        int ixL=java_f2i(add_t<Plain>(xL,0.999999f)),ixR=java_f2i(add_t<Plain>(xR,0.999999f));
        if(ixL<cl)ixL=cl;
        if(ixR>cr)ixR=cr;
        if(ixL>=ixR)continue;
        uint32_t colors[4]={};
        if(has_colors){
            const float dx=sub_t<Plain>(float(ixL),anchor_x),dyv=sub_t<Plain>(float(y),anchor_y);
            const unsigned sh[4]={24u,16u,8u,0u};
            for(int c=0;c<4;++c)
                colors[c]=uint32_t(java_f2i(mul_t<Plain>(add_t<Plain>(add_t<Plain>(float(uint32_t(anchor_color>>sh[c])&255u),mul_t<Plain>(dx,step_x[c])),mul_t<Plain>(dyv,step_y[c])),65536.0f)));
        }
        const int index=int(row_base+int64_t(y)*canvas_w)+ixL,count=ixR-ixL;
        const float diffX=sub_t<Plain>(float(ixL),xL);
        float pw=has_persp?add_t<Plain>(pwL,mul_t<Plain>(diffX,hin.pw_step)):0.0f;
        float inv=has_persp?fast_recip242(pw):1.0f;
        float inv_step=0.0f;
        float z=hin.uses_depth?add_t<Plain>(add_t<Plain>(zL,mul_t<Plain>(diffX,hin.z_step)),hin.depth_offset):-32768.0f;
        if(has_tex)for(int u=0;u<unit_count;++u){
            batch.units[u].s=add_t<Plain>(s_row[u],mul_t<Plain>(diffX,s_step[u]));
            batch.units[u].t=add_t<Plain>(t_row[u],mul_t<Plain>(diffX,t_step[u]));
        }
        const size_t out_base=size_t(spans[size_t(y-hin.y_start)].base);
        const int16_t* row_dep=raw_depths?raw_depths+size_t(index):nullptr;
        const int32_t* row_pix=raw_pixels?raw_pixels+size_t(index):nullptr;
        uint32_t p=uint32_t(paint->i);
        int next_perspective=0;
        px+=uint64_t(count);max_count=std::max(max_count,uint64_t(count));
        probe.span(uint64_t(count));
        for(int k=0;k<count;++k){
            if(k){z=add_t<Plain>(z,hin.z_step);pw=add_t<Plain>(pw,hin.pw_step);inv=add_t<Plain>(inv,inv_step);fog+=uint32_t(fog_step);}
            if(has_persp&&k==next_perspective){
                const int len=std::min(count-k,8-((ixL+k)&7));
                const float denom=mul_t<Plain>(pw,add_t<Plain>(pw,mul_t<Plain>(hin.pw_step,float(len))));
                float inv_denom=bits_f(int_bits(0x7ef127eau-uint32_t(f_bits(denom))));
                inv_denom=mul_t<Plain>(inv_denom,sub_t<Plain>(2.0f,mul_t<Plain>(denom,inv_denom)));
                inv_step=mul_t<Plain>(-hin.pw_step,inv_denom);
                if(has_fog){
                    const float end=add_t<Plain>(inv,mul_t<Plain>(inv_step,float(len)));
                    float fs,fe;
                    if(hin.fog_mode==81){ // javax.microedition.m3g.Fog.LINEAR
                        fs=mul_t<Plain>(sub_t<Plain>(hin.fog_far_norm,mul_t<Plain>(inv,hin.inv_fog_div)),256.0f);
                        fe=mul_t<Plain>(sub_t<Plain>(hin.fog_far_norm,mul_t<Plain>(end,hin.inv_fog_div)),256.0f);
                    }else{
                        fs=mul_t<Plain>(java_exp_t<Plain>(mul_t<Plain>(-hin.fog_density,inv)),256.0f);
                        fe=mul_t<Plain>(java_exp_t<Plain>(mul_t<Plain>(-hin.fog_density,end)),256.0f);
                    }
                    fog=uint32_t(java_f2i(mul_t<Plain>(clamp_fog(fs),256.0f)));
                    fog_step=java_f2i(mul_t<Plain>(mul_t<Plain>(sub_t<Plain>(clamp_fog(fe),mul_t<Plain>(float(int_bits(fog)),0.00390625f)),inv_span[len]),256.0f));
                }
                next_perspective+=len;
            }
            const int depth=depth_short(z);
            const bool rejected=row_dep?(row_dep[k]<int16_t(depth)):(depths->get(size_t(index)+k).i<depth);
            if(has_colors){
                if(!rejected){
                    p=(((colors[0]>>16)&255)<<24)|(((colors[1]>>16)&255)<<16)|
                      (((colors[2]>>16)&255)<<8)|((colors[3]>>16)&255);
                }
                colors[0]+=step_c[0];colors[1]+=step_c[1];colors[2]+=step_c[2];colors[3]+=step_c[3];
            }else if(!rejected)p=uint32_t(hin.def_color);
            if(unit_count){
                for(int u=0;u<unit_count;++u){
                    auto& unit=batch.units[u];
                    if(!rejected){
                        if(!sample_unit_t<Plain>(unit,batch,inv,ixL+k,y,p))return decline();
                        ++tsn;if(unit.mip)++msn;
                    }
                    unit.s=add_t<Plain>(unit.s,unit.ds);unit.t=add_t<Plain>(unit.t,unit.dt);
                    if(!std::isfinite(unit.s)||!std::isfinite(unit.t))return decline();
                }
            }
            if(rejected){++dr;continue;}
            const int alpha=int(((p>>24)*uint32_t(alpha_factor))>>8);
            if(alpha<hin.alpha_threshold){++ar;continue;}
            if(alpha==0)p|=0xff000000u;
            const size_t slot=out_base+size_t(k);
            if(has_depth_write){plan[slot]|=2;zout[slot]=depth;++dwn;}
            if(!has_color_write)continue;
            if(has_fog){
                uint32_t amount=uint32_t(sar(fog,8));
                uint32_t rb=(uint32_t(hin.fog_rb)+uint32_t(sar(((p&0x00ff00ffu)-uint32_t(hin.fog_rb))*amount,8)))&0x00ff00ffu;
                uint32_t gg=uint32_t(hin.fog_g)+uint32_t(sar((((p>>8)&255)-uint32_t(hin.fog_g))*amount,8));
                p=(p&0xff000000u)|rb|(gg<<8);
            }
            if(has_dither){
                uint32_t x=uint32_t(ixL+k),yy=uint32_t(y);
                int d=int((((x^yy)&1)<<3)|((yy&1)<<2)|(((x^yy)&2)<<1)|((yy&2)>>1));
                uint32_t o=p&0xff000000u;
                for(unsigned sh:{16u,8u,0u}){int v=int((p>>sh)&255)+d;v=(v|sar(uint32_t(255-v),31))&255;o|=uint32_t(v)<<sh;}
                p=o;
            }
            if(comp==0){
                out[slot]=p;
            }else{
                const uint32_t bg_pix=row_pix?uint32_t(row_pix[k]):uint32_t(pixels->get(size_t(index)+k).i);
                out[slot]=composite(bg_pix,p,alpha,comp);
            }
            plan[slot]|=1;++cwn;
            p_last=p;
        }
        fog+=uint32_t(fog_step); // rowFog240 round trip: POST-row value incl. final step
    }
    if(dry)return 1; // preflight: identical control flow, zero writes and zero accounting
    if(timed)rendered=paint_clock_us();
    probe.raster_done(uint64_t(local_slots)); // fused: only the spans are re-scanned
    commit_slots+=uint64_t(local_slots);
    // Commit: nothing below can fail; every output was produced with no Java
    // callback, allocation or suspension after validation passed.
    if(raw_pixels&&raw_depths){
        for(int y=hin.y_start;y<hin.y_end;++y){
            const size_t rowIdx=size_t(row_base+int64_t(y)*canvas_w);
            const auto& span=spans[size_t(y-hin.y_start)];
            const size_t base=size_t(span.base),count=size_t(span.count);
            int32_t* const dp=raw_pixels+rowIdx+size_t(span.left);
            int16_t* const dz=raw_depths+rowIdx+size_t(span.left);
            const uint8_t* const pl=plan+base;
            const uint32_t* const po=out+base;
            const int32_t* const pz=zout+base;
            const bool log_cells = bp && bp->undo;
            for(size_t j=0;j<count;++j){
                const uint8_t pf=pl[j];
                if(!pf)continue;
                if(log_cells) bp->undo->save(int64_t(rowIdx+size_t(span.left)+j), dp[j], dz[j]);
                if(pf&2)dz[j]=int16_t(pz[j]);
                if(pf&1)dp[j]=int32_t(po[j]);
            }
        }
    }else{
        for(int y=hin.y_start;y<hin.y_end;++y){
            const int64_t rowIdx=row_base+int64_t(y)*canvas_w;
            const auto* span=&spans[size_t(y-hin.y_start)];
            const int first=int(span->left),last=int(span->left)+int(span->count);
            for(int x=first;x<last;++x){
                const size_t slot=size_t(span->base)+size_t(x-first);
                const uint8_t pf=plan[slot];
                if(!(pf&3))continue;
                const size_t at=size_t(rowIdx)+size_t(x);
                if(bp&&bp->undo){
                    const int32_t old_c = raw_pixels ? raw_pixels[at] : int32_t(pixels->get(at).i);
                    const int16_t old_d = raw_depths ? raw_depths[at] : int16_t(depths->get(at).i);
                    bp->undo->save(int64_t(at), old_c, old_d);
                }
                if(pf&2){if(raw_depths)raw_depths[at]=int16_t(zout[slot]);else depths->set(at,Value::of_i(zout[slot]));}
                if(pf&1){if(raw_pixels)raw_pixels[at]=int32_t(out[slot]);else pixels->set(at,Value::of_i(int_bits(out[slot])));}
            }
        }
    }
    *paint=Value::of_i(int_bits(p_last));
    probe.committed();
    ++stats.calls;stats.pixels+=px;stats.max_pixels=std::max(stats.max_pixels,max_count);
    if(timed){const int64_t end=paint_clock_us();++stats.timed_calls;
        stats.prepare_us+=uint64_t(prepared-start);stats.raster_us+=uint64_t(rendered-prepared);stats.commit_us+=uint64_t(end-rendered);
        stats.max_sample_us=std::max(stats.max_sample_us,uint64_t(end-start));}
    stats.texture_samples+=tsn;stats.mip_samples+=msn;
    stats.depth_rejects+=dr;stats.alpha_rejects+=ar;stats.color_writes+=cwn;stats.depth_writes+=dwn;
    probe.success();
    ++halves;
    diag_half_ok=true;
    return 1;
}

inline int run_half(int g,int cid,int tri,const HalfIn& hin,const BatchParams* bp,bool dry){
    if(m3g_float_rounding::plain)return run_half_impl<true>(g,cid,tri,hin,bp,dry);
    return run_half_impl<false>(g,cid,tri,hin,bp,dry);
}
} // namespace m3g_half_fused
#endif  // M3G_P1B_BASELINE
#endif  // J2ME_M3G_HALF_FUSED_H
