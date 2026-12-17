#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif
#include "vm_rs_fallback.h"
// SPDX-License-Identifier: GPL-3.0-or-later
// A1: bounded per-submesh assembly fast path for Triangle.fromVertAndTris.
//
// The supported subset is deliberately narrow: every triangle must pass the
// existing gather/emit validation, must not need near-plane clipping, must not
// use antialiasing, and must use at most four texture units.  Anything outside
// the subset declines the whole submesh before a Triangle field is written, so
// the unchanged Java fromVertAndTris remains the exact fallback.
#include "m3g_geometry.h"
#include "m3g_texture238.h"
#include "m3g_mesh242.h"
#include "m3g_lighting242.h"
#include "m3g_assembly242.h"
#include "m3g_a2_backup.h"

 VMS_RS_ACCESSOR(g_m3g_submesh242_enabled, bool)
 VMS_RS_ACCESSOR(g_m3g_half_fused_enabled, bool)
 VMS_RS_ACCESSOR(m3g_a2_backup, m3g_a2_backup::State)

namespace m3g_submesh242 {
using namespace m3g_mesh242;
 VMS_RS_NSREF(vms_ref_backup, backup_policy, m3g_a2_backup::State)
 VMS_RS_NSREF(vms_ref_calls, calls, uint64_t)
 VMS_RS_NSREF(vms_ref_triangles, triangles, uint64_t)
 VMS_RS_NSREF(vms_ref_culled, culled, uint64_t)
 VMS_RS_NSREF(vms_ref_declines, declines, uint64_t)
 VMS_RS_NSREF(vms_ref_pool_short, pool_short, uint64_t)
 VMS_RS_NSREF(vms_ref_near_clip, near_clip, uint64_t)

// Batch 4: header-default OFF so standalone A1/A2 legacy tests retain their
// historical decline controls; j2mevm.cpp enables both by default unless
// m3g-nearclip.reference.enable / m3g-base208.reference.enable are present.
inline bool near_clip_enabled = false;
inline bool base208_enabled = false;
inline bool base208_fast_enabled = true;
inline bool parallel_raster_enabled = true;
inline bool queue_parallel_enabled = true;
inline uint64_t near_clip_handled = 0;
inline uint64_t base208_draws = 0;
inline uint64_t base208_fast_draws = 0;
inline uint64_t base208_neon_quads = 0;
inline uint64_t base208_tris = 0;
inline uint64_t parallel_base208_draws = 0;
inline uint64_t parallel_mip_draws = 0;
inline uint64_t parallel_sprite_draws = 0;
inline uint64_t queue_parallel_flushes = 0;

// Default OFF.  The VM config writes g_m3g_submesh242_enabled only after the
// cold-start marker/env check, and this accessor also requires the stage-242
// geometry island to be enabled.
static bool enabled() {
    return VMS_RS(g_m3g_submesh242_enabled) && VMS_RS(g_m3g_mesh242_enabled);
}

struct EmittedTri {
    float v[12];
    float invW[3];
    float uv[4][6];
    int32_t colors[3];
    float sortZ;
};

struct Plan {
    int triIndex;
    int i0, i1, i2;
    int gathered;
    int c0, c1, c2;
    float sortZ;
    float v[12];
    float invW[3];
    float inT[4][12];
    bool clipped = false;
    int outCount = 3;
};

// Literal port of Triangle.clipNearPlane (java/javax/microedition/m3g/Triangle.java:716-775).
static int clip_near_plane(const float inV[12], const float inT[4][12], const int inC[3],
                           bool hasTex, int units,
                           float outV[16], float outT[4][16], int outC[4]) {
    int outCount = 0;
    for (int i = 0; i < 3; ++i) {
        const int j = (i + 1) & ((i - 2) >> 31);
        const float wi = inV[4 * i + 3], wj = inV[4 * j + 3];
        const float di = add(inV[4 * i + 2], wi);
        const float dj = add(inV[4 * j + 2], wj);
        const bool insideI = di >= 0.0f, insideJ = dj >= 0.0f;
        if (insideI) {
            if (outCount >= 4) return -1;
            for (int c = 0; c < 4; ++c) {
                outV[4 * outCount + c] = inV[4 * i + c];
                if (hasTex) for (int u = 0; u < units; ++u) outT[u][4 * outCount + c] = inT[u][4 * i + c];
            }
            outC[outCount] = inC[i];
            ++outCount;
        }
        if (insideI != insideJ) {
            if (outCount >= 4) return -1;
            const float denom = sub(di, dj);
            const float amt = divf(di, denom);
            if (!std::isfinite(amt)) return -1;
            for (int c = 0; c < 4; ++c) {
                outV[4 * outCount + c] = add(inV[4 * i + c], mul(amt, sub(inV[4 * j + c], inV[4 * i + c])));
                if (hasTex) {
                    for (int u = 0; u < units; ++u)
                        outT[u][4 * outCount + c] = add(inT[u][4 * i + c], mul(amt, sub(inT[u][4 * j + c], inT[u][4 * i + c])));
                }
            }
            const uint32_t cA = uint32_t(inC[i]), cB = uint32_t(inC[j]);
            const int32_t alpha = java_fp_integer<int32_t>(mul(amt, 256.0f));
            const uint32_t rbA = cA & 0x00FF00FFu, rbB = cB & 0x00FF00FFu;
            const uint32_t agA = (cA >> 8) & 0x00FF00FFu, agB = (cB >> 8) & 0x00FF00FFu;
            const uint32_t rb = (rbA + uint32_t(sar(uint32_t(int32_t(rbB - rbA) * alpha), 8))) & 0x00FF00FFu;
            const uint32_t ag = (agA + uint32_t(sar(uint32_t(int32_t(agB - agA) * alpha), 8))) & 0x00FF00FFu;
            outC[outCount] = int_bits(rb | (ag << 8));
            ++outCount;
        }
    }
    return outCount;
}

// Mirror the exact preconditions of m3g_assembly242::emit for fan 0 or 1.  This
// function only reads; it never writes a Triangle field.  Keeping this check
// separate is what makes pass 1 able to fail closed.
static bool validate_emit(int cid, int triangle, int inV, int inT, int inC,
                          bool hasTex, int units, int fan = 0) {
    (void)cid;
    if (fan < 0 || fan > 1 || units < 0 || units > 4) return false;
    if (!exact_class(triangle, "javax/microedition/m3g/Triangle")) return false;
    const size_t vneed = size_t((fan + 2) * 4 + 4);
    const size_t tneed = size_t((fan + 2) * 4 + 2);
    const size_t cneed = size_t(fan + 3);
    auto* src = m3g_array(inV, "[F", vneed);
    auto* coords = m3g_array(inT, "[[F", units);
    auto* colors = m3g_array(inC, "[I", cneed);
    auto* v = m3g_array(m3g_ref(triangle, "v", "[F"), "[F", 12);
    auto* iw = m3g_array(m3g_ref(triangle, "invW", "[F"), "[F", 3);
    auto* ts = m3g_array(m3g_ref(triangle, "t", "[[F"), "[[F", hasTex ? units : 0);
    auto* cs = m3g_array(m3g_ref(triangle, "colors", "[I"), "[I", 3);
    auto* sort = m3g_field(triangle, "sortZ", "F");
    auto* hc = m3g_field(triangle, "hasVertexColors", "Z");
    if (!src || !coords || !colors || !v || !iw || !ts || !cs || !sort || !hc ||
        v == iw || v == src || iw == src || cs == colors) return false;
    if (hasTex) {
        for (int u = 0; u < units; ++u) {
            int r = coords->get(u).ref;
            if (!r) continue;
            auto* a = m3g_array(r, "[F", tneed);
            auto* b = m3g_array(ts->get(u).ref, "[F", 6);
            if (!a || !b || a == b || b == v || b == iw || a == v || a == iw ||
                b == src) return false;
            for (int k = 0; k < u; ++k) {
                if (ts->get(k).ref && ts->get(k).ref == ts->get(u).ref) return false;
            }
        }
    }
    return true;
}

static bool set_static(int cid, int key, const char* name, const char* desc, Value value) {
    auto* field = m3g_texture238::stat(cid, key, name, desc);
    if (!field) return false;
    *field = value;
    return true;
}

static bool emit_cached_tri(int triangle, const EmittedTri& et, bool hasTex, bool hasColors, int units) {
    if (!VMS_RS(g_m3g_mesh242_enabled)) return false;
    auto fail = []() { ++m3g_assembly242::declines; return false; };
    if (units < 0 || units > 4 || !exact_class(triangle, "javax/microedition/m3g/Triangle")) return fail();
    auto* v = m3g_array(m3g_ref(triangle, "v", "[F"), "[F", 12);
    auto* iw = m3g_array(m3g_ref(triangle, "invW", "[F"), "[F", 3);
    auto* ts = m3g_array(m3g_ref(triangle, "t", "[[F"), "[[F", hasTex ? units : 0);
    auto* cs = m3g_array(m3g_ref(triangle, "colors", "[I"), "[I", 3);
    auto* sort = m3g_field(triangle, "sortZ", "F");
    auto* hc = m3g_field(triangle, "hasVertexColors", "Z");
    if (!v || !iw || !ts || !cs || !sort || !hc || v == iw) return fail();
    ArrayStorage* targets[4] = {};
    if (hasTex) {
        for (int u = 0; u < units; ++u) {
            auto* b = m3g_array(ts->get(size_t(u)).ref, "[F", 6);
            if (!b || b == v || b == iw) return fail();
            for (int k = 0; k < u; ++k) if (targets[k] == b) return fail();
            targets[u] = b;
        }
    }
    if (!v->write_floats(0, et.v, 12)) {
        for (int i = 0; i < 12; ++i) put(v, size_t(i), et.v[i]);
    }
    if (!iw->write_floats(0, et.invW, 3)) {
        for (int i = 0; i < 3; ++i) put(iw, size_t(i), et.invW[i]);
    }
    for (int u = 0; u < units; ++u) {
        if (targets[u] && !targets[u]->write_floats(0, et.uv[u], 6)) {
            for (int i = 0; i < 6; ++i) put(targets[u], size_t(i), et.uv[u][i]);
        }
    }
    *sort = Value::of_i(f_bits(et.sortZ));
    *hc = Value::of_i(hasColors);
    if (hasColors) {
        cs->set(0, Value::of_i(et.colors[0]));
        cs->set(1, Value::of_i(et.colors[1]));
        cs->set(2, Value::of_i(et.colors[2]));
    }
    ++m3g_assembly242::emitted;
    return true;
}

static bool materialize_emitted_to_pool(int cid, int poolRef, ArrayStorage* pool,
                                        const std::vector<EmittedTri>& unsorted,
                                        bool hasTex, bool hasColors, int units) {
    if (!pool || unsorted.size() > pool->size()) return false;
    auto* sortField = m3g_texture238::stat(cid, 20, "result", "[Ljavax/microedition/m3g/Triangle;");
    if (!sortField || sortField->ref != poolRef) return false;
    for (size_t i = 0; i < unsorted.size(); ++i) {
        const int triRef = pool->get(i).ref;
        if (!emit_cached_tri(triRef, unsorted[i], hasTex, hasColors, units)) return false;
    }
    return m3g_sort_front_to_back(poolRef, int(unsorted.size()));
}

static bool run_core(int cid, int vr, int tr, int material, int shade, bool twoSide,
                     bool local, int eye, int norm, int matrix, int lights, int lp,
                     int ld, int scope, int tris, int renderable, int cull, int vb,
                     bool clockwise, bool perspective, bool aa,
                     bool emit_to_pool, std::vector<EmittedTri>* out_unsorted,
                     bool* out_has_colors) {
    auto fail = []() { ++declines; return false; };
    if (!enabled()) return fail();
    ++calls;
    if (aa) return fail();

    int g3d = m3g_texture238::class_id("javax/microedition/m3g/Graphics3D");
    if (g3d < 0) return fail();
    auto* unitsField = m3g_texture238::stat(g3d, 0, "ACTIVE_TEXTURE_UNITS", "B");
    if (!unitsField) return fail();
    const int units = unitsField->i;
    if (units < 0 || units > 4) return fail();

    if (!exact_class(vb, "javax/microedition/m3g/VertexBuffer")) return fail();

    auto* trisArray = m3g_array(tris, "[I", 0);
    auto* renderArray = m3g_array(renderable, "[I", 1);
    if (!trisArray || !renderArray) return fail();
    if (trisArray->size() > size_t(INT32_MAX) * 3) return fail();
    const int totalTris = int(trisArray->size() / 3);
    if (totalTris > (1 << 20)) return fail();

    int64_t needed = int64_t(totalTris) * 2;
    if (needed > INT32_MAX) return fail();
    auto* poolField = m3g_texture238::stat(cid, 20, "result",
                                           "[Ljavax/microedition/m3g/Triangle;");
    if (!poolField) return fail();
    const int poolRef = poolField->ref;
    auto* pool = m3g_array(poolRef, "[Ljavax/microedition/m3g/Triangle;",
                           size_t(needed));
    if (!pool) { ++pool_short; return fail(); }

    auto* vert = m3g_array(vr, "[F", 0);
    auto* texc = m3g_array(tr, "[[F", std::max(1, units));
    if (!vert || !texc) return fail();
    const bool hasTex = texc->get(0).ref != 0;
    ArrayStorage* texSrc[4] = {};
    if (hasTex) {
        for (int u = 0; u < units; ++u) {
            const int r = texc->get(u).ref;
            if (!r) return fail();
            texSrc[u] = m3g_array(r, "[F", 0);
            if (!texSrc[u]) return fail();
        }
    }

    auto* inVField = m3g_texture238::stat(cid, 17, "inV", "[F");
    auto* inTField = m3g_texture238::stat(cid, 18, "inT", "[[F");
    auto* inCField = m3g_texture238::stat(cid, 19, "inC", "[I");
    if (!inVField || !inTField || !inCField) return fail();
    const int inV = inVField->ref, inT = inTField->ref, inC = inCField->ref;
    auto* inVArray = m3g_array(inV, "[F", 12);
    auto* inTArray = m3g_array(inT, "[[F", units);
    auto* inCArray = m3g_array(inC, "[I", 3);
    if (!inVArray || !inTArray || !inCArray || inVArray == vert) return fail();
    ArrayStorage* inTSub[4] = {};
    if (hasTex) {
        for (int u = 0; u < units; ++u) {
            inTSub[u] = m3g_array(inTArray->get(size_t(u)).ref, "[F", 12);
            if (!inTSub[u] || inTSub[u] == vert || inTSub[u] == inVArray || inTSub[u] == texSrc[u])
                return fail();
            for (int k = 0; k < u; ++k) if (inTSub[k] == inTSub[u]) return fail();
        }
    }

    int colorArray = m3g_ref(vb, "colors", "Ljavax/microedition/m3g/VertexArray;");
    ArrayStorage* colorRaw = nullptr;
    int colorVerts = 0, colorComps = 0, colorType = 0, defaultColor = 0;
    if (colorArray) {
        if (!vertex(colorArray, colorRaw, colorVerts, colorComps, colorType) ||
            colorType != 1 || colorComps < 3) {
            if (totalTris > 0) { ++m3g_assembly242::declines; return fail(); }
        }
    } else {
        if (!m3g_int(vb, "defaultColor", "I", defaultColor)) {
            if (totalTris > 0) { ++m3g_assembly242::declines; return fail(); }
        }
    }

    bool hasLighting = false;
    if (norm && material && lights) {
        int vec = m3g_ref(lights, "elements", "Ljava/util/Vector;");
        int lightCount = 0;
        if (vec && m3g_int(vec, "elementCount", "I", lightCount) && lightCount > 0) {
            hasLighting = true;
        }
    }
    const bool hasColors = hasLighting || colorArray != 0;
    if (out_has_colors) *out_has_colors = hasColors;

    if (hasLighting) {
        int ambient = 0, diffuse = 0, specular = 0, emissive = 0, tracking = 0, shinBits = 0;
        if (!m3g_int(material, "ambientColor", "I", ambient) ||
            !m3g_int(material, "diffuseColor", "I", diffuse) ||
            !m3g_int(material, "specularColor", "I", specular) ||
            !m3g_int(material, "emissiveColor", "I", emissive) ||
            !m3g_int(material, "shininess", "F", shinBits) ||
            !m3g_int(material, "tracking", "Z", tracking)) return fail();
        (void)tracking;
        const float inv = 0.003921569f;
        float ma[3] = {mul(float((ambient >> 16) & 255), inv),
                       mul(float((ambient >> 8) & 255), inv),
                       mul(float(ambient & 255), inv)};
        float md[3] = {mul(float((diffuse >> 16) & 255), inv),
                       mul(float((diffuse >> 8) & 255), inv),
                       mul(float(diffuse & 255), inv)};
        float ms[3] = {mul(float((specular >> 16) & 255), inv),
                       mul(float((specular >> 8) & 255), inv),
                       mul(float(specular & 255), inv)};
        float me[3] = {mul(float((emissive >> 16) & 255), inv),
                       mul(float((emissive >> 8) & 255), inv),
                       mul(float(emissive & 255), inv)};
        const int lightAlpha = int(uint32_t(diffuse) >> 24);
        if (!set_static(cid, 21, "matAmbient", "I", Value::of_i(ambient)) ||
            !set_static(cid, 22, "matDiffuse", "I", Value::of_i(diffuse)) ||
            !set_static(cid, 23, "matSpecular", "I", Value::of_i(specular)) ||
            !set_static(cid, 24, "matEmissive", "I", Value::of_i(emissive))) return fail();
        const char* names[13] = {"maR", "mdR", "msR", "meR", "maG", "mdG", "msG",
                                 "meG", "maB", "mdB", "msB", "meB", "shininess"};
        float values[13] = {ma[0], md[0], ms[0], me[0], ma[1], md[1], ms[1],
                            me[1], ma[2], md[2], ms[2], me[2], bits_f(shinBits)};
        for (int j = 0; j < 13; ++j) {
            if (!set_static(cid, 3 + j, names[j], "F", Value::of_i(f_bits(values[j]))))
                return fail();
        }
        if (!set_static(cid, 16, "lightAlpha", "I", Value::of_i(lightAlpha)))
            return fail();
    }

    std::vector<Plan> plans;
    plans.reserve(size_t(totalTris));
    int outV = 0, outT = 0, outC = 0;
    bool outFetched = false;
    auto ensure_out_scratch = [&]() -> bool {
        if (outFetched) return outV && outT && outC;
        outFetched = true;
        Value* ovf = m3g_texture238::stat(cid, 25, "outV", "[F");
        Value* otf = m3g_texture238::stat(cid, 26, "outT", "[[F");
        Value* ocf = m3g_texture238::stat(cid, 27, "outC", "[I");
        if (!ovf || !otf || !ocf) return false;
        if (!m3g_array(ovf->ref, "[F", 16) || !m3g_array(otf->ref, "[[F", units) ||
            !m3g_array(ocf->ref, "[I", 4)) return false;
        if (ovf->ref == inV || ovf->ref == vr || ocf->ref == inC) return false;
        outV = ovf->ref; outT = otf->ref; outC = ocf->ref;
        return true;
    };
    size_t emitCursor = 0;
    bool anyClipped = false;
    const int32_t* trisRaw = static_cast<const ArrayStorage&>(*trisArray).int_data();
    const size_t vertFloats = vert->size();

    // Pass 1: hoisted gather + cull + single-pass cache of v[12], invW[3], inT[4][12], colors[3].
    for (int t = 0; t < totalTris; ++t) {
        const int i0 = trisRaw ? trisRaw[3 * t]     : trisArray->get(size_t(3 * t)).i;
        const int i1 = trisRaw ? trisRaw[3 * t + 1] : trisArray->get(size_t(3 * t + 1)).i;
        const int i2 = trisRaw ? trisRaw[3 * t + 2] : trisArray->get(size_t(3 * t + 2)).i;
        if (i0 < 0 || i1 < 0 || i2 < 0) { ++m3g_assembly242::declines; return fail(); }
        const int largest = std::max(i0, std::max(i1, i2));
        if (size_t(largest) * 4u + 4u > vertFloats) { ++m3g_assembly242::declines; return fail(); }

        const int indices[3] = {i0, i1, i2};
        float v[12];
        for (int n = 0; n < 3; ++n) {
            const size_t base = size_t(indices[n]) * 4u;
            if (!vert->read_floats(base, v + n * 4, 4)) {
                for (int j = 0; j < 4; ++j) v[n * 4 + j] = get(vert, base + size_t(j));
            }
        }
        const float a = sub(mul(v[0], v[5]), mul(v[1], v[4]));
        const float b = sub(mul(v[4], v[9]), mul(v[5], v[8]));
        const float c = sub(mul(v[8], v[1]), mul(v[9], v[0]));
        const bool ccw = add(add(mul(a, v[11]), mul(b, v[3])), mul(c, v[7])) > 0.0f;
        const bool front = clockwise ^ ccw;
        if ((cull == 160 && !front) || (cull == 161 && front)) {
            ++m3g_assembly242::culled; ++culled; continue;
        }
        bool frustum_out = false;
        for (int axis = 0; axis < 3; ++axis) {
            if ((v[axis] < -v[3] && v[4 + axis] < -v[7] && v[8 + axis] < -v[11]) ||
                (v[axis] >  v[3] && v[4 + axis] >  v[7] && v[8 + axis] >  v[11])) {
                frustum_out = true; break;
            }
        }
        if (frustum_out) {
            ++m3g_assembly242::culled; ++culled; continue;
        }

        float inTLocal[4][12] = {};
        if (hasTex) {
            const size_t tneed = size_t(largest) * 4u + 4u;
            for (int u = 0; u < units; ++u) {
                if (texSrc[u]->size() < tneed) { ++m3g_assembly242::declines; return fail(); }
                for (int n = 0; n < 3; ++n) {
                    const size_t base = size_t(indices[n]) * 4u;
                    if (!texSrc[u]->read_floats(base, inTLocal[u] + n * 4, 4)) {
                        for (int j = 0; j < 4; ++j) inTLocal[u][n * 4 + j] = get(texSrc[u], base + size_t(j));
                    }
                }
            }
        }

        int c0 = defaultColor, c1 = defaultColor, c2 = defaultColor;
        if (colorArray) {
            if (!colorRaw || largest >= colorVerts) { ++m3g_assembly242::declines; return fail(); }
            int packed[3];
            for (int j = 0; j < 3; ++j) {
                const size_t off = size_t(indices[j]) * size_t(colorComps);
                uint32_t p = colorComps == 3 ? 0xff000000u : (uint32_t(colorRaw->get(off + 3u).i) & 255u) << 24;
                p |= (uint32_t(colorRaw->get(off).i) & 255u) << 16;
                p |= (uint32_t(colorRaw->get(off + 1u).i) & 255u) << 8;
                p |= uint32_t(colorRaw->get(off + 2u).i) & 255u;
                packed[j] = int_bits(p);
            }
            c0 = packed[0]; c1 = packed[1]; c2 = packed[2];
        }
        ++m3g_assembly242::gathered;
        const int g = front ? 1 : 2;

        for (int j = 0; j < 12; ++j) if (!std::isfinite(v[j])) return fail();
        if (hasTex) {
            for (int u = 0; u < units; ++u)
                for (int j = 0; j < 12; ++j)
                    if (!std::isfinite(inTLocal[u][j])) return fail();
        }

        const bool needsClip = (v[2] < -v[3] || v[6] < -v[7] || v[10] < -v[11]);
        if (needsClip) {
            if (!near_clip_enabled) { ++near_clip; return fail(); }
            if (!ensure_out_scratch()) { ++near_clip; return fail(); }
            float outVLocal[16] = {}, outTLocal[4][16] = {};
            int inCLocal[3] = {c0, c1, c2}, outCLocal[4] = {};
            const int outCount = clip_near_plane(v, inTLocal, inCLocal, hasTex, units,
                                                 outVLocal, outTLocal, outCLocal);
            if (outCount < 0 || outCount > 4) { ++near_clip; return fail(); }
            if (outCount < 3) {
                if (hasLighting) {
                    Plan p{};
                    p.triIndex = t; p.i0 = i0; p.i1 = i1; p.i2 = i2;
                    p.gathered = g; p.sortZ = 0.0f;
                    p.c0 = c0; p.c1 = c1; p.c2 = c2;
                    std::memcpy(p.v, v, sizeof(v));
                    if (hasTex) std::memcpy(p.inT, inTLocal, sizeof(inTLocal));
                    p.clipped = true; p.outCount = 0;
                    plans.push_back(p);
                } else {
                    ++culled;
                }
                anyClipped = true;
                continue;
            }
            for (int k = 0; k < outCount; ++k) {
                const float wk = outVLocal[4 * k + 3];
                if (!std::isfinite(wk) || wk <= 0.0f) { ++near_clip; return fail(); }
                const float invk = divf(1.0f, wk);
                if (!std::isfinite(invk)) { ++near_clip; return fail(); }
                for (int cc = 0; cc < 3; ++cc) {
                    if (!std::isfinite(outVLocal[4 * k + cc]) || !std::isfinite(mul(outVLocal[4 * k + cc], invk)))
                        { ++near_clip; return fail(); }
                }
                if (hasTex) for (int u = 0; u < units; ++u)
                    for (int cc = 0; cc < 2; ++cc)
                        if (!std::isfinite(outTLocal[u][4 * k + cc])) { ++near_clip; return fail(); }
            }
            const int numFan = outCount - 2;
            if (emitCursor + size_t(numFan) > pool->size()) { ++pool_short; return fail(); }
            if (emit_to_pool) {
                for (int fan = 0; fan < numFan; ++fan) {
                    const int triRef = pool->get(emitCursor + size_t(fan)).ref;
                    if (!validate_emit(cid, triRef, outV, outT, outC, hasTex, units, fan)) return fail();
                }
            }
            emitCursor += size_t(numFan);
            anyClipped = true;
            Plan p{};
            p.triIndex = t; p.i0 = i0; p.i1 = i1; p.i2 = i2;
            p.gathered = g; p.sortZ = 0.0f;
            p.c0 = c0; p.c1 = c1; p.c2 = c2;
            std::memcpy(p.v, v, sizeof(v));
            if (hasTex) std::memcpy(p.inT, inTLocal, sizeof(inTLocal));
            p.clipped = true; p.outCount = outCount;
            plans.push_back(p);
            continue;
        }

        if (v[3] <= 0.0f || v[7] <= 0.0f || v[11] <= 0.0f) return fail();
        if (emitCursor >= pool->size()) { ++pool_short; return fail(); }
        if (emit_to_pool) {
            const int triRef = pool->get(emitCursor).ref;
            if (!validate_emit(cid, triRef, inV, inT, inC, hasTex, units, 0)) return fail();
        }

        const float inv0 = divf(1.0f, v[3]);
        const float inv1 = divf(1.0f, v[7]);
        const float inv2 = divf(1.0f, v[11]);
        if (!std::isfinite(inv0) || !std::isfinite(inv1) || !std::isfinite(inv2))
            return fail();
        const float z = mul(add(add(mul(v[2], inv0), mul(v[6], inv1)),
                                mul(v[10], inv2)), 0.33333334f);
        if (!std::isfinite(z)) return fail();

        ++emitCursor;
        Plan p{};
        p.triIndex = t;
        p.i0 = i0; p.i1 = i1; p.i2 = i2; p.gathered = g; p.sortZ = z;
        p.c0 = c0; p.c1 = c1; p.c2 = c2;
        std::memcpy(p.v, v, sizeof(v));
        p.invW[0] = inv0; p.invW[1] = inv1; p.invW[2] = inv2;
        if (hasTex) std::memcpy(p.inT, inTLocal, sizeof(inTLocal));
        p.clipped = false; p.outCount = 3;
        plans.push_back(p);
    }

    // Pass 1b: hoisted SubmeshLighter across all surviving triangles (single validation/commit + vertex cache).
    if (hasLighting && !plans.empty()) {
        m3g_lighting242::SubmeshLighter lighter;
        if (!lighter.begin(cid, eye, norm, matrix, material, shade, local,
                           lights, lp, ld, scope, tris, inC))
            return fail();
        for (size_t n = 0; n < plans.size(); ++n) {
            Plan& p = plans[n];
            if (!lighter.light_triangle(3 * p.triIndex, twoSide && p.gathered != 1,
                                        p.c0, p.c1, p.c2))
                return fail();
        }
        const Plan& lastP = plans.back();
        lighter.commit(lastP.c0, lastP.c1, lastP.c2);
    }

    // Build EmittedTri list in C++ memory with ZERO second gather() or extra 1/w divides.
    std::vector<EmittedTri> local_emitted;
    std::vector<EmittedTri>& emitted = out_unsorted ? *out_unsorted : local_emitted;
    emitted.clear();
    emitted.reserve(emitCursor);
    const Plan* lastEmittedPlan = nullptr;
    for (size_t n = 0; n < plans.size(); ++n) {
        const Plan& p = plans[n];
        if (p.outCount < 3) continue;
        lastEmittedPlan = &p;
        if (!p.clipped) {
            EmittedTri et{};
            for (int k = 0; k < 3; ++k) {
                const float iw = p.invW[k];
                et.invW[k] = iw;
                et.v[4 * k + 0] = mul(p.v[4 * k + 0], iw);
                et.v[4 * k + 1] = mul(p.v[4 * k + 1], iw);
                et.v[4 * k + 2] = mul(p.v[4 * k + 2], iw);
                et.v[4 * k + 3] = 1.0f;
            }
            if (hasTex) {
                for (int u = 0; u < units; ++u) {
                    for (int k = 0; k < 3; ++k) {
                        const float s0 = p.inT[u][4 * k + 0], t0 = p.inT[u][4 * k + 1];
                        et.uv[u][2 * k + 0] = perspective ? mul(s0, p.invW[k]) : s0;
                        et.uv[u][2 * k + 1] = perspective ? mul(t0, p.invW[k]) : t0;
                    }
                }
            }
            et.colors[0] = p.c0; et.colors[1] = p.c1; et.colors[2] = p.c2;
            et.sortZ = p.sortZ;
            emitted.push_back(et);
        } else {
            float outVLocal[16] = {}, outTLocal[4][16] = {};
            int inCLocal[3] = {p.c0, p.c1, p.c2}, outCLocal[4] = {};
            const int outCount = clip_near_plane(p.v, p.inT, inCLocal, hasTex, units,
                                                 outVLocal, outTLocal, outCLocal);
            if (outCount != p.outCount) return fail();
            if (emit_to_pool) {
                auto* outVArray = m3g_array(outV, "[F", 16);
                auto* outTArray = m3g_array(outT, "[[F", units);
                auto* outCArray = m3g_array(outC, "[I", 4);
                if (!outVArray || !outTArray || !outCArray) return fail();
                for (int j = 0; j < outCount * 4; ++j) put(outVArray, size_t(j), outVLocal[j]);
                for (int j = 0; j < outCount; ++j) outCArray->set(size_t(j), Value::of_i(outCLocal[j]));
                if (hasTex) {
                    for (int u = 0; u < units; ++u) {
                        int r = outTArray->get(size_t(u)).ref;
                        if (!r) continue;
                        auto* a = m3g_array(r, "[F", size_t(outCount) * 4);
                        if (!a) return fail();
                        for (int j = 0; j < outCount * 4; ++j) put(a, size_t(j), outTLocal[u][j]);
                    }
                }
            }
            for (int fan = 0; fan < outCount - 2; ++fan) {
                const int offs[3] = {0, (fan + 1) * 4, (fan + 2) * 4};
                EmittedTri et{};
                for (int k = 0; k < 3; ++k) {
                    const int off = offs[k];
                    const float iw = divf(1.0f, outVLocal[off + 3]);
                    et.invW[k] = iw;
                    et.v[4 * k + 0] = mul(outVLocal[off + 0], iw);
                    et.v[4 * k + 1] = mul(outVLocal[off + 1], iw);
                    et.v[4 * k + 2] = mul(outVLocal[off + 2], iw);
                    et.v[4 * k + 3] = 1.0f;
                    if (hasTex) {
                        for (int u = 0; u < units; ++u) {
                            const float s0 = outTLocal[u][off + 0], t0 = outTLocal[u][off + 1];
                            et.uv[u][2 * k + 0] = perspective ? mul(s0, iw) : s0;
                            et.uv[u][2 * k + 1] = perspective ? mul(t0, iw) : t0;
                        }
                    }
                }
                et.colors[0] = outCLocal[0];
                et.colors[1] = outCLocal[fan + 1];
                et.colors[2] = outCLocal[fan + 2];
                et.sortZ = mul(add(add(et.v[2], et.v[6]), et.v[10]), 0.33333334f);
                emitted.push_back(et);
            }
        }
    }

    if (lastEmittedPlan) {
        if (!inVArray->write_floats(0, lastEmittedPlan->v, 12)) {
            for (int j = 0; j < 12; ++j) put(inVArray, size_t(j), lastEmittedPlan->v[j]);
        }
        inCArray->set(0, Value::of_i(lastEmittedPlan->c0));
        inCArray->set(1, Value::of_i(lastEmittedPlan->c1));
        inCArray->set(2, Value::of_i(lastEmittedPlan->c2));
        if (hasTex) {
            for (int u = 0; u < units; ++u) {
                if (!inTSub[u]->write_floats(0, lastEmittedPlan->inT[u], 12)) {
                    for (int j = 0; j < 12; ++j) put(inTSub[u], size_t(j), lastEmittedPlan->inT[u][j]);
                }
            }
        }
    }

    const size_t outIdx = emitted.size();
    if (emit_to_pool) {
        if (!materialize_emitted_to_pool(cid, poolRef, pool, emitted, hasTex, hasColors, units))
            return fail();
    } else {
        auto* sortField = m3g_texture238::stat(cid, 20, "result", "[Ljavax/microedition/m3g/Triangle;");
        if (!sortField || sortField->ref != poolRef) return fail();
        m3g_assembly242::emitted += outIdx;
        ++VMS_RS(g_m3g_native_sorts);
    }
    renderArray->set(0, Value::of_i(int(outIdx)));
    triangles += outIdx;
    if (anyClipped) ++near_clip_handled;
    return true;
}

static bool run(int cid, int vr, int tr, int material, int shade, bool twoSide,
                bool local, int eye, int norm, int matrix, int lights, int lp,
                int ld, int scope, int tris, int renderable, int cull, int vb,
                bool clockwise, bool perspective, bool aa) {
    return run_core(cid, vr, tr, material, shade, twoSide, local, eye, norm, matrix,
                    lights, lp, ld, scope, tris, renderable, cull, vb, clockwise,
                    perspective, aa, true, nullptr, nullptr);
}

// ===========================================================================
// A2: native rasterisation of the triangles just assembled by run().
//
// Port map (java/javax/microedition/m3g/Graphics3D.java):
//   viewport transform of the screen vertices .......... 908-940 (Java builds
//       tr; the native side mirrors Triangle.transform at 815-831)
//   submesh-level prelude (hasColors .. texFilter) ..... 943-962
//   per-triangle raster prelude ........................ 964-1177
//   renderTriangleHalf prelude (half 0 and 1) .......... 1526-1608
//   row state expected after the Java loop ............. 1607-1700, 1775-1805
//
// Pixels are produced only by m3g_row240::draw_half, the same kernel Java's
// _rasterHalf242 hook calls.  The Java-owned transients draw_half does not
// publish (curS/curT/sL/tL/delta*) are reconstructed here with the exact
// operation order of the Java rows, so a later Java-mode call still sees the
// same state.
//
// Two-pass atomicity: no pixel is written until every triangle has passed the
// prelude; any decline (including a mid-kernel draw_half decline) restores the
// touched rectangle plus all scalar transients and returns false, which makes
// the unchanged Java loop run from its original state.
// ===========================================================================
static uint64_t raster_attempts = 0;
static uint64_t raster_draws = 0;
static uint64_t raster_declines = 0;
static bool last_raster_done = false;
// Temporary diagnostics: build_fused_context outcome histogram.
// fused_ctx_site[0] = success; 1..13 = failing return site number;
// 14 = draw-loop prep reached; 15 = fused gate open; 16 = plans.empty return;
// 17 = draw loop completed; 18 = lastIndex bounds false; 19 = rect bounds false;
// 20 = hasTex entry curS/curT stat read false; 21 = no-fog-no-dither entry return;
// 22 = AA entry return; 23 = units/geometry entry return.
static uint64_t fused_ctx_site[24] = {};
static uint64_t fused_ctx_reason[4] = {};  // prepare_texture decline reasons
// Diagnostic counters are only touched while the fused flag is on, so the
// default-OFF path stays byte-identical to the pre-fused build.
static inline void fused_site(int site) {
    if (site >= 0 && site < 24 && VMS_RS(g_m3g_half_fused_enabled)) ++fused_ctx_site[site];
}

#if defined(J2ME_M3G_ROW240_H)
// The raster stage needs the row kernel.  Production includes m3g_row240.h
// before this header (j2mevm.cpp); the A1 host harness deliberately does not,
// so the A1 gate keeps exercising the assembly-only subset unchanged.
static bool raster_done() { return last_raster_done; }

struct RasterHalf {
    bool on = false;
    int ys = 0, ye = 0;
    float xl = 0.0f, xr = 0.0f, zl = 0.0f, pwl = 0.0f;
    float dxl = 0.0f, dxr = 0.0f, dzl = 0.0f, dpwl = 0.0f;
    float sl[4] = {0, 0, 0, 0}, tl[4] = {0, 0, 0, 0};
    float ds[4] = {0, 0, 0, 0}, dt[4] = {0, 0, 0, 0};
};

struct RasterTri {
    int triRef = 0;
    float ax = 0.0f, ay = 0.0f;
    float v0 = 0.0f, v1 = 0.0f;  // the pool's NDC v[0]/v[1], restored after each half
    float z_step = 0.0f, pw_step = 0.0f, depth_offset = 0.0f;
    float ss[4] = {0, 0, 0, 0}, ts[4] = {0, 0, 0, 0};  // stepS / stepT
    float sx[4] = {0, 0, 0, 0}, sy[4] = {0, 0, 0, 0};  // sStepX / sStepY
    float tx[4] = {0, 0, 0, 0}, ty[4] = {0, 0, 0, 0};  // tStepX / tStepY
    float aX = 0, aY = 0, rX = 0, rY = 0, gX = 0, gY = 0, bX = 0, bY = 0;
    float dwdx = 0.0f, dwdy = 0.0f;
    bool has_anchor_color = false;
    uint32_t anchor_color = 0;
    RasterHalf h[2];
};

struct RasterSnap {
    int x0 = 0, y0 = 0, rows = 0, cols = 0;
    size_t first_index = 0;
    bool has_depth = false;
    std::vector<int32_t> px;
    std::vector<int16_t> dep;
    m3g_a2_backup::PackedRect packed;
    m3g_a2_backup::UndoLog undo;
    bool use_undo = false;
    int paint = 0;
    float cur_s[4] = {0, 0, 0, 0}, cur_t[4] = {0, 0, 0, 0};
    float sl[4] = {0, 0, 0, 0}, tl[4] = {0, 0, 0, 0};
    int delta[4] = {0, 0, 0, 0};
};

static int jmax242(int a, int b) { const int d = a - b; return a - (d & (d >> 31)); }
static int jmin242(int a, int b) { const int d = a - b; return b + (d & (d >> 31)); }

// M3GMath.sqrt(x) == x * invSqrt(x); the Newton steps are kept verbatim.
static float jsqrt242(float x) {
    const float xhalf = mul(0.5f, x);
    int32_t i = 0x5f375996 - (int32_t(f_bits(x)) >> 1);
    float y = bits_f(i);
    y = mul(y, sub(1.5f, mul(mul(xhalf, y), y)));
    y = mul(y, sub(1.5f, mul(mul(xhalf, y), y)));
    return mul(x, y);
}

static bool finite242(float x) { return std::isfinite(x); }

// Transform.transform's Java path, one row at a time, left to right.
static float xrow242(const float* m, int r, float x, float y, float z, float w) {
    return add(add(add(mul(m[4 * r], x), mul(m[4 * r + 1], y)),
                   mul(m[4 * r + 2], z)),
               mul(m[4 * r + 3], w));
}

static void stat_float(int cid, int key, const char* name, float x) {
    Value* s = m3g_texture238::stat(cid, key, name, "F");
    if (s) s->i = f_bits(x);
}

static void stat_array(int cid, int key, const char* name, const float* v, int n) {
    Value* s = m3g_texture238::stat(cid, key, name, "[F");
    if (!s) return;
    ArrayStorage* a = m3g_array(s->ref, "[F", size_t(n));
    if (!a) return;
    for (int i = 0; i < n; ++i) put(a, size_t(i), v[i]);
}

static bool read_stat_array(int cid, int key, const char* name, int units, float* out) {
    Value* s = m3g_texture238::stat(cid, key, name, "[F");
    if (!s) return false;
    ArrayStorage* a = m3g_array(s->ref, "[F", size_t(units));
    if (!a) return false;
    for (int i = 0; i < units; ++i) out[i] = get(a, size_t(i));
    return true;
}

// ---------------------------------------------------------------------------
// Fused batch half (m3g-half-fused, default OFF).
//
// Removes the per-half fixed overhead of the A2 draw loop:
//   1. every Graphics3D lookup draw_half repeats per half (canvas ints,
//      rasterData/depthBuffer refs, paintPixel, INV_SPAN_TABLE,
//      currAlphaFactor, compBlender/texMode kinds, ACTIVE_TEXTURE_UNITS,
//      prepare_texture, the six s/t arrays, the eight aStep fields) is
//      resolved ONCE per submesh into FusedCtx;
//   2. scratch is allocated for the actual per-row spans (the same RowSpan
//      prepass m3g_half_compact uses), not the rows*canvas_w rectangle;
//   3. commit walks only [span.left, span.left+span.count) per row.
//
// Every pixel-loop and commit expression below is the literal copy of
// m3g_row240::draw_half (lines 369-487); no math was re-associated, reordered
// or "optimised".  Equivalence contract:
//   * No Java executes inside raster(), so heap shape, field values and
//     ArrayStorage payloads are immutable for the duration of the call; the
//     context holds value copies plus int refs only.  The two canvas arrays
//     are still re-fetched through m3g_array per half - exactly the check
//     draw_half performs - so a size shortfall declines the same way.
//   * Every pre-probe failure returns 0 (fallback): the caller then runs the
//     untouched publish+draw_half sequence, so the half is accounted once
//     (m3g_p1b attempts, stats.attempts) and any decline happens in the old
//     path with the old reason.  Fallback is never a wrong-pixel risk.
//   * Post-probe failure is only the sample_unit / unit-finite Coordinate
//     decline, mirrored with the same stats and probe accounting as
//     draw_half; the scratch buffers are private until the unfailable
//     commit, so the caller's rollback (snap rectangle + transients) leaves
//     no residue - the same atomicity argument as draw_half's mid-kernel
//     decline.
//   * Scratch budget: span_slots <= rows*canvas_w <= 524288 is enforced by
//     the prepass budget line (identical to draw_half's compact prepass),
//     and m3g_half_compact::Scratch re-checks MaxSlots/MaxRows internally.
// ---------------------------------------------------------------------------
struct FusedCtx {
    bool valid = false;
    int raster_ref = 0, depth_ref = 0;
    int canvas_w = 0, ox = 0, oy = 0, vx = 0, vy = 0, cl = 0, cr = 0;
    int alpha_factor = 0, comp = -1, tex = -1;
    Value* paint = nullptr;
    float inv_span[9] = {};
    m3g_span239::TextureBatch batch;
    m3g_a2_backup::UndoLog* undo = nullptr; // only-touched-cells rollback sink
};

static bool fused_int_eq(int g, const char* name, int expected) {
    int v = 0;
    return m3g_int(g, name, "I", v) && v == expected;
}

// Any mismatch marks the context invalid; raster() then takes the byte-
// identical old publish+draw_half route.  Every check here is a draw_half
// check with submesh-invariant inputs.
static void build_fused_context(int cid, int g, bool perspective, bool hasTex,
                                bool hasColors, int units, int cw, int ox, int oy,
                                int vx, int vy, int cl, int cr,
                                ArrayStorage* rasterArr, ArrayStorage* depthArr,
                                FusedCtx& f) {
    using namespace m3g_span239;
    f.valid = false;
    auto fail = [&](int site) { if (site >= 0 && site < 24) fused_ctx_site[site]++; };
    if (!m3g_texture238::exact_class(g, "javax/microedition/m3g/Graphics3D")) { fail(1); return; }
    if (!fused_int_eq(g, "canvasWidth", cw) || !fused_int_eq(g, "originX", ox) ||
        !fused_int_eq(g, "originY", oy) || !fused_int_eq(g, "viewx", vx) ||
        !fused_int_eq(g, "viewy", vy) || !fused_int_eq(g, "viewClipL", cl) ||
        !fused_int_eq(g, "viewClipR", cr)) { fail(2); return; }
    if (cw < 1 || cw > m3g_row240::MaxPixels || cl < 0 || cr > cw || cl >= cr) { fail(3); return; }
    f.raster_ref = m3g_ref(g, "rasterData", "[I");
    f.depth_ref = m3g_ref(g, "depthBuffer", "[S");
    ArrayStorage* pixels = m3g_array(f.raster_ref, "[I", 0);
    ArrayStorage* depths = m3g_array(f.depth_ref, "[S", 0);
    if (!pixels || pixels != rasterArr || !depths || depths != depthArr) { fail(4); return; }
    f.canvas_w = cw; f.ox = ox; f.oy = oy; f.vx = vx; f.vy = vy; f.cl = cl; f.cr = cr;
    f.paint = m3g_texture238::stat(cid, 1, "paintPixel", "I");
    if (!f.paint) { fail(5); return; }
    if (perspective) {
        Value* table = m3g_texture238::stat(cid, 19, "INV_SPAN_TABLE", "[F");
        ArrayStorage* values = table ? m3g_array(table->ref, "[F", 9) : nullptr;
        if (!values) { fail(6); return; }
        for (int i = 1; i <= 8; ++i) f.inv_span[i] = bits_f(values->get(size_t(i)).i);
    }
    if (!m3g_int(g, "currAlphaFactor", "I", f.alpha_factor) ||
        f.alpha_factor < 0 || f.alpha_factor > 256) { fail(7); return; }
    const char* cn[] = {"ALPHA", "ALPHA_ADD", "MODULATE", "MODULATE_X2", "PASSTHROUGH"};
    f.comp = m3g_texture238::kind(m3g_ref(g, "compBlender", "Ljavax/microedition/m3g/Graphics3DPipelines$CompositingBlender;"),
                                  "javax/microedition/m3g/Graphics3DPipelines$CompositingBlenders",
                                  "Ljavax/microedition/m3g/Graphics3DPipelines$CompositingBlender;", cn, 5);
    const char* tn[] = {"NO_UNIT", "SINGLE_UNIT", "MULTI_UNIT"};
    f.tex = m3g_texture238::kind(m3g_ref(g, "texMode", "Ljavax/microedition/m3g/Graphics3D$TexturingMode;"),
                                 "javax/microedition/m3g/Graphics3D$TexturingModes",
                                 "Ljavax/microedition/m3g/Graphics3D$TexturingMode;", tn, 3);
    if (f.comp < 0 || f.tex <= 0) { fail(8); return; }
    if (hasTex) {
        Value* active = m3g_texture238::stat(cid, 0, "ACTIVE_TEXTURE_UNITS", "B");
        if (!active) { fail(9); return; }
        if ((f.tex == 2 && active->i != 1) || (f.tex == 3 && (active->i < 2 || active->i > 4)) || f.tex == 1) { fail(10); return; }
        int reason = Shape;
        if (!m3g_span239::prepare_texture(cid, active->i, pixels, f.batch, reason)) { fail(11); if (reason >= 0 && reason < 4) ++fused_ctx_reason[reason]; return; }
        // draw_half fetches these six [F arrays per half; the values are
        // overridden per triangle/half from RasterTri/RasterHalf, but a
        // missing or short array must send the submesh down the old path.
        const char* nm[] = {"sL", "tL", "stepS", "stepT", "dsL_dy", "dtL_dy"};
        for (const char* n : nm) {
            Value* v = m3g_field(g, n, "[F");
            if (!v || !m3g_array(v->ref, "[F", size_t(units))) { fail(12); return; }
        }
    }
    if (hasColors) {
        // draw_half reads the eight aStep* fields per half; the fused kernel
        // takes the values from RasterTri instead, but a missing field would
        // have declined there, so verify existence once here.
        const char* xn[] = {"aStepX", "rStepX", "gStepX", "bStepX"};
        const char* yn[] = {"aStepY", "rStepY", "gStepY", "bStepY"};
        for (int c = 0; c < 4; ++c)
            if (!m3g_field(g, xn[c], "F") || !m3g_field(g, yn[c], "F")) { fail(13); return; }
    }
    f.valid = true;
    fused_site(0);
}

// 1 = drawn, 0 = pre-probe fallback (old publish+draw_half runs),
// -1 = post-probe Coordinate decline (caller rolls the submesh back).
// Thin adapter: assemble the per-triangle BatchParams from the submesh-level
// FusedCtx plus RasterTri/RasterHalf values (bit-identical to what the old
// route publishes to the statics for draw_half to read back) and hand the
// half to the shared kernel, which is also what the _rasterHalf242 bridge
// runs.  All accounting, span scratch and commit live in m3g_half_fused.
static int fused_draw_half(int g, int cid, int tri, const m3g_row240::HalfIn& hin,
                           const RasterTri& p, const RasterHalf& hp, const FusedCtx& f,
                           bool dry = false) {
    m3g_row240::m3g_half_fused::BatchParams bp;
    bp.canvas_w = f.canvas_w; bp.ox = f.ox; bp.oy = f.oy;
    bp.vx = f.vx; bp.vy = f.vy; bp.cl = f.cl; bp.cr = f.cr;
    bp.raster_ref = f.raster_ref; bp.depth_ref = f.depth_ref;
    bp.alpha_factor = f.alpha_factor; bp.comp = f.comp;
    bp.paint = f.paint;
    for (int i = 0; i < 9; ++i) bp.inv_span[i] = f.inv_span[i];
    bp.batch = f.batch;
    bp.undo = f.undo;
    for (int u = 0; u < 4; ++u) {
        bp.sl[u] = hp.sl[u]; bp.tl[u] = hp.tl[u];
        bp.ds[u] = hp.ds[u]; bp.dt[u] = hp.dt[u];
        bp.ss[u] = p.ss[u]; bp.ts[u] = p.ts[u];
        bp.sx[u] = p.sx[u]; bp.tx[u] = p.tx[u];
        bp.sy[u] = p.sy[u]; bp.ty[u] = p.ty[u];
    }
    bp.dwdx = p.dwdx; bp.dwdy = p.dwdy;
    bp.ax = p.ax; bp.ay = p.ay;
    bp.step_x[0] = p.aX; bp.step_x[1] = p.rX; bp.step_x[2] = p.gX; bp.step_x[3] = p.bX;
    bp.step_y[0] = p.aY; bp.step_y[1] = p.rY; bp.step_y[2] = p.gY; bp.step_y[3] = p.bY;
    bp.has_anchor_color = p.has_anchor_color;
    bp.anchor_color = p.anchor_color;
    return m3g_row240::m3g_half_fused::run_half(g, cid, tri, hin, &bp, dry);
}

// Rollback storage is mandatory. No closed-form endpoint estimate proves
// every later kernel gate (including array bounds and float DDA failure).
#endif  // J2ME_M3G_ROW240_H

#if defined(J2ME_M3G_ROW240_H)
// ---------------------------------------------------------------------------
// Raster stage.  Every float expression below is the literal Java expression
// from the cited line, executed through the same add/mul/sub wrappers the row
// kernel uses, so a host build with -ffp-contract=off is not the only thing
// keeping the operation order honest.
// ---------------------------------------------------------------------------
// _drawTriangle uses a different pixel-center rasterizer when it accepts.
// Batch only the cases in which that original call must decline BEFORE any
// pixel write: fog/dither, or an active mipmapped texture (native.h:118).
// In particular, keep BASE_LEVEL-only, no-fog/no-dither triangles on their
// original path; never substitute integer-half coverage for pixel centers.
static bool triangle_uses_half(int g, bool hasTex, int units, int fogRef, int hints) {
    if (fogRef || (hints & 4)) return true;
    if (!hasTex || units < 1 || units > 4) return false;
    int active = 0;
    if (!m3g_int(g, "ACTIVE_TEXTURE_UNITS", "B", active) || active != units)
        return false;
    ArrayStorage* textures = m3g_array(
        m3g_ref(g, "textures", "[Ljavax/microedition/m3g/Texture2D;"),
        "[Ljavax/microedition/m3g/Texture2D;", size_t(units));
    if (!textures) return false;
    for (int u = 0; u < units; ++u) {
        int level = 0;
        if (!m3g_int(textures->get(size_t(u)).ref, "levelFilter", "I", level))
            return false;
        if (level == 209 || level == 210) return true;
        if (level != 208) return false;
    }
    return false;
}

// Batch 4: exact batched port of m3g_draw_triangle (src/m3g_native.h:100-227) for
// BASE_LEVEL=208 / untextured no-fog no-dither submeshes. Resolves Graphics3D,
// CompositingMode, viewport Transform, and Texture2D[0..units-1] ONCE per submesh
// and pre-validates all triangles before touching rasterData/depthBuffer.
struct BaseTri {
    float x[3], y[3], z[3], iw[3];
    uint32_t co[3];
    float uv[4][6];
    float area;
    // Precomputed once before 3-core SMP dispatch (avoiding 3x redundant
    // ceil/floor/hypot/divisions across parallel bands).
    float inv_area, offset;
    float dx_v[3], dy_v[3], inv_dy_v[3], ax_v[3], ay_v[3];
    int i_minx, i_maxx, i_miny, i_maxy;
    bool tl_v[3];
    bool constZ;
};

struct Base208Plan {
    int32_t* raw_pixels = nullptr;
    int16_t* raw_depths = nullptr;
    int64_t originX = 0, originY = 0, ll = 0, rr = 0, tt = 0, bb = 0;
    int w = 0, mode = 68, alphaFactor = 256, threshInt = 0, defColor = 0, tcount = 0;
    float factor = 0.0f, dunits = 0.0f;
    bool depthEnabled = false, fast_depth_test = false, fast_depth_write = false;
    bool fast_replace = false, colorWrite = true, alphaWrite = true;
    bool hasColors = false, perspective = false, fast_1tex_pot = false;
    M3GNativeTexture tex[4] = {};
    const int32_t* tex_raw[4] = {};
    bool tex_pot[4] = {};
    int tex_wmask[4] = {}, tex_hmask[4] = {}, tex_wshift[4] = {};
    int64_t est_bbox_pixels = 0;
    std::vector<BaseTri> tris;
};

struct MipPotPlan {
    int32_t* raw_pixels = nullptr;
    int16_t* raw_depths = nullptr;
    int cw = 0, cl = 0, cr = 0, oy_vy = 0, defColor = 0;
    int comp = 0, alpha_factor = 256;
    int64_t r_base = 0;
    bool usesDepth = false, has_dw = false, has_colors = false, general_mode = false;
    uint64_t active_halves = 0;
    int64_t est_bbox_pixels = 0;
    uint32_t op_seq = 0;
    m3g_span239::TextureBatch batch;
    std::vector<RasterTri> plans;
};

struct SpritePlan {
    int32_t* raw_dst = nullptr;
    const int32_t* raw_src = nullptr;
    int16_t* raw_dep = nullptr;
    int cw = 0, ox_i = 0, oy_i = 0, vx = 0, vy = 0;
    int pix_l = 0, pix_r = 0, pix_t = 0, pix_b = 0;
    float sy0 = 0.0f, inv_sy = 0.0f, u_start = 0.0f, u_step = 0.0f;
    bool flip_y = false, img_pot = false, depth_test = false, depth_write = false, has_fog = false;
    int isect_x = 0, isect_y = 0, isect_w = 0, isect_h = 0;
    int img_w = 0, img_shift = 0, ndc_z = 0, alpha_factor = 256, alpha_thresh = 0;
    int comp = 0, int_fog = 255, fog_rb = 0, fog_g = 0;
    uint32_t op_seq = 0;
};

#if defined(__GNUC__)
[[gnu::noinline]]
#endif
static void exec_base208_plan(const Base208Plan& P, int band, int num_bands, int band_y0,
                              uint64_t& out_pixels, uint64_t& out_quads) {
    uint64_t band_drawn = 0;
    uint64_t band_quads = 0;
    if (P.ll >= P.rr || P.tt >= P.bb) { out_pixels = 0; out_quads = 0; return; }
    int32_t* const raw_pixels = P.raw_pixels;
    int16_t* const raw_depths = P.raw_depths;
    const int64_t originX = P.originX, originY = P.originY;
    const int64_t ll = P.ll, rr = P.rr, tt = P.tt, bb = P.bb;
    const int w = P.w, mode = P.mode, alphaFactor = P.alphaFactor, threshInt = P.threshInt;
    const int defColor = P.defColor, tcount = P.tcount;
    const float factor = P.factor, dunits = P.dunits;
    const bool depthEnabled = P.depthEnabled, fast_depth_test = P.fast_depth_test;
    const bool fast_depth_write = P.fast_depth_write, fast_replace = P.fast_replace;
    const bool colorWrite = P.colorWrite, alphaWrite = P.alphaWrite;
    const bool hasColors = P.hasColors, perspective = P.perspective, fast_1tex_pot = P.fast_1tex_pot;
    const auto* tex = P.tex;
    const auto* tex_raw = P.tex_raw;
    const auto* tex_pot = P.tex_pot;
    const auto* tex_wmask = P.tex_wmask;
    const auto* tex_hmask = P.tex_hmask;
    const auto* tex_wshift = P.tex_wshift;

    auto sample_fast = [&](int k, float s, float v) -> uint32_t {
        if (tex_pot[k]) {
            if (!tex[k].linear) {
                if (s >= 0.0f && s < 8388608.0f && v >= 0.0f && v < 8388608.0f) {
                    int32_t ix = int32_t(s);
                    int32_t iy = int32_t(v);
                    ix = tex[k].repeatS ? (ix & tex_wmask[k]) : (ix >= tex[k].width ? tex[k].width - 1 : ix);
                    iy = tex[k].repeatT ? (iy & tex_hmask[k]) : (iy >= tex[k].height ? tex[k].height - 1 : iy);
                    return uint32_t(tex_raw[k][(size_t(iy) << tex_wshift[k]) + size_t(ix)]);
                }
            } else if (s >= 0.0f && s < 32768.0f && v >= 0.0f && v < 32768.0f) {
                const int32_t sx_i = int32_t(s * 256.0f) - 128;
                const int32_t sy_i = int32_t(v * 256.0f) - 128;
                const int32_t ix0 = sx_i >> 8, iy0 = sy_i >> 8;
                const uint32_t fx = uint32_t(sx_i & 255), fy = uint32_t(sy_i & 255);
                const uint32_t inv_fx = 256u - fx, inv_fy = 256u - fy;
                const int tw = tex[k].width, th = tex[k].height;
                const int x0 = tex[k].repeatS ? (ix0 & tex_wmask[k]) : (ix0 < 0 ? 0 : (ix0 >= tw ? tw - 1 : ix0));
                const int x1 = tex[k].repeatS ? ((ix0 + 1) & tex_wmask[k]) : (ix0 + 1 < 0 ? 0 : (ix0 + 1 >= tw ? tw - 1 : ix0 + 1));
                const int y0 = tex[k].repeatT ? (iy0 & tex_hmask[k]) : (iy0 < 0 ? 0 : (iy0 >= th ? th - 1 : iy0));
                const int y1 = tex[k].repeatT ? ((iy0 + 1) & tex_hmask[k]) : (iy0 + 1 < 0 ? 0 : (iy0 + 1 >= th ? th - 1 : iy0 + 1));
                const int ws = tex_wshift[k];
                const uint32_t c00 = uint32_t(tex_raw[k][(size_t(y0) << ws) + size_t(x0)]);
                const uint32_t c10 = uint32_t(tex_raw[k][(size_t(y0) << ws) + size_t(x1)]);
                const uint32_t c01 = uint32_t(tex_raw[k][(size_t(y1) << ws) + size_t(x0)]);
                const uint32_t c11 = uint32_t(tex_raw[k][(size_t(y1) << ws) + size_t(x1)]);
                const uint32_t rb_top = (((c00 & 0x00ff00ffu) * inv_fx + (c10 & 0x00ff00ffu) * fx) >> 8) & 0x00ff00ffu;
                const uint32_t ag_top = ((((c00 >> 8) & 0x00ff00ffu) * inv_fx + ((c10 >> 8) & 0x00ff00ffu) * fx) >> 8) & 0x00ff00ffu;
                const uint32_t rb_bot = (((c01 & 0x00ff00ffu) * inv_fx + (c11 & 0x00ff00ffu) * fx) >> 8) & 0x00ff00ffu;
                const uint32_t ag_bot = ((((c01 >> 8) & 0x00ff00ffu) * inv_fx + ((c11 >> 8) & 0x00ff00ffu) * fx) >> 8) & 0x00ff00ffu;
                const uint32_t rb = ((rb_top * inv_fy + rb_bot * fy) >> 8) & 0x00ff00ffu;
                const uint32_t ag = ((ag_top * inv_fy + ag_bot * fy) >> 8) & 0x00ff00ffu;
                return (ag << 8) | rb;
            }
        }
        return m3g_sample(tex[k], s, v);
    };
    auto blend_fast = [&](uint32_t bg, uint32_t tx, const M3GNativeTexture& t) -> uint32_t {
        const bool is_alpha = (t.format == 96);
        const bool is_rgba = (t.format == 98 || t.format == 100);
        if (t.mode == 228) {
            return is_alpha ? ((bg & 0x00ffffffu) | (tx & 0xff000000u)) : tx;
        }
        if (t.mode == 227 && !is_alpha) {
            const uint32_t add_r = is_rgba ? 128u : 0u;
            const uint32_t r = (((bg >> 16) & 255u) * ((tx >> 16) & 255u) + add_r) >> 8;
            const uint32_t g2 = (((bg >> 8) & 255u) * ((tx >> 8) & 255u) + add_r) >> 8;
            const uint32_t b2 = ((bg & 255u) * (tx & 255u) + add_r) >> 8;
            const uint32_t ba = (bg >> 24) & 255u;
            const uint32_t a = is_rgba ? ((ba * ((tx >> 24) & 255u) + ba) >> 8) : ba;
            return (a << 24) | (r << 16) | (g2 << 8) | b2;
        }
        return m3g_texture_blend(bg, tx, t);
    };
    auto clamp255 = [](int v) -> uint32_t {
        return uint32_t(v <= 0 ? 0 : (v >= 255 ? 255 : v));
    };

    for (const BaseTri& bt : P.tris) {
        const float inv_area = bt.inv_area;
        const int i_minx = bt.i_minx, i_maxx = bt.i_maxx;
        const int i_miny = bt.i_miny, i_maxy = bt.i_maxy;
        const float minx = float(i_minx);
        const int span_w = i_maxx - i_minx;
        const float offset = bt.offset;
        float vcf[3][4];
        if (hasColors) {
            for (int i = 0; i < 3; ++i) {
                int vc[4];
                m3g_unpack(bt.co[i], vc);
                vcf[i][0] = float(vc[0]); vcf[i][1] = float(vc[1]);
                vcf[i][2] = float(vc[2]); vcf[i][3] = float(vc[3]);
            }
        }
        const bool* const tl_v = bt.tl_v;
        const float* const dx_v = bt.dx_v;
        const float* const dy_v = bt.dy_v;
        const float* const inv_dy_v = bt.inv_dy_v;
        const float* const ax_v = bt.ax_v;
        const float* const ay_v = bt.ay_v;
        const bool constZ = bt.constZ;
        const float z0 = bt.z[0], z1 = bt.z[1], z2 = bt.z[2];
        const float iw0 = bt.iw[0], iw1 = bt.iw[1], iw2 = bt.iw[2];
        const float u00 = tcount ? bt.uv[0][0] : 0.0f, u01 = tcount ? bt.uv[0][2] : 0.0f, u02 = tcount ? bt.uv[0][4] : 0.0f;
        const float v00 = tcount ? bt.uv[0][1] : 0.0f, v01 = tcount ? bt.uv[0][3] : 0.0f, v02 = tcount ? bt.uv[0][5] : 0.0f;
        const int32_t* __restrict__ const t0_raw = tcount ? tex_raw[0] : nullptr;
        const int t0_w = tcount ? tex[0].width : 0, t0_h = tcount ? tex[0].height : 0;
        const int t0_wm = tcount ? tex_wmask[0] : 0, t0_hm = tcount ? tex_hmask[0] : 0;
        const int t0_ws = tcount ? tex_wshift[0] : 0;
        const bool t0_rs = tcount ? tex[0].repeatS : false, t0_rt = tcount ? tex[0].repeatT : false;

        const float dy0 = dy_v[0], dy1 = dy_v[1], dy2 = dy_v[2];
        const bool tl0 = tl_v[0], tl1 = tl_v[1], tl2 = tl_v[2];

        for (int py = i_miny; py < i_maxy; ++py) {
            if (num_bands > 1 && ((unsigned(py - band_y0) >> 3u) % unsigned(num_bands)) != unsigned(band)) continue;
            const float fy = float(py) + 0.5f;
            float e0 = dx_v[0] * (fy - ay_v[0]) - dy0 * (minx + 0.5f - ax_v[0]);
            float e1 = dx_v[1] * (fy - ay_v[1]) - dy1 * (minx + 0.5f - ax_v[1]);
            float e2 = dx_v[2] * (fy - ay_v[2]) - dy2 * (minx + 0.5f - ax_v[2]);

            bool row_empty = false;
            float t_lo = 0.0f, t_hi = float(span_w - 1);
            const float ev[3] = {e0, e1, e2};
            for (int k = 0; k < 3; ++k) {
                if (dy_v[k] == 0.0f) {
                    if (ev[k] < 0.0f || (ev[k] == 0.0f && !tl_v[k])) { row_empty = true; break; }
                } else {
                    const float t = ev[k] * inv_dy_v[k];
                    if (dy_v[k] < 0.0f) { if (t > t_lo) t_lo = t; }
                    else { if (t < t_hi) t_hi = t; }
                }
            }
            if (row_empty || t_lo > t_hi + 1.0f) continue;
            const int xl = std::max(0, int(std::floor(t_lo)) - 2);
            const int xr = std::min(span_w, int(std::ceil(t_hi)) + 2);
            if (xl >= xr) continue;

            for (int skip = 0; skip < xl; ++skip) {
                e0 -= dy0; e1 -= dy1; e2 -= dy2;
            }

            const size_t rowStart = size_t(originY + py) * size_t(w) + size_t(originX + i_minx);
            int16_t* __restrict__ const row_dep = raw_depths + rowStart;
            int32_t* __restrict__ const row_pix = raw_pixels + rowStart;

            int px_off = xl;
#if defined(__ARM_NEON)
            if (m3g_row240::m3g_half_fused::neon_raster_enabled && px_off + 4 <= xr) {
                const float32x4_t v_zero = vdupq_n_f32(0.0f);
                const float32x4_t v_one = vdupq_n_f32(1.0f);
                const float32x4_t v_flt_max = vdupq_n_f32(3.402823466e38f);
                const float32x4_t v_zmin = vdupq_n_f32(-32768.0f);
                const float32x4_t v_zmax = vdupq_n_f32(32767.0f);
                const float32x4_t v_offset = vdupq_n_f32(offset);
                const float32x4_t v_8m = vdupq_n_f32(8388608.0f);
                const int32x4_t v_32767 = vdupq_n_s32(32767);
                const int32x4_t v_i0 = vdupq_n_s32(0);
                const int32x4_t v_i255 = vdupq_n_s32(255);
                const int const_dep_i = std::isfinite(z0) ? int(std::max(-32768.0f, std::min(32767.0f, z0))) : 32767;
                const int32x4_t v_const_dep = vdupq_n_s32(const_dep_i);
                const uint32x4_t v_def_col = vdupq_n_u32(uint32_t(defColor));
                const int32x4_t v_t0_wm = vdupq_n_s32(t0_wm);
                const int32x4_t v_t0_hm = vdupq_n_s32(t0_hm);
                const int32x4_t v_t0_w1 = vdupq_n_s32(t0_w > 0 ? t0_w - 1 : 0);
                const int32x4_t v_t0_h1 = vdupq_n_s32(t0_h > 0 ? t0_h - 1 : 0);
                const int32x4_t v_t0_ws = vdupq_n_s32(t0_ws);
                uint64_t row_quads = 0;

                for (; px_off + 4 <= xr; px_off += 4) {
                    ++row_quads;
                    const float e0_0 = e0, e0_1 = e0_0 - dy0, e0_2 = e0_1 - dy0, e0_3 = e0_2 - dy0;
                    e0 = e0_3 - dy0;
                    const float e1_0 = e1, e1_1 = e1_0 - dy1, e1_2 = e1_1 - dy1, e1_3 = e1_2 - dy1;
                    e1 = e1_3 - dy1;
                    const float e2_0 = e2, e2_1 = e2_0 - dy2, e2_2 = e2_1 - dy2, e2_3 = e2_2 - dy2;
                    e2 = e2_3 - dy2;

                    const float32x4_t v_ce0 = vcombine_f32(
                        vset_lane_f32(e0_1, vdup_n_f32(e0_0), 1),
                        vset_lane_f32(e0_3, vdup_n_f32(e0_2), 1));
                    const float32x4_t v_ce1 = vcombine_f32(
                        vset_lane_f32(e1_1, vdup_n_f32(e1_0), 1),
                        vset_lane_f32(e1_3, vdup_n_f32(e1_2), 1));
                    const float32x4_t v_ce2 = vcombine_f32(
                        vset_lane_f32(e2_1, vdup_n_f32(e2_0), 1),
                        vset_lane_f32(e2_3, vdup_n_f32(e2_2), 1));

                    const uint32x4_t m0 = tl0 ? vcgeq_f32(v_ce0, v_zero) : vcgtq_f32(v_ce0, v_zero);
                    const uint32x4_t m1 = tl1 ? vcgeq_f32(v_ce1, v_zero) : vcgtq_f32(v_ce1, v_zero);
                    const uint32x4_t m2 = tl2 ? vcgeq_f32(v_ce2, v_zero) : vcgtq_f32(v_ce2, v_zero);
                    uint32x4_t mask = vandq_u32(vandq_u32(m0, m1), m2);
                    const uint32x2_t e_any = vorr_u32(vget_low_u32(mask), vget_high_u32(mask));
                    if (vget_lane_u64(vreinterpret_u64_u32(e_any), 0) == 0) continue;

                    const float32x4_t vw0 = vmulq_n_f32(v_ce0, inv_area);
                    const float32x4_t vw1 = vmulq_n_f32(v_ce1, inv_area);
                    const float32x4_t vw2 = vmulq_n_f32(v_ce2, inv_area);
                    int32x4_t v_depth;
                    if (constZ) {
                        v_depth = v_const_dep;
                    } else {
                        float32x4_t vzz = vaddq_f32(vmulq_n_f32(vw0, z0), vmulq_n_f32(vw1, z1));
                        vzz = vaddq_f32(vzz, vmulq_n_f32(vw2, z2));
                        vzz = vaddq_f32(vzz, v_offset);
                        const uint32x4_t z_fin = vcleq_f32(vabsq_f32(vzz), v_flt_max);
                        const float32x4_t z_cl = vminq_f32(vmaxq_f32(vzz, v_zmin), v_zmax);
                        v_depth = vbslq_s32(z_fin, vcvtq_s32_f32(z_cl), v_32767);
                    }
                    if (fast_depth_test) {
                        const int32x4_t cur_d = vmovl_s16(vld1_s16(row_dep + px_off));
                        mask = vandq_u32(mask, vcgeq_s32(cur_d, v_depth));
                        const uint32x2_t z_any = vorr_u32(vget_low_u32(mask), vget_high_u32(mask));
                        if (vget_lane_u64(vreinterpret_u64_u32(z_any), 0) == 0) continue;
                    }

                    float32x4_t v_recip = v_one;
                    if (perspective) {
                        float32x4_t vq = vaddq_f32(vmulq_n_f32(vw0, iw0), vmulq_n_f32(vw1, iw1));
                        vq = vaddq_f32(vq, vmulq_n_f32(vw2, iw2));
                        const uint32x4_t q_nz = vmvnq_u32(vceqq_f32(vq, v_zero));
                        const uint32x4_t q_fin = vcleq_f32(vabsq_f32(vq), v_flt_max);
                        mask = vandq_u32(mask, vandq_u32(q_nz, q_fin));
                        const uint32x2_t q_any = vorr_u32(vget_low_u32(mask), vget_high_u32(mask));
                        if (vget_lane_u64(vreinterpret_u64_u32(q_any), 0) == 0) continue;
                        if (tcount > 0) {
                            const float32x4_t vq_safe = vbslq_f32(mask, vq, v_one);
                            float32x4_t r = vrecpeq_f32(vq_safe);
                            r = vmulq_f32(r, vrecpsq_f32(vq_safe, r));
                            r = vmulq_f32(r, vrecpsq_f32(vq_safe, r));
                            v_recip = r;
                        }
                    }

                    uint32x4_t v_fg;
                    if (hasColors) {
                        auto ch_u32 = [&](int c) -> uint32x4_t {
                            float32x4_t vc = vaddq_f32(vmulq_n_f32(vw0, vcf[0][c]), vmulq_n_f32(vw1, vcf[1][c]));
                            vc = vaddq_f32(vc, vmulq_n_f32(vw2, vcf[2][c]));
                            const float32x4_t vc_safe = vbslq_f32(mask, vc, v_zero);
                            const int32x4_t ic = vminq_s32(vmaxq_s32(vcvtq_s32_f32(vc_safe), v_i0), v_i255);
                            return vreinterpretq_u32_s32(ic);
                        };
                        v_fg = vorrq_u32(
                            vorrq_u32(vshlq_n_u32(ch_u32(0), 24), vshlq_n_u32(ch_u32(1), 16)),
                            vorrq_u32(vshlq_n_u32(ch_u32(2), 8), ch_u32(3)));
                    } else {
                        v_fg = v_def_col;
                    }

                    const uint32_t m0_l = vgetq_lane_u32(mask, 0);
                    const uint32_t m1_l = vgetq_lane_u32(mask, 1);
                    const uint32_t m2_l = vgetq_lane_u32(mask, 2);
                    const uint32_t m3_l = vgetq_lane_u32(mask, 3);
                    const uint32_t m_arr[4] = {m0_l, m1_l, m2_l, m3_l};

                    if (fast_1tex_pot) {
                        float32x4_t vs = vaddq_f32(vmulq_n_f32(vw0, u00), vmulq_n_f32(vw1, u01));
                        vs = vmulq_f32(vaddq_f32(vs, vmulq_n_f32(vw2, u02)), v_recip);
                        float32x4_t vt = vaddq_f32(vmulq_n_f32(vw0, v00), vmulq_n_f32(vw1, v01));
                        vt = vmulq_f32(vaddq_f32(vt, vmulq_n_f32(vw2, v02)), v_recip);
                        const uint32x4_t in_rng = vandq_u32(
                            vandq_u32(vcgeq_f32(vs, v_zero), vcltq_f32(vs, v_8m)),
                            vandq_u32(vcgeq_f32(vt, v_zero), vcltq_f32(vt, v_8m)));
                        const uint32x4_t bad = vbicq_u32(mask, in_rng);
                        const uint32x2_t bad2 = vorr_u32(vget_low_u32(bad), vget_high_u32(bad));
                        uint32_t tx0 = 0, tx1 = 0, tx2 = 0, tx3 = 0;
                        if (vget_lane_u64(vreinterpret_u64_u32(bad2), 0) == 0) {
                            const float32x4_t vs_safe = vbslq_f32(mask, vs, v_zero);
                            const float32x4_t vt_safe = vbslq_f32(mask, vt, v_zero);
                            int32x4_t vix = vcvtq_s32_f32(vs_safe);
                            int32x4_t viy = vcvtq_s32_f32(vt_safe);
                            vix = t0_rs ? vandq_s32(vix, v_t0_wm) : vminq_s32(vix, v_t0_w1);
                            viy = t0_rt ? vandq_s32(viy, v_t0_hm) : vminq_s32(viy, v_t0_h1);
                            const int32x4_t v_toff = vaddq_s32(vshlq_s32(viy, v_t0_ws), vix);
                            tx0 = uint32_t(t0_raw[size_t(vgetq_lane_s32(v_toff, 0))]);
                            tx1 = uint32_t(t0_raw[size_t(vgetq_lane_s32(v_toff, 1))]);
                            tx2 = uint32_t(t0_raw[size_t(vgetq_lane_s32(v_toff, 2))]);
                            tx3 = uint32_t(t0_raw[size_t(vgetq_lane_s32(v_toff, 3))]);
                        } else {
                            if (m0_l) tx0 = sample_fast(0, vgetq_lane_f32(vs, 0), vgetq_lane_f32(vt, 0));
                            if (m1_l) tx1 = sample_fast(0, vgetq_lane_f32(vs, 1), vgetq_lane_f32(vt, 1));
                            if (m2_l) tx2 = sample_fast(0, vgetq_lane_f32(vs, 2), vgetq_lane_f32(vt, 2));
                            if (m3_l) tx3 = sample_fast(0, vgetq_lane_f32(vs, 3), vgetq_lane_f32(vt, 3));
                        }
                        const uint32x4_t v_tx = vcombine_u32(
                            vset_lane_u32(tx1, vdup_n_u32(tx0), 1),
                            vset_lane_u32(tx3, vdup_n_u32(tx2), 1));
                        if (tex[0].mode == 228 && tex[0].format != 96) {
                            v_fg = v_tx;
                        } else if (tex[0].mode == 227 && tex[0].format != 96) {
                            const uint8x16_t b8 = vreinterpretq_u8_u32(v_fg);
                            const uint8x16_t t8 = vreinterpretq_u8_u32(v_tx);
                            uint16x8_t lo = vmull_u8(vget_low_u8(b8), vget_low_u8(t8));
                            uint16x8_t hi = vmull_u8(vget_high_u8(b8), vget_high_u8(t8));
                            if (tex[0].format == 98 || tex[0].format == 100) {
                                const uint8x8_t rgb128 = vreinterpret_u8_u32(vdup_n_u32(0x00808080u));
                                const uint8x8_t a_mask = vreinterpret_u8_u32(vdup_n_u32(0xff000000u));
                                lo = vaddw_u8(lo, vorr_u8(rgb128, vand_u8(vget_low_u8(b8), a_mask)));
                                hi = vaddw_u8(hi, vorr_u8(rgb128, vand_u8(vget_high_u8(b8), a_mask)));
                                v_fg = vreinterpretq_u32_u8(vcombine_u8(vshrn_n_u16(lo, 8), vshrn_n_u16(hi, 8)));
                            } else {
                                const uint32x4_t keep_a = vandq_u32(v_fg, vdupq_n_u32(0xff000000u));
                                const uint32x4_t mod_rgb = vandq_u32(
                                    vreinterpretq_u32_u8(vcombine_u8(vshrn_n_u16(lo, 8), vshrn_n_u16(hi, 8))),
                                    vdupq_n_u32(0x00ffffffu));
                                v_fg = vorrq_u32(keep_a, mod_rgb);
                            }
                        } else {
                            const uint32_t tx_arr[4] = {tx0, tx1, tx2, tx3};
                            uint32_t fg_a[4];
                            vst1q_u32(fg_a, v_fg);
                            for (int ln = 0; ln < 4; ++ln) {
                                if (m_arr[ln]) fg_a[ln] = blend_fast(fg_a[ln], tx_arr[ln], tex[0]);
                            }
                            v_fg = vld1q_u32(fg_a);
                        }
                    } else if (tcount > 0) {
                        float w0_a[4], w1_a[4], w2_a[4], r_a[4];
                        uint32_t fg_a[4];
                        vst1q_f32(w0_a, vw0); vst1q_f32(w1_a, vw1);
                        vst1q_f32(w2_a, vw2); vst1q_f32(r_a, v_recip);
                        vst1q_u32(fg_a, v_fg);
                        for (int ln = 0; ln < 4; ++ln) {
                            if (!m_arr[ln]) continue;
                            uint32_t fg_l = fg_a[ln];
                            for (int tu = 0; tu < tcount; ++tu) {
                                const float s = (w0_a[ln] * bt.uv[tu][0] + w1_a[ln] * bt.uv[tu][2] + w2_a[ln] * bt.uv[tu][4]) * r_a[ln];
                                const float tv = (w0_a[ln] * bt.uv[tu][1] + w1_a[ln] * bt.uv[tu][3] + w2_a[ln] * bt.uv[tu][5]) * r_a[ln];
                                fg_l = blend_fast(fg_l, sample_fast(tu, s, tv), tex[tu]);
                            }
                            fg_a[ln] = fg_l;
                        }
                        v_fg = vld1q_u32(fg_a);
                    }

                    if (threshInt <= 0 && fast_replace) {
                        if ((m0_l & m1_l & m2_l & m3_l) != 0u) {
                            if (fast_depth_write) vst1_s16(row_dep + px_off, vmovn_s32(v_depth));
                            vst1q_s32(row_pix + px_off, vreinterpretq_s32_u32(v_fg));
                            band_drawn += 4u;
                        } else {
                            if (fast_depth_write) {
                                const int16x4_t cur_d16 = vld1_s16(row_dep + px_off);
                                vst1_s16(row_dep + px_off, vbsl_s16(vmovn_u32(mask), vmovn_s32(v_depth), cur_d16));
                            }
                            const int32x4_t bg_pix = vld1q_s32(row_pix + px_off);
                            vst1q_s32(row_pix + px_off, vbslq_s32(mask, vreinterpretq_s32_u32(v_fg), bg_pix));
                            band_drawn += uint64_t((m0_l & 1u) + (m1_l & 1u) + (m2_l & 1u) + (m3_l & 1u));
                        }
                    } else if (mode == 64 && colorWrite && alphaWrite) {
                        // Wave 3: 4-pixel NEON ALPHA compositing, bit-exact with m3g_composite.
                        const uint32x4_t fg_a = vshrq_n_u32(v_fg, 24);
                        const uint32x4_t v_alpha = (alphaFactor == 256)
                            ? fg_a
                            : vshrq_n_u32(vmulq_n_u32(fg_a, uint32_t(alphaFactor)), 8);
                        const uint32x4_t a_pass = vcgeq_s32(vreinterpretq_s32_u32(v_alpha), vdupq_n_s32(threshInt));
                        const uint32x4_t eff_mask = vandq_u32(mask, a_pass);
                        const uint32x2_t eff_any = vorr_u32(vget_low_u32(eff_mask), vget_high_u32(eff_mask));
                        if (vget_lane_u64(vreinterpret_u64_u32(eff_any), 0) != 0u) {
                            if (fast_depth_write) {
                                const int16x4_t cur_d16 = vld1_s16(row_dep + px_off);
                                vst1_s16(row_dep + px_off, vbsl_s16(vmovn_u32(eff_mask), vmovn_s32(v_depth), cur_d16));
                            }
                            const uint32x4_t bg_u32 = vreinterpretq_u32_s32(vld1q_s32(row_pix + px_off));
                            const uint32x4_t v_255 = vdupq_n_u32(255u);
                            const uint32x4_t v_a_cl = vminq_u32(v_alpha, v_255);
                            const uint32x4_t v_inv = vsubq_u32(v_255, v_a_cl);
                            const uint32x4_t is_zero = vceqq_u32(v_alpha, vdupq_n_u32(0u));
                            const uint32x4_t is_full = vcgeq_u32(v_alpha, v_255);
                            const uint32x4_t m255 = v_255;
                            const uint32x4_t o_b = vshrq_n_u32(vaddq_u32(vmulq_u32(vandq_u32(v_fg, m255), v_a_cl),
                                                                         vmulq_u32(vandq_u32(bg_u32, m255), v_inv)), 8);
                            const uint32x4_t o_g = vshrq_n_u32(vaddq_u32(vmulq_u32(vandq_u32(vshrq_n_u32(v_fg, 8), m255), v_a_cl),
                                                                         vmulq_u32(vandq_u32(vshrq_n_u32(bg_u32, 8), m255), v_inv)), 8);
                            const uint32x4_t o_r = vshrq_n_u32(vaddq_u32(vmulq_u32(vandq_u32(vshrq_n_u32(v_fg, 16), m255), v_a_cl),
                                                                         vmulq_u32(vandq_u32(vshrq_n_u32(bg_u32, 16), m255), v_inv)), 8);
                            const uint32x4_t o_a = vminq_u32(vaddq_u32(v_a_cl, vshrq_n_u32(vmulq_u32(vshrq_n_u32(bg_u32, 24), v_inv), 8)), v_255);
                            uint32x4_t blended = vorrq_u32(vorrq_u32(vshlq_n_u32(o_a, 24), vshlq_n_u32(o_r, 16)),
                                                           vorrq_u32(vshlq_n_u32(o_g, 8), o_b));
                            blended = vbslq_u32(is_full, v_fg, blended);
                            blended = vbslq_u32(is_zero, bg_u32, blended);
                            vst1q_s32(row_pix + px_off, vreinterpretq_s32_u32(vbslq_u32(eff_mask, blended, bg_u32)));
                            band_drawn += uint64_t((vgetq_lane_u32(eff_mask, 0) & 1u) + (vgetq_lane_u32(eff_mask, 1) & 1u) +
                                                   (vgetq_lane_u32(eff_mask, 2) & 1u) + (vgetq_lane_u32(eff_mask, 3) & 1u));
                        }
                    } else {
                        uint32_t fg_a[4];
                        int32_t dep_a[4];
                        vst1q_u32(fg_a, v_fg);
                        vst1q_s32(dep_a, v_depth);
                        for (int ln = 0; ln < 4; ++ln) {
                            if (!m_arr[ln]) continue;
                            const uint32_t fg = fg_a[ln];
                            const int alpha = int(((fg >> 24) * uint32_t(alphaFactor)) >> 8);
                            if (alpha < threshInt) continue;
                            const int idx_p = px_off + ln;
                            if (fast_depth_write) row_dep[idx_p] = int16_t(dep_a[ln]);
                            if (fast_replace) {
                                row_pix[idx_p] = int32_t(fg);
                                ++band_drawn;
                            } else if (colorWrite || alphaWrite) {
                                const uint32_t bg = uint32_t(row_pix[idx_p]);
                                uint32_t out = m3g_composite(bg, fg, alpha, mode);
                                (!colorWrite) ? (out = (out & 0xff000000u) | (bg & 0x00ffffffu)) : 0u;
                                (!alphaWrite) ? (out = (out & 0x00ffffffu) | (bg & 0xff000000u)) : 0u;
                                row_pix[idx_p] = int32_t(out);
                                ++band_drawn;
                            }
                        }
                    }
                }
                band_quads += row_quads;
            }
#endif
            for (; px_off < xr; ++px_off) {
                const float ce0 = e0, ce1 = e1, ce2 = e2;
                e0 -= dy0; e1 -= dy1; e2 -= dy2;
                if ((ce0 < 0.0f || (ce0 == 0.0f && !tl0)) ||
                    (ce1 < 0.0f || (ce1 == 0.0f && !tl1)) ||
                    (ce2 < 0.0f || (ce2 == 0.0f && !tl2)))
                    continue;

                const float w0 = ce0 * inv_area;
                const float w1 = ce1 * inv_area;
                const float w2 = ce2 * inv_area;
                const float zz = constZ ? z0 : (w0 * z0 + w1 * z1 + w2 * z2 + offset);
                const int depth = std::isfinite(zz) ? int(std::max(-32768.0f, std::min(32767.0f, zz))) : 32767;
                if (fast_depth_test && int(row_dep[px_off]) < depth) continue;

                float recip = 1.0f;
                if (perspective) {
                    const float q = w0 * iw0 + w1 * iw1 + w2 * iw2;
                    if (q == 0.0f || !std::isfinite(q)) continue;
                    if (tcount > 0) recip = 1.0f / q;
                }

                uint32_t fg;
                if (hasColors) {
                    const int ca = int(w0 * vcf[0][0] + w1 * vcf[1][0] + w2 * vcf[2][0]);
                    const int cr2 = int(w0 * vcf[0][1] + w1 * vcf[1][1] + w2 * vcf[2][1]);
                    const int cg = int(w0 * vcf[0][2] + w1 * vcf[1][2] + w2 * vcf[2][2]);
                    const int cb = int(w0 * vcf[0][3] + w1 * vcf[1][3] + w2 * vcf[2][3]);
                    fg = (clamp255(ca) << 24) | (clamp255(cr2) << 16) | (clamp255(cg) << 8) | clamp255(cb);
                } else {
                    fg = uint32_t(defColor);
                }

                if (fast_1tex_pot) {
                    const float s = (w0 * u00 + w1 * u01 + w2 * u02) * recip;
                    const float tv = (w0 * v00 + w1 * v01 + w2 * v02) * recip;
                    uint32_t tx;
                    if (s >= 0.0f && s < 8388608.0f && tv >= 0.0f && tv < 8388608.0f) {
                        int32_t ix = int32_t(s);
                        int32_t iy = int32_t(tv);
                        ix = t0_rs ? (ix & t0_wm) : (ix >= t0_w ? t0_w - 1 : ix);
                        iy = t0_rt ? (iy & t0_hm) : (iy >= t0_h ? t0_h - 1 : iy);
                        tx = uint32_t(t0_raw[(size_t(iy) << t0_ws) + size_t(ix)]);
                    } else {
                        tx = m3g_sample(tex[0], s, tv);
                    }
                    fg = blend_fast(fg, tx, tex[0]);
                } else {
                    for (int tu = 0; tu < tcount; ++tu) {
                        const float s = (w0 * bt.uv[tu][0] + w1 * bt.uv[tu][2] + w2 * bt.uv[tu][4]) * recip;
                        const float tv = (w0 * bt.uv[tu][1] + w1 * bt.uv[tu][3] + w2 * bt.uv[tu][5]) * recip;
                        fg = blend_fast(fg, sample_fast(tu, s, tv), tex[tu]);
                    }
                }

                const int alpha = int(((fg >> 24) * uint32_t(alphaFactor)) >> 8);
                if (alpha < threshInt) continue;
                if (fast_depth_write) row_dep[px_off] = int16_t(depth);
                if (fast_replace) {
                    row_pix[px_off] = int32_t(fg);
                    ++band_drawn;
                } else if (colorWrite || alphaWrite) {
                    const uint32_t bg = uint32_t(row_pix[px_off]);
                    uint32_t out = m3g_composite(bg, fg, alpha, mode);
                    if (!colorWrite) out = (out & 0xff000000u) | (bg & 0x00ffffffu);
                    if (!alphaWrite) out = (out & 0x00ffffffu) | (bg & 0xff000000u);
                    row_pix[px_off] = int32_t(out);
                    ++band_drawn;
                }
            }
        }
    }
    out_pixels = band_drawn;
    out_quads = band_quads;
}

#if defined(__GNUC__)
[[gnu::noinline]]
#endif
static void exec_mippot_plan(const MipPotPlan& P, int band, int num_bands, int band_y0,
                             m3g_row240::m3g_half_fused::BandStats& bs) {
    uint32_t dummy_p = 0;
    uint64_t d_dr = 0, d_tsn = 0, d_msn = 0, d_cwn = 0, d_dwn = 0;
    m3g_p1b::Stats dummy_state{};
    m3g_p1b::Invocation dummy_probe(dummy_state, m3g_p1b::Kind::Half, false, nullptr);
    const uint64_t op_hi = uint64_t(P.op_seq) << 40;
    for (size_t pi = 0; pi < P.plans.size(); ++pi) {
        const RasterTri& p = P.plans[pi];
        auto u0 = P.batch.units[0];
        u0.ds = p.ss[0]; u0.dt = p.ts[0];
        u0.sx = p.sx[0]; u0.tx = p.tx[0];
        u0.sy = p.sy[0]; u0.ty = p.ty[0];
        const float step_x[4] = {p.aX, p.rX, p.gX, p.bX};
        const float step_y[4] = {p.aY, p.rY, p.gY, p.bY};
        for (int h = 0; h < 2; ++h) {
            const RasterHalf& hp = p.h[h];
            if (!hp.on) continue;
            m3g_row240::HalfIn hin;
            hin.y_start = hp.ys; hin.y_end = hp.ye;
            hin.def_color = P.defColor;
            hin.flags = (P.has_colors ? 1 : 0) | 2 | (P.has_dw ? 4 : 0) | 8;
            hin.alpha_threshold = 0;
            hin.uses_depth = P.usesDepth ? 1 : 0;
            hin.perspective = 1;
            hin.has_colors = P.has_colors ? 1 : 0;
            hin.has_texture = 1;
            hin.z_step = p.z_step; hin.pw_step = p.pw_step;
            hin.depth_offset = p.depth_offset;
            hin.dxl_dy = hp.dxl; hin.dxr_dy = hp.dxr;
            hin.dzl_dy = hp.dzl; hin.dpwl_dy = hp.dpwl;
            hin.xl = hp.xl; hin.xr = hp.xr; hin.zl = hp.zl; hin.pwl = hp.pwl;
            const uint64_t seq_base = op_hi | (uint64_t(pi) << 20) | (uint64_t(h) << 16);
            if (!P.general_mode) {
                (void)m3g_row240::m3g_half_fused::run_half_mip_pot_fast(
                    hin, P.cw, P.cl, P.cr, P.r_base, P.raw_pixels, P.raw_depths, P.has_dw,
                    hp.sl[0], hp.tl[0], hp.ds[0], hp.dt[0], p.ss[0], p.ts[0],
                    u0, p.dwdx, p.dwdy, dummy_p, d_dr, d_tsn, d_msn, d_cwn, d_dwn,
                    bs.px, bs.max_count, dummy_probe, band, num_bands, band_y0, seq_base, &bs);
            } else {
                (void)m3g_row240::m3g_half_fused::run_half_mip_pot_general(
                    hin, P.cw, P.cl, P.cr, P.r_base, P.raw_pixels, P.raw_depths, P.has_dw,
                    P.has_colors, P.comp, P.alpha_factor, p.ax, p.ay, p.anchor_color, step_x, step_y,
                    hp.sl[0], hp.tl[0], hp.ds[0], hp.dt[0], p.ss[0], p.ts[0],
                    u0, p.dwdx, p.dwdy, dummy_p, d_dr, d_tsn, d_msn, d_cwn, d_dwn,
                    bs.px, bs.max_count, dummy_probe, band, num_bands, band_y0, seq_base, &bs);
            }
        }
    }
}

#if defined(__GNUC__)
[[gnu::noinline]]
#endif
static void exec_sprite_plan(const SpritePlan& S, int band, int num_bands,
                             uint64_t& out_dr, uint64_t& out_ar, uint64_t& out_ts,
                             uint64_t& out_cw, uint64_t& best_seq, uint32_t& best_px) {
    const int count = S.pix_r - S.pix_l;
    if (count <= 0 || S.pix_t >= S.pix_b) return;
    int32_t* __restrict__ const raw_dst = S.raw_dst;
    const int32_t* __restrict__ const raw_src = S.raw_src;
    int16_t* __restrict__ const raw_dep = S.raw_dep;
    const int64_t base_offset = int64_t(S.ox_i) + S.vx + S.pix_l;
    const int oy_vy = S.oy_i + S.vy;
    const int isect_x = S.isect_x, isect_xe = S.isect_x + S.isect_w - 1;
    const int isect_y = S.isect_y, isect_ye = S.isect_y + S.isect_h - 1;
    const int ndc_z = S.ndc_z, alpha_factor = S.alpha_factor, alpha_thresh = S.alpha_thresh;
    const float u_start = S.u_start, u_step = S.u_step;
    const bool depth_test = S.depth_test, depth_write = S.depth_write;
    const uint64_t op_hi = uint64_t(S.op_seq) << 40;

    uint64_t dr = 0, ar = 0, ts = 0, cw_cnt = 0;
    for (int y = S.pix_t; y < S.pix_b; ++y) {
        if (num_bands > 1 && ((unsigned(oy_vy + y) >> 3u) % unsigned(num_bands)) != unsigned(band)) continue;
        const float v = (float(y) + 0.5f - S.sy0) * S.inv_sy;
        int ty = isect_y + m3g_row240::java_f2i((S.flip_y ? 1.0f - v : v) * float(S.isect_h));
        if (ty < isect_y) ty = isect_y;
        else if (ty > isect_ye) ty = isect_ye;
        const size_t tex_row = S.img_pot ? (size_t(ty) << unsigned(S.img_shift)) : (size_t(ty) * size_t(S.img_w));
        const int32_t* __restrict__ const src_row = raw_src + tex_row;
        const size_t dst_row = size_t(int64_t(oy_vy + y) * S.cw + base_offset);
        int32_t* __restrict__ const dst_p = raw_dst + dst_row;
        int16_t* __restrict__ const dep_p = raw_dep ? (raw_dep + dst_row) : nullptr;
        float u = u_start;
        bool row_sampled = false;
        uint32_t pixel = 0;

        if (!S.has_fog && (S.comp == 0 || S.comp == 1)) {
            const bool is_replace = (S.comp == 0);
            const bool af_full = (alpha_factor == 256);
            for (int i = 0; i < count; ++i, u += u_step) {
                if (depth_test && int(dep_p[i]) < ndc_z) { ++dr; continue; }
                int tx = isect_x + int32_t(u);
                if (tx < isect_x) tx = isect_x;
                else if (tx > isect_xe) tx = isect_xe;
                pixel = uint32_t(src_row[tx]);
                row_sampled = true;
                ++ts;
                const int a = af_full ? int(pixel >> 24) : int(((pixel >> 24) * uint32_t(alpha_factor)) >> 8);
                if (a < alpha_thresh || a == 0) { ++ar; continue; }
                if (is_replace || a >= 255) {
                    dst_p[i] = int32_t(pixel);
                } else {
                    const uint32_t bg = uint32_t(dst_p[i]);
                    const uint32_t inv = uint32_t(255 - a);
                    constexpr uint32_t m = 0x00ff00ffu;
                    const uint32_t rb = (((pixel & m) * uint32_t(a) + (bg & m) * inv) >> 8) & m;
                    const uint32_t g = ((((pixel >> 8) & 255u) * uint32_t(a) + ((bg >> 8) & 255u) * inv) >> 8) & 255u;
                    const uint32_t oa = uint32_t(a) + (((bg >> 24) * inv) >> 8);
                    dst_p[i] = int32_t((oa << 24) | (g << 8) | rb);
                }
                if (depth_write) dep_p[i] = int16_t(ndc_z);
                ++cw_cnt;
            }
        } else {
            for (int i = 0; i < count; ++i, u += u_step) {
                if (depth_test && int(dep_p[i]) < ndc_z) { ++dr; continue; }
                int tx = isect_x + int32_t(u);
                if (tx < isect_x) tx = isect_x;
                else if (tx > isect_xe) tx = isect_xe;
                pixel = uint32_t(src_row[tx]);
                row_sampled = true;
                ++ts;
                const int a = int(((pixel >> 24) * uint32_t(alpha_factor)) >> 8);
                if (a < alpha_thresh || a == 0) { ++ar; continue; }
                if (S.has_fog) {
                    const uint32_t rb = pixel & 0x00ff00ffu, gr = (pixel >> 8) & 255u;
                    const uint32_t out_rb = (uint32_t(S.fog_rb) + uint32_t(m3g_texture238::sar((rb - uint32_t(S.fog_rb)) * uint32_t(S.int_fog), 8))) & 0x00ff00ffu;
                    const uint32_t out_g = uint32_t(S.fog_g) + uint32_t(m3g_texture238::sar((gr - uint32_t(S.fog_g)) * uint32_t(S.int_fog), 8));
                    pixel = (pixel & 0xff000000u) | out_rb | (out_g << 8);
                }
                const uint32_t bg = S.comp == 0 ? 0u : uint32_t(dst_p[i]);
                dst_p[i] = int32_t(m3g_span239::composite(bg, pixel, a, S.comp));
                if (depth_write) dep_p[i] = int16_t(ndc_z);
                ++cw_cnt;
            }
        }
        if (row_sampled) {
            const uint64_t seq = op_hi | uint64_t(uint32_t(y));
            if (seq > best_seq) { best_seq = seq; best_px = pixel; }
        }
    }
    out_dr += dr; out_ar += ar; out_ts += ts; out_cw += cw_cnt;
}

struct QueueBatch {
    enum OpKind : uint8_t { KBase208 = 1, KMipPot = 2, KSprite = 3 };
    struct Entry { OpKind kind; uint32_t idx; };

    bool recording = false;
    Value* paint_stat = nullptr;
    uint32_t next_seq = 1;
    int64_t total_est_pixels = 0;
    uint64_t spr_samples = 0, spr_depth_rejects = 0, spr_alpha_rejects = 0, spr_color_writes = 0, spr_depth_writes = 0;
    std::vector<Entry> entries;
    std::vector<Base208Plan> b208_ops;
    std::vector<MipPotPlan> mip_ops;
    std::vector<SpritePlan> spr_ops;

    void begin(Value* ps) {
        recording = true;
        paint_stat = ps;
        next_seq = 1;
        total_est_pixels = 0;
        spr_samples = spr_depth_rejects = spr_alpha_rejects = spr_color_writes = spr_depth_writes = 0;
        entries.clear();
        b208_ops.clear();
        mip_ops.clear();
        spr_ops.clear();
    }

    bool can_record() const {
        return recording;
    }

    void push_base208(Base208Plan&& p) {
        ++next_seq;
        total_est_pixels += p.est_bbox_pixels;
        entries.push_back({KBase208, uint32_t(b208_ops.size())});
        b208_ops.push_back(std::move(p));
    }

    void push_mippot(MipPotPlan&& p) {
        p.op_seq = next_seq++;
        total_est_pixels += p.est_bbox_pixels;
        entries.push_back({KMipPot, uint32_t(mip_ops.size())});
        mip_ops.push_back(std::move(p));
    }

    void push_sprite(SpritePlan&& s) {
        s.op_seq = next_seq++;
        total_est_pixels += int64_t(s.pix_r - s.pix_l) * int64_t(s.pix_b - s.pix_t);
        entries.push_back({KSprite, uint32_t(spr_ops.size())});
        spr_ops.push_back(std::move(s));
    }

    void flush() {
        if (entries.empty()) return;
        struct BandAcc {
            uint64_t b208_px = 0, b208_qd = 0;
            m3g_row240::m3g_half_fused::BandStats mip{};
            uint64_t mip_dwn = 0;
            uint64_t spr_dr = 0, spr_ar = 0, spr_ts = 0, spr_cw = 0, spr_dw = 0;
        } acc[3]{};

        auto run_band = [&](int band, int num_bands) {
            auto& A = acc[band];
            for (const Entry& e : entries) {
                if (e.kind == KBase208) {
                    const Base208Plan& bp = b208_ops[e.idx];
                    uint64_t px = 0, qd = 0;
                    exec_base208_plan(bp, band, num_bands, -int(bp.originY), px, qd);
                    A.b208_px += px;
                    A.b208_qd += qd;
                } else if (e.kind == KMipPot) {
                    const MipPotPlan& mp = mip_ops[e.idx];
                    const uint64_t cwn_before = A.mip.cwn;
                    exec_mippot_plan(mp, band, num_bands, -mp.oy_vy, A.mip);
                    if (mp.has_dw) A.mip_dwn += (A.mip.cwn - cwn_before);
                } else {
                    const SpritePlan& sp = spr_ops[e.idx];
                    const uint64_t cw_before = A.spr_cw;
                    exec_sprite_plan(sp, band, num_bands, A.spr_dr, A.spr_ar, A.spr_ts, A.spr_cw,
                                     A.mip.last_write_seq, A.mip.last_p);
                    if (sp.depth_write) A.spr_dw += (A.spr_cw - cw_before);
                }
            }
        };

        bool ran_parallel = false;
#if defined(J2ME_P7_WORKER_H)
        if (parallel_raster_enabled && queue_parallel_enabled && p7::pool().enabled() &&
            !r4::state.active && !m3g_row240::stats.p1b.enabled && !diag_probe::enabled() &&
            (entries.size() >= 2u || total_est_pixels >= 1024)) {
            p7::pool().parallel_3way([&](int band) { run_band(band, 3); });
            ran_parallel = true;
            ++queue_parallel_flushes;
        } else
#endif
        {
            run_band(0, 1);
        }

        const int bands_used = ran_parallel ? 3 : 1;
        uint64_t tot_b208_px = 0, tot_b208_qd = 0;
        uint64_t tot_mip_px = 0, tot_mip_cwn = 0, tot_mip_dwn = 0, tot_mip_dr = 0;
        uint64_t tot_spr_dr = 0, tot_spr_ar = 0, tot_spr_ts = 0, tot_spr_cw = 0, tot_spr_dw = 0;
        uint64_t best_seq = 0;
        uint32_t best_p = paint_stat ? uint32_t(paint_stat->i) : 0u;
        auto& rstats = m3g_row240::stats;
        for (int b = 0; b < bands_used; ++b) {
            const auto& A = acc[b];
            tot_b208_px += A.b208_px;
            tot_b208_qd += A.b208_qd;
            tot_mip_px += A.mip.px;
            tot_mip_cwn += A.mip.cwn;
            tot_mip_dwn += A.mip_dwn;
            tot_mip_dr += A.mip.dr;
            if (A.mip.max_count > rstats.max_pixels) rstats.max_pixels = A.mip.max_count;
            m3g_row240::m3g_half_fused::chunk_groups += A.mip.groups;
            m3g_row240::m3g_half_fused::chunk_visits += A.mip.visits;
            m3g_row240::m3g_half_fused::chunk_fast_groups += A.mip.fast_groups;
            m3g_row240::m3g_half_fused::chunk_fast_visits += A.mip.fast_visits;
            m3g_row240::m3g_half_fused::chunk_fast_zrejects += A.mip.fast_zrej;
            m3g_row240::m3g_half_fused::neon_chunks += A.mip.neon_c;
            if (A.mip.last_write_seq > best_seq) { best_seq = A.mip.last_write_seq; best_p = A.mip.last_p; }
            tot_spr_dr += A.spr_dr;
            tot_spr_ar += A.spr_ar;
            tot_spr_ts += A.spr_ts;
            tot_spr_cw += A.spr_cw;
            tot_spr_dw += A.spr_dw;
        }
        if (paint_stat && best_seq > 0) *paint_stat = Value::of_i(int_bits(best_p));

        if (!b208_ops.empty()) {
            VMS_RS(g_m3g_native_pixels) += tot_b208_px;
            base208_neon_quads += tot_b208_qd;
            if (ran_parallel) parallel_base208_draws += b208_ops.size();
        }
        if (!mip_ops.empty()) {
            uint64_t halves_sum = 0;
            for (const auto& mp : mip_ops) halves_sum += mp.active_halves;
            rstats.attempts += halves_sum;
            rstats.calls += halves_sum;
            rstats.pixels += tot_mip_px;
            rstats.texture_samples += tot_mip_cwn;
            rstats.mip_samples += tot_mip_cwn;
            rstats.depth_rejects += tot_mip_dr;
            rstats.color_writes += tot_mip_cwn;
            rstats.depth_writes += tot_mip_dwn;
            m3g_row240::m3g_half_fused::span_slots += tot_mip_px;
            m3g_row240::m3g_half_fused::commit_slots += tot_mip_px;
            m3g_row240::m3g_half_fused::halves += halves_sum;
            m3g_row240::m3g_half_fused::direct_halves += halves_sum;
            VMS_RS(g_m3g_native_pixels) += tot_mip_cwn;
            if (ran_parallel) parallel_mip_draws += mip_ops.size();
        }
        if (!spr_ops.empty()) {
            spr_samples += tot_spr_ts;
            spr_depth_rejects += tot_spr_dr;
            spr_alpha_rejects += tot_spr_ar;
            spr_color_writes += tot_spr_cw;
            spr_depth_writes += tot_spr_dw;
            if (ran_parallel) parallel_sprite_draws += spr_ops.size();
        }

        entries.clear();
        b208_ops.clear();
        mip_ops.clear();
        spr_ops.clear();
        total_est_pixels = 0;
        next_seq = 1;
    }

    void end() {
        flush();
        recording = false;
        paint_stat = nullptr;
    }
};
inline QueueBatch g_queue_batch;

static bool raster_base_level208(int g, int appearance, ArrayStorage* pool, int count,
                                 bool hasTex, bool perspective, int units, int defColor,
                                 const EmittedTri* directTris = nullptr, bool directHasColors = false) {
    if (!base208_enabled || count <= 0 || (!pool && !directTris)) return false;
    int hints = 0, w = 0, h = 0, ox = 0, oy = 0, vx = 0, vy = 0, l = 0, t = 0, r = 0, b = 0;
    int depthEnabled = 0, alphaFactor = 0;
    if (!m3g_int(g, "hints", "I", hints) || (hints & 6) != 0) return false;
    if (appearance && m3g_ref(appearance, "fog", "Ljavax/microedition/m3g/Fog;")) return false;
    if (!m3g_int(g, "canvasWidth", "I", w) || !m3g_int(g, "canvasHeight", "I", h) ||
        w <= 0 || h <= 0 || w > 1024 || h > 1024 ||
        !m3g_int(g, "originX", "I", ox) || !m3g_int(g, "originY", "I", oy) ||
        !m3g_int(g, "viewx", "I", vx) || !m3g_int(g, "viewy", "I", vy) ||
        !m3g_int(g, "viewClipL", "I", l) || !m3g_int(g, "viewClipT", "I", t) ||
        !m3g_int(g, "viewClipR", "I", r) || !m3g_int(g, "viewClipB", "I", b) ||
        !m3g_int(g, "depthEnabled", "Z", depthEnabled) ||
        !m3g_int(g, "currAlphaFactor", "I", alphaFactor))
        return false;
    const size_t need = size_t(w) * size_t(h);
    ArrayStorage* pixels = m3g_array(m3g_ref(g, "rasterData", "[I"), "[I", need);
    ArrayStorage* depths = m3g_array(m3g_ref(g, "depthBuffer", "[S"), "[S", need);
    if (!pixels || !depths) return false;

    int cm = appearance
        ? m3g_ref(appearance, "compositingMode", "Ljavax/microedition/m3g/CompositingMode;")
        : 0;
    if (!cm) cm = m3g_ref(g, "defaultCompositing", "Ljavax/microedition/m3g/CompositingMode;");
    if (!cm) return false;
    int mode = 0, test = 0, write = 0, colorWrite = 0, alphaWrite = 0;
    int tb = 0, fb = 0, ub = 0;
    if (!m3g_int(cm, "blending", "I", mode) || !m3g_int(cm, "depthTest", "Z", test) ||
        !m3g_int(cm, "depthWrite", "Z", write) || !m3g_int(cm, "colorWrite", "Z", colorWrite) ||
        !m3g_int(cm, "alphaWrite", "Z", alphaWrite) ||
        !m3g_int(cm, "alphaThreshold", "F", tb) ||
        !m3g_int(cm, "depthOffsetFactor", "F", fb) ||
        !m3g_int(cm, "depthOffsetUnits", "F", ub))
        return false;
    float threshold = bits_f(tb), factor = bits_f(fb), dunits = bits_f(ub);
    if (mode < 64 || mode > 68 || !std::isfinite(threshold) ||
        !std::isfinite(factor) || !std::isfinite(dunits))
        return false;

    // Viewport matrix tr->matrix (same matrix Triangle.transform applies).
    const int trRef = m3g_ref(g, "tr", "Ljavax/microedition/m3g/Transform;");
    ArrayStorage* mArr = trRef ? m3g_array(m3g_ref(trRef, "matrix", "[F"), "[F", 16) : nullptr;
    if (!mArr) return false;
    float m[16];
    if (!mArr->read_floats(0, m, 16)) {
        for (int i = 0; i < 16; ++i) m[i] = bits_f(mArr->get(size_t(i)).i);
    }
    for (int i = 0; i < 16; ++i) if (!std::isfinite(m[i])) return false;

    M3GNativeTexture tex[4];
    const int tcount = hasTex ? units : 0;
    if (tcount < 0 || tcount > 4) return false;
    if (tcount > 0) {
        ArrayStorage* textures = m3g_array(m3g_ref(g, "textures", "[Ljavax/microedition/m3g/Texture2D;"),
                                           "[Ljavax/microedition/m3g/Texture2D;", size_t(tcount));
        ArrayStorage* textrArr = m3g_array(m3g_ref(g, "textr", "[Ljavax/microedition/m3g/Transform;"),
                                           "[Ljavax/microedition/m3g/Transform;", size_t(tcount));
        if (!textures || !textrArr) return false;
        for (int i = 0; i < tcount; ++i) {
            const int txRef = textrArr->get(size_t(i)).ref;
            ArrayStorage* txM = txRef ? m3g_array(m3g_ref(txRef, "matrix", "[F"), "[F", 16) : nullptr;
            if (!txM) return false;
            float tm[16];
            if (!txM->read_floats(0, tm, 16)) {
                for (int k = 0; k < 16; ++k) tm[k] = bits_f(txM->get(size_t(k)).i);
            }
            for (int k = 0; k < 16; ++k) {
                const float exp = (k == 0 || k == 5 || k == 10 || k == 15) ? 1.0f : 0.0f;
                if (tm[k] != exp) return false;
            }
            const int tr = textures->get(size_t(i)).ref;
            const int img = m3g_ref(tr, "texImage", "Ljavax/microedition/m3g/Image2D;");
            int level = 0, filter = 0, ws = 0, wt = 0;
            if (!m3g_int(tr, "levelFilter", "I", level) || level != 208) return false;
            if (!m3g_int(tr, "imageFilter", "I", filter) ||
                !m3g_int(tr, "wraps", "I", ws) || !m3g_int(tr, "wrapt", "I", wt) ||
                !m3g_int(tr, "blending", "I", tex[i].mode) ||
                !m3g_int(tr, "blendColor", "I", tex[i].color) ||
                !m3g_int(img, "width", "I", tex[i].width) ||
                !m3g_int(img, "height", "I", tex[i].height) ||
                !m3g_int(img, "format", "I", tex[i].format))
                return false;
            if (tex[i].width <= 0 || tex[i].height <= 0 ||
                int64_t(tex[i].width) * tex[i].height > INT32_MAX ||
                (filter != 209 && filter != 210) ||
                (ws != 240 && ws != 241) || (wt != 240 && wt != 241) ||
                tex[i].mode < 224 || tex[i].mode > 228 ||
                tex[i].format < 96 || tex[i].format > 100)
                return false;
            tex[i].pixels = m3g_array(m3g_ref(img, "image", "[I"), "[I",
                                      size_t(tex[i].width) * size_t(tex[i].height));
            if (!tex[i].pixels) return false;
            tex[i].linear = filter == 209;
            tex[i].repeatS = ws == 241;
            tex[i].repeatT = wt == 241;
        }
    }

    bool hasColors = directHasColors;
    if (!directTris) {
        int hasColorsInt = 0;
        if (!m3g_int(pool->get(0).ref, "hasVertexColors", "Z", hasColorsInt)) return false;
        hasColors = hasColorsInt != 0;
    }

    std::vector<BaseTri> tris;
    tris.reserve(size_t(count));

    for (int ti = 0; ti < count; ++ti) {
        BaseTri bt{};
        if (directTris) {
            const EmittedTri& et = directTris[ti];
            for (int i = 0; i < 3; ++i) {
                const float vx0 = et.v[i * 4], vy0 = et.v[i * 4 + 1], vz0 = et.v[i * 4 + 2], vw0 = et.v[i * 4 + 3];
                bt.x[i] = m[0] * vx0 + m[1] * vy0 + m[2] * vz0 + m[3] * vw0;
                bt.y[i] = m[4] * vx0 + m[5] * vy0 + m[6] * vz0 + m[7] * vw0;
                bt.z[i] = m[8] * vx0 + m[9] * vy0 + m[10] * vz0 + m[11] * vw0;
                bt.iw[i] = perspective ? et.invW[i] : 1.0f;
                bt.co[i] = hasColors ? uint32_t(et.colors[i]) : uint32_t(defColor);
                if (!std::isfinite(bt.x[i]) || !std::isfinite(bt.y[i]) ||
                    !std::isfinite(bt.z[i]) || !std::isfinite(bt.iw[i]))
                    return false;
            }
            for (int k = 0; k < tcount; ++k) {
                for (int j = 0; j < 6; ++j) {
                    bt.uv[k][j] = et.uv[k][j];
                    if (!std::isfinite(bt.uv[k][j])) return false;
                }
            }
        } else {
            const int tri = pool->get(size_t(ti)).ref;
            ArrayStorage* verts = m3g_array(m3g_ref(tri, "v", "[F"), "[F", 12);
            ArrayStorage* colors = hasColors ? m3g_array(m3g_ref(tri, "colors", "[I"), "[I", 3) : nullptr;
            ArrayStorage* invw = perspective ? m3g_array(m3g_ref(tri, "invW", "[F"), "[F", 3) : nullptr;
            ArrayStorage* coords = tcount ? m3g_array(m3g_ref(tri, "t", "[[F"), "[[F", size_t(tcount)) : nullptr;
            if (!verts || (hasColors && !colors) || (perspective && !invw) || (tcount && !coords))
                return false;
            float vraw[12];
            if (!verts->read_floats(0, vraw, 12)) {
                for (int k = 0; k < 12; ++k) vraw[k] = bits_f(verts->get(size_t(k)).i);
            }
            for (int i = 0; i < 3; ++i) {
                const float vx0 = vraw[i * 4], vy0 = vraw[i * 4 + 1], vz0 = vraw[i * 4 + 2], vw0 = vraw[i * 4 + 3];
                bt.x[i] = m[0] * vx0 + m[1] * vy0 + m[2] * vz0 + m[3] * vw0;
                bt.y[i] = m[4] * vx0 + m[5] * vy0 + m[6] * vz0 + m[7] * vw0;
                bt.z[i] = m[8] * vx0 + m[9] * vy0 + m[10] * vz0 + m[11] * vw0;
                bt.iw[i] = perspective ? bits_f(invw->get(size_t(i)).i) : 1.0f;
                bt.co[i] = hasColors ? uint32_t(colors->get(size_t(i)).i) : uint32_t(defColor);
                if (!std::isfinite(bt.x[i]) || !std::isfinite(bt.y[i]) ||
                    !std::isfinite(bt.z[i]) || !std::isfinite(bt.iw[i]))
                    return false;
            }
            for (int k = 0; k < tcount; ++k) {
                ArrayStorage* uv = m3g_array(coords->get(size_t(k)).ref, "[F", 6);
                if (!uv) return false;
                if (!uv->read_floats(0, bt.uv[k], 6)) {
                    for (int j = 0; j < 6; ++j) bt.uv[k][j] = bits_f(uv->get(size_t(j)).i);
                }
                for (int j = 0; j < 6; ++j) if (!std::isfinite(bt.uv[k][j])) return false;
            }
        }
        bt.area = (bt.x[1] - bt.x[0]) * (bt.y[2] - bt.y[0]) -
                  (bt.y[1] - bt.y[0]) * (bt.x[2] - bt.x[0]);
        if (!std::isfinite(bt.area)) return false;
        tris.push_back(bt);
    }

    const int64_t originX = int64_t(ox) + vx, originY = int64_t(oy) + vy;
    const int64_t ll = std::max<int64_t>(l, -originX), rr = std::min<int64_t>(r, int64_t(w) - originX);
    const int64_t tt = std::max<int64_t>(t, -originY), bb = std::min<int64_t>(b, int64_t(h) - originY);
    const int threshInt = int(threshold * 255.0f);
    int32_t* raw_pixels = pixels->int_data();
    int16_t* raw_depths = depths->short_data();
    uint64_t drawnPixels = 0;

    // Fast path (P1 00.79): bit-exact with reference AABB loop and pure Java m3g_draw_triangle.
    // Accelerates via O(1) empty-row & right-span clipping, register-only left edge advance,
    // vertex-order pre-permutation, Early-Z before color/UV/texture, integer POT texel addressing
    // (no fmodf/floorf), and inline MODULATE/REPLACE + opaque mode==68 compositing.
    if (base208_fast_enabled && raw_pixels && raw_depths) {
        Base208Plan plan;
        plan.raw_pixels = raw_pixels;
        plan.raw_depths = raw_depths;
        plan.originX = originX; plan.originY = originY;
        plan.ll = ll; plan.rr = rr; plan.tt = tt; plan.bb = bb;
        plan.w = w; plan.mode = mode; plan.alphaFactor = alphaFactor;
        plan.threshInt = threshInt; plan.defColor = defColor; plan.tcount = tcount;
        plan.factor = factor; plan.dunits = dunits;
        plan.depthEnabled = (depthEnabled != 0);
        plan.fast_depth_test = (depthEnabled != 0 && test != 0);
        plan.fast_depth_write = (depthEnabled != 0 && write != 0);
        plan.fast_replace = (mode == 68 && colorWrite && alphaWrite);
        plan.colorWrite = colorWrite;
        plan.alphaWrite = alphaWrite;
        plan.hasColors = hasColors;
        plan.perspective = perspective;
        for (int i = 0; i < tcount; ++i) {
            plan.tex[i] = tex[i];
            plan.tex_raw[i] = static_cast<const ArrayStorage&>(*tex[i].pixels).int_data();
            const int tw = tex[i].width, th = tex[i].height;
            if (plan.tex_raw[i] && tw > 0 && th > 0 && (tw & (tw - 1)) == 0 && (th & (th - 1)) == 0) {
                plan.tex_pot[i] = true;
                plan.tex_wmask[i] = tw - 1;
                plan.tex_hmask[i] = th - 1;
                int sh = 0;
                while ((1 << sh) < tw) ++sh;
                plan.tex_wshift[i] = sh;
            }
        }
        plan.fast_1tex_pot = (tcount == 1 && !tex[0].linear && plan.tex_pot[0]);

        VMS_RS(g_m3g_native_triangles) += tris.size();
        int64_t est_bbox_pixels = 0;
        std::vector<BaseTri> pre_tris;
        if (ll < rr && tt < bb) {
            pre_tris.reserve(tris.size());
            for (BaseTri bt : tris) {
                float area = bt.area;
                if (std::fabs(area) < 1e-6f) continue;
                int order[3] = {0, 1, 2};
                if (area < 0.0f) { std::swap(order[1], order[2]); area = -area; }
                const float minx = std::max(float(ll), std::ceil(std::min({bt.x[0], bt.x[1], bt.x[2]}) - 0.5f));
                const float maxx = std::min(float(rr), std::floor(std::max({bt.x[0], bt.x[1], bt.x[2]}) - 0.5f) + 1.0f);
                const float miny = std::max(float(tt), std::ceil(std::min({bt.y[0], bt.y[1], bt.y[2]}) - 0.5f));
                const float maxy = std::min(float(bb), std::floor(std::max({bt.y[0], bt.y[1], bt.y[2]}) - 0.5f) + 1.0f);
                if (minx >= maxx || miny >= maxy) continue;
                bt.inv_area = 1.0f / area;
                bt.i_minx = int(minx); bt.i_maxx = int(maxx);
                bt.i_miny = int(miny); bt.i_maxy = int(maxy);
                est_bbox_pixels += int64_t(bt.i_maxx - bt.i_minx) * int64_t(bt.i_maxy - bt.i_miny);
                float offset = 0.0f;
                if (depthEnabled && (factor != 0 || dunits != 0)) {
                    const float denom = (bt.x[1] - bt.x[0]) * (bt.y[2] - bt.y[0]) - (bt.y[1] - bt.y[0]) * (bt.x[2] - bt.x[0]);
                    const float dzdx = ((bt.z[1] - bt.z[0]) * (bt.y[2] - bt.y[0]) - (bt.z[2] - bt.z[0]) * (bt.y[1] - bt.y[0])) / denom;
                    const float dzdy = ((bt.x[1] - bt.x[0]) * (bt.z[2] - bt.z[0]) - (bt.x[2] - bt.x[0]) * (bt.z[1] - bt.z[0])) / denom;
                    offset = factor * std::hypot(dzdx, dzdy) + dunits * 1e-7f;
                    if (!std::isfinite(offset)) offset = 0.0f;
                }
                bt.offset = offset;
                for (int k = 0; k < 3; ++k) {
                    const int slot = order[k];
                    const int a = order[(k + 1) % 3], c = order[(k + 2) % 3];
                    bt.dx_v[slot] = bt.x[c] - bt.x[a];
                    bt.dy_v[slot] = bt.y[c] - bt.y[a];
                    bt.inv_dy_v[slot] = (bt.dy_v[slot] != 0.0f) ? (1.0f / bt.dy_v[slot]) : 0.0f;
                    bt.tl_v[slot] = bt.dy_v[slot] < 0.0f || (bt.dy_v[slot] == 0.0f && bt.dx_v[slot] > 0.0f);
                    bt.ax_v[slot] = bt.x[a];
                    bt.ay_v[slot] = bt.y[a];
                }
                bt.constZ = (depthEnabled != 0) && offset == 0.0f && bt.z[0] == bt.z[1] && bt.z[1] == bt.z[2];
                pre_tris.push_back(bt);
            }
        }
        plan.est_bbox_pixels = est_bbox_pixels;
        plan.tris = std::move(pre_tris);

        if (g_queue_batch.can_record()) {
            g_queue_batch.push_base208(std::move(plan));
            ++base208_draws;
            ++base208_fast_draws;
            base208_tris += uint64_t(count);
            return true;
        }
        if (g_queue_batch.recording) g_queue_batch.flush();

        const int band_y0 = int(tt);
#if defined(J2ME_P7_WORKER_H)
        if (parallel_raster_enabled && p7::pool().enabled() && !r4::state.active && est_bbox_pixels >= 3072) {
            uint64_t b_px[3] = {0, 0, 0}, b_qd[3] = {0, 0, 0};
            p7::pool().parallel_3way([&](int band) {
                exec_base208_plan(plan, band, 3, band_y0, b_px[band], b_qd[band]);
            });
            drawnPixels = b_px[0] + b_px[1] + b_px[2];
            base208_neon_quads += b_qd[0] + b_qd[1] + b_qd[2];
            ++parallel_base208_draws;
        } else
#endif
        {
            uint64_t s_qd = 0;
            exec_base208_plan(plan, 0, 1, band_y0, drawnPixels, s_qd);
            base208_neon_quads += s_qd;
        }
        VMS_RS(g_m3g_native_pixels) += drawnPixels;
        ++base208_draws;
        ++base208_fast_draws;
        base208_tris += uint64_t(count);
        return true;
    }

    if (g_queue_batch.recording) g_queue_batch.flush();

    for (const BaseTri& bt : tris) {
        ++VMS_RS(g_m3g_native_triangles);
        if (ll >= rr || tt >= bb) continue;
        float area = bt.area;
        if (std::fabs(area) < 1e-6f) continue;
        int order[3] = {0, 1, 2};
        if (area < 0.0f) { std::swap(order[1], order[2]); area = -area; }
        const float inv_area = 1.0f / area;
        const float minx = std::max(float(ll), std::ceil(std::min({bt.x[0], bt.x[1], bt.x[2]}) - 0.5f));
        const float maxx = std::min(float(rr), std::floor(std::max({bt.x[0], bt.x[1], bt.x[2]}) - 0.5f) + 1.0f);
        const float miny = std::max(float(tt), std::ceil(std::min({bt.y[0], bt.y[1], bt.y[2]}) - 0.5f));
        const float maxy = std::min(float(bb), std::floor(std::max({bt.y[0], bt.y[1], bt.y[2]}) - 0.5f) + 1.0f);
        if (minx >= maxx || miny >= maxy) continue;
        float offset = 0.0f;
        if (depthEnabled && (factor != 0 || dunits != 0)) {
            const float denom = (bt.x[1] - bt.x[0]) * (bt.y[2] - bt.y[0]) - (bt.y[1] - bt.y[0]) * (bt.x[2] - bt.x[0]);
            const float dzdx = ((bt.z[1] - bt.z[0]) * (bt.y[2] - bt.y[0]) - (bt.z[2] - bt.z[0]) * (bt.y[1] - bt.y[0])) / denom;
            const float dzdy = ((bt.x[1] - bt.x[0]) * (bt.z[2] - bt.z[0]) - (bt.x[2] - bt.x[0]) * (bt.z[1] - bt.z[0])) / denom;
            offset = factor * std::hypot(dzdx, dzdy) + dunits * 1e-7f;
            if (!std::isfinite(offset)) offset = 0.0f;
        }
        int vc[3][4];
        for (int i = 0; i < 3; ++i) m3g_unpack(bt.co[i], vc[i]);
        bool topLeft[3];
        float dx[3], dy[3];
        for (int k = 0; k < 3; ++k) {
            const int a = order[(k + 1) % 3], c = order[(k + 2) % 3];
            dx[k] = bt.x[c] - bt.x[a];
            dy[k] = bt.y[c] - bt.y[a];
            topLeft[k] = dy[k] < 0.0f || (dy[k] == 0.0f && dx[k] > 0.0f);
        }
        const bool constZ = depthEnabled && offset == 0.0f && bt.z[0] == bt.z[1] && bt.z[1] == bt.z[2];
        for (int py = int(miny); py < int(maxy); ++py) {
            float edge[3];
            for (int k = 0; k < 3; ++k) {
                const int a = order[(k + 1) % 3];
                edge[k] = dx[k] * (float(py) + 0.5f - bt.y[a]) - dy[k] * (minx + 0.5f - bt.x[a]);
            }
            const size_t rowBase = size_t(originY + py) * size_t(w);
            for (int px = int(minx); px < int(maxx); ++px) {
                const float e0 = edge[0], e1 = edge[1], e2 = edge[2];
                edge[0] -= dy[0]; edge[1] -= dy[1]; edge[2] -= dy[2];
                if ((e0 < 0.0f || (e0 == 0.0f && !topLeft[0])) ||
                    (e1 < 0.0f || (e1 == 0.0f && !topLeft[1])) ||
                    (e2 < 0.0f || (e2 == 0.0f && !topLeft[2])))
                    continue;
                float weight[3];
                weight[order[0]] = e0 * inv_area;
                weight[order[1]] = e1 * inv_area;
                weight[order[2]] = e2 * inv_area;
                const size_t index = rowBase + size_t(originX + px);
                const float zz = constZ ? bt.z[0] : (weight[0] * bt.z[0] + weight[1] * bt.z[1] + weight[2] * bt.z[2] + offset);
                const int depth = std::isfinite(zz) ? int(std::max(-32768.0f, std::min(32767.0f, zz))) : 32767;
                if (depthEnabled && test) {
                    const int cur_z = raw_depths ? int(raw_depths[index]) : depths->get(index).i;
                    if (cur_z < depth) continue;
                }
                uint32_t fg;
                if (hasColors) {
                    int c[4];
                    for (int k = 0; k < 4; ++k)
                        c[k] = int(weight[0] * float(vc[0][k]) + weight[1] * float(vc[1][k]) + weight[2] * float(vc[2][k]));
                    fg = m3g_pack(c);
                } else {
                    fg = uint32_t(defColor);
                }
                float recip = 1.0f;
                if (perspective) {
                    const float q = weight[0] * bt.iw[0] + weight[1] * bt.iw[1] + weight[2] * bt.iw[2];
                    if (q == 0.0f || !std::isfinite(q)) continue;
                    recip = 1.0f / q;
                }
                for (int k = 0; k < tcount; ++k) {
                    const float s = (weight[0] * bt.uv[k][0] + weight[1] * bt.uv[k][2] + weight[2] * bt.uv[k][4]) * recip;
                    const float v = (weight[0] * bt.uv[k][1] + weight[1] * bt.uv[k][3] + weight[2] * bt.uv[k][5]) * recip;
                    fg = m3g_texture_blend(fg, m3g_sample(tex[k], s, v), tex[k]);
                }
                const int alpha = int(((fg >> 24) * uint32_t(alphaFactor)) >> 8);
                if (alpha < threshInt) continue;
                if (depthEnabled && write) {
                    if (raw_depths) raw_depths[index] = int16_t(depth);
                    else depths->set(index, Value::of_i(depth));
                }
                if (colorWrite || alphaWrite) {
                    const uint32_t bg = (mode == 68 && colorWrite && alphaWrite)
                        ? 0u
                        : (raw_pixels ? uint32_t(raw_pixels[index]) : uint32_t(pixels->get(index).i));
                    uint32_t out = m3g_composite(bg, fg, alpha, mode);
                    if (!colorWrite) out = (out & 0xff000000u) | (bg & 0x00ffffffu);
                    if (!alphaWrite) out = (out & 0x00ffffffu) | (bg & 0xff000000u);
                    if (raw_pixels) raw_pixels[index] = int32_t(out);
                    else pixels->set(index, Value::of_i(int32_t(out)));
                    ++drawnPixels;
                }
            }
        }
    }
    VMS_RS(g_m3g_native_pixels) += drawnPixels;
    ++base208_draws;
    base208_tris += uint64_t(count);
    return true;
}

#if defined(__GNUC__)
[[gnu::noinline]]
#endif
static bool raster(int triangle_cid, int g, int appearance, int texture_coords_ref, int vbRef,
                   ArrayStorage* pool, int count, bool hasTex, bool perspective,
                   int units, int defColor,
                   const EmittedTri* directTris = nullptr, bool directHasColors = false) {
    // The bridge's tr argument is texVerts ([[F), NOT Graphics3D.tr (Transform).
    // A1 consumes texVerts; A2 must read the viewport transform from its owner.
    (void)texture_coords_ref;
    const int trRef = m3g_ref(g, "tr", "Ljavax/microedition/m3g/Transform;");
    if (units < 0 || units > 4 || (hasTex && units < 1)) { fused_site(23); return false; }
    // The bridge's incoming class is Triangle, whose statics own the A1 pool.
    // Every raster helper below instead operates on Graphics3D statics.  Bind
    // that owner ONCE, including publish/rollback and both half call paths.
    (void)triangle_cid;
    const int gcid = m3g_texture238::class_id("javax/microedition/m3g/Graphics3D");
    if (gcid < 0) return false;
    const int cid = gcid;

    int hints = 0, depthEnabled = 0, cl = 0, cr = 0, ct = 0, cb = 0;
    int cw = 0, ch = 0, ox = 0, oy = 0, vx = 0, vy = 0;
    if (!m3g_int(g, "hints", "I", hints) ||
        !m3g_int(g, "depthEnabled", "Z", depthEnabled) ||
        !m3g_int(g, "canvasWidth", "I", cw) ||
        !m3g_int(g, "canvasHeight", "I", ch) || cw <= 0 || ch <= 0 || cw > 1024 || ch > 1024 ||
        !m3g_int(g, "originX", "I", ox) || !m3g_int(g, "originY", "I", oy) ||
        !m3g_int(g, "viewx", "I", vx) || !m3g_int(g, "viewy", "I", vy) ||
        !m3g_int(g, "viewClipL", "I", cl) || !m3g_int(g, "viewClipT", "I", ct) ||
        !m3g_int(g, "viewClipR", "I", cr) || !m3g_int(g, "viewClipB", "I", cb))
        return false;

    // Java 1536 declines antialiasing; the remaining hint bits decide whether
    // _drawTriangle would have claimed the triangle (AA=2, DITHER=4).
    if (hints & 2) { fused_site(22); return false; }
    const int fogRef = appearance
        ? m3g_ref(appearance, "fog", "Ljavax/microedition/m3g/Fog;") : 0;
    if (!triangle_uses_half(g, hasTex, units, fogRef, hints)) {
        if (base208_enabled &&
            raster_base_level208(g, appearance, pool, count, hasTex, perspective, units, defColor,
                                 directTris, directHasColors)) {
            return true;
        }
        fused_site(21); return false;  // preserve _drawTriangle's accepted subset
    }

    int cm = appearance
        ? m3g_ref(appearance, "compositingMode", "Ljavax/microedition/m3g/CompositingMode;")
        : 0;
    if (!cm) cm = m3g_ref(g, "defaultCompositing", "Ljavax/microedition/m3g/CompositingMode;");
    if (!cm) return false;
    int depthTest = 0, depthWrite = 0, colorWrite = 0;
    int alphaBits = 0, unitsBits = 0, factorBits = 0;
    if (!m3g_int(cm, "depthTest", "Z", depthTest) ||
        !m3g_int(cm, "depthWrite", "Z", depthWrite) ||
        !m3g_int(cm, "colorWrite", "Z", colorWrite) ||
        !m3g_int(cm, "alphaThreshold", "F", alphaBits) ||
        !m3g_int(cm, "depthOffsetUnits", "F", unitsBits) ||
        !m3g_int(cm, "depthOffsetFactor", "F", factorBits))
        return false;

    const bool usesDepth = depthEnabled != 0 && depthTest != 0;
    const bool usesDepthWrite = usesDepth && depthWrite != 0;
    // draw_half only publishes paintPixel after a colour-written pixel; Java
    // always ends with that state, so colour writes must be on for A2.
    if (!colorWrite) return false;
    const float alphaThresholdF = mul(bits_f(alphaBits), 255.0f);
    const int alphaThreshold = m3g_row240::java_f2i(alphaThresholdF);  // Java 954
    // Default-ON safety (3dperf1): with alphaThreshold>0 Java publishes paintPixel
    // before an alpha reject while draw_half publishes after the colour write
    // (docs/VITA9-A2-SUBMESH-TEST.md). Decline before any pixel is touched so the
    // unchanged Java raster handles such submeshes.
    if (alphaThreshold > 0) return false;
    const float dUnits = bits_f(unitsBits), dFactor = bits_f(factorBits);
    const bool hasDepthOffset = usesDepth && (dFactor != 0.0f || dUnits != 0.0f);

    int fogNear = 0, fogFar = 0, fogDensityBits = 0, fogMode = 0, fogColor = 0;
    float invFogDiv = 0.0f, fogFarNorm = 0.0f;
    int fogRB = 0, fogG = 0;
    if (fogRef) {
        if (!m3g_int(fogRef, "near", "F", fogNear) ||
            !m3g_int(fogRef, "far", "F", fogFar) ||
            !m3g_int(fogRef, "density", "F", fogDensityBits) ||
            !m3g_int(fogRef, "mode", "I", fogMode) ||
            !m3g_int(fogRef, "color", "I", fogColor))
            return false;
        invFogDiv = m3g_row240::fast_recip242(sub(bits_f(fogFar), bits_f(fogNear)));
        fogFarNorm = mul(bits_f(fogFar), invFogDiv);          // Java 1540
        fogRB = fogColor & 0x00FF00FF;                        // Java 1544
        fogG = (fogColor >> 8) & 0xFF;
    }
    const float fogDensity = bits_f(fogDensityBits);

    ArrayStorage* mtx = m3g_array(m3g_ref(trRef, "matrix", "[F"), "[F", 16);
    ArrayStorage* rasterArr = m3g_array(m3g_ref(g, "rasterData", "[I"), "[I", 0);
    ArrayStorage* depthArr = m3g_array(m3g_ref(g, "depthBuffer", "[S"), "[S", 0);
    if (!mtx || !rasterArr || !depthArr) return false;
    if (cw <= 0 || cw > 1024) return false;
    if (cl < 0 || cl >= cr || cr > cw) return false;
    if (ct < 0 || ct >= cb || cb > 1024) return false;

    float m[16];
    for (int i = 0; i < 16; ++i) m[i] = get(mtx, size_t(i));

    float sl0[4] = {0, 0, 0, 0}, tl0[4] = {0, 0, 0, 0};
    float curS0[4] = {0, 0, 0, 0}, curT0[4] = {0, 0, 0, 0};
    ArrayStorage* slArr = nullptr;
    ArrayStorage* tlArr = nullptr;
    if (hasTex) {
        if (!read_stat_array(cid, 4, "curS", units, curS0) ||
            !read_stat_array(cid, 5, "curT", units, curT0)) { fused_site(20); return false; }
        Value* sv = m3g_field(g, "sL", "[F");
        Value* tv = m3g_field(g, "tL", "[F");
        slArr = sv ? m3g_array(sv->ref, "[F", size_t(units)) : nullptr;
        tlArr = tv ? m3g_array(tv->ref, "[F", size_t(units)) : nullptr;
        if (!slArr || !tlArr) return false;
        for (int u = 0; u < units; ++u) { sl0[u] = get(slArr, size_t(u)); tl0[u] = get(tlArr, size_t(u)); }
    }

    int dA0 = 0, dR0 = 0, dG0 = 0, dB0 = 0;
    if (!m3g_int(g, "deltaA", "I", dA0) || !m3g_int(g, "deltaR", "I", dR0) ||
        !m3g_int(g, "deltaG", "I", dG0) || !m3g_int(g, "deltaB", "I", dB0))
        return false;

    Value* paintStat = m3g_texture238::stat(gcid, 1, "paintPixel", "I");
    if (!paintStat) return false;

    bool hasColors = directHasColors;
    if (!directTris) {
        int hc = 0;
        if (!m3g_int(pool->get(0).ref, "hasVertexColors", "Z", hc)) return false;
        hasColors = hc != 0;
    }

    struct ShadowState {
        float cur_s[4], cur_t[4], sl[4], tl[4];
        int delta[4];
        bool tex_any = false, delta_any = false;
    } shadow;
    for (int c = 0; c < 4; ++c) {
        shadow.cur_s[c] = curS0[c]; shadow.cur_t[c] = curT0[c];
        shadow.sl[c] = sl0[c]; shadow.tl[c] = tl0[c];
    }
    shadow.delta[0] = dA0; shadow.delta[1] = dR0;
    shadow.delta[2] = dG0; shadow.delta[3] = dB0;

    std::vector<RasterTri> plans;
    plans.reserve(size_t(count));
    int drawY0 = 1 << 30, drawY1 = -1;
    int drawX0 = cr, drawX1 = cl;
    size_t last_sl_pi = SIZE_MAX;
    int last_sl_h = 0;
    size_t last_any_pi = SIZE_MAX;
    int last_any_h = 0, last_any_y = 0, last_any_ixl = 0, last_any_span = 0, last_any_colorA = 0;
    float last_any_xl = 0.0f;

    for (int n = 0; n < count; ++n) {
        RasterTri rp;
        float gv[12];
        float coW[3];
        if (directTris) {
            rp.triRef = 0;
            std::memcpy(gv, directTris[n].v, sizeof(gv));
            for (int k = 0; k < 12; ++k) if (!finite242(gv[k])) return false;
            coW[0] = directTris[n].invW[0];
            coW[1] = directTris[n].invW[1];
            coW[2] = directTris[n].invW[2];
        } else {
            rp.triRef = pool->get(size_t(n)).ref;
            if (!rp.triRef) return false;
            ArrayStorage* va = m3g_array(m3g_ref(rp.triRef, "v", "[F"), "[F", 12);
            ArrayStorage* iwa = m3g_array(m3g_ref(rp.triRef, "invW", "[F"), "[F", 3);
            if (!va || !iwa) return false;
            for (int k = 0; k < 12; ++k) {
                gv[k] = get(va, size_t(k));
                if (!finite242(gv[k])) return false;
            }
            coW[0] = get(iwa, 0);
            coW[1] = get(iwa, 1);
            coW[2] = get(iwa, 2);
        }
        // Triangle.transform == Transform.transform (Java 815-831): row-major
        // m[4r]*x + m[4r+1]*y + m[4r+2]*z + m[4r+3]*w, left to right.
        float sv[12];
        for (int k = 0; k < 3; ++k) {
            const float x = gv[4 * k], y = gv[4 * k + 1];
            const float z = gv[4 * k + 2], w = gv[4 * k + 3];
            sv[4 * k + 0] = xrow242(m, 0, x, y, z, w);
            sv[4 * k + 1] = xrow242(m, 1, x, y, z, w);
            sv[4 * k + 2] = xrow242(m, 2, x, y, z, w);
            sv[4 * k + 3] = xrow242(m, 3, x, y, z, w);
        }
        for (int k = 0; k < 12; ++k) if (!finite242(sv[k])) return false;

        const float xA = sv[0], yA = sv[1];
        const float xB = sv[4], yB = sv[5];
        const float xC = sv[8], yC = sv[9];

        const float dxB = sub(xB, xA), dyB = sub(yB, yA);
        const float dxC = sub(xC, xA), dyC = sub(yC, yA);
        const float denominator = sub(mul(dxB, dyC), mul(dxC, dyB));  // Java 975
        if (!(denominator <= -1e-6f || denominator >= 1e-6f)) continue; // Java 977 (+ NaN-safe)

        int top = 0, mid = 1, bot = 2;
        float yTop = yA, yMid = yB, yBot = yC;                        // Java 982-987
        if (yMid < yTop) { std::swap(top, mid); std::swap(yTop, yMid); }
        if (yBot < yTop) { std::swap(top, bot); std::swap(yTop, yBot); }
        if (yBot < yMid) { std::swap(mid, bot); std::swap(yMid, yBot); }
        if (!(sub(yBot, yTop) >= 1e-6f) || yBot < float(ct) || yTop > float(cb))
            continue;                                                  // Java 989 (+ NaN-safe)

        const float coX[3] = {xA, xB, xC};
        const float zA = sv[2], zB = sv[6], zC = sv[10];
        const float coZ[3] = {zA, zB, zC};
        const float invDet = m3g_row240::fast_recip242(denominator);   // Java 996

        float depthOffset = 0.0f;
        if (hasDepthOffset) {                                         // Java 998-1008
            const float dz10 = sub(coZ[1], coZ[0]);
            const float dz20 = sub(coZ[2], coZ[0]);
            const float dzdx = mul(sub(mul(dz10, dyC), mul(dz20, dyB)), invDet);
            const float dzdy = mul(sub(mul(dxB, dz20), mul(dxC, dz10)), invDet);
            const float len = jsqrt242(add(mul(dzdx, dzdx), mul(dzdy, dzdy)));
            depthOffset = add(mul(dFactor, len), mul(dUnits, 1e-7f));
        }

        float coS[4][3] = {{0}}, coT[4][3] = {{0}};
        float dwdx = 0.0f, dwdy = 0.0f;
        if (hasTex) {                                                  // Java 1012-1064
            if (directTris) {
                for (int u = 0; u < units; ++u) {
                    coS[u][0] = directTris[n].uv[u][0]; coS[u][1] = directTris[n].uv[u][2]; coS[u][2] = directTris[n].uv[u][4];
                    coT[u][0] = directTris[n].uv[u][1]; coT[u][1] = directTris[n].uv[u][3]; coT[u][2] = directTris[n].uv[u][5];
                    for (int k = 0; k < 3; ++k)
                        if (!finite242(coS[u][k]) || !finite242(coT[u][k])) return false;
                }
            } else {
                ArrayStorage* tt = m3g_array(m3g_ref(rp.triRef, "t", "[[F"), "[[F", size_t(units));
                if (!tt) return false;
                for (int u = 0; u < units; ++u) {
                    ArrayStorage* tu = m3g_array(tt->get(size_t(u)).ref, "[F", 6);
                    if (!tu) return false;
                    coS[u][0] = get(tu, 0); coS[u][1] = get(tu, 2); coS[u][2] = get(tu, 4);
                    coT[u][0] = get(tu, 1); coT[u][1] = get(tu, 3); coT[u][2] = get(tu, 5);
                    for (int k = 0; k < 3; ++k)
                        if (!finite242(coS[u][k]) || !finite242(coT[u][k])) return false;
                }
            }
            if (perspective) {
                const float dwB = sub(coW[1], coW[0]);
                const float dwC = sub(coW[2], coW[0]);
                dwdx = mul(sub(mul(dwB, dyC), mul(dwC, dyB)), invDet);
                dwdy = mul(sub(mul(dwC, dxB), mul(dwB, dxC)), invDet);
                const float wA = sv[3], wB = sv[7], wC = sv[11];
                for (int u = 0; u < units; ++u) {
                    const float swA = mul(coS[u][0], wA);
                    const float swB = mul(coS[u][1], wB);
                    const float swC = mul(coS[u][2], wC);
                    const float twA = mul(coT[u][0], wA);
                    const float twB = mul(coT[u][1], wB);
                    const float twC = mul(coT[u][2], wC);
                    const float dswB = sub(swB, swA), dswC = sub(swC, swA);
                    const float dtwB = sub(twB, twA), dtwC = sub(twC, twA);
                    rp.sx[u] = mul(sub(mul(dswB, dyC), mul(dswC, dyB)), invDet);
                    rp.tx[u] = mul(sub(mul(dtwB, dyC), mul(dtwC, dyB)), invDet);
                    rp.sy[u] = mul(sub(mul(dswC, dxB), mul(dswB, dxC)), invDet);
                    rp.ty[u] = mul(sub(mul(dtwC, dxB), mul(dtwB, dxC)), invDet);
                }
            } else {
                for (int u = 0; u < units; ++u) {
                    const float dsB = sub(coS[u][1], coS[u][0]);
                    const float dsC = sub(coS[u][2], coS[u][0]);
                    const float dtB = sub(coT[u][1], coT[u][0]);
                    const float dtC = sub(coT[u][2], coT[u][0]);
                    rp.sx[u] = mul(sub(mul(dsB, dyC), mul(dsC, dyB)), invDet);
                    rp.tx[u] = mul(sub(mul(dtB, dyC), mul(dtC, dyB)), invDet);
                    rp.sy[u] = mul(sub(mul(dsC, dxB), mul(dsB, dxC)), invDet);
                    rp.ty[u] = mul(sub(mul(dtC, dxB), mul(dtB, dxC)), invDet);
                }
            }
            for (int u = 0; u < units; ++u) {
                if (!finite242(rp.sx[u]) || !finite242(rp.sy[u]) ||
                    !finite242(rp.tx[u]) || !finite242(rp.ty[u])) return false;
            }
        }

        int colorA = 0;
        if (hasColors) {                                               // Java 1070-1102
            int colorB = 0, colorC = 0;
            if (directTris) {
                colorA = directTris[n].colors[0];
                colorB = directTris[n].colors[1];
                colorC = directTris[n].colors[2];
            } else {
                const int colsRef = m3g_ref(rp.triRef, "colors", "[I");
                ArrayStorage* cb = m3g_array(colsRef, "[I", 3);
                if (!cb) return false;
                colorA = cb->get(0).i;
                colorB = cb->get(1).i;
                colorC = cb->get(2).i;
            }
            rp.has_anchor_color = true;
            rp.anchor_color = uint32_t(colorA);
            const float dR_B = float(((colorB >> 16) & 0xFF) - ((colorA >> 16) & 0xFF));
            const float dR_C = float(((colorC >> 16) & 0xFF) - ((colorA >> 16) & 0xFF));
            const float dG_B = float(((colorB >> 8) & 0xFF) - ((colorA >> 8) & 0xFF));
            const float dG_C = float(((colorC >> 8) & 0xFF) - ((colorA >> 8) & 0xFF));
            const float dB_B = float((colorB & 0xFF) - (colorA & 0xFF));
            const float dB_C = float((colorC & 0xFF) - (colorA & 0xFF));
            const float dA_B = float(((colorB >> 24) & 0xFF) - ((colorA >> 24) & 0xFF));
            const float dA_C = float(((colorC >> 24) & 0xFF) - ((colorA >> 24) & 0xFF));
            rp.rX = mul(sub(mul(dR_B, dyC), mul(dR_C, dyB)), invDet);
            rp.rY = mul(sub(mul(dR_C, dxB), mul(dR_B, dxC)), invDet);
            rp.gX = mul(sub(mul(dG_B, dyC), mul(dG_C, dyB)), invDet);
            rp.gY = mul(sub(mul(dG_C, dxB), mul(dG_B, dxC)), invDet);
            rp.bX = mul(sub(mul(dB_B, dyC), mul(dB_C, dyB)), invDet);
            rp.bY = mul(sub(mul(dB_C, dxB), mul(dB_B, dxC)), invDet);
            rp.aX = mul(sub(mul(dA_B, dyC), mul(dA_C, dyB)), invDet);
            rp.aY = mul(sub(mul(dA_C, dxB), mul(dA_B, dxC)), invDet);
        }

        const float xTop = coX[top], xBot = coX[bot];
        const float zTop = coZ[top], zBot = coZ[bot];
        const float pwTop = coW[top], pwBot = coW[bot];
        float xMidL = coX[mid], zMidL = coZ[mid], pwMidL = coW[mid];
        float sTop[4] = {0}, sMidL[4] = {0}, sBot[4] = {0};
        float tTop[4] = {0}, tMidL[4] = {0}, tBot[4] = {0};
        if (hasTex) for (int u = 0; u < units; ++u) {                  // Java 1109-1116
            sTop[u] = coS[u][top]; sMidL[u] = coS[u][mid]; sBot[u] = coS[u][bot];
            tTop[u] = coT[u][top]; tMidL[u] = coT[u][mid]; tBot[u] = coT[u][bot];
        }

        const float rHorizon = mul(sub(yMid, yTop),                  // Java 1119-1131
                                   m3g_row240::fast_recip242(sub(yBot, yTop)));
        float xMidR = add(xTop, mul(rHorizon, sub(xBot, xTop)));
        float zMidR = add(zTop, mul(rHorizon, sub(zBot, zTop)));
        float pwMidR = add(pwTop, mul(rHorizon, sub(pwBot, pwTop)));
        float sMidR[4] = {0}, tMidR[4] = {0};
        if (hasTex) for (int u = 0; u < units; ++u) {
            sMidR[u] = add(sTop[u], mul(rHorizon, sub(sBot[u], sTop[u])));
            tMidR[u] = add(tTop[u], mul(rHorizon, sub(tBot[u], tTop[u])));
        }

        if (xMidL > xMidR) {                                         // Java 1134-1149
            std::swap(xMidL, xMidR); std::swap(zMidL, zMidR); std::swap(pwMidL, pwMidR);
            if (hasTex) for (int u = 0; u < units; ++u) {
                std::swap(sMidL[u], sMidR[u]); std::swap(tMidL[u], tMidR[u]);
            }
        }
        if (!(sub(xMidR, xMidL) >= 0.0001f)) continue;                // Java 1152 (+ NaN-safe)
        const float invMidSpan = m3g_row240::fast_recip242(sub(xMidR, xMidL));

        rp.ax = xA; rp.ay = yA; rp.v0 = gv[0]; rp.v1 = gv[1];
        rp.depth_offset = depthOffset;
        rp.z_step = usesDepth ? mul(sub(zMidR, zMidL), invMidSpan) : 0.0f;   // Java 1559
        rp.pw_step = perspective ? mul(sub(pwMidR, pwMidL), invMidSpan) : 0.0f;  // 1560
        rp.dwdx = dwdx; rp.dwdy = dwdy;
        for (int u = 0; u < units; ++u) {
            rp.ss[u] = mul(sub(sMidR[u], sMidL[u]), invMidSpan);      // Java 1571-1576
            rp.ts[u] = mul(sub(tMidR[u], tMidL[u]), invMidSpan);
        }

        const int yStart0 = jmax242(m3g_row240::java_f2i(add(yTop, 0.999999f)), ct);
        const int yEnd0 = jmin242(m3g_row240::java_f2i(add(yMid, 0.999999f)), cb);
        const int yStart1 = jmax242(m3g_row240::java_f2i(add(yMid, 0.999999f)), ct);
        const int yEnd1 = jmin242(m3g_row240::java_f2i(add(yBot, 0.999999f)), cb);

        for (int h = 0; h < 2; ++h) {
            if (h == 0 ? yStart0 >= yEnd0 : yStart1 >= yEnd1) continue;
            RasterHalf& hp = rp.h[h];
            hp.on = true;
            hp.ys = h == 0 ? yStart0 : yStart1;
            hp.ye = h == 0 ? yEnd0 : yEnd1;
            const float yDiv = h == 0
                ? m3g_row240::fast_recip242(sub(yMid, yTop))
                : m3g_row240::fast_recip242(sub(yBot, yMid));          // Java 1562
            const float subY = sub(float(hp.ys), h == 0 ? yTop : yMid); // Java 1564
            hp.dxl = mul(sub(h == 0 ? xMidL : xBot, h == 0 ? xTop : xMidL), yDiv);
            hp.dxr = mul(sub(h == 0 ? xMidR : xBot, h == 0 ? xTop : xMidR), yDiv);  // Java 1566-1569
            hp.dzl = mul(sub(h == 0 ? zMidL : zBot, h == 0 ? zTop : zMidL), yDiv);
            hp.dpwl = mul(sub(h == 0 ? pwMidL : pwBot, h == 0 ? pwTop : pwMidL), yDiv);
            if (hasTex) for (int u = 0; u < units; ++u) {               // Java 1571-1584
                hp.ds[u] = mul(sub(h == 0 ? sMidL[u] : sBot[u], h == 0 ? sTop[u] : sMidL[u]), yDiv);
                hp.dt[u] = mul(sub(h == 0 ? tMidL[u] : tBot[u], h == 0 ? tTop[u] : tMidL[u]), yDiv);
                hp.sl[u] = add(h == 0 ? sTop[u] : sMidL[u], mul(subY, hp.ds[u]));
                hp.tl[u] = add(h == 0 ? tTop[u] : tMidL[u], mul(subY, hp.dt[u]));
            }
            hp.xl = add(h == 0 ? xTop : xMidL, mul(subY, hp.dxl));      // Java 1586-1589
            hp.xr = add(h == 0 ? xTop : xMidR, mul(subY, hp.dxr));
            hp.zl = add(h == 0 ? zTop : zMidL, mul(subY, hp.dzl));
            hp.pwl = add(h == 0 ? pwTop : pwMidL, mul(subY, hp.dpwl));
            if (hp.ys < drawY0) drawY0 = hp.ys;
            if (hp.ye > drawY1) drawY1 = hp.ye;

            // Compute tight horizontal bounding box [drawX0, drawX1) and track
            // the last surviving row; defer shadow (sL/tL/curS/curT/delta) to
            // O(1) after the triangle loop because only the final active half
            // survives at post-loop state publication.
            float xl = hp.xl, xr = hp.xr;
            bool anyRow = false;
            int lastIxL = 0, lastSpan = 0, lastY = 0;
            float lastXl = 0.0f;
            for (int y = hp.ys; y < hp.ye; ++y) {
                int ixl = m3g_row240::java_f2i(add(xl, 0.999999f));
                int ixr = m3g_row240::java_f2i(add(xr, 0.999999f));
                if (ixl < cl) ixl = cl;
                if (ixr > cr) ixr = cr;
                if (ixl < ixr) {
                    if (ixl < drawX0) drawX0 = ixl;
                    if (ixr > drawX1) drawX1 = ixr;
                    anyRow = true; lastIxL = ixl; lastSpan = ixr - ixl;
                    lastY = y; lastXl = xl;
                }
                xl = add(xl, hp.dxl); xr = add(xr, hp.dxr);
            }
            const size_t plan_idx = plans.size();
            last_sl_pi = plan_idx; last_sl_h = h;
            if (anyRow) {
                last_any_pi = plan_idx; last_any_h = h;
                last_any_y = lastY; last_any_ixl = lastIxL; last_any_span = lastSpan;
                last_any_xl = lastXl; last_any_colorA = colorA;
            }
        }
        if (rp.h[0].on || rp.h[1].on) plans.push_back(rp);
    }

    if (plans.empty()) { fused_site(16); return true; }

    // Materialize Java post-loop shadow state ONCE per submesh (exact match to
    // per-half simulation since each later active half overwrote shadow).
    if (hasTex && last_sl_pi != SIZE_MAX) {
        const RasterHalf& hp = plans[last_sl_pi].h[last_sl_h];
        float rs[4], rt[4];
        for (int u = 0; u < units; ++u) { rs[u] = hp.sl[u]; rt[u] = hp.tl[u]; }
        for (int y = hp.ys; y < hp.ye; ++y) {
            for (int u = 0; u < units; ++u) {
                rs[u] = add(rs[u], hp.ds[u]); rt[u] = add(rt[u], hp.dt[u]);
            }
        }
        for (int u = 0; u < units; ++u) { shadow.sl[u] = rs[u]; shadow.tl[u] = rt[u]; }
    }
    if (last_any_pi != SIZE_MAX) {
        const RasterTri& rp = plans[last_any_pi];
        const RasterHalf& hp = rp.h[last_any_h];
        if (hasTex) {
            float rs[4], rt[4];
            for (int u = 0; u < units; ++u) { rs[u] = hp.sl[u]; rt[u] = hp.tl[u]; }
            for (int y = hp.ys; y < last_any_y; ++y) {
                for (int u = 0; u < units; ++u) {
                    rs[u] = add(rs[u], hp.ds[u]); rt[u] = add(rt[u], hp.dt[u]);
                }
            }
            const float diff = sub(float(last_any_ixl), last_any_xl);
            for (int u = 0; u < units; ++u) {
                float s = add(rs[u], mul(diff, rp.ss[u]));
                float t = add(rt[u], mul(diff, rp.ts[u]));
                for (int k = 0; k < last_any_span; ++k) {
                    s = add(s, rp.ss[u]); t = add(t, rp.ts[u]);
                }
                shadow.cur_s[u] = s; shadow.cur_t[u] = t;
            }
            shadow.tex_any = true;
        }
        if (hasColors) {
            const float dx = sub(float(last_any_ixl), rp.ax);
            const float dyv = sub(float(last_any_y), rp.ay);
            const float* stx[4] = {&rp.aX, &rp.rX, &rp.gX, &rp.bX};
            const float* sty[4] = {&rp.aY, &rp.rY, &rp.gY, &rp.bY};
            const unsigned sh[4] = {24u, 16u, 8u, 0u};
            for (int c = 0; c < 4; ++c) {
                const float startF = mul(add(add(float((unsigned(last_any_colorA) >> sh[c]) & 255u),
                                                 mul(dx, *stx[c])),
                                           mul(dyv, *sty[c])), 65536.0f);
                const int start = m3g_row240::java_f2i(startF);
                const int step = m3g_row240::java_f2i(mul(*stx[c], 65536.0f));
                shadow.delta[c] = int(uint32_t(start) + uint32_t(last_any_span) * uint32_t(step));
            }
            shadow.delta_any = true;
        }
    }

    // Buffer bounds of the rectangle this stage could touch.
    const int64_t rowBase = (int64_t(oy) + vy) * cw + int64_t(ox) + vx;
    const int64_t firstX = int64_t(ox) + vx + cl, lastX = int64_t(ox) + vx + cr - 1;
    const int64_t firstY = int64_t(oy) + vy + drawY0, lastY = int64_t(oy) + vy + drawY1 - 1;
    const int64_t firstIndex = rowBase + int64_t(drawY0) * cw + cl;
    const int64_t lastIndex = rowBase + int64_t(drawY1 - 1) * cw + (cr - 1);
    if (firstX < 0 || lastX >= cw || firstY < 0 || lastY >= ch || firstIndex < 0 ||
        lastIndex >= int64_t(rasterArr->size()) || lastIndex >= int64_t(depthArr->size())) {
        fused_site(18);
        return false;
    }
    const int64_t rect = int64_t(drawY1 - drawY0) * (cr - cl);
    if (rect > (1 << 20)) { fused_site(19); return false; }

    const bool doDither = (hints & 4) != 0;

    // Fused batch half: resolve the per-half Graphics3D state BEFORE backup
    // capture (pure read-only) so Batch 5 can prove zero decline risk and skip
    // the PackedRect backup memcpy when airtight.
    FusedCtx fctx;
    fused_site(14);  // reached draw-loop prep (plans non-empty, bounds ok)
    if (VMS_RS(g_m3g_half_fused_enabled) && VMS_RS(g_m3g_row240_enabled)) {
        fused_site(15);  // fused gate open
        build_fused_context(cid, g, perspective != 0, hasTex, hasColors, units,
                            cw, ox, oy, vx, vy, cl, cr, rasterArr, depthArr, fctx);
    }
    if (directTris && !fctx.valid) return false;


    // Dry-run preflight (00.73): replay every half through the identical kernel with
    // stores suppressed.  The kernel is deterministic on these inputs (declines depend
    // on geometry, bounds and texture state only, never on destination pixels), so a
    // clean sweep means the real pass cannot decline half-way and leave stray writes.
    // That makes the rollback capture pure overhead and lets it be skipped.
    bool dry_ok = false;
    if (fctx.valid && backup_policy.dryrun) {
        dry_ok = true;
        for (size_t pi = 0; pi < plans.size() && dry_ok; ++pi) {
            const RasterTri& p = plans[pi];
            for (int h = 0; h < 2; ++h) {
                const RasterHalf& hp = p.h[h];
                if (!hp.on) continue;
                m3g_row240::HalfIn hin;
                hin.y_start = hp.ys; hin.y_end = hp.ye;
                hin.def_color = defColor;
                hin.flags = (hasColors ? 1 : 0) | (hasTex ? 2 : 0) |
                            (usesDepthWrite ? 4 : 0) | 8 | (doDither ? 16 : 0) |
                            (fogRef ? 32 : 0);
                hin.alpha_threshold = alphaThreshold;
                hin.uses_depth = usesDepth ? 1 : 0;
                hin.perspective = perspective ? 1 : 0;
                hin.has_colors = hasColors ? 1 : 0;
                hin.has_texture = hasTex ? 1 : 0;
                hin.fog_rb = fogRB; hin.fog_g = fogG; hin.fog_mode = fogMode;
                hin.z_step = p.z_step; hin.pw_step = p.pw_step;
                hin.depth_offset = p.depth_offset;
                hin.dxl_dy = hp.dxl; hin.dxr_dy = hp.dxr;
                hin.dzl_dy = hp.dzl; hin.dpwl_dy = hp.dpwl;
                hin.xl = hp.xl; hin.xr = hp.xr; hin.zl = hp.zl; hin.pwl = hp.pwl;
                hin.fog_far_norm = fogFarNorm; hin.inv_fog_div = invFogDiv;
                hin.fog_density = fogRef ? fogDensity : 0.0f;
                if (fused_draw_half(g, cid, p.triRef, hin, p, hp, fctx, true) != 1) {
                    dry_ok = false;
                    break;
                }
            }
        }
        if (dry_ok) ++backup_policy.dry_skips; else ++backup_policy.dry_rejects;
    }

    // P1 (00.79 / 00.85): mathematically verified envelope skip for direct mip-POT submeshes
    // (including Gouraud vertex colors, POT_REPEAT/CLAMP, MODULATE/BLEND, and ALPHA compositing).
    // Proves every scanline of every half stays strictly inside run_half_mip_pot_{fast,general}'s
    // chunk_safe domain (so no Coordinate decline is reachable), skipping PackedRect memcpy.
    bool envelope_ok = false;
    bool envelope_general = false;
    if (!dry_ok && !backup_policy.row_undo && backup_policy.envelope_skip && fctx.valid &&
        m3g_float_rounding::plain && !m3g_row240::m3g_half_fused::direct_write_reference &&
        m3g_row240::m3g_half_fused::batch5_raster_enabled &&
        m3g_row240::m3g_half_fused::batch5_chunk_fast_enabled &&
        static_cast<const ArrayStorage*>(rasterArr)->int_data() != nullptr &&
        static_cast<const ArrayStorage*>(depthArr)->short_data() != nullptr &&
        !doDither && fctx.comp >= 0 && fctx.comp <= 5 && colorWrite && units == 1 &&
        fctx.alpha_factor >= 0 && fctx.alpha_factor <= 256 && alphaThreshold == 0 &&
        hasTex && perspective && !fogRef && fctx.tex == 2 && fctx.batch.count == 1 && !plans.empty()) {
        const auto& u0 = fctx.batch.units[0];
        bool u_ok = u0.mip == 1 && !u0.sampler.linear &&
            (u0.sampler.wrapper == 1 || u0.sampler.wrapper == 2) &&
            u0.sampler.blend >= 0 && u0.sampler.blend <= 10 &&
            u0.level_count > 0 && u0.level_count <= 12 &&
            u0.base.shift >= 0 && u0.base.shift <= 15;
        for (int j = 0; u_ok && j < u0.level_count; ++j) {
            const auto& lv = u0.levels[j];
            u_ok = lv.raw_pixels && lv.w > 0 && lv.h > 0 &&
                (lv.w & (lv.w - 1)) == 0 && (lv.h & (lv.h - 1)) == 0 &&
                lv.shift >= 0 && lv.shift <= u0.base.shift && (1 << lv.shift) == lv.w;
        }
        if (u_ok && cw >= 1 && cw <= m3g_row240::MaxPixels && cl >= 0 && cr <= cw && cl < cr) {
            const size_t pix_sz = rasterArr->size(), dep_sz = depthArr->size();
            const int64_t col0 = int64_t(ox) + int64_t(vx) + int64_t(cl);
            const int64_t col1 = int64_t(ox) + int64_t(vx) + int64_t(cr);
            bool all_safe = (col0 >= 0);
            for (size_t pi = 0; pi < plans.size() && all_safe; ++pi) {
                const RasterTri& p = plans[pi];
                const bool color_ok = !hasColors ||
                    (p.has_anchor_color && std::isfinite(p.ax) && std::isfinite(p.ay) &&
                     std::isfinite(p.aX) && std::isfinite(p.aY) &&
                     std::isfinite(p.rX) && std::isfinite(p.rY) &&
                     std::isfinite(p.gX) && std::isfinite(p.gY) &&
                     std::isfinite(p.bX) && std::isfinite(p.bY));
                const bool tri_deriv = color_ok &&
                    std::isfinite(p.ss[0]) && std::isfinite(p.ts[0]) &&
                    std::isfinite(p.sx[0]) && std::isfinite(p.tx[0]) &&
                    std::isfinite(p.sy[0]) && std::isfinite(p.ty[0]) &&
                    std::isfinite(p.dwdx) && std::isfinite(p.dwdy) &&
                    std::isfinite(p.z_step) && std::isfinite(p.pw_step) && std::isfinite(p.depth_offset) &&
                    std::fabs(p.sx[0]) < 1.0e7f && std::fabs(p.tx[0]) < 1.0e7f &&
                    std::fabs(p.sy[0]) < 1.0e7f && std::fabs(p.ty[0]) < 1.0e7f &&
                    std::fabs(p.dwdx) < 1.0e5f && std::fabs(p.dwdy) < 1.0e5f &&
                    std::fabs(p.ss[0]) < 1.0e6f && std::fabs(p.ts[0]) < 1.0e6f &&
                    std::fabs(p.z_step) < 1.0e8f;
                if (!tri_deriv) { all_safe = false; break; }
                const float abs_zs = std::fabs(p.z_step);
                const float abs_ds = std::fabs(p.ss[0]);
                const float abs_dt = std::fabs(p.ts[0]);
                for (int h = 0; h < 2 && all_safe; ++h) {
                    const RasterHalf& hp = p.h[h];
                    if (!hp.on) continue;
                    const int rows = hp.ye - hp.ys;
                    if (rows <= 0 || rows > m3g_half_compact::MaxRows || int64_t(rows) * cw > 524288) {
                        all_safe = false; break;
                    }
                    const int64_t row0 = int64_t(oy) + int64_t(vy) + int64_t(hp.ys);
                    const int64_t row1 = int64_t(oy) + int64_t(vy) + int64_t(hp.ye) - 1;
                    const int64_t fidx = row0 * int64_t(cw) + col0;
                    const int64_t lidx = row1 * int64_t(cw) + col1;
                    if (row0 < 0 || fidx < 0 || lidx < 0 || fidx > lidx ||
                        lidx >= int64_t(m3g_row240::MaxPixels) * 1024 ||
                        size_t(lidx) + 1u > pix_sz || size_t(lidx) + 1u > dep_sz) {
                        all_safe = false; break;
                    }
                    if (!std::isfinite(hp.xl) || !std::isfinite(hp.xr) || !std::isfinite(hp.zl) ||
                        !std::isfinite(hp.pwl) || !std::isfinite(hp.dxl) || !std::isfinite(hp.dxr) ||
                        !std::isfinite(hp.dzl) || !std::isfinite(hp.dpwl) ||
                        !std::isfinite(hp.sl[0]) || !std::isfinite(hp.tl[0]) ||
                        !std::isfinite(hp.ds[0]) || !std::isfinite(hp.dt[0])) {
                        all_safe = false; break;
                    }
                    // Wave 3: division-free envelope check (2/pw_min < 5e3 <=> pw_min > 4e-4,
                    // already implied by pw_min > 1e-3; s_max*(2/pw_min) < 3e6 <=> s_max < 1.5e6*pw_min),
                    // with O(1) 4-corner fast-accept when both endpoint scanlines stay unclipped.
                    auto check_scanline_env = [&](float xL_c, float xR_c, float zL_c, float pwL_c, float sr_c, float tr_c) -> bool {
                        int ixL = m3g_row240::java_f2i(xL_c + 0.999999f);
                        int ixR = m3g_row240::java_f2i(xR_c + 0.999999f);
                        if (ixL < cl) ixL = cl;
                        if (ixR > cr) ixR = cr;
                        if (ixL >= ixR) return true;
                        const float diffX = float(ixL) - xL_c;
                        const float span = float(ixR - ixL);
                        const float pw0 = pwL_c + diffX * p.pw_step;
                        const float pw1 = pw0 + p.pw_step * span;
                        if (!(pw0 > 1.0e-3f && pw1 > 1.0e-3f && pw0 < 1.0e5f && pw1 < 1.0e5f)) return false;
                        const float pw_min = pw0 < pw1 ? pw0 : pw1;
                        const float st_lim = 1.49e6f * pw_min;
                        const float z0 = usesDepth ? ((zL_c + diffX * p.z_step) + p.depth_offset) : -32768.0f;
                        const float z1 = z0 + p.z_step * span;
                        const float z_max = std::max(std::fabs(z0), std::fabs(z1)) + abs_zs * 8.0f;
                        const float s0 = sr_c + diffX * p.ss[0];
                        const float s1 = s0 + p.ss[0] * span;
                        const float s_max = std::max(std::fabs(s0), std::fabs(s1)) + abs_ds * 8.0f;
                        const float t0 = tr_c + diffX * p.ts[0];
                        const float t1 = t0 + p.ts[0] * span;
                        const float t_max = std::max(std::fabs(t0), std::fabs(t1)) + abs_dt * 8.0f;
                        return (z_max < 1.0e8f && s_max < 5.0e5f && t_max < 5.0e5f &&
                                s_max < st_lim && t_max < st_lim);
                    };
                    const float frows_m1 = float(rows - 1);
                    const float xL_end = hp.xl + hp.dxl * frows_m1;
                    const float xR_end = hp.xr + hp.dxr * frows_m1;
                    const bool unclipped_x = (hp.xl >= float(cl) && xL_end >= float(cl) &&
                                              hp.xr <= float(cr) && xR_end <= float(cr));
                    if (unclipped_x && rows > 2) {
                        const float zL_end = hp.zl + hp.dzl * frows_m1;
                        const float pwL_end = hp.pwl + hp.dpwl * frows_m1;
                        const float sr_end = hp.sl[0] + hp.ds[0] * frows_m1;
                        const float tr_end = hp.tl[0] + hp.dt[0] * frows_m1;
                        // Slightly tighter 1.0e-2 margin absorbs multi-step f32 rounding drift.
                        if (check_scanline_env(hp.xl, hp.xr, hp.zl, hp.pwl, hp.sl[0], hp.tl[0]) &&
                            check_scanline_env(xL_end, xR_end, zL_end, pwL_end, sr_end, tr_end)) {
                            const float pwb0 = hp.pwl, pwb1 = pwL_end;
                            const float pwe0 = hp.pwl + (hp.xr - hp.xl) * p.pw_step;
                            const float pwe1 = pwL_end + (xR_end - xL_end) * p.pw_step;
                            if (pwb0 > 2.0e-3f && pwb1 > 2.0e-3f && pwe0 > 2.0e-3f && pwe1 > 2.0e-3f &&
                                pwb0 < 9.0e4f && pwb1 < 9.0e4f && pwe0 < 9.0e4f && pwe1 < 9.0e4f) {
                                continue;
                            }
                        }
                    }
                    float xL = hp.xl, xR = hp.xr, zL = hp.zl, pwL = hp.pwl;
                    float sr = hp.sl[0], tr = hp.tl[0];
                    for (int y = hp.ys; y < hp.ye; ++y, xL += hp.dxl, xR += hp.dxr, zL += hp.dzl, pwL += hp.dpwl) {
                        if (y != hp.ys) { sr += hp.ds[0]; tr += hp.dt[0]; }
                        if (!check_scanline_env(xL, xR, zL, pwL, sr, tr)) { all_safe = false; break; }
                    }
                }
            }
            if (all_safe) {
                envelope_ok = true;
                envelope_general = hasColors || fctx.comp != 0 || fctx.alpha_factor != 256 ||
                                   u0.sampler.wrapper != 1 || u0.sampler.blend != 0;
                ++backup_policy.envelope_skips;
            }
        }
    }

    if (envelope_ok && g_queue_batch.can_record()) {
        float qPubSl[4] = {0, 0, 0, 0}, qPubTl[4] = {0, 0, 0, 0};
        bool qPubAny = false;
        uint64_t active_halves = 0;
        for (size_t pi = 0; pi < plans.size(); ++pi) {
            const RasterTri& p = plans[pi];
            for (int h = 0; h < 2; ++h) {
                const RasterHalf& hp = p.h[h];
                if (!hp.on) continue;
                qPubSl[0] = hp.sl[0]; qPubTl[0] = hp.tl[0];
                qPubAny = true;
                ++active_halves;
            }
        }
        MipPotPlan mp;
        mp.raw_pixels = rasterArr->int_data();
        mp.raw_depths = depthArr->short_data();
        mp.cw = cw; mp.cl = cl; mp.cr = cr;
        mp.oy_vy = oy + vy;
        mp.r_base = int64_t(oy + vy) * cw + ox + vx;
        mp.usesDepth = (usesDepth != 0);
        mp.has_dw = (usesDepthWrite != 0);
        mp.has_colors = hasColors;
        mp.comp = fctx.comp;
        mp.alpha_factor = fctx.alpha_factor;
        mp.general_mode = envelope_general;
        mp.defColor = defColor;
        mp.active_halves = active_halves;
        mp.est_bbox_pixels = (drawX0 < drawX1 && drawY0 < drawY1)
            ? int64_t(drawY1 - drawY0) * int64_t(drawX1 - drawX0) : 0;
        mp.batch = fctx.batch;
        mp.plans = std::move(plans);
        g_queue_batch.push_mippot(std::move(mp));
        fused_site(17);
        if (hasTex) {
            Value* cs = m3g_texture238::stat(gcid, 4, "curS", "[F");
            Value* ctf = m3g_texture238::stat(gcid, 5, "curT", "[F");
            ArrayStorage* csa = cs ? m3g_array(cs->ref, "[F", size_t(units)) : nullptr;
            ArrayStorage* cta = ctf ? m3g_array(ctf->ref, "[F", size_t(units)) : nullptr;
            for (int u = 0; u < units; ++u) {
                if (slArr) put(slArr, size_t(u), shadow.sl[u]);
                if (tlArr) put(tlArr, size_t(u), shadow.tl[u]);
                if (shadow.tex_any) {
                    if (csa) put(csa, size_t(u), shadow.cur_s[u]);
                    if (cta) put(cta, size_t(u), shadow.cur_t[u]);
                } else if (qPubAny) {
                    if (csa) put(csa, size_t(u), qPubSl[u]);
                    if (cta) put(cta, size_t(u), qPubTl[u]);
                }
            }
        }
        if (shadow.delta_any) {
            Value* f = m3g_field(g, "deltaA", "I"); if (f) f->i = shadow.delta[0];
            f = m3g_field(g, "deltaR", "I"); if (f) f->i = shadow.delta[1];
            f = m3g_field(g, "deltaG", "I"); if (f) f->i = shadow.delta[2];
            f = m3g_field(g, "deltaB", "I"); if (f) f->i = shadow.delta[3];
        }
        return true;
    }
    if (g_queue_batch.recording) g_queue_batch.flush();

    RasterSnap snap;
    snap.x0 = cl; snap.y0 = drawY0; snap.rows = drawY1 - drawY0; snap.cols = cr - cl;
    snap.first_index = size_t(firstIndex);
    snap.has_depth = usesDepthWrite;
    snap.paint = paintStat->i;
    for (int u = 0; u < units; ++u) { snap.cur_s[u] = curS0[u]; snap.cur_t[u] = curT0[u]; }
    for (int u = 0; u < units; ++u) { snap.sl[u] = sl0[u]; snap.tl[u] = tl0[u]; }
    snap.delta[0] = dA0; snap.delta[1] = dR0; snap.delta[2] = dG0; snap.delta[3] = dB0;
    // Row-level (only-touched-cells) rollback: no rectangle copy at all; the commit
    // loop records the exact cells it overwrites, so cost tracks triangle area.
    if (fctx.valid && backup_policy.row_undo) {
        snap.use_undo = true;
        snap.undo.reset(firstIndex, usesDepthWrite != 0);
        fctx.undo = &snap.undo;
    }
    {
        const bool tight = backup_policy.packed && backup_policy.tight_reuse;
        bool skip_backup = dry_ok || envelope_ok || snap.use_undo;
        if (skip_backup) {
            snap.rows = 0; snap.cols = 0;
        } else if (tight) {
            if (m3g_float_rounding::plain && drawX0 >= drawX1) {
                snap.rows = 0; snap.cols = 0;
                skip_backup = true;
                if (backup_policy.observing) ++backup_policy.empty_skips;
            } else if (drawX0 < drawX1) {
                const int bx0 = m3g_float_rounding::plain ? drawX0 : jmax242(cl, drawX0 - 1);
                const int bx1 = m3g_float_rounding::plain ? drawX1 : jmin242(cr, drawX1 + 1);
                snap.x0 = bx0;
                snap.cols = bx1 - bx0;
                snap.first_index = size_t(rowBase + int64_t(drawY0) * cw + bx0);
            }
        }
        if (!skip_backup) {
            const int64_t backup_rect = int64_t(snap.rows) * int64_t(snap.cols);
            const int32_t* src = static_cast<const ArrayStorage*>(rasterArr)->int_data();
            const int16_t* dep = static_cast<const ArrayStorage*>(depthArr)->short_data();
            bool reused = false;
            const bool packed = tight
                ? snap.packed.capture_pooled(m3g_a2_backup::shared_pool(), src, dep,
                                             snap.first_index, cw, snap.rows, snap.cols,
                                             snap.has_depth, reused)
                : (backup_policy.packed &&
                   snap.packed.capture(src, dep, snap.first_index, cw, snap.rows, snap.cols,
                                       snap.has_depth));
            if (!packed) {
#if defined(J2ME_HOST_VITA)
                if (backup_policy.packed) {
                    // On Vita (-fno-exceptions), a failed nothrow allocation means
                    // heap exhaustion: decline cleanly to Java instead of aborting.
                    if (backup_policy.observing) ++backup_policy.allocation_failures;
                    return false;
                }
#endif
                // Keep the reference route (and HOST null-injection contract).
                snap.px.resize(size_t(backup_rect));
                for (int r = 0; r < snap.rows; ++r) {
                    const int64_t base = rowBase + int64_t(snap.y0 + r) * cw + snap.x0;
                    for (int c = 0; c < snap.cols; ++c) {
                        snap.px[size_t(r) * size_t(snap.cols) + size_t(c)] = src[base + c];
                        if (snap.has_depth) snap.dep.push_back(dep[base + c]);
                    }
                }
            }
            if (backup_policy.observing) {
                if (packed) {
                    ++backup_policy.packed_captures;
                    if (reused) ++backup_policy.pool_reuses;
                } else {
                    ++backup_policy.legacy_captures;
                    if (backup_policy.packed) ++backup_policy.allocation_failures;
                }
                backup_policy.color_bytes += uint64_t(backup_rect) * sizeof(*src);
                if (snap.has_depth) backup_policy.depth_bytes += uint64_t(backup_rect) * sizeof(*dep);
            }
        }
    }

    bool ok = true;
    float lastPubSl[4] = {0, 0, 0, 0}, lastPubTl[4] = {0, 0, 0, 0};
    bool lastPubAny = false;   // mirrors the per-half curS/curT publish the old route leaves behind
    bool parallel_mip_done = false;
#if defined(J2ME_P7_WORKER_H)
    if (envelope_ok && parallel_raster_enabled && p7::pool().enabled() && !r4::state.active &&
        !m3g_row240::stats.p1b.enabled && !diag_probe::enabled() &&
        drawX0 < drawX1 && int64_t(drawY1 - drawY0) * int64_t(drawX1 - drawX0) >= 2560) {
        MipPotPlan mp;
        mp.raw_pixels = rasterArr->int_data();
        mp.raw_depths = depthArr->short_data();
        mp.cw = cw; mp.cl = cl; mp.cr = cr;
        mp.oy_vy = oy + vy;
        mp.r_base = int64_t(oy + vy) * cw + ox + vx;
        mp.usesDepth = (usesDepth != 0);
        mp.has_dw = (usesDepthWrite != 0);
        mp.has_colors = hasColors;
        mp.comp = fctx.comp;
        mp.alpha_factor = fctx.alpha_factor;
        mp.general_mode = envelope_general;
        mp.defColor = defColor;
        mp.batch = fctx.batch;
        uint64_t active_halves = 0;
        for (size_t pi = 0; pi < plans.size(); ++pi) {
            const RasterTri& p = plans[pi];
            for (int h = 0; h < 2; ++h) {
                const RasterHalf& hp = p.h[h];
                if (!hp.on) continue;
                lastPubSl[0] = hp.sl[0]; lastPubTl[0] = hp.tl[0];
                lastPubAny = true;
                ++active_halves;
            }
        }
        mp.active_halves = active_halves;
        mp.plans = std::move(plans);
        m3g_row240::m3g_half_fused::BandStats bstats[3]{};
        p7::pool().parallel_3way([&](int band) {
            exec_mippot_plan(mp, band, 3, drawY0, bstats[band]);
        });
        plans = std::move(mp.plans);
        const bool has_dw = mp.has_dw;
        auto& rstats = m3g_row240::stats;
        uint64_t best_seq = 0;
        uint32_t best_p = uint32_t(paintStat->i);
        uint64_t tot_px = 0, tot_cwn = 0, tot_dr = 0;
        for (int b = 0; b < 3; ++b) {
            const auto& bs = bstats[b];
            tot_px += bs.px; tot_cwn += bs.cwn; tot_dr += bs.dr;
            if (bs.max_count > rstats.max_pixels) rstats.max_pixels = bs.max_count;
            m3g_row240::m3g_half_fused::chunk_groups += bs.groups;
            m3g_row240::m3g_half_fused::chunk_visits += bs.visits;
            m3g_row240::m3g_half_fused::chunk_fast_groups += bs.fast_groups;
            m3g_row240::m3g_half_fused::chunk_fast_visits += bs.fast_visits;
            m3g_row240::m3g_half_fused::chunk_fast_zrejects += bs.fast_zrej;
            m3g_row240::m3g_half_fused::neon_chunks += bs.neon_c;
            if (bs.last_write_seq > best_seq) { best_seq = bs.last_write_seq; best_p = bs.last_p; }
        }
        if (best_seq > 0) *paintStat = Value::of_i(int_bits(best_p));
        rstats.attempts += active_halves;
        rstats.calls += active_halves;
        rstats.pixels += tot_px;
        rstats.texture_samples += tot_cwn;
        rstats.mip_samples += tot_cwn;
        rstats.depth_rejects += tot_dr;
        rstats.color_writes += tot_cwn;
        if (has_dw) rstats.depth_writes += tot_cwn;
        m3g_row240::m3g_half_fused::span_slots += tot_px;
        m3g_row240::m3g_half_fused::commit_slots += tot_px;
        m3g_row240::m3g_half_fused::halves += active_halves;
        m3g_row240::m3g_half_fused::direct_halves += active_halves;
        VMS_RS(g_m3g_native_pixels) += tot_cwn;
        ++parallel_mip_draws;
        parallel_mip_done = true;
    }
#endif
    for (size_t pi = 0; !parallel_mip_done && pi < plans.size() && ok; ++pi) {
        const RasterTri& p = plans[pi];
        ArrayStorage* va = nullptr;   // the old route's v[12] scratch, fetched lazily
        bool tri_published = false;   // per-triangle statics published for the old route
        // Publish exactly the per-triangle block the original loop ran at
        // triangle entry; returns false when v[12] is missing (old: abort).
        auto publish_tri = [&]() {
            if (tri_published) return va != nullptr;
            tri_published = true;
            if (hasTex) {                                                 // Java 1012-1064 sets
                stat_array(cid, 6, "stepS", p.ss, units);                 // these statics per triangle
                stat_array(cid, 7, "stepT", p.ts, units);
                stat_array(cid, 8, "sStepX", p.sx, units);
                stat_array(cid, 9, "tStepX", p.tx, units);
                stat_array(cid, 10, "sStepY", p.sy, units);
                stat_array(cid, 11, "tStepY", p.ty, units);
                stat_float(cid, 2, "dwdx", p.dwdx);
                stat_float(cid, 3, "dwdy", p.dwdy);
            }
            if (hasColors) {                                              // Java 1105-1107
                Value* f = nullptr;
                f = m3g_field(g, "aStepX", "F"); if (f) f->i = f_bits(p.aX);
                f = m3g_field(g, "rStepX", "F"); if (f) f->i = f_bits(p.rX);
                f = m3g_field(g, "gStepX", "F"); if (f) f->i = f_bits(p.gX);
                f = m3g_field(g, "bStepX", "F"); if (f) f->i = f_bits(p.bX);
                f = m3g_field(g, "aStepY", "F"); if (f) f->i = f_bits(p.aY);
                f = m3g_field(g, "rStepY", "F"); if (f) f->i = f_bits(p.rY);
                f = m3g_field(g, "gStepY", "F"); if (f) f->i = f_bits(p.gY);
                f = m3g_field(g, "bStepY", "F"); if (f) f->i = f_bits(p.bY);
            }
            va = m3g_array(m3g_ref(p.triRef, "v", "[F"), "[F", 12);
            return va != nullptr;
        };
        // Fused-ON: publish lazily only when a half actually falls back.
        // Fused-OFF: publish at triangle entry, the original order.
        if (!fctx.valid && !publish_tri()) { ok = false; break; }

        for (int h = 0; h < 2 && ok; ++h) {
            const RasterHalf& hp = p.h[h];
            if (!hp.on) continue;
            if (hasTex) for (int u = 0; u < units; ++u) { lastPubSl[u] = hp.sl[u]; lastPubTl[u] = hp.tl[u]; }
            lastPubAny = true;   // old route publishes curS/curT=hp.sl/tl per half

            m3g_row240::HalfIn hin;
            hin.y_start = hp.ys; hin.y_end = hp.ye;
            hin.def_color = defColor;
            hin.flags = (hasColors ? 1 : 0) | (hasTex ? 2 : 0) |
                        (usesDepthWrite ? 4 : 0) | 8 | (doDither ? 16 : 0) |
                        (fogRef ? 32 : 0);
            hin.alpha_threshold = alphaThreshold;
            hin.uses_depth = usesDepth ? 1 : 0;
            hin.perspective = perspective ? 1 : 0;
            hin.has_colors = hasColors ? 1 : 0;
            hin.has_texture = hasTex ? 1 : 0;
            hin.fog_rb = fogRB; hin.fog_g = fogG; hin.fog_mode = fogMode;
            hin.z_step = p.z_step; hin.pw_step = p.pw_step;
            hin.depth_offset = p.depth_offset;
            hin.dxl_dy = hp.dxl; hin.dxr_dy = hp.dxr;
            hin.dzl_dy = hp.dzl; hin.dpwl_dy = hp.dpwl;
            hin.xl = hp.xl; hin.xr = hp.xr; hin.zl = hp.zl; hin.pwl = hp.pwl;
            hin.fog_far_norm = fogFarNorm; hin.inv_fog_div = invFogDiv;
            hin.fog_density = fogRef ? fogDensity : 0.0f;

            if (fctx.valid) {
                const int fr = fused_draw_half(g, cid, p.triRef, hin, p, hp, fctx);
                if (fr == 1) continue;
                if (fr < 0) { ok = false; break; }   // post-probe decline: roll back
                if (snap.use_undo) { ok = false; break; } // draw_half cannot record into UndoLog
                ++m3g_row240::m3g_half_fused::batch_fallbacks;  // pre-probe: old route below
                if (!publish_tri()) { ok = false; break; }
            }
            if (hasTex) {
                stat_array(cid, 4, "curS", hp.sl, units);             // overwritten per row, kept finite
                stat_array(cid, 5, "curT", hp.tl, units);
                for (int u = 0; u < units; ++u) { put(slArr, size_t(u), hp.sl[u]); put(tlArr, size_t(u), hp.tl[u]); }
                stat_array(cid, 6, "stepS", p.ss, units);
                stat_array(cid, 7, "stepT", p.ts, units);
                stat_array(cid, 8, "sStepX", p.sx, units);
                stat_array(cid, 9, "tStepX", p.tx, units);
                stat_array(cid, 10, "sStepY", p.sy, units);
                stat_array(cid, 11, "tStepY", p.ty, units);
                Value* ds = m3g_field(g, "dsL_dy", "[F");
                Value* dt = m3g_field(g, "dtL_dy", "[F");
                ArrayStorage* dsa = ds ? m3g_array(ds->ref, "[F", size_t(units)) : nullptr;
                ArrayStorage* dta = dt ? m3g_array(dt->ref, "[F", size_t(units)) : nullptr;
                if (!dsa || !dta) { ok = false; break; }
                for (int u = 0; u < units; ++u) { put(dsa, size_t(u), hp.ds[u]); put(dta, size_t(u), hp.dt[u]); }
            }

            // draw_half reads the Java screen-space anchor from v[0],v[1].
            put(va, 0, p.ax); put(va, 1, p.ay);
            const bool drew = m3g_row240::draw_half(g, cid, p.triRef, hin);
            put(va, 0, p.v0); put(va, 1, p.v1);
            if (!drew) { ok = false; }
        }
    }
    fused_site(17);  // draw loop completed (accepted or rolled back)
    if (ok && snap.use_undo) {
        backup_policy.undo_cells += snap.undo.cells();
        snap.undo.finish();
    }

    if (!ok) {                                                        // rollback, no pixel survives
        int32_t* dst = rasterArr->int_data();
        int16_t* ddst = depthArr->short_data();
        // A clean dry sweep claims the real pass cannot decline.  If it ever does,
        // the rollback window was skipped: surface it instead of failing silently.
        if (dry_ok) { ++backup_policy.dry_rejects; fused_site(23); }
        if (snap.use_undo) {
            ++backup_policy.undo_rollbacks;
            backup_policy.undo_cells += snap.undo.cells();
            snap.undo.restore(dst, ddst);
            snap.undo.finish();
        }
        if (snap.rows > 0 && snap.cols > 0) {
            if (snap.packed) {
                snap.packed.restore(dst, ddst, snap.first_index, cw, snap.rows, snap.cols, snap.has_depth);
            } else {
                for (int r = 0; r < snap.rows; ++r) {
                    const int64_t base = rowBase + int64_t(snap.y0 + r) * cw + snap.x0;
                    for (int c = 0; c < snap.cols; ++c) {
                        dst[base + c] = snap.px[size_t(r) * size_t(snap.cols) + size_t(c)];
                        if (snap.has_depth) ddst[base + c] = snap.dep[size_t(r) * size_t(snap.cols) + size_t(c)];
                    }
                }
            }
        }
        if (backup_policy.observing) ++backup_policy.rollbacks;
        paintStat->i = snap.paint;
        for (int u = 0; u < units; ++u) {
            Value* cs = m3g_texture238::stat(gcid, 4, "curS", "[F");
            Value* ctf = m3g_texture238::stat(gcid, 5, "curT", "[F");
            ArrayStorage* csa = cs ? m3g_array(cs->ref, "[F", size_t(units)) : nullptr;
            ArrayStorage* cta = ctf ? m3g_array(ctf->ref, "[F", size_t(units)) : nullptr;
            if (csa) put(csa, size_t(u), snap.cur_s[u]);
            if (cta) put(cta, size_t(u), snap.cur_t[u]);
            if (slArr) put(slArr, size_t(u), snap.sl[u]);
            if (tlArr) put(tlArr, size_t(u), snap.tl[u]);
        }
        Value* f = m3g_field(g, "deltaA", "I"); if (f) f->i = snap.delta[0];
        f = m3g_field(g, "deltaR", "I"); if (f) f->i = snap.delta[1];
        f = m3g_field(g, "deltaG", "I"); if (f) f->i = snap.delta[2];
        f = m3g_field(g, "deltaB", "I"); if (f) f->i = snap.delta[3];
        return false;
    }

    // Java's post-loop state: sL/tL advanced over every row, curS/curT after
    // the last surviving pixel, delta* after the last surviving row.
    if (hasTex) {
        Value* cs = m3g_texture238::stat(gcid, 4, "curS", "[F");
        Value* ctf = m3g_texture238::stat(gcid, 5, "curT", "[F");
        ArrayStorage* csa = cs ? m3g_array(cs->ref, "[F", size_t(units)) : nullptr;
        ArrayStorage* cta = ctf ? m3g_array(ctf->ref, "[F", size_t(units)) : nullptr;
        for (int u = 0; u < units; ++u) {
            if (slArr) put(slArr, size_t(u), shadow.sl[u]);
            if (tlArr) put(tlArr, size_t(u), shadow.tl[u]);
            if (shadow.tex_any) {
                if (csa) put(csa, size_t(u), shadow.cur_s[u]);
                if (cta) put(cta, size_t(u), shadow.cur_t[u]);
            } else if (fctx.valid && lastPubAny) {
                // Old route re-publishes curS/curT=hp.sl/tl per half even when
                // no pixel survives; fused skips the publish, so leave the
                // last half's row-start values behind identically.
                if (csa) put(csa, size_t(u), lastPubSl[u]);
                if (cta) put(cta, size_t(u), lastPubTl[u]);
            }
        }
    }
    if (shadow.delta_any) {
        Value* f = m3g_field(g, "deltaA", "I"); if (f) f->i = shadow.delta[0];
        f = m3g_field(g, "deltaR", "I"); if (f) f->i = shadow.delta[1];
        f = m3g_field(g, "deltaG", "I"); if (f) f->i = shadow.delta[2];
        f = m3g_field(g, "deltaB", "I"); if (f) f->i = shadow.delta[3];
    }
    return true;
}

// Bridge-side wrapper: run the A1 assembly, then the A2 raster.  The 21-arg
// run() entry stays byte-compatible with the A1 host harness.
static bool run_raster(int cid, int vr, int tr, int material, int shade,
                       bool twoSide, bool local, int eye, int norm, int matrix,
                       int lights, int lp, int ld, int scope, int tris,
                       int renderable, int cull, int vb, bool clockwise,
                       bool perspective, bool aa, int appearance, int gfx) {
    last_raster_done = false;
    const bool try_direct = VMS_RS(g_m3g_row240_enabled);
    std::vector<EmittedTri> unsorted;
    bool hasColors = false;
    if (!run_core(cid, vr, tr, material, shade, twoSide, local, eye, norm, matrix,
                  lights, lp, ld, scope, tris, renderable, cull, vb, clockwise,
                  perspective, aa, !try_direct, try_direct ? &unsorted : nullptr, &hasColors))
        return false;
    if (!try_direct) { ++raster_declines; return true; }
    const int count = int(unsorted.size());
    ++raster_attempts;
    if (count <= 0) { ++raster_draws; last_raster_done = true; return true; }
    Value* poolStat = m3g_texture238::stat(cid, 20, "result",
                                           "[Ljavax/microedition/m3g/Triangle;");
    ArrayStorage* pool = poolStat ? m3g_array(poolStat->ref,
                                              "[Ljavax/microedition/m3g/Triangle;",
                                              size_t(count)) : nullptr;
    ArrayStorage* texc = m3g_array(tr, "[[F", 1);
    const int gcid = m3g_texture238::class_id("javax/microedition/m3g/Graphics3D");
    Value* unitsStat = gcid >= 0 ? m3g_texture238::stat(gcid, 0, "ACTIVE_TEXTURE_UNITS", "B") : nullptr;
    int defColor = 0;
    if (!pool || !texc || !unitsStat ||
        !m3g_int(vb, "defaultColor", "I", defColor)) {
        if (poolStat && pool)
            (void)materialize_emitted_to_pool(cid, poolStat->ref, pool, unsorted, texc && texc->get(0).ref != 0, hasColors, unitsStat ? unitsStat->i : 0);
        ++raster_declines;
        return true;
    }
    const bool hasTex = texc->get(0).ref != 0;
    const int units = unitsStat->i;

    // Wave 3 P0 fix: exact stable descending sort on sortZ matching Triangle.sortFrontToBack
    // (array[j].sortZ < tri.sortZ -> largest sortZ first for Early-Z!) with persistent scratch
    // buffers and O(N log N) std::stable_sort when all sortZ values are non-NaN.
    const size_t ucount = size_t(count);
    static std::vector<int> s_order;
    static std::vector<EmittedTri> s_sorted;
    s_order.resize(ucount);
    bool all_non_nan = true;
    for (int i = 0; i < count; ++i) {
        s_order[size_t(i)] = i;
        if (std::isnan(unsorted[size_t(i)].sortZ)) all_non_nan = false;
    }
    if (all_non_nan && count > 24) {
        std::stable_sort(s_order.begin(), s_order.end(), [&](int a, int b) {
            return unsorted[size_t(a)].sortZ > unsorted[size_t(b)].sortZ;
        });
    } else {
        for (int i = 1; i < count; ++i) {
            const int keyIdx = s_order[size_t(i)];
            const float keyZ = unsorted[size_t(keyIdx)].sortZ;
            int j = i - 1;
            while (j >= 0 && unsorted[size_t(s_order[size_t(j)])].sortZ < keyZ) {
                s_order[size_t(j + 1)] = s_order[size_t(j)];
                --j;
            }
            s_order[size_t(j + 1)] = keyIdx;
        }
    }
    s_sorted.resize(ucount);
    for (int i = 0; i < count; ++i) s_sorted[size_t(i)] = unsorted[size_t(s_order[size_t(i)])];

    if (raster(cid, gfx, appearance, tr, vb, pool, count, hasTex, perspective,
               units, defColor, s_sorted.data(), hasColors)) {
        ++raster_draws;
        last_raster_done = true;
        return true;
    }

    // Fallback when direct raster declined (e.g. fctx.valid==false or Java raster needed):
    // materialize exact Triangle.result[] pool and retry non-direct raster once before Java fallback.
    m3g_assembly242::emitted -= size_t(count);
    --VMS_RS(g_m3g_native_sorts);
    if (!materialize_emitted_to_pool(cid, poolStat->ref, pool, unsorted, hasTex, hasColors, units))
        return false;
    if (raster(cid, gfx, appearance, tr, vb, pool, count, hasTex, perspective,
               units, defColor)) {
        ++raster_draws;
        last_raster_done = true;
    } else {
        ++raster_declines;
    }
    return true;
}
#endif  // J2ME_M3G_ROW240_H

static void report() {
    log_line("M3GSUBMESH242 schema=1 enabled=" + std::to_string(enabled()) +
             " calls=" + std::to_string(calls) +
             " triangles=" + std::to_string(triangles) +
             " culled=" + std::to_string(culled) +
             " declines=" + std::to_string(declines) +
             " pool_short=" + std::to_string(pool_short) +
             " near_clip=" + std::to_string(near_clip) +
             " raster_attempts=" + std::to_string(raster_attempts) +
             " raster_draws=" + std::to_string(raster_draws) +
             " raster_declines=" + std::to_string(raster_declines) +
             " max_texture_units=4 aa=0 near_clip=0 scope=process_cumulative");
#if defined(J2ME_M3G_ROW240_H)
    // Shared fused ledger (bridge + batch callers) lives in m3g_half_fused;
    // ctx_* histogram below is batch-path specific and stays in this header.
    log_line("M3GFUSED schema=1 enabled=" + std::to_string(VMS_RS(g_m3g_half_fused_enabled)) +
             " halves=" + std::to_string(m3g_row240::m3g_half_fused::halves) +
             " fallbacks=" + std::to_string(m3g_row240::m3g_half_fused::fallbacks) +
             " batch_fallbacks=" + std::to_string(m3g_row240::m3g_half_fused::batch_fallbacks) +
             " declines=" + std::to_string(m3g_row240::m3g_half_fused::declines) +
             " span_slots=" + std::to_string(m3g_row240::m3g_half_fused::span_slots) +
             " commit_slots=" + std::to_string(m3g_row240::m3g_half_fused::commit_slots) +
             " ctx_ok=" + std::to_string(fused_ctx_site[0]) +
             " ctx_fail=" + [&]{ std::string s; for (int i = 1; i < 24; ++i) if (fused_ctx_site[i]) { s += std::to_string(i) + ":" + std::to_string(fused_ctx_site[i]) + ","; } return s.empty() ? std::string("-") : s; }() +
             " ctx_reason=" + [&]{ std::string s; for (int i = 0; i < 4; ++i) if (fused_ctx_reason[i]) { s += std::to_string(i) + ":" + std::to_string(fused_ctx_reason[i]) + ","; } return s.empty() ? std::string("-") : s; }() +
             " dryrun=" + std::to_string(backup_policy.dryrun) +
             " dry_skips=" + std::to_string(backup_policy.dry_skips) +
             " dry_rejects=" + std::to_string(backup_policy.dry_rejects) +
             " row_undo=" + std::to_string(backup_policy.row_undo) +
             " undo_cells=" + std::to_string(backup_policy.undo_cells) +
             " undo_rollbacks=" + std::to_string(backup_policy.undo_rollbacks) +
             " backup_color_bytes=" + std::to_string(backup_policy.color_bytes) +
             " backup_depth_bytes=" + std::to_string(backup_policy.depth_bytes) +
             " scope=process_cumulative");
#endif
}
}
