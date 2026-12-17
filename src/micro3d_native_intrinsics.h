#pragma once
// SPDX-License-Identifier: GPL-3.0-or-later
// Wave 3: Native C++ / ARMv7 NEON / 3-Core SMP backend for bundled
// com.mascotcapsule.micro3d.v3 (MascotME Fit32):
//   70: Graphics3D.flushPrimitives()V
//   71: Graphics3D.quickSort(II)V
//   72: Graphics3D.processVertices([S[IIII L.../AffineTrans;)V
//   73: Graphics3D.processLighting([S[IIII L.../AffineTrans;Z)V
//
// Zero changes to bundled .class files or J2S5/J2S6 savestate layout.
// Every class is SHA-256 pinned at load time; every intrinsic pre-validates
// all array/object bounds before mutating Java memory and falls back cleanly
// to original Java bytecode on any mismatch, R4 deterministic mode, profiling
// mode, or explicit rollback toggle (micro3d-native.reference.enable /
// J2ME_MICRO3D_NATIVE_REFERENCE=1).

#include "vm_rs_fallback.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

namespace micro3d_native {

inline bool enabled = true;
inline bool parallel_enabled = true;

struct Stats {
    uint64_t flush_hits = 0, flush_fallbacks = 0, flush_parallel = 0;
    uint64_t prims_drawn = 0;
    uint64_t sort_hits = 0, sort_fallbacks = 0;
    uint64_t vtx_hits = 0, vtx_fallbacks = 0;
    uint64_t light_hits = 0, light_fallbacks = 0;
};
inline Stats stats;

enum PinId : uint8_t {
    PinG3D = 0,
    PinRasterizer = 1,
    PinTexture = 2,
    PinFigure = 3,
    PinLight = 4,
    PinAffineTrans = 5,
    PinVector3D = 6,
    PinUtil3D = 7,
    PinCount = 8
};

struct SlotCache {
    uint64_t epoch = 0;
    int cids[PinCount] = {-1, -1, -1, -1, -1, -1, -1, -1};
    // Graphics3D instance field slots
    int g_primData = -1, g_primitiveClip = -1, g_clipRegions = -1;
    int g_sortPrimIdx = -1, g_sortPrimCount = -1, g_textures = -1;
    int g_frameBuffer = -1, g_fbWidth = -1, g_fbHeight = -1;
    int g_clipX = -1, g_clipY = -1, g_clipW = -1, g_clipH = -1;
    int g_tranVtx = -1, g_projVtx = -1, g_projectedXY = -1;
    int g_lightVtx = -1, g_envUVs = -1;
    int g_projScaleX = -1, g_projScaleY = -1, g_drawCenterX = -1, g_drawCenterY = -1;
    int g_projectionMode = -1, g_projNear = -1;
    int g_efxLight = -1, g_efxToon = -1, g_tmpVec = -1;
    bool g_ready = false;

    // Texture instance field slots
    int t_bitmapData = -1, t_envmapData = -1, t_widthBit = -1;
    int t_origPalette = -1, t_palette = -1, t_shadedPaletteCache = -1;
    int t_firstColorIsBlack = -1;
    bool t_ready = false;

    // Light instance field slots
    int l_direction = -1, l_parallel = -1, l_ambient = -1;
    bool l_ready = false;

    // AffineTrans instance field slots
    int a_m[12] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
    bool a_ready = false;

    // Vector3D instance field slots
    int v_x = -1, v_y = -1, v_z = -1;
    bool v_ready = false;

    void reset(uint64_t ep) {
        *this = SlotCache{};
        epoch = ep;
    }
};
inline SlotCache g_pins;

static inline int find_inst_slot(int cid, const char* name, const char* desc) {
    Field* f = find_field(cid, name, desc);
    return (f && !f->is_static && f->slot >= 0) ? f->slot : -1;
}

static void bind_layout(int cid, const std::vector<uint8_t>& bytes) {
    if (cid < 0 || size_t(cid) >= VMS_CL(g_classes).size()) return;
    if (g_pins.epoch != resver::g_epoch) g_pins.reset(resver::g_epoch);
    const Class& c = VMS_CL(g_classes)[size_t(cid)];
    static constexpr char kPrefix[] = "com/mascotcapsule/micro3d/v3/";
    if (c.name.compare(0, sizeof(kPrefix) - 1u, kPrefix) != 0) return;

    static constexpr const char* kPins[PinCount][2] = {
        {"com/mascotcapsule/micro3d/v3/Graphics3D", "ae909e1cccc4dcd8c218141c2cbcdad396926aff071abfa9a62078d0c70197e4"},
        {"com/mascotcapsule/micro3d/v3/Rasterizer", "a4ea1e50d7714e80198425e9b49bec93646e17004b1c8ed16c4ed19ab83ab63b"},
        {"com/mascotcapsule/micro3d/v3/Texture",    "c8529d515546fa85c25e0271f3113f63ae0c5ddf874fbc188632add9dadaa672"},
        {"com/mascotcapsule/micro3d/v3/Figure",     "87eae69b6badbebafe35a8cf19eb4a087339cd3fda5f541373e28febbd43f3c3"},
        {"com/mascotcapsule/micro3d/v3/Light",      "d4a76b78c111387d78988cf2533e3e8608a3711ec21107844c203cc7c5d17a16"},
        {"com/mascotcapsule/micro3d/v3/AffineTrans","e9b87665254666d2042ecb64f3b0989f55eeb6ebf5c623a8c5ee2665ed0f2520"},
        {"com/mascotcapsule/micro3d/v3/Vector3D",   "8cd6b907b85f148cde6c9118eb785964760ab96bab8102e39716bd4e040d64a5"},
        {"com/mascotcapsule/micro3d/v3/Util3D",     "5173b09e0a3415e397ef721d1b62079949cb6f99754de1b07fa99a552b24c703"},
    };
    int matched = -1;
    for (int i = 0; i < PinCount; ++i) {
        if (c.name == kPins[i][0]) {
            if (rms_jar_identity(bytes.data(), bytes.size()) != kPins[i][1]) return;
            matched = i;
            break;
        }
    }
    if (matched < 0) return;
    g_pins.cids[matched] = cid;

    if (matched == PinG3D) {
        g_pins.g_primData       = find_inst_slot(cid, "primData", "[I");
        g_pins.g_primitiveClip  = find_inst_slot(cid, "primitiveClip", "[I");
        g_pins.g_clipRegions    = find_inst_slot(cid, "clipRegions", "[I");
        g_pins.g_sortPrimIdx    = find_inst_slot(cid, "sortPrimIdx", "[I");
        g_pins.g_sortPrimCount  = find_inst_slot(cid, "sortPrimCount", "I");
        g_pins.g_textures       = find_inst_slot(cid, "textures", "[Lcom/mascotcapsule/micro3d/v3/Texture;");
        g_pins.g_frameBuffer    = find_inst_slot(cid, "frameBuffer", "[I");
        g_pins.g_fbWidth        = find_inst_slot(cid, "fbWidth", "I");
        g_pins.g_fbHeight       = find_inst_slot(cid, "fbHeight", "I");
        g_pins.g_clipX          = find_inst_slot(cid, "clipX", "I");
        g_pins.g_clipY          = find_inst_slot(cid, "clipY", "I");
        g_pins.g_clipW          = find_inst_slot(cid, "clipW", "I");
        g_pins.g_clipH          = find_inst_slot(cid, "clipH", "I");
        g_pins.g_tranVtx        = find_inst_slot(cid, "tranVtx", "[I");
        g_pins.g_projVtx        = find_inst_slot(cid, "projVtx", "[I");
        g_pins.g_projectedXY    = find_inst_slot(cid, "projectedXY", "[J");
        g_pins.g_lightVtx       = find_inst_slot(cid, "lightVtx", "[S");
        g_pins.g_envUVs         = find_inst_slot(cid, "envUVs", "[S");
        g_pins.g_projScaleX     = find_inst_slot(cid, "projScaleX", "I");
        g_pins.g_projScaleY     = find_inst_slot(cid, "projScaleY", "I");
        g_pins.g_drawCenterX    = find_inst_slot(cid, "drawCenterX", "I");
        g_pins.g_drawCenterY    = find_inst_slot(cid, "drawCenterY", "I");
        g_pins.g_projectionMode = find_inst_slot(cid, "projectionMode", "I");
        g_pins.g_projNear       = find_inst_slot(cid, "projNear", "I");
        g_pins.g_efxLight       = find_inst_slot(cid, "efxLight", "Lcom/mascotcapsule/micro3d/v3/Light;");
        g_pins.g_efxToon        = find_inst_slot(cid, "efxToon", "Z");
        g_pins.g_tmpVec         = find_inst_slot(cid, "tmpVec", "Lcom/mascotcapsule/micro3d/v3/Vector3D;");
        g_pins.g_ready =
            g_pins.g_primData >= 0 && g_pins.g_primitiveClip >= 0 && g_pins.g_clipRegions >= 0 &&
            g_pins.g_sortPrimIdx >= 0 && g_pins.g_sortPrimCount >= 0 && g_pins.g_textures >= 0 &&
            g_pins.g_frameBuffer >= 0 && g_pins.g_fbWidth >= 0 && g_pins.g_fbHeight >= 0 &&
            g_pins.g_clipX >= 0 && g_pins.g_clipY >= 0 && g_pins.g_clipW >= 0 && g_pins.g_clipH >= 0 &&
            g_pins.g_tranVtx >= 0 && g_pins.g_projVtx >= 0 && g_pins.g_projectedXY >= 0 &&
            g_pins.g_lightVtx >= 0 && g_pins.g_envUVs >= 0 &&
            g_pins.g_projScaleX >= 0 && g_pins.g_projScaleY >= 0 &&
            g_pins.g_drawCenterX >= 0 && g_pins.g_drawCenterY >= 0 &&
            g_pins.g_projectionMode >= 0 && g_pins.g_projNear >= 0 &&
            g_pins.g_efxLight >= 0 && g_pins.g_efxToon >= 0 && g_pins.g_tmpVec >= 0;
    } else if (matched == PinTexture) {
        g_pins.t_bitmapData         = find_inst_slot(cid, "bitmapData", "[B");
        g_pins.t_envmapData         = find_inst_slot(cid, "envmapData", "[I");
        g_pins.t_widthBit           = find_inst_slot(cid, "widthBit", "I");
        g_pins.t_origPalette        = find_inst_slot(cid, "origPalette", "[I");
        g_pins.t_palette            = find_inst_slot(cid, "palette", "[I");
        g_pins.t_shadedPaletteCache = find_inst_slot(cid, "shadedPaletteCache", "[[I");
        g_pins.t_firstColorIsBlack  = find_inst_slot(cid, "firstColorIsBlack", "Z");
        g_pins.t_ready =
            g_pins.t_bitmapData >= 0 && g_pins.t_envmapData >= 0 && g_pins.t_widthBit >= 0 &&
            g_pins.t_origPalette >= 0 && g_pins.t_palette >= 0 &&
            g_pins.t_shadedPaletteCache >= 0 && g_pins.t_firstColorIsBlack >= 0;
    } else if (matched == PinLight) {
        g_pins.l_direction = find_inst_slot(cid, "direction", "Lcom/mascotcapsule/micro3d/v3/Vector3D;");
        g_pins.l_parallel  = find_inst_slot(cid, "parallel", "I");
        g_pins.l_ambient   = find_inst_slot(cid, "ambient", "I");
        g_pins.l_ready = g_pins.l_direction >= 0 && g_pins.l_parallel >= 0 && g_pins.l_ambient >= 0;
    } else if (matched == PinAffineTrans) {
        static constexpr const char* kNames[12] = {
            "m00","m01","m02","m03","m10","m11","m12","m13","m20","m21","m22","m23"
        };
        g_pins.a_ready = true;
        for (int k = 0; k < 12; ++k) {
            g_pins.a_m[k] = find_inst_slot(cid, kNames[k], "I");
            if (g_pins.a_m[k] < 0) g_pins.a_ready = false;
        }
    } else if (matched == PinVector3D) {
        g_pins.v_x = find_inst_slot(cid, "x", "I");
        g_pins.v_y = find_inst_slot(cid, "y", "I");
        g_pins.v_z = find_inst_slot(cid, "z", "I");
        g_pins.v_ready = g_pins.v_x >= 0 && g_pins.v_y >= 0 && g_pins.v_z >= 0;
    }
}

static inline bool pin_ready(PinId id) {
    if (g_pins.epoch != resver::g_epoch) return false;
    const int cid = g_pins.cids[id];
    if (cid < 0 || size_t(cid) >= VMS_CL(g_classes).size()) return false;
    const Class& c = VMS_CL(g_classes)[size_t(cid)];
    return c.init_state == 2;
}

static inline bool pin_loaded(PinId id) {
    if (g_pins.epoch != resver::g_epoch) return false;
    const int cid = g_pins.cids[id];
    return cid >= 0 && size_t(cid) < VMS_CL(g_classes).size();
}

// A bundled Micro3D helper class (Rasterizer, Figure, Util3D) may not have been
// loaded yet when Graphics3D.flushPrimitives() runs for the first time (e.g.
// Figure.MAT_* are compile-time constants inlined into Graphics3D.class, and
// Rasterizer is bypassed once native flushPrimitives runs). Accept it if either
// its loaded bytes matched the SHA-256 pin OR it is neither loaded nor shadowed
// in the active JAR (so the VM could only load the bundled romfs class).
static inline bool pin_or_unshadowed(PinId id, const char* cls_name, const char* jar_entry) {
    if (pin_loaded(id)) return true;
    if (g_pins.epoch != resver::g_epoch) return false;
    if (VMS_CL(g_class_index).find(cls_name) != VMS_CL(g_class_index).end()) return false;
    if (VMS_CL(g_jar_files).find(jar_entry) != VMS_CL(g_jar_files).end()) return false;
    return true;
}

static inline uint8_t classify_method(const Class& cls, const Method* mm) {
    if (!mm || mm->native || (mm->flags & 0x0028)) return 0; // non-static, non-synchronized
    if (g_pins.epoch != resver::g_epoch || g_pins.cids[PinG3D] < 0 ||
        mm->class_id != g_pins.cids[PinG3D] || !g_pins.g_ready) return 0;
    if (mm->name == "flushPrimitives" && mm->desc == "()V") return 70;
    if (mm->name == "quickSort" && mm->desc == "(II)V") return 71;
    if (mm->name == "processVertices" &&
        mm->desc == "([S[IIIILcom/mascotcapsule/micro3d/v3/AffineTrans;)V") return 72;
    if (mm->name == "processLighting" &&
        mm->desc == "([S[IIIILcom/mascotcapsule/micro3d/v3/AffineTrans;Z)V") return 73;
    return 0;
}

// ---------------------------------------------------------------------------
// Wrapping Java 32-bit / 64-bit integer helpers (zero C++ signed-overflow UB)
// ---------------------------------------------------------------------------
static inline int32_t iadd(int32_t a, int32_t b) { return int_bits(uint32_t(a) + uint32_t(b)); }
static inline int32_t isub(int32_t a, int32_t b) { return int_bits(uint32_t(a) - uint32_t(b)); }
static inline int32_t imul(int32_t a, int32_t b) { return int_bits(uint32_t(a) * uint32_t(b)); }
static inline int32_t ishl(int32_t a, unsigned s) { return int_bits(uint32_t(a) << (s & 31u)); }
static inline int32_t isar(int32_t a, unsigned s) {
    s &= 31u;
    const uint32_t u = uint32_t(a);
    return int_bits((u >> s) | ((a < 0 && s != 0u) ? (~0u << (32u - s)) : 0u));
}
static inline int32_t idiv(int32_t a, int32_t b) {
    return (a == INT32_MIN && b == -1) ? INT32_MIN : (a / b);
}
static inline int64_t ladd(int64_t a, int64_t b) { return long_bits(uint64_t(a) + uint64_t(b)); }
static inline int64_t lsub(int64_t a, int64_t b) { return long_bits(uint64_t(a) - uint64_t(b)); }
static inline int64_t lmul(int64_t a, int64_t b) { return long_bits(uint64_t(a) * uint64_t(b)); }
static inline int64_t lsar(int64_t a, unsigned s) {
    s &= 63u;
    const uint64_t u = uint64_t(a);
    return long_bits((u >> s) | ((a < 0 && s != 0u) ? (~uint64_t(0) << (64u - s)) : uint64_t(0)));
}
static inline int32_t clamp_long(int64_t v, int32_t lo, int32_t hi) {
    return v < int64_t(lo) ? lo : (v > int64_t(hi) ? hi : int32_t(v));
}

static inline int64_t get_coord(const int32_t* data, int off) {
    const uint64_t lo = uint32_t(data[off]);
    const uint64_t hi = uint32_t(data[off + 1]);
    return long_bits((hi << 32) | lo);
}
static inline bool wide_coord(int64_t v) { return v < -32768 || v > 32767; }

static inline int64_t add_coord(int64_t a, int64_t b) {
    const int64_t sum = ladd(a, b);
    return ((a ^ sum) & (b ^ sum)) < 0 ? (a < 0 ? INT64_MIN : INT64_MAX) : sum;
}
static inline int64_t sprite_term(int32_t trig, int64_t sz) {
    return ladd(lmul(lsar(sz, 13), int64_t(trig)), lsar(lmul(sz & 8191, int64_t(trig)), 13));
}
static inline int64_t sprite_coord(int64_t center, int32_t trigA, int64_t sizeA, int32_t signA,
                                   int32_t trigB, int64_t sizeB, int32_t signB) {
    return add_coord(add_coord(center, lmul(sprite_term(trigA, sizeA), int64_t(signA))),
                     lmul(sprite_term(trigB, sizeB), int64_t(signB)));
}
static inline int32_t util3d_sine(int32_t p, int32_t scale) {
    constexpr double kPiOver2048 = 3.14159265358979323846 / 2048.0;
    return java_fp_integer<int32_t>(std::floor(std::sin(double(p & 4095) * kPiOver2048) * double(scale) + 0.5));
}

// ---------------------------------------------------------------------------
// Exact MascotME pixel blend & shade primitives
// ---------------------------------------------------------------------------
static inline uint32_t shade_color(uint32_t rgb, int32_t shade) {
    if (shade < 0) shade = 0;
    else if (shade > 31) shade = 31;
    const uint32_t r = (((rgb >> 16) & 255u) * uint32_t(shade)) / 31u;
    const uint32_t g = (((rgb >> 8) & 255u) * uint32_t(shade)) / 31u;
    const uint32_t b = ((rgb & 255u) * uint32_t(shade)) / 31u;
    return 0xff000000u | (r << 16) | (g << 8) | b;
}

static inline uint32_t blend_half(uint32_t src, uint32_t dst) {
    return 0xff000000u | ((dst & src) + (((dst ^ src) >> 1) & 0x7f7f7fu));
}
static inline uint32_t blend_add(uint32_t src, uint32_t dst) {
    const uint32_t tmp = (((dst + src - ((dst ^ src) & 0x01010101u)) >> 8) & 0x010101u) * 0xffu;
    return 0xff000000u | (dst + src - tmp) | tmp;
}
static inline uint32_t blend_sub(uint32_t src, uint32_t dst) {
    const uint32_t nd = ~dst;
    const uint32_t tmp = (((nd + src - ((nd ^ src) & 0x01010101u)) >> 8) & 0x010101u) * 0xffu;
    return 0xff000000u | ((dst | tmp) - (src | tmp));
}
static inline uint32_t blend_pixel(uint32_t src, uint32_t dst, int mode) {
    if (mode == 2) return blend_add(src, dst);
    if (mode == 3) return blend_sub(src, dst);
    return blend_half(src, dst);
}

#if defined(__ARM_NEON)
static inline uint32x4_t neon_blend_half4(uint32x4_t src, uint32x4_t dst) {
    const uint8x16_t avg = vhaddq_u8(vreinterpretq_u8_u32(dst), vreinterpretq_u8_u32(src));
    return vorrq_u32(vreinterpretq_u32_u8(avg), vdupq_n_u32(0xff000000u));
}
static inline uint32x4_t neon_blend_add4(uint32x4_t src, uint32x4_t dst) {
    const uint8x16_t sum = vqaddq_u8(vreinterpretq_u8_u32(dst), vreinterpretq_u8_u32(src));
    return vorrq_u32(vreinterpretq_u32_u8(sum), vdupq_n_u32(0xff000000u));
}
static inline uint32x4_t neon_blend_sub4(uint32x4_t src, uint32x4_t dst) {
    const uint8x16_t dif = vqsubq_u8(vreinterpretq_u8_u32(dst), vreinterpretq_u8_u32(src));
    return vorrq_u32(vreinterpretq_u32_u8(dif), vdupq_n_u32(0xff000000u));
}
#endif

// ---------------------------------------------------------------------------
// Texture snapshot (validated once per flushPrimitives before any band runs)
// ---------------------------------------------------------------------------
struct TexView {
    const uint8_t* bitmap = nullptr;
    uint32_t bmp_mask = 0;
    const uint32_t* envmap = nullptr;
    uint32_t env_mask = 0;
    const uint32_t* palette = nullptr;
    const uint32_t* orig_palette = nullptr;
    uint32_t pal_len = 0;
    uint32_t orig_pal_len = 0;
    int width_bit = 0;
    bool first_color_black = false;
    bool valid_model = false;
    bool valid_env = false;
};

static inline bool read_tex_view(int tex_ref, TexView& out) {
    out = TexView{};
    if (tex_ref <= 0 || size_t(tex_ref) >= VMS_HEAP(g_heap).size()) return false;
    const Obj& o = VMS_HEAP(g_heap)[size_t(tex_ref)];
    if (o.cls != g_pins.cids[PinTexture] || !g_pins.t_ready) return false;
    out.width_bit = o.fields[size_t(g_pins.t_widthBit)].i;
    out.first_color_black = o.fields[size_t(g_pins.t_firstColorIsBlack)].i != 0;
    if (out.width_bit < 0 || out.width_bit > 15) return false;

    const int bmp_ref = o.fields[size_t(g_pins.t_bitmapData)].ref;
    const int pal_ref = o.fields[size_t(g_pins.t_palette)].ref;
    const int opal_ref = o.fields[size_t(g_pins.t_origPalette)].ref;
    if (bmp_ref > 0 && pal_ref > 0 && opal_ref > 0) {
        const ArrayStorage* bmp = m3g_array(bmp_ref, "[B", 1);
        const ArrayStorage* pal = m3g_array(pal_ref, "[I", 256);
        const ArrayStorage* opal = m3g_array(opal_ref, "[I", 256);
        if (bmp && pal && opal && (bmp->size() & (bmp->size() - 1u)) == 0 &&
            bmp->byte_data() && pal->int_data() && opal->int_data()) {
            out.bitmap = bmp->byte_data();
            out.bmp_mask = uint32_t(bmp->size() - 1u);
            out.palette = reinterpret_cast<const uint32_t*>(pal->int_data());
            out.orig_palette = reinterpret_cast<const uint32_t*>(opal->int_data());
            out.pal_len = uint32_t(pal->size());
            out.orig_pal_len = uint32_t(opal->size());
            out.valid_model = true;
        }
    }
    const int env_ref = o.fields[size_t(g_pins.t_envmapData)].ref;
    if (env_ref > 0) {
        const ArrayStorage* env = m3g_array(env_ref, "[I", 1);
        if (env && (env->size() & (env->size() - 1u)) == 0 && env->int_data()) {
            out.envmap = reinterpret_cast<const uint32_t*>(env->int_data());
            out.env_mask = uint32_t(env->size() - 1u);
            out.valid_env = true;
        }
    }
    return out.valid_model || out.valid_env;
}

// ---------------------------------------------------------------------------
// Exact port of Rasterizer.drawLine (with optional 8-row SMP band filter)
// ---------------------------------------------------------------------------
static inline int64_t line_offset(int64_t minor, int64_t step, int64_t major) {
    const int64_t num = ladd(lmul(minor, step), (major - 1) / 2);
    if (num >= 0) return num / major;
    const uint64_t q = ((uint64_t(num) >> 1) / uint64_t(major)) << 1;
    const uint64_t rem = uint64_t(num) - q * uint64_t(major);
    return int64_t(rem >= uint64_t(major) ? q + 1u : q);
}

static void draw_line_band(uint32_t* __restrict__ fb, int fbW,
                           int clipX1, int clipY1, int clipX2, int clipY2,
                           int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                           uint32_t color, int blendMode, int band, int num_bands) {
    if (clipX2 <= clipX1 || clipY2 <= clipY1) return;
    const int64_t dx_raw = int64_t(x1) - int64_t(x0);
    const int64_t dy_raw = int64_t(y1) - int64_t(y0);
    const int64_t dx = dx_raw < 0 ? -dx_raw : dx_raw;
    const int64_t dy = dy_raw < 0 ? -dy_raw : dy_raw;
    const int32_t sx = x0 < x1 ? 1 : -1;
    const int32_t sy = y0 < y1 ? 1 : -1;
    const bool horiz = dx >= dy;
    const int64_t major = horiz ? dx : dy;
    const int64_t minor = horiz ? dy : dx;
    const int32_t origin = horiz ? x0 : y0;
    const int32_t dir = horiz ? sx : sy;
    const int32_t low = horiz ? clipX1 : clipY1;
    const int32_t high = horiz ? clipX2 : clipY2;
    int64_t start, end;
    if (dir > 0) {
        start = std::max<int64_t>(0, int64_t(low) - int64_t(origin));
        end = std::min<int64_t>(major, int64_t(high) - 1 - int64_t(origin));
    } else {
        start = std::max<int64_t>(0, int64_t(origin) - int64_t(high) + 1);
        end = std::min<int64_t>(major, int64_t(origin) - int64_t(low));
    }
    int64_t offset = major == 0 ? 0 : line_offset(minor, start, major);
    int64_t rem = major == 0 ? 0 : lsub(ladd(lmul(minor, start), (major - 1) / 2), lmul(offset, major));
    for (int64_t step = start; step <= end; ++step) {
        const int32_t x = int32_t(int64_t(x0) + int64_t(sx) * (horiz ? step : offset));
        const int32_t y = int32_t(int64_t(y0) + int64_t(sy) * (horiz ? offset : step));
        if (x >= clipX1 && x < clipX2 && y >= clipY1 && y < clipY2) {
            if (num_bands == 1 || ((unsigned(y) >> 3u) % unsigned(num_bands)) == unsigned(band)) {
                const size_t idx = size_t(y) * size_t(fbW) + size_t(x);
                fb[idx] = (blendMode == 0) ? color : blend_pixel(color, fb[idx], blendMode);
            }
        }
        rem = ladd(rem, minor);
        if (rem >= major && major != 0) { rem = lsub(rem, major); ++offset; }
    }
}

// ---------------------------------------------------------------------------
// Exact port of Rasterizer.fillTriangleWide (with optional 8-row band filter)
// ---------------------------------------------------------------------------
static inline double wide_edge(double ax, double ay, double bx, double by, double px, double py) {
    return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
}
static inline bool wide_inside(double val, double orient, double ax, double ay, double bx, double by) {
    val *= orient;
    if (val != 0.0) return val > 0.0;
    const double dx = (bx - ax) * orient, dy = (by - ay) * orient;
    return dy < 0.0 || (dy == 0.0 && dx > 0.0);
}

static void fill_triangle_wide_band(uint32_t* __restrict__ fb, int fbW,
                                    int left, int top, int right, int bottom,
                                    int64_t x0, int64_t y0, int64_t x1, int64_t y1, int64_t x2, int64_t y2,
                                    const TexView* tex, uint32_t color, bool colorKey,
                                    int32_t au, int32_t av, int32_t bu, int32_t bv, int32_t cu, int32_t cv,
                                    int32_t as, int32_t bs, int32_t cs,
                                    const TexView* env,
                                    int32_t aeu, int32_t aev, int32_t beu, int32_t bev, int32_t ceu, int32_t cev,
                                    int blend, int band, int num_bands) {
    if (right <= left || bottom <= top) return;
    const double ax = double(x0), ay = double(y0);
    const double bx = double(x1), by = double(y1);
    const double cx = double(x2), cy = double(y2);
    const double area = wide_edge(ax, ay, bx, by, cx, cy);
    if (area == 0.0) return;
    const double minX = std::min(ax, std::min(bx, cx)), maxX = std::max(ax, std::max(bx, cx));
    const double minY = std::min(ay, std::min(by, cy)), maxY = std::max(ay, std::max(by, cy));
    if (maxX < double(left) || minX >= double(right) || maxY < double(top) || minY >= double(bottom)) return;
    const int firstX = int(std::max(double(left), std::ceil(minX)));
    const int lastX  = int(std::min(double(right - 1), std::floor(maxX)));
    const int firstY = int(std::max(double(top), std::ceil(minY)));
    const int lastY  = int(std::min(double(bottom - 1), std::floor(maxY)));
    const double orient = area > 0.0 ? 1.0 : -1.0;
    const double FP = 4096.0;
    for (int y = firstY; y <= lastY; ++y) {
        if (num_bands > 1 && ((unsigned(y) >> 3u) % unsigned(num_bands)) != unsigned(band)) continue;
        uint32_t* row = fb + size_t(y) * size_t(fbW);
        for (int x = firstX; x <= lastX; ++x) {
            const double e0 = wide_edge(bx, by, cx, cy, x, y);
            if (!wide_inside(e0, orient, bx, by, cx, cy)) continue;
            const double e1 = wide_edge(cx, cy, ax, ay, x, y);
            if (!wide_inside(e1, orient, cx, cy, ax, ay)) continue;
            const double e2 = wide_edge(ax, ay, bx, by, x, y);
            if (!wide_inside(e2, orient, ax, ay, bx, by)) continue;
            const double wb = e1 / area, wc = e2 / area;
            int32_t shade = java_fp_integer<int32_t>((double(as) + double(isub(bs, as)) * wb + double(isub(cs, as)) * wc) / FP);
            if (shade < 0) shade = 0; else if (shade > 31) shade = 31;
            uint32_t src;
            if (tex) {
                const int32_t u = java_fp_integer<int32_t>(std::floor((double(au) + double(isub(bu, au)) * wb + double(isub(cu, au)) * wc) / FP));
                const int32_t v = java_fp_integer<int32_t>(std::floor((double(av) + double(isub(bv, av)) * wb + double(isub(cv, av)) * wc) / FP));
                const uint32_t idx = tex->bitmap[(uint32_t(ishl(v, unsigned(tex->width_bit))) | uint32_t(u)) & tex->bmp_mask];
                if (colorKey && idx == 0u) continue;
                src = tex->palette[(tex->pal_len == 256u ? 0u : (uint32_t(shade) << 8)) | idx];
            } else {
                src = shade_color(color, shade);
            }
            if (env) {
                const int32_t u = java_fp_integer<int32_t>(std::floor((double(aeu) + double(isub(beu, aeu)) * wb + double(isub(ceu, aeu)) * wc) / FP));
                const int32_t v = java_fp_integer<int32_t>(std::floor((double(aev) + double(isub(bev, aev)) * wb + double(isub(cev, aev)) * wc) / FP));
                const uint32_t epx = env->envmap[(uint32_t(ishl(v, unsigned(env->width_bit))) | uint32_t(u)) & env->env_mask];
                src = blend_add(epx, src);
            }
            row[size_t(x)] = (blend == 0) ? src : blend_pixel(src, row[size_t(x)], blend);
        }
    }
}

// ---------------------------------------------------------------------------
// Unified bit-exact affine triangle rasterizer covering ALL 8 variants:
//   T, TL, TE, TLE, C, CL, CE, CLE x 4 blend modes (0=replace,1=half,2=add,3=sub)
// Supports exact O(1) row-jumping for 3-core 8-row disjoint-band SMP and ARMv7 NEON!
// ---------------------------------------------------------------------------
static inline int first_row_in_band(int y, int band, int num_bands) {
    if (num_bands <= 1) return y;
    const unsigned b = (unsigned(y) >> 3u) % unsigned(num_bands);
    if (b == unsigned(band)) return y;
    const unsigned delta_bands = (unsigned(band) + unsigned(num_bands) - b) % unsigned(num_bands);
    const int base8 = int((unsigned(y) & ~7u) + delta_bands * 8u);
    return base8;
}

template <bool HasTex, bool SmoothLight, bool HasEnv, int BlendMode>
static void raster_affine_half(
    uint32_t* __restrict__ fb, int fbW, int clipX1, int clipX2,
    int y_start, int y_end,
    int32_t x_start, int32_t dx_start, int32_t x_end, int32_t dx_end,
    int32_t u_start, int32_t du_start, int32_t du,
    int32_t v_start, int32_t dv_start, int32_t dv,
    int32_t s_start, int32_t ds_start, int32_t ds,
    int32_t eu_start, int32_t deu_start, int32_t deu,
    int32_t ev_start, int32_t dev_start, int32_t dev,
    const TexView* tex, bool useColorKey, bool fastPath,
    uint32_t shadeOffset, uint32_t flatColor, const uint32_t* shadeLut,
    const TexView* env, int band, int num_bands) {
    if (y_start >= y_end) return;

    // Exact seam-correction before scanline stepping (matches Rasterizer.java).
    if constexpr (HasTex) {
        if (du_start != 0) u_start = iadd(u_start, du_start > 0 ? 1 : -1);
        if (dv_start != 0) v_start = iadd(v_start, dv_start > 0 ? 1 : -1);
    }
    if constexpr (SmoothLight) {
        if (ds_start != 0) s_start = iadd(s_start, ds_start > 0 ? 1 : -1);
    }
    if constexpr (HasEnv) {
        if (deu_start != 0) eu_start = iadd(eu_start, deu_start > 0 ? 1 : -1);
        if (dev_start != 0) ev_start = iadd(ev_start, dev_start > 0 ? 1 : -1);
    }

    const uint8_t* __restrict__ const texBmp = HasTex ? tex->bitmap : nullptr;
    const unsigned texWBit = HasTex ? unsigned(tex->width_bit) : 0u;
    const uint32_t texMask = HasTex ? tex->bmp_mask : 0u;
    const uint32_t* __restrict__ const texPal = HasTex ? (fastPath ? tex->orig_palette : tex->palette) : nullptr;
    int colorKeyIdx = 256;
    if constexpr (HasTex) {
        if (!fastPath) {
            colorKeyIdx = useColorKey ? 0 : 256;
            if constexpr (BlendMode == 2 || BlendMode == 3) {
                if (tex->first_color_black) colorKeyIdx = 0;
            }
        }
    }
    const uint32_t* __restrict__ const envBmp = HasEnv ? env->envmap : nullptr;
    const unsigned envWBit = HasEnv ? unsigned(env->width_bit) : 0u;
    const uint32_t envMask = HasEnv ? env->env_mask : 0u;

    auto advance_rows = [&](int dy) {
        if (dy <= 0) return;
        x_start = iadd(x_start, imul(dx_start, dy));
        x_end   = iadd(x_end,   imul(dx_end,   dy));
        if constexpr (HasTex) {
            u_start = iadd(u_start, imul(du_start, dy));
            v_start = iadd(v_start, imul(dv_start, dy));
        }
        if constexpr (SmoothLight) s_start = iadd(s_start, imul(ds_start, dy));
        if constexpr (HasEnv) {
            eu_start = iadd(eu_start, imul(deu_start, dy));
            ev_start = iadd(ev_start, imul(dev_start, dy));
        }
    };

    int y = first_row_in_band(y_start, band, num_bands);
    if (y >= y_end) return;
    advance_rows(y - y_start);

    constexpr int32_t kFP = 4096;
    while (y < y_end) {
        // Compute contiguous stripe end for this band (whole triangle if num_bands == 1, else up to 8 rows).
        const int stripe_end = (num_bands == 1) ? y_end : std::min(y_end, int((unsigned(y) & ~7u) + 8u));
        for (; y < stripe_end; ++y) {
            int32_t x1 = isar(x_start, 12);
            int32_t x2 = isar(x_end, 12);
            const int32_t sub = kFP - (x_start & (kFP - 1));
            int32_t u = 0, v = 0, s = 0, eu = 0, ev = 0;
            if constexpr (HasTex) {
                u = iadd(u_start, isar(imul(du, sub), 12));
                v = iadd(v_start, isar(imul(dv, sub), 12));
            }
            if constexpr (SmoothLight) {
                s = iadd(s_start, isar(imul(ds, sub), 12));
            }
            if constexpr (HasEnv) {
                eu = iadd(eu_start, isar(imul(deu, sub), 12));
                ev = iadd(ev_start, isar(imul(dev, sub), 12));
            }
            if (x1 < clipX1) {
                const int32_t clip_d = isub(x1, clipX1);
                if constexpr (HasTex) {
                    u = isub(u, imul(du, clip_d));
                    v = isub(v, imul(dv, clip_d));
                }
                if constexpr (SmoothLight) s = isub(s, imul(ds, clip_d));
                if constexpr (HasEnv) {
                    eu = isub(eu, imul(deu, clip_d));
                    ev = isub(ev, imul(dev, clip_d));
                }
                x1 = clipX1;
            }
            if (x2 > clipX2) x2 = clipX2;

            if (x1 < x2) {
                uint32_t* __restrict__ dst = fb + size_t(y) * size_t(fbW) + size_t(x1);
                int count = x2 - x1;

                if constexpr (!HasTex && !SmoothLight && !HasEnv) {
                    // Solid flat color span: full 4-pixel ARMv7 NEON vectorization!
                    int i = 0;
#if defined(__ARM_NEON)
                    const uint32x4_t v_col = vdupq_n_u32(flatColor);
                    for (; i + 4 <= count; i += 4) {
                        if constexpr (BlendMode == 0) {
                            vst1q_u32(dst + i, v_col);
                        } else {
                            const uint32x4_t d = vld1q_u32(dst + i);
                            if constexpr (BlendMode == 1) vst1q_u32(dst + i, neon_blend_half4(v_col, d));
                            else if constexpr (BlendMode == 2) vst1q_u32(dst + i, neon_blend_add4(v_col, d));
                            else vst1q_u32(dst + i, neon_blend_sub4(v_col, d));
                        }
                    }
#endif
                    for (; i < count; ++i) {
                        if constexpr (BlendMode == 0) dst[i] = flatColor;
                        else if constexpr (BlendMode == 1) dst[i] = blend_half(flatColor, dst[i]);
                        else if constexpr (BlendMode == 2) dst[i] = blend_add(flatColor, dst[i]);
                        else dst[i] = blend_sub(flatColor, dst[i]);
                    }
                } else if constexpr (HasTex && !SmoothLight && !HasEnv) {
                    // Flat-shaded textured span (most common Micro3D triangle path!)
                    int i = 0;
                    if (colorKeyIdx == 256) {
                        const uint32_t sh_off = fastPath ? 0u : shadeOffset;
                        for (; i + 4 <= count; i += 4) {
                            const uint32_t i0 = texBmp[(uint32_t(ishl(isar(v, 12), texWBit)) | uint32_t(isar(u, 12))) & texMask];
                            u = iadd(u, du); v = iadd(v, dv);
                            const uint32_t i1 = texBmp[(uint32_t(ishl(isar(v, 12), texWBit)) | uint32_t(isar(u, 12))) & texMask];
                            u = iadd(u, du); v = iadd(v, dv);
                            const uint32_t i2 = texBmp[(uint32_t(ishl(isar(v, 12), texWBit)) | uint32_t(isar(u, 12))) & texMask];
                            u = iadd(u, du); v = iadd(v, dv);
                            const uint32_t i3 = texBmp[(uint32_t(ishl(isar(v, 12), texWBit)) | uint32_t(isar(u, 12))) & texMask];
                            u = iadd(u, du); v = iadd(v, dv);
                            const uint32_t c0 = texPal[sh_off | i0];
                            const uint32_t c1 = texPal[sh_off | i1];
                            const uint32_t c2 = texPal[sh_off | i2];
                            const uint32_t c3 = texPal[sh_off | i3];
                            if constexpr (BlendMode == 0) {
                                dst[i] = c0; dst[i + 1] = c1; dst[i + 2] = c2; dst[i + 3] = c3;
                            } else {
#if defined(__ARM_NEON)
                                const uint32_t tmp_c[4] = {c0, c1, c2, c3};
                                const uint32x4_t vc = vld1q_u32(tmp_c);
                                const uint32x4_t vd = vld1q_u32(dst + i);
                                if constexpr (BlendMode == 1) vst1q_u32(dst + i, neon_blend_half4(vc, vd));
                                else if constexpr (BlendMode == 2) vst1q_u32(dst + i, neon_blend_add4(vc, vd));
                                else vst1q_u32(dst + i, neon_blend_sub4(vc, vd));
#else
                                if constexpr (BlendMode == 1) {
                                    dst[i] = blend_half(c0, dst[i]); dst[i + 1] = blend_half(c1, dst[i + 1]);
                                    dst[i + 2] = blend_half(c2, dst[i + 2]); dst[i + 3] = blend_half(c3, dst[i + 3]);
                                } else if constexpr (BlendMode == 2) {
                                    dst[i] = blend_add(c0, dst[i]); dst[i + 1] = blend_add(c1, dst[i + 1]);
                                    dst[i + 2] = blend_add(c2, dst[i + 2]); dst[i + 3] = blend_add(c3, dst[i + 3]);
                                } else {
                                    dst[i] = blend_sub(c0, dst[i]); dst[i + 1] = blend_sub(c1, dst[i + 1]);
                                    dst[i + 2] = blend_sub(c2, dst[i + 2]); dst[i + 3] = blend_sub(c3, dst[i + 3]);
                                }
#endif
                            }
                        }
                        for (; i < count; ++i) {
                            const uint32_t idx = texBmp[(uint32_t(ishl(isar(v, 12), texWBit)) | uint32_t(isar(u, 12))) & texMask];
                            u = iadd(u, du); v = iadd(v, dv);
                            const uint32_t c = texPal[sh_off | idx];
                            if constexpr (BlendMode == 0) dst[i] = c;
                            else if constexpr (BlendMode == 1) dst[i] = blend_half(c, dst[i]);
                            else if constexpr (BlendMode == 2) dst[i] = blend_add(c, dst[i]);
                            else dst[i] = blend_sub(c, dst[i]);
                        }
                    } else {
                        for (; i < count; ++i) {
                            const uint32_t idx = texBmp[(uint32_t(ishl(isar(v, 12), texWBit)) | uint32_t(isar(u, 12))) & texMask];
                            u = iadd(u, du); v = iadd(v, dv);
                            if (idx != 0u) {
                                const uint32_t c = texPal[shadeOffset | idx];
                                if constexpr (BlendMode == 0) dst[i] = c;
                                else if constexpr (BlendMode == 1) dst[i] = blend_half(c, dst[i]);
                                else if constexpr (BlendMode == 2) dst[i] = blend_add(c, dst[i]);
                                else dst[i] = blend_sub(c, dst[i]);
                            }
                        }
                    }
                } else {
                    // General smooth-lit and/or env-mapped textured or colored spans.
                    for (int i = 0; i < count; ++i) {
                        uint32_t color;
                        if constexpr (HasTex) {
                            const uint32_t idx = texBmp[(uint32_t(ishl(isar(v, 12), texWBit)) | uint32_t(isar(u, 12))) & texMask];
                            u = iadd(u, du); v = iadd(v, dv);
                            const int32_t cur_s = s;
                            const int32_t cur_eu = eu, cur_ev = ev;
                            if constexpr (SmoothLight) s = iadd(s, ds);
                            if constexpr (HasEnv) { eu = iadd(eu, deu); ev = iadd(ev, dev); }
                            if (int(idx) == colorKeyIdx) continue;
                            if constexpr (SmoothLight) {
                                color = texPal[(uint32_t(isar(cur_s, 4)) & 0x1f00u) | idx];
                            } else {
                                color = texPal[shadeOffset | idx];
                            }
                            if constexpr (HasEnv) {
                                const uint32_t epx = envBmp[(uint32_t(ishl(isar(cur_ev, 12), envWBit)) | uint32_t(isar(cur_eu, 12))) & envMask];
                                if (epx != 0u) color = blend_add(epx, color);
                            }
                        } else {
                            if constexpr (SmoothLight) {
                                int32_t sl = isar(s, 12);
                                s = iadd(s, ds);
                                if (sl < 0) sl = 0; else if (sl > 31) sl = 31;
                                color = shadeLut[sl];
                            } else {
                                color = flatColor;
                            }
                            if constexpr (HasEnv) {
                                const uint32_t epx = envBmp[(uint32_t(ishl(isar(ev, 12), envWBit)) | uint32_t(isar(eu, 12))) & envMask];
                                eu = iadd(eu, deu); ev = iadd(ev, dev);
                                if (epx != 0u) color = blend_add(epx, color);
                            }
                        }
                        if constexpr (BlendMode == 0) dst[i] = color;
                        else if constexpr (BlendMode == 1) dst[i] = blend_half(color, dst[i]);
                        else if constexpr (BlendMode == 2) dst[i] = blend_add(color, dst[i]);
                        else dst[i] = blend_sub(color, dst[i]);
                    }
                }
            }
            // Step edge iterators to y + 1.
            x_start = iadd(x_start, dx_start);
            x_end   = iadd(x_end,   dx_end);
            if constexpr (HasTex) { u_start = iadd(u_start, du_start); v_start = iadd(v_start, dv_start); }
            if constexpr (SmoothLight) s_start = iadd(s_start, ds_start);
            if constexpr (HasEnv) { eu_start = iadd(eu_start, deu_start); ev_start = iadd(ev_start, dev_start); }
        }
        if (num_bands > 1 && y < y_end) {
            const int skip = (num_bands - 1) * 8;
            if (y + skip >= y_end) break;
            advance_rows(skip);
            y += skip;
        }
    }
}

template <bool HasTex, bool SmoothLight, bool HasEnv>
static void fill_triangle_affine(
    uint32_t* __restrict__ fb, int fbW,
    int clipX1, int clipY1, int clipX2, int clipY2,
    int32_t ax, int32_t ay, int32_t bx, int32_t by, int32_t cx, int32_t cy,
    int32_t au, int32_t av, int32_t bu, int32_t bv, int32_t cu, int32_t cv,
    const TexView* tex, bool useColorKey, uint32_t polyColor,
    int32_t as, int32_t bs, int32_t cs,
    int32_t aeu, int32_t aev, int32_t beu, int32_t bev, int32_t ceu, int32_t cev,
    const TexView* env, int blendMode, int band, int num_bands) {
    // Exact vertex sort by y (matches Rasterizer.java 3-swap network).
    auto swap_v = [](int32_t& x1, int32_t& y1, int32_t& u1, int32_t& v1, int32_t& s1, int32_t& eu1, int32_t& ev1,
                     int32_t& x2, int32_t& y2, int32_t& u2, int32_t& v2, int32_t& s2, int32_t& eu2, int32_t& ev2) {
        std::swap(x1, x2); std::swap(y1, y2);
        if constexpr (HasTex) { std::swap(u1, u2); std::swap(v1, v2); }
        if constexpr (SmoothLight) std::swap(s1, s2);
        if constexpr (HasEnv) { std::swap(eu1, eu2); std::swap(ev1, ev2); }
    };
    if (ay > by) swap_v(ax, ay, au, av, as, aeu, aev, bx, by, bu, bv, bs, beu, bev);
    if (by > cy) swap_v(bx, by, bu, bv, bs, beu, bev, cx, cy, cu, cv, cs, ceu, cev);
    if (ay > by) swap_v(ax, ay, au, av, as, aeu, aev, bx, by, bu, bv, bs, beu, bev);

    if (cy == ay) return;
    if (cy <= clipY1 || ay >= clipY2) return;

    uint32_t shadeOffset = 0;
    bool fastPath = false;
    uint32_t flatColor = 0;
    uint32_t shadeLut[32];
    if constexpr (HasTex && !SmoothLight) {
        shadeOffset = uint32_t(isar(as, 4)) & 0xff00u;
        if constexpr (!HasEnv) {
            fastPath = !useColorKey &&
                ((isar(as, 12) == 31 && tex->pal_len > 256u) || (as == 0 && tex->pal_len == 256u));
        }
    } else if constexpr (!HasTex && !SmoothLight) {
        flatColor = shade_color(polyColor, isar(as, 12));
    } else if constexpr (!HasTex && SmoothLight) {
        const uint32_t base = polyColor & 0x00ffffffu;
        for (int i = 0; i < 32; ++i) shadeLut[i] = shade_color(base, i);
    }

    int32_t tempI = isub(cy, ay);
    const int32_t dx_start = idiv(ishl(isub(cx, ax), 12), tempI);
    const int32_t du_start = HasTex ? idiv(isub(cu, au), tempI) : 0;
    const int32_t dv_start = HasTex ? idiv(isub(cv, av), tempI) : 0;
    const int32_t ds_start = SmoothLight ? idiv(isub(cs, as), tempI) : 0;
    const int32_t deu_start = HasEnv ? idiv(isub(ceu, aeu), tempI) : 0;
    const int32_t dev_start = HasEnv ? idiv(isub(cev, aev), tempI) : 0;

    int32_t dx_end = 0, du_end = 0, dv_end = 0, ds_end = 0, deu_end = 0, dev_end = 0;
    if (by != ay) {
        tempI = isub(by, ay);
        dx_end = idiv(ishl(isub(bx, ax), 12), tempI);
        if constexpr (HasTex) { du_end = idiv(isub(bu, au), tempI); dv_end = idiv(isub(bv, av), tempI); }
        if constexpr (SmoothLight) ds_end = idiv(isub(bs, as), tempI);
        if constexpr (HasEnv) { deu_end = idiv(isub(beu, aeu), tempI); dev_end = idiv(isub(bev, aev), tempI); }
    }

    // Scanline horizontal derivatives (matching Rasterizer.java symmetric ceil)
    tempI = isub(by, ay);
    int32_t x_start = iadd(ishl(ax, 12), imul(dx_start, tempI));
    int32_t u_start = HasTex ? iadd(au, imul(du_start, tempI)) : 0;
    int32_t v_start = HasTex ? iadd(av, imul(dv_start, tempI)) : 0;
    int32_t s_start = SmoothLight ? iadd(as, imul(ds_start, tempI)) : 0;
    int32_t eu_start = HasEnv ? iadd(aeu, imul(deu_start, tempI)) : 0;
    int32_t ev_start = HasEnv ? iadd(aev, imul(dev_start, tempI)) : 0;

    int32_t x_end = ishl(bx, 12);
    int32_t u_end = bu, v_end = bv, s_end = bs, eu_end = beu, ev_end = bev;

    int32_t du = 0, dv = 0, ds = 0, deu = 0, dev = 0;
    if constexpr (HasTex || SmoothLight || HasEnv) {
        tempI = isar(isub(x_start, x_end), 12);
        if (tempI < 0) tempI = isub(tempI, 1); else tempI = iadd(tempI, 1);
        if constexpr (HasTex) { du = idiv(isub(u_start, u_end), tempI); dv = idiv(isub(v_start, v_end), tempI); }
        if constexpr (SmoothLight) ds = idiv(isub(s_start, s_end), tempI);
        if constexpr (HasEnv) { deu = idiv(isub(eu_start, eu_end), tempI); dev = idiv(isub(ev_start, ev_end), tempI); }
    }

    x_end = x_start = ishl(ax, 12);
    u_end = u_start = au; v_end = v_start = av;
    s_end = s_start = as;
    eu_end = eu_start = aeu; ev_end = ev_start = aev;

    int32_t y_start = ay, y_end = by;
    for (int half = 0; half < 2; ++half) {
        if (y_end > clipY1) {
            if (y_start < clipY1) {
                tempI = isub(y_start, clipY1);
                x_start = isub(x_start, imul(dx_start, tempI));
                x_end   = isub(x_end,   imul(dx_end,   tempI));
                if constexpr (HasTex) {
                    u_start = isub(u_start, imul(du_start, tempI));
                    v_start = isub(v_start, imul(dv_start, tempI));
                    u_end   = isub(u_end,   imul(du_end,   tempI));
                    v_end   = isub(v_end,   imul(dv_end,   tempI));
                }
                if constexpr (SmoothLight) {
                    s_start = isub(s_start, imul(ds_start, tempI));
                    s_end   = isub(s_end,   imul(ds_end,   tempI));
                }
                if constexpr (HasEnv) {
                    eu_start = isub(eu_start, imul(deu_start, tempI));
                    ev_start = isub(ev_start, imul(dev_start, tempI));
                    eu_end   = isub(eu_end,   imul(deu_end,   tempI));
                    ev_end   = isub(ev_end,   imul(dev_end,   tempI));
                }
                y_start = clipY1;
            }
            int32_t x1, x2, dx_l, dx_r;
            int32_t u = 0, v = 0, du_l = 0, dv_l = 0;
            int32_t s = 0, ds_l = 0;
            int32_t eu = 0, ev = 0, deu_l = 0, dev_l = 0;
            if (x_start < x_end || (x_start == x_end && dx_start < dx_end)) {
                x1 = x_start; dx_l = dx_start; x2 = x_end; dx_r = dx_end;
                if constexpr (HasTex) { u = u_start; v = v_start; du_l = du_start; dv_l = dv_start; }
                if constexpr (SmoothLight) { s = s_start; ds_l = ds_start; }
                if constexpr (HasEnv) { eu = eu_start; ev = ev_start; deu_l = deu_start; dev_l = dev_start; }
            } else {
                x1 = x_end; dx_l = dx_end; x2 = x_start; dx_r = dx_start;
                if constexpr (HasTex) { u = u_end; v = v_end; du_l = du_end; dv_l = dv_end; }
                if constexpr (SmoothLight) { s = s_end; ds_l = ds_end; }
                if constexpr (HasEnv) { eu = eu_end; ev = ev_end; deu_l = deu_end; dev_l = dev_end; }
            }
            const int32_t y_end_draw = y_end < clipY2 ? y_end : clipY2;
            switch (blendMode) {
                case 1:
                    raster_affine_half<HasTex, SmoothLight, HasEnv, 1>(
                        fb, fbW, clipX1, clipX2, y_start, y_end_draw,
                        x1, dx_l, x2, dx_r, u, du_l, du, v, dv_l, dv,
                        s, ds_l, ds, eu, deu_l, deu, ev, dev_l, dev,
                        tex, useColorKey, fastPath, shadeOffset, flatColor, shadeLut, env, band, num_bands);
                    break;
                case 2:
                    raster_affine_half<HasTex, SmoothLight, HasEnv, 2>(
                        fb, fbW, clipX1, clipX2, y_start, y_end_draw,
                        x1, dx_l, x2, dx_r, u, du_l, du, v, dv_l, dv,
                        s, ds_l, ds, eu, deu_l, deu, ev, dev_l, dev,
                        tex, useColorKey, fastPath, shadeOffset, flatColor, shadeLut, env, band, num_bands);
                    break;
                case 3:
                    raster_affine_half<HasTex, SmoothLight, HasEnv, 3>(
                        fb, fbW, clipX1, clipX2, y_start, y_end_draw,
                        x1, dx_l, x2, dx_r, u, du_l, du, v, dv_l, dv,
                        s, ds_l, ds, eu, deu_l, deu, ev, dev_l, dev,
                        tex, useColorKey, fastPath, shadeOffset, flatColor, shadeLut, env, band, num_bands);
                    break;
                default:
                    raster_affine_half<HasTex, SmoothLight, HasEnv, 0>(
                        fb, fbW, clipX1, clipX2, y_start, y_end_draw,
                        x1, dx_l, x2, dx_r, u, du_l, du, v, dv_l, dv,
                        s, ds_l, ds, eu, deu_l, deu, ev, dev_l, dev,
                        tex, useColorKey, fastPath, shadeOffset, flatColor, shadeLut, env, band, num_bands);
                    break;
            }
        }
        if (half == 1 || by >= clipY2 || cy == by) return;
        tempI = isub(by, ay);
        x_start = iadd(ishl(ax, 12), imul(dx_start, tempI));
        if constexpr (HasTex) { u_start = iadd(au, imul(du_start, tempI)); v_start = iadd(av, imul(dv_start, tempI)); }
        if constexpr (SmoothLight) s_start = iadd(as, imul(ds_start, tempI));
        if constexpr (HasEnv) { eu_start = iadd(aeu, imul(deu_start, tempI)); ev_start = iadd(aev, imul(dev_start, tempI)); }
        x_end = ishl(bx, 12);
        u_end = bu; v_end = bv; s_end = bs; eu_end = beu; ev_end = bev;
        tempI = isub(cy, by);
        dx_end = idiv(ishl(isub(cx, bx), 12), tempI);
        if constexpr (HasTex) { du_end = idiv(isub(cu, bu), tempI); dv_end = idiv(isub(cv, bv), tempI); }
        if constexpr (SmoothLight) ds_end = idiv(isub(cs, bs), tempI);
        if constexpr (HasEnv) { deu_end = idiv(isub(ceu, beu), tempI); dev_end = idiv(isub(cev, bev), tempI); }
        y_start = by; y_end = cy;
    }
}

// ---------------------------------------------------------------------------
// Intrinsic 70: Graphics3D.flushPrimitives()V
// Pre-validates every primitive, texture, clip region, and shaded palette ONCE,
// then rasterizes across 3 cores (8-row disjoint bands) or 1 core bit-exact.
// ---------------------------------------------------------------------------
static void exec_flush_band(uint32_t* __restrict__ fb, int fbW,
                            const int32_t* __restrict__ primData,
                            const int32_t* __restrict__ primitiveClip,
                            const int32_t* __restrict__ clipRegions,
                            const int32_t* __restrict__ sortPrimIdx,
                            int sortPrimCount,
                            const TexView* __restrict__ texViews,
                            int band, int num_bands) {
    constexpr int kMatColorKey   = 1;
    constexpr int kMatBlendMask  = 6;
    constexpr int kPrimPolyFlag  = 8;
    constexpr int kPrimMatToon   = 0x10;
    constexpr int kMatLighting   = 0x20;
    constexpr int kMatSpecular   = 0x40;
    constexpr int kMatFlatNormal = 0x80;
    constexpr int kPattrColorKey = 0x10;
    constexpr int kPattrBlendMask = 0x60;

    for (int p = 0; p < sortPrimCount; ++p) {
        int entry = sortPrimIdx[p];
        const int clip = primitiveClip[entry];
        const int clipX1 = clipRegions[clip];
        const int clipY1 = clipRegions[clip + 1];
        const int clipX2 = clipRegions[clip + 2];
        const int clipY2 = clipRegions[clip + 3];
        ++entry; // skip sortZ
        const uint32_t header = uint32_t(primData[entry++]);

        if ((header & uint32_t(kPrimPolyFlag)) != 0u) {
            const int blendMode = int((header & uint32_t(kMatBlendMask)) >> 1);
            const bool lighting = (header & uint32_t(kMatLighting)) != 0u;
            const bool envMapping = lighting && (header & uint32_t(kMatSpecular)) != 0u;
            int texCol = int((header >> 8) & 4095u);
            const bool isColorPoly = (texCol == 4095);

            const int64_t wx0 = get_coord(primData, entry),     wy0 = get_coord(primData, entry + 2);
            const int64_t wx1 = get_coord(primData, entry + 4), wy1 = get_coord(primData, entry + 6);
            const int64_t wx2 = get_coord(primData, entry + 8), wy2 = get_coord(primData, entry + 10);
            const bool wide = wide_coord(wx0) || wide_coord(wy0) || wide_coord(wx1) ||
                              wide_coord(wy1) || wide_coord(wx2) || wide_coord(wy2);
            const int32_t x0 = int32_t(wx0), y0 = int32_t(wy0);
            const int32_t x1 = int32_t(wx1), y1 = int32_t(wy1);
            const int32_t x2 = int32_t(wx2), y2 = int32_t(wy2);
            entry += 12;

            if (isColorPoly) texCol = primData[entry++];

            bool flatLighting = false;
            int32_t as = 31 << 12, bs = 31 << 12, cs = 31 << 12;
            const TexView* sphereTex = nullptr;
            int32_t aeu = 0, aev = 0, beu = 0, bev = 0, ceu = 0, cev = 0;

            if (lighting) {
                const bool toon = (header & uint32_t(kPrimMatToon)) != 0u;
                flatLighting = (header & uint32_t(kMatFlatNormal)) != 0u;
                const int32_t data = primData[entry++];
                as = (data & 1023) << 7;
                if (!flatLighting && !toon) {
                    bs = ((data >> 10) & 1023) << 7;
                    cs = ((data >> 20) & 1023) << 7;
                }
                if (envMapping) {
                    sphereTex = &texViews[header >> 20];
                    const int32_t d1 = primData[entry++];
                    aeu = ((d1 >> 20) & 1023) << 8;
                    aev = ((d1 >> 10) & 1023) << 8;
                    if (!flatLighting) {
                        beu = (d1 & 1023) << 8;
                        const int32_t d2 = primData[entry++];
                        bev = ((d2 >> 20) & 1023) << 8;
                        ceu = ((d2 >> 10) & 1023) << 8;
                        cev = (d2 & 1023) << 8;
                    } else {
                        beu = ceu = aeu;
                        bev = cev = aev;
                    }
                }
                if (toon || (as == bs && bs == cs)) flatLighting = true;
                if (flatLighting) bs = cs = as;
            }

            if (isColorPoly) {
                if (wide) {
                    fill_triangle_wide_band(fb, fbW, clipX1, clipY1, clipX2, clipY2,
                                            wx0, wy0, wx1, wy1, wx2, wy2,
                                            nullptr, uint32_t(texCol), false, 0, 0, 0, 0, 0, 0,
                                            as, bs, cs, sphereTex, aeu, aev, beu, bev, ceu, cev,
                                            blendMode, band, num_bands);
                } else if (!lighting || flatLighting) {
                    if (!envMapping) {
                        fill_triangle_affine<false, false, false>(
                            fb, fbW, clipX1, clipY1, clipX2, clipY2, x0, y0, x1, y1, x2, y2,
                            0, 0, 0, 0, 0, 0, nullptr, false, uint32_t(texCol), as, as, as,
                            0, 0, 0, 0, 0, 0, nullptr, blendMode, band, num_bands);
                    } else {
                        fill_triangle_affine<false, false, true>(
                            fb, fbW, clipX1, clipY1, clipX2, clipY2, x0, y0, x1, y1, x2, y2,
                            0, 0, 0, 0, 0, 0, nullptr, false, uint32_t(texCol), as, as, as,
                            aeu, aev, beu, bev, ceu, cev, sphereTex, blendMode, band, num_bands);
                    }
                } else {
                    if (!envMapping) {
                        fill_triangle_affine<false, true, false>(
                            fb, fbW, clipX1, clipY1, clipX2, clipY2, x0, y0, x1, y1, x2, y2,
                            0, 0, 0, 0, 0, 0, nullptr, false, uint32_t(texCol), as, bs, cs,
                            0, 0, 0, 0, 0, 0, nullptr, blendMode, band, num_bands);
                    } else {
                        fill_triangle_affine<false, true, true>(
                            fb, fbW, clipX1, clipY1, clipX2, clipY2, x0, y0, x1, y1, x2, y2,
                            0, 0, 0, 0, 0, 0, nullptr, false, uint32_t(texCol), as, bs, cs,
                            aeu, aev, beu, bev, ceu, cev, sphereTex, blendMode, band, num_bands);
                    }
                }
            } else {
                const bool useColorKey = (header & uint32_t(kMatColorKey)) != 0u;
                const uint32_t du0 = uint32_t(primData[entry]);
                const uint32_t du1 = uint32_t(primData[entry + 1]);
                const uint32_t du2 = uint32_t(primData[entry + 2]);
                const int32_t au = int32_t((du0 >> 16) << 4), av = int32_t((du0 & 0xffffu) << 4);
                const int32_t bu = int32_t((du1 >> 16) << 4), bv = int32_t((du1 & 0xffffu) << 4);
                const int32_t cu = int32_t((du2 >> 16) << 4), cv = int32_t((du2 & 0xffffu) << 4);
                const TexView* tex = &texViews[texCol];
                if (tex->pal_len == 256u && !lighting) as = 0;
                if (!lighting) bs = cs = as;

                if (wide) {
                    fill_triangle_wide_band(fb, fbW, clipX1, clipY1, clipX2, clipY2,
                                            wx0, wy0, wx1, wy1, wx2, wy2,
                                            tex, 0u, useColorKey, au, av, bu, bv, cu, cv,
                                            as, bs, cs, sphereTex, aeu, aev, beu, bev, ceu, cev,
                                            blendMode, band, num_bands);
                } else if (!lighting || flatLighting) {
                    if (!envMapping) {
                        fill_triangle_affine<true, false, false>(
                            fb, fbW, clipX1, clipY1, clipX2, clipY2, x0, y0, x1, y1, x2, y2,
                            au, av, bu, bv, cu, cv, tex, useColorKey, 0u, as, as, as,
                            0, 0, 0, 0, 0, 0, nullptr, blendMode, band, num_bands);
                    } else {
                        fill_triangle_affine<true, false, true>(
                            fb, fbW, clipX1, clipY1, clipX2, clipY2, x0, y0, x1, y1, x2, y2,
                            au, av, bu, bv, cu, cv, tex, useColorKey, 0u, as, as, as,
                            aeu, aev, beu, bev, ceu, cev, sphereTex, blendMode, band, num_bands);
                    }
                } else {
                    if (!envMapping) {
                        fill_triangle_affine<true, true, false>(
                            fb, fbW, clipX1, clipY1, clipX2, clipY2, x0, y0, x1, y1, x2, y2,
                            au, av, bu, bv, cu, cv, tex, useColorKey, 0u, as, bs, cs,
                            0, 0, 0, 0, 0, 0, nullptr, blendMode, band, num_bands);
                    } else {
                        fill_triangle_affine<true, true, true>(
                            fb, fbW, clipX1, clipY1, clipX2, clipY2, x0, y0, x1, y1, x2, y2,
                            au, av, bu, bv, cu, cv, tex, useColorKey, 0u, as, bs, cs,
                            aeu, aev, beu, bev, ceu, cev, sphereTex, blendMode, band, num_bands);
                    }
                }
            }
        } else {
            const int primType = int(header & 3u);
            const int blendMode = int((header & uint32_t(kPattrBlendMask)) >> 5);
            if (primType == 0) { // PRIM_TYPE_POINT
                const int32_t x = primData[entry];
                if (x < clipX1 || x >= clipX2) continue;
                const int32_t y = primData[entry + 1];
                if (y < clipY1 || y >= clipY2) continue;
                if (num_bands > 1 && ((unsigned(y) >> 3u) % unsigned(num_bands)) != unsigned(band)) continue;
                const size_t drawX = size_t(y) * size_t(fbW) + size_t(x);
                uint32_t color = 0xff000000u | (header >> 8);
                if (blendMode != 0) color = blend_pixel(color, fb[drawX], blendMode);
                fb[drawX] = color;
            } else if (primType == 1) { // PRIM_TYPE_LINE
                const int32_t x1 = primData[entry], y1 = primData[entry + 1];
                const int32_t x2 = primData[entry + 2], y2 = primData[entry + 3];
                const uint32_t color = 0xff000000u | (header >> 8);
                draw_line_band(fb, fbW, clipX1, clipY1, clipX2, clipY2, x1, y1, x2, y2, color, blendMode, band, num_bands);
            } else if (primType == 2) { // PRIM_TYPE_SPRITE
                const int32_t angle = int32_t(header >> 20);
                const TexView* tex = &texViews[(header >> 8) & 4095u];
                const bool colorKey = (header & uint32_t(kPattrColorKey)) != 0u;
                const int64_t x = get_coord(primData, entry),     y = get_coord(primData, entry + 2);
                const int64_t sprWX = get_coord(primData, entry + 4), sprHX = get_coord(primData, entry + 6);
                const int64_t sprWY = get_coord(primData, entry + 8), sprHY = get_coord(primData, entry + 10);
                const int32_t u0 = ishl(primData[entry + 12], 12), v0 = ishl(primData[entry + 13], 12);
                const int32_t u1 = ishl(primData[entry + 14], 12), v1 = ishl(primData[entry + 15], 12);
                const int32_t sn = util3d_sine(angle, 4096), cs = util3d_sine(iadd(angle, 1024), 4096);
                const int64_t sx1 = sprite_coord(x, cs, sprWX, -1, sn, sprHX,  1);
                const int64_t sy1 = sprite_coord(y, cs, sprHY, -1, sn, sprWY, -1);
                const int64_t sx2 = sprite_coord(x, cs, sprWX,  1, sn, sprHX,  1);
                const int64_t sy2 = sprite_coord(y, cs, sprHY, -1, sn, sprWY,  1);
                const int64_t sx3 = sprite_coord(x, cs, sprWX,  1, sn, sprHX, -1);
                const int64_t sy3 = sprite_coord(y, cs, sprHY,  1, sn, sprWY,  1);
                const int64_t sx4 = sprite_coord(x, cs, sprWX, -1, sn, sprHX, -1);
                const int64_t sy4 = sprite_coord(y, cs, sprHY,  1, sn, sprWY, -1);
                const int32_t shade = (tex->pal_len == 256u) ? 0 : (31 << 12);
                if (wide_coord(sx1) || wide_coord(sy1) || wide_coord(sx2) || wide_coord(sy2) ||
                    wide_coord(sx3) || wide_coord(sy3) || wide_coord(sx4) || wide_coord(sy4)) {
                    fill_triangle_wide_band(fb, fbW, clipX1, clipY1, clipX2, clipY2,
                                            sx1, sy1, sx2, sy2, sx3, sy3, tex, 0u, colorKey,
                                            u0, v0, u1, v0, u1, v1, shade, shade, shade,
                                            nullptr, 0, 0, 0, 0, 0, 0, blendMode, band, num_bands);
                    fill_triangle_wide_band(fb, fbW, clipX1, clipY1, clipX2, clipY2,
                                            sx1, sy1, sx3, sy3, sx4, sy4, tex, 0u, colorKey,
                                            u0, v0, u1, v1, u0, v1, shade, shade, shade,
                                            nullptr, 0, 0, 0, 0, 0, 0, blendMode, band, num_bands);
                } else {
                    fill_triangle_affine<true, false, false>(
                        fb, fbW, clipX1, clipY1, clipX2, clipY2,
                        int32_t(sx1), int32_t(sy1), int32_t(sx2), int32_t(sy2), int32_t(sx3), int32_t(sy3),
                        u0, v0, u1, v0, u1, v1, tex, colorKey, 0u, shade, shade, shade,
                        0, 0, 0, 0, 0, 0, nullptr, blendMode, band, num_bands);
                    fill_triangle_affine<true, false, false>(
                        fb, fbW, clipX1, clipY1, clipX2, clipY2,
                        int32_t(sx1), int32_t(sy1), int32_t(sx3), int32_t(sy3), int32_t(sx4), int32_t(sy4),
                        u0, v0, u1, v1, u0, v1, tex, colorKey, 0u, shade, shade, shade,
                        0, 0, 0, 0, 0, 0, nullptr, blendMode, band, num_bands);
                }
            }
        }
    }
}

#if defined(__GNUC__)
[[gnu::noinline]]
#endif
static bool intrinsic_flush_primitives(int self) {
    if (!enabled || r4::state.active || VMS_EXEC(g_execution_profile).enabled) return false;
    if (!pin_ready(PinG3D) || !g_pins.g_ready ||
        !pin_or_unshadowed(PinRasterizer, "com/mascotcapsule/micro3d/v3/Rasterizer",
                           "com/mascotcapsule/micro3d/v3/Rasterizer.class") ||
        !pin_or_unshadowed(PinFigure, "com/mascotcapsule/micro3d/v3/Figure",
                           "com/mascotcapsule/micro3d/v3/Figure.class")) {
        ++stats.flush_fallbacks; return false;
    }
    if (self <= 0 || size_t(self) >= VMS_HEAP(g_heap).size()) { ++stats.flush_fallbacks; return false; }
    const Obj& g = VMS_HEAP(g_heap)[size_t(self)];
    if (g.cls != g_pins.cids[PinG3D]) { ++stats.flush_fallbacks; return false; }

    const int sortPrimCount = g.fields[size_t(g_pins.g_sortPrimCount)].i;
    if (sortPrimCount <= 0) { ++stats.flush_hits; return true; }

    const int fbW = g.fields[size_t(g_pins.g_fbWidth)].i;
    const int fbH = g.fields[size_t(g_pins.g_fbHeight)].i;
    if (fbW <= 0 || fbH <= 0 || int64_t(fbW) * int64_t(fbH) > INT32_MAX) {
        ++stats.flush_fallbacks; return false;
    }
    const size_t fb_need = size_t(fbW) * size_t(fbH);

    ArrayStorage* fbArr   = m3g_array(g.fields[size_t(g_pins.g_frameBuffer)].ref, "[I", fb_need);
    ArrayStorage* primArr = m3g_array(g.fields[size_t(g_pins.g_primData)].ref, "[I", 1);
    ArrayStorage* clipArr = m3g_array(g.fields[size_t(g_pins.g_primitiveClip)].ref, "[I", 1);
    ArrayStorage* cregArr = m3g_array(g.fields[size_t(g_pins.g_clipRegions)].ref, "[I", 4);
    ArrayStorage* sortArr = m3g_array(g.fields[size_t(g_pins.g_sortPrimIdx)].ref, "[I", size_t(sortPrimCount));
    ArrayStorage* texArr  = m3g_array(g.fields[size_t(g_pins.g_textures)].ref, "[Lcom/mascotcapsule/micro3d/v3/Texture;", 0);
    if (!fbArr || !primArr || !clipArr || !cregArr || !sortArr || !texArr ||
        !fbArr->int_data() || !primArr->int_data() || !clipArr->int_data() ||
        !cregArr->int_data() || !sortArr->int_data()) {
        ++stats.flush_fallbacks; return false;
    }

    const int32_t* primData = primArr->int_data();
    const int32_t* primClip = clipArr->int_data();
    const int32_t* clipRegs = cregArr->int_data();
    const int32_t* sortIdx  = sortArr->int_data();
    const size_t primLen = primArr->size();
    const size_t pclipLen = clipArr->size();
    const size_t cregLen = cregArr->size();
    const size_t texCap = texArr->size();

    static std::vector<TexView> s_tex;
    static std::vector<uint8_t> s_tex_loaded;
    s_tex.resize(texCap);
    s_tex_loaded.assign(texCap, 0);

    auto ensure_tex = [&](size_t tid, bool need_model, bool need_env, bool need_shaded) -> bool {
        if (tid >= texCap) return false;
        if (!pin_loaded(PinTexture) || !g_pins.t_ready) return false;
        const int tref = texArr->get(tid).ref;
        if (!s_tex_loaded[tid]) {
            if (!read_tex_view(tref, s_tex[tid])) return false;
            s_tex_loaded[tid] = 1;
        }
        if (need_model) {
            if (!s_tex[tid].valid_model) return false;
            if (need_shaded && s_tex[tid].pal_len == 256u) {
                Obj& to = VMS_HEAP(g_heap)[size_t(tref)];
                int spc_ref = to.fields[size_t(g_pins.t_shadedPaletteCache)].ref;
                if (spc_ref <= 0) {
                    spc_ref = alloc_array("[[I", 1);
                    to.fields[size_t(g_pins.t_shadedPaletteCache)].ref = spc_ref;
                }
                ArrayStorage* spc = m3g_array(spc_ref, "[[I", 1);
                if (!spc) return false;
                int cached_ref = spc->get(0).ref;
                if (cached_ref <= 0) {
                    cached_ref = alloc_array("[I", 256u * 32u);
                    ArrayStorage* npal = m3g_array(cached_ref, "[I", 256u * 32u);
                    if (!npal || !npal->int_data()) return false;
                    uint32_t* outp = reinterpret_cast<uint32_t*>(npal->int_data());
                    const uint32_t* srcp = s_tex[tid].palette;
                    for (uint32_t shade = 0; shade < 32u; ++shade) {
                        for (uint32_t i = 0; i < 256u; ++i) {
                            const uint32_t c = srcp[i];
                            const uint32_t r = (((c >> 16) & 255u) * shade) / 31u;
                            const uint32_t g2 = (((c >> 8) & 255u) * shade) / 31u;
                            const uint32_t b = ((c & 255u) * shade) / 31u;
                            outp[shade * 256u + i] = 0xff000000u | (r << 16) | (g2 << 8) | b;
                        }
                    }
                    npal->stamp_content_version(resver::tick());
                    ++resver::g_stats.array_content;
                    spc->set(0, Value::of_ref(cached_ref));
                }
                ArrayStorage* cached_pal = m3g_array(cached_ref, "[I", 256u * 32u);
                if (!cached_pal || !cached_pal->int_data()) return false;
                to.fields[size_t(g_pins.t_palette)].ref = cached_ref;
                s_tex[tid].palette = reinterpret_cast<const uint32_t*>(cached_pal->int_data());
                s_tex[tid].pal_len = uint32_t(cached_pal->size());
            }
        }
        if (need_env && !s_tex[tid].valid_env) return false;
        return true;
    };

    // Pre-validate EVERY primitive's bounds, clips, and textures BEFORE writing any pixel!
    for (int p = 0; p < sortPrimCount; ++p) {
        const int entry0 = sortIdx[p];
        if (entry0 < 0 || size_t(entry0) >= pclipLen || size_t(entry0) + 2u > primLen) {
            ++stats.flush_fallbacks; return false;
        }
        const int clip = primClip[entry0];
        if (clip < 0 || size_t(clip) + 4u > cregLen) { ++stats.flush_fallbacks; return false; }
        const int cx1 = clipRegs[clip], cy1 = clipRegs[clip + 1];
        const int cx2 = clipRegs[clip + 2], cy2 = clipRegs[clip + 3];
        if (cx1 < 0 || cy1 < 0 || cx2 > fbW || cy2 > fbH) { ++stats.flush_fallbacks; return false; }

        size_t pos = size_t(entry0) + 1u;
        const uint32_t header = uint32_t(primData[pos++]);
        if ((header & 8u) != 0u) {
            const bool lighting = (header & 0x20u) != 0u;
            const bool envMap = lighting && (header & 0x40u) != 0u;
            const int texCol = int((header >> 8) & 4095u);
            const bool isCol = (texCol == 4095);
            pos += 12u; // 6 coords x 2 words
            if (isCol) pos += 1u;
            if (lighting) {
                const bool flat = (header & 0x80u) != 0u;
                pos += 1u;
                if (envMap) {
                    if (!ensure_tex(size_t(header >> 20), false, true, false)) {
                        ++stats.flush_fallbacks; return false;
                    }
                    pos += flat ? 1u : 2u;
                }
            }
            if (!isCol) {
                pos += 3u;
                if (!ensure_tex(size_t(texCol), true, false, lighting)) {
                    ++stats.flush_fallbacks; return false;
                }
            }
            if (pos > primLen) { ++stats.flush_fallbacks; return false; }
        } else {
            const int primType = int(header & 3u);
            if (primType == 0) {
                if (pos + 2u > primLen) { ++stats.flush_fallbacks; return false; }
            } else if (primType == 1) {
                if (pos + 4u > primLen) { ++stats.flush_fallbacks; return false; }
            } else if (primType == 2) {
                if (pos + 16u > primLen ||
                    !pin_or_unshadowed(PinUtil3D, "com/mascotcapsule/micro3d/v3/Util3D",
                                       "com/mascotcapsule/micro3d/v3/Util3D.class") ||
                    !ensure_tex(size_t((header >> 8) & 4095u), true, false, false)) {
                    ++stats.flush_fallbacks; return false;
                }
            } else {
                ++stats.flush_fallbacks; return false;
            }
        }
    }

    uint32_t* fb = reinterpret_cast<uint32_t*>(fbArr->int_data());
#if defined(J2ME_P7_WORKER_H)
    if (parallel_enabled && p7::pool().enabled() && sortPrimCount >= 8 && fbH >= 24) {
        p7::pool().parallel_3way([&](int band) {
            exec_flush_band(fb, fbW, primData, primClip, clipRegs, sortIdx, sortPrimCount,
                            s_tex.data(), band, 3);
        });
        ++stats.flush_parallel;
    } else
#endif
    {
        exec_flush_band(fb, fbW, primData, primClip, clipRegs, sortIdx, sortPrimCount,
                        s_tex.data(), 0, 1);
    }

    fbArr->stamp_content_version(resver::tick());
    ++resver::g_stats.array_content;
    ++stats.flush_hits;
    stats.prims_drawn += uint64_t(sortPrimCount);
    return true;
}

// ---------------------------------------------------------------------------
// Intrinsic 71: Graphics3D.quickSort(II)V
// Exact strict total order matching comparePrimitive(a, b):
//   za != zb ? (za > zb) : (a < b) -> 100% identical permutation!
// ---------------------------------------------------------------------------
#if defined(__GNUC__)
[[gnu::noinline]]
#endif
static bool intrinsic_quick_sort(int self, int low, int high) {
    if (!enabled || r4::state.active || VMS_EXEC(g_execution_profile).enabled) return false;
    if (!pin_ready(PinG3D) || !g_pins.g_ready) { ++stats.sort_fallbacks; return false; }
    if (self <= 0 || size_t(self) >= VMS_HEAP(g_heap).size()) { ++stats.sort_fallbacks; return false; }
    const Obj& g = VMS_HEAP(g_heap)[size_t(self)];
    if (g.cls != g_pins.cids[PinG3D]) { ++stats.sort_fallbacks; return false; }
    if (low < 0 || high < low) { ++stats.sort_fallbacks; return false; }
    if (low == high) { ++stats.sort_hits; return true; }

    ArrayStorage* sortArr = m3g_array(g.fields[size_t(g_pins.g_sortPrimIdx)].ref, "[I", size_t(high) + 1u);
    ArrayStorage* primArr = m3g_array(g.fields[size_t(g_pins.g_primData)].ref, "[I", 1);
    if (!sortArr || !primArr || !sortArr->int_data() || !primArr->int_data()) {
        ++stats.sort_fallbacks; return false;
    }
    int32_t* idx = sortArr->int_data();
    const int32_t* prim = primArr->int_data();
    const size_t primLen = primArr->size();
    for (int i = low; i <= high; ++i) {
        if (idx[i] < 0 || size_t(idx[i]) >= primLen) { ++stats.sort_fallbacks; return false; }
    }
    std::sort(idx + low, idx + high + 1, [prim](int32_t a, int32_t b) {
        const int32_t za = prim[a], zb = prim[b];
        return za != zb ? (za > zb) : (a < b);
    });
    sortArr->stamp_content_version(resver::tick());
    ++resver::g_stats.array_content;
    ++stats.sort_hits;
    return true;
}

// ---------------------------------------------------------------------------
// Intrinsic 72: Graphics3D.processVertices([S[IIII L.../AffineTrans;)V
// ---------------------------------------------------------------------------
static inline int32_t transform_coord(int32_t x, int32_t y, int32_t z,
                                      int32_t a, int32_t b, int32_t c, int32_t tr) {
    const int64_t p = int64_t(a) * int64_t(x);
    const int64_t q = int64_t(b) * int64_t(y);
    const int64_t r = int64_t(c) * int64_t(z);
    const int64_t sum = ladd(p, q);
    if (((p ^ sum) & (q ^ sum)) < 0) return p < 0 ? INT32_MIN : INT32_MAX;
    const int64_t res = ladd(sum, r);
    if (((sum ^ res) & (r ^ res)) < 0) return sum < 0 ? INT32_MIN : INT32_MAX;
    if (res > INT64_MAX - 2048) return INT32_MAX;
    return clamp_long(ladd(lsar(res + 2048, 12), int64_t(tr)), INT32_MIN, INT32_MAX);
}

static inline int64_t project_coord_long(int32_t val, int32_t scale, int32_t div, int32_t center) {
    const int64_t prod = int64_t(val) * int64_t(scale);
    const int64_t q = (div == 0) ? lsar(prod, 12) : (prod / int64_t(div));
    return ladd(q, int64_t(center));
}

#if defined(__GNUC__)
[[gnu::noinline]]
#endif
static bool intrinsic_process_vertices(int self, int vtxShortRef, int vtxIntRef,
                                       int readIdx, int writeIdx, int vtxCount, int transRef) {
    if (!enabled || r4::state.active || VMS_EXEC(g_execution_profile).enabled) return false;
    if (!pin_ready(PinG3D) || !g_pins.g_ready) { ++stats.vtx_fallbacks; return false; }
    if (vtxCount <= 0) { ++stats.vtx_hits; return true; }
    if (readIdx < 0 || writeIdx < 0 || self <= 0 || size_t(self) >= VMS_HEAP(g_heap).size()) {
        ++stats.vtx_fallbacks; return false;
    }
    const Obj& g = VMS_HEAP(g_heap)[size_t(self)];
    if (g.cls != g_pins.cids[PinG3D]) { ++stats.vtx_fallbacks; return false; }

    const size_t readEnd = size_t(readIdx) + size_t(vtxCount) * 3u;
    const size_t w2End = (size_t(writeIdx) + size_t(vtxCount)) * 2u;
    const size_t w3End = (size_t(writeIdx) + size_t(vtxCount)) * 3u;

    const int16_t* sIn = nullptr;
    const int32_t* iIn = nullptr;
    if (vtxShortRef > 0) {
        const ArrayStorage* sa = m3g_array(vtxShortRef, "[S", readEnd);
        if (!sa || !sa->short_data()) { ++stats.vtx_fallbacks; return false; }
        sIn = sa->short_data();
    } else if (vtxIntRef > 0) {
        const ArrayStorage* ia = m3g_array(vtxIntRef, "[I", readEnd);
        if (!ia || !ia->int_data()) { ++stats.vtx_fallbacks; return false; }
        iIn = ia->int_data();
    } else {
        ++stats.vtx_fallbacks; return false;
    }

    ArrayStorage* tranArr = m3g_array(g.fields[size_t(g_pins.g_tranVtx)].ref, "[I", w2End);
    ArrayStorage* projArr = m3g_array(g.fields[size_t(g_pins.g_projVtx)].ref, "[I", w3End);
    ArrayStorage* pxyArr  = m3g_array(g.fields[size_t(g_pins.g_projectedXY)].ref, "[J", w2End);
    if (!tranArr || !projArr || !pxyArr || !tranArr->int_data() || !projArr->int_data() || !pxyArr->raw_data()) {
        ++stats.vtx_fallbacks; return false;
    }
    if (vtxIntRef > 0 && (tranArr == m3g_array(vtxIntRef, "[I", 0) || projArr == m3g_array(vtxIntRef, "[I", 0))) {
        ++stats.vtx_fallbacks; return false;
    }

    int32_t m[12] = {};
    const bool hasTrans = (transRef != 0);
    if (hasTrans) {
        if (!pin_loaded(PinAffineTrans) || !g_pins.a_ready ||
            transRef < 0 || size_t(transRef) >= VMS_HEAP(g_heap).size()) {
            ++stats.vtx_fallbacks; return false;
        }
        const Obj& to = VMS_HEAP(g_heap)[size_t(transRef)];
        if (to.cls != g_pins.cids[PinAffineTrans]) { ++stats.vtx_fallbacks; return false; }
        for (int k = 0; k < 12; ++k) m[k] = to.fields[size_t(g_pins.a_m[k])].i;
    }

    const int32_t scaleX = g.fields[size_t(g_pins.g_projScaleX)].i;
    const int32_t scaleY = g.fields[size_t(g_pins.g_projScaleY)].i;
    const int32_t centerX = g.fields[size_t(g_pins.g_drawCenterX)].i;
    const int32_t centerY = g.fields[size_t(g_pins.g_drawCenterY)].i;
    const bool persp = (g.fields[size_t(g_pins.g_projectionMode)].i == 1);
    const int32_t pNear = g.fields[size_t(g_pins.g_projNear)].i;
    if (persp && pNear <= 0) { ++stats.vtx_fallbacks; return false; } // preserve Java /0 ArithmeticException

    int32_t* __restrict__ tranOut = tranArr->int_data();
    int32_t* __restrict__ projOut = projArr->int_data();
    uint8_t* __restrict__ pxyBytes = pxyArr->raw_data_untracked();

    size_t r = size_t(readIdx);
    size_t w2 = size_t(writeIdx) * 2u;
    size_t w3 = size_t(writeIdx) * 3u;
    for (int i = 0; i < vtxCount; ++i, r += 3u, w2 += 2u, w3 += 3u) {
        const int32_t vx = sIn ? int32_t(sIn[r])     : iIn[r];
        const int32_t vy = sIn ? int32_t(sIn[r + 1]) : iIn[r + 1];
        const int32_t vz = sIn ? int32_t(sIn[r + 2]) : iIn[r + 2];
        int32_t tx, ty, tz;
        if (hasTrans) {
            tx = transform_coord(vx, vy, vz, m[0], m[1], m[2],  m[3]);
            ty = transform_coord(vx, vy, vz, m[4], m[5], m[6],  m[7]);
            tz = transform_coord(vx, vy, vz, m[8], m[9], m[10], m[11]);
        } else {
            tx = vx; ty = vy; tz = vz;
        }
        tranOut[w2] = tx;
        tranOut[w2 + 1u] = ty;
        const int32_t div = persp ? (tz > pNear ? tz : pNear) : 0;
        const int64_t sx = project_coord_long(tx, scaleX, div, centerX);
        const int64_t sy = project_coord_long(ty, scaleY, div, centerY);
        std::memcpy(pxyBytes + w2 * 8u, &sx, 8);
        std::memcpy(pxyBytes + (w2 + 1u) * 8u, &sy, 8);
        projOut[w3]      = clamp_long(sx, INT32_MIN, INT32_MAX);
        projOut[w3 + 1u] = clamp_long(sy, INT32_MIN, INT32_MAX);
        projOut[w3 + 2u] = tz;
    }

    tranArr->stamp_content_version(resver::tick());
    projArr->stamp_content_version(resver::tick());
    pxyArr->stamp_content_version(resver::tick());
    resver::g_stats.array_content += 3u;
    ++stats.vtx_hits;
    return true;
}

// ---------------------------------------------------------------------------
// Intrinsic 73: Graphics3D.processLighting([S[IIII L.../AffineTrans;Z)V
// ---------------------------------------------------------------------------
static inline void vec3_unit(int32_t& x, int32_t& y, int32_t& z) {
    const double len = std::sqrt(double(x) * double(x) + double(y) * double(y) + double(z) * double(z));
    if (len == 0.0) return;
    x = java_fp_integer<int32_t>(double(x) * 4096.0 / len);
    y = java_fp_integer<int32_t>(double(y) * 4096.0 / len);
    z = java_fp_integer<int32_t>(double(z) * 4096.0 / len);
}

#if defined(__GNUC__)
[[gnu::noinline]]
#endif
static bool intrinsic_process_lighting(int self, int normShortRef, int normIntRef,
                                       int readPos, int writeIdx, int vtxCount,
                                       int transRef, bool useEnvMap) {
    if (!enabled || r4::state.active || VMS_EXEC(g_execution_profile).enabled) return false;
    if (!pin_ready(PinG3D) || !g_pins.g_ready || !pin_loaded(PinLight) || !g_pins.l_ready ||
        !pin_loaded(PinVector3D) || !g_pins.v_ready) {
        ++stats.light_fallbacks; return false;
    }
    if (readPos < 0 || writeIdx < 0 || vtxCount < 0 || self <= 0 || size_t(self) >= VMS_HEAP(g_heap).size()) {
        ++stats.light_fallbacks; return false;
    }
    const Obj& g = VMS_HEAP(g_heap)[size_t(self)];
    if (g.cls != g_pins.cids[PinG3D]) { ++stats.light_fallbacks; return false; }

    const int lightRef = g.fields[size_t(g_pins.g_efxLight)].ref;
    const int tmpVecRef = g.fields[size_t(g_pins.g_tmpVec)].ref;
    if (lightRef <= 0 || size_t(lightRef) >= VMS_HEAP(g_heap).size() ||
        tmpVecRef <= 0 || size_t(tmpVecRef) >= VMS_HEAP(g_heap).size()) {
        ++stats.light_fallbacks; return false;
    }
    const Obj& lightObj = VMS_HEAP(g_heap)[size_t(lightRef)];
    if (lightObj.cls != g_pins.cids[PinLight]) { ++stats.light_fallbacks; return false; }
    const int ldirRef = lightObj.fields[size_t(g_pins.l_direction)].ref;
    if (ldirRef <= 0 || size_t(ldirRef) >= VMS_HEAP(g_heap).size()) {
        ++stats.light_fallbacks; return false;
    }
    const Obj& ldirObj = VMS_HEAP(g_heap)[size_t(ldirRef)];
    Obj& tmpObj = VMS_HEAP(g_heap)[size_t(tmpVecRef)];
    if (ldirObj.cls != g_pins.cids[PinVector3D] || tmpObj.cls != g_pins.cids[PinVector3D]) {
        ++stats.light_fallbacks; return false;
    }

    int32_t m[12] = {};
    const bool hasTrans = (transRef != 0);
    if (hasTrans) {
        if (!pin_loaded(PinAffineTrans) || !g_pins.a_ready ||
            transRef < 0 || size_t(transRef) >= VMS_HEAP(g_heap).size()) {
            ++stats.light_fallbacks; return false;
        }
        const Obj& to = VMS_HEAP(g_heap)[size_t(transRef)];
        if (to.cls != g_pins.cids[PinAffineTrans]) { ++stats.light_fallbacks; return false; }
        for (int k = 0; k < 12; ++k) m[k] = to.fields[size_t(g_pins.a_m[k])].i;
    }

    const size_t readEnd = size_t(readPos) + size_t(vtxCount) * 3u;
    const size_t wEnd = size_t(writeIdx) + size_t(vtxCount);
    const int16_t* sIn = nullptr;
    const int32_t* iIn = nullptr;
    if (vtxCount > 0) {
        if (normShortRef > 0) {
            const ArrayStorage* sa = m3g_array(normShortRef, "[S", readEnd);
            if (!sa || !sa->short_data()) { ++stats.light_fallbacks; return false; }
            sIn = sa->short_data();
        } else if (normIntRef > 0) {
            const ArrayStorage* ia = m3g_array(normIntRef, "[I", readEnd);
            if (!ia || !ia->int_data()) { ++stats.light_fallbacks; return false; }
            iIn = ia->int_data();
        } else {
            ++stats.light_fallbacks; return false;
        }
    }

    ArrayStorage* lvArr = m3g_array(g.fields[size_t(g_pins.g_lightVtx)].ref, "[S", wEnd);
    ArrayStorage* euArr = useEnvMap ? m3g_array(g.fields[size_t(g_pins.g_envUVs)].ref, "[S", wEnd * 2u) : nullptr;
    if (!lvArr || !lvArr->short_data() || (useEnvMap && (!euArr || !euArr->short_data()))) {
        ++stats.light_fallbacks; return false;
    }
    if (normShortRef > 0 && (lvArr == m3g_array(normShortRef, "[S", 0) ||
                             (euArr && euArr == m3g_array(normShortRef, "[S", 0)))) {
        ++stats.light_fallbacks; return false;
    }

    const int32_t dirInt = lightObj.fields[size_t(g_pins.l_parallel)].i;
    const int32_t ambInt = lightObj.fields[size_t(g_pins.l_ambient)].i;
    const bool efxToon = g.fields[size_t(g_pins.g_efxToon)].i != 0;

    int32_t tvx = ldirObj.fields[size_t(g_pins.v_x)].i;
    int32_t tvy = ldirObj.fields[size_t(g_pins.v_y)].i;
    int32_t tvz = ldirObj.fields[size_t(g_pins.v_z)].i;
    if (hasTrans) {
        const int32_t vx = tvx, vy = tvy, vz = tvz;
        tvx = int32_t(lsar(ladd(ladd(ladd(int64_t(m[0]) * vx, int64_t(m[4]) * vy), int64_t(m[8]) * vz), 2048), 12));
        tvy = int32_t(lsar(ladd(ladd(ladd(int64_t(m[1]) * vx, int64_t(m[5]) * vy), int64_t(m[9]) * vz), 2048), 12));
        tvz = int32_t(lsar(ladd(ladd(ladd(int64_t(m[2]) * vx, int64_t(m[6]) * vy), int64_t(m[10]) * vz), 2048), 12));
    }
    vec3_unit(tvx, tvy, tvz);
    const int32_t lx = isub(0, tvx), ly = isub(0, tvy), lz = isub(0, tvz);
    const int64_t minLight = efxToon ? int64_t(INT32_MIN) : 0;
    const int32_t minInt = efxToon ? -32768 : 0;

    int32_t envUx = 0, envUy = 0, envUz = 0;
    int32_t envVx = 0, envVy = 0, envVz = 0;
    if (useEnvMap) {
        if (hasTrans) { tvx = m[0]; tvy = m[1]; tvz = m[2]; vec3_unit(tvx, tvy, tvz); }
        else { tvx = 4096; tvy = 0; tvz = 0; }
        envUx = tvx; envUy = tvy; envUz = tvz;
        if (hasTrans) { tvx = m[4]; tvy = m[5]; tvz = m[6]; vec3_unit(tvx, tvy, tvz); }
        else { tvx = 0; tvy = 4096; tvz = 0; }
        envVx = tvx; envVy = tvy; envVz = tvz;
    }
    // Publish final tmpVec state identically to Java.
    tmpObj.fields[size_t(g_pins.v_x)].i = tvx;
    tmpObj.fields[size_t(g_pins.v_y)].i = tvy;
    tmpObj.fields[size_t(g_pins.v_z)].i = tvz;

    int16_t* __restrict__ lvOut = lvArr->short_data();
    int16_t* __restrict__ euOut = useEnvMap ? euArr->short_data() : nullptr;

    size_t r = size_t(readPos);
    size_t w = size_t(writeIdx);
    for (int i = 0; i < vtxCount; ++i, r += 3u, ++w) {
        const int32_t nx = sIn ? int32_t(sIn[r])     : iIn[r];
        const int32_t ny = sIn ? int32_t(sIn[r + 1]) : iIn[r + 1];
        const int32_t nz = sIn ? int32_t(sIn[r + 2]) : iIn[r + 2];
        int32_t intensity = ambInt;
        const int64_t dot = ladd(ladd(int64_t(nx) * lx, int64_t(ny) * ly), int64_t(nz) * lz);
        if (dot > minLight) {
            intensity = iadd(intensity, int32_t(lsar(lmul(lsar(dot, 12), int64_t(dirInt)), 12)));
        }
        if (intensity > 4095) intensity = 4095;
        if (intensity < minInt) intensity = minInt;
        lvOut[w] = int16_t(intensity);

        if (useEnvMap) {
            int32_t dotU = clamp_long(lsar(ladd(ladd(int64_t(nx) * envUx, int64_t(ny) * envUy), int64_t(nz) * envUz), 12), -4096, 4096);
            dotU = isar(iadd(dotU, 4096), 1);
            if (dotU > 4095) dotU = 4095; else if (dotU < 0) dotU = 0;
            euOut[w * 2u] = int16_t(dotU >> 2);

            int32_t dotV = clamp_long(lsar(ladd(ladd(int64_t(nx) * envVx, int64_t(ny) * envVy), int64_t(nz) * envVz), 12), -4096, 4096);
            dotV = isar(iadd(dotV, 4096), 1);
            if (dotV > 4095) dotV = 4095; else if (dotV < 0) dotV = 0;
            euOut[w * 2u + 1u] = int16_t(dotV >> 2);
        }
    }

    if (vtxCount > 0) {
        lvArr->stamp_content_version(resver::tick());
        ++resver::g_stats.array_content;
        if (useEnvMap) {
            euArr->stamp_content_version(resver::tick());
            ++resver::g_stats.array_content;
        }
    }
    ++stats.light_hits;
    return true;
}

static inline bool dispatch(uint8_t kind, const Value* a) {
    switch (kind) {
        case 70: return intrinsic_flush_primitives(a[0].ref);
        case 71: return intrinsic_quick_sort(a[0].ref, a[1].i, a[2].i);
        case 72: return intrinsic_process_vertices(a[0].ref, a[1].ref, a[2].ref, a[3].i, a[4].i, a[5].i, a[6].ref);
        case 73: return intrinsic_process_lighting(a[0].ref, a[1].ref, a[2].ref, a[3].i, a[4].i, a[5].i, a[6].ref, a[7].i != 0);
        default: return false;
    }
}

static void report() {
    log_line("MICRO3D_NATIVE schema=1 enabled=" + std::to_string(enabled ? 1 : 0) +
             " parallel=" + std::to_string(parallel_enabled ? 1 : 0) +
             " flush_hits=" + std::to_string(stats.flush_hits) +
             " flush_fb=" + std::to_string(stats.flush_fallbacks) +
             " flush_par=" + std::to_string(stats.flush_parallel) +
             " prims=" + std::to_string(stats.prims_drawn) +
             " sort_hits=" + std::to_string(stats.sort_hits) +
             " sort_fb=" + std::to_string(stats.sort_fallbacks) +
             " vtx_hits=" + std::to_string(stats.vtx_hits) +
             " vtx_fb=" + std::to_string(stats.vtx_fallbacks) +
             " light_hits=" + std::to_string(stats.light_hits) +
             " light_fb=" + std::to_string(stats.light_fallbacks) +
             " scope=process_cumulative");
}

} // namespace micro3d_native
