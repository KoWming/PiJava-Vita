#pragma once
// SPDX-License-Identifier: GPL-3.0-or-later
// Batch 4 native M3G frontend intrinsics for frozen Java M3G classes:
//   16: Graphics3D.clear(Background)V
//   17: Graphics3D.renderSprite(Sprite3D, Transform, int)V
//   18: Graphics3D.queueNode(Node, Transform, int)V
//   19: Graphics3D.renderSubmesh(VertexBuffer, IndexBuffer, Appearance, Transform, int, int)V
//
// Zero changes to the 278 frozen .class files or J2S5 format. Every intrinsic
// checks exact runtime classes and preconditions before mutating target state
// and falls back transparently to the original Java bytecode on any rare/custom
// case, allocation need, R4 mode, or reference toggle.
#include "vm_rs_fallback.h"
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace m3g_batch4 {

inline bool clear_enabled = false;
inline bool frontend_enabled = false;
// Batch 5 (APP 00.64): independent switches for leaf intrinsics & scene graph.
inline bool leaf5_enabled = false;
inline bool scene5_enabled = false;
// P1 (APP 00.79): lit submesh frontend + Light-bearing positionLights.
inline bool lit5_enabled = true;
// P1 (APP 00.81): native Group.pick raycast + AABB mesh reject.
inline bool pick_enabled = true;
// P1 (APP 00.83): native Object3D.animate(int) scene-graph & keyframe evaluator.
inline bool animate_enabled = true;

struct Stats {
    uint64_t clear_hits = 0, clear_fallbacks = 0;
    uint64_t sprite_hits = 0, sprite_fallbacks = 0;
    uint64_t queue_hits = 0, queue_fallbacks = 0;
    uint64_t submesh_hits = 0, submesh_fallbacks = 0;
    uint64_t lit_submesh_hits = 0;
    uint64_t cull_short_hits = 0;
    uint64_t aabb_cull_hits = 0;
    // Batch 5 process-cumulative counters (not serialized)
    uint64_t vector_hits = 0, vector_fallbacks = 0;
    uint64_t vec_indexof_hits = 0;
    uint64_t group_hits = 0, group_fallbacks = 0;
    uint64_t transform_hits = 0, transform_fallbacks = 0;
    uint64_t transformable_hits = 0, transformable_fallbacks = 0;
    uint64_t lights_hits = 0, lights_fallbacks = 0, lights_added = 0;
    uint64_t flush_hits = 0, flush_fallbacks = 0;
    uint64_t morph_hits = 0, morph_blends = 0;
    uint64_t skin_hits = 0, skin_blends = 0;
    uint64_t find_hits = 0, find_fallbacks = 0;
    uint64_t pick_hits = 0, pick_fallbacks = 0, pick_aabb_culls = 0;
    uint64_t animate_hits = 0, animate_fallbacks = 0, animate_tracks = 0;
    uint64_t va_hits = 0, cam_dirty_hits = 0;
    uint64_t node_tr_hits = 0, node_tr_fallbacks = 0, depth_clear_skips = 0;
};
inline Stats stats;
// P0 (00.76): refill Vita audio ring between native M3G submeshes while an
// audio voice is active so 50-80 ms 3D paints do not starve the 64 ms sink.
// Always runs on the VM thread outside NativeScope; zero cost when idle.
inline bool audio_pump_after_submesh = true;
inline uint64_t audio_m3g_pumps = 0;

// Wall time spent inside the native frontend entries (clear/sprite/queue/submesh),
// including the native raster they trigger. Diagnostic only: it never changes
// control flow and is process-cumulative like the counters above.
inline uint64_t native_us_total = 0;
inline int64_t native_now_us() {
    using namespace std::chrono;
    return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}
struct NativeScope {
    int64_t start_us = 0;
    NativeScope() : start_us(native_now_us()) {}
    ~NativeScope() { native_us_total += uint64_t(native_now_us() - start_us); }
};

enum Batch5Class : uint8_t {
    B5None = 0,
    B5Vector = 1,
    B5Group = 2,
    B5Transform = 3,
    B5Graphics3D = 4,
    B5Arrays = 5,
    B5Mesh242 = 6,
    B5Trusted = 7,
    B5Object3D = 8,
};

// Pin exact bundled class SHA-256 at class load so Batch 5 leaf & scene
// intrinsics never trust custom/modified classes and skip per-call field
// name lookups. Non-serialized metadata rebuilt automatically at class load.
static void bind_batch5_layout(int cid, const std::vector<uint8_t>& bytes) {
    if (cid < 0 || size_t(cid) >= VMS_CL(g_classes).size()) return;
    auto& c = VMS_CL(g_classes)[size_t(cid)];
    c.batch5_class = B5None;
    c.batch5_slot0 = -1;
    c.batch5_slot1 = -1;
    c.batch5_slot2 = -1;
    if (c.name == "java/util/Vector") {
        if (rms_jar_identity(bytes.data(), bytes.size()) !=
            "fcce05aab9539bb72778179880b2328c18960f6c246225347c9bdd9e4f7ba2ea") return;
        auto* data_f = find_field(cid, "elementData", "[Ljava/lang/Object;");
        auto* cnt_f = find_field(cid, "elementCount", "I");
        if (!data_f || !cnt_f || data_f->is_static || cnt_f->is_static) return;
        c.batch5_slot0 = data_f->slot;
        c.batch5_slot1 = cnt_f->slot;
        c.batch5_class = B5Vector;
    } else if (c.name == "javax/microedition/m3g/Group") {
        if (rms_jar_identity(bytes.data(), bytes.size()) !=
            "d1282e225fc24819913fec67720e9dd34b651065ca3432bff2754f1d05cdcc4b") return;
        auto* first_f = find_field(cid, "firstChild", "Ljavax/microedition/m3g/Node;");
        auto* right_f = find_field(cid, "right", "Ljavax/microedition/m3g/Node;");
        if (!first_f || !right_f || first_f->is_static || right_f->is_static) return;
        c.batch5_slot0 = first_f->slot;
        c.batch5_slot1 = right_f->slot;
        c.batch5_class = B5Group;
    } else if (c.name == "javax/microedition/m3g/Transform") {
        if (rms_jar_identity(bytes.data(), bytes.size()) !=
            "1d3c80069e09050a6dbde622e8550f7f713d9bd5dfa23c7c7cb1766ca690043b") return;
        auto* mat_f = find_field(cid, "matrix", "[F");
        auto* manip_f = find_field(cid, "manipulationMatrix", "[F");
        auto* scr_f = find_field(cid, "scratch", "[F");
        if (!mat_f || mat_f->is_static) return;
        c.batch5_slot0 = mat_f->slot;
        if (manip_f && !manip_f->is_static) c.batch5_slot1 = manip_f->slot;
        if (scr_f && !scr_f->is_static) c.batch5_slot2 = scr_f->slot;
        c.batch5_class = B5Transform;
    } else if (c.name == "javax/microedition/m3g/Graphics3D") {
        if (rms_jar_identity(bytes.data(), bytes.size()) !=
            "93f006ec552a628b0bb0f2f8d60fb614857b9e7114cd30a2b16cb43f4c2b45cc") return;
        c.batch5_class = B5Graphics3D;
    } else if (c.name == "javax/microedition/m3g/M3GArrays") {
        if (rms_jar_identity(bytes.data(), bytes.size()) !=
            "6282aa5cbcd455ba3cc3bfe697af1e7749d8b009af0ee1946b13b54a7a16343e") return;
        c.batch5_class = B5Arrays;
    } else if (c.name == "javax/microedition/m3g/M3GMesh242") {
        if (rms_jar_identity(bytes.data(), bytes.size()) !=
            "8fe55f8baa246aa6ae989c33ecc34f21b1ae2230aa30d2c71d46d3dffc1e4efd") return;
        c.batch5_class = B5Mesh242;
    } else if (c.name == "javax/microedition/m3g/Object3D") {
        if (rms_jar_identity(bytes.data(), bytes.size()) !=
            "7c5adfdd2dfea46222aeff2ab7bfdeb4599b3ea0b77b5c5a0115a0164bb684a8") return;
        auto* uid_f = find_field(cid, "userID", "I");
        auto* refs_f = find_field(cid, "curReferences", "Ljavax/microedition/m3g/M3GVector;");
        auto* anim_f = find_field(cid, "animationTracks", "Ljavax/microedition/m3g/M3GVector;");
        if (!uid_f || !refs_f || uid_f->is_static || refs_f->is_static) return;
        c.batch5_slot0 = uid_f->slot;
        c.batch5_slot1 = refs_f->slot;
        if (anim_f && !anim_f->is_static) c.batch5_slot2 = anim_f->slot;
        c.batch5_class = B5Object3D;
    } else {
        // Dependencies whose Java methods/field layouts the new scene paths
        // replace. A matching name without matching loaded bytes is not proof.
        static constexpr const char* pins[][2] = {
            {"javax/microedition/m3g/M3GMath", "6c3ae8f8fbf4cf2f1c30cd47ab3a469c45eb5c1117ac7b2674eb210797e82100"},
            {"javax/microedition/m3g/MorphingMesh", "b4ad067d22f76b2aa6c87ad4e662261ce93189e883751ed4ab6b3b9ffdf8444f"},
            {"javax/microedition/m3g/VertexArray", "22b95ad6bfa568c32649e8e573652e699e0f14269af0db9f373f8a1dceb11036"},
            {"javax/microedition/m3g/VertexBuffer", "e342afbba0d582ad3a37ea481937194e2094129042921b5d283c7319584d4c78"},
            {"javax/microedition/m3g/Node", "513cf23d96ea19112479ae74063369cf28e505e17fd5e46469dc88563abce10b"},
            {"javax/microedition/m3g/World", "39887fd97eceec2a92724b3801bc3f67986ae4fd4bcbb470b96537e62881bdeb"},
            {"javax/microedition/m3g/Mesh", "c56d788c71b8e5fb75ad603bc7694825ed08038f83bb0278af539098f99075a9"},
            {"javax/microedition/m3g/SkinnedMesh", "69b25e15b857d7fa83067ae1d19e5fb6c26c6a5c2a020ced0c6d34e044e943f0"},
            {"javax/microedition/m3g/SkinnedMesh$BoneData", "7f1606a8a3749a6a271014fb1debe291c1b865867b72f26817e8287bdd3e1513"},
            {"javax/microedition/m3g/Camera", "ba98179b4d270f9f8626c2d540de9473ba0ce934a24eb856a0de4252bbfa4794"},
            {"javax/microedition/m3g/Sprite3D", "a75a9bba0c2edd399e4b136e41ad197e90a08c3cd562fb8a45d9a1fc469df46f"},
            {"javax/microedition/m3g/Light", "5bca987af54e9f49fc63390f12948f2ac52c381f310a7c59a62dd6359665c782"},
            {"javax/microedition/m3g/M3GVector", "97b16e737bd463b68136c82b631a905bccc4e2a93c651132c683e880fa52d86a"},
            {"javax/microedition/m3g/Material", "2a156e16db502645288904002ef3a5acbf4f8dd0fbed3fe64be9a9a0003d0b86"},
            {"javax/microedition/m3g/RayIntersection", "017958f334db3d4ed0c5f9bc279eb0e4165dbc4b9217032018c9ab0070454a95"},
            {"javax/microedition/m3g/Appearance", "092e7032976844358d97e9a3a3b067f9f3d2e451f847421276e17fb2ae93d9f8"},
            {"javax/microedition/m3g/PolygonMode", "5cee090d7211aa000c35e21951b7ecd93ef3abbb004f4776a94f941d892b8cdd"},
            {"javax/microedition/m3g/Texture2D", "d4d73800f824fb3a55824de6cd658dae4e7b13c4d8d6eda773756429f21a97bb"},
            {"javax/microedition/m3g/IndexBuffer", "42dd94cfcd05cd3b8a9aecc1b63b2d55e8986e97299cfbc6b57448e3759f9efc"},
            {"javax/microedition/m3g/TriangleStripArray", "fe882a3dabe9a39a1ef6b4d41e2fc6e4eaef33e08b6cbbf749852bec37d13f23"},
            {"javax/microedition/m3g/Transformable", "53388051fd31cde03e87c2728ad739da457397ccc6626ca6d4e28ee236e73f58"},
            {"javax/microedition/m3g/AnimationTrack", "3f8db7a6aa6d564ad4683ccbb07f65217dc8d22284f879cfb2a27d08119ec113"},
            {"javax/microedition/m3g/AnimationController", "e8471956264db24dd7b41e72c44b0631bdd9fec7b13feace985b586f3ce77f2b"},
            {"javax/microedition/m3g/KeyframeSequence", "d6e7bb8e4744a652d70433143ae7c15a2c221b79549fba59af21e508e30dd517"},
            {"javax/microedition/m3g/Background", "5aebb3b9a11b0d1d0b1d220665ce0c6f194057e620f338fe68f99e95473fe14c"},
            {"javax/microedition/m3g/CompositingMode", "5248ccda614be035d026ee8d02adc84e0cff2855209400ebba98ef82540498a0"},
            {"javax/microedition/m3g/Fog", "11188d7f2dd3885cd13a144a31d43340923e976be63cb4ec3a76c9ce67645013"},
            {"javax/microedition/m3g/Image2D", "6e02f7c78b0c0e38b82d849493123eb6a98ba150e29762df66c28249e9d2f320"},
        };
        for (const auto& pin : pins) {
            if (c.name == pin[0] && rms_jar_identity(bytes.data(), bytes.size()) == pin[1]) {
                c.batch5_class = B5Trusted;
                if (c.name == "javax/microedition/m3g/VertexArray") {
                    auto* nv_f = find_field(cid, "numVertices", "I");
                    auto* nc_f = find_field(cid, "numComponents", "I");
                    auto* ct_f = find_field(cid, "componentType", "I");
                    if (nv_f && nc_f && ct_f && !nv_f->is_static && !nc_f->is_static && !ct_f->is_static) {
                        c.batch5_slot0 = nv_f->slot;
                        c.batch5_slot1 = nc_f->slot;
                        c.batch5_slot2 = ct_f->slot;
                    }
                } else if (c.name == "javax/microedition/m3g/Transformable") {
                    auto* tr_f = find_field(cid, "translate", "Ljavax/microedition/m3g/Transform;");
                    auto* sc_f = find_field(cid, "scale", "Ljavax/microedition/m3g/Transform;");
                    auto* ro_f = find_field(cid, "rotate", "Ljavax/microedition/m3g/Transform;");
                    if (tr_f && sc_f && ro_f && !tr_f->is_static && !sc_f->is_static && !ro_f->is_static) {
                        c.batch5_slot0 = tr_f->slot;
                        c.batch5_slot1 = sc_f->slot;
                        c.batch5_slot2 = ro_f->slot;
                    }
                }
                break;
            }
        }
    }
}

static inline bool batch5_dependency_ready(const char* name, Batch5Class expected) {
    // Reuse native lookup keys: constructing long temporary strings on every
    // Transform/Group/morph leaf would defeat the allocation-free fast path.
    static const std::string keys[] = {
        "javax/microedition/m3g/M3GMesh242", "javax/microedition/m3g/M3GArrays",
        "javax/microedition/m3g/Node", "javax/microedition/m3g/MorphingMesh",
        "javax/microedition/m3g/VertexArray", "javax/microedition/m3g/VertexBuffer",
        "javax/microedition/m3g/M3GMath", "javax/microedition/m3g/Group",
        "javax/microedition/m3g/Light", "javax/microedition/m3g/M3GVector",
        "javax/microedition/m3g/Object3D", "java/util/Vector",
        "javax/microedition/m3g/Transform", "javax/microedition/m3g/Camera",
        "javax/microedition/m3g/IndexBuffer", "javax/microedition/m3g/Transformable",
        "javax/microedition/m3g/AnimationTrack", "javax/microedition/m3g/AnimationController",
        "javax/microedition/m3g/KeyframeSequence",
        "javax/microedition/m3g/SkinnedMesh", "javax/microedition/m3g/SkinnedMesh$BoneData",
    };
    for (const auto& key : keys) {
        if (key != name) continue;
        const auto it = VMS_CL(g_class_index).find(key);
        if (it == VMS_CL(g_class_index).end()) return false;
        const int cid = it->second;
        return cid >= 0 && size_t(cid) < VMS_CL(g_classes).size() &&
               VMS_CL(g_classes)[size_t(cid)].batch5_class == expected &&
               VMS_CL(g_classes)[size_t(cid)].init_state == 2;
    }
    return false;
}

static inline void mat_identity(float m[16]) {
    std::memset(m, 0, 16 * sizeof(float));
    m[0] = m[5] = m[10] = m[15] = 1.0f;
}

static inline void mat_mul(const float l[16], const float r[16], float out[16]) {
    float tmp[16];
    for (int row = 0; row < 16; row += 4) {
        for (int col = 0; col < 4; ++col) {
            tmp[row + col] = l[row] * r[col] + l[row + 1] * r[col + 4] +
                             l[row + 2] * r[col + 8] + l[row + 3] * r[col + 12];
        }
    }
    std::memcpy(out, tmp, sizeof(tmp));
}

static inline void mat_post_translate(float m[16], float tx, float ty, float tz) {
    float t[16];
    mat_identity(t);
    t[3] = tx; t[7] = ty; t[11] = tz;
    mat_mul(m, t, m);
}

static inline void mat_post_scale(float m[16], float sx, float sy, float sz) {
    float s[16];
    mat_identity(s);
    s[0] = sx; s[5] = sy; s[10] = sz;
    mat_mul(m, s, m);
}

// Exact Laplace-expansion 4x4 invert matching Transform.java:89-137.
// Returns false iff determDiv == 0.0f || determinant == 0.0f (ArithmeticException).
static inline bool mat_invert_exact(const float m[16], float out[16]) {
    const float s0 = m[0] * m[5] - m[4] * m[1];
    const float s1 = m[0] * m[6] - m[4] * m[2];
    const float s2 = m[0] * m[7] - m[4] * m[3];
    const float s3 = m[1] * m[6] - m[5] * m[2];
    const float s4 = m[1] * m[7] - m[5] * m[3];
    const float s5 = m[2] * m[7] - m[6] * m[3];
    const float c0 = m[8] * m[13] - m[12] * m[9];
    const float c1 = m[8] * m[14] - m[12] * m[10];
    const float c2 = m[8] * m[15] - m[12] * m[11];
    const float c3 = m[9] * m[14] - m[13] * m[10];
    const float c4 = m[9] * m[15] - m[13] * m[11];
    const float c5 = m[10] * m[15] - m[14] * m[11];
    const float determDiv = (s0 * c5 - s1 * c4 + s2 * c3 + s3 * c2 - s4 * c1 + s5 * c0);
    if (determDiv == 0.0f) return false;
    const float det = 1.0f / determDiv;
    if (det == 0.0f) return false;
    float inv[16];
    inv[0]  = ( m[5]  * c5 - m[6]  * c4 + m[7]  * c3) * det;
    inv[1]  = (-m[1]  * c5 + m[2]  * c4 - m[3]  * c3) * det;
    inv[2]  = ( m[13] * s5 - m[14] * s4 + m[15] * s3) * det;
    inv[3]  = (-m[9]  * s5 + m[10] * s4 - m[11] * s3) * det;
    inv[4]  = (-m[4]  * c5 + m[6]  * c2 - m[7]  * c1) * det;
    inv[5]  = ( m[0]  * c5 - m[2]  * c2 + m[3]  * c1) * det;
    inv[6]  = (-m[12] * s5 + m[14] * s2 - m[15] * s1) * det;
    inv[7]  = ( m[8]  * s5 - m[10] * s2 + m[11] * s1) * det;
    inv[8]  = ( m[4]  * c4 - m[5]  * c2 + m[7]  * c0) * det;
    inv[9]  = (-m[0]  * c4 + m[1]  * c2 - m[3]  * c0) * det;
    inv[10] = ( m[12] * s4 - m[13] * s2 + m[15] * s0) * det;
    inv[11] = (-m[8]  * s4 + m[9]  * s2 - m[11] * s0) * det;
    inv[12] = (-m[4]  * c3 + m[5]  * c1 - m[6]  * c0) * det;
    inv[13] = ( m[0]  * c3 - m[1]  * c1 + m[2]  * c0) * det;
    inv[14] = (-m[12] * s3 + m[13] * s1 - m[14] * s0) * det;
    inv[15] = ( m[8]  * s3 - m[9]  * s1 + m[10] * s0) * det;
    std::memcpy(out, inv, sizeof(inv));
    return true;
}

static inline void mat_invert_transpose_or_identity(const float m[16], float out[16]) {
    float inv[16];
    if (!mat_invert_exact(m, inv)) { mat_identity(out); return; }
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            out[r * 4 + c] = inv[c * 4 + r];
}

// Exact M3GMath.fastInvSqrt(float): 0x5f375a86 - (floatToRawIntBits(x) >> 1), 1-pass NR.
static inline float m3g_fast_inv_sqrt(float x) {
    const int32_t bits = f_bits(x);
    const float y = bits_f(int32_t(0x5f375a86) - (bits >> 1));
    return y * (1.5f - (0.5f * x * y * y));
}

static inline bool read_transform(int ref, float m[16]) {
    ArrayStorage* a = ref ? m3g_array(m3g_ref(ref, "matrix", "[F"), "[F", 16) : nullptr;
    if (!a) return false;
    if (!a->read_floats(0, m, 16)) {
        for (int i = 0; i < 16; ++i) m[i] = bits_f(a->get(size_t(i)).i);
    }
    return true;
}

static inline bool write_transform(int ref, const float m[16]) {
    ArrayStorage* a = ref ? m3g_array(m3g_ref(ref, "matrix", "[F"), "[F", 16) : nullptr;
    if (!a) return false;
    if (!a->write_floats(0, m, 16)) {
        for (int i = 0; i < 16; ++i) a->set(size_t(i), Value::of_i(f_bits(m[i])));
    }
    return true;
}

static inline bool read_composite(int transformable, float out[16]) {
    float t[16], r[16], s[16], m[16];
    if (!read_transform(m3g_ref(transformable, "translate", "Ljavax/microedition/m3g/Transform;"), t) ||
        !read_transform(m3g_ref(transformable, "rotate", "Ljavax/microedition/m3g/Transform;"), r) ||
        !read_transform(m3g_ref(transformable, "scale", "Ljavax/microedition/m3g/Transform;"), s) ||
        !read_transform(m3g_ref(transformable, "matrix", "Ljavax/microedition/m3g/Transform;"), m))
        return false;
    float tr[16], trs[16];
    mat_mul(t, r, tr);
    mat_mul(tr, s, trs);
    mat_mul(trs, m, out);
    return true;
}

static inline int static_ref(const char* cls_name, int key, const char* field, const char* desc) {
    const int cid = m3g_texture238::class_id(cls_name);
    if (cid < 0 || size_t(cid) >= VMS_CL(g_classes).size()) return -1;
    // Only use already-initialized static holder classes; otherwise fall back to Java <clinit>.
    if (VMS_CL(g_classes)[cid].init_state != 2) return -1;
    Value* v = m3g_texture238::stat(cid, key, field, desc);
    return v ? v->ref : -1;
}

// Lookup helper matching Graphics3D.getCompositingBlender (keys 32..36 on CompositingBlenders).
static inline int compositing_blender_ref(int blend_mode) {
    static constexpr const char* kCls = "javax/microedition/m3g/Graphics3DPipelines$CompositingBlenders";
    static constexpr const char* kDesc = "Ljavax/microedition/m3g/Graphics3DPipelines$CompositingBlender;";
    switch (blend_mode) {
        case 68: return 0; // REPLACE -> null fast path
        case 64: return static_ref(kCls, 32, "ALPHA", kDesc);
        case 65: return static_ref(kCls, 33, "ALPHA_ADD", kDesc);
        case 66: return static_ref(kCls, 34, "MODULATE", kDesc);
        case 67: return static_ref(kCls, 35, "MODULATE_X2", kDesc);
        default: return static_ref(kCls, 36, "PASSTHROUGH", kDesc);
    }
}

// Lookup helper matching Graphics3D.getTextureBlender (keys 32..41 on TextureBlenders).
static inline int texture_blender_ref(int func_mode) {
    static constexpr const char* kCls = "javax/microedition/m3g/Graphics3DPipelines$TextureBlenders";
    static constexpr const char* kDesc = "Ljavax/microedition/m3g/Graphics3DPipelines$TextureBlender;";
    switch (func_mode) {
        case ((228 & 7) << 3) | (99 & 7):
        case ((226 & 7) << 3) | (99 & 7):
        case ((228 & 7) << 3) | (97 & 7):
        case ((228 & 7) << 3) | (100 & 7):
        case ((228 & 7) << 3) | (98 & 7):
            return 0; // null fast path
        case ((228 & 7) << 3) | (96 & 7): return static_ref(kCls, 33, "REPLACE_ALPHA", kDesc);
        case ((224 & 7) << 3) | (99 & 7):
        case ((224 & 7) << 3) | (97 & 7): return static_ref(kCls, 34, "ADD_RGB", kDesc);
        case ((224 & 7) << 3) | (100 & 7):
        case ((224 & 7) << 3) | (98 & 7): return static_ref(kCls, 35, "ADD_RGBA", kDesc);
        case ((224 & 7) << 3) | (96 & 7):
        case ((225 & 7) << 3) | (96 & 7):
        case ((227 & 7) << 3) | (96 & 7): return static_ref(kCls, 36, "ALPHA_MUL", kDesc);
        case ((225 & 7) << 3) | (100 & 7):
        case ((225 & 7) << 3) | (98 & 7): return static_ref(kCls, 37, "BLEND_RGBA", kDesc);
        case ((225 & 7) << 3) | (99 & 7):
        case ((225 & 7) << 3) | (97 & 7): return static_ref(kCls, 38, "BLEND_RGB", kDesc);
        case ((226 & 7) << 3) | (100 & 7): return static_ref(kCls, 39, "DECAL_RGBA", kDesc);
        case ((227 & 7) << 3) | (100 & 7):
        case ((227 & 7) << 3) | (98 & 7): return static_ref(kCls, 40, "MODULATE_RGBA", kDesc);
        case ((227 & 7) << 3) | (99 & 7):
        case ((227 & 7) << 3) | (97 & 7): return static_ref(kCls, 41, "MODULATE_RGB", kDesc);
        default: return static_ref(kCls, 32, "PASSTHROUGH", kDesc);
    }
}

static inline int coord_wrapper_ref(bool repeat_s, bool repeat_t, bool is_npot) {
    static constexpr const char* kCls = "javax/microedition/m3g/Graphics3DPipelines$TextureWrappers";
    static constexpr const char* kDesc = "Ljavax/microedition/m3g/Graphics3DPipelines$TextureWrapper;";
    if (!repeat_s && !repeat_t) return static_ref(kCls, 33, "CLAMP", kDesc);
    if (!is_npot) return static_ref(kCls, 32, "POT_REPEAT", kDesc);
    return static_ref(kCls, 34, "NPOT_REPEAT", kDesc);
}

static inline int mipmap_mode_ref(int level_filter) {
    static constexpr const char* kCls = "javax/microedition/m3g/Graphics3DPipelines$MipmapModes";
    static constexpr const char* kDesc = "Ljavax/microedition/m3g/Graphics3DPipelines$MipmapMode;";
    if (level_filter == 208) return 0;
    if (level_filter == 210) return static_ref(kCls, 32, "NEAREST", kDesc);
    return static_ref(kCls, 33, "LINEAR", kDesc);
}

static inline int texturing_mode_ref(int active_units) {
    static constexpr const char* kCls = "javax/microedition/m3g/Graphics3D$TexturingModes";
    static constexpr const char* kDesc = "Ljavax/microedition/m3g/Graphics3D$TexturingMode;";
    if (active_units == 0) return static_ref(kCls, 32, "NO_UNIT", kDesc);
    if (active_units == 1) return static_ref(kCls, 33, "SINGLE_UNIT", kDesc);
    return static_ref(kCls, 34, "MULTI_UNIT", kDesc);
}

static inline int texture_filter_ref(bool bilinear) {
    static constexpr const char* kCls = "javax/microedition/m3g/Graphics3D$TextureFilters";
    static constexpr const char* kDesc = "Ljavax/microedition/m3g/Graphics3D$TextureFilter;";
    return bilinear ? static_ref(kCls, 33, "BILINEAR", kDesc)
                    : static_ref(kCls, 32, "NEAREST", kDesc);
}

static inline bool read_camera_projection(int cam, int& proj_type, float m[16], bool* out_dirty = nullptr) {
    if (out_dirty) *out_dirty = false;
    if (!m3g_texture238::exact_class(cam, "javax/microedition/m3g/Camera")) return false;
    int dirty = 0;
    if (!m3g_int(cam, "projMode", "I", proj_type) ||
        !m3g_int(cam, "dirtyMatrix", "Z", dirty))
        return false;
    ArrayStorage* pm = m3g_array(m3g_ref(cam, "projMatrix", "[F"), "[F", 16);
    if (!pm) return false;
    if (proj_type != 48) {
        ArrayStorage* pa = m3g_array(m3g_ref(cam, "params", "[F"), "[F", 4);
        if (!pa) return false;
        float p[4];
        if (!pa->read_floats(0, p, 4)) {
            for (int i = 0; i < 4; ++i) p[i] = bits_f(pa->get(size_t(i)).i);
        }
        // Camera.java:74 throws ArithmeticException when near == far.
        if (p[2] == p[3]) return false;
        if (dirty) {
            if ((proj_type != 49 && proj_type != 50) ||
                !batch5_dependency_ready("javax/microedition/m3g/Camera", B5Trusted) ||
                !batch5_dependency_ready("javax/microedition/m3g/M3GMath", B5Trusted))
                return false;
            const float fovy = p[0], aspect = p[1], near = p[2], far = p[3];
            const float d = far - near, b = near + far;
            std::memset(m, 0, 16 * sizeof(float));
            if (proj_type == 49) {
                const float h = fovy, w = aspect * h;
                m[0] = 2.0f / w; m[5] = 2.0f / h; m[10] = -2.0f / d; m[11] = -b / d; m[15] = 1.0f;
            } else {
                const float a = (fovy * 0.017453292f) / 2.0f;
                const float cosine = float(std::cos(double(a)));
                const float h = cosine != 0.0f ? (float(std::sin(double(a))) / cosine)
                                               : std::numeric_limits<float>::infinity();
                const float w = aspect * h;
                m[0] = 1.0f / w; m[5] = 1.0f / h; m[10] = -b / d;
                m[11] = (-2.0f * near * far) / d; m[14] = -1.0f;
            }
            if (out_dirty) *out_dirty = true;
            return true;
        }
    } else if (dirty) {
        if (!batch5_dependency_ready("javax/microedition/m3g/Camera", B5Trusted)) return false;
        if (!pm->read_floats(0, m, 16)) {
            for (int i = 0; i < 16; ++i) m[i] = bits_f(pm->get(size_t(i)).i);
        }
        if (out_dirty) *out_dirty = true;
        return true;
    }
    if (!pm->read_floats(0, m, 16)) {
        for (int i = 0; i < 16; ++i) m[i] = bits_f(pm->get(size_t(i)).i);
    }
    return true;
}

static inline void commit_camera_projection(int cam, int proj_type, const float m[16], bool was_dirty) {
    if (!was_dirty) return;
    if (proj_type != 48) {
        if (ArrayStorage* pm = m3g_array(m3g_ref(cam, "projMatrix", "[F"), "[F", 16)) {
            if (!pm->copy_floats_preserving_versions(0, m, 16)) {
                for (int i = 0; i < 16; ++i) pm->set(size_t(i), Value::of_i(f_bits(m[i])));
            }
        }
    }
    if (Value* df = m3g_field(cam, "dirtyMatrix", "Z")) df->i = 0;
    ++stats.cam_dirty_hits;
}

static inline bool transform_vertex_array_into(const float m[16], int va_ref, ArrayStorage* out) {
    int n = 0, d = 0, type = 0;
    if (!m3g_int(va_ref, "numVertices", "I", n) ||
        !m3g_int(va_ref, "numComponents", "I", d) ||
        !m3g_int(va_ref, "componentType", "I", type) ||
        n < 0 || (d != 2 && d != 3) || (type != 1 && type != 2))
        return false;
    if (!out || out->size() < size_t(n) * 4u) return false;
    ArrayStorage* in = m3g_array(
        m3g_ref(va_ref, type == 1 ? "vertArrayByteSize" : "vertArrayShortSize",
                type == 1 ? "[B" : "[S"),
        type == 1 ? "[B" : "[S", size_t(n) * size_t(d));
    if (!in) return false;
    if (!out->transform_vertices_from(*in, size_t(n), d, true, m)) return false;
    VMS_RS(g_m3g_native_vertices) += uint64_t(n);
    return true;
}

// ---------------------------------------------------------------------------
// Intrinsic 16: Graphics3D.clear(Background)V
// Replaces up to 421 Java->native M3GArrays.fill row calls/frame with 1 call.
// ---------------------------------------------------------------------------
#if defined(__GNUC__)
[[gnu::noinline]]
#endif
static bool intrinsic_clear(int self, int bg) {
    if (!clear_enabled) return false;
    if (!m3g_texture238::exact_class(self, "javax/microedition/m3g/Graphics3D")) {
        ++stats.clear_fallbacks; return false;
    }
    const int target = m3g_ref(self, "target", "Ljava/lang/Object;");
    if (!target) { ++stats.clear_hits; return true; } // Graphics3D.java:411 lenient no-op
    if (!m3g_texture238::exact_class(target, "javax/microedition/lcdui/Graphics")) {
        ++stats.clear_fallbacks; return false;
    }
    bool clear_color = true, clear_depth = true;
    int bg_color = 0, bg_img = 0;
    if (bg) {
        if (!m3g_texture238::exact_class(bg, "javax/microedition/m3g/Background")) {
            ++stats.clear_fallbacks; return false;
        }
        int cc = 0, cd = 0;
        if (!m3g_int(bg, "colorclear", "Z", cc) ||
            !m3g_int(bg, "depthclear", "Z", cd) ||
            !m3g_int(bg, "color", "I", bg_color)) {
            ++stats.clear_fallbacks; return false;
        }
        clear_color = cc != 0;
        clear_depth = cd != 0;
        if (clear_color) bg_img = m3g_ref(bg, "image", "Ljavax/microedition/m3g/Image2D;");
    }
    const int gcid = m3g_texture238::class_id("javax/microedition/m3g/Graphics3D");
    Value* cw_stat = gcid >= 0 ? m3g_texture238::stat(gcid, 28, "canvasWidth", "I") : nullptr;
    int cw = cw_stat ? cw_stat->i : 0;
    int ox = 0, oy = 0, vx = 0, vy = 0, cl = 0, ct = 0, cr = 0, cb = 0;
    int depth_enabled = 0;
    if (cw <= 0 ||
        !m3g_int(self, "originX", "I", ox) || !m3g_int(self, "originY", "I", oy) ||
        !m3g_int(self, "viewx", "I", vx) || !m3g_int(self, "viewy", "I", vy) ||
        !m3g_int(self, "viewClipL", "I", cl) || !m3g_int(self, "viewClipT", "I", ct) ||
        !m3g_int(self, "viewClipR", "I", cr) || !m3g_int(self, "viewClipB", "I", cb) ||
        !m3g_int(self, "depthEnabled", "Z", depth_enabled)) {
        ++stats.clear_fallbacks; return false;
    }
    const bool do_depth = clear_depth && depth_enabled != 0;
    if (ct >= cb || cl >= cr) { ++stats.clear_hits; return true; }
    const int64_t rows = int64_t(cb) - int64_t(ct);
    const int64_t cols = int64_t(cr) - int64_t(cl);
    const int64_t first = (int64_t(oy) + vy + ct) * cw + int64_t(ox) + vx + cl;
    const int64_t last_end = (int64_t(oy) + vy + cb - 1) * cw + int64_t(ox) + vx + cr;
    if (first < 0 || last_end < first) { ++stats.clear_fallbacks; return false; }

    bool need_color_fill = clear_color && !bg_img;
    if (clear_color && bg_img) {
        int bmx = 0, bmy = 0, ch_canvas = 0;
        if (!m3g_int(bg, "modex", "I", bmx) || !m3g_int(bg, "modey", "I", bmy) ||
            !m3g_int(self, "canvasHeight", "I", ch_canvas)) {
            ++stats.clear_fallbacks; return false;
        }
        // Graphics3D.java:447-453 paints bg_color before clearToTarget; only skip when REPEATxREPEAT covers 100%.
        if (bmx != 33 || bmy != 33 ||
            int64_t(ox) + vx + cl < 0 || int64_t(oy) + vy + ct < 0 ||
            int64_t(ox) + vx + cr > cw || int64_t(oy) + vy + cb > ch_canvas) {
            need_color_fill = true;
        }
    }
    const int depth_ref = do_depth ? m3g_ref(self, "depthBuffer", "[S") : 0;
    ArrayStorage* raster = need_color_fill ? m3g_array(m3g_ref(self, "rasterData", "[I"), "[I", size_t(last_end)) : nullptr;
    ArrayStorage* depth = do_depth ? m3g_array(depth_ref, "[S", size_t(last_end)) : nullptr;
    if ((need_color_fill && !raster) || (do_depth && !depth)) {
        ++stats.clear_fallbacks; return false;
    }

    const Value paint_val = Value::of_i(int_bits(0xff000000u | uint32_t(bg_color)));
    const Value far_val = Value::of_i(32767);
    const bool contiguous = (cols == cw && int64_t(ox) + vx + cl == 0);

    if (clear_color) {
        if (need_color_fill) {
            if (contiguous) {
                if (!raster->fill_primitive_preserving_versions(size_t(first), size_t(rows * cols), paint_val)) {
                    ++stats.clear_fallbacks; return false;
                }
            } else {
                int64_t idx = first;
                for (int64_t r = 0; r < rows; ++r, idx += cw) {
                    if (!raster->fill_primitive_preserving_versions(size_t(idx), size_t(cols), paint_val)) {
                        ++stats.clear_fallbacks; return false;
                    }
                }
            }
        }
        if (bg_img) {
            if (!m3g_clear_to_target(self, bg, bg_img, false)) {
                ++stats.clear_fallbacks; return false;
            }
        }
    }
    if (do_depth) {
        const uint32_t depth_gen = VMS_HEAP(g_heap)[size_t(depth_ref)].generation;
        if (g_fresh_depth_clear.matches(depth_ref, depth_gen, depth->content_version(), size_t(last_end))) {
            depth->publish_bulk_element_writes(size_t(rows * cols));
            g_fresh_depth_clear.content_ver = depth->content_version();
            ++g_fresh_depth_clear.dedup_hits;
            ++stats.depth_clear_skips;
        } else if (contiguous) {
            if (!depth->fill_primitive_preserving_versions(size_t(first), size_t(rows * cols), far_val)) {
                ++stats.clear_fallbacks; return false;
            }
            if (first == 0) {
                g_fresh_depth_clear.record(depth_ref, depth_gen, depth->content_version(), size_t(rows * cols));
            }
        } else {
            int64_t idx = first;
            for (int64_t r = 0; r < rows; ++r, idx += cw) {
                if (!depth->fill_primitive_preserving_versions(size_t(idx), size_t(cols), far_val)) {
                    ++stats.clear_fallbacks; return false;
                }
            }
        }
    }
    ++stats.clear_hits;
    return true;
}

// ---------------------------------------------------------------------------
// Intrinsic 17: Graphics3D.renderSprite(Sprite3D, Transform, int)V
// Eliminates per-sprite new float[12] x2, new CompositingMode(), and Java setup.
// ---------------------------------------------------------------------------
#if defined(__GNUC__)
[[gnu::noinline]]
#endif
static bool intrinsic_render_sprite(int self, int sprite, int transform, int alpha_factor) {
    if (!frontend_enabled || !VMS_RS(g_m3g_sprite241_enabled)) return false;
    if (!m3g_texture238::exact_class(self, "javax/microedition/m3g/Graphics3D") ||
        !m3g_texture238::exact_class(sprite, "javax/microedition/m3g/Sprite3D")) {
        ++stats.sprite_fallbacks; return false;
    }
    const int spr = m3g_ref(sprite, "image", "Ljavax/microedition/m3g/Image2D;");
    const int app = m3g_ref(sprite, "appearance", "Ljavax/microedition/m3g/Appearance;");
    if (!spr || !app) { ++stats.sprite_hits; return true; }
    if (!m3g_texture238::exact_class(spr, "javax/microedition/m3g/Image2D") ||
        !m3g_texture238::exact_class(app, "javax/microedition/m3g/Appearance")) {
        ++stats.sprite_fallbacks; return false;
    }
    const int cam = m3g_ref(self, "currCam", "Ljavax/microedition/m3g/Camera;");
    if (!cam) { ++stats.sprite_fallbacks; return false; }
    int spr_scope = 0, cam_scope = 0;
    if (!m3g_int(sprite, "scope", "I", spr_scope) || !m3g_int(cam, "scope", "I", cam_scope)) {
        ++stats.sprite_fallbacks; return false;
    }
    if ((spr_scope & cam_scope) == 0) { ++stats.sprite_hits; return true; }

    int crop_x = 0, crop_y = 0, crop_w = 0, crop_h = 0, scaled = 0;
    int img_w = 0, img_h = 0, img_pot = 0, img_shift = 0;
    if (!m3g_int(sprite, "cropx", "I", crop_x) || !m3g_int(sprite, "cropy", "I", crop_y) ||
        !m3g_int(sprite, "cropw", "I", crop_w) || !m3g_int(sprite, "croph", "I", crop_h) ||
        !m3g_int(sprite, "scaled", "Z", scaled) ||
        !m3g_int(spr, "width", "I", img_w) || !m3g_int(spr, "height", "I", img_h) ||
        !m3g_int(spr, "isPOT", "Z", img_pot) || !m3g_int(spr, "widthShift", "I", img_shift)) {
        ++stats.sprite_fallbacks; return false;
    }
    const bool flip_x = crop_w < 0, flip_y = crop_h < 0;
    if (flip_x) crop_w = -crop_w;
    if (flip_y) crop_h = -crop_h;
    if (crop_w == 0 || crop_h == 0) { ++stats.sprite_hits; return true; }
    const int isect_x = crop_x > 0 ? crop_x : 0;
    const int isect_y = crop_y > 0 ? crop_y : 0;
    const int isect_w = std::min(crop_x + crop_w, img_w) - isect_x;
    const int isect_h = std::min(crop_y + crop_h, img_h) - isect_y;
    if (isect_w <= 0 || isect_h <= 0) { ++stats.sprite_hits; return true; }

    const int gcid_s = m3g_texture238::class_id("javax/microedition/m3g/Graphics3D");
    Value* cw_stat_s = gcid_s >= 0 ? m3g_texture238::stat(gcid_s, 28, "canvasWidth", "I") : nullptr;
    int cw = cw_stat_s ? cw_stat_s->i : 0;
    int ox_i = 0, oy_i = 0, vx = 0, vy = 0, vw = 0, vh = 0;
    int cl = 0, ct = 0, cr = 0, cb = 0, near_bits = 0, far_bits = 0, depth_buf_en = 0;
    if (cw <= 0 ||
        !m3g_int(self, "originX", "I", ox_i) || !m3g_int(self, "originY", "I", oy_i) ||
        !m3g_int(self, "viewx", "I", vx) || !m3g_int(self, "viewy", "I", vy) ||
        !m3g_int(self, "vieww", "I", vw) || !m3g_int(self, "viewh", "I", vh) ||
        vw <= 0 || vh <= 0 ||
        !m3g_int(self, "viewClipL", "I", cl) || !m3g_int(self, "viewClipT", "I", ct) ||
        !m3g_int(self, "viewClipR", "I", cr) || !m3g_int(self, "viewClipB", "I", cb) ||
        !m3g_int(self, "near", "F", near_bits) || !m3g_int(self, "far", "F", far_bits) ||
        !m3g_int(self, "depthEnabled", "Z", depth_buf_en)) {
        ++stats.sprite_fallbacks; return false;
    }

    float mv[16], proj[16];
    const int cam_inv = m3g_ref(self, "currCamTransInv", "Ljavax/microedition/m3g/Transform;");
    if (!read_transform(cam_inv, mv)) { ++stats.sprite_fallbacks; return false; }
    if (transform) {
        float trm[16];
        if (!read_transform(transform, trm)) { ++stats.sprite_fallbacks; return false; }
        mat_mul(mv, trm, mv);
    }
    int proj_type = 0;
    bool cam_was_dirty = false;
    if (!read_camera_projection(cam, proj_type, proj, &cam_was_dirty)) { ++stats.sprite_fallbacks; return false; }

    auto commit_spr_cam = [&]() {
        commit_camera_projection(cam, proj_type, proj, cam_was_dirty);
        const int pm_r = m3g_ref(self, "projectionMatrix", "Ljavax/microedition/m3g/Transform;");
        if (pm_r) write_transform(pm_r, proj);
    };

    auto xform4 = [](const float m[16], float x, float y, float z, float w, float o[4]) {
        for (int r = 0; r < 4; ++r)
            o[r] = m[4 * r] * x + m[4 * r + 1] * y + m[4 * r + 2] * z + m[4 * r + 3] * w;
    };
    float e0[4], e1[4], e2[4];
    xform4(mv, 0.0f, 0.0f, 0.0f, 1.0f, e0);
    xform4(mv, 0.5f, 0.0f, 0.0f, 1.0f, e1);
    xform4(mv, 0.0f, 0.5f, 0.0f, 1.0f, e2);
    if (e0[3] == 0.0f || e1[3] == 0.0f || e2[3] == 0.0f) { ++stats.sprite_fallbacks; return false; }
    const float ox = e0[0] / e0[3], oy = e0[1] / e0[3], oz = e0[2] / e0[3];
    const float dx0 = e1[0] / e1[3] - ox, dy0 = e1[1] / e1[3] - oy, dz0 = e1[2] / e1[3] - oz;
    const float dx1 = e2[0] / e2[3] - ox, dy1 = e2[1] / e2[3] - oy, dz1 = e2[2] / e2[3] - oz;
    const float half_x = m3g_submesh242::jsqrt242(dx0 * dx0 + dy0 * dy0 + dz0 * dz0);
    const float half_y = m3g_submesh242::jsqrt242(dx1 * dx1 + dy1 * dy1 + dz1 * dz1);

    float c0[4], c1[4], c2[4];
    xform4(proj, ox, oy, oz, 1.0f, c0);
    xform4(proj, ox + half_x, oy, oz, 1.0f, c1);
    xform4(proj, ox, oy + half_y, oz, 1.0f, c2);
    if (c0[3] <= 0.0f || c1[3] <= 0.0f || c2[3] <= 0.0f) { commit_spr_cam(); ++stats.sprite_hits; return true; }

    float ndc_x = c0[0] / c0[3], ndc_y = c0[1] / c0[3];
    const float f_near = bits_f(near_bits), f_far = bits_f(far_bits);
    const int ndc_z = int(int16_t(m3g_row240::java_f2i((0.5f * (f_far - f_near) * (c0[2] / c0[3] + 1.0f) + f_near) * 32200.0f)));
    float half_w = std::fabs(c1[0] / c1[3] - ndc_x);
    float half_h = std::fabs(c2[1] / c2[3] - ndc_y);
    if (scaled) {
        const float ux = half_w / float(crop_w), uy = half_h / float(crop_h);
        ndc_x -= float(2 * crop_x + crop_w - 2 * isect_x - isect_w) * ux;
        ndc_y += float(2 * crop_y + crop_h - 2 * isect_y - isect_h) * uy;
        half_w = ux * float(isect_w);
        half_h = uy * float(isect_h);
    } else {
        ndc_x -= float(2 * crop_x + crop_w - 2 * isect_x - isect_w) / float(vw);
        ndc_y += float(2 * crop_y + crop_h - 2 * isect_y - isect_h) / float(vh);
        half_w = float(isect_w) / float(vw);
        half_h = float(isect_h) / float(vh);
    }
    const float sx0 = (ndc_x - half_w + 1.0f) * float(vw) * 0.5f;
    const float sx1 = (ndc_x + half_w + 1.0f) * float(vw) * 0.5f;
    const float sy0 = (1.0f - (ndc_y + half_h)) * float(vh) * 0.5f;
    const float sy1 = (1.0f - (ndc_y - half_h)) * float(vh) * 0.5f;
    const float span_x = sx1 - sx0, span_y = sy1 - sy0;
    if (!std::isfinite(span_x) || !std::isfinite(span_y) || span_x <= 0.0f || span_y <= 0.0f) {
        commit_spr_cam(); ++stats.sprite_hits; return true;
    }
    const int pix_l = std::max(m3g_row240::java_f2i(sx0 + 0.5f), cl);
    const int pix_r = std::min(m3g_row240::java_f2i(sx1 + 0.5f), cr);
    const int pix_t = std::max(m3g_row240::java_f2i(sy0 + 0.5f), ct);
    const int pix_b = std::min(m3g_row240::java_f2i(sy1 + 0.5f), cb);
    if (pix_l >= pix_r || pix_t >= pix_b) { commit_spr_cam(); ++stats.sprite_hits; return true; }
    if (pix_r - pix_l > m3g_sprite241::MaxPixels) { ++stats.sprite_fallbacks; return false; }

    // CompositingMode defaults (REPLACE=68, depthTest=true, depthWrite=true, alphaThreshold=0.0f).
    int blend_mode = 68, depth_test_i = 1, depth_write_i = 1, alpha_thresh_bits = 0;
    const int cm = m3g_ref(app, "compositingMode", "Ljavax/microedition/m3g/CompositingMode;");
    if (cm) {
        if (!m3g_int(cm, "blending", "I", blend_mode) ||
            !m3g_int(cm, "depthTest", "Z", depth_test_i) ||
            !m3g_int(cm, "depthWrite", "Z", depth_write_i) ||
            !m3g_int(cm, "alphaThreshold", "F", alpha_thresh_bits)) {
            ++stats.sprite_fallbacks; return false;
        }
    }
    const int alpha_thresh = m3g_row240::java_f2i(bits_f(alpha_thresh_bits) * 255.0f);
    const bool depth_test = depth_test_i != 0 && depth_buf_en != 0;
    const bool depth_write = depth_test && depth_write_i != 0;
    const int cb_ref = compositing_blender_ref(blend_mode);
    if (cb_ref < 0) { ++stats.sprite_fallbacks; return false; }

    const int fog = m3g_ref(app, "fog", "Ljavax/microedition/m3g/Fog;");
    int int_fog = 255, fog_rb = 0, fog_g = 0;
    if (fog) {
        int fmode = 0, fcol = 0, fnear_b = 0, ffar_b = 0, fdens_b = 0;
        if (!m3g_int(fog, "mode", "I", fmode) || !m3g_int(fog, "color", "I", fcol) ||
            !m3g_int(fog, "near", "F", fnear_b) || !m3g_int(fog, "far", "F", ffar_b) ||
            !m3g_int(fog, "density", "F", fdens_b)) {
            ++stats.sprite_fallbacks; return false;
        }
        fog_rb = fcol & 0x00ff00ff;
        fog_g = (fcol >> 8) & 0xff;
        const float z_eye = -oz;
        float ff = 1.0f;
        if (fmode == 81) {
            const float inv_f = m3g_row240::fast_recip242(bits_f(ffar_b) - bits_f(fnear_b));
            ff = std::max(0.0f, std::min(1.0f, (bits_f(ffar_b) - z_eye) * inv_f));
        } else {
            ff = m3g_row240::java_exp(-bits_f(fdens_b) * z_eye);
        }
        int_fog = m3g_row240::java_f2i(std::min(255.0f, ff * 256.0f));
    }

    const float inv_sx = m3g_row240::fast_recip242(span_x);
    const float inv_sy = m3g_row240::fast_recip242(span_y);
    float u_step = float(isect_w) * inv_sx;
    float u_start = (float(pix_l) + 0.5f - sx0) * inv_sx * float(isect_w);
    if (flip_x) { u_start = float(isect_w) - u_start; u_step = -u_step; }
    if (!m3g_texture238::bounded(u_start) ||
        !m3g_texture238::bounded(u_start + u_step * float(pix_r - pix_l))) {
        ++stats.sprite_fallbacks; return false;
    }

    // Pre-validate rasterData / depthBuffer / image bounds before touching any row.
    const int64_t row_first = (int64_t(oy_i) + vy + pix_t) * cw + int64_t(ox_i) + vx + pix_l;
    const int64_t row_last_end = (int64_t(oy_i) + vy + pix_b - 1) * cw + int64_t(ox_i) + vx + pix_r;
    if (row_first < 0 || row_last_end < row_first) { ++stats.sprite_fallbacks; return false; }
    ArrayStorage* dst = m3g_array(m3g_ref(self, "rasterData", "[I"), "[I", size_t(row_last_end));
    ArrayStorage* src = m3g_array(m3g_ref(spr, "image", "[I"), "[I", size_t(img_w) * size_t(img_h));
    ArrayStorage* dep = (depth_test || depth_write)
        ? m3g_array(m3g_ref(self, "depthBuffer", "[S"), "[S", size_t(row_last_end)) : nullptr;
    const int gcid = m3g_texture238::class_id("javax/microedition/m3g/Graphics3D");
    Value* paint_stat = gcid >= 0 ? m3g_texture238::stat(gcid, 1, "paintPixel", "I") : nullptr;
    Value* comp_field = m3g_field(self, "compBlender", "Ljavax/microedition/m3g/Graphics3DPipelines$CompositingBlender;");
    if (!dst || !src || src == dst || ((depth_test || depth_write) && !dep) || !paint_stat || !comp_field) {
        ++stats.sprite_fallbacks; return false;
    }

    const int comp = (blend_mode == 68) ? 0
                   : (blend_mode >= 64 && blend_mode <= 67) ? (blend_mode - 63) : 5;
    int32_t* const raw_dst = dst->int_data();
    const int32_t* const raw_src = src->int_data();
    int16_t* const raw_dep = dep ? dep->short_data() : nullptr;
    if (!raw_dst || !raw_src || ((depth_test || depth_write) && !raw_dep)) {
        ++stats.sprite_fallbacks; return false;
    }

    // Commit transient fields expected by Java/m3g_sprite241.
    commit_camera_projection(cam, proj_type, proj, cam_was_dirty);
    comp_field->ref = cb_ref;
    const int tr_ref = m3g_ref(self, "tr", "Ljavax/microedition/m3g/Transform;");
    const int pm_ref = m3g_ref(self, "projectionMatrix", "Ljavax/microedition/m3g/Transform;");
    if (tr_ref) write_transform(tr_ref, mv);
    if (pm_ref) write_transform(pm_ref, proj);

    m3g_sprite241::stats.attempts += uint64_t(pix_b - pix_t);
    m3g_sprite241::stats.calls += uint64_t(pix_b - pix_t);
    m3g_sprite241::stats.pixels += uint64_t(pix_b - pix_t) * uint64_t(pix_r - pix_l);

    m3g_submesh242::SpritePlan sp;
    sp.raw_dst = raw_dst;
    sp.raw_src = raw_src;
    sp.raw_dep = raw_dep;
    sp.cw = cw; sp.ox_i = ox_i; sp.oy_i = oy_i; sp.vx = vx; sp.vy = vy;
    sp.pix_l = pix_l; sp.pix_r = pix_r; sp.pix_t = pix_t; sp.pix_b = pix_b;
    sp.sy0 = sy0; sp.inv_sy = inv_sy; sp.u_start = u_start; sp.u_step = u_step;
    sp.flip_y = flip_y; sp.img_pot = (img_pot != 0);
    sp.depth_test = depth_test; sp.depth_write = depth_write; sp.has_fog = (fog != 0);
    sp.isect_x = isect_x; sp.isect_y = isect_y; sp.isect_w = isect_w; sp.isect_h = isect_h;
    sp.img_w = img_w; sp.img_shift = img_shift; sp.ndc_z = ndc_z;
    sp.alpha_factor = alpha_factor; sp.alpha_thresh = alpha_thresh;
    sp.comp = comp; sp.int_fog = int_fog; sp.fog_rb = fog_rb; sp.fog_g = fog_g;

    if (m3g_submesh242::g_queue_batch.can_record()) {
        m3g_submesh242::g_queue_batch.push_sprite(std::move(sp));
        ++stats.sprite_hits;
        return true;
    }
    if (m3g_submesh242::g_queue_batch.recording) m3g_submesh242::g_queue_batch.flush();

    uint64_t dr = 0, ar = 0, ts = 0, cw_cnt = 0, best_seq = 0;
    uint32_t pixel = uint32_t(paint_stat->i);
    sp.op_seq = 1;
    m3g_submesh242::exec_sprite_plan(sp, 0, 1, dr, ar, ts, cw_cnt, best_seq, pixel);
    if (best_seq > 0) paint_stat->i = int_bits(pixel);
    m3g_sprite241::stats.samples += ts;
    m3g_sprite241::stats.depth_rejects += dr;
    m3g_sprite241::stats.alpha_rejects += ar;
    m3g_sprite241::stats.color_writes += cw_cnt;
    if (depth_write) m3g_sprite241::stats.depth_writes += cw_cnt;
    ++stats.sprite_hits;
    return true;
}

// ---------------------------------------------------------------------------
// Exact native equivalent of MorphingMesh.morphMesh(VertexBuffer) matching
// MorphingMesh.java:271-351 (M3GMath.round, clamping, all attributes + defaultColor).
// Pre-validates all target arrays and rejects aliasing before writing anything.
static bool morph_mesh_native(int mm_ref) {
    if (!batch5_dependency_ready("javax/microedition/m3g/MorphingMesh", B5Trusted) ||
        !batch5_dependency_ready("javax/microedition/m3g/VertexArray", B5Trusted) ||
        !batch5_dependency_ready("javax/microedition/m3g/VertexBuffer", B5Trusted) ||
        !batch5_dependency_ready("javax/microedition/m3g/M3GMath", B5Trusted)) return false;
    const int base = m3g_ref(mm_ref, "vertices", "Ljavax/microedition/m3g/VertexBuffer;");
    const int morphed = m3g_ref(mm_ref, "morphedVertices", "Ljavax/microedition/m3g/VertexBuffer;");
    ArrayStorage* targets = m3g_array(m3g_ref(mm_ref, "targets", "[Ljavax/microedition/m3g/VertexBuffer;"),
                                      "[Ljavax/microedition/m3g/VertexBuffer;", 0);
    ArrayStorage* weights_arr = m3g_array(m3g_ref(mm_ref, "weights", "[F"), "[F", 0);
    ArrayStorage* dirty_arr = m3g_array(m3g_ref(mm_ref, "dirtyBits", "[Z"), "[Z", 2);
    if (!base || !morphed || base == morphed || !targets || !weights_arr || !dirty_arr) return false;
    const size_t nt = targets->size();
    if (nt == 0 || nt > 64 || weights_arr->size() < nt) return false;
    if (!m3g_texture238::exact_class(base, "javax/microedition/m3g/VertexBuffer") ||
        !m3g_texture238::exact_class(morphed, "javax/microedition/m3g/VertexBuffer")) return false;

    int t_refs[64];
    float w_vals[64];
    for (size_t t = 0; t < nt; ++t) {
        t_refs[t] = targets->get(t).ref;
        if (!t_refs[t] || t_refs[t] == morphed ||
            !m3g_texture238::exact_class(t_refs[t], "javax/microedition/m3g/VertexBuffer")) return false;
        w_vals[t] = bits_f(weights_arr->get(t).i);
    }

    auto get_va = [](int vb, int attr, int unit) -> int {
        if (attr == 0) return m3g_ref(vb, "positions", "Ljavax/microedition/m3g/VertexArray;");
        if (attr == 1) return m3g_ref(vb, "normals", "Ljavax/microedition/m3g/VertexArray;");
        if (attr == 2) return m3g_ref(vb, "colors", "Ljavax/microedition/m3g/VertexArray;");
        ArrayStorage* tc = m3g_array(m3g_ref(vb, "texCoords", "[Ljavax/microedition/m3g/VertexArray;"),
                                     "[Ljavax/microedition/m3g/VertexArray;", 0);
        if (!tc || unit < 0 || size_t(unit) >= tc->size()) return 0;
        return tc->get(size_t(unit)).ref;
    };

    struct MorphPlan {
        bool active = false;
        bool is_unsigned = false;
        int comp_type = 0;
        size_t total = 0;
        ArrayStorage* base_arr = nullptr;
        ArrayStorage* out_arr = nullptr;
        ArrayStorage* tgt_arr[64] = {};
    };
    MorphPlan plans[7];
    int n_tex_units = 2;
    if (ArrayStorage* btc = m3g_array(m3g_ref(base, "texCoords", "[Ljavax/microedition/m3g/VertexArray;"),
                                      "[Ljavax/microedition/m3g/VertexArray;", 0)) {
        n_tex_units = int(std::min<size_t>(btc->size(), 4u));
    }
    const int n_plans = 3 + n_tex_units;

    for (int p = 0; p < n_plans; ++p) {
        const int attr = p < 3 ? p : 3;
        const int unit = p < 3 ? 0 : (p - 3);
        const int bva = get_va(base, attr, unit);
        const int t0va = get_va(t_refs[0], attr, unit);
        if (!bva || !t0va) continue;
        const int ova = get_va(morphed, attr, unit);
        if (!ova || ova == bva) return false;
        if (!m3g_texture238::exact_class(bva, "javax/microedition/m3g/VertexArray") ||
            !m3g_texture238::exact_class(ova, "javax/microedition/m3g/VertexArray")) return false;
        int nv = 0, nc = 0, ct = 0;
        int onv = 0, onc = 0, oct = 0;
        if (!m3g_int(bva, "numVertices", "I", nv) || !m3g_int(bva, "numComponents", "I", nc) ||
            !m3g_int(bva, "componentType", "I", ct) ||
            !m3g_int(ova, "numVertices", "I", onv) || !m3g_int(ova, "numComponents", "I", onc) ||
            !m3g_int(ova, "componentType", "I", oct)) return false;
        if (nv <= 0 || nc <= 0 || (ct != 1 && ct != 2) || nv != onv || nc != onc || ct != oct) return false;
        const size_t total = size_t(nv) * size_t(nc);
        const char* f_name = ct == 1 ? "vertArrayByteSize" : "vertArrayShortSize";
        const char* f_desc = ct == 1 ? "[B" : "[S";
        ArrayStorage* ba = m3g_array(m3g_ref(bva, f_name, f_desc), f_desc, total);
        ArrayStorage* oa = m3g_array(m3g_ref(ova, f_name, f_desc), f_desc, total);
        if (!ba || !oa || ba == oa) return false;
        MorphPlan& mp = plans[p];
        mp.active = true;
        mp.is_unsigned = (p == 2);
        mp.comp_type = ct;
        mp.total = total;
        mp.base_arr = ba;
        mp.out_arr = oa;
        for (size_t t = 0; t < nt; ++t) {
            const int tva = get_va(t_refs[t], attr, unit);
            if (!tva || tva == ova || !m3g_texture238::exact_class(tva, "javax/microedition/m3g/VertexArray")) return false;
            int tnv = 0, tnc = 0, tct = 0;
            if (!m3g_int(tva, "numVertices", "I", tnv) || !m3g_int(tva, "numComponents", "I", tnc) ||
                !m3g_int(tva, "componentType", "I", tct) || tnv != nv || tnc != nc || tct != ct) return false;
            ArrayStorage* ta = m3g_array(m3g_ref(tva, f_name, f_desc), f_desc, total);
            if (!ta || ta == oa) return false;
            mp.tgt_arr[t] = ta;
        }
    }

    int base_color = 0;
    Value* morphed_color_f = m3g_field(morphed, "defaultColor", "I");
    if (!m3g_int(base, "defaultColor", "I", base_color) || !morphed_color_f) return false;
    int t_colors[64];
    for (size_t t = 0; t < nt; ++t) {
        if (!m3g_int(t_refs[t], "defaultColor", "I", t_colors[t])) return false;
    }

    auto m3g_round = [](float v) -> int {
        return v > 0.0f ? m3g_row240::java_f2i(v + 0.5f) : m3g_row240::java_f2i(v - 0.5f);
    };

    // Match pinned Java M3GMath min/max, including wrapping subtraction.
    auto m3g_clamp = [](int v, int lo, int hi) -> int {
        uint32_t value = uint32_t(v);
        uint32_t diff = uint32_t(hi) - value;
        value += diff & (0u - (diff >> 31)); // min(hi, v)
        diff = uint32_t(lo) - value;
        return int_bits(uint32_t(lo) - (diff & (0u - (diff >> 31)))); // max(lo, min)
    };

    uint32_t res_col = 0;
    for (unsigned shift = 0; shift <= 24; shift += 8) {
        const int bc = int((uint32_t(base_color) >> shift) & 0xFFu);
        float acc = float(bc);
        for (size_t t = 0; t < nt; ++t) {
            const int tc = int((uint32_t(t_colors[t]) >> shift) & 0xFFu);
            acc += w_vals[t] * float(tc - bc);
        }
        const int v = m3g_clamp(m3g_round(acc), 0, 255);
        res_col |= uint32_t(v) << shift;
    }
    morphed_color_f->i = int32_t(res_col);

    for (int p = 0; p < n_plans; ++p) {
        const MorphPlan& mp = plans[p];
        if (!mp.active) continue;
        if (mp.comp_type == 1) {
            const int8_t* b_raw = reinterpret_cast<const int8_t*>(static_cast<const ArrayStorage&>(*mp.base_arr).byte_data());
            const int8_t* t_raw[64];
            for (size_t t = 0; t < nt; ++t)
                t_raw[t] = reinterpret_cast<const int8_t*>(static_cast<const ArrayStorage&>(*mp.tgt_arr[t]).byte_data());
            int8_t* o_raw = reinterpret_cast<int8_t*>(mp.out_arr->begin_primitive_copy_write('B'));
            // Nonempty typed storage and disjoint output were checked above.
            // One Java arraycopy destination barrier; sources stay read-only.
            size_t i = 0;
#if defined(__ARM_NEON)
            const int lo_b = mp.is_unsigned ? 0 : -128, hi_b = mp.is_unsigned ? 255 : 127;
            const float32x4_t v_zero = vdupq_n_f32(0.0f);
            const float32x4_t v_p5 = vdupq_n_f32(0.5f), v_m5 = vdupq_n_f32(-0.5f);
            const float32x4_t v_lo_f = vdupq_n_f32(float(lo_b)), v_hi_f = vdupq_n_f32(float(hi_b));
            bool all_w_finite = true;
            for (size_t t = 0; t < nt; ++t) if (!std::isfinite(w_vals[t])) { all_w_finite = false; break; }
            if (all_w_finite) {
                for (; i + 4 <= mp.total; i += 4) {
                    int32_t bv_a[4];
                    if (mp.is_unsigned) {
                        bv_a[0] = uint8_t(b_raw[i]); bv_a[1] = uint8_t(b_raw[i + 1]);
                        bv_a[2] = uint8_t(b_raw[i + 2]); bv_a[3] = uint8_t(b_raw[i + 3]);
                    } else {
                        bv_a[0] = b_raw[i]; bv_a[1] = b_raw[i + 1];
                        bv_a[2] = b_raw[i + 2]; bv_a[3] = b_raw[i + 3];
                    }
                    const int32x4_t vbv = vld1q_s32(bv_a);
                    float32x4_t acc = vcvtq_f32_s32(vbv);
                    for (size_t t = 0; t < nt; ++t) {
                        int32_t tv_a[4];
                        const int8_t* tr = t_raw[t] + i;
                        if (mp.is_unsigned) {
                            tv_a[0] = uint8_t(tr[0]); tv_a[1] = uint8_t(tr[1]);
                            tv_a[2] = uint8_t(tr[2]); tv_a[3] = uint8_t(tr[3]);
                        } else {
                            tv_a[0] = tr[0]; tv_a[1] = tr[1];
                            tv_a[2] = tr[2]; tv_a[3] = tr[3];
                        }
                        const float32x4_t diff = vcvtq_f32_s32(vsubq_s32(vld1q_s32(tv_a), vbv));
                        acc = vaddq_f32(acc, vmulq_n_f32(diff, w_vals[t]));
                    }
                    const uint32x4_t gt0 = vcgtq_f32(acc, v_zero);
                    const float32x4_t rnd = vaddq_f32(acc, vbslq_f32(gt0, v_p5, v_m5));
                    const float32x4_t cl = vminq_f32(vmaxq_f32(rnd, v_lo_f), v_hi_f);
                    int32_t out_a[4];
                    vst1q_s32(out_a, vcvtq_s32_f32(cl));
                    o_raw[i] = int8_t(uint8_t(out_a[0]));
                    o_raw[i + 1] = int8_t(uint8_t(out_a[1]));
                    o_raw[i + 2] = int8_t(uint8_t(out_a[2]));
                    o_raw[i + 3] = int8_t(uint8_t(out_a[3]));
                }
            }
#endif
            for (; i < mp.total; ++i) {
                const int bv = mp.is_unsigned ? int(uint8_t(b_raw[i])) : int(b_raw[i]);
                float acc = float(bv);
                for (size_t t = 0; t < nt; ++t) {
                    const int tv = mp.is_unsigned ? int(uint8_t(t_raw[t][i])) : int(t_raw[t][i]);
                    acc += w_vals[t] * float(tv - bv);
                }
                const int v = m3g_clamp(m3g_round(acc), mp.is_unsigned ? 0 : -128, mp.is_unsigned ? 255 : 127);
                o_raw[i] = int8_t(uint8_t(v));
            }
        } else {
            const int16_t* b_raw = static_cast<const ArrayStorage&>(*mp.base_arr).short_data();
            const int16_t* t_raw[64];
            for (size_t t = 0; t < nt; ++t)
                t_raw[t] = static_cast<const ArrayStorage&>(*mp.tgt_arr[t]).short_data();
            int16_t* o_raw = reinterpret_cast<int16_t*>(mp.out_arr->begin_primitive_copy_write('S'));
            size_t i = 0;
#if defined(__ARM_NEON)
            const float32x4_t v_zero = vdupq_n_f32(0.0f);
            const float32x4_t v_p5 = vdupq_n_f32(0.5f), v_m5 = vdupq_n_f32(-0.5f);
            const float32x4_t v_lo_f = vdupq_n_f32(-32768.0f), v_hi_f = vdupq_n_f32(32767.0f);
            bool all_w_finite = true;
            for (size_t t = 0; t < nt; ++t) if (!std::isfinite(w_vals[t])) { all_w_finite = false; break; }
            if (all_w_finite) {
                for (; i + 4 <= mp.total; i += 4) {
                    const int32x4_t vbv = vmovl_s16(vld1_s16(b_raw + i));
                    float32x4_t acc = vcvtq_f32_s32(vbv);
                    for (size_t t = 0; t < nt; ++t) {
                        const int32x4_t vtv = vmovl_s16(vld1_s16(t_raw[t] + i));
                        const float32x4_t diff = vcvtq_f32_s32(vsubq_s32(vtv, vbv));
                        acc = vaddq_f32(acc, vmulq_n_f32(diff, w_vals[t]));
                    }
                    const uint32x4_t gt0 = vcgtq_f32(acc, v_zero);
                    const float32x4_t rnd = vaddq_f32(acc, vbslq_f32(gt0, v_p5, v_m5));
                    const float32x4_t cl = vminq_f32(vmaxq_f32(rnd, v_lo_f), v_hi_f);
                    vst1_s16(o_raw + i, vmovn_s32(vcvtq_s32_f32(cl)));
                }
            }
#endif
            for (; i < mp.total; ++i) {
                const int bv = int(b_raw[i]);
                float acc = float(bv);
                for (size_t t = 0; t < nt; ++t) acc += w_vals[t] * float(int(t_raw[t][i]) - bv);
                o_raw[i] = int16_t(m3g_clamp(m3g_round(acc), -32768, 32767));
            }
        }
    }
    dirty_arr->set(1, Value::of_i(0));
    ++stats.morph_blends;
    return true;
}

// ---------------------------------------------------------------------------
// Wave 3: Exact native equivalent of SkinnedMesh.applySkinning(VertexBuffer)
// matching SkinnedMesh.java:269-591 with zero Java heap allocations and
// bone-outer accumulation preserving exact bone 0..N-1 order per vertex.
// ---------------------------------------------------------------------------
static int node_transform_to_mat(int from, int target, float out[16]) {
    int paths[2][128], lengths[2] = {};
    for (int side = 0; side < 2; ++side) {
        int r = side ? target : from;
        if (!r) return -1;
        while (r) {
            if (lengths[side] >= 128 || !m3g_mesh242::standard_transformable(r)) return -1;
            for (int k = 0; k < lengths[side]; ++k) if (paths[side][k] == r) return -1;
            Value* pf = m3g_field(r, "parent", "Ljavax/microedition/m3g/Node;");
            if (!pf) return -1;
            paths[side][lengths[side]++] = r;
            r = pf->ref;
        }
    }
    if (from == target) { m3g_mesh242::identity_core(out); return 1; }
    if (paths[0][lengths[0] - 1] != paths[1][lengths[1] - 1]) return 0;
    int i = lengths[0] - 1, j = lengths[1] - 1;
    while (i >= 0 && j >= 0 && paths[0][i] == paths[1][j]) { --i; --j; }
    float acc[2][16], tmp[16], inv[16];
    m3g_mesh242::identity_core(acc[0]);
    m3g_mesh242::identity_core(acc[1]);
    const int counts[2] = {i + 1, j + 1};
    for (int side = 0; side < 2; ++side) {
        for (int k = counts[side] - 1; k >= 0; --k) {
            const int ref = paths[side][k];
            if (!m3g_mesh242::composite_core(ref, tmp)) return -1;
            m3g_mesh242::multiply_core(acc[side], tmp, acc[side]);
        }
    }
    if (!m3g_mesh242::inverse_core(acc[1], inv)) return -1;
    m3g_mesh242::multiply_core(inv, acc[0], out);
    for (int k = 0; k < 16; ++k) if (!std::isfinite(out[k])) return -1;
    return 1;
}

static inline bool monitor_free_for_current_thread(int ref);

#if defined(__GNUC__)
[[gnu::noinline]]
#endif
static bool skin_mesh_native(int sm_ref) {
    if (!batch5_dependency_ready("javax/microedition/m3g/SkinnedMesh", B5Trusted) ||
        !batch5_dependency_ready("javax/microedition/m3g/SkinnedMesh$BoneData", B5Trusted) ||
        !batch5_dependency_ready("javax/microedition/m3g/VertexArray", B5Trusted) ||
        !batch5_dependency_ready("javax/microedition/m3g/VertexBuffer", B5Trusted) ||
        !batch5_dependency_ready("javax/microedition/m3g/M3GMath", B5Trusted) ||
        !batch5_dependency_ready("javax/microedition/m3g/M3GVector", B5Trusted) ||
        !batch5_dependency_ready("java/util/Vector", B5Vector) ||
        !batch5_dependency_ready("javax/microedition/m3g/Transform", B5Transform) ||
        !batch5_dependency_ready("javax/microedition/m3g/Transformable", B5Trusted) ||
        !batch5_dependency_ready("javax/microedition/m3g/Node", B5Trusted)) return false;

    const int base = m3g_ref(sm_ref, "vertices", "Ljavax/microedition/m3g/VertexBuffer;");
    const int skinned = m3g_ref(sm_ref, "skinnedVertices", "Ljavax/microedition/m3g/VertexBuffer;");
    const int bones_mv = m3g_ref(sm_ref, "bones", "Ljavax/microedition/m3g/M3GVector;");
    if (!base || !skinned || base == skinned || !bones_mv) return false;
    if (!m3g_texture238::exact_class(base, "javax/microedition/m3g/VertexBuffer") ||
        !m3g_texture238::exact_class(skinned, "javax/microedition/m3g/VertexBuffer")) return false;

    const int bones_vec = m3g_ref(bones_mv, "elements", "Ljava/util/Vector;");
    if (!bones_vec || !monitor_free_for_current_thread(bones_vec)) return false;
    int num_bones = 0;
    if (!m3g_int(bones_vec, "elementCount", "I", num_bones) || num_bones <= 0 || num_bones > 256) return false;
    ArrayStorage* bones_data = m3g_array(m3g_ref(bones_vec, "elementData", "[Ljava/lang/Object;"),
                                         "[Ljava/lang/Object;", size_t(num_bones));
    if (!bones_data) return false;

    const int bpos_ref = m3g_ref(base, "positions", "Ljavax/microedition/m3g/VertexArray;");
    const int spos_ref = m3g_ref(skinned, "positions", "Ljavax/microedition/m3g/VertexArray;");
    if (!bpos_ref || !spos_ref || bpos_ref == spos_ref) return false;
    ArrayStorage* bpos_arr = nullptr, *spos_arr = nullptr;
    int nv = 0, nc = 0, ct = 0, snv = 0, snc = 0, sct = 0;
    if (!m3g_mesh242::vertex(bpos_ref, bpos_arr, nv, nc, ct) ||
        !m3g_mesh242::vertex(spos_ref, spos_arr, snv, snc, sct)) return false;
    if (nc > 3 || nv != snv || nc != snc || ct != sct || bpos_arr == spos_arr) return false;

    const int bnorm_ref = m3g_ref(base, "normals", "Ljavax/microedition/m3g/VertexArray;");
    const int snorm_ref = bnorm_ref ? m3g_ref(skinned, "normals", "Ljavax/microedition/m3g/VertexArray;") : 0;
    ArrayStorage* bnorm_arr = nullptr, *snorm_arr = nullptr;
    int bnt = 0, snt = 0;
    const bool has_norm = (bnorm_ref != 0 && snorm_ref != 0);
    if (bnorm_ref && !snorm_ref) return false;
    if (has_norm) {
        int bnn = 0, bnc = 0, snn = 0, snnc = 0;
        if (bnorm_ref == snorm_ref ||
            !m3g_mesh242::vertex(bnorm_ref, bnorm_arr, bnn, bnc, bnt) ||
            !m3g_mesh242::vertex(snorm_ref, snorm_arr, snn, snnc, snt)) return false;
        if (bnn != nv || bnc != 3 || nc != 3 || snn != nv || snnc != 3 || bnorm_arr == snorm_arr) return false;
    }

    int base_scale_bits = 0;
    const int base_bias_ref = m3g_ref(base, "positionBias", "[F");
    const int skin_bias_ref = m3g_ref(skinned, "positionBias", "[F");
    ArrayStorage* base_bias = m3g_array(base_bias_ref, "[F", 3);
    ArrayStorage* skin_bias = m3g_array(skin_bias_ref, "[F", 3);
    Value* skin_scale_f = m3g_field(skinned, "positionScale", "F");
    if (!m3g_int(base, "positionScale", "F", base_scale_bits) ||
        !base_bias || !skin_bias || base_bias == skin_bias || !skin_scale_f) return false;

    const float scale = bits_f(base_scale_bits);
    const float biasX = bits_f(base_bias->get(0).i);
    const float biasY = bits_f(base_bias->get(1).i);
    const float biasZ = bits_f(base_bias->get(2).i);
    if (!std::isfinite(scale) || !std::isfinite(biasX) || !std::isfinite(biasY) || !std::isfinite(biasZ)) return false;

    struct SkinBone { float m[16], w; int start, end; };
    SkinBone sbones[256];
    for (int b = 0; b < num_bones; ++b) {
        const int bd = bones_data->get(size_t(b)).ref;
        if (!bd || !m3g_texture238::exact_class(bd, "javax/microedition/m3g/SkinnedMesh$BoneData")) return false;
        const int bone_node = m3g_ref(bd, "bone", "Ljavax/microedition/m3g/Node;");
        const int init_tr = m3g_ref(bd, "initialTransform", "Ljavax/microedition/m3g/Transform;");
        int fv = 0, cnt = 0, wt = 0;
        if (!bone_node || !init_tr || !m3g_texture238::exact_class(init_tr, "javax/microedition/m3g/Transform") ||
            !m3g_int(bd, "firstVertex", "I", fv) || !m3g_int(bd, "numVertices", "I", cnt) ||
            !m3g_int(bd, "weight", "I", wt)) return false;
        if (fv < 0 || cnt < 1 || fv > nv - cnt || wt <= 0) return false;
        float init_m[16], b2m[16];
        if (!read_transform(init_tr, init_m)) return false;
        for (int k = 0; k < 16; ++k) if (!std::isfinite(init_m[k])) return false;
        const int tr_rc = node_transform_to_mat(bone_node, sm_ref, b2m);
        if (tr_rc < 0) return false;
        if (tr_rc == 0) m3g_mesh242::identity_core(b2m);
        m3g_mesh242::multiply_core(b2m, init_m, sbones[b].m);
        for (int k = 0; k < 16; ++k) if (!std::isfinite(sbones[b].m[k])) return false;
        sbones[b].start = fv;
        sbones[b].end = fv + cnt;
        sbones[b].w = float(wt);
    }

    // Persistent scratch buffers (VM thread only, zero per-frame allocations).
    static std::vector<float> s_base_p, s_base_n, s_acc_p, s_acc_n, s_wsum, s_final_p, s_final_n;
    const size_t unv = size_t(nv);
    s_base_p.resize(unv * 3u);
    s_acc_p.assign(unv * 3u, 0.0f);
    s_wsum.assign(unv, 0.0f);
    s_final_p.resize(unv * size_t(nc));
    if (has_norm) {
        s_base_n.resize(unv * 3u);
        s_acc_n.assign(unv * 3u, 0.0f);
        s_final_n.resize(unv * 3u);
    }

    using m3g_mesh242::add; using m3g_mesh242::sub; using m3g_mesh242::mul;
    using m3g_mesh242::dot; using m3g_mesh242::divf; using m3g_mesh242::invsqrt;

    if (ct == 1) {
        const int8_t* raw = reinterpret_cast<const int8_t*>(static_cast<const ArrayStorage&>(*bpos_arr).byte_data());
        for (size_t i = 0; i < unv; ++i) {
            const size_t off = i * size_t(nc);
            s_base_p[i * 3u + 0u] = add(mul(float(raw[off]), scale), biasX);
            s_base_p[i * 3u + 1u] = add(mul(float(raw[off + 1u]), scale), biasY);
            s_base_p[i * 3u + 2u] = nc > 2 ? add(mul(float(raw[off + 2u]), scale), biasZ) : 0.0f;
        }
    } else {
        const int16_t* raw = static_cast<const ArrayStorage&>(*bpos_arr).short_data();
        for (size_t i = 0; i < unv; ++i) {
            const size_t off = i * size_t(nc);
            s_base_p[i * 3u + 0u] = add(mul(float(raw[off]), scale), biasX);
            s_base_p[i * 3u + 1u] = add(mul(float(raw[off + 1u]), scale), biasY);
            s_base_p[i * 3u + 2u] = nc > 2 ? add(mul(float(raw[off + 2u]), scale), biasZ) : 0.0f;
        }
    }
    if (has_norm) {
        if (bnt == 1) {
            const int8_t* raw = reinterpret_cast<const int8_t*>(static_cast<const ArrayStorage&>(*bnorm_arr).byte_data());
            for (size_t i = 0; i < unv * 3u; ++i) s_base_n[i] = float(raw[i]);
        } else {
            const int16_t* raw = static_cast<const ArrayStorage&>(*bnorm_arr).short_data();
            for (size_t i = 0; i < unv * 3u; ++i) s_base_n[i] = float(raw[i]);
        }
    }

    // Bone-outer loop: exact bone 0..num_bones-1 accumulation order per vertex.
    float* const acc_p = s_acc_p.data();
    float* const acc_n = has_norm ? s_acc_n.data() : nullptr;
    float* const wsum = s_wsum.data();
    const float* const base_p = s_base_p.data();
    const float* const base_n = has_norm ? s_base_n.data() : nullptr;
    for (int b = 0; b < num_bones; ++b) {
        const float* const m = sbones[b].m;
        const float w = sbones[b].w;
        const int lo = sbones[b].start, hi = sbones[b].end;
        for (int v = lo; v < hi; ++v) {
            const size_t i3 = size_t(v) * 3u;
            const float x = base_p[i3], y = base_p[i3 + 1u], z = base_p[i3 + 2u];
            acc_p[i3 + 0u] = add(acc_p[i3 + 0u], mul(add(dot(m[0], x, m[1], y, m[2], z), m[3]), w));
            acc_p[i3 + 1u] = add(acc_p[i3 + 1u], mul(add(dot(m[4], x, m[5], y, m[6], z), m[7]), w));
            acc_p[i3 + 2u] = add(acc_p[i3 + 2u], mul(add(dot(m[8], x, m[9], y, m[10], z), m[11]), w));
            wsum[size_t(v)] = add(wsum[size_t(v)], w);
            if (has_norm) {
                const float nx = base_n[i3], ny = base_n[i3 + 1u], nz = base_n[i3 + 2u];
                acc_n[i3 + 0u] = add(acc_n[i3 + 0u], mul(dot(m[0], nx, m[1], ny, m[2], nz), w));
                acc_n[i3 + 1u] = add(acc_n[i3 + 1u], mul(dot(m[4], nx, m[5], ny, m[6], nz), w));
                acc_n[i3 + 2u] = add(acc_n[i3 + 2u], mul(dot(m[8], nx, m[9], ny, m[10], nz), w));
            }
        }
    }

    float minX = 3.4028235e38f, maxX = -3.4028235e38f;
    float minY = 3.4028235e38f, maxY = -3.4028235e38f;
    float minZ = (nc > 2) ? 3.4028235e38f : biasZ;
    float maxZ = (nc > 2) ? -3.4028235e38f : biasZ;
    float* const fp = s_final_p.data();
    float* const fn = has_norm ? s_final_n.data() : nullptr;

    for (size_t i = 0; i < unv; ++i) {
        const size_t i3 = i * 3u;
        const size_t off = i * size_t(nc);
        const float ws = wsum[i];
        float fx, fy, fz;
        if (ws > 0.0001f) {
            const float iw = divf(1.0f, ws);
            fx = mul(acc_p[i3], iw);
            fy = mul(acc_p[i3 + 1u], iw);
            fz = mul(acc_p[i3 + 2u], iw);
        } else {
            fx = base_p[i3]; fy = base_p[i3 + 1u]; fz = base_p[i3 + 2u];
        }
        if (!std::isfinite(fx) || !std::isfinite(fy) || (nc > 2 && !std::isfinite(fz))) return false;
        fp[off] = fx; fp[off + 1u] = fy;
        if (fx < minX) minX = fx;
        if (fx > maxX) maxX = fx;
        if (fy < minY) minY = fy;
        if (fy > maxY) maxY = fy;
        if (nc > 2) {
            fp[off + 2u] = fz;
            if (fz < minZ) minZ = fz;
            if (fz > maxZ) maxZ = fz;
        }
        if (has_norm) {
            float nx, ny, nz;
            const float onx = base_n[i3], ony = base_n[i3 + 1u], onz = base_n[i3 + 2u];
            if (ws > 0.0001f) {
                const float ax = acc_n[i3], ay = acc_n[i3 + 1u], az = acc_n[i3 + 2u];
                const float lenSq = dot(ax, ax, ay, ay, az, az);
                if (lenSq > 0.0001f) {
                    const float il = invsqrt(lenSq);
                    const float origSq = dot(onx, onx, ony, ony, onz, onz);
                    const float origLen = mul(origSq, invsqrt(origSq));
                    nx = mul(mul(ax, il), origLen);
                    ny = mul(mul(ay, il), origLen);
                    nz = mul(mul(az, il), origLen);
                } else {
                    nx = onx; ny = ony; nz = onz;
                }
            } else {
                nx = onx; ny = ony; nz = onz;
            }
            if (!std::isfinite(nx) || !std::isfinite(ny) || !std::isfinite(nz)) return false;
            fn[i3] = nx; fn[i3 + 1u] = ny; fn[i3 + 2u] = nz;
        }
    }

    const float quantMax = (ct == 1) ? 127.0f : 32767.0f;
    const float halfX = mul(sub(maxX, minX), 0.5f);
    const float halfY = mul(sub(maxY, minY), 0.5f);
    const float halfZ = mul(sub(maxZ, minZ), 0.5f);
    const float maxHalfYZ = halfY > halfZ ? halfY : halfZ;
    const float maxHalf = halfX > maxHalfYZ ? halfX : maxHalfYZ;
    float newScale = (maxHalf > 0.0f) ? divf(maxHalf, quantMax) : scale;
    if (newScale == 0.0f) newScale = 1.0f;
    const float newBiasX = mul(add(minX, maxX), 0.5f);
    const float newBiasY = mul(add(minY, maxY), 0.5f);
    const float newBiasZ = mul(add(minZ, maxZ), 0.5f);
    const float newInvScale = divf(1.0f, newScale);
    if (!std::isfinite(newScale) || !std::isfinite(newInvScale) ||
        !std::isfinite(newBiasX) || !std::isfinite(newBiasY) || !std::isfinite(newBiasZ)) return false;

    auto m3g_round = [](float v) -> int {
        return v > 0.0f ? m3g_row240::java_f2i(add(v, 0.5f)) : m3g_row240::java_f2i(sub(v, 0.5f));
    };

    // Commit quantized positions, pose-fitted scale/bias, and quantized normals.
    const size_t total = unv * size_t(nc);
    const float newBias[3] = {newBiasX, newBiasY, newBiasZ};
    if (ct == 1) {
        int8_t* out = reinterpret_cast<int8_t*>(spos_arr->begin_primitive_copy_write('B'));
        for (size_t i = 0; i < total; ++i) {
            const float qv = mul(sub(fp[i], newBias[i % size_t(nc)]), newInvScale);
            out[i] = int8_t(m3g_mesh242::imax(-128, m3g_mesh242::imin(127, m3g_round(qv))));
        }
    } else {
        int16_t* out = reinterpret_cast<int16_t*>(spos_arr->begin_primitive_copy_write('S'));
        for (size_t i = 0; i < total; ++i) {
            const float qv = mul(sub(fp[i], newBias[i % size_t(nc)]), newInvScale);
            out[i] = int16_t(m3g_mesh242::imax(-32768, m3g_mesh242::imin(32767, m3g_round(qv))));
        }
    }
    skin_scale_f->i = f_bits(newScale);
    if (!skin_bias->write_floats(0, newBias, 3)) {
        for (size_t k = 0; k < 3; ++k) skin_bias->set(k, Value::of_i(f_bits(newBias[k])));
    }
    if (has_norm) {
        const size_t ntot = unv * 3u;
        if (snt == 1) {
            int8_t* out = reinterpret_cast<int8_t*>(snorm_arr->begin_primitive_copy_write('B'));
            for (size_t i = 0; i < ntot; ++i)
                out[i] = int8_t(m3g_mesh242::imax(-128, m3g_mesh242::imin(127, m3g_round(fn[i]))));
        } else {
            int16_t* out = reinterpret_cast<int16_t*>(snorm_arr->begin_primitive_copy_write('S'));
            for (size_t i = 0; i < ntot; ++i)
                out[i] = int16_t(m3g_mesh242::imax(-32768, m3g_mesh242::imin(32767, m3g_round(fn[i]))));
        }
    }
    ++stats.skin_blends;
    return true;
}

// Intrinsic 18: Graphics3D.queueNode(Node, Transform, int)V
// Walks Group/World/Mesh/MorphingMesh/Sprite3D subtrees on a C++ stack with zero new Transform().
// ---------------------------------------------------------------------------
#if defined(__GNUC__)
[[gnu::noinline]]
#endif
static bool intrinsic_queue_node(int self, int root_node, int root_tr, int root_alpha) {
    if (!frontend_enabled || !root_node) return false;
    if (!m3g_texture238::exact_class(self, "javax/microedition/m3g/Graphics3D")) {
        ++stats.queue_fallbacks; return false;
    }
    int cur_count = 0;
    if (!m3g_int(self, "renderOpCount", "I", cur_count) || cur_count < 0) {
        ++stats.queue_fallbacks; return false;
    }
    ArrayStorage* int_data = m3g_array(m3g_ref(self, "renderIntData", "[I"), "[I", 0);
    ArrayStorage* alpha_data = m3g_array(m3g_ref(self, "renderAlphaData", "[I"), "[I", 0);
    ArrayStorage* obj_data = m3g_array(m3g_ref(self, "renderObjData", "[Ljava/lang/Object;"), "[Ljava/lang/Object;", 0);
    ArrayStorage* idx_data = m3g_array(m3g_ref(self, "renderIndices", "[I"), "[I", 0);
    if (!int_data || !alpha_data || !obj_data || !idx_data) {
        ++stats.queue_fallbacks; return false;
    }
    const size_t cap = std::min({int_data->size() / 3u, alpha_data->size(),
                                 obj_data->size() / 4u, idx_data->size()});

    struct PendingOp {
        int geom, tris, app, layer, blended, scope, alpha;
        float mat[16];
    };
    std::vector<PendingOp> ops;
    ops.reserve(32);
    std::vector<int> dirty_morphs;
    std::vector<int> dirty_skins;

    float root_m[16];
    if (root_tr) {
        if (!read_transform(root_tr, root_m)) { ++stats.queue_fallbacks; return false; }
    } else {
        mat_identity(root_m);
    }

    struct FrameItem {
        int node;
        int parent_alpha;
        bool has_parent_m;
        float mat[16];
    };
    std::vector<FrameItem> stack;
    stack.reserve(32);
    FrameItem init{};
    init.node = root_node;
    init.parent_alpha = root_alpha;
    init.has_parent_m = root_tr != 0;
    std::memcpy(init.mat, root_m, sizeof(root_m));
    stack.push_back(init);

    auto classify_node = [](int ref) -> int {
        // 0=other (Camera/Light), 1=exact Mesh, 2=exact Sprite3D, 3=exact Group/World,
        // 4=exact MorphingMesh (Batch 5), 5=exact SkinnedMesh (Wave 3), -1=unsupported subclass
        if (ref <= 0 || size_t(ref) >= VMS_HEAP(g_heap).size()) return -1;
        const int cid = VMS_HEAP(g_heap)[size_t(ref)].cls;
        if (cid < 0 || size_t(cid) >= VMS_CL(g_classes).size()) return -1;
        const std::string& nm = VMS_CL(g_classes)[size_t(cid)].name;
        if (nm == "javax/microedition/m3g/Mesh") return 1;
        if (nm == "javax/microedition/m3g/Sprite3D") return 2;
        if (nm == "javax/microedition/m3g/Group" || nm == "javax/microedition/m3g/World") return 3;
        if (scene5_enabled && nm == "javax/microedition/m3g/MorphingMesh") return 4;
        if (scene5_enabled && nm == "javax/microedition/m3g/SkinnedMesh") return 5;
        if (nm == "javax/microedition/m3g/Camera" || nm == "javax/microedition/m3g/Light") return 0;
        return -1; // custom subclass -> fall back to Java
    };

    int visited = 0;
    while (!stack.empty()) {
        if (++visited > 2048) { ++stats.queue_fallbacks; return false; }
        const FrameItem cur = stack.back();
        stack.pop_back();
        int rendering = 0, alpha_bits = 0, node_scope = 0;
        if (!m3g_int(cur.node, "rendering", "Z", rendering) ||
            !m3g_int(cur.node, "alphaFactor", "F", alpha_bits) ||
            !m3g_int(cur.node, "scope", "I", node_scope)) {
            ++stats.queue_fallbacks; return false;
        }
        if (!rendering) continue;
        const int af = (cur.parent_alpha * m3g_row240::java_f2i(bits_f(alpha_bits) * 256.0f)) >> 8;
        const int kind = classify_node(cur.node);
        if (kind < 0) { ++stats.queue_fallbacks; return false; }
        if (kind == 1 || kind == 4 || kind == 5) { // Mesh, MorphingMesh, or SkinnedMesh
            int vb = m3g_ref(cur.node, "vertices", "Ljavax/microedition/m3g/VertexBuffer;");
            if (kind == 4) {
                ArrayStorage* t_arr = m3g_array(m3g_ref(cur.node, "targets", "[Ljavax/microedition/m3g/VertexBuffer;"),
                                                "[Ljavax/microedition/m3g/VertexBuffer;", 0);
                if (t_arr && t_arr->size() > 0 && vb) {
                    const int mvb = m3g_ref(cur.node, "morphedVertices", "Ljavax/microedition/m3g/VertexBuffer;");
                    ArrayStorage* db = m3g_array(m3g_ref(cur.node, "dirtyBits", "[Z"), "[Z", 2);
                    if (!mvb || !db) { ++stats.queue_fallbacks; return false; }
                    if (db->get(1).i != 0) dirty_morphs.push_back(cur.node);
                    vb = mvb;
                }
                ++stats.morph_hits;
            } else if (kind == 5) {
                const int bones_mv = m3g_ref(cur.node, "bones", "Ljavax/microedition/m3g/M3GVector;");
                const int bones_vec = bones_mv ? m3g_ref(bones_mv, "elements", "Ljava/util/Vector;") : 0;
                int num_bones = 0;
                if (!bones_vec || !m3g_int(bones_vec, "elementCount", "I", num_bones)) {
                    ++stats.queue_fallbacks; return false;
                }
                if (num_bones > 0 && vb) {
                    const int svb = m3g_ref(cur.node, "skinnedVertices", "Ljavax/microedition/m3g/VertexBuffer;");
                    if (!svb) { ++stats.queue_fallbacks; return false; } // Frame 1: let Java duplicate once
                    dirty_skins.push_back(cur.node);
                    vb = svb;
                }
                ++stats.skin_hits;
            }
            ArrayStorage* ibs = m3g_array(m3g_ref(cur.node, "submeshes", "[Ljavax/microedition/m3g/IndexBuffer;"),
                                          "[Ljavax/microedition/m3g/IndexBuffer;", 0);
            ArrayStorage* apps = m3g_array(m3g_ref(cur.node, "appearances", "[Ljavax/microedition/m3g/Appearance;"),
                                           "[Ljavax/microedition/m3g/Appearance;", 0);
            if (!ibs || !apps || ibs->size() != apps->size()) { ++stats.queue_fallbacks; return false; }
            for (size_t i = 0; i < ibs->size(); ++i) {
                const int app = apps->get(i).ref;
                if (!app) continue;
                if (!m3g_texture238::exact_class(app, "javax/microedition/m3g/Appearance")) {
                    ++stats.queue_fallbacks; return false;
                }
                int layer = 0, blended = 0;
                if (!m3g_int(app, "layer", "I", layer)) { ++stats.queue_fallbacks; return false; }
                const int cm = m3g_ref(app, "compositingMode", "Ljavax/microedition/m3g/CompositingMode;");
                if (cm) {
                    int bm = 68;
                    if (!m3g_int(cm, "blending", "I", bm)) { ++stats.queue_fallbacks; return false; }
                    blended = (bm != 68) ? 1 : 0;
                }
                PendingOp op{};
                op.geom = vb; op.tris = ibs->get(i).ref; op.app = app;
                op.layer = layer; op.blended = blended; op.scope = node_scope; op.alpha = af;
                std::memcpy(op.mat, cur.mat, sizeof(cur.mat));
                ops.push_back(op);
            }
        } else if (kind == 2) { // Sprite3D
            const int app = m3g_ref(cur.node, "appearance", "Ljavax/microedition/m3g/Appearance;");
            if (!app) continue;
            if (!m3g_texture238::exact_class(app, "javax/microedition/m3g/Appearance")) {
                ++stats.queue_fallbacks; return false;
            }
            int layer = 0, blended = 0;
            if (!m3g_int(app, "layer", "I", layer)) { ++stats.queue_fallbacks; return false; }
            const int cm = m3g_ref(app, "compositingMode", "Ljavax/microedition/m3g/CompositingMode;");
            if (cm) {
                int bm = 68;
                if (!m3g_int(cm, "blending", "I", bm)) { ++stats.queue_fallbacks; return false; }
                blended = (bm != 68) ? 1 : 0;
            }
            PendingOp op{};
            op.geom = cur.node; op.tris = 0; op.app = app;
            op.layer = layer; op.blended = blended; op.scope = node_scope; op.alpha = af;
            std::memcpy(op.mat, cur.mat, sizeof(cur.mat));
            ops.push_back(op);
        } else if (kind == 3) { // Group / World
            const int first = m3g_ref(cur.node, "firstChild", "Ljavax/microedition/m3g/Node;");
            if (!first) continue;
            // Collect children in forward order, then push in reverse to preserve exact DFS order.
            std::vector<FrameItem> children;
            int child = first;
            int guard_c = 0;
            do {
                if (++guard_c > 1024) { ++stats.queue_fallbacks; return false; }
                const int ck = classify_node(child);
                if (ck < 0) { ++stats.queue_fallbacks; return false; }
                if (ck > 0) {
                    FrameItem ci{};
                    ci.node = child;
                    ci.parent_alpha = af;
                    ci.has_parent_m = true;
                    float cm[16];
                    if (!read_composite(child, cm)) { ++stats.queue_fallbacks; return false; }
                    if (cur.has_parent_m) mat_mul(cur.mat, cm, ci.mat);
                    else std::memcpy(ci.mat, cm, sizeof(cm));
                    children.push_back(ci);
                }
                child = m3g_ref(child, "right", "Ljavax/microedition/m3g/Node;");
                if (!child) { ++stats.queue_fallbacks; return false; }
            } while (child != first);
            for (auto it = children.rbegin(); it != children.rend(); ++it) stack.push_back(*it);
        }
    }

    // Validate already-populated slot Transforms & MorphingMesh capacity BEFORE mutating state.
    const size_t new_count = size_t(cur_count) + ops.size();
    if (new_count > 4096) { ++stats.queue_fallbacks; return false; }
    const int tr_cid = m3g_texture238::class_id("javax/microedition/m3g/Transform");
    if (tr_cid < 0 || VMS_CL(g_classes)[size_t(tr_cid)].init_state != 2) {
        ++stats.queue_fallbacks; return false;
    }
    const Field* tr_mat_f = find_field(tr_cid, "matrix", "[F");
    if (!tr_mat_f || tr_mat_f->is_static || tr_mat_f->slot < 0) {
        ++stats.queue_fallbacks; return false;
    }
    for (size_t k = 0; k < ops.size(); ++k) {
        const size_t slot = size_t(cur_count) + k;
        if (slot < cap) {
            const int tr_ref = obj_data->get(slot * 4u + 3u).ref;
            if (tr_ref != 0 && !m3g_texture238::exact_class(tr_ref, "javax/microedition/m3g/Transform")) {
                ++stats.queue_fallbacks; return false;
            }
        }
    }
    if (!m3g_field(self, "renderOpCount", "I")) { ++stats.queue_fallbacks; return false; }

    // Commit any dirty MorphingMesh & SkinnedMesh vertex updates before mutating render queue arrays.
    for (int mm_ref : dirty_morphs) {
        if (!morph_mesh_native(mm_ref)) { ++stats.queue_fallbacks; return false; }
    }
    for (int sm_ref : dirty_skins) {
        if (!skin_mesh_native(sm_ref)) { ++stats.queue_fallbacks; return false; }
    }

    // Grow render queue arrays natively when new_count > cap (matches Graphics3D.checkRenderOpQueueSize).
    if (new_count > cap) {
        size_t new_cap = cap * 2u;
        if (new_cap < new_count) new_cap = new_count;
        const int old_idx_r = m3g_ref(self, "renderIndices", "[I");
        const int old_int_r = m3g_ref(self, "renderIntData", "[I");
        const int old_obj_r = m3g_ref(self, "renderObjData", "[Ljava/lang/Object;");
        const int old_alp_r = m3g_ref(self, "renderAlphaData", "[I");
        const int new_idx_r = alloc_array("[I", new_cap);
        const int new_int_r = alloc_array("[I", new_cap * 3u);
        const int new_obj_r = alloc_array("[Ljava/lang/Object;", new_cap * 4u);
        const int new_alp_r = alloc_array("[I", new_cap);
        auto copy_elems = [](int src_r, int dst_r) {
            const auto& src = VMS_HEAP(g_heap)[size_t(src_r)].elems;
            auto& dst = VMS_HEAP(g_heap)[size_t(dst_r)].elems;
            const size_t n = std::min(src.size(), dst.size());
            for (size_t i = 0; i < n; ++i) dst.set(i, src.get(i));
        };
        copy_elems(old_idx_r, new_idx_r);
        copy_elems(old_int_r, new_int_r);
        copy_elems(old_obj_r, new_obj_r);
        copy_elems(old_alp_r, new_alp_r);
        if (Value* f = m3g_field(self, "renderIndices", "[I")) f->ref = new_idx_r;
        if (Value* f = m3g_field(self, "renderIntData", "[I")) f->ref = new_int_r;
        if (Value* f = m3g_field(self, "renderObjData", "[Ljava/lang/Object;")) f->ref = new_obj_r;
        if (Value* f = m3g_field(self, "renderAlphaData", "[I")) f->ref = new_alp_r;
    }

    // Lazily populate any null Transform slot in renderObjData[slot*4 + 3] (matches queueRenderOp).
    const int obj_arr_ref = m3g_ref(self, "renderObjData", "[Ljava/lang/Object;");
    for (size_t k = 0; k < ops.size(); ++k) {
        const size_t slot = size_t(cur_count) + k;
        if (VMS_HEAP(g_heap)[size_t(obj_arr_ref)].elems.get(slot * 4u + 3u).ref == 0) {
            const int tr_r = alloc_obj(tr_cid);
            const int mat_r = alloc_array("[F", 16);
            static const float kIdentity[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
            (void)VMS_HEAP(g_heap)[size_t(mat_r)].elems.write_floats(0, kIdentity, 16);
            VMS_HEAP(g_heap)[size_t(tr_r)].fields[size_t(tr_mat_f->slot)] = Value::of_ref(mat_r);
            VMS_HEAP(g_heap)[size_t(obj_arr_ref)].elems.set(slot * 4u + 3u, Value::of_ref(tr_r));
        }
    }

    // Re-fetch array pointers after any heap vector growth from alloc_obj / alloc_array.
    int_data = m3g_array(m3g_ref(self, "renderIntData", "[I"), "[I", new_count * 3u);
    alpha_data = m3g_array(m3g_ref(self, "renderAlphaData", "[I"), "[I", new_count);
    obj_data = m3g_array(obj_arr_ref, "[Ljava/lang/Object;", new_count * 4u);
    idx_data = m3g_array(m3g_ref(self, "renderIndices", "[I"), "[I", new_count);
    Value* count_field = m3g_field(self, "renderOpCount", "I");
    if (!int_data || !alpha_data || !obj_data || !idx_data || !count_field) {
        ++stats.queue_fallbacks; return false;
    }
    for (size_t k = 0; k < ops.size(); ++k) {
        const size_t slot = size_t(cur_count) + k;
        const PendingOp& op = ops[k];
        int_data->set(slot * 3u + 0u, Value::of_i(op.layer));
        int_data->set(slot * 3u + 1u, Value::of_i(op.blended));
        int_data->set(slot * 3u + 2u, Value::of_i(op.scope));
        alpha_data->set(slot, Value::of_i(op.alpha));
        obj_data->set(slot * 4u + 0u, Value::of_ref(op.geom));
        obj_data->set(slot * 4u + 1u, Value::of_ref(op.tris));
        obj_data->set(slot * 4u + 2u, Value::of_ref(op.app));
        write_transform(obj_data->get(slot * 4u + 3u).ref, op.mat);
        idx_data->set(slot, Value::of_i(int(slot)));
    }
    count_field->i = int(new_count);
    ++stats.queue_hits;
    return true;
}

static inline bool monitor_free_for_current_thread(int ref) {
    const auto& obj = VMS_HEAP(g_heap)[size_t(ref)];
    if ((obj.aux_flags & Obj::AuxMonitor) == 0) return true;
    auto it = VMS_EXEC(g_monitors).find(ref);
    return it == VMS_EXEC(g_monitors).end() || !it->second.owner || it->second.owner == &current_context();
}

// Compute Node.getTransformTo(target, out) matching Node.java:309-362.
// Returns: 1 = reachable & invertible (out written),
//          0 = different roots (out untouched),
//         -1 = non-invertible targetToRoot (ArithmeticException in Java),
//         -2 = malformed / unsupported (caller must fall back to Java).
static inline int compute_node_transform_to(int node, int target, float out[16]) {
    if (node == target) { mat_identity(out); return 1; }
    int path_node[64], path_target[64];
    int n_node = 0, n_target = 0;
    for (int cur = node; cur != 0; ) {
        if (n_node >= 64) return -2;
        path_node[n_node++] = cur;
        cur = m3g_ref(cur, "parent", "Ljavax/microedition/m3g/Node;");
    }
    for (int cur = target; cur != 0; ) {
        if (n_target >= 64) return -2;
        path_target[n_target++] = cur;
        cur = m3g_ref(cur, "parent", "Ljavax/microedition/m3g/Node;");
    }
    if (n_node == 0 || n_target == 0 || path_node[n_node - 1] != path_target[n_target - 1]) return 0;
    int i = n_node - 1, j = n_target - 1;
    while (i >= 0 && j >= 0 && path_node[i] == path_target[j]) { --i; --j; }
    const int lca_node = i + 1, lca_target = j + 1;
    float this_to_lca[16], target_to_lca[16], tmp[16];
    mat_identity(this_to_lca);
    for (int k = lca_node - 1; k >= 0; --k) {
        if (!read_composite(path_node[k], tmp)) return -2;
        mat_mul(this_to_lca, tmp, this_to_lca);
    }
    mat_identity(target_to_lca);
    for (int k = lca_target - 1; k >= 0; --k) {
        if (!read_composite(path_target[k], tmp)) return -2;
        mat_mul(target_to_lca, tmp, target_to_lca);
    }
    float inv_target[16];
    if (!mat_invert_exact(target_to_lca, inv_target)) return -1;
    mat_mul(inv_target, this_to_lca, out);
    return 1;
}

static inline void pick_get_va_bounds(int backing_ref, const ArrayStorage& backing, int comp_type,
                                      int num_verts, int16_t out_min[3], int16_t out_max[3]);
static inline bool pick_check_ib_bounds(int idx_ref, const ArrayStorage& idx_arr, size_t count, int num_verts);

// ---------------------------------------------------------------------------
// Intrinsic 19: Graphics3D.renderSubmesh(VertexBuffer, IndexBuffer, Appearance, Transform, int, int)V
// Eliminates interpreted Java texture/matrix/viewport setup before _submesh242.
// ---------------------------------------------------------------------------
// Grows Triangle.result[] identically to Triangle.ensurePool(totalTris) in C++
// with strict GC-root publication before each sub-allocation.
static ArrayStorage* ensure_triangle_pool(int tri_cid, size_t total_tris) {
    if (tri_cid < 0 || size_t(tri_cid) >= VMS_CL(g_classes).size() ||
        VMS_CL(g_classes)[size_t(tri_cid)].init_state != 2) return nullptr;
    Value* pool_stat = m3g_texture238::stat(tri_cid, 20, "result", "[Ljavax/microedition/m3g/Triangle;");
    if (!pool_stat) return nullptr;
    const size_t need = total_tris * 2u;
    ArrayStorage* cur = pool_stat->ref ? m3g_array(pool_stat->ref, "[Ljavax/microedition/m3g/Triangle;", 0) : nullptr;
    const size_t old_len = cur ? cur->size() : 0u;
    if (cur && old_len >= need) return cur;
    if (r4::state.active || need == 0 || need > (1u << 17)) return nullptr;
    if (m3g_submesh242::g_queue_batch.recording) m3g_submesh242::g_queue_batch.flush();

    const Field* f_colors = find_field(tri_cid, "colors", "[I");
    const Field* f_invw = find_field(tri_cid, "invW", "[F");
    const Field* f_v = find_field(tri_cid, "v", "[F");
    const Field* f_t = find_field(tri_cid, "t", "[[F");
    if (!f_colors || !f_invw || !f_v || !f_t ||
        f_colors->is_static || f_invw->is_static || f_v->is_static || f_t->is_static) return nullptr;
    const int s_c = f_colors->slot, s_iw = f_invw->slot, s_v = f_v->slot, s_t = f_t->slot;

    const int old_ref = pool_stat->ref;
    const int new_ref = alloc_array("[Ljavax/microedition/m3g/Triangle;", need);
    if (old_len > 0 && old_ref > 0) {
        VMS_HEAP(g_heap)[size_t(new_ref)].elems.copy_from(
            VMS_HEAP(g_heap)[size_t(old_ref)].elems, 0, 0, old_len);
    }
    pool_stat = m3g_texture238::stat(tri_cid, 20, "result", "[Ljavax/microedition/m3g/Triangle;");
    if (!pool_stat) return nullptr;
    pool_stat->ref = new_ref;

    static const float kOnes[3] = {1.0f, 1.0f, 1.0f};
    for (size_t i = old_len; i < need; ++i) {
        const int tri = alloc_obj(tri_cid);
        VMS_HEAP(g_heap)[size_t(new_ref)].elems.set(i, Value::of_ref(tri));
        const int c_arr = alloc_array("[I", 3);
        VMS_HEAP(g_heap)[size_t(tri)].fields[size_t(s_c)] = Value::of_ref(c_arr);
        const int iw_arr = alloc_array("[F", 3);
        VMS_HEAP(g_heap)[size_t(tri)].fields[size_t(s_iw)] = Value::of_ref(iw_arr);
        if (!VMS_HEAP(g_heap)[size_t(iw_arr)].elems.write_floats(0, kOnes, 3)) {
            for (size_t k = 0; k < 3; ++k)
                VMS_HEAP(g_heap)[size_t(iw_arr)].elems.set(k, Value::of_i(f_bits(1.0f)));
        }
        const int v_arr = alloc_array("[F", 12);
        VMS_HEAP(g_heap)[size_t(tri)].fields[size_t(s_v)] = Value::of_ref(v_arr);
        const int t_arr = alloc_array("[[F", 4);
        VMS_HEAP(g_heap)[size_t(tri)].fields[size_t(s_t)] = Value::of_ref(t_arr);
        for (size_t u = 0; u < 4; ++u) {
            const int tu_arr = alloc_array("[F", 6);
            VMS_HEAP(g_heap)[size_t(t_arr)].elems.set(u, Value::of_ref(tu_arr));
        }
    }
    return m3g_array(new_ref, "[Ljavax/microedition/m3g/Triangle;", need);
}

struct FlushLightCache {
    bool populated = false;
    int num_lights = 0;
};

#if defined(__GNUC__)
[[gnu::noinline]]
#endif
static bool intrinsic_render_submesh(int self, int vertices, int triangles, int appearance,
                                     int transform, int scope, int alpha_factor,
                                     FlushLightCache* flush_lights = nullptr) {
    if (!frontend_enabled || !m3g_submesh242::enabled()) return false;
    if (!vertices || !triangles || !appearance) { ++stats.submesh_fallbacks; return false; } // preserve Java NPE
    if (!m3g_texture238::exact_class(self, "javax/microedition/m3g/Graphics3D") ||
        !m3g_texture238::exact_class(vertices, "javax/microedition/m3g/VertexBuffer") ||
        !m3g_texture238::exact_class(appearance, "javax/microedition/m3g/Appearance")) {
        ++stats.submesh_fallbacks; return false;
    }
    const int target = m3g_ref(self, "target", "Ljava/lang/Object;");
    const int cam = m3g_ref(self, "currCam", "Ljavax/microedition/m3g/Camera;");
    if (!target || !cam) {
        if (Value* af = m3g_field(self, "currAlphaFactor", "I")) af->i = alpha_factor;
        ++stats.submesh_hits; return true;
    }
    int cam_scope = 0;
    if (!m3g_int(cam, "scope", "I", cam_scope)) { ++stats.submesh_fallbacks; return false; }
    if ((scope & cam_scope) == 0) {
        if (Value* af = m3g_field(self, "currAlphaFactor", "I")) af->i = alpha_factor;
        ++stats.submesh_hits; return true;
    }

    int hints = 0, vw = 0, vh = 0, near_bits = 0, far_bits = 0;
    if (!m3g_int(self, "hints", "I", hints) || (hints & 2) != 0 || // AA stays Java
        !m3g_int(self, "vieww", "I", vw) || !m3g_int(self, "viewh", "I", vh) ||
        !m3g_int(self, "near", "F", near_bits) || !m3g_int(self, "far", "F", far_bits)) {
        ++stats.submesh_fallbacks; return false;
    }

    // Check lighting / normals (Graphics3D.java:760-838).
    const int material = m3g_ref(appearance, "material", "Ljavax/microedition/m3g/Material;");
    const int vert_norms = m3g_ref(vertices, "normals", "Ljavax/microedition/m3g/VertexArray;");
    const int curr_lights = m3g_ref(self, "currLights", "Ljavax/microedition/m3g/M3GVector;");
    const int curr_light_trans = m3g_ref(self, "currLightTrans", "Ljavax/microedition/m3g/M3GVector;");
    int num_lights = 0;
    if (curr_lights) {
        const int vec_el = m3g_ref(curr_lights, "elements", "Ljava/util/Vector;");
        if (!vec_el || !m3g_int(vec_el, "elementCount", "I", num_lights)) {
            ++stats.submesh_fallbacks; return false;
        }
    }
    const bool has_lighting = (vert_norms != 0 && material != 0 && num_lights > 0);
    if (has_lighting && !lit5_enabled) {
        ++stats.submesh_fallbacks; return false;
    }
    if (num_lights < 0 || num_lights > 32) {
        ++stats.submesh_fallbacks; return false;
    }
    const int normal_mat_ref = (vert_norms != 0 && material != 0)
        ? m3g_ref(self, "normalMatrix", "Ljavax/microedition/m3g/Transform;")
        : 0;
    if (vert_norms != 0 && material != 0) {
        if (!normal_mat_ref || !m3g_texture238::exact_class(normal_mat_ref, "javax/microedition/m3g/Transform")) {
            ++stats.submesh_fallbacks; return false;
        }
    }
    // Validate and snapshot light transforms BEFORE any state mutation (skipped when
    // already computed & published for this flushRenderQueue pass!).
    const bool reuse_flush_lights = (flush_lights && flush_lights->populated && flush_lights->num_lights == num_lights);
    float light_mats[32][16];
    bool light_has_tr[32];
    if (num_lights > 0 && lit5_enabled && !reuse_flush_lights) {
        const int cl_vec = m3g_ref(curr_lights, "elements", "Ljava/util/Vector;");
        const int lt_vec = curr_light_trans ? m3g_ref(curr_light_trans, "elements", "Ljava/util/Vector;") : 0;
        if (!cl_vec || !lt_vec || !monitor_free_for_current_thread(cl_vec) || !monitor_free_for_current_thread(lt_vec)) {
            ++stats.submesh_fallbacks; return false;
        }
        int lt_cnt = 0;
        if (!m3g_int(lt_vec, "elementCount", "I", lt_cnt) || lt_cnt < num_lights) {
            ++stats.submesh_fallbacks; return false;
        }
        ArrayStorage* lt_data = m3g_array(m3g_ref(lt_vec, "elementData", "[Ljava/lang/Object;"), "[Ljava/lang/Object;", size_t(num_lights));
        if (!lt_data) { ++stats.submesh_fallbacks; return false; }
        for (int li = 0; li < num_lights; ++li) {
            const int ltr = lt_data->get(size_t(li)).ref;
            if (ltr == 0) {
                light_has_tr[li] = false;
            } else {
                if (!m3g_texture238::exact_class(ltr, "javax/microedition/m3g/Transform") ||
                    !read_transform(ltr, light_mats[li])) {
                    ++stats.submesh_fallbacks; return false;
                }
                light_has_tr[li] = true;
            }
        }
    }

    int cm = m3g_ref(appearance, "compositingMode", "Ljavax/microedition/m3g/CompositingMode;");
    if (!cm) cm = m3g_ref(self, "defaultCompositing", "Ljavax/microedition/m3g/CompositingMode;");
    int blend_mode = 68;
    if (!cm || !m3g_int(cm, "blending", "I", blend_mode)) { ++stats.submesh_fallbacks; return false; }
    const int cb_ref = compositing_blender_ref(blend_mode);
    if (cb_ref < 0) { ++stats.submesh_fallbacks; return false; }

    int shading = 165, culling = 160, winding = 168, two_sided = 0, local_cam = 0, persp_i = 0;
    const int pmode = m3g_ref(appearance, "polygonMode", "Ljavax/microedition/m3g/PolygonMode;");
    if (pmode) {
        if (!m3g_int(pmode, "shading", "I", shading) ||
            !m3g_int(pmode, "culling", "I", culling) ||
            !m3g_int(pmode, "winding", "I", winding) ||
            !m3g_int(pmode, "twoSidedLighting", "Z", two_sided) ||
            !m3g_int(pmode, "localCameraLighting", "Z", local_cam) ||
            !m3g_int(pmode, "perspectiveCorrection", "Z", persp_i)) {
            ++stats.submesh_fallbacks; return false;
        }
    }
    const int fog = m3g_ref(appearance, "fog", "Ljavax/microedition/m3g/Fog;");
    int proj_type = 0;
    float proj_m[16];
    bool cam_was_dirty = false;
    if (!read_camera_projection(cam, proj_type, proj_m, &cam_was_dirty)) { ++stats.submesh_fallbacks; return false; }
    const bool perspective = (fog != 0) || (persp_i != 0 && proj_type != 49);

    const int vert_pos = m3g_ref(vertices, "positions", "Ljavax/microedition/m3g/VertexArray;");
    int pos_count = 0, pos_scale_bits = 0;
    ArrayStorage* pos_bias_arr = m3g_array(m3g_ref(vertices, "positionBias", "[F"), "[F", 3);
    if (!vert_pos || !pos_bias_arr ||
        !m3g_int(vert_pos, "numVertices", "I", pos_count) ||
        !m3g_int(vertices, "positionScale", "F", pos_scale_bits)) {
        ++stats.submesh_fallbacks; return false;
    }
    const size_t vert_len = size_t(pos_count) * 4u;

    // Pre-check scratch buffers & Triangle pool capacity BEFORE mutating state.
    const int idx_arr_ref = m3g_ref(triangles, "indices", "[I");
    ArrayStorage* idx_arr = m3g_array(idx_arr_ref, "[I", 0);
    if (!idx_arr) { ++stats.submesh_fallbacks; return false; }
    const int total_tris = int(idx_arr->size() / 3u);

    const int tri_cid = m3g_texture238::class_id("javax/microedition/m3g/Triangle");
    const int gcid = m3g_texture238::class_id("javax/microedition/m3g/Graphics3D");
    if (tri_cid < 0 || gcid < 0 || VMS_CL(g_classes)[size_t(tri_cid)].init_state != 2) {
        ++stats.submesh_fallbacks; return false;
    }
    ArrayStorage* pool = ensure_triangle_pool(tri_cid, size_t(total_tris));
    if (!pool) { ++stats.submesh_fallbacks; return false; } // Re-fetch arrays below in case ensure_triangle_pool grew g_heap
    idx_arr = m3g_array(idx_arr_ref, "[I", 0);
    pos_bias_arr = m3g_array(m3g_ref(vertices, "positionBias", "[F"), "[F", 3);
    if (!idx_arr || !pos_bias_arr) { ++stats.submesh_fallbacks; return false; }

    int vert_clip_ref = m3g_ref(self, "vertClip", "[F");
    ArrayStorage* vert_clip = m3g_array(vert_clip_ref, "[F", vert_len);
    const int tex_verts_ref = m3g_ref(self, "texVerts", "[[F");
    ArrayStorage* tex_verts = m3g_array(tex_verts_ref, "[[F", 4);
    const int renderable_ref = m3g_ref(self, "renderableTriangles", "[I");
    ArrayStorage* renderable = m3g_array(renderable_ref, "[I", 1);
    if (!tex_verts || !renderable) { ++stats.submesh_fallbacks; return false; }

    auto gstat_arr = [&](int key, const char* nm, const char* desc, size_t need) -> ArrayStorage* {
        Value* v = m3g_texture238::stat(gcid, key, nm, desc);
        return v ? m3g_array(v->ref, desc, need) : nullptr;
    };
    ArrayStorage* app_textures = m3g_array(m3g_ref(appearance, "textures", "[Ljavax/microedition/m3g/Texture2D;"),
                                           "[Ljavax/microedition/m3g/Texture2D;", 4);
    ArrayStorage* vb_tcs = m3g_array(m3g_ref(vertices, "texCoords", "[Ljavax/microedition/m3g/VertexArray;"),
                                     "[Ljavax/microedition/m3g/VertexArray;", 4);
    ArrayStorage* vb_tc_scale = m3g_array(m3g_ref(vertices, "texCoordScale", "[F"), "[F", 4);
    ArrayStorage* vb_tc_bias = m3g_array(m3g_ref(vertices, "texCoordBias", "[[F"), "[[F", 4);
    ArrayStorage* g_textures = gstat_arr(29, "textures", "[Ljavax/microedition/m3g/Texture2D;", 4);
    ArrayStorage* g_rep_s = gstat_arr(30, "texRepeatS", "[Z", 4);
    ArrayStorage* g_rep_t = gstat_arr(31, "texRepeatT", "[Z", 4);
    ArrayStorage* g_textr = m3g_array(m3g_ref(self, "textr", "[Ljavax/microedition/m3g/Transform;"),
                                      "[Ljavax/microedition/m3g/Transform;", 4);
    ArrayStorage* g_mips = gstat_arr(32, "mipModes", "[Ljavax/microedition/m3g/Graphics3DPipelines$MipmapMode;", 4);
    ArrayStorage* g_blends = gstat_arr(33, "texBlenders", "[Ljavax/microedition/m3g/Graphics3DPipelines$TextureBlender;", 4);
    ArrayStorage* g_wraps = gstat_arr(34, "texWrappers", "[Ljavax/microedition/m3g/Graphics3DPipelines$TextureWrapper;", 4);
    ArrayStorage* g_filters = gstat_arr(35, "texFilter", "[Ljavax/microedition/m3g/Graphics3D$TextureFilter;", 4);
    ArrayStorage* g_scale_bias = m3g_array(m3g_ref(self, "scaleBias", "[F"), "[F", 4);
    ArrayStorage* g_tex_sb = m3g_array(m3g_ref(self, "texScaleBias", "[F"), "[F", 4);
    if (!app_textures || !vb_tcs || !vb_tc_scale || !vb_tc_bias || !g_textures ||
        !g_rep_s || !g_rep_t || !g_textr || !g_mips || !g_blends || !g_wraps ||
        !g_filters || !g_scale_bias || !g_tex_sb) {
        ++stats.submesh_fallbacks; return false;
    }

    // Validate every active texture unit BEFORE touching any field.
    struct TexUnitPlan {
        int tex_ref, tc_ref, img_w, img_h, mip_ref, blend_ref, wrap_ref, filter_ref;
        bool rep_s, rep_t;
        float mat[16];
        ArrayStorage* dst_verts;
    };
    TexUnitPlan tplans[4];
    int active_units = 0;
    float running_tsb3 = bits_f(g_tex_sb->get(3).i);
    for (int i = 0; i < 4; ++i) {
        const int t = app_textures->get(size_t(i)).ref;
        const int tc = t ? vb_tcs->get(size_t(i)).ref : 0;
        if (!t || !tc) continue;
        const int img = m3g_ref(t, "texImage", "Ljavax/microedition/m3g/Image2D;");
        if (!img) { ++stats.submesh_fallbacks; return false; }
        int ws = 0, wt = 0, lf = 0, imf = 0, bl = 0, npot = 0, iw = 0, ih = 0, fmt = 0, tc_comp = 0;
        if (!m3g_int(t, "wraps", "I", ws) || !m3g_int(t, "wrapt", "I", wt) ||
            !m3g_int(t, "levelFilter", "I", lf) || !m3g_int(t, "imageFilter", "I", imf) ||
            !m3g_int(t, "blending", "I", bl) || !m3g_int(t, "isNPOT", "Z", npot) ||
            !m3g_int(img, "width", "I", iw) || !m3g_int(img, "height", "I", ih) ||
            !m3g_int(img, "format", "I", fmt) || !m3g_int(tc, "numComponents", "I", tc_comp) ||
            (tc_comp != 2 && tc_comp != 3)) {
            ++stats.submesh_fallbacks; return false;
        }
        const int u = active_units;
        int tv_ref = tex_verts->get(size_t(u)).ref;
        ArrayStorage* dst_tv = m3g_array(tv_ref, "[F", vert_len);
        const int mip_r = mipmap_mode_ref(lf);
        const int bl_r = texture_blender_ref(((bl & 7) << 3) | (fmt & 7));
        const int wr_r = coord_wrapper_ref(ws == 241, wt == 241, npot != 0);
        const int fl_r = texture_filter_ref(imf == 209);
        if (mip_r < 0 || bl_r < 0 || wr_r < 0 || fl_r < 0) { ++stats.submesh_fallbacks; return false; }

        float tm[16], comp_m[16];
        mat_identity(tm);
        mat_post_scale(tm, float(iw), float(ih), 1.0f);
        if (!read_composite(t, comp_m)) { ++stats.submesh_fallbacks; return false; }
        mat_mul(tm, comp_m, tm);
        const float ts0 = bits_f(vb_tc_scale->get(size_t(i)).i);
        float tb1 = 0.0f, tb2 = 0.0f, tb3 = running_tsb3;
        ArrayStorage* b_arr = m3g_array(vb_tc_bias->get(size_t(i)).ref, "[F", size_t(tc_comp));
        if (b_arr) {
            tb1 = bits_f(b_arr->get(0).i);
            tb2 = bits_f(b_arr->get(1).i);
            if (tc_comp == 3) { tb3 = bits_f(b_arr->get(2).i); running_tsb3 = tb3; }
        }
        mat_post_translate(tm, tb1, tb2, tb3);
        mat_post_scale(tm, ts0, ts0, ts0);

        tplans[u].tex_ref = t; tplans[u].tc_ref = tc;
        tplans[u].img_w = iw; tplans[u].img_h = ih;
        tplans[u].mip_ref = mip_r; tplans[u].blend_ref = bl_r;
        tplans[u].wrap_ref = wr_r; tplans[u].filter_ref = fl_r;
        tplans[u].rep_s = (ws == 241); tplans[u].rep_t = (wt == 241);
        std::memcpy(tplans[u].mat, tm, sizeof(tm));
        tplans[u].dst_verts = dst_tv;
        ++active_units;
    }
    const int tex_mode_ref = texturing_mode_ref(active_units);
    if (tex_mode_ref < 0) { ++stats.submesh_fallbacks; return false; }

    Value* active_stat = m3g_texture238::stat(gcid, 0, "ACTIVE_TEXTURE_UNITS", "B");
    Value* af_field = m3g_field(self, "currAlphaFactor", "I");
    Value* comp_field = m3g_field(self, "compBlender", "Ljavax/microedition/m3g/Graphics3DPipelines$CompositingBlender;");
    Value* tmode_field = m3g_field(self, "texMode", "Ljavax/microedition/m3g/Graphics3D$TexturingMode;");
    const int pm_ref = m3g_ref(self, "projectionMatrix", "Ljavax/microedition/m3g/Transform;");
    const int mv_ref = m3g_ref(self, "modelViewTr", "Ljavax/microedition/m3g/Transform;");
    const int tr_ref = m3g_ref(self, "tr", "Ljavax/microedition/m3g/Transform;");
    if (!active_stat || !af_field || !comp_field || !tmode_field || !pm_ref || !mv_ref || !tr_ref) {
        ++stats.submesh_fallbacks; return false;
    }

    // Build modelViewTr = currCamTransInv * transform, clipTr = proj * modelView * T(bias) * S(scale).
    float mv[16];
    mat_identity(mv);
    const int cam_inv = m3g_ref(self, "currCamTransInv", "Ljavax/microedition/m3g/Transform;");
    float ci_mat[16];
    bool has_cam_inv = false;
    if (cam_inv) {
        if (!read_transform(cam_inv, ci_mat)) { ++stats.submesh_fallbacks; return false; }
        mat_mul(mv, ci_mat, mv);
        has_cam_inv = true;
    }
    if (transform) {
        float tm[16];
        if (!read_transform(transform, tm)) { ++stats.submesh_fallbacks; return false; }
        mat_mul(mv, tm, mv);
    }
    const float sb0 = bits_f(pos_scale_bits);
    const float sb1 = bits_f(pos_bias_arr->get(0).i);
    const float sb2 = bits_f(pos_bias_arr->get(1).i);
    const float sb3 = bits_f(pos_bias_arr->get(2).i);
    float clip_m[16];
    mat_mul(proj_m, mv, clip_m);
    mat_post_translate(clip_m, sb1, sb2, sb3);
    mat_post_scale(clip_m, sb0, sb0, sb0);

    // Save texScaleBias[3] in case run_raster declines and Java re-runs.
    const int saved_tsb3 = g_tex_sb->get(3).i;

    // O(1) 8-corner local-AABB frustum pre-cull: rejects completely off-screen submeshes
    // BEFORE transforming every vertex into vertClip and scanning every triangle index.
    if (pos_count >= 4 && total_tris >= 0 && total_tris <= (1 << 20) &&
        VMS_RS(g_m3g_row240_enabled) &&
        m3g_texture238::exact_class(vert_pos, "javax/microedition/m3g/VertexArray") &&
        (!has_lighting || (m3g_texture238::exact_class(vert_norms, "javax/microedition/m3g/VertexArray") &&
                           m3g_texture238::exact_class(material, "javax/microedition/m3g/Material")))) {
        int pos_nc = 0, pos_ct = 0;
        if (m3g_int(vert_pos, "numComponents", "I", pos_nc) && pos_nc == 3 &&
            m3g_int(vert_pos, "componentType", "I", pos_ct) && (pos_ct == 1 || pos_ct == 2)) {
            const int pos_backing_ref = m3g_ref(
                vert_pos, pos_ct == 1 ? "vertArrayByteSize" : "vertArrayShortSize", pos_ct == 1 ? "[B" : "[S");
            ArrayStorage* pos_backing = m3g_array(pos_backing_ref, pos_ct == 1 ? "[B" : "[S", size_t(pos_count) * 3u);
            bool clip_finite = (pos_backing != nullptr);
            for (int k = 0; clip_finite && k < 16; ++k) clip_finite = std::isfinite(clip_m[k]);
            if (clip_finite && pick_check_ib_bounds(idx_arr_ref, *idx_arr, size_t(total_tris) * 3u, pos_count)) {
                int16_t rmin[3], rmax[3];
                pick_get_va_bounds(pos_backing_ref, *pos_backing, pos_ct, pos_count, rmin, rmax);
                unsigned aabb_out = 0x3Fu;
                for (int c = 0; c < 8 && aabb_out != 0u; ++c) {
                    const float lx = float((c & 1) ? rmax[0] : rmin[0]);
                    const float ly = float((c & 2) ? rmax[1] : rmin[1]);
                    const float lz = float((c & 4) ? rmax[2] : rmin[2]);
                    const float vx = clip_m[0] * lx + clip_m[1] * ly + clip_m[2] * lz + clip_m[3];
                    const float vy = clip_m[4] * lx + clip_m[5] * ly + clip_m[6] * lz + clip_m[7];
                    const float vz = clip_m[8] * lx + clip_m[9] * ly + clip_m[10] * lz + clip_m[11];
                    const float vw2 = clip_m[12] * lx + clip_m[13] * ly + clip_m[14] * lz + clip_m[15];
                    if (!std::isfinite(vx) || !std::isfinite(vy) || !std::isfinite(vz) || !std::isfinite(vw2)) {
                        aabb_out = 0u;
                        break;
                    }
                    const float tol = (std::fabs(vx) + std::fabs(vy) + std::fabs(vz) + std::fabs(vw2)) * 1.0e-5f + 1.0e-4f;
                    unsigned oc = 0u;
                    if (vx < -vw2 - tol) oc |= 1u;
                    if (vx >  vw2 + tol) oc |= 2u;
                    if (vy < -vw2 - tol) oc |= 4u;
                    if (vy >  vw2 + tol) oc |= 8u;
                    if (vz < -vw2 - tol) oc |= 16u;
                    if (vz >  vw2 + tol) oc |= 32u;
                    aabb_out &= oc;
                }
                if (aabb_out != 0u) {
                    commit_camera_projection(cam, proj_type, proj_m, cam_was_dirty);
                    if (cam_was_dirty) write_transform(pm_ref, proj_m);
                    af_field->i = alpha_factor;
                    comp_field->ref = cb_ref;
                    active_stat->i = active_units;
                    tmode_field->ref = tex_mode_ref;
                    renderable->set(0, Value::of_i(0));
                    if (ArrayStorage* tsb = m3g_array(m3g_ref(self, "texScaleBias", "[F"), "[F", 4))
                        tsb->set(3, Value::of_i(f_bits(running_tsb3)));
                    ++m3g_submesh242::calls;
                    m3g_submesh242::culled += uint64_t(total_tris);
                    m3g_assembly242::culled += uint64_t(total_tris);
                    ++m3g_submesh242::raster_attempts;
                    ++m3g_submesh242::raster_draws;
                    m3g_submesh242::last_raster_done = true;
                    ++stats.submesh_hits;
                    ++stats.cull_short_hits;
                    ++stats.aabb_cull_hits;
                    if (has_lighting) ++stats.lit_submesh_hits;
                    return true;
                }
            }
        }
    }

    // Transform clip-space positions FIRST so completely off-screen / backface-culled
    // submeshes (72% in Snake III, 49% in 3D Super Ball) skip texVerts, normalMatrix
    // inversion, eyePos transform, light setup, and Java scratch writes!
    if (!vert_clip) {
        if (m3g_submesh242::g_queue_batch.recording) m3g_submesh242::g_queue_batch.flush();
        vert_clip_ref = alloc_array("[F", vert_len);
        if (Value* vcf = m3g_field(self, "vertClip", "[F")) vcf->ref = vert_clip_ref;
        vert_clip = m3g_array(vert_clip_ref, "[F", vert_len);
        idx_arr = m3g_array(idx_arr_ref, "[I", 0);
        tex_verts = m3g_array(tex_verts_ref, "[[F", 4);
        renderable = m3g_array(renderable_ref, "[I", 1);
        g_scale_bias = m3g_array(m3g_ref(self, "scaleBias", "[F"), "[F", 4);
        g_tex_sb = m3g_array(m3g_ref(self, "texScaleBias", "[F"), "[F", 4);
        g_textures = gstat_arr(29, "textures", "[Ljavax/microedition/m3g/Texture2D;", 4);
        g_rep_s = gstat_arr(30, "texRepeatS", "[Z", 4);
        g_rep_t = gstat_arr(31, "texRepeatT", "[Z", 4);
        g_textr = m3g_array(m3g_ref(self, "textr", "[Ljavax/microedition/m3g/Transform;"), "[Ljavax/microedition/m3g/Transform;", 4);
        g_mips = gstat_arr(32, "mipModes", "[Ljavax/microedition/m3g/Graphics3DPipelines$MipmapMode;", 4);
        g_blends = gstat_arr(33, "texBlenders", "[Ljavax/microedition/m3g/Graphics3DPipelines$TextureBlender;", 4);
        g_wraps = gstat_arr(34, "texWrappers", "[Ljavax/microedition/m3g/Graphics3DPipelines$TextureWrapper;", 4);
        g_filters = gstat_arr(35, "texFilter", "[Ljavax/microedition/m3g/Graphics3D$TextureFilter;", 4);
        af_field = m3g_field(self, "currAlphaFactor", "I");
        comp_field = m3g_field(self, "compBlender", "Ljavax/microedition/m3g/Graphics3DPipelines$CompositingBlender;");
        tmode_field = m3g_field(self, "texMode", "Ljavax/microedition/m3g/Graphics3D$TexturingMode;");
        active_stat = m3g_texture238::stat(gcid, 0, "ACTIVE_TEXTURE_UNITS", "B");
        for (int u = 0; u < active_units; ++u) {
            tplans[u].dst_verts = tex_verts ? m3g_array(tex_verts->get(size_t(u)).ref, "[F", vert_len) : nullptr;
        }
    }
    if (!vert_clip || !transform_vertex_array_into(clip_m, vert_pos, vert_clip)) {
        if (ArrayStorage* tsb = m3g_array(m3g_ref(self, "texScaleBias", "[F"), "[F", 4))
            tsb->set(3, Value::of_i(saved_tsb3));
        ++stats.submesh_fallbacks; return false;
    }

    if (pos_count > 0 && total_tris >= 0 && total_tris <= (1 << 20) &&
        VMS_RS(g_m3g_row240_enabled) &&
        (!has_lighting || (m3g_texture238::exact_class(vert_norms, "javax/microedition/m3g/VertexArray") &&
                           m3g_texture238::exact_class(material, "javax/microedition/m3g/Material")))) {
        const float* vc = reinterpret_cast<const float*>(vert_clip->raw_payload());
        const int32_t* raw_idx = static_cast<const ArrayStorage&>(*idx_arr).int_data();
        if (vc && raw_idx) {
            bool can_fast_cull = true;
            unsigned all_out = 0x3Fu;
            for (int v = 0; v < pos_count; ++v) {
                const float vx = vc[4 * v], vy = vc[4 * v + 1], vz = vc[4 * v + 2], vw = vc[4 * v + 3];
                if (!std::isfinite(vx) || !std::isfinite(vy) || !std::isfinite(vz) || !std::isfinite(vw)) {
                    can_fast_cull = false; break;
                }
                unsigned oc = 0u;
                if (vx < -vw) oc |= 1u;
                if (vx >  vw) oc |= 2u;
                if (vy < -vw) oc |= 4u;
                if (vy >  vw) oc |= 8u;
                if (vz < -vw) oc |= 16u;
                if (vz >  vw) oc |= 32u;
                all_out &= oc;
            }
            bool any_survives = false;
            if (can_fast_cull) {
                if (all_out != 0u || total_tris == 0) {
                    const size_t n_idx = size_t(total_tris) * 3u;
                    const uint32_t u_pos = uint32_t(pos_count);
                    for (size_t k = 0; k < n_idx; ++k) {
                        if (uint32_t(raw_idx[k]) >= u_pos) { can_fast_cull = false; break; }
                    }
                } else {
                    const bool cw_wind = (winding == 169);
                    const uint32_t u_pos = uint32_t(pos_count);
                    for (int t = 0; t < total_tris; ++t) {
                        const int i0 = raw_idx[3 * t], i1 = raw_idx[3 * t + 1], i2 = raw_idx[3 * t + 2];
                        if (uint32_t(i0) >= u_pos || uint32_t(i1) >= u_pos || uint32_t(i2) >= u_pos) {
                            can_fast_cull = false; break;
                        }
                        const float* p0 = vc + size_t(i0) * 4u;
                        const float* p1 = vc + size_t(i1) * 4u;
                        const float* p2 = vc + size_t(i2) * 4u;
                        const float a = m3g_mesh242::sub(m3g_mesh242::mul(p0[0], p1[1]), m3g_mesh242::mul(p0[1], p1[0]));
                        const float b = m3g_mesh242::sub(m3g_mesh242::mul(p1[0], p2[1]), m3g_mesh242::mul(p1[1], p2[0]));
                        const float c = m3g_mesh242::sub(m3g_mesh242::mul(p2[0], p0[1]), m3g_mesh242::mul(p2[1], p0[0]));
                        const bool ccw = m3g_mesh242::add(m3g_mesh242::add(m3g_mesh242::mul(a, p2[3]),
                                                                           m3g_mesh242::mul(b, p0[3])),
                                                          m3g_mesh242::mul(c, p1[3])) > 0.0f;
                        const bool front = cw_wind ^ ccw;
                        if ((culling == 160 && !front) || (culling == 161 && front)) continue;
                        if ((p0[0] < -p0[3] && p1[0] < -p1[3] && p2[0] < -p2[3]) ||
                            (p0[0] >  p0[3] && p1[0] >  p1[3] && p2[0] >  p2[3]) ||
                            (p0[1] < -p0[3] && p1[1] < -p1[3] && p2[1] < -p2[3]) ||
                            (p0[1] >  p0[3] && p1[1] >  p1[3] && p2[1] >  p2[3]) ||
                            (p0[2] < -p0[3] && p1[2] < -p1[3] && p2[2] < -p2[3]) ||
                            (p0[2] >  p0[3] && p1[2] >  p1[3] && p2[2] >  p2[3]))
                            continue;
                        any_survives = true;
                        break;
                    }
                }
            }
            if (can_fast_cull && !any_survives) {
                commit_camera_projection(cam, proj_type, proj_m, cam_was_dirty);
                if (cam_was_dirty) write_transform(pm_ref, proj_m);
                af_field->i = alpha_factor;
                comp_field->ref = cb_ref;
                active_stat->i = active_units;
                tmode_field->ref = tex_mode_ref;
                renderable->set(0, Value::of_i(0));
                if (ArrayStorage* tsb = m3g_array(m3g_ref(self, "texScaleBias", "[F"), "[F", 4))
                    tsb->set(3, Value::of_i(f_bits(running_tsb3)));
                ++m3g_submesh242::calls;
                m3g_submesh242::culled += uint64_t(total_tris);
                m3g_assembly242::culled += uint64_t(total_tris);
                ++m3g_submesh242::raster_attempts;
                ++m3g_submesh242::raster_draws;
                m3g_submesh242::last_raster_done = true;
                ++stats.submesh_hits;
                ++stats.cull_short_hits;
                if (has_lighting) ++stats.lit_submesh_hits;
                return true;
            }
        }
    }

    float normal_m[16], eye_m[16];
    if (vert_norms != 0 && material != 0) {
        mat_invert_transpose_or_identity(mv, normal_m);
        std::memcpy(eye_m, mv, sizeof(eye_m));
        mat_post_translate(eye_m, sb1, sb2, sb3);
        mat_post_scale(eye_m, sb0, sb0, sb0);
    }
    float light_pos_buf[32 * 4], light_dir_buf[32 * 4];
    float last_light_vec[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    if (num_lights > 0 && lit5_enabled && !reuse_flush_lights) {
        for (int li = 0; li < num_lights; ++li) {
            float lt[16];
            mat_identity(lt);
            if (has_cam_inv) mat_mul(lt, ci_mat, lt);
            if (light_has_tr[li]) mat_mul(lt, light_mats[li], lt);
            // Transform [0, 0, 0, 1] -> column 3 of lt
            light_pos_buf[li * 4 + 0] = lt[3];
            light_pos_buf[li * 4 + 1] = lt[7];
            light_pos_buf[li * 4 + 2] = lt[11];
            light_pos_buf[li * 4 + 3] = lt[15];
            // Transform [0, 0, -1, 0] -> negated column 2 of lt
            float dx = -lt[2], dy = -lt[6], dz = -lt[10];
            const float dir_len = m3g_fast_inv_sqrt(dx * dx + dy * dy + dz * dz);
            if (dir_len > 0.0f) { dx *= dir_len; dy *= dir_len; dz *= dir_len; }
            light_dir_buf[li * 4 + 0] = dx;
            light_dir_buf[li * 4 + 1] = dy;
            light_dir_buf[li * 4 + 2] = dz;
            light_dir_buf[li * 4 + 3] = 0.0f;
            last_light_vec[0] = dx; last_light_vec[1] = dy; last_light_vec[2] = dz; last_light_vec[3] = 0.0f;
        }
    }

    // Viewport matrix tr (Graphics3D.java:873-884).
    const float f_near = bits_f(near_bits), f_far = bits_f(far_bits);
    float vp_m[16];
    mat_identity(vp_m);
    const float z_scale = 0.5f * (f_far - f_near) * 32200.0f;
    if (z_scale != 0.0f) {
        mat_post_scale(vp_m, float(vw) * 0.5f, -float(vh) * 0.5f, z_scale);
        mat_post_translate(vp_m, 1.0f, -1.0f, 1.0f + (f_near * 32200.0f) / z_scale);
    } else {
        mat_post_translate(vp_m, 0.0f, 0.0f, f_near * 32200.0f);
        mat_post_scale(vp_m, float(vw) * 0.5f, -float(vh) * 0.5f, 0.0f);
        mat_post_translate(vp_m, 1.0f, -1.0f, 0.0f);
    }

    // Publish submesh state and transform texture coords in bulk C++.
    commit_camera_projection(cam, proj_type, proj_m, cam_was_dirty);
    af_field->i = alpha_factor;
    comp_field->ref = cb_ref;
    write_transform(pm_ref, proj_m);
    write_transform(mv_ref, mv);
    g_scale_bias->set(0, Value::of_i(pos_scale_bits));
    g_scale_bias->set(1, Value::of_i(f_bits(sb1)));
    g_scale_bias->set(2, Value::of_i(f_bits(sb2)));
    g_scale_bias->set(3, Value::of_i(f_bits(sb3)));

    active_stat->i = active_units;
    float ident[16];
    mat_identity(ident);
    for (int u = 0; u < active_units; ++u) {
        const TexUnitPlan& tp = tplans[u];
        g_textures->set(size_t(u), Value::of_ref(tp.tex_ref));
        g_rep_s->set(size_t(u), Value::of_i(tp.rep_s ? 1 : 0));
        g_rep_t->set(size_t(u), Value::of_i(tp.rep_t ? 1 : 0));
        ArrayStorage* dst_tv = tp.dst_verts;
        if (!dst_tv) {
            const int nref = alloc_array("[F", vert_len);
            tex_verts->set(size_t(u), Value::of_ref(nref));
            dst_tv = m3g_array(nref, "[F", vert_len);
        }
        if (!dst_tv || !transform_vertex_array_into(tp.mat, tp.tc_ref, dst_tv)) {
            g_tex_sb->set(3, Value::of_i(saved_tsb3));
            ++stats.submesh_fallbacks; return false;
        }
        g_mips->set(size_t(u), Value::of_ref(tp.mip_ref));
        g_blends->set(size_t(u), Value::of_ref(tp.blend_ref));
        g_wraps->set(size_t(u), Value::of_ref(tp.wrap_ref));
        g_filters->set(size_t(u), Value::of_ref(tp.filter_ref));
        write_transform(g_textr->get(size_t(u)).ref, ident);
    }
    for (int u = active_units; u < 4; ++u) {
        g_textures->set(size_t(u), Value::of_ref(0));
        tex_verts->set(size_t(u), Value::of_ref(0));
    }
    tmode_field->ref = tex_mode_ref;

    // Publish normalMatrix, eyePos, lightEyePos, lightEyeDir, lightVec for lit submeshes.
    if (vert_norms != 0 && material != 0) {
        write_transform(normal_mat_ref, normal_m);
        int eye_pos_ref = m3g_ref(self, "eyePos", "[F");
        ArrayStorage* eye_arr = m3g_array(eye_pos_ref, "[F", vert_len);
        if (!eye_arr) {
            eye_pos_ref = alloc_array("[F", vert_len);
            if (Value* epf = m3g_field(self, "eyePos", "[F")) epf->ref = eye_pos_ref;
            eye_arr = m3g_array(eye_pos_ref, "[F", vert_len);
        }
        if (!eye_arr || !transform_vertex_array_into(eye_m, vert_pos, eye_arr)) {
            if (ArrayStorage* tsb = m3g_array(m3g_ref(self, "texScaleBias", "[F"), "[F", 4))
                tsb->set(3, Value::of_i(saved_tsb3));
            ++stats.submesh_fallbacks; return false;
        }
    }
    if (num_lights > 0 && lit5_enabled && !reuse_flush_lights) {
        const size_t lneed = size_t(num_lights) * 4u;
        int lp_ref = m3g_ref(self, "lightEyePos", "[F");
        int ld_ref = m3g_ref(self, "lightEyeDir", "[F");
        ArrayStorage* lp_arr = m3g_array(lp_ref, "[F", lneed);
        ArrayStorage* ld_arr = m3g_array(ld_ref, "[F", lneed);
        if (!lp_arr || !ld_arr) {
            lp_ref = alloc_array("[F", lneed);
            if (Value* lpf = m3g_field(self, "lightEyePos", "[F")) lpf->ref = lp_ref;
            ld_ref = alloc_array("[F", lneed);
            if (Value* ldf = m3g_field(self, "lightEyeDir", "[F")) ldf->ref = ld_ref;
            lp_arr = m3g_array(lp_ref, "[F", lneed);
            ld_arr = m3g_array(ld_ref, "[F", lneed);
        }
        if (!lp_arr || !ld_arr) {
            if (ArrayStorage* tsb = m3g_array(m3g_ref(self, "texScaleBias", "[F"), "[F", 4))
                tsb->set(3, Value::of_i(saved_tsb3));
            ++stats.submesh_fallbacks; return false;
        }
        if (!lp_arr->write_floats(0, light_pos_buf, lneed)) {
            for (size_t i = 0; i < lneed; ++i) lp_arr->set(i, Value::of_i(f_bits(light_pos_buf[i])));
        }
        if (!ld_arr->write_floats(0, light_dir_buf, lneed)) {
            for (size_t i = 0; i < lneed; ++i) ld_arr->set(i, Value::of_i(f_bits(light_dir_buf[i])));
        }
        if (ArrayStorage* lv_arr = m3g_array(m3g_ref(self, "lightVec", "[F"), "[F", 4)) {
            if (!lv_arr->write_floats(0, last_light_vec, 4)) {
                for (size_t i = 0; i < 4; ++i) lv_arr->set(i, Value::of_i(f_bits(last_light_vec[i])));
            }
        }
        if (flush_lights) {
            flush_lights->populated = true;
            flush_lights->num_lights = num_lights;
        }
    }
    write_transform(tr_ref, vp_m);

    const int eye_pos = m3g_ref(self, "eyePos", "[F");
    const int normal_mat = m3g_ref(self, "normalMatrix", "Ljavax/microedition/m3g/Transform;");
    const int light_pos = m3g_ref(self, "lightEyePos", "[F");
    const int light_dir = m3g_ref(self, "lightEyeDir", "[F");

    const bool ran = m3g_submesh242::run_raster(
        tri_cid, vert_clip_ref, tex_verts_ref, material, shading,
        two_sided != 0, local_cam != 0, eye_pos, vert_norms, normal_mat,
        curr_lights, light_pos, light_dir, scope, idx_arr_ref,
        renderable_ref, culling, vertices, winding == 169, perspective, false,
        appearance, self);
    if (ran && m3g_submesh242::last_raster_done) {
        if (ArrayStorage* tsb = m3g_array(m3g_ref(self, "texScaleBias", "[F"), "[F", 4))
            tsb->set(3, Value::of_i(f_bits(running_tsb3)));
        ++stats.submesh_hits;
        if (has_lighting) ++stats.lit_submesh_hits;
        return true;
    }
    // Restore saved_tsb3 before Java renderSubmesh re-runs cleanly.
    if (ArrayStorage* tsb = m3g_array(m3g_ref(self, "texScaleBias", "[F"), "[F", 4))
        tsb->set(3, Value::of_i(saved_tsb3));
    ++stats.submesh_fallbacks;
    return false;
}

// ---------------------------------------------------------------------------
// Intrinsic 20: Graphics3D.positionLights(World, Group)V (Batch 5)
// Eliminates recursive Java Group.getChildCount/getChild + Transform.setIdentity
// across the scene graph when collecting lights.
// ---------------------------------------------------------------------------
#if defined(__GNUC__)
[[gnu::noinline]]
#endif
static bool intrinsic_position_lights(int self, int world, int root_group) {
    if (!scene5_enabled) return false;
    if (!world || !root_group) { ++stats.lights_fallbacks; return false; }
    if (!m3g_texture238::exact_class(self, "javax/microedition/m3g/Graphics3D")) {
        ++stats.lights_fallbacks; return false;
    }
    const int tr_ref = m3g_ref(self, "tr", "Ljavax/microedition/m3g/Transform;");
    if (!tr_ref || !m3g_texture238::exact_class(tr_ref, "javax/microedition/m3g/Transform") ||
        !batch5_dependency_ready("javax/microedition/m3g/M3GMesh242", B5Mesh242) ||
        !batch5_dependency_ready("javax/microedition/m3g/Node", B5Trusted) ||
        !batch5_dependency_ready("javax/microedition/m3g/Group", B5Group)) {
        ++stats.lights_fallbacks; return false;
    }
    const auto& tr_class = VMS_CL(g_classes)[size_t(VMS_HEAP(g_heap)[size_t(tr_ref)].cls)];
    if (tr_class.batch5_class != B5Transform || tr_class.init_state != 2) {
        ++stats.lights_fallbacks; return false;
    }

    auto node_kind = [](int ref) -> int {
        // 0=other (Mesh/MorphingMesh/Sprite3D/Camera), 1=Light, 2=Group/World, 3=SkinnedMesh, -1=unknown
        if (ref <= 0 || size_t(ref) >= VMS_HEAP(g_heap).size()) return -1;
        const int cid = VMS_HEAP(g_heap)[size_t(ref)].cls;
        if (cid < 0 || size_t(cid) >= VMS_CL(g_classes).size()) return -1;
        const auto& cls = VMS_CL(g_classes)[size_t(cid)];
        if (cls.init_state != 2 || (cls.batch5_class != B5Trusted && cls.batch5_class != B5Group)) return -1;
        const std::string& nm = cls.name;
        if (nm == "javax/microedition/m3g/Light") return 1;
        if (nm == "javax/microedition/m3g/Group" || nm == "javax/microedition/m3g/World") return 2;
        if (nm == "javax/microedition/m3g/SkinnedMesh") return 3;
        if (nm == "javax/microedition/m3g/Mesh" || nm == "javax/microedition/m3g/MorphingMesh" ||
            nm == "javax/microedition/m3g/Sprite3D" || nm == "javax/microedition/m3g/Camera") return 0;
        return -1;
    };

    if (node_kind(root_group) != 2) { ++stats.lights_fallbacks; return false; }

    struct FoundLight { int ref; float mat[16]; };
    std::vector<FoundLight> found_lights;
    std::vector<int> stack;
    stack.reserve(32);
    auto push_group_children = [&](int grp) -> bool {
        const int first = m3g_ref(grp, "firstChild", "Ljavax/microedition/m3g/Node;");
        if (!first) return true;
        int cur = first;
        int child_guard = 0;
        std::vector<int> children;
        do {
            if (++child_guard > 2048) return false;
            children.push_back(cur);
            cur = m3g_ref(cur, "right", "Ljavax/microedition/m3g/Node;");
            if (!cur) return false;
        } while (cur != first);
        for (int i = int(children.size()) - 1; i >= 0; --i) stack.push_back(children[size_t(i)]);
        return true;
    };
    if (!push_group_children(root_group)) { ++stats.lights_fallbacks; return false; }

    size_t identities = 0;
    int visited = 0;
    bool last_tr_is_id = true;
    float last_tr[16];
    mat_identity(last_tr);

    while (!stack.empty()) {
        if (++visited > 2048) { ++stats.lights_fallbacks; return false; }
        const int cur = stack.back();
        stack.pop_back();
        ++identities; // Java calls tr.setIdentity() once per visited child.
        const int k = node_kind(cur);
        if (k < 0) { ++stats.lights_fallbacks; return false; }
        if (k == 1) {
            if (!lit5_enabled || found_lights.size() >= 32) {
                ++stats.lights_fallbacks;
                return false;
            }
            float lm[16];
            const int rc = compute_node_transform_to(cur, world, lm);
            if (rc == -2) { ++stats.lights_fallbacks; return false; }
            if (rc == 1) {
                FoundLight fl; fl.ref = cur; std::memcpy(fl.mat, lm, sizeof(lm));
                found_lights.push_back(fl);
                std::memcpy(last_tr, lm, sizeof(lm));
                last_tr_is_id = false;
            } else if (rc == -1) {
                // ArithmeticException catch in Graphics3D.java:1233-1237 -> identity light transform.
                FoundLight fl; fl.ref = cur; mat_identity(fl.mat);
                found_lights.push_back(fl);
                last_tr_is_id = true;
            } else {
                last_tr_is_id = true;
            }
        } else if (k == 2) {
            last_tr_is_id = true;
            if (!push_group_children(cur)) { ++stats.lights_fallbacks; return false; }
        } else if (k == 3) {
            last_tr_is_id = true;
            const int skel = m3g_ref(cur, "skeleton", "Ljavax/microedition/m3g/Group;");
            if (!skel || node_kind(skel) != 2 || !push_group_children(skel)) {
                ++stats.lights_fallbacks; return false;
            }
        } else {
            last_tr_is_id = true;
        }
    }

    if (!found_lights.empty()) {
        // Pre-validate currLights / currLightTrans / Transform slots before mutating anything.
        const int tr_cid = VMS_HEAP(g_heap)[size_t(tr_ref)].cls;
        const Field* f_mat = find_field(tr_cid, "matrix", "[F");
        const Field* f_scr = find_field(tr_cid, "scratch", "[F");
        const Field* f_man = find_field(tr_cid, "manipulationMatrix", "[F");
        const int cl_mv = m3g_ref(self, "currLights", "Ljavax/microedition/m3g/M3GVector;");
        const int lt_mv = m3g_ref(self, "currLightTrans", "Ljavax/microedition/m3g/M3GVector;");
        const int cl_vec = cl_mv ? m3g_ref(cl_mv, "elements", "Ljava/util/Vector;") : 0;
        const int lt_vec = lt_mv ? m3g_ref(lt_mv, "elements", "Ljava/util/Vector;") : 0;
        if (!f_mat || !f_scr || !f_man || f_mat->is_static || f_scr->is_static || f_man->is_static ||
            !cl_mv || !lt_mv || !cl_vec || !lt_vec ||
            !m3g_texture238::exact_class(cl_mv, "javax/microedition/m3g/M3GVector") ||
            !m3g_texture238::exact_class(lt_mv, "javax/microedition/m3g/M3GVector") ||
            !m3g_texture238::exact_class(cl_vec, "java/util/Vector") ||
            !m3g_texture238::exact_class(lt_vec, "java/util/Vector") ||
            !monitor_free_for_current_thread(cl_vec) || !monitor_free_for_current_thread(lt_vec)) {
            ++stats.lights_fallbacks; return false;
        }
        int cl_cnt = 0, lt_cnt = 0;
        if (!m3g_int(cl_vec, "elementCount", "I", cl_cnt) || !m3g_int(lt_vec, "elementCount", "I", lt_cnt) ||
            cl_cnt < 0 || lt_cnt < 0) {
            ++stats.lights_fallbacks; return false;
        }
        const size_t need_cl = size_t(cl_cnt) + found_lights.size();
        const size_t need_lt = size_t(lt_cnt) + found_lights.size();
        ArrayStorage* cl_arr = m3g_array(m3g_ref(cl_vec, "elementData", "[Ljava/lang/Object;"), "[Ljava/lang/Object;", need_cl);
        ArrayStorage* lt_arr = m3g_array(m3g_ref(lt_vec, "elementData", "[Ljava/lang/Object;"), "[Ljava/lang/Object;", need_lt);
        if (!cl_arr || !lt_arr) {
            // Let Java ensureCapacity grow the backing Vector cleanly.
            ++stats.lights_fallbacks; return false;
        }
        static const float kId[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
        const int s_mat = f_mat->slot, s_scr = f_scr->slot, s_man = f_man->slot;
        for (size_t i = 0; i < found_lights.size(); ++i) {
            // Root each newly allocated object into currLightTrans BEFORE the next allocation (GC-safe).
            const int new_tr = alloc_obj(tr_cid);
            if (ArrayStorage* cla = m3g_array(m3g_ref(cl_vec, "elementData", "[Ljava/lang/Object;"), "[Ljava/lang/Object;", need_cl))
                cla->set(size_t(cl_cnt) + i, Value::of_ref(found_lights[i].ref));
            if (ArrayStorage* lta = m3g_array(m3g_ref(lt_vec, "elementData", "[Ljava/lang/Object;"), "[Ljava/lang/Object;", need_lt))
                lta->set(size_t(lt_cnt) + i, Value::of_ref(new_tr));
            if (Value* cf = m3g_field(cl_vec, "elementCount", "I")) cf->i = int(size_t(cl_cnt) + i + 1u);
            if (Value* lf = m3g_field(lt_vec, "elementCount", "I")) lf->i = int(size_t(lt_cnt) + i + 1u);

            const int m_ref = alloc_array("[F", 16);
            VMS_HEAP(g_heap)[size_t(new_tr)].fields[size_t(s_mat)] = Value::of_ref(m_ref);
            if (ArrayStorage* ma = m3g_array(m_ref, "[F", 16))
                ma->copy_floats_preserving_versions(0, found_lights[i].mat, 16);

            const int scr_ref = alloc_array("[F", 16);
            VMS_HEAP(g_heap)[size_t(new_tr)].fields[size_t(s_scr)] = Value::of_ref(scr_ref);
            if (ArrayStorage* sa = m3g_array(scr_ref, "[F", 16))
                sa->copy_floats_preserving_versions(0, kId, 16);

            const int man_ref = alloc_array("[F", 16);
            VMS_HEAP(g_heap)[size_t(new_tr)].fields[size_t(s_man)] = Value::of_ref(man_ref);
            if (ArrayStorage* mna = m3g_array(man_ref, "[F", 16))
                mna->copy_floats_preserving_versions(0, kId, 16);
        }
        if (ArrayStorage* mat = m3g_array(m3g_ref(tr_ref, "matrix", "[F"), "[F", 16)) {
            if (last_tr_is_id) {
                float id[16]; m3g_mesh242::identity_core(id);
                mat->copy_floats_preserving_versions(0, id, 16);
            } else {
                mat->copy_floats_preserving_versions(0, last_tr, 16);
            }
        }
        stats.lights_added += found_lights.size();
        ++stats.lights_hits;
        return true;
    }

    if (identities) {
        ArrayStorage* mat = m3g_array(m3g_ref(tr_ref, "matrix", "[F"), "[F", 16);
        if (!mat) { ++stats.lights_fallbacks; return false; }
        float id[16];
        m3g_mesh242::identity_core(id);
        if (!mat->copy_floats_preserving_versions(0, id, 16)) { ++stats.lights_fallbacks; return false; }
        // No Light/callback/subclass is admitted, so these redundant identity
        // stores have no observer between them. Preserve every Java array
        // write barrier and final stamp, not merely the final matrix bytes.
        mat->publish_bulk_element_writes((identities - 1) * 16);
    }
    ++stats.lights_hits;
    return true;
}

// ---------------------------------------------------------------------------
// Intrinsic 21: Graphics3D.flushRenderQueue()V (Batch 5)
// Only the already-empty case is handled natively. Nonempty sorting/drawing
// and exception-visible queue state remain wholly in the original Java body.
// ---------------------------------------------------------------------------
#if defined(__GNUC__)
[[gnu::noinline]]
#endif
static bool intrinsic_flush_render_queue(int self) {
    if (!scene5_enabled || !frontend_enabled) return false;
    if (!m3g_texture238::exact_class(self, "javax/microedition/m3g/Graphics3D")) {
        ++stats.flush_fallbacks; return false;
    }
    Value* count_f = m3g_field(self, "renderOpCount", "I");
    if (!count_f) { ++stats.flush_fallbacks; return false; }
    const int n = count_f->i;
    if (n == 0) { ++stats.flush_hits; return true; }
    if (n < 0 || n > 512) { ++stats.flush_fallbacks; return false; }

    // Strict pre-mutation read-only check (touches zero resver views/writes on decline).
    const int target = m3g_ref(self, "target", "Ljava/lang/Object;");
    const int cam = m3g_ref(self, "currCam", "Ljavax/microedition/m3g/Camera;");
    int hints = 0, vw = 0, vh = 0;
    if (!target || !cam || !m3g_int(self, "hints", "I", hints) || (hints & 2) != 0 ||
        !m3g_int(self, "vieww", "I", vw) || !m3g_int(self, "viewh", "I", vh) || vw <= 0 || vh <= 0) {
        ++stats.flush_fallbacks; return false;
    }
    const int tri_cid = m3g_texture238::class_id("javax/microedition/m3g/Triangle");
    const int gcid = m3g_texture238::class_id("javax/microedition/m3g/Graphics3D");
    if (tri_cid < 0 || gcid < 0 || VMS_CL(g_classes)[size_t(tri_cid)].init_state != 2) {
        ++stats.flush_fallbacks; return false;
    }
    Value* pool_stat = m3g_texture238::stat(tri_cid, 20, "result", "[Ljavax/microedition/m3g/Triangle;");
    if (!pool_stat) { ++stats.flush_fallbacks; return false; }
    ArrayStorage* pool_arr = pool_stat->ref ? m3g_array(pool_stat->ref, "[Ljavax/microedition/m3g/Triangle;", 0) : nullptr;

    ArrayStorage* int_data = m3g_array(m3g_ref(self, "renderIntData", "[I"), "[I", 0);
    ArrayStorage* alpha_data = m3g_array(m3g_ref(self, "renderAlphaData", "[I"), "[I", 0);
    ArrayStorage* obj_data = m3g_array(m3g_ref(self, "renderObjData", "[Ljava/lang/Object;"), "[Ljava/lang/Object;", 0);
    ArrayStorage* idx_data = m3g_array(m3g_ref(self, "renderIndices", "[I"), "[I", 0);
    if (!int_data || !alpha_data || !obj_data || !idx_data || idx_data->size() < size_t(n)) {
        ++stats.flush_fallbacks; return false;
    }
    const size_t cap = std::min({int_data->size() / 3u, alpha_data->size(), obj_data->size() / 4u});

    const size_t un = size_t(n);
    std::vector<int> sorted(un);
    size_t max_tris = 0;
    size_t max_vert_len = 0;
    for (int i = 0; i < n; ++i) {
        const int op = idx_data->get(size_t(i)).i;
        if (op < 0 || size_t(op) >= cap) { ++stats.flush_fallbacks; return false; }
        sorted[size_t(i)] = op;
        const size_t obj_idx = size_t(op) * 4u;
        const int obj = obj_data->get(obj_idx + 0u).ref;
        const int tris = obj_data->get(obj_idx + 1u).ref;
        const int app = obj_data->get(obj_idx + 2u).ref;
        const int tr = obj_data->get(obj_idx + 3u).ref;
        if (!obj || !app) continue;
        if (!m3g_texture238::exact_class(app, "javax/microedition/m3g/Appearance") ||
            (tr != 0 && !m3g_texture238::exact_class(tr, "javax/microedition/m3g/Transform"))) {
            ++stats.flush_fallbacks; return false;
        }
        if (m3g_texture238::exact_class(obj, "javax/microedition/m3g/Sprite3D")) {
            if (!VMS_RS(g_m3g_sprite241_enabled)) { ++stats.flush_fallbacks; return false; }
            const int spr_img = m3g_ref(obj, "image", "Ljavax/microedition/m3g/Image2D;");
            if (spr_img && !m3g_texture238::exact_class(spr_img, "javax/microedition/m3g/Image2D")) {
                ++stats.flush_fallbacks; return false;
            }
        } else if (m3g_texture238::exact_class(obj, "javax/microedition/m3g/VertexBuffer")) {
            if (!m3g_submesh242::enabled() || !tris) { ++stats.flush_fallbacks; return false; }
            ArrayStorage* ia = m3g_array(m3g_ref(tris, "indices", "[I"), "[I", 0);
            if (!ia) { ++stats.flush_fallbacks; return false; }
            const size_t tcnt = ia->size() / 3u;
            if (tcnt > (1u << 16)) { ++stats.flush_fallbacks; return false; }
            if (r4::state.active && (!pool_arr || tcnt * 2u > pool_arr->size())) {
                ++stats.flush_fallbacks; return false;
            }
            if (tcnt > max_tris) max_tris = tcnt;
            const int vpos = m3g_ref(obj, "positions", "Ljavax/microedition/m3g/VertexArray;");
            int pcnt = 0;
            if (vpos && m3g_int(vpos, "numVertices", "I", pcnt) && pcnt > 0 && size_t(pcnt) <= (1u << 18)) {
                const size_t vlen = size_t(pcnt) * 4u;
                if (vlen > max_vert_len) max_vert_len = vlen;
            }
        } else {
            ++stats.flush_fallbacks; return false;
        }
    }

    // Pre-size Triangle.result[] and Graphics3D scratch arrays BEFORE QueueBatch
    // begins so zero heap allocations occur during queue recording/execution.
    if (max_tris > 0 && (!pool_arr || max_tris * 2u > pool_arr->size())) {
        if (!ensure_triangle_pool(tri_cid, max_tris)) {
            ++stats.flush_fallbacks; return false;
        }
    }
    if (max_vert_len > 0 && !r4::state.active) {
        if (!m3g_array(m3g_ref(self, "vertClip", "[F"), "[F", max_vert_len)) {
            const int nr = alloc_array("[F", max_vert_len);
            if (Value* f = m3g_field(self, "vertClip", "[F")) f->ref = nr;
        }
        const int tv_ref = m3g_ref(self, "texVerts", "[[F");
        if (m3g_array(tv_ref, "[[F", 4)) {
            for (size_t u = 0; u < 4; ++u) {
                ArrayStorage* tva = m3g_array(tv_ref, "[[F", 4);
                if (tva && !m3g_array(tva->get(u).ref, "[F", max_vert_len)) {
                    const int nr = alloc_array("[F", max_vert_len);
                    VMS_HEAP(g_heap)[size_t(tv_ref)].elems.set(u, Value::of_ref(nr));
                }
            }
        }
        if (!m3g_array(m3g_ref(self, "eyePos", "[F"), "[F", max_vert_len)) {
            const int nr = alloc_array("[F", max_vert_len);
            if (Value* f = m3g_field(self, "eyePos", "[F")) f->ref = nr;
        }
        if (!m3g_array(m3g_ref(self, "lightEyePos", "[F"), "[F", 128)) {
            const int nr = alloc_array("[F", 128);
            if (Value* f = m3g_field(self, "lightEyePos", "[F")) f->ref = nr;
        }
        if (!m3g_array(m3g_ref(self, "lightEyeDir", "[F"), "[F", 128)) {
            const int nr = alloc_array("[F", 128);
            if (Value* f = m3g_field(self, "lightEyeDir", "[F")) f->ref = nr;
        }
    }

    // Re-fetch queue arrays after potential scratch pre-allocation.
    int_data = m3g_array(m3g_ref(self, "renderIntData", "[I"), "[I", 0);
    alpha_data = m3g_array(m3g_ref(self, "renderAlphaData", "[I"), "[I", 0);
    obj_data = m3g_array(m3g_ref(self, "renderObjData", "[Ljava/lang/Object;"), "[Ljava/lang/Object;", 0);
    idx_data = m3g_array(m3g_ref(self, "renderIndices", "[I"), "[I", 0);
    if (!int_data || !alpha_data || !obj_data || !idx_data) {
        ++stats.flush_fallbacks; return false;
    }

    // Exact stable insertion sort matching Graphics3D.java:2272-2298.
    for (int i = 1; i < n; ++i) {
        const int keyIndex = sorted[size_t(i)];
        const size_t keyIntIdx = size_t(keyIndex) * 3u;
        const int keySortValue = ((int_data->get(keyIntIdx + 0u).i + 63) << 1) | int_data->get(keyIntIdx + 1u).i;
        int j = i - 1;
        while (j >= 0) {
            const int curIndex = sorted[size_t(j)];
            const size_t curIntIdx = size_t(curIndex) * 3u;
            const int curSortValue = ((int_data->get(curIntIdx + 0u).i + 63) << 1) | int_data->get(curIntIdx + 1u).i;
            if (curSortValue > keySortValue) {
                sorted[size_t(j + 1)] = sorted[size_t(j)];
                --j;
            } else {
                break;
            }
        }
        sorted[size_t(j + 1)] = keyIndex;
    }
    for (int i = 0; i < n; ++i) idx_data->set(size_t(i), Value::of_i(sorted[size_t(i)]));

    const bool use_qbatch = m3g_submesh242::queue_parallel_enabled &&
                            m3g_submesh242::parallel_raster_enabled &&
                            !r4::state.active && !m3g_row240::stats.p1b.enabled &&
                            !diag_probe::enabled() && !m3g_submesh242::g_queue_batch.recording;
    if (use_qbatch) {
        Value* ps = m3g_texture238::stat(gcid, 1, "paintPixel", "I");
        m3g_submesh242::g_queue_batch.begin(ps);
    }

    FlushLightCache flush_lights{};
    for (int i = 0; i < n; ++i) {
        obj_data = &VMS_HEAP(g_heap)[size_t(m3g_ref(self, "renderObjData", "[Ljava/lang/Object;"))].elems;
        int_data = &VMS_HEAP(g_heap)[size_t(m3g_ref(self, "renderIntData", "[I"))].elems;
        alpha_data = &VMS_HEAP(g_heap)[size_t(m3g_ref(self, "renderAlphaData", "[I"))].elems;
        const int op = sorted[size_t(i)];
        const size_t obj_idx = size_t(op) * 4u;
        const int obj = obj_data->get(obj_idx + 0u).ref;
        const int tris = obj_data->get(obj_idx + 1u).ref;
        const int app = obj_data->get(obj_idx + 2u).ref;
        const int tr = obj_data->get(obj_idx + 3u).ref;
        if (!obj || !app) continue;
        const int scope = int_data->get(size_t(op) * 3u + 2u).i;
        const int alphaFactor = alpha_data->get(size_t(op)).i;
        bool ok = false;
        if (m3g_texture238::exact_class(obj, "javax/microedition/m3g/Sprite3D")) {
            NativeScope ns;
            ok = intrinsic_render_sprite(self, obj, tr, alphaFactor);
        } else {
            {
                NativeScope ns;
                ok = intrinsic_render_submesh(self, obj, tris, app, tr, scope, alphaFactor, &flush_lights);
            }
#if defined(J2ME_HOST_VITA)
            if (ok && audio_pump_after_submesh) {
                audio_refill_boundary();
                ++audio_m3g_pumps;
            }
#endif
        }
        if (!ok) {
            if (use_qbatch) {
                NativeScope ns;
                auto& qb = m3g_submesh242::g_queue_batch;
                qb.end();
                m3g_sprite241::stats.samples += qb.spr_samples;
                m3g_sprite241::stats.depth_rejects += qb.spr_depth_rejects;
                m3g_sprite241::stats.alpha_rejects += qb.spr_alpha_rejects;
                m3g_sprite241::stats.color_writes += qb.spr_color_writes;
                m3g_sprite241::stats.depth_writes += qb.spr_depth_writes;
            }
            obj_data = &VMS_HEAP(g_heap)[size_t(m3g_ref(self, "renderObjData", "[Ljava/lang/Object;"))].elems;
            // Null out already-completed ops so Java flushRenderQueue skips 0..i-1
            // via `if (obj == null || appearance == null) continue;` and resumes at op i.
            for (int done = 0; done < i; ++done) {
                obj_data->set(size_t(sorted[size_t(done)]) * 4u + 0u, Value::of_ref(0));
            }
            ++stats.flush_fallbacks;
            return false;
        }
    }

    if (use_qbatch) {
        NativeScope ns;
        auto& qb = m3g_submesh242::g_queue_batch;
        qb.end();
        m3g_sprite241::stats.samples += qb.spr_samples;
        m3g_sprite241::stats.depth_rejects += qb.spr_depth_rejects;
        m3g_sprite241::stats.alpha_rejects += qb.spr_alpha_rejects;
        m3g_sprite241::stats.color_writes += qb.spr_color_writes;
        m3g_sprite241::stats.depth_writes += qb.spr_depth_writes;
    }

    if (Value* cf = m3g_field(self, "renderOpCount", "I")) cf->i = 0;
    ++stats.flush_hits;
    return true;
}

// ---------------------------------------------------------------------------
// Intrinsics 22..36: Batch 5 / P1 pinned leaf intrinsics
//   22..27, 31..32: java.util.Vector (elementAt, size, isEmpty, firstElement,
//                   lastElement, setElementAt, indexOf, contains)
//   28..29: javax.microedition.m3g.Group (getChildCount, getChild)
//   30, 34..36: javax.microedition.m3g.Transform (setIdentity, set, postTranslate, postScale)
//   33:     javax.microedition.m3g.Object3D (find)
// ---------------------------------------------------------------------------
#if defined(__GNUC__)
[[gnu::noinline]]
#endif
static bool intrinsic_leaf_batch5(uint8_t kind, Method* mm, const Value* a, Value& result) {
    if (!leaf5_enabled) return false;
    const int self = a[0].ref;
    if (self <= 0 || size_t(self) >= VMS_HEAP(g_heap).size()) return false;
    const Class& mcls = VMS_CL(g_classes)[size_t(mm->class_id)];
    const auto& obj = VMS_HEAP(g_heap)[size_t(self)];

    if ((kind >= 22 && kind <= 27) || kind == 31 || kind == 32) {
        if (mcls.batch5_class != B5Vector || mcls.init_state != 2) return false;
        if (kind == 32 && obj.cls != mm->class_id) { ++stats.vector_fallbacks; return false; }
        if (!monitor_free_for_current_thread(self)) { ++stats.vector_fallbacks; return false; }
        const int s_data = mcls.batch5_slot0, s_cnt = mcls.batch5_slot1;
        if (s_data < 0 || s_cnt < 0 || size_t(s_data) >= obj.fields.size() || size_t(s_cnt) >= obj.fields.size()) {
            ++stats.vector_fallbacks; return false;
        }
        const int cnt = obj.fields[size_t(s_cnt)].i;
        if (kind == 23) { result = Value::of_i(cnt); ++stats.vector_hits; return true; }
        if (kind == 24) { result = Value::of_i(cnt == 0 ? 1 : 0); ++stats.vector_hits; return true; }
        const int arr_ref = obj.fields[size_t(s_data)].ref;
        if (arr_ref <= 0 || size_t(arr_ref) >= VMS_HEAP(g_heap).size()) { ++stats.vector_fallbacks; return false; }
        auto& arr_obj = VMS_HEAP(g_heap)[size_t(arr_ref)];
        if (!arr_obj.is_array || arr_obj.array_desc != "[Ljava/lang/Object;") { ++stats.vector_fallbacks; return false; }
        if (kind == 31 || kind == 32) { // indexOf(Object, int) / contains(Object)
            const int target = a[1].ref;
            const int start_idx = (kind == 31) ? a[2].i : 0;
            if (start_idx < 0 || cnt < 0 || size_t(cnt) > arr_obj.elems.size()) {
                ++stats.vector_fallbacks; return false;
            }
            int eq_mode = 0; // 0 = ref identity, 1 = String, 2 = Integer
            int tcid = -1, int_slot = -1, int_val = 0;
            if (target != 0) {
                if (target < 0 || size_t(target) >= VMS_HEAP(g_heap).size()) { ++stats.vector_fallbacks; return false; }
                tcid = VMS_HEAP(g_heap)[size_t(target)].cls;
                if (tcid < 0 || size_t(tcid) >= VMS_CL(g_classes).size()) { ++stats.vector_fallbacks; return false; }
                const Class& tcls = VMS_CL(g_classes)[size_t(tcid)];
                Method* eq_m = find_method(tcid, "equals", "(Ljava/lang/Object;)Z", true);
                if (eq_m && eq_m->class_id >= 0 && size_t(eq_m->class_id) < VMS_CL(g_classes).size() &&
                    VMS_CL(g_classes)[size_t(eq_m->class_id)].name == "java/lang/Object") {
                    eq_mode = 0;
                } else if (tcls.name == "java/lang/String" && eq_m && eq_m->native && eq_m->class_id == tcid) {
                    eq_mode = 1;
                } else if (tcls.trusted_library && tcls.name == "java/lang/Integer") {
                    const Field* vf = find_field(tcid, "value", "I");
                    if (!vf || vf->is_static || vf->slot < 0 ||
                        size_t(vf->slot) >= VMS_HEAP(g_heap)[size_t(target)].fields.size()) {
                        ++stats.vector_fallbacks; return false;
                    }
                    int_slot = vf->slot;
                    int_val = VMS_HEAP(g_heap)[size_t(target)].fields[size_t(int_slot)].i;
                    eq_mode = 2;
                } else {
                    ++stats.vector_fallbacks; return false;
                }
            }
            int found = -1;
            if (eq_mode == 0) {
                for (int i = start_idx; i < cnt; ++i) {
                    if (arr_obj.elems.get(size_t(i)).ref == target) { found = i; break; }
                }
            } else if (eq_mode == 1) {
                const std::string& tstr = VMS_HEAP(g_heap)[size_t(target)].text;
                for (int i = start_idx; i < cnt; ++i) {
                    const int er = arr_obj.elems.get(size_t(i)).ref;
                    if (er == target) { found = i; break; }
                    if (er > 0 && size_t(er) < VMS_HEAP(g_heap).size() &&
                        VMS_HEAP(g_heap)[size_t(er)].cls == tcid &&
                        VMS_HEAP(g_heap)[size_t(er)].text == tstr) {
                        found = i; break;
                    }
                }
            } else {
                for (int i = start_idx; i < cnt; ++i) {
                    const int er = arr_obj.elems.get(size_t(i)).ref;
                    if (er == target) { found = i; break; }
                    if (er > 0 && size_t(er) < VMS_HEAP(g_heap).size() &&
                        VMS_HEAP(g_heap)[size_t(er)].cls == tcid &&
                        size_t(int_slot) < VMS_HEAP(g_heap)[size_t(er)].fields.size() &&
                        VMS_HEAP(g_heap)[size_t(er)].fields[size_t(int_slot)].i == int_val) {
                        found = i; break;
                    }
                }
            }
            result = Value::of_i(kind == 31 ? found : (found >= 0 ? 1 : 0));
            ++stats.vector_hits;
            ++stats.vec_indexof_hits;
            return true;
        }
        if (kind == 22) { // elementAt(int)
            const int idx = a[1].i;
            if (idx < 0 || idx >= cnt || size_t(idx) >= arr_obj.elems.size()) { ++stats.vector_fallbacks; return false; }
            result = arr_obj.elems.get(size_t(idx));
            ++stats.vector_hits;
            return true;
        }
        if (kind == 25) { // firstElement()
            if (cnt <= 0 || arr_obj.elems.size() == 0) { ++stats.vector_fallbacks; return false; }
            result = arr_obj.elems.get(0);
            ++stats.vector_hits;
            return true;
        }
        if (kind == 26) { // lastElement()
            if (cnt <= 0 || size_t(cnt) > arr_obj.elems.size()) { ++stats.vector_fallbacks; return false; }
            result = arr_obj.elems.get(size_t(cnt - 1));
            ++stats.vector_hits;
            return true;
        }
        if (kind == 27) { // setElementAt(Object, int)
            const int idx = a[2].i;
            if (idx < 0 || idx >= cnt || size_t(idx) >= arr_obj.elems.size()) { ++stats.vector_fallbacks; return false; }
            arr_obj.elems.set(size_t(idx), a[1]);
            ++stats.vector_hits;
            return true;
        }
        return false;
    }

    if (kind == 28 || kind == 29) {
        if (mcls.batch5_class != B5Group || mcls.init_state != 2 ||
            !batch5_dependency_ready("javax/microedition/m3g/Node", B5Trusted)) {
            ++stats.group_fallbacks; return false;
        }
        const int s_first = mcls.batch5_slot0, s_right = mcls.batch5_slot1;
        if (s_first < 0 || s_right < 0 || size_t(s_first) >= obj.fields.size()) {
            ++stats.group_fallbacks; return false;
        }
        const int first = obj.fields[size_t(s_first)].ref;
        if (kind == 28) { // getChildCount()
            if (!first) { result = Value::of_i(0); ++stats.group_hits; return true; }
            int cur = first, count = 0;
            const auto& heap = VMS_HEAP(g_heap);
            do {
                if (++count > 4096 || cur <= 0 || size_t(cur) >= heap.size() ||
                    size_t(s_right) >= heap[size_t(cur)].fields.size()) {
                    ++stats.group_fallbacks; return false;
                }
                cur = heap[size_t(cur)].fields[size_t(s_right)].ref;
            } while (cur != first);
            result = Value::of_i(count);
            ++stats.group_hits;
            return true;
        }
        // Java getChild invokes the receiver's virtual getChildCount before
        // looking up the index. Preserve overrides (and their side effects) by
        // declining unless it resolves to this exact pinned Group body.
        const int idx = a[1].i;
        if (idx < 0 || !first || obj.cls < 0 || size_t(obj.cls) >= VMS_CL(g_classes).size()) {
            ++stats.group_fallbacks; return false;
        }
        Method* count_method = find_method(obj.cls, "getChildCount", "()I", true);
        if (!count_method || count_method->class_id != mm->class_id || count_method->native ||
            (count_method->flags & 0x0008)) { ++stats.group_fallbacks; return false; }
        int cur = first, count = 0, selected = 0;
        const auto& heap = VMS_HEAP(g_heap);
        // Validate the COMPLETE circular list, not just the requested prefix:
        // the Java preliminary count would throw on a null/malformed tail.
        do {
            if (count >= 4096 || cur <= 0 || size_t(cur) >= heap.size() ||
                size_t(s_right) >= heap[size_t(cur)].fields.size()) {
                ++stats.group_fallbacks; return false;
            }
            if (count == idx) selected = cur;
            ++count;
            cur = heap[size_t(cur)].fields[size_t(s_right)].ref;
        } while (cur != first);
        if (idx >= count || !selected) { ++stats.group_fallbacks; return false; }
        result = Value::of_ref(selected);
        ++stats.group_hits;
        return true;
    }

    if (kind == 30 || kind == 34 || kind == 35 || kind == 36) { // Transform leaf ops
        if (mcls.batch5_class != B5Transform || mcls.init_state != 2) {
            ++stats.transform_fallbacks; return false;
        }
        if (kind == 30 && !batch5_dependency_ready("javax/microedition/m3g/M3GMesh242", B5Mesh242)) {
            ++stats.transform_fallbacks; return false;
        }
        const int s_mat = mcls.batch5_slot0;
        if (s_mat < 0 || size_t(s_mat) >= obj.fields.size()) { ++stats.transform_fallbacks; return false; }
        ArrayStorage* mat = m3g_array(obj.fields[size_t(s_mat)].ref, "[F", 16);
        if (!mat) { ++stats.transform_fallbacks; return false; }
        if (kind == 30) { // setIdentity()
            static const float kId[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
            if (!mat->copy_floats_preserving_versions(0, kId, 16)) {
                ++stats.transform_fallbacks; return false;
            }
            ++stats.transform_hits;
            return true;
        }
        if (kind == 34) { // set(Transform)
            const int src_ref = a[1].ref;
            if (src_ref <= 0 || size_t(src_ref) >= VMS_HEAP(g_heap).size()) { ++stats.transform_fallbacks; return false; }
            const auto& src_obj = VMS_HEAP(g_heap)[size_t(src_ref)];
            if (src_obj.cls != mm->class_id || size_t(s_mat) >= src_obj.fields.size()) { ++stats.transform_fallbacks; return false; }
            ArrayStorage* src_mat = m3g_array(src_obj.fields[size_t(s_mat)].ref, "[F", 16);
            if (!src_mat) { ++stats.transform_fallbacks; return false; }
            float tmp[16];
            if (!src_mat->read_floats(0, tmp, 16)) {
                for (int i = 0; i < 16; ++i) tmp[i] = bits_f(src_mat->get(size_t(i)).i);
            }
            if (!mat->copy_floats_preserving_versions(0, tmp, 16)) { ++stats.transform_fallbacks; return false; }
            ++stats.transform_hits;
            return true;
        }
        if (kind == 35) { // postTranslate(float, float, float)
            float m[16];
            if (!mat->read_floats(0, m, 16)) {
                for (int i = 0; i < 16; ++i) m[i] = bits_f(mat->get(size_t(i)).i);
            }
            const float tx = bits_f(a[1].i), ty = bits_f(a[2].i), tz = bits_f(a[3].i);
            m[3]  += m[0] * tx + m[1] * ty + m[2] * tz;
            m[7]  += m[4] * tx + m[5] * ty + m[6] * tz;
            m[11] += m[8] * tx + m[9] * ty + m[10] * tz;
            m[15] += m[12] * tx + m[13] * ty + m[14] * tz;
            if (!mat->write_floats(0, m, 16)) {
                for (int i = 0; i < 16; ++i) mat->set(size_t(i), Value::of_i(f_bits(m[i])));
            }
            ++stats.transform_hits;
            return true;
        }
        if (kind == 36) { // postScale(float, float, float)
            float m[16];
            if (!mat->read_floats(0, m, 16)) {
                for (int i = 0; i < 16; ++i) m[i] = bits_f(mat->get(size_t(i)).i);
            }
            const float sx = bits_f(a[1].i), sy = bits_f(a[2].i), sz = bits_f(a[3].i);
            m[0] *= sx;  m[1] *= sy;  m[2] *= sz;
            m[4] *= sx;  m[5] *= sy;  m[6] *= sz;
            m[8] *= sx;  m[9] *= sy;  m[10] *= sz;
            m[12] *= sx; m[13] *= sy; m[14] *= sz;
            if (!mat->write_floats(0, m, 16)) {
                for (int i = 0; i < 16; ++i) mat->set(size_t(i), Value::of_i(f_bits(m[i])));
            }
            ++stats.transform_hits;
            return true;
        }
    }

    if (kind == 33) { // Object3D.find(int userID) — O(N) C++ DFS replacing O(N^2) M3GVector.contains
        if (mcls.batch5_class != B5Object3D || mcls.init_state != 2 ||
            !batch5_dependency_ready("javax/microedition/m3g/M3GVector", B5Trusted) ||
            !batch5_dependency_ready("java/util/Vector", B5Vector)) {
            ++stats.find_fallbacks; return false;
        }
        const int obj3d_cid = mm->class_id;
        const int s_uid = mcls.batch5_slot0, s_refs = mcls.batch5_slot1;
        if (s_uid < 0 || s_refs < 0) { ++stats.find_fallbacks; return false; }
        const int mv_cid = m3g_texture238::class_id("javax/microedition/m3g/M3GVector");
        const int vec_cid = m3g_texture238::class_id("java/util/Vector");
        if (mv_cid < 0 || vec_cid < 0) { ++stats.find_fallbacks; return false; }
        const Field* f_mv_el = find_field(mv_cid, "elements", "Ljava/util/Vector;");
        const auto& vcls = VMS_CL(g_classes)[size_t(vec_cid)];
        if (!f_mv_el || f_mv_el->is_static || vcls.batch5_class != B5Vector ||
            vcls.batch5_slot0 < 0 || vcls.batch5_slot1 < 0) {
            ++stats.find_fallbacks; return false;
        }
        const int s_mv_el = f_mv_el->slot, s_vdata = vcls.batch5_slot0, s_vcnt = vcls.batch5_slot1;
        const int target_id = a[1].i;
        const auto& heap = VMS_HEAP(g_heap);
        const auto& classes = VMS_CL(g_classes);

        // Open-addressed hash set of visited Object3D refs (0 = empty slot).
        std::vector<int> vis_tab(128, 0);
        size_t vis_count = 0;
        auto mark_visited = [&](int ref) -> bool {
            if ((vis_count + 1u) * 2u >= vis_tab.size()) {
                std::vector<int> grown(vis_tab.size() * 2u, 0);
                const size_t mask = grown.size() - 1u;
                for (int v : vis_tab) {
                    if (!v) continue;
                    size_t h = (uint32_t(v) * 2654435761u) & mask;
                    while (grown[h] != 0) h = (h + 1u) & mask;
                    grown[h] = v;
                }
                vis_tab.swap(grown);
            }
            const size_t mask = vis_tab.size() - 1u;
            size_t h = (uint32_t(ref) * 2654435761u) & mask;
            while (true) {
                const int slot = vis_tab[h];
                if (slot == ref) return false; // already visited
                if (slot == 0) { vis_tab[h] = ref; ++vis_count; return true; }
                h = (h + 1u) & mask;
            }
        };

        auto is_obj3d_sub = [&](int cid) -> bool {
            for (int depth = 0; cid >= 0 && size_t(cid) < classes.size() && depth < 32; ++depth) {
                if (cid == obj3d_cid) return true;
                cid = classes[size_t(cid)].super_id;
            }
            return false;
        };

        std::vector<int> dfs;
        dfs.reserve(64);
        dfs.push_back(self);
        while (!dfs.empty()) {
            const int cur = dfs.back();
            dfs.pop_back();
            if (cur <= 0 || size_t(cur) >= heap.size()) { ++stats.find_fallbacks; return false; }
            const auto& co = heap[size_t(cur)];
            if (co.cls < 0 || size_t(co.cls) >= classes.size() || !is_obj3d_sub(co.cls) ||
                size_t(s_uid) >= co.fields.size() || size_t(s_refs) >= co.fields.size()) {
                ++stats.find_fallbacks; return false;
            }
            // If a subclass overrides Object.equals, fall back so visited.contains semantics stay exact.
            if (co.cls != obj3d_cid) {
                Method* eq_m = find_method(co.cls, "equals", "(Ljava/lang/Object;)Z", true);
                if (!eq_m || eq_m->class_id < 0 || size_t(eq_m->class_id) >= classes.size() ||
                    classes[size_t(eq_m->class_id)].name != "java/lang/Object") {
                    ++stats.find_fallbacks; return false;
                }
            }
            if (!mark_visited(cur)) continue;
            if (co.fields[size_t(s_uid)].i == target_id) {
                result = Value::of_ref(cur);
                ++stats.find_hits;
                return true;
            }
            const int mv_ref = co.fields[size_t(s_refs)].ref;
            if (mv_ref <= 0 || size_t(mv_ref) >= heap.size() || heap[size_t(mv_ref)].cls != mv_cid ||
                size_t(s_mv_el) >= heap[size_t(mv_ref)].fields.size()) {
                ++stats.find_fallbacks; return false;
            }
            const int v_ref = heap[size_t(mv_ref)].fields[size_t(s_mv_el)].ref;
            if (v_ref <= 0 || size_t(v_ref) >= heap.size() || heap[size_t(v_ref)].cls != vec_cid ||
                !monitor_free_for_current_thread(v_ref) ||
                size_t(s_vdata) >= heap[size_t(v_ref)].fields.size() ||
                size_t(s_vcnt) >= heap[size_t(v_ref)].fields.size()) {
                ++stats.find_fallbacks; return false;
            }
            const int cnt = heap[size_t(v_ref)].fields[size_t(s_vcnt)].i;
            const int d_ref = heap[size_t(v_ref)].fields[size_t(s_vdata)].ref;
            if (cnt < 0) { ++stats.find_fallbacks; return false; }
            if (cnt == 0) continue;
            if (d_ref <= 0 || size_t(d_ref) >= heap.size() || !heap[size_t(d_ref)].is_array ||
                heap[size_t(d_ref)].array_desc != "[Ljava/lang/Object;" ||
                size_t(cnt) > heap[size_t(d_ref)].elems.size()) {
                ++stats.find_fallbacks; return false;
            }
            const auto& elems = heap[size_t(d_ref)].elems;
            for (int i = cnt - 1; i >= 0; --i) {
                const int child = elems.get(size_t(i)).ref;
                if (child != 0) dfs.push_back(child);
            }
        }
        result = Value::of_ref(0);
        ++stats.find_hits;
        return true;
    }

    if (kind >= 37 && kind <= 39) { // VertexArray.getVertexCount / getComponentCount / getComponentType
        if (mcls.batch5_class != B5Trusted || mcls.init_state != 2) return false;
        const int slot = (kind == 37) ? mcls.batch5_slot0 : (kind == 38 ? mcls.batch5_slot1 : mcls.batch5_slot2);
        if (slot < 0 || size_t(slot) >= obj.fields.size()) return false;
        result = Value::of_i(obj.fields[size_t(slot)].i);
        ++stats.va_hits;
        return true;
    }

    if (r4::state.active) return false;

    // Exact IEEE-754 helpers matching M3GMath.java + Transform.java bit-for-bit.
    auto compute_rot_axis = [](float angle, float ax, float ay, float az, float rot[16]) {
        mat_identity(rot);
        const float axisLen = m3g_mesh242::add(
            m3g_mesh242::add(m3g_mesh242::mul(ax, ax), m3g_mesh242::mul(ay, ay)),
            m3g_mesh242::mul(az, az));
        if (angle == 0.0f || axisLen < 0.0001f) return;
        const float rad = m3g_mesh242::mul(angle, 0.017453292f);
        const float s = float(std::sin(double(rad)));
        const float c = float(std::cos(double(rad)));
        const float d = m3g_mesh242::sub(1.0f, c);
        float x = ax, y = ay, z = az;
        if (std::fabs(m3g_mesh242::sub(axisLen, 1.0f)) > 1.0e-6f) {
            const float invL = m3g_row240::fast_recip242(m3g_submesh242::jsqrt242(axisLen));
            x = m3g_mesh242::mul(x, invL);
            y = m3g_mesh242::mul(y, invL);
            z = m3g_mesh242::mul(z, invL);
        }
        rot[0]  = m3g_mesh242::add(m3g_mesh242::mul(m3g_mesh242::mul(x, x), d), c);
        rot[1]  = m3g_mesh242::sub(m3g_mesh242::mul(m3g_mesh242::mul(y, x), d), m3g_mesh242::mul(z, s));
        rot[2]  = m3g_mesh242::add(m3g_mesh242::mul(m3g_mesh242::mul(z, x), d), m3g_mesh242::mul(y, s));
        rot[4]  = m3g_mesh242::add(m3g_mesh242::mul(m3g_mesh242::mul(x, y), d), m3g_mesh242::mul(z, s));
        rot[5]  = m3g_mesh242::add(m3g_mesh242::mul(m3g_mesh242::mul(y, y), d), c);
        rot[6]  = m3g_mesh242::sub(m3g_mesh242::mul(m3g_mesh242::mul(z, y), d), m3g_mesh242::mul(x, s));
        rot[8]  = m3g_mesh242::sub(m3g_mesh242::mul(m3g_mesh242::mul(x, z), d), m3g_mesh242::mul(y, s));
        rot[9]  = m3g_mesh242::add(m3g_mesh242::mul(m3g_mesh242::mul(y, z), d), m3g_mesh242::mul(x, s));
        rot[10] = m3g_mesh242::add(m3g_mesh242::mul(m3g_mesh242::mul(z, z), d), c);
    };
    auto mat_mul_4x4 = [](const float l[16], const float r[16], float out[16]) {
        float tmp[16];
        for (int row = 0; row < 16; row += 4) {
            const float l0 = l[row], l1 = l[row + 1], l2 = l[row + 2], l3 = l[row + 3];
            for (int col = 0; col < 4; ++col) {
                tmp[row + col] = m3g_mesh242::add(
                    m3g_mesh242::add(m3g_mesh242::mul(l0, r[col]), m3g_mesh242::mul(l1, r[4 + col])),
                    m3g_mesh242::add(m3g_mesh242::mul(l2, r[8 + col]), m3g_mesh242::mul(l3, r[12 + col])));
            }
        }
        std::memcpy(out, tmp, sizeof(tmp));
    };

    if (kind >= 57 && kind <= 60) { // Vector.addElement / removeElementAt / removeElement / removeAllElements
        if (mcls.batch5_class != B5Vector || mcls.init_state != 2) return false;
        if (obj.cls != mm->class_id) { ++stats.vector_fallbacks; return false; }
        if (!monitor_free_for_current_thread(self)) { ++stats.vector_fallbacks; return false; }
        const int s_data = mcls.batch5_slot0, s_cnt = mcls.batch5_slot1;
        if (s_data < 0 || s_cnt < 0 || size_t(s_data) >= obj.fields.size() || size_t(s_cnt) >= obj.fields.size()) {
            ++stats.vector_fallbacks; return false;
        }
        const int cnt = obj.fields[size_t(s_cnt)].i;
        const int arr_ref = obj.fields[size_t(s_data)].ref;
        if (cnt < 0 || arr_ref <= 0 || size_t(arr_ref) >= VMS_HEAP(g_heap).size()) {
            ++stats.vector_fallbacks; return false;
        }
        auto& arr_obj = VMS_HEAP(g_heap)[size_t(arr_ref)];
        if (!arr_obj.is_array || arr_obj.array_desc != "[Ljava/lang/Object;" || size_t(cnt) > arr_obj.elems.size()) {
            ++stats.vector_fallbacks; return false;
        }
        if (kind == 57) { // addElement(Object) when capacity suffices (no allocation)
            if (size_t(cnt) >= arr_obj.elems.size()) { ++stats.vector_fallbacks; return false; }
            arr_obj.elems.set(size_t(cnt), a[1]);
            VMS_HEAP(g_heap)[size_t(self)].fields[size_t(s_cnt)] = Value::of_i(cnt + 1);
            ++stats.vector_hits;
            return true;
        }
        if (kind == 60) { // removeAllElements()
            for (int i = cnt - 1; i >= 0; --i) arr_obj.elems.set(size_t(i), Value::of_ref(0));
            VMS_HEAP(g_heap)[size_t(self)].fields[size_t(s_cnt)] = Value::of_i(0);
            ++stats.vector_hits;
            return true;
        }
        int rem_idx = -1;
        if (kind == 58) { // removeElementAt(int)
            rem_idx = a[1].i;
            if (rem_idx < 0 || rem_idx >= cnt) { ++stats.vector_fallbacks; return false; }
        } else { // kind == 59: removeElement(Object)
            const int target = a[1].ref;
            int eq_mode = 0, tcid = -1, int_slot = -1, int_val = 0;
            if (target != 0) {
                if (target < 0 || size_t(target) >= VMS_HEAP(g_heap).size()) { ++stats.vector_fallbacks; return false; }
                tcid = VMS_HEAP(g_heap)[size_t(target)].cls;
                if (tcid < 0 || size_t(tcid) >= VMS_CL(g_classes).size()) { ++stats.vector_fallbacks; return false; }
                const Class& tcls = VMS_CL(g_classes)[size_t(tcid)];
                Method* eq_m = find_method(tcid, "equals", "(Ljava/lang/Object;)Z", true);
                if (eq_m && eq_m->class_id >= 0 && size_t(eq_m->class_id) < VMS_CL(g_classes).size() &&
                    VMS_CL(g_classes)[size_t(eq_m->class_id)].name == "java/lang/Object") {
                    eq_mode = 0;
                } else if (tcls.name == "java/lang/String" && eq_m && eq_m->native && eq_m->class_id == tcid) {
                    eq_mode = 1;
                } else if (tcls.trusted_library && tcls.name == "java/lang/Integer") {
                    const Field* vf = find_field(tcid, "value", "I");
                    if (!vf || vf->is_static || vf->slot < 0 ||
                        size_t(vf->slot) >= VMS_HEAP(g_heap)[size_t(target)].fields.size()) {
                        ++stats.vector_fallbacks; return false;
                    }
                    int_slot = vf->slot;
                    int_val = VMS_HEAP(g_heap)[size_t(target)].fields[size_t(int_slot)].i;
                    eq_mode = 2;
                } else {
                    ++stats.vector_fallbacks; return false;
                }
            }
            for (int i = 0; i < cnt; ++i) {
                const int er = arr_obj.elems.get(size_t(i)).ref;
                if (er == target) { rem_idx = i; break; }
                if (eq_mode == 1 && er > 0 && size_t(er) < VMS_HEAP(g_heap).size() &&
                    VMS_HEAP(g_heap)[size_t(er)].cls == tcid &&
                    VMS_HEAP(g_heap)[size_t(er)].text == VMS_HEAP(g_heap)[size_t(target)].text) {
                    rem_idx = i; break;
                }
                if (eq_mode == 2 && er > 0 && size_t(er) < VMS_HEAP(g_heap).size() &&
                    VMS_HEAP(g_heap)[size_t(er)].cls == tcid &&
                    size_t(int_slot) < VMS_HEAP(g_heap)[size_t(er)].fields.size() &&
                    VMS_HEAP(g_heap)[size_t(er)].fields[size_t(int_slot)].i == int_val) {
                    rem_idx = i; break;
                }
            }
            if (rem_idx < 0) {
                result = Value::of_i(0);
                ++stats.vector_hits;
                ++stats.vec_indexof_hits;
                return true;
            }
        }
        for (int j = rem_idx; j + 1 < cnt; ++j) {
            arr_obj.elems.set(size_t(j), arr_obj.elems.get(size_t(j + 1)));
        }
        arr_obj.elems.set(size_t(cnt - 1), Value::of_ref(0));
        VMS_HEAP(g_heap)[size_t(self)].fields[size_t(s_cnt)] = Value::of_i(cnt - 1);
        if (kind == 59) { result = Value::of_i(1); ++stats.vec_indexof_hits; }
        ++stats.vector_hits;
        return true;
    }

    if (kind >= 53 && kind <= 56) { // Transform.postRotate / postMultiply / get([F) / set([F)
        if (mcls.batch5_class != B5Transform || mcls.init_state != 2 || obj.cls != mm->class_id) {
            ++stats.transform_fallbacks; return false;
        }
        const int s_mat = mcls.batch5_slot0, s_manip = mcls.batch5_slot1, s_scr = mcls.batch5_slot2;
        if (s_mat < 0 || size_t(s_mat) >= obj.fields.size()) { ++stats.transform_fallbacks; return false; }
        ArrayStorage* mat = m3g_array(obj.fields[size_t(s_mat)].ref, "[F", 16);
        if (!mat) { ++stats.transform_fallbacks; return false; }
        if (kind == 55 || kind == 56) { // get([F) / set([F)
            const int fa_ref = a[1].ref;
            ArrayStorage* fa = m3g_array(fa_ref, "[F", 16);
            if (!fa) { ++stats.transform_fallbacks; return false; } // preserve Java NPE / IAE
            float tmp[16];
            ArrayStorage* src_a = (kind == 55) ? mat : fa;
            ArrayStorage* dst_a = (kind == 55) ? fa : mat;
            if (!src_a->read_floats(0, tmp, 16)) {
                for (int i = 0; i < 16; ++i) tmp[i] = bits_f(src_a->get(size_t(i)).i);
            }
            if (!dst_a->copy_floats_preserving_versions(0, tmp, 16)) {
                ++stats.transform_fallbacks; return false;
            }
            ++stats.transform_hits;
            return true;
        }
        if (kind == 54) { // postMultiply(Transform)
            const int rhs_ref = a[1].ref;
            if (rhs_ref <= 0 || size_t(rhs_ref) >= VMS_HEAP(g_heap).size()) { ++stats.transform_fallbacks; return false; }
            const auto& rhs_obj = VMS_HEAP(g_heap)[size_t(rhs_ref)];
            if (rhs_obj.cls != mm->class_id || size_t(s_mat) >= rhs_obj.fields.size()) { ++stats.transform_fallbacks; return false; }
            ArrayStorage* rhs_mat = m3g_array(rhs_obj.fields[size_t(s_mat)].ref, "[F", 16);
            if (!rhs_mat) { ++stats.transform_fallbacks; return false; }
            float lm[16], rm[16], res[16];
            if (!mat->read_floats(0, lm, 16)) for (int i = 0; i < 16; ++i) lm[i] = bits_f(mat->get(size_t(i)).i);
            if (!rhs_mat->read_floats(0, rm, 16)) for (int i = 0; i < 16; ++i) rm[i] = bits_f(rhs_mat->get(size_t(i)).i);
            mat_mul_4x4(lm, rm, res);
            if (s_scr >= 0 && size_t(s_scr) < obj.fields.size()) {
                if (ArrayStorage* sc = m3g_array(obj.fields[size_t(s_scr)].ref, "[F", 16))
                    (void)sc->write_floats(0, res, 16);
            }
            if (!mat->write_floats(0, res, 16)) {
                for (int i = 0; i < 16; ++i) mat->set(size_t(i), Value::of_i(f_bits(res[i])));
            }
            ++stats.transform_hits;
            return true;
        }
        // kind == 53: postRotate(float, float, float, float)
        float lm[16], rot[16], res[16];
        if (!mat->read_floats(0, lm, 16)) for (int i = 0; i < 16; ++i) lm[i] = bits_f(mat->get(size_t(i)).i);
        compute_rot_axis(bits_f(a[1].i), bits_f(a[2].i), bits_f(a[3].i), bits_f(a[4].i), rot);
        mat_mul_4x4(lm, rot, res);
        if (s_manip >= 0 && size_t(s_manip) < obj.fields.size()) {
            if (ArrayStorage* mp = m3g_array(obj.fields[size_t(s_manip)].ref, "[F", 16))
                (void)mp->write_floats(0, rot, 16);
        }
        if (s_scr >= 0 && size_t(s_scr) < obj.fields.size()) {
            if (ArrayStorage* sc = m3g_array(obj.fields[size_t(s_scr)].ref, "[F", 16))
                (void)sc->write_floats(0, res, 16);
        }
        if (!mat->write_floats(0, res, 16)) {
            for (int i = 0; i < 16; ++i) mat->set(size_t(i), Value::of_i(f_bits(res[i])));
        }
        ++stats.transform_hits;
        return true;
    }

    if (kind >= 43 && kind <= 52) { // Transformable zero-allocation native ops
        if (mcls.batch5_class != B5Trusted || mcls.init_state != 2 ||
            !batch5_dependency_ready("javax/microedition/m3g/Transform", B5Transform) ||
            !batch5_dependency_ready("javax/microedition/m3g/Node", B5Trusted)) {
            ++stats.transformable_fallbacks; return false;
        }
        if (obj.cls < 0 || size_t(obj.cls) >= VMS_CL(g_classes).size()) {
            ++stats.transformable_fallbacks; return false;
        }
        const Class& rcls = VMS_CL(g_classes)[size_t(obj.cls)];
        if (rcls.init_state != 2 || (rcls.batch5_class != B5Trusted && rcls.batch5_class != B5Group)) {
            ++stats.transformable_fallbacks; return false;
        }
        const bool is_tex2d = (rcls.name == "javax/microedition/m3g/Texture2D");
        const int s_tr = mcls.batch5_slot0, s_sc = mcls.batch5_slot1, s_ro = mcls.batch5_slot2;
        if (s_tr < 0 || s_sc < 0 || s_ro < 0 ||
            size_t(std::max({s_tr, s_sc, s_ro})) >= obj.fields.size()) {
            ++stats.transformable_fallbacks; return false;
        }
        const int tr_cid = m3g_texture238::class_id("javax/microedition/m3g/Transform");
        const int node_cid = m3g_texture238::class_id("javax/microedition/m3g/Node");
        if (tr_cid < 0 || node_cid < 0) { ++stats.transformable_fallbacks; return false; }
        const Class& tr_cls = VMS_CL(g_classes)[size_t(tr_cid)];
        const int s_tmat = tr_cls.batch5_slot0, s_tmanip = tr_cls.batch5_slot1, s_tscr = tr_cls.batch5_slot2;
        if (s_tmat < 0) { ++stats.transformable_fallbacks; return false; }

        auto get_comp_mat = [&](int comp_ref, ArrayStorage*& out_mat, int& out_obj_ref) -> bool {
            if (comp_ref <= 0 || size_t(comp_ref) >= VMS_HEAP(g_heap).size()) return false;
            const auto& co = VMS_HEAP(g_heap)[size_t(comp_ref)];
            if (co.cls != tr_cid || size_t(s_tmat) >= co.fields.size()) return false;
            out_mat = m3g_array(co.fields[size_t(s_tmat)].ref, "[F", 16);
            out_obj_ref = comp_ref;
            return out_mat != nullptr;
        };

        if (kind == 50 || kind == 51) { // getTranslation([F) / getScale([F) — zero new float[16]!
            ArrayStorage* xyz = m3g_array(a[1].ref, "[F", 3);
            if (!xyz) { ++stats.transformable_fallbacks; return false; }
            ArrayStorage* cmat = nullptr; int dummy = 0;
            if (!get_comp_mat(obj.fields[size_t(kind == 50 ? s_tr : s_sc)].ref, cmat, dummy)) {
                ++stats.transformable_fallbacks; return false;
            }
            float out3[3];
            if (kind == 50) {
                out3[0] = bits_f(cmat->get(3).i);
                out3[1] = bits_f(cmat->get(7).i);
                out3[2] = bits_f(cmat->get(11).i);
            } else {
                out3[0] = bits_f(cmat->get(0).i);
                out3[1] = bits_f(cmat->get(5).i);
                out3[2] = bits_f(cmat->get(10).i);
            }
            if (!xyz->write_floats(0, out3, 3)) {
                for (size_t k = 0; k < 3; ++k) xyz->set(k, Value::of_i(f_bits(out3[k])));
            }
            ++stats.transformable_hits;
            return true;
        }

        // Pre-validate Node.invalidateTransformable() ancestor chain BEFORE mutating!
        int s_parent = -1, s_has_rend = -1, s_has_bones = -1, s_dirty = -1;
        bool need_inv_walk = false;
        int inv_start = 0;
        if (!is_tex2d) {
            const Field* fp = find_field(node_cid, "parent", "Ljavax/microedition/m3g/Node;");
            const Field* fr = find_field(node_cid, "hasRenderables", "Z");
            const Field* fb = find_field(node_cid, "hasBones", "Z");
            const Field* fd = find_field(node_cid, "dirtyBits", "[Z");
            if (!fp || !fr || !fb || !fd) { ++stats.transformable_fallbacks; return false; }
            s_parent = fp->slot; s_has_rend = fr->slot; s_has_bones = fb->slot; s_dirty = fd->slot;
            if (size_t(std::max({s_parent, s_has_rend, s_has_bones, s_dirty})) >= obj.fields.size()) {
                ++stats.transformable_fallbacks; return false;
            }
            const int p0 = obj.fields[size_t(s_parent)].ref;
            if (p0 != 0 && (obj.fields[size_t(s_has_rend)].i != 0 || obj.fields[size_t(s_has_bones)].i != 0)) {
                need_inv_walk = true;
                inv_start = p0;
                int cur = p0, depth = 0;
                while (cur != 0) {
                    if (++depth > 256 || cur < 0 || size_t(cur) >= VMS_HEAP(g_heap).size()) {
                        ++stats.transformable_fallbacks; return false;
                    }
                    const auto& po = VMS_HEAP(g_heap)[size_t(cur)];
                    if (po.cls < 0 || size_t(po.cls) >= VMS_CL(g_classes).size()) {
                        ++stats.transformable_fallbacks; return false;
                    }
                    const Class& pc = VMS_CL(g_classes)[size_t(po.cls)];
                    if (pc.init_state != 2 || (pc.batch5_class != B5Group && pc.batch5_class != B5Trusted) ||
                        size_t(std::max(s_parent, s_dirty)) >= po.fields.size() ||
                        !m3g_array(po.fields[size_t(s_dirty)].ref, "[Z", 2)) {
                        ++stats.transformable_fallbacks; return false;
                    }
                    cur = po.fields[size_t(s_parent)].ref;
                }
            }
        }

        auto run_invalidate = [&]() {
            if (!need_inv_walk) return;
            int cur = inv_start;
            while (cur != 0) {
                const auto& po = VMS_HEAP(g_heap)[size_t(cur)];
                ArrayStorage* db = m3g_array(po.fields[size_t(s_dirty)].ref, "[Z", 2);
                if (!db || (db->get(0).i == 0 && db->get(1).i == 0)) break;
                db->set(0, Value::of_i(0));
                db->set(1, Value::of_i(0));
                cur = po.fields[size_t(s_parent)].ref;
            }
        };

        if (kind == 43 || kind == 44) { // setTranslation(FFF) / translate(FFF)
            ArrayStorage* cmat = nullptr; int comp_ref = 0;
            if (!get_comp_mat(obj.fields[size_t(s_tr)].ref, cmat, comp_ref)) {
                ++stats.transformable_fallbacks; return false;
            }
            const float tx = bits_f(a[1].i), ty = bits_f(a[2].i), tz = bits_f(a[3].i);
            float m[16];
            if (kind == 43) {
                mat_identity(m);
                m[3] = tx; m[7] = ty; m[11] = tz;
            } else {
                if (!cmat->read_floats(0, m, 16)) for (int i = 0; i < 16; ++i) m[i] = bits_f(cmat->get(size_t(i)).i);
                m[3]  = m3g_mesh242::add(m[3],  m3g_mesh242::add(m3g_mesh242::add(m3g_mesh242::mul(m[0], tx), m3g_mesh242::mul(m[1], ty)), m3g_mesh242::mul(m[2], tz)));
                m[7]  = m3g_mesh242::add(m[7],  m3g_mesh242::add(m3g_mesh242::add(m3g_mesh242::mul(m[4], tx), m3g_mesh242::mul(m[5], ty)), m3g_mesh242::mul(m[6], tz)));
                m[11] = m3g_mesh242::add(m[11], m3g_mesh242::add(m3g_mesh242::add(m3g_mesh242::mul(m[8], tx), m3g_mesh242::mul(m[9], ty)), m3g_mesh242::mul(m[10], tz)));
                m[15] = m3g_mesh242::add(m[15], m3g_mesh242::add(m3g_mesh242::add(m3g_mesh242::mul(m[12], tx), m3g_mesh242::mul(m[13], ty)), m3g_mesh242::mul(m[14], tz)));
            }
            if (!cmat->write_floats(0, m, 16)) {
                for (int i = 0; i < 16; ++i) cmat->set(size_t(i), Value::of_i(f_bits(m[i])));
            }
            run_invalidate();
            ++stats.transformable_hits;
            return true;
        }

        if (kind == 45 || kind == 46) { // setScale(FFF) / scale(FFF)
            ArrayStorage* cmat = nullptr; int comp_ref = 0;
            if (!get_comp_mat(obj.fields[size_t(s_sc)].ref, cmat, comp_ref)) {
                ++stats.transformable_fallbacks; return false;
            }
            const float sx = bits_f(a[1].i), sy = bits_f(a[2].i), sz = bits_f(a[3].i);
            float m[16];
            if (kind == 45) {
                mat_identity(m);
                m[0] = sx; m[5] = sy; m[10] = sz;
            } else {
                if (!cmat->read_floats(0, m, 16)) for (int i = 0; i < 16; ++i) m[i] = bits_f(cmat->get(size_t(i)).i);
                m[0] = m3g_mesh242::mul(m[0], sx); m[1] = m3g_mesh242::mul(m[1], sy); m[2] = m3g_mesh242::mul(m[2], sz);
                m[4] = m3g_mesh242::mul(m[4], sx); m[5] = m3g_mesh242::mul(m[5], sy); m[6] = m3g_mesh242::mul(m[6], sz);
                m[8] = m3g_mesh242::mul(m[8], sx); m[9] = m3g_mesh242::mul(m[9], sy); m[10] = m3g_mesh242::mul(m[10], sz);
                m[12] = m3g_mesh242::mul(m[12], sx); m[13] = m3g_mesh242::mul(m[13], sy); m[14] = m3g_mesh242::mul(m[14], sz);
            }
            if (!cmat->write_floats(0, m, 16)) {
                for (int i = 0; i < 16; ++i) cmat->set(size_t(i), Value::of_i(f_bits(m[i])));
            }
            run_invalidate();
            ++stats.transformable_hits;
            return true;
        }

        if (kind == 47 || kind == 48 || kind == 49) { // setOrientation / postRotate / preRotate
            ArrayStorage* cmat = nullptr; int comp_ref = 0;
            if (!get_comp_mat(obj.fields[size_t(s_ro)].ref, cmat, comp_ref)) {
                ++stats.transformable_fallbacks; return false;
            }
            float rot[16], cur[16], res[16];
            compute_rot_axis(bits_f(a[1].i), bits_f(a[2].i), bits_f(a[3].i), bits_f(a[4].i), rot);
            if (kind == 47) {
                std::memcpy(res, rot, sizeof(rot));
            } else {
                if (!cmat->read_floats(0, cur, 16)) for (int i = 0; i < 16; ++i) cur[i] = bits_f(cmat->get(size_t(i)).i);
                if (kind == 48) mat_mul_4x4(cur, rot, res);
                else mat_mul_4x4(rot, cur, res);
            }
            const auto& co = VMS_HEAP(g_heap)[size_t(comp_ref)];
            if (s_tmanip >= 0 && size_t(s_tmanip) < co.fields.size()) {
                if (ArrayStorage* mp = m3g_array(co.fields[size_t(s_tmanip)].ref, "[F", 16))
                    (void)mp->write_floats(0, rot, 16);
            }
            if (s_tscr >= 0 && size_t(s_tscr) < co.fields.size()) {
                if (ArrayStorage* sc = m3g_array(co.fields[size_t(s_tscr)].ref, "[F", 16))
                    (void)sc->write_floats(0, res, 16);
            }
            if (!cmat->write_floats(0, res, 16)) {
                for (int i = 0; i < 16; ++i) cmat->set(size_t(i), Value::of_i(f_bits(res[i])));
            }
            run_invalidate();
            ++stats.transformable_hits;
            return true;
        }

        if (kind == 52) { // setTransform(Transform)
            const Field* fm = find_field(mm->class_id, "matrix", "Ljavax/microedition/m3g/Transform;");
            const Field* fsc = find_field(mm->class_id, "scratch", "[F");
            if (!fm || !fsc || size_t(std::max(fm->slot, fsc->slot)) >= obj.fields.size()) {
                ++stats.transformable_fallbacks; return false;
            }
            ArrayStorage* dst_mat = nullptr; int comp_ref = 0;
            if (!get_comp_mat(obj.fields[size_t(fm->slot)].ref, dst_mat, comp_ref)) {
                ++stats.transformable_fallbacks; return false;
            }
            const int src_tr = a[1].ref;
            float m[16];
            if (src_tr == 0) {
                mat_identity(m);
            } else {
                ArrayStorage* src_mat = nullptr; int src_comp = 0;
                if (!get_comp_mat(src_tr, src_mat, src_comp)) {
                    ++stats.transformable_fallbacks; return false;
                }
                if (!src_mat->read_floats(0, m, 16)) {
                    for (int i = 0; i < 16; ++i) m[i] = bits_f(src_mat->get(size_t(i)).i);
                }
                if (!is_tex2d) {
                    if (ArrayStorage* scr = m3g_array(obj.fields[size_t(fsc->slot)].ref, "[F", 16)) {
                        (void)scr->write_floats(0, m, 16);
                    }
                }
            }
            run_invalidate();
            if (!dst_mat->write_floats(0, m, 16)) {
                for (int i = 0; i < 16; ++i) dst_mat->set(size_t(i), Value::of_i(f_bits(m[i])));
            }
            ++stats.transformable_hits;
            return true;
        }
    }

    return false;
}

// ---------------------------------------------------------------------------
// Intrinsics 40..41: Group.pick(...) native raycast + Mesh AABB slab reject
// Zero Java heap allocations, O(1) static Mesh AABB reject, bit-exact IEEE-754
// double Moller-Trumbore + M3GMath.sqrt normal & sprite intersection.
// ---------------------------------------------------------------------------
struct PickVaBoundsEntry {
    uint64_t epoch = 0;
    int arr_ref = 0;
    uint32_t arr_gen = 0;
    uint64_t layout_ver = 0;
    uint64_t content_ver = 0;
    uint32_t num_verts = 0;
    int16_t rmin[3] = {};
    int16_t rmax[3] = {};
};
inline PickVaBoundsEntry g_pick_va_bounds[512];

struct PickIbBoundsEntry {
    uint64_t epoch = 0;
    int arr_ref = 0;
    uint32_t arr_gen = 0;
    uint64_t layout_ver = 0;
    uint64_t content_ver = 0;
    uint32_t count = 0;
    int32_t min_idx = 0;
    int32_t max_idx = -1;
};
inline PickIbBoundsEntry g_pick_ib_bounds[512];

static inline void pick_get_va_bounds(int backing_ref, const ArrayStorage& backing, int comp_type,
                                      int num_verts, int16_t out_min[3], int16_t out_max[3]) {
    const uint64_t ep = resver::g_epoch;
    const uint32_t gen = VMS_HEAP(g_heap)[size_t(backing_ref)].generation;
    const uint64_t lv = backing.layout_version();
    const uint64_t cv = backing.content_version();
    auto& slot = g_pick_va_bounds[(uint32_t(backing_ref) * 2654435761u) & 511u];
    if (slot.epoch == ep && slot.arr_ref == backing_ref && slot.arr_gen == gen &&
        slot.layout_ver == lv && slot.content_ver == cv && slot.num_verts == uint32_t(num_verts)) {
        for (int k = 0; k < 3; ++k) { out_min[k] = slot.rmin[k]; out_max[k] = slot.rmax[k]; }
        return;
    }
    int16_t mn[3] = {32767, 32767, 32767}, mx[3] = {-32768, -32768, -32768};
    if (comp_type == 1) {
        const int8_t* p = reinterpret_cast<const int8_t*>(backing.byte_data());
        for (int v = 0; v < num_verts; ++v) {
            for (int k = 0; k < 3; ++k) {
                const int16_t val = int16_t(p[size_t(v) * 3u + size_t(k)]);
                if (val < mn[k]) mn[k] = val;
                if (val > mx[k]) mx[k] = val;
            }
        }
    } else {
        const int16_t* p = backing.short_data();
        for (int v = 0; v < num_verts; ++v) {
            for (int k = 0; k < 3; ++k) {
                const int16_t val = p[size_t(v) * 3u + size_t(k)];
                if (val < mn[k]) mn[k] = val;
                if (val > mx[k]) mx[k] = val;
            }
        }
    }
    slot = PickVaBoundsEntry{ep, backing_ref, gen, lv, cv, uint32_t(num_verts),
                             {mn[0], mn[1], mn[2]}, {mx[0], mx[1], mx[2]}};
    for (int k = 0; k < 3; ++k) { out_min[k] = mn[k]; out_max[k] = mx[k]; }
}

static inline bool pick_check_ib_bounds(int idx_ref, const ArrayStorage& idx_arr, size_t count, int num_verts) {
    if (count == 0) return true;
    const uint64_t ep = resver::g_epoch;
    const uint32_t gen = VMS_HEAP(g_heap)[size_t(idx_ref)].generation;
    const uint64_t lv = idx_arr.layout_version();
    const uint64_t cv = idx_arr.content_version();
    auto& slot = g_pick_ib_bounds[(uint32_t(idx_ref) * 2654435761u) & 511u];
    if (slot.epoch == ep && slot.arr_ref == idx_ref && slot.arr_gen == gen &&
        slot.layout_ver == lv && slot.content_ver == cv && slot.count == uint32_t(count)) {
        return slot.min_idx >= 0 && slot.max_idx < num_verts;
    }
    const int32_t* p = idx_arr.int_data();
    if (!p) return false;
    int32_t mn = p[0], mx = p[0];
    for (size_t i = 1; i < count; ++i) {
        const int32_t v = p[i];
        if (v < mn) mn = v;
        if (v > mx) mx = v;
    }
    slot = PickIbBoundsEntry{ep, idx_ref, gen, lv, cv, uint32_t(count), mn, mx};
    return mn >= 0 && mx < num_verts;
}

#if defined(__GNUC__)
[[gnu::noinline]]
#endif
static bool intrinsic_group_pick(uint8_t kind, const Value* a, Value& out_result) {
    if (!scene5_enabled || !pick_enabled) return false;
    const int self = a[0].ref;
    if (self <= 0 || size_t(self) >= VMS_HEAP(g_heap).size()) { ++stats.pick_fallbacks; return false; }
    const int self_cid = VMS_HEAP(g_heap)[size_t(self)].cls;
    if (self_cid < 0 || size_t(self_cid) >= VMS_CL(g_classes).size()) { ++stats.pick_fallbacks; return false; }
    const auto& self_cls = VMS_CL(g_classes)[size_t(self_cid)];
    const bool self_ok = self_cls.init_state == 2 &&
        (self_cls.batch5_class == B5Group ||
         (self_cls.batch5_class == B5Trusted && self_cls.name == "javax/microedition/m3g/World"));
    if (!self_ok ||
        !batch5_dependency_ready("javax/microedition/m3g/Node", B5Trusted) ||
        !batch5_dependency_ready("javax/microedition/m3g/Group", B5Group) ||
        !batch5_dependency_ready("javax/microedition/m3g/Transform", B5Transform) ||
        !batch5_dependency_ready("javax/microedition/m3g/VertexArray", B5Trusted) ||
        !batch5_dependency_ready("javax/microedition/m3g/VertexBuffer", B5Trusted) ||
        !batch5_dependency_ready("javax/microedition/m3g/IndexBuffer", B5Trusted) ||
        !batch5_dependency_ready("javax/microedition/m3g/M3GMath", B5Trusted)) {
        ++stats.pick_fallbacks; return false;
    }

    const bool with_camera = (kind == 41);
    const int scope = a[1].i;
    const int camera = with_camera ? a[4].ref : 0;
    const int ri = with_camera ? a[5].ref : a[8].ref;

    Value* ri_node_f = nullptr;
    Value* ri_dist_f = nullptr;
    Value* ri_sub_f = nullptr;
    ArrayStorage* ri_ray_a = nullptr;
    ArrayStorage* ri_norm_a = nullptr;
    ArrayStorage* ri_ts_a = nullptr;
    ArrayStorage* ri_tt_a = nullptr;
    if (ri != 0) {
        if (ri < 0 || size_t(ri) >= VMS_HEAP(g_heap).size()) { ++stats.pick_fallbacks; return false; }
        const int rcid = VMS_HEAP(g_heap)[size_t(ri)].cls;
        if (rcid < 0 || size_t(rcid) >= VMS_CL(g_classes).size() ||
            VMS_CL(g_classes)[size_t(rcid)].init_state != 2 ||
            VMS_CL(g_classes)[size_t(rcid)].batch5_class != B5Trusted ||
            VMS_CL(g_classes)[size_t(rcid)].name != "javax/microedition/m3g/RayIntersection") {
            ++stats.pick_fallbacks; return false;
        }
        ri_node_f = m3g_field(ri, "intersected", "Ljavax/microedition/m3g/Node;");
        ri_dist_f = m3g_field(ri, "distance", "F");
        ri_sub_f = m3g_field(ri, "submeshIndex", "I");
        ri_ray_a = m3g_array(m3g_ref(ri, "ray", "[F"), "[F", 6);
        ri_norm_a = m3g_array(m3g_ref(ri, "normal", "[F"), "[F", 3);
        ri_ts_a = m3g_array(m3g_ref(ri, "textureS", "[F"), "[F", 0);
        ri_tt_a = m3g_array(m3g_ref(ri, "textureT", "[F"), "[F", 0);
        if (!ri_node_f || !ri_dist_f || !ri_sub_f || !ri_ray_a || !ri_norm_a || !ri_ts_a || !ri_tt_a) {
            ++stats.pick_fallbacks; return false;
        }
    }

    int cam_proj_type = 0;
    float cam_proj[16] = {};
    bool cam_was_dirty = false;
    float cp[8] = {};
    float ray[6] = {};

    if (with_camera) {
        if (!camera) { ++stats.pick_fallbacks; return false; } // NullPointerException in Java
        if (!read_camera_projection(camera, cam_proj_type, cam_proj, &cam_was_dirty)) {
            ++stats.pick_fallbacks; return false;
        }
        float inv_proj[16];
        if (!mat_invert_exact(cam_proj, inv_proj)) { ++stats.pick_fallbacks; return false; }
        const float x = bits_f(a[2].i), y = bits_f(a[3].i);
        cp[0] = 2.0f * x - 1.0f; cp[1] = 1.0f - 2.0f * y; cp[2] = -1.0f; cp[3] = 1.0f;
        cp[4] = 2.0f * x - 1.0f; cp[5] = 1.0f - 2.0f * y; cp[6] =  1.0f; cp[7] = 1.0f;
        for (int off = 0; off <= 4; off += 4) {
            const float px = cp[off], py = cp[off + 1], pz = cp[off + 2], pw = cp[off + 3];
            const float tx = inv_proj[0] * px + inv_proj[1] * py + inv_proj[2] * pz + inv_proj[3] * pw;
            const float ty = inv_proj[4] * px + inv_proj[5] * py + inv_proj[6] * pz + inv_proj[7] * pw;
            const float tz = inv_proj[8] * px + inv_proj[9] * py + inv_proj[10] * pz + inv_proj[11] * pw;
            const float tw = inv_proj[12] * px + inv_proj[13] * py + inv_proj[14] * pz + inv_proj[15] * pw;
            const float invW = 1.0f / tw;
            cp[off]     = tx * invW;
            cp[off + 1] = ty * invW;
            cp[off + 2] = tz * invW;
            cp[off + 3] = 1.0f;
        }
        float cam_to_self[16];
        if (compute_node_transform_to(camera, self, cam_to_self) != 1) {
            ++stats.pick_fallbacks; return false; // IllegalStateException / ArithmeticException in Java
        }
        for (int off = 0; off <= 4; off += 4) {
            const float px = cp[off], py = cp[off + 1], pz = cp[off + 2], pw = cp[off + 3];
            cp[off]     = cam_to_self[0] * px + cam_to_self[1] * py + cam_to_self[2] * pz + cam_to_self[3] * pw;
            cp[off + 1] = cam_to_self[4] * px + cam_to_self[5] * py + cam_to_self[6] * pz + cam_to_self[7] * pw;
            cp[off + 2] = cam_to_self[8] * px + cam_to_self[9] * py + cam_to_self[10] * pz + cam_to_self[11] * pw;
            cp[off + 3] = cam_to_self[12] * px + cam_to_self[13] * py + cam_to_self[14] * pz + cam_to_self[15] * pw;
        }
        ray[0] = cp[0]; ray[1] = cp[1]; ray[2] = cp[2];
        ray[3] = cp[4] - cp[0]; ray[4] = cp[5] - cp[1]; ray[5] = cp[6] - cp[2];
    } else {
        ray[0] = bits_f(a[2].i); ray[1] = bits_f(a[3].i); ray[2] = bits_f(a[4].i);
        ray[3] = bits_f(a[5].i); ray[4] = bits_f(a[6].i); ray[5] = bits_f(a[7].i);
        if (ray[3] == 0.0f && ray[4] == 0.0f && ray[5] == 0.0f) {
            ++stats.pick_fallbacks; return false; // IllegalArgumentException in Java
        }
    }

    struct PickBest {
        int node = 0;
        float distance = std::numeric_limits<float>::infinity();
        int submesh = 0;
        float normal[3] = {0.0f, 0.0f, 1.0f};
        float texS[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        float texT[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    } best;

    int self_picking = 0;
    if (!m3g_int(self, "picking", "Z", self_picking)) { ++stats.pick_fallbacks; return false; }

    auto trusted_class_name = [](int ref) -> const std::string* {
        if (ref <= 0 || size_t(ref) >= VMS_HEAP(g_heap).size()) return nullptr;
        const int cid = VMS_HEAP(g_heap)[size_t(ref)].cls;
        if (cid < 0 || size_t(cid) >= VMS_CL(g_classes).size()) return nullptr;
        const auto& cls = VMS_CL(g_classes)[size_t(cid)];
        if (cls.init_state != 2 || (cls.batch5_class != B5Trusted && cls.batch5_class != B5Group)) return nullptr;
        return &cls.name;
    };

    auto read_va_elem = [](const int8_t* b_ptr, const int16_t* s_ptr, size_t idx) -> float {
        return b_ptr ? float(b_ptr[idx]) : float(s_ptr[idx]);
    };

    std::vector<float> heap_pos;
    if (self_picking != 0) {
        std::vector<int> stack;
        stack.reserve(32);
        stack.push_back(self);
        int visited = 0;
        while (!stack.empty()) {
            if (++visited > 4096) { ++stats.pick_fallbacks; return false; }
            const int node = stack.back();
            stack.pop_back();
            int picking = 0;
            if (!m3g_int(node, "picking", "Z", picking)) { ++stats.pick_fallbacks; return false; }
            if (!picking) continue;

            const std::string* nm = trusted_class_name(node);
            if (!nm) { ++stats.pick_fallbacks; return false; }

            if (*nm == "javax/microedition/m3g/Group" || *nm == "javax/microedition/m3g/World") {
                const int first = m3g_ref(node, "firstChild", "Ljavax/microedition/m3g/Node;");
                if (!first) continue;
                int cur = first, guard = 0;
                int children_buf[256];
                std::vector<int> children_vec;
                do {
                    if (++guard > 2048) { ++stats.pick_fallbacks; return false; }
                    if (guard <= 256 && children_vec.empty()) children_buf[guard - 1] = cur;
                    else {
                        if (children_vec.empty()) children_vec.assign(children_buf, children_buf + 256);
                        children_vec.push_back(cur);
                    }
                    cur = m3g_ref(cur, "right", "Ljavax/microedition/m3g/Node;");
                    if (!cur) { ++stats.pick_fallbacks; return false; }
                } while (cur != first);
                if (children_vec.empty()) {
                    for (int i = guard - 1; i >= 0; --i) stack.push_back(children_buf[i]);
                } else {
                    for (int i = int(children_vec.size()) - 1; i >= 0; --i) stack.push_back(children_vec[size_t(i)]);
                }
            } else if (*nm == "javax/microedition/m3g/Camera" || *nm == "javax/microedition/m3g/Light") {
                continue;
            } else if (*nm == "javax/microedition/m3g/Sprite3D") {
                if (!with_camera) continue;
                int scaled = 0, spr_scope = 0;
                const int app = m3g_ref(node, "appearance", "Ljavax/microedition/m3g/Appearance;");
                if (!m3g_int(node, "scaled", "Z", scaled) || !m3g_int(node, "scope", "I", spr_scope)) {
                    ++stats.pick_fallbacks; return false;
                }
                if (!scaled || !app || (scope & spr_scope) == 0) continue;
                const std::string* app_nm = trusted_class_name(app);
                if (!app_nm || *app_nm != "javax/microedition/m3g/Appearance") { ++stats.pick_fallbacks; return false; }

                float spr_to_cam[16];
                if (compute_node_transform_to(node, camera, spr_to_cam) != 1) {
                    ++stats.pick_fallbacks; return false;
                }
                float pts[12] = {0,0,0,1,  0.5f,0,0,1,  0,0.5f,0,1};
                for (int off = 0; off <= 8; off += 4) {
                    const float px = pts[off], py = pts[off + 1], pz = pts[off + 2], pw = pts[off + 3];
                    pts[off]     = spr_to_cam[0] * px + spr_to_cam[1] * py + spr_to_cam[2] * pz + spr_to_cam[3] * pw;
                    pts[off + 1] = spr_to_cam[4] * px + spr_to_cam[5] * py + spr_to_cam[6] * pz + spr_to_cam[7] * pw;
                    pts[off + 2] = spr_to_cam[8] * px + spr_to_cam[9] * py + spr_to_cam[10] * pz + spr_to_cam[11] * pw;
                    pts[off + 3] = spr_to_cam[12] * px + spr_to_cam[13] * py + spr_to_cam[14] * pz + spr_to_cam[15] * pw;
                }
                const float cx = pts[0] / pts[3], cy = pts[1] / pts[3], cz = pts[2] / pts[3];
                const float dxw = pts[4] / pts[7] - cx, dyw = pts[5] / pts[7] - cy, dzw = pts[6] / pts[7] - cz;
                const float dxh = pts[8] / pts[11] - cx, dyh = pts[9] / pts[11] - cy, dzh = pts[10] / pts[11] - cz;
                const float halfW = m3g_submesh242::jsqrt242(dxw * dxw + dyw * dyw + dzw * dzw);
                const float halfH = m3g_submesh242::jsqrt242(dxh * dxh + dyh * dyh + dzh * dzh);
                const float rayOZ = cp[2], rayDZ = cp[6] - cp[2];
                if (rayDZ == 0.0f || halfW == 0.0f || halfH == 0.0f) continue;
                const float dist = (cz - rayOZ) / rayDZ;
                if (!(dist >= 0.0f && dist < best.distance)) continue;
                const float hitX = cp[0] + dist * (cp[4] - cp[0]);
                const float hitY = cp[1] + dist * (cp[5] - cp[1]);
                if (hitX < cx - halfW || hitX > cx + halfW || hitY < cy - halfH || hitY > cy + halfH) continue;

                best.node = node;
                best.distance = dist;
                best.submesh = 0;
                best.normal[0] = 0.0f; best.normal[1] = 0.0f; best.normal[2] = 1.0f;
                for (int u = 0; u < 4; ++u) best.texS[u] = best.texT[u] = 0.0f;
                best.texS[0] = (hitX - (cx - halfW)) / (2.0f * halfW);
                best.texT[0] = ((cy + halfH) - hitY) / (2.0f * halfH);
            } else if (*nm == "javax/microedition/m3g/Mesh" || *nm == "javax/microedition/m3g/MorphingMesh") {
                int mesh_scope = 0;
                if (!m3g_int(node, "scope", "I", mesh_scope)) { ++stats.pick_fallbacks; return false; }
                if ((scope & mesh_scope) == 0) continue;

                int vb = m3g_ref(node, "vertices", "Ljavax/microedition/m3g/VertexBuffer;");
                if (*nm == "javax/microedition/m3g/MorphingMesh") {
                    ArrayStorage* t_arr = m3g_array(m3g_ref(node, "targets", "[Ljavax/microedition/m3g/VertexBuffer;"),
                                                    "[Ljavax/microedition/m3g/VertexBuffer;", 0);
                    if (t_arr && t_arr->size() > 0 && vb) {
                        ArrayStorage* db = m3g_array(m3g_ref(node, "dirtyBits", "[Z"), "[Z", 2);
                        const int mvb = m3g_ref(node, "morphedVertices", "Ljavax/microedition/m3g/VertexBuffer;");
                        if (!db || !mvb || db->get(1).i != 0) { ++stats.pick_fallbacks; return false; }
                        vb = mvb;
                    }
                }
                const std::string* vb_nm = trusted_class_name(vb);
                if (!vb_nm || *vb_nm != "javax/microedition/m3g/VertexBuffer") { ++stats.pick_fallbacks; return false; }

                const int pos_va = m3g_ref(vb, "positions", "Ljavax/microedition/m3g/VertexArray;");
                const std::string* pva_nm = trusted_class_name(pos_va);
                if (!pva_nm || *pva_nm != "javax/microedition/m3g/VertexArray") {
                    ++stats.pick_fallbacks; return false; // IllegalStateException when null
                }
                int nv = 0, nc = 0, ct = 0, pos_scale_b = 0;
                ArrayStorage* pos_bias_a = m3g_array(m3g_ref(vb, "positionBias", "[F"), "[F", 3);
                if (!pos_bias_a || !m3g_int(pos_va, "numVertices", "I", nv) ||
                    !m3g_int(pos_va, "numComponents", "I", nc) ||
                    !m3g_int(pos_va, "componentType", "I", ct) ||
                    !m3g_int(vb, "positionScale", "F", pos_scale_b) ||
                    nv <= 0 || nc != 3 || (ct != 1 && ct != 2)) {
                    ++stats.pick_fallbacks; return false;
                }
                const int pos_arr_ref = m3g_ref(pos_va, ct == 1 ? "vertArrayByteSize" : "vertArrayShortSize",
                                                ct == 1 ? "[B" : "[S");
                ArrayStorage* pos_arr = m3g_array(pos_arr_ref, ct == 1 ? "[B" : "[S", size_t(nv) * 3u);
                if (!pos_arr) { ++stats.pick_fallbacks; return false; }

                float self_to_mesh[16];
                if (compute_node_transform_to(self, node, self_to_mesh) != 1) {
                    ++stats.pick_fallbacks; return false; // ArithmeticException in Java
                }
                float lr[8] = {ray[0], ray[1], ray[2], 1.0f, ray[3], ray[4], ray[5], 0.0f};
                for (int off = 0; off <= 4; off += 4) {
                    const float px = lr[off], py = lr[off + 1], pz = lr[off + 2], pw = lr[off + 3];
                    lr[off]     = self_to_mesh[0] * px + self_to_mesh[1] * py + self_to_mesh[2] * pz + self_to_mesh[3] * pw;
                    lr[off + 1] = self_to_mesh[4] * px + self_to_mesh[5] * py + self_to_mesh[6] * pz + self_to_mesh[7] * pw;
                    lr[off + 2] = self_to_mesh[8] * px + self_to_mesh[9] * py + self_to_mesh[10] * pz + self_to_mesh[11] * pw;
                    lr[off + 3] = self_to_mesh[12] * px + self_to_mesh[13] * py + self_to_mesh[14] * pz + self_to_mesh[15] * pw;
                }

                ArrayStorage* ibs = m3g_array(m3g_ref(node, "submeshes", "[Ljavax/microedition/m3g/IndexBuffer;"),
                                              "[Ljavax/microedition/m3g/IndexBuffer;", 0);
                ArrayStorage* apps = m3g_array(m3g_ref(node, "appearances", "[Ljavax/microedition/m3g/Appearance;"),
                                               "[Ljavax/microedition/m3g/Appearance;", 0);
                if (!ibs || !apps || ibs->size() != apps->size()) { ++stats.pick_fallbacks; return false; }
                const size_t n_sub = ibs->size();
                if (n_sub > 64) { ++stats.pick_fallbacks; return false; }

                struct SubmeshPickPlan {
                    int app = 0;
                    const int32_t* idx = nullptr;
                    size_t idx_len = 0;
                    int culling = 160;
                    int winding = 168;
                } sm_plans[64];
                size_t active_submeshes = 0;

                for (size_t sm = 0; sm < n_sub; ++sm) {
                    const int app = apps->get(sm).ref;
                    if (!app) continue;
                    const std::string* app_nm = trusted_class_name(app);
                    const int ib = ibs->get(sm).ref;
                    const std::string* ib_nm = trusted_class_name(ib);
                    if (!app_nm || *app_nm != "javax/microedition/m3g/Appearance" ||
                        !ib_nm || *ib_nm != "javax/microedition/m3g/TriangleStripArray") {
                        ++stats.pick_fallbacks; return false;
                    }
                    int idx_cnt = 0;
                    const int idx_ref = m3g_ref(ib, "indices", "[I");
                    ArrayStorage* idx_arr = m3g_array(idx_ref, "[I", 0);
                    if (!idx_arr || !m3g_int(ib, "indexCount", "I", idx_cnt) ||
                        int(idx_arr->size()) != idx_cnt || (idx_cnt % 3) != 0 ||
                        !pick_check_ib_bounds(idx_ref, *idx_arr, idx_arr->size(), nv)) {
                        ++stats.pick_fallbacks; return false;
                    }
                    int cull = 160, wind = 168;
                    const int pm = m3g_ref(app, "polygonMode", "Ljavax/microedition/m3g/PolygonMode;");
                    if (pm) {
                        const std::string* pm_nm = trusted_class_name(pm);
                        if (!pm_nm || *pm_nm != "javax/microedition/m3g/PolygonMode" ||
                            !m3g_int(pm, "culling", "I", cull) || !m3g_int(pm, "winding", "I", wind)) {
                            ++stats.pick_fallbacks; return false;
                        }
                    }
                    sm_plans[sm] = SubmeshPickPlan{app, static_cast<const ArrayStorage&>(*idx_arr).int_data(),
                                                   idx_arr->size(), cull, wind};
                    if (idx_cnt > 0) ++active_submeshes;
                }
                if (active_submeshes == 0) continue;

                const float pscale = bits_f(pos_scale_b);
                float pbias[3];
                if (!pos_bias_a->read_floats(0, pbias, 3)) {
                    for (int k = 0; k < 3; ++k) pbias[k] = bits_f(pos_bias_a->get(size_t(k)).i);
                }

                // O(1) conservative local-space AABB slab test (all preconditions validated above).
                if (std::isfinite(pscale) && std::isfinite(pbias[0]) && std::isfinite(pbias[1]) && std::isfinite(pbias[2]) &&
                    std::isfinite(lr[0]) && std::isfinite(lr[1]) && std::isfinite(lr[2]) &&
                    std::isfinite(lr[4]) && std::isfinite(lr[5]) && std::isfinite(lr[6])) {
                    int16_t rmin[3], rmax[3];
                    pick_get_va_bounds(pos_arr_ref, *pos_arr, ct, nv, rmin, rmax);
                    double tmin = 0.0, tmax = double(best.distance);
                    bool miss = false;
                    for (int k = 0; k < 3; ++k) {
                        float lo = float(rmin[k]) * pscale + pbias[k];
                        float hi = float(rmax[k]) * pscale + pbias[k];
                        if (lo > hi) std::swap(lo, hi);
                        const double pad = std::max(1e-3, double(hi - lo) * 1e-4 + 1e-4);
                        const double b_lo = double(lo) - pad, b_hi = double(hi) + pad;
                        const double ro = double(lr[k]), rd = double(lr[4 + k]);
                        if (rd == 0.0) {
                            if (ro < b_lo || ro > b_hi) { miss = true; break; }
                        } else {
                            double t0 = (b_lo - ro) / rd;
                            double t1 = (b_hi - ro) / rd;
                            if (t0 > t1) std::swap(t0, t1);
                            if (t0 > tmin) tmin = t0;
                            if (t1 < tmax) tmax = t1;
                            if (tmin > tmax) { miss = true; break; }
                        }
                    }
                    if (miss) {
                        ++stats.pick_aabb_culls;
                        continue;
                    }
                }

                // Scale & bias local positions exactly as Group.java:311-318.
                float stack_pos[512 * 3];
                float* lpos = nullptr;
                if (nv <= 512) {
                    lpos = stack_pos;
                } else {
                    heap_pos.resize(size_t(nv) * 3u);
                    lpos = heap_pos.data();
                }
                if (ct == 1) {
                    const int8_t* raw_b = reinterpret_cast<const int8_t*>(static_cast<const ArrayStorage&>(*pos_arr).byte_data());
                    for (int v = 0; v < nv; ++v) {
                        const size_t o = size_t(v) * 3u;
                        lpos[o]     = float(raw_b[o])     * pscale + pbias[0];
                        lpos[o + 1] = float(raw_b[o + 1]) * pscale + pbias[1];
                        lpos[o + 2] = float(raw_b[o + 2]) * pscale + pbias[2];
                    }
                } else {
                    const int16_t* raw_s = static_cast<const ArrayStorage&>(*pos_arr).short_data();
                    for (int v = 0; v < nv; ++v) {
                        const size_t o = size_t(v) * 3u;
                        lpos[o]     = float(raw_s[o])     * pscale + pbias[0];
                        lpos[o + 1] = float(raw_s[o + 1]) * pscale + pbias[1];
                        lpos[o + 2] = float(raw_s[o + 2]) * pscale + pbias[2];
                    }
                }

                const double rox = lr[0], roy = lr[1], roz = lr[2];
                const double rdx = lr[4], rdy = lr[5], rdz = lr[6];

                for (size_t sm = 0; sm < n_sub; ++sm) {
                    const SubmeshPickPlan& sp = sm_plans[sm];
                    if (!sp.app || sp.idx_len == 0) continue;
                    const int32_t* idx = sp.idx;
                    const bool cw_wind = (sp.winding == 169);
                    const int cull = sp.culling;
                    for (size_t t = 0; t < sp.idx_len; t += 3) {
                        const int ia = idx[t], ib_i = idx[t + 1], ic = idx[t + 2];
                        const size_t oa = size_t(ia) * 3u, ob = size_t(ib_i) * 3u, oc = size_t(ic) * 3u;

                        const double e1x = lpos[ob] - lpos[oa], e1y = lpos[ob + 1] - lpos[oa + 1], e1z = lpos[ob + 2] - lpos[oa + 2];
                        const double e2x = lpos[oc] - lpos[oa], e2y = lpos[oc + 1] - lpos[oa + 1], e2z = lpos[oc + 2] - lpos[oa + 2];

                        const double px = rdy * e2z - rdz * e2y;
                        const double py = rdz * e2x - rdx * e2z;
                        const double pz = rdx * e2y - rdy * e2x;

                        const double det = e1x * px + e1y * py + e1z * pz;
                        if (det == 0.0) continue;

                        bool front = det > 0.0;
                        if (cw_wind) front = !front;
                        if ((cull == 160 && !front) || (cull == 161 && front)) continue;

                        const double invDet = 1.0 / det;
                        const double tx = rox - lpos[oa], ty = roy - lpos[oa + 1], tz = roz - lpos[oa + 2];
                        const double u = (tx * px + ty * py + tz * pz) * invDet;
                        if (u < 0.0 || u > 1.0) continue;

                        const double qx = ty * e1z - tz * e1y;
                        const double qy = tz * e1x - tx * e1z;
                        const double qz = tx * e1y - ty * e1x;

                        const double v = (rdx * qx + rdy * qy + rdz * qz) * invDet;
                        if (v < 0.0 || u + v > 1.0) continue;

                        const double distance = (e2x * qx + e2y * qy + e2z * qz) * invDet;
                        if (!(distance >= 0.0 && distance < double(best.distance))) continue;

                        const float wa = float(1.0 - u - v), wb = float(u), wc = float(v);

                        // Validate & compute normal (Group.java:398-424).
                        float norm[3];
                        const int nva = m3g_ref(vb, "normals", "Ljavax/microedition/m3g/VertexArray;");
                        if (nva != 0) {
                            const std::string* nva_nm = trusted_class_name(nva);
                            int nnv = 0, nnc = 0, nct = 0;
                            if (!nva_nm || *nva_nm != "javax/microedition/m3g/VertexArray" ||
                                !m3g_int(nva, "numVertices", "I", nnv) ||
                                !m3g_int(nva, "numComponents", "I", nnc) ||
                                !m3g_int(nva, "componentType", "I", nct) ||
                                nnc != 3 || (nct != 1 && nct != 2) ||
                                ia >= nnv || ib_i >= nnv || ic >= nnv) {
                                ++stats.pick_fallbacks; return false;
                            }
                            ArrayStorage* narr = m3g_array(
                                m3g_ref(nva, nct == 1 ? "vertArrayByteSize" : "vertArrayShortSize", nct == 1 ? "[B" : "[S"),
                                nct == 1 ? "[B" : "[S", size_t(nnv) * 3u);
                            if (!narr) { ++stats.pick_fallbacks; return false; }
                            const int8_t* nb = nct == 1 ? reinterpret_cast<const int8_t*>(static_cast<const ArrayStorage&>(*narr).byte_data()) : nullptr;
                            const int16_t* ns = nct == 2 ? static_cast<const ArrayStorage&>(*narr).short_data() : nullptr;
                            norm[0] = wa * read_va_elem(nb, ns, oa)     + wb * read_va_elem(nb, ns, ob)     + wc * read_va_elem(nb, ns, oc);
                            norm[1] = wa * read_va_elem(nb, ns, oa + 1) + wb * read_va_elem(nb, ns, ob + 1) + wc * read_va_elem(nb, ns, oc + 1);
                            norm[2] = wa * read_va_elem(nb, ns, oa + 2) + wb * read_va_elem(nb, ns, ob + 2) + wc * read_va_elem(nb, ns, oc + 2);
                        } else {
                            const float fe1x = lpos[ob] - lpos[oa], fe1y = lpos[ob + 1] - lpos[oa + 1], fe1z = lpos[ob + 2] - lpos[oa + 2];
                            const float fe2x = lpos[oc] - lpos[oa], fe2y = lpos[oc + 1] - lpos[oa + 1], fe2z = lpos[oc + 2] - lpos[oa + 2];
                            norm[0] = fe1y * fe2z - fe1z * fe2y;
                            norm[1] = fe1z * fe2x - fe1x * fe2z;
                            norm[2] = fe1x * fe2y - fe1y * fe2x;
                        }
                        const float nlen = m3g_submesh242::jsqrt242(norm[0] * norm[0] + norm[1] * norm[1] + norm[2] * norm[2]);
                        if (nlen != 0.0f) { norm[0] /= nlen; norm[1] /= nlen; norm[2] /= nlen; }

                        // Validate & compute texture coordinates (Group.java:426-459).
                        float ts_out[4] = {}, tt_out[4] = {};
                        ArrayStorage* app_texs = m3g_array(m3g_ref(sp.app, "textures", "[Ljavax/microedition/m3g/Texture2D;"),
                                                           "[Ljavax/microedition/m3g/Texture2D;", 4);
                        ArrayStorage* vb_tcs = m3g_array(m3g_ref(vb, "texCoords", "[Ljavax/microedition/m3g/VertexArray;"),
                                                         "[Ljavax/microedition/m3g/VertexArray;", 4);
                        ArrayStorage* vb_tscale = m3g_array(m3g_ref(vb, "texCoordScale", "[F"), "[F", 4);
                        ArrayStorage* vb_tbias = m3g_array(m3g_ref(vb, "texCoordBias", "[[F"), "[[F", 4);
                        if (!app_texs || !vb_tcs || !vb_tscale || !vb_tbias) {
                            ++stats.pick_fallbacks; return false;
                        }
                        for (int unit = 0; unit < 4; ++unit) {
                            const int tex_ref = app_texs->get(size_t(unit)).ref;
                            const int tc_va = vb_tcs->get(size_t(unit)).ref;
                            if (!tex_ref || !tc_va) continue;
                            const std::string* t_nm = trusted_class_name(tex_ref);
                            const std::string* tc_nm = trusted_class_name(tc_va);
                            int tnv = 0, tdim = 0, tct = 0;
                            if (!t_nm || *t_nm != "javax/microedition/m3g/Texture2D" ||
                                !tc_nm || *tc_nm != "javax/microedition/m3g/VertexArray" ||
                                !m3g_int(tc_va, "numVertices", "I", tnv) ||
                                !m3g_int(tc_va, "numComponents", "I", tdim) ||
                                !m3g_int(tc_va, "componentType", "I", tct) ||
                                (tdim != 2 && tdim != 3) || (tct != 1 && tct != 2) ||
                                ia >= tnv || ib_i >= tnv || ic >= tnv) {
                                ++stats.pick_fallbacks; return false;
                            }
                            ArrayStorage* tc_arr = m3g_array(
                                m3g_ref(tc_va, tct == 1 ? "vertArrayByteSize" : "vertArrayShortSize", tct == 1 ? "[B" : "[S"),
                                tct == 1 ? "[B" : "[S", size_t(tnv) * size_t(tdim));
                            if (!tc_arr) { ++stats.pick_fallbacks; return false; }
                            const float tscale = bits_f(vb_tscale->get(size_t(unit)).i);
                            float tbias[3] = {0.0f, 0.0f, 0.0f};
                            const int tb_ref = vb_tbias->get(size_t(unit)).ref;
                            if (tb_ref != 0) {
                                ArrayStorage* tb_a = m3g_array(tb_ref, "[F", size_t(tdim));
                                if (!tb_a) { ++stats.pick_fallbacks; return false; }
                                if (!tb_a->read_floats(0, tbias, size_t(tdim))) {
                                    for (int k = 0; k < tdim; ++k) tbias[k] = bits_f(tb_a->get(size_t(k)).i);
                                }
                            }
                            float tex_m[16];
                            if (!read_composite(tex_ref, tex_m)) { ++stats.pick_fallbacks; return false; }
                            const int8_t* tb_ptr = tct == 1 ? reinterpret_cast<const int8_t*>(static_cast<const ArrayStorage&>(*tc_arr).byte_data()) : nullptr;
                            const int16_t* ts_ptr = tct == 2 ? static_cast<const ArrayStorage&>(*tc_arr).short_data() : nullptr;
                            float coord[4] = {0.0f, 0.0f, 0.0f, 1.0f};
                            for (int k = 0; k < tdim; ++k) {
                                coord[k] = tscale * (wa * read_va_elem(tb_ptr, ts_ptr, size_t(ia) * size_t(tdim) + size_t(k)) +
                                                     wb * read_va_elem(tb_ptr, ts_ptr, size_t(ib_i) * size_t(tdim) + size_t(k)) +
                                                     wc * read_va_elem(tb_ptr, ts_ptr, size_t(ic) * size_t(tdim) + size_t(k))) +
                                           tbias[k];
                            }
                            const float cx0 = tex_m[0] * coord[0] + tex_m[1] * coord[1] + tex_m[2] * coord[2] + tex_m[3] * coord[3];
                            const float cx1 = tex_m[4] * coord[0] + tex_m[5] * coord[1] + tex_m[6] * coord[2] + tex_m[7] * coord[3];
                            const float cx3 = tex_m[12] * coord[0] + tex_m[13] * coord[1] + tex_m[14] * coord[2] + tex_m[15] * coord[3];
                            if (cx3 != 0.0f) {
                                ts_out[unit] = cx0 / cx3;
                                tt_out[unit] = cx1 / cx3;
                            }
                        }

                        best.node = node;
                        best.distance = float(distance);
                        best.submesh = int(sm);
                        best.normal[0] = norm[0]; best.normal[1] = norm[1]; best.normal[2] = norm[2];
                        for (int unit = 0; unit < 4; ++unit) {
                            best.texS[unit] = ts_out[unit];
                            best.texT[unit] = tt_out[unit];
                        }
                    }
                }
            } else {
                // SkinnedMesh or custom subclass -> fall back cleanly to Java.
                ++stats.pick_fallbacks;
                return false;
            }
        }
    }

    if (with_camera) commit_camera_projection(camera, cam_proj_type, cam_proj, cam_was_dirty);
    if (best.node != 0) {
        if (ri != 0) {
            ri_node_f->ref = best.node;
            ri_dist_f->i = f_bits(best.distance);
            ri_sub_f->i = best.submesh;
            if (!ri_ray_a->write_floats(0, ray, 6)) {
                for (size_t i = 0; i < 6; ++i) ri_ray_a->set(i, Value::of_i(f_bits(ray[i])));
            }
            if (!ri_norm_a->write_floats(0, best.normal, 3)) {
                for (size_t i = 0; i < 3; ++i) ri_norm_a->set(i, Value::of_i(f_bits(best.normal[i])));
            }
            const size_t slen = std::min<size_t>(4u, ri_ts_a->size());
            if (slen > 0 && !ri_ts_a->write_floats(0, best.texS, slen)) {
                for (size_t i = 0; i < slen; ++i) ri_ts_a->set(i, Value::of_i(f_bits(best.texS[i])));
            }
            const size_t tlen = std::min<size_t>(4u, ri_tt_a->size());
            if (tlen > 0 && !ri_tt_a->write_floats(0, best.texT, tlen)) {
                for (size_t i = 0; i < tlen; ++i) ri_tt_a->set(i, Value::of_i(f_bits(best.texT[i])));
            }
        }
        out_result = Value::of_i(1);
    } else {
        out_result = Value::of_i(0);
    }
    ++stats.pick_hits;
    return true;
}

// ---------------------------------------------------------------------------
// Intrinsic 42: Object3D.animate(int time) -> int
// Two-phase C++ post-order scene-graph evaluator:
//   Phase 1: Read-only DFS over curReferences validating pinned classes &
//            animation tracks before mutating any field. Static subtrees with
//            zero tracks finish in < 20 us with zero Vector/Java frame calls.
//   Phase 2: Evaluates AnimationController + KeyframeSequence (STEP, LINEAR,
//            SLERP, SPLINE) and applies updateProperty with zero allocations.
// ---------------------------------------------------------------------------
#if defined(__GNUC__)
[[gnu::noinline]]
#endif
static bool intrinsic_animate(int root_ref, int world_time, Value& out_result) {
    if (!animate_enabled || !scene5_enabled || r4::state.active) return false;
    if (root_ref <= 0 || size_t(root_ref) >= VMS_HEAP(g_heap).size()) return false;
    if (!batch5_dependency_ready("javax/microedition/m3g/Object3D", B5Object3D) ||
        !batch5_dependency_ready("javax/microedition/m3g/M3GVector", B5Trusted) ||
        !batch5_dependency_ready("java/util/Vector", B5Vector) ||
        !batch5_dependency_ready("javax/microedition/m3g/M3GMath", B5Trusted)) {
        ++stats.animate_fallbacks; return false;
    }

    const int obj3d_cid = m3g_texture238::class_id("javax/microedition/m3g/Object3D");
    const int mv_cid = m3g_texture238::class_id("javax/microedition/m3g/M3GVector");
    const int vec_cid = m3g_texture238::class_id("java/util/Vector");
    if (obj3d_cid < 0 || mv_cid < 0 || vec_cid < 0) { ++stats.animate_fallbacks; return false; }

    const auto& obj3d_cls = VMS_CL(g_classes)[size_t(obj3d_cid)];
    const auto& vec_cls = VMS_CL(g_classes)[size_t(vec_cid)];
    const int s_refs = obj3d_cls.batch5_slot1, s_anim = obj3d_cls.batch5_slot2;
    const int s_vdata = vec_cls.batch5_slot0, s_vcnt = vec_cls.batch5_slot1;
    const Field* f_mv_el = find_field(mv_cid, "elements", "Ljava/util/Vector;");
    if (s_refs < 0 || s_anim < 0 || s_vdata < 0 || s_vcnt < 0 || !f_mv_el || f_mv_el->is_static) {
        ++stats.animate_fallbacks; return false;
    }
    const int s_mv_el = f_mv_el->slot;

    auto read_m3g_vec = [&](int mv_ref, int& out_arr_ref, int& out_cnt) -> bool {
        const auto& heap = VMS_HEAP(g_heap);
        if (mv_ref <= 0 || size_t(mv_ref) >= heap.size() || heap[size_t(mv_ref)].cls != mv_cid ||
            size_t(s_mv_el) >= heap[size_t(mv_ref)].fields.size()) return false;
        const int v_ref = heap[size_t(mv_ref)].fields[size_t(s_mv_el)].ref;
        if (v_ref <= 0 || size_t(v_ref) >= heap.size() || heap[size_t(v_ref)].cls != vec_cid ||
            !monitor_free_for_current_thread(v_ref)) return false;
        const auto& vo = heap[size_t(v_ref)];
        if (size_t(std::max(s_vdata, s_vcnt)) >= vo.fields.size()) return false;
        const int cnt = vo.fields[size_t(s_vcnt)].i;
        const int a_ref = vo.fields[size_t(s_vdata)].ref;
        if (cnt < 0) return false;
        if (cnt == 0) { out_arr_ref = 0; out_cnt = 0; return true; }
        if (a_ref <= 0 || size_t(a_ref) >= heap.size() || !heap[size_t(a_ref)].is_array ||
            heap[size_t(a_ref)].array_desc != "[Ljava/lang/Object;" ||
            size_t(cnt) > heap[size_t(a_ref)].elems.size()) return false;
        out_arr_ref = a_ref;
        out_cnt = cnt;
        return true;
    };

    auto is_pinned_obj3d = [&](int cid) -> bool {
        if (cid < 0 || size_t(cid) >= VMS_CL(g_classes).size()) return false;
        const auto& c = VMS_CL(g_classes)[size_t(cid)];
        if (c.init_state != 2) return false;
        return c.batch5_class == B5Object3D || c.batch5_class == B5Group || c.batch5_class == B5Trusted;
    };

    struct AnimFrame { int ref; int arr_ref; int cnt; int idx; int tracks_arr; int tracks_cnt; };
    struct AnimNode { int ref; int tracks_arr; int tracks_cnt; };
    static std::vector<AnimFrame> stack;
    static std::vector<AnimNode> animated;
    stack.clear();
    animated.clear();
    if (stack.capacity() < 64) stack.reserve(64);
    if (animated.capacity() < 16) animated.reserve(16);

    auto push_node = [&](int nref) -> bool {
        const auto& heap = VMS_HEAP(g_heap);
        if (nref <= 0 || size_t(nref) >= heap.size()) return false;
        const auto& o = heap[size_t(nref)];
        if (!is_pinned_obj3d(o.cls) || size_t(std::max(s_refs, s_anim)) >= o.fields.size()) return false;
        int r_arr = 0, r_cnt = 0, t_arr = 0, t_cnt = 0;
        if (!read_m3g_vec(o.fields[size_t(s_refs)].ref, r_arr, r_cnt) ||
            !read_m3g_vec(o.fields[size_t(s_anim)].ref, t_arr, t_cnt)) return false;
        stack.push_back({nref, r_arr, r_cnt, 0, t_arr, t_cnt});
        return true;
    };

    if (!push_node(root_ref)) { ++stats.animate_fallbacks; return false; }

    int visits = 0;
    while (!stack.empty()) {
        if (++visits > 65536 || stack.size() > 512) { ++stats.animate_fallbacks; return false; }
        AnimFrame& top = stack.back();
        bool descended = false;
        while (top.idx < top.cnt) {
            const int child = VMS_HEAP(g_heap)[size_t(top.arr_ref)].elems.get(size_t(top.idx++)).ref;
            if (!child) continue;
            if (!push_node(child)) { ++stats.animate_fallbacks; return false; }
            descended = true;
            break;
        }
        if (!descended) {
            if (top.tracks_cnt > 0) animated.push_back({top.ref, top.tracks_arr, top.tracks_cnt});
            stack.pop_back();
        }
    }

    // Fast exit when the entire subtree has zero animation tracks!
    if (animated.empty()) {
        out_result = Value::of_i(INT32_MAX);
        ++stats.animate_hits;
        return true;
    }

    const int trk_cid = m3g_texture238::class_id("javax/microedition/m3g/AnimationTrack");
    const int ctl_cid = m3g_texture238::class_id("javax/microedition/m3g/AnimationController");
    const int seq_cid = m3g_texture238::class_id("javax/microedition/m3g/KeyframeSequence");
    if (trk_cid < 0 || seq_cid < 0 ||
        !batch5_dependency_ready("javax/microedition/m3g/AnimationTrack", B5Trusted) ||
        !batch5_dependency_ready("javax/microedition/m3g/KeyframeSequence", B5Trusted) ||
        (ctl_cid >= 0 && VMS_CL(g_classes)[size_t(ctl_cid)].batch5_class != B5Trusted)) {
        ++stats.animate_fallbacks; return false;
    }

    // Pre-validate every track, sequence, controller, sample buffer, and target property BEFORE mutating!
    for (const AnimNode& an : animated) {
        const auto& t_elems = VMS_HEAP(g_heap)[size_t(an.tracks_arr)].elems;
        const std::string& onm = VMS_CL(g_classes)[size_t(VMS_HEAP(g_heap)[size_t(an.ref)].cls)].name;
        for (int ti = 0; ti < an.tracks_cnt; ++ti) {
            const int trk = t_elems.get(size_t(ti)).ref;
            if (trk <= 0 || size_t(trk) >= VMS_HEAP(g_heap).size() ||
                VMS_HEAP(g_heap)[size_t(trk)].cls != trk_cid) {
                ++stats.animate_fallbacks; return false;
            }
            const int seq = m3g_ref(trk, "sequence", "Ljavax/microedition/m3g/KeyframeSequence;");
            const int ctl = m3g_ref(trk, "controller", "Ljavax/microedition/m3g/AnimationController;");
            int prop = 0;
            if (!seq || VMS_HEAP(g_heap)[size_t(seq)].cls != seq_cid ||
                !m3g_int(trk, "property", "I", prop)) {
                ++stats.animate_fallbacks; return false;
            }
            if (prop == 259 && onm != "javax/microedition/m3g/Sprite3D" && onm != "javax/microedition/m3g/Background") {
                ++stats.animate_fallbacks; return false;
            }
            if (ctl != 0 && (ctl_cid < 0 || VMS_HEAP(g_heap)[size_t(ctl)].cls != ctl_cid)) {
                ++stats.animate_fallbacks; return false;
            }
            int comp = 0, kfs = 0, itype = 0, rf = 0, rl = 0;
            if (!m3g_int(seq, "componentCount", "I", comp) || comp < 1 || comp > 32 ||
                !m3g_int(seq, "keyframes", "I", kfs) || kfs < 1 ||
                !m3g_int(seq, "intType", "I", itype) || itype == 179 /* SQUAD stays Java */ ||
                !m3g_int(seq, "rangeFirst", "I", rf) || !m3g_int(seq, "rangeLast", "I", rl) ||
                rf < 0 || rl < rf || rl >= kfs) {
                ++stats.animate_fallbacks; return false;
            }
            // If track.sample hasn't been allocated yet (first active frame), let Java allocate once!
            if (ctl != 0) {
                int act = 0, deact = 0, wbits = 0;
                if (!m3g_int(ctl, "activationTime", "I", act) ||
                    !m3g_int(ctl, "deactivationTime", "I", deact) ||
                    !m3g_int(ctl, "weight", "F", wbits)) {
                    ++stats.animate_fallbacks; return false;
                }
                const bool active = (act == deact) || (world_time >= act && world_time < deact);
                if (active && bits_f(wbits) > 0.0f) {
                    const int s_ref = m3g_ref(trk, "sample", "[F");
                    if (s_ref == 0) {
                        if (r4::state.active) { ++stats.animate_fallbacks; return false; }
                    } else if (!m3g_array(s_ref, "[F", size_t(comp))) {
                        ++stats.animate_fallbacks; return false;
                    }
                }
            }
            ArrayStorage* kf_2d = m3g_array(m3g_ref(seq, "keyFrames", "[[F"), "[[F", size_t(kfs));
            ArrayStorage* kf_t = m3g_array(m3g_ref(seq, "keyFrameTimes", "[I"), "[I", size_t(kfs));
            if (!kf_2d || !kf_t || !kf_t->int_data()) { ++stats.animate_fallbacks; return false; }
            for (int k = rf; k <= rl; ++k) {
                if (!m3g_array(kf_2d->get(size_t(k)).ref, "[F", size_t(comp))) {
                    ++stats.animate_fallbacks; return false;
                }
            }
            if (itype == 178 /* SPLINE */) {
                ArrayStorage* in_t = m3g_array(m3g_ref(seq, "inTangents", "[[F"), "[[F", size_t(kfs));
                ArrayStorage* out_t = m3g_array(m3g_ref(seq, "outTangents", "[[F"), "[[F", size_t(kfs));
                if (!in_t || !out_t) { ++stats.animate_fallbacks; return false; }
                for (int k = rf; k <= rl; ++k) {
                    if (!m3g_array(in_t->get(size_t(k)).ref, "[F", size_t(comp)) ||
                        !m3g_array(out_t->get(size_t(k)).ref, "[F", size_t(comp))) {
                        ++stats.animate_fallbacks; return false;
                    }
                }
            }
            // SkinnedMesh inherits Mesh/Node/Transformable updateProperty unchanged and
            // registers its skeleton in curReferences (SkinnedMesh.java:54,63).
            // Pre-validate Node ancestor walk if Transformable orientation/translation/scale may fire
            if ((prop == 268 || prop == 270 || prop == 275) && onm != "javax/microedition/m3g/Texture2D") {
                if (!batch5_dependency_ready("javax/microedition/m3g/Transform", B5Transform) ||
                    !batch5_dependency_ready("javax/microedition/m3g/Transformable", B5Trusted) ||
                    !batch5_dependency_ready("javax/microedition/m3g/Node", B5Trusted)) {
                    ++stats.animate_fallbacks; return false;
                }
                int cur = m3g_ref(an.ref, "parent", "Ljavax/microedition/m3g/Node;");
                int depth = 0;
                while (cur != 0) {
                    if (++depth > 256 || !is_pinned_obj3d(VMS_HEAP(g_heap)[size_t(cur)].cls) ||
                        !m3g_array(m3g_ref(cur, "dirtyBits", "[Z"), "[Z", 2)) {
                        ++stats.animate_fallbacks; return false;
                    }
                    cur = m3g_ref(cur, "parent", "Ljavax/microedition/m3g/Node;");
                }
            }
        }
    }

    auto m3g_acos = [](float a) -> float {
        const float a2 = m3g_mesh242::mul(a, a);
        const float a3 = m3g_mesh242::mul(a2, a);
        const float a4 = m3g_mesh242::mul(a2, a2);
        const float num = m3g_mesh242::add(m3g_mesh242::mul(-0.939115566f, a), m3g_mesh242::mul(0.921784152f, a3));
        const float den = m3g_mesh242::add(m3g_mesh242::add(1.0f, m3g_mesh242::mul(-1.284590624f, a2)), m3g_mesh242::mul(0.295624144f, a4));
        return m3g_mesh242::add(float(1.5707963267948966), num / den);
    };

    auto slerp_quat = [&](float out[4], float s, const float q0[4], const float q1[4]) {
        float cosT = m3g_mesh242::add(
            m3g_mesh242::add(m3g_mesh242::mul(q0[0], q1[0]), m3g_mesh242::mul(q0[1], q1[1])),
            m3g_mesh242::add(m3g_mesh242::mul(q0[2], q1[2]), m3g_mesh242::mul(q0[3], q1[3])));
        float q1x = q1[0], q1y = q1[1], q1z = q1[2], q1w = q1[3];
        if (cosT < 0.0f) { cosT = -cosT; q1x = -q1x; q1y = -q1y; q1z = -q1z; q1w = -q1w; }
        const float oneMinusS = m3g_mesh242::sub(1.0f, s);
        float s0, s1;
        if (cosT < (1.0f - 0.0001f)) {
            const float theta = m3g_acos(cosT);
            const float invSin = m3g_row240::fast_recip242(float(std::sin(double(theta))));
            s0 = m3g_mesh242::mul(float(std::sin(double(m3g_mesh242::mul(oneMinusS, theta)))), invSin);
            s1 = m3g_mesh242::mul(float(std::sin(double(m3g_mesh242::mul(s, theta)))), invSin);
        } else {
            s0 = oneMinusS;
            s1 = s;
        }
        out[0] = m3g_mesh242::add(m3g_mesh242::mul(s0, q0[0]), m3g_mesh242::mul(s1, q1x));
        out[1] = m3g_mesh242::add(m3g_mesh242::mul(s0, q0[1]), m3g_mesh242::mul(s1, q1y));
        out[2] = m3g_mesh242::add(m3g_mesh242::mul(s0, q0[2]), m3g_mesh242::mul(s1, q1z));
        out[3] = m3g_mesh242::add(m3g_mesh242::mul(s0, q0[3]), m3g_mesh242::mul(s1, q1w));
    };

    auto eval_sample = [&](int seq, float stime, float out[32], int comp) -> int {
        int dur = 0, rep = 0, itype = 0, rf = 0, rl = 0, next_kf = 0;
        (void)m3g_int(seq, "duration", "I", dur);
        (void)m3g_int(seq, "repeat", "I", rep);
        (void)m3g_int(seq, "intType", "I", itype);
        (void)m3g_int(seq, "rangeFirst", "I", rf);
        (void)m3g_int(seq, "rangeLast", "I", rl);
        (void)m3g_int(seq, "nextKeyframe", "I", next_kf);
        ArrayStorage* kf_2d = m3g_array(m3g_ref(seq, "keyFrames", "[[F"), "[[F", 0);
        ArrayStorage* kf_t = m3g_array(m3g_ref(seq, "keyFrameTimes", "[I"), "[I", 0);
        const int32_t* times = static_cast<const ArrayStorage&>(*kf_t).int_data();

        auto read_kf = [&](ArrayStorage* arr2d, int idx, float dst[32]) {
            ArrayStorage* row = m3g_array(arr2d->get(size_t(idx)).ref, "[F", size_t(comp));
            if (!row->read_floats(0, dst, size_t(comp))) {
                for (int i = 0; i < comp; ++i) dst[i] = bits_f(row->get(size_t(i)).i);
            }
        };

        if (rep == 193 /* LOOP */ && dur > 0) {
            stime = std::fmod(stime, float(dur));
            if (stime < 0.0f) stime += float(dur);
        }
        if (stime < float(times[rf])) {
            read_kf(kf_2d, rf, out);
            return m3g_row240::java_f2i((float(times[rf]) - stime) + 0.5f);
        }
        if (stime >= float(times[rl])) {
            read_kf(kf_2d, rl, out);
            return INT32_MAX;
        }
        int start = next_kf;
        if (start < rf || start >= rl || float(times[start]) > stime) start = rf;
        while (start < rl && float(times[start + 1]) <= stime) ++start;
        if (Value* nkf = m3g_field(seq, "nextKeyframe", "I")) nkf->i = start;
        const int end = start + 1;
        const int dt = times[end] - times[start];
        if (dt == 0 || stime == float(times[start]) || itype == 180 /* STEP */) {
            read_kf(kf_2d, start, out);
            return (itype == 180) ? m3g_row240::java_f2i((float(times[end]) - stime) + 0.5f) : 1;
        }
        const float s = (stime - float(times[start])) / float(dt);
        float p0[32], p1[32];
        read_kf(kf_2d, start, p0);
        read_kf(kf_2d, end, p1);
        if (itype == 176 /* LINEAR */) {
            const float sc = 1.0f - s;
            for (int i = 0; i < comp; ++i) out[i] = sc * p0[i] + s * p1[i];
        } else if (itype == 177 /* SLERP */) {
            slerp_quat(out, s, p0, p1);
        } else if (itype == 178 /* SPLINE */) {
            const float s2 = s * s, s3 = s2 * s;
            const float h00 = 2.0f * s3 - 3.0f * s2 + 1.0f;
            const float h10 = s3 - 2.0f * s2 + s;
            const float h01 = -2.0f * s3 + 3.0f * s2;
            const float h11 = s3 - s2;
            ArrayStorage* out_ta = m3g_array(m3g_ref(seq, "outTangents", "[[F"), "[[F", 0);
            ArrayStorage* in_ta = m3g_array(m3g_ref(seq, "inTangents", "[[F"), "[[F", 0);
            float t0[32], t1[32];
            read_kf(out_ta, start, t0);
            read_kf(in_ta, end, t1);
            for (int i = 0; i < comp; ++i) {
                out[i] = h00 * p0[i] + h10 * t0[i] + h01 * p1[i] + h11 * t1[i];
            }
        }
        return 1;
    };

    auto clamp255_i = [](int v) -> int { return v < 0 ? 0 : (v > 255 ? 255 : v); };
    auto parse_rgb = [&](const float v[32]) -> int {
        const int r = clamp255_i(m3g_row240::java_f2i(v[0] <= 1.0f ? v[0] * 255.0f : v[0]));
        const int g = clamp255_i(m3g_row240::java_f2i(v[1] <= 1.0f ? v[1] * 255.0f : v[1]));
        const int b = clamp255_i(m3g_row240::java_f2i(v[2] <= 1.0f ? v[2] * 255.0f : v[2]));
        return (r << 16) | (g << 8) | b;
    };

    auto invalidate_tf = [&](int target_ref, const std::string& nm) {
        if (nm == "javax/microedition/m3g/Texture2D") return;
        int hr = 0, hb = 0;
        (void)m3g_int(target_ref, "hasRenderables", "Z", hr);
        (void)m3g_int(target_ref, "hasBones", "Z", hb);
        if (!hr && !hb) return;
        int cur = m3g_ref(target_ref, "parent", "Ljavax/microedition/m3g/Node;");
        while (cur != 0) {
            ArrayStorage* db = m3g_array(m3g_ref(cur, "dirtyBits", "[Z"), "[Z", 2);
            if (!db || (db->get(0).i == 0 && db->get(1).i == 0)) break;
            db->set(0, Value::of_i(0));
            db->set(1, Value::of_i(0));
            cur = m3g_ref(cur, "parent", "Ljavax/microedition/m3g/Node;");
        }
    };

    auto apply_property = [&](int obj_ref, int prop, const float val[32], int comp) {
        const std::string& nm = VMS_CL(g_classes)[size_t(VMS_HEAP(g_heap)[size_t(obj_ref)].cls)].name;
        if (prop == 275 /* TRANSLATION */ || prop == 270 /* SCALE */ || prop == 268 /* ORIENTATION */) {
            const int tf_cid = m3g_texture238::class_id("javax/microedition/m3g/Transformable");
            const auto& tfc = VMS_CL(g_classes)[size_t(tf_cid)];
            const auto& o = VMS_HEAP(g_heap)[size_t(obj_ref)];
            if (prop == 275) {
                const int tr = o.fields[size_t(tfc.batch5_slot0)].ref;
                float m[16]; mat_identity(m);
                m[3] = val[0]; m[7] = val[1]; m[11] = val[2];
                write_transform(tr, m);
            } else if (prop == 270) {
                const int sc = o.fields[size_t(tfc.batch5_slot1)].ref;
                float m[16]; mat_identity(m);
                const float sx = val[0], sy = (comp == 1 ? val[0] : val[1]), sz = (comp == 1 ? val[0] : val[2]);
                m[0] = sx; m[5] = sy; m[10] = sz;
                write_transform(sc, m);
            } else {
                const int ro = o.fields[size_t(tfc.batch5_slot2)].ref;
                float m[16]; mat_identity(m);
                if (!(val[0] == 0.0f && val[1] == 0.0f && val[2] == 0.0f && val[3] == 0.0f)) {
                    const float qlen = m3g_submesh242::jsqrt242(
                        val[0] * val[0] + val[1] * val[1] + val[2] * val[2] + val[3] * val[3]);
                    const float invL = m3g_row240::fast_recip242(qlen);
                    const float x = val[0] * invL, y = val[1] * invL, z = val[2] * invL, w = val[3] * invL;
                    m[0] = 1.0f - 2.0f * y * y - 2.0f * z * z;
                    m[1] = 2.0f * x * y - 2.0f * z * w;
                    m[2] = 2.0f * x * z + 2.0f * y * w;
                    m[4] = 2.0f * x * y + 2.0f * z * w;
                    m[5] = 1.0f - 2.0f * x * x - 2.0f * z * z;
                    m[6] = 2.0f * y * z - 2.0f * x * w;
                    m[8] = 2.0f * x * z - 2.0f * y * w;
                    m[9] = 2.0f * y * z + 2.0f * x * w;
                    m[10] = 1.0f - 2.0f * x * x - 2.0f * y * y;
                }
                if (ArrayStorage* mp = m3g_array(m3g_ref(ro, "manipulationMatrix", "[F"), "[F", 16))
                    (void)mp->write_floats(0, m, 16);
                if (ArrayStorage* sc = m3g_array(m3g_ref(ro, "scratch", "[F"), "[F", 16))
                    (void)sc->write_floats(0, m, 16);
                write_transform(ro, m);
            }
            invalidate_tf(obj_ref, nm);
            return;
        }
        if (nm == "javax/microedition/m3g/MorphingMesh" && prop == 266 /* MORPH_WEIGHTS */) {
            ArrayStorage* t_arr = m3g_array(m3g_ref(obj_ref, "targets", "[Ljavax/microedition/m3g/VertexBuffer;"),
                                            "[Ljavax/microedition/m3g/VertexBuffer;", 0);
            ArrayStorage* w_arr = m3g_array(m3g_ref(obj_ref, "weights", "[F"), "[F", 0);
            ArrayStorage* db = m3g_array(m3g_ref(obj_ref, "dirtyBits", "[Z"), "[Z", 2);
            if (t_arr && w_arr && db) {
                const int tlen = int(std::min(t_arr->size(), w_arr->size()));
                const int c_cnt = std::min(tlen, comp);
                for (int i = 0; i < c_cnt; ++i) w_arr->set(size_t(i), Value::of_i(f_bits(val[i])));
                for (int i = c_cnt; i < tlen; ++i) w_arr->set(size_t(i), Value::of_i(f_bits(0.0f)));
                db->set(1, Value::of_i(1));
            }
            return;
        }
        if (nm == "javax/microedition/m3g/Camera" && (prop == 263 || prop == 264 || prop == 267)) {
            int pmode = 0; (void)m3g_int(obj_ref, "projMode", "I", pmode);
            if (ArrayStorage* pa = m3g_array(m3g_ref(obj_ref, "params", "[F"), "[F", 4)) {
                if (prop == 263 /* FAR_DISTANCE */) {
                    const float fv = (pmode == 50) ? std::max(0.0001f, val[0]) : val[0];
                    pa->set(3, Value::of_i(f_bits(fv)));
                } else if (prop == 264 /* FIELD_OF_VIEW */) {
                    const float fv = (pmode == 50) ? std::max(0.0001f, std::min(179.999f, val[0])) : std::max(0.0001f, val[0]);
                    pa->set(0, Value::of_i(f_bits(fv)));
                } else {
                    const float fv = (pmode == 50) ? std::max(0.0001f, val[0]) : val[0];
                    pa->set(2, Value::of_i(f_bits(fv)));
                }
            }
            if (pmode != 48) {
                if (Value* dm = m3g_field(obj_ref, "dirtyMatrix", "Z")) dm->i = 1;
            }
            return;
        }
        if (nm == "javax/microedition/m3g/Light" && (prop == 258 || prop == 265 || prop == 273 || prop == 274)) {
            if (prop == 258) { if (Value* f = m3g_field(obj_ref, "color", "I")) f->i = parse_rgb(val); }
            else if (prop == 265) { if (Value* f = m3g_field(obj_ref, "intensity", "F")) f->i = f_bits(val[0]); }
            else if (prop == 273) { if (Value* f = m3g_field(obj_ref, "angle", "F")) f->i = f_bits(std::max(0.0f, std::min(90.0f, val[0]))); }
            else { if (Value* f = m3g_field(obj_ref, "exponent", "F")) f->i = f_bits(std::max(0.0f, std::min(128.0f, val[0]))); }
            return;
        }
        if (nm == "javax/microedition/m3g/Material") {
            if (prop == 256) {
                const int a = clamp255_i(m3g_row240::java_f2i(val[0] <= 1.0f ? val[0] * 255.0f : val[0]));
                if (Value* f = m3g_field(obj_ref, "diffuseColor", "I")) f->i = (a << 24) | (f->i & 0x00FFFFFF);
            } else if (prop == 257) { if (Value* f = m3g_field(obj_ref, "ambientColor", "I")) f->i = parse_rgb(val); }
            else if (prop == 261) { if (Value* f = m3g_field(obj_ref, "diffuseColor", "I")) f->i = (f->i & int(0xFF000000u)) | parse_rgb(val); }
            else if (prop == 262) { if (Value* f = m3g_field(obj_ref, "emissiveColor", "I")) f->i = parse_rgb(val); }
            else if (prop == 272) { if (Value* f = m3g_field(obj_ref, "specularColor", "I")) f->i = parse_rgb(val); }
            else if (prop == 271) { if (Value* f = m3g_field(obj_ref, "shininess", "F")) f->i = f_bits(std::max(0.0f, std::min(128.0f, val[0]))); }
            return;
        }
        if (nm == "javax/microedition/m3g/Sprite3D" && prop == 259) {
            if (Value* f = m3g_field(obj_ref, "cropx", "I")) f->i = m3g_row240::java_f2i(val[0]);
            if (Value* f = m3g_field(obj_ref, "cropy", "I")) f->i = m3g_row240::java_f2i(val[1]);
            if (comp > 2) {
                const float cw = std::max(-2048.0f, std::min(2048.0f, val[2]));
                const float ch = (comp > 3) ? std::max(-2048.0f, std::min(2048.0f, val[3])) : 0.0f;
                if (Value* f = m3g_field(obj_ref, "cropw", "I")) f->i = m3g_row240::java_f2i(cw);
                if (Value* f = m3g_field(obj_ref, "croph", "I")) f->i = m3g_row240::java_f2i(ch);
            }
            return;
        }
        if (nm == "javax/microedition/m3g/Background") {
            if (prop == 256) {
                const int a = clamp255_i(m3g_row240::java_f2i(val[0] * 255.0f + 0.5f));
                if (Value* f = m3g_field(obj_ref, "color", "I")) f->i = (f->i & 0x00FFFFFF) | (a << 24);
            } else if (prop == 258) {
                const int r = clamp255_i(m3g_row240::java_f2i(val[0] * 255.0f + 0.5f));
                const int g = clamp255_i(m3g_row240::java_f2i(val[1] * 255.0f + 0.5f));
                const int b = clamp255_i(m3g_row240::java_f2i(val[2] * 255.0f + 0.5f));
                if (Value* f = m3g_field(obj_ref, "color", "I")) f->i = (f->i & int(0xFF000000u)) | (r << 16) | (g << 8) | b;
            } else if (prop == 259) {
                if (Value* f = m3g_field(obj_ref, "cropx", "I")) f->i = m3g_row240::java_f2i(val[0]);
                if (Value* f = m3g_field(obj_ref, "cropy", "I")) f->i = m3g_row240::java_f2i(val[1]);
                if (comp > 2) { if (Value* f = m3g_field(obj_ref, "cropw", "I")) f->i = m3g_row240::java_f2i(val[2]); }
                if (comp > 3) { if (Value* f = m3g_field(obj_ref, "croph", "I")) f->i = m3g_row240::java_f2i(val[3]); }
            }
            return;
        }
        if (nm == "javax/microedition/m3g/VertexBuffer") {
            if (prop == 256) {
                const int a = clamp255_i(m3g_row240::java_f2i(val[0] * 255.0f + 0.5f));
                if (Value* f = m3g_field(obj_ref, "defaultColor", "I")) f->i = (f->i & 0x00FFFFFF) | (a << 24);
            } else if (prop == 258) {
                const int r = clamp255_i(m3g_row240::java_f2i(val[0] * 255.0f + 0.5f));
                const int g = clamp255_i(m3g_row240::java_f2i(val[1] * 255.0f + 0.5f));
                const int b = clamp255_i(m3g_row240::java_f2i(val[2] * 255.0f + 0.5f));
                if (Value* f = m3g_field(obj_ref, "defaultColor", "I")) f->i = (f->i & int(0xFF000000u)) | (r << 16) | (g << 8) | b;
            }
            return;
        }
        if (nm == "javax/microedition/m3g/CompositingMode" && prop == 256) {
            if (Value* f = m3g_field(obj_ref, "alphaThreshold", "F")) f->i = f_bits(std::max(0.0f, std::min(1.0f, val[0])));
            return;
        }
        if (nm == "javax/microedition/m3g/Fog") {
            if (prop == 258) { if (Value* f = m3g_field(obj_ref, "color", "I")) f->i = parse_rgb(val); }
            else if (prop == 260) { if (Value* f = m3g_field(obj_ref, "density", "F")) f->i = f_bits(std::max(0.0f, val[0])); }
            else if (prop == 263) { if (Value* f = m3g_field(obj_ref, "far", "F")) f->i = f_bits(val[0]); }
            else if (prop == 267) { if (Value* f = m3g_field(obj_ref, "near", "F")) f->i = f_bits(val[0]); }
            return;
        }
        if (nm == "javax/microedition/m3g/Texture2D" && prop == 258) {
            const int r = clamp255_i(m3g_row240::java_f2i(val[0] * 255.0f));
            const int g = clamp255_i(m3g_row240::java_f2i(val[1] * 255.0f));
            const int b = clamp255_i(m3g_row240::java_f2i(val[2] * 255.0f));
            if (Value* f = m3g_field(obj_ref, "blendColor", "I")) f->i = (r << 16) | (g << 8) | b;
            return;
        }
        // Node fallback properties (ALPHA=256, PICKABILITY=269, VISIBILITY=276)
        if (prop == 256) {
            if (Value* f = m3g_field(obj_ref, "alphaFactor", "F")) f->i = f_bits(std::max(0.0f, std::min(1.0f, val[0])));
        } else if (prop == 269) {
            if (Value* f = m3g_field(obj_ref, "picking", "Z")) f->i = (val[0] >= 0.5f) ? 1 : 0;
        } else if (prop == 276) {
            if (Value* f = m3g_field(obj_ref, "rendering", "Z")) f->i = (val[0] >= 0.5f) ? 1 : 0;
            if (ArrayStorage* db = m3g_array(m3g_ref(obj_ref, "dirtyBits", "[Z"), "[Z", 2)) db->set(0, Value::of_i(1));
        }
    };

    int validity = INT32_MAX;
    uint64_t eval_tracks = 0;
    for (const AnimNode& an : animated) {
        const auto& t_elems = VMS_HEAP(g_heap)[size_t(an.tracks_arr)].elems;
        int trackIndex = 0;
        while (trackIndex < an.tracks_cnt) {
            int trk = t_elems.get(size_t(trackIndex)).ref;
            int seq = m3g_ref(trk, "sequence", "Ljavax/microedition/m3g/KeyframeSequence;");
            int comp = 0, prop = 0;
            (void)m3g_int(seq, "componentCount", "I", comp);
            (void)m3g_int(trk, "property", "I", prop);
            float sumWeights = 0.0f;
            float sumValues[32] = {};

            while (true) {
                ++eval_tracks;
                const int ctl = m3g_ref(trk, "controller", "Ljavax/microedition/m3g/AnimationController;");
                float weight = 0.0f;
                int trackValidity = INT32_MAX;
                float sampleBuf[32] = {};
                if (ctl == 0) {
                    weight = 0.0f;
                    trackValidity = INT32_MAX;
                } else {
                    int act = 0, deact = 0, rwt = 0, sp_bits = 0, rst_bits = 0, w_bits = 0;
                    (void)m3g_int(ctl, "activationTime", "I", act);
                    (void)m3g_int(ctl, "deactivationTime", "I", deact);
                    (void)m3g_int(ctl, "refWorldTime", "I", rwt);
                    (void)m3g_int(ctl, "speed", "F", sp_bits);
                    (void)m3g_int(ctl, "refSequenceTime", "F", rst_bits);
                    (void)m3g_int(ctl, "weight", "F", w_bits);
                    const bool active = (act == deact) || (world_time >= act && world_time < deact);
                    if (!active) {
                        weight = 0.0f;
                        const int to_act = (world_time < act) ? int32_t(uint32_t(act) - uint32_t(world_time))
                                         : (world_time <= deact ? 0 : INT32_MAX);
                        trackValidity = std::max(1, to_act);
                    } else {
                        weight = bits_f(w_bits);
                        if (weight <= 0.0f) {
                            trackValidity = INT32_MAX;
                        } else {
                            const float speed = bits_f(sp_bits);
                            const float sampleTime = bits_f(rst_bits) + speed * float(int32_t(uint32_t(world_time) - uint32_t(rwt)));
                            const int seqVal = eval_sample(seq, sampleTime, sampleBuf, comp);
                            int s_ref = m3g_ref(trk, "sample", "[F");
                            if (s_ref == 0) {
                                s_ref = alloc_array("[F", size_t(comp));
                                if (Value* sf = m3g_field(trk, "sample", "[F")) sf->ref = s_ref;
                            }
                            if (ArrayStorage* sa = m3g_array(s_ref, "[F", size_t(comp))) {
                                if (!sa->write_floats(0, sampleBuf, size_t(comp))) {
                                    for (int c = 0; c < comp; ++c) sa->set(size_t(c), Value::of_i(f_bits(sampleBuf[c])));
                                }
                            }
                            const int worldVal = (speed == 0.0f) ? INT32_MAX
                                : m3g_row240::java_f2i((float(seqVal) / std::fabs(speed)) + 0.5f);
                            const int to_deact = (world_time < deact) ? int32_t(uint32_t(deact) - uint32_t(world_time)) : INT32_MAX;
                            trackValidity = std::max(1, std::min(worldVal, to_deact));
                        }
                    }
                }
                if (trackValidity > 0 && weight > 0.0f) {
                    sumWeights += weight;
                    for (int c = 0; c < comp; ++c) sumValues[c] += sampleBuf[c] * weight;
                }
                if (trackValidity < validity) validity = trackValidity;

                if (++trackIndex == an.tracks_cnt) break;
                trk = t_elems.get(size_t(trackIndex)).ref;
                int nextProp = 0;
                (void)m3g_int(trk, "property", "I", nextProp);
                if (nextProp != prop) break;
                seq = m3g_ref(trk, "sequence", "Ljavax/microedition/m3g/KeyframeSequence;");
            }

            if (sumWeights > 0.0f) {
                const float invW = 1.0f / sumWeights;
                for (int c = 0; c < comp; ++c) sumValues[c] *= invW;
                apply_property(an.ref, prop, sumValues, comp);
            }
        }
    }

    out_result = Value::of_i(validity);
    ++stats.animate_hits;
    stats.animate_tracks += eval_tracks;
    return true;
}

// Intrinsics 61..62: Graphics3D.setCamera(Camera, Transform) & resetLights()
static bool intrinsic_set_camera(int self, int cam_ref, int tr_ref) {
    if (!scene5_enabled || r4::state.active) return false;
    if (!m3g_texture238::exact_class(self, "javax/microedition/m3g/Graphics3D") ||
        !batch5_dependency_ready("javax/microedition/m3g/Transform", B5Transform)) return false;
    const int ct_ref = m3g_ref(self, "currCamTrans", "Ljavax/microedition/m3g/Transform;");
    const int ci_ref = m3g_ref(self, "currCamTransInv", "Ljavax/microedition/m3g/Transform;");
    Value* cam_f = m3g_field(self, "currCam", "Ljavax/microedition/m3g/Camera;");
    if (!ct_ref || !ci_ref || !cam_f ||
        !m3g_texture238::exact_class(ct_ref, "javax/microedition/m3g/Transform") ||
        !m3g_texture238::exact_class(ci_ref, "javax/microedition/m3g/Transform")) return false;
    float m[16], inv[16];
    if (tr_ref == 0) {
        mat_identity(m);
        mat_identity(inv);
    } else {
        if (!m3g_texture238::exact_class(tr_ref, "javax/microedition/m3g/Transform") ||
            !read_transform(tr_ref, m)) return false;
        const float s0 = m[0] * m[5] - m[4] * m[1];
        const float s1 = m[0] * m[6] - m[4] * m[2];
        const float s2 = m[0] * m[7] - m[4] * m[3];
        const float s3 = m[1] * m[6] - m[5] * m[2];
        const float s4 = m[1] * m[7] - m[5] * m[3];
        const float s5 = m[2] * m[7] - m[6] * m[3];
        const float c0 = m[8] * m[13] - m[12] * m[9];
        const float c1 = m[8] * m[14] - m[12] * m[10];
        const float c2 = m[8] * m[15] - m[12] * m[11];
        const float c3 = m[9] * m[14] - m[13] * m[10];
        const float c4 = m[9] * m[15] - m[13] * m[11];
        const float c5 = m[10] * m[15] - m[14] * m[11];
        const float detDiv = s0 * c5 - s1 * c4 + s2 * c3 + s3 * c2 - s4 * c1 + s5 * c0;
        if (detDiv == 0.0f || !std::isfinite(detDiv)) return false;
        const float det = 1.0f / detDiv;
        if (det == 0.0f || !std::isfinite(det)) return false;
        inv[0]  = ( m[5]  * c5 - m[6]  * c4 + m[7]  * c3) * det;
        inv[1]  = (-m[1]  * c5 + m[2]  * c4 - m[3]  * c3) * det;
        inv[2]  = ( m[13] * s5 - m[14] * s4 + m[15] * s3) * det;
        inv[3]  = (-m[9]  * s5 + m[10] * s4 - m[11] * s3) * det;
        inv[4]  = (-m[4]  * c5 + m[6]  * c2 - m[7]  * c1) * det;
        inv[5]  = ( m[0]  * c5 - m[2]  * c2 + m[3]  * c1) * det;
        inv[6]  = (-m[12] * s5 + m[14] * s2 - m[15] * s1) * det;
        inv[7]  = ( m[8]  * s5 - m[10] * s2 + m[11] * s1) * det;
        inv[8]  = ( m[4]  * c4 - m[5]  * c2 + m[7]  * c0) * det;
        inv[9]  = (-m[0]  * c4 + m[1]  * c2 - m[3]  * c0) * det;
        inv[10] = ( m[12] * s4 - m[13] * s2 + m[15] * s0) * det;
        inv[11] = (-m[8]  * s4 + m[9]  * s2 - m[11] * s0) * det;
        inv[12] = (-m[4]  * c3 + m[5]  * c1 - m[6]  * c0) * det;
        inv[13] = ( m[0]  * c3 - m[1]  * c1 + m[2]  * c0) * det;
        inv[14] = (-m[12] * s3 + m[13] * s1 - m[14] * s0) * det;
        inv[15] = ( m[8]  * s3 - m[9]  * s1 + m[10] * s0) * det;
    }
    cam_f->ref = cam_ref;
    write_transform(ct_ref, m);
    write_transform(ci_ref, inv);
    if (ArrayStorage* sc = m3g_array(m3g_ref(ci_ref, "scratch", "[F"), "[F", 16))
        (void)sc->write_floats(0, inv, 16);
    ++stats.transform_hits;
    return true;
}

static bool intrinsic_reset_lights(int self) {
    if (!scene5_enabled || r4::state.active) return false;
    if (!m3g_texture238::exact_class(self, "javax/microedition/m3g/Graphics3D") ||
        !batch5_dependency_ready("javax/microedition/m3g/M3GVector", B5Trusted) ||
        !batch5_dependency_ready("java/util/Vector", B5Vector)) return false;
    const int mv_cid = m3g_texture238::class_id("javax/microedition/m3g/M3GVector");
    const int vec_cid = m3g_texture238::class_id("java/util/Vector");
    if (mv_cid < 0 || vec_cid < 0) return false;
    const Field* f_el = find_field(mv_cid, "elements", "Ljava/util/Vector;");
    const auto& vcls = VMS_CL(g_classes)[size_t(vec_cid)];
    if (!f_el || vcls.batch5_slot0 < 0 || vcls.batch5_slot1 < 0) return false;
    const int l_mv = m3g_ref(self, "currLights", "Ljavax/microedition/m3g/M3GVector;");
    const int t_mv = m3g_ref(self, "currLightTrans", "Ljavax/microedition/m3g/M3GVector;");
    auto clear_mv = [&](int mv_r, bool do_write) -> bool {
        if (mv_r <= 0 || size_t(mv_r) >= VMS_HEAP(g_heap).size() ||
            VMS_HEAP(g_heap)[size_t(mv_r)].cls != mv_cid) return false;
        const int vr = VMS_HEAP(g_heap)[size_t(mv_r)].fields[size_t(f_el->slot)].ref;
        if (vr <= 0 || size_t(vr) >= VMS_HEAP(g_heap).size() ||
            VMS_HEAP(g_heap)[size_t(vr)].cls != vec_cid || !monitor_free_for_current_thread(vr)) return false;
        auto& vo = VMS_HEAP(g_heap)[size_t(vr)];
        const int cnt = vo.fields[size_t(vcls.batch5_slot1)].i;
        const int ar = vo.fields[size_t(vcls.batch5_slot0)].ref;
        if (cnt < 0) return false;
        if (cnt == 0) return true;
        ArrayStorage* a = m3g_array(ar, "[Ljava/lang/Object;", size_t(cnt));
        if (!a) return false;
        if (do_write) {
            for (int i = cnt - 1; i >= 0; --i) a->set(size_t(i), Value::of_ref(0));
            vo.fields[size_t(vcls.batch5_slot1)] = Value::of_i(0);
        }
        return true;
    };
    if (!clear_mv(l_mv, false) || !clear_mv(t_mv, false)) return false;
    (void)clear_mv(l_mv, true);
    (void)clear_mv(t_mv, true);
    return true;
}

static bool intrinsic_node_transform_to(int self, int target, int tr_ref, Value& result) {
    if (!scene5_enabled) return false;
    if (self <= 0 || size_t(self) >= VMS_HEAP(g_heap).size() ||
        target <= 0 || size_t(target) >= VMS_HEAP(g_heap).size() ||
        tr_ref <= 0 || size_t(tr_ref) >= VMS_HEAP(g_heap).size() ||
        !batch5_dependency_ready("javax/microedition/m3g/Node", B5Trusted) ||
        !batch5_dependency_ready("javax/microedition/m3g/Transform", B5Transform)) {
        ++stats.node_tr_fallbacks;
        return false;
    }
    const auto& sobj = VMS_HEAP(g_heap)[size_t(self)];
    const auto& tobj = VMS_HEAP(g_heap)[size_t(target)];
    if (sobj.cls < 0 || size_t(sobj.cls) >= VMS_CL(g_classes).size() ||
        tobj.cls < 0 || size_t(tobj.cls) >= VMS_CL(g_classes).size()) {
        ++stats.node_tr_fallbacks;
        return false;
    }
    const Class& scls = VMS_CL(g_classes)[size_t(sobj.cls)];
    const Class& tcls = VMS_CL(g_classes)[size_t(tobj.cls)];
    if (scls.init_state != 2 || (scls.batch5_class != B5Trusted && scls.batch5_class != B5Group) ||
        tcls.init_state != 2 || (tcls.batch5_class != B5Trusted && tcls.batch5_class != B5Group) ||
        !m3g_texture238::exact_class(tr_ref, "javax/microedition/m3g/Transform") ||
        !m3g_array(m3g_ref(tr_ref, "matrix", "[F"), "[F", 16)) {
        ++stats.node_tr_fallbacks;
        return false;
    }
    float out_m[16];
    const int rc = compute_node_transform_to(self, target, out_m);
    if (rc < 0) {
        ++stats.node_tr_fallbacks;
        return false;
    }
    if (rc == 1) write_transform(tr_ref, out_m);
    result = Value::of_i(rc);
    ++stats.node_tr_hits;
    return true;
}

static inline uint8_t classify_method(Method* mm) {
    if (!mm || mm->native || (mm->flags & 0x0008)) return 0; // non-native, non-static
    if (mm->class_id < 0 || size_t(mm->class_id) >= VMS_CL(g_classes).size()) return 0;
    const Class& cls = VMS_CL(g_classes)[size_t(mm->class_id)];
    if (cls.batch5_class == B5Vector) {
        if (mm->name == "elementAt" && mm->desc == "(I)Ljava/lang/Object;") return 22;
        if (mm->name == "size" && mm->desc == "()I") return 23;
        if (mm->name == "isEmpty" && mm->desc == "()Z") return 24;
        if (mm->name == "firstElement" && mm->desc == "()Ljava/lang/Object;") return 25;
        if (mm->name == "lastElement" && mm->desc == "()Ljava/lang/Object;") return 26;
        if (mm->name == "setElementAt" && mm->desc == "(Ljava/lang/Object;I)V") return 27;
        if (mm->name == "indexOf" && mm->desc == "(Ljava/lang/Object;I)I") return 31;
        if (mm->name == "contains" && mm->desc == "(Ljava/lang/Object;)Z") return 32;
        if (mm->name == "addElement" && mm->desc == "(Ljava/lang/Object;)V") return 57;
        if (mm->name == "removeElementAt" && mm->desc == "(I)V") return 58;
        if (mm->name == "removeElement" && mm->desc == "(Ljava/lang/Object;)Z") return 59;
        if (mm->name == "removeAllElements" && mm->desc == "()V") return 60;
        return 0;
    }
    if (mm->flags & 0x0020) return 0; // remaining intrinsics must be non-synchronized
    if (cls.batch5_class == B5Group) {
        if (mm->name == "getChildCount" && mm->desc == "()I") return 28;
        if (mm->name == "getChild" && mm->desc == "(I)Ljavax/microedition/m3g/Node;") return 29;
        if (mm->name == "pick" && mm->desc == "(IFFFFFFLjavax/microedition/m3g/RayIntersection;)Z") return 40;
        if (mm->name == "pick" && mm->desc == "(IFFLjavax/microedition/m3g/Camera;Ljavax/microedition/m3g/RayIntersection;)Z") return 41;
        return 0;
    }
    if (cls.batch5_class == B5Trusted && cls.name == "javax/microedition/m3g/Node") {
        if (mm->name == "getTransformTo" && mm->desc == "(Ljavax/microedition/m3g/Node;Ljavax/microedition/m3g/Transform;)Z") return 63;
        return 0;
    }
    if (cls.batch5_class == B5Trusted && cls.name == "javax/microedition/m3g/VertexArray") {
        if (mm->name == "getVertexCount" && mm->desc == "()I") return 37;
        if (mm->name == "getComponentCount" && mm->desc == "()I") return 38;
        if (mm->name == "getComponentType" && mm->desc == "()I") return 39;
        return 0;
    }
    if (cls.batch5_class == B5Trusted && cls.name == "javax/microedition/m3g/Transformable") {
        if (mm->name == "setTranslation" && mm->desc == "(FFF)V") return 43;
        if (mm->name == "translate" && mm->desc == "(FFF)V") return 44;
        if (mm->name == "setScale" && mm->desc == "(FFF)V") return 45;
        if (mm->name == "scale" && mm->desc == "(FFF)V") return 46;
        if (mm->name == "setOrientation" && mm->desc == "(FFFF)V") return 47;
        if (mm->name == "postRotate" && mm->desc == "(FFFF)V") return 48;
        if (mm->name == "preRotate" && mm->desc == "(FFFF)V") return 49;
        if (mm->name == "getTranslation" && mm->desc == "([F)V") return 50;
        if (mm->name == "getScale" && mm->desc == "([F)V") return 51;
        if (mm->name == "setTransform" && mm->desc == "(Ljavax/microedition/m3g/Transform;)V") return 52;
        return 0;
    }
    if (cls.batch5_class == B5Transform) {
        if (mm->name == "setIdentity" && mm->desc == "()V") return 30;
        if (mm->name == "set" && mm->desc == "(Ljavax/microedition/m3g/Transform;)V") return 34;
        if (mm->name == "postTranslate" && mm->desc == "(FFF)V") return 35;
        if (mm->name == "postScale" && mm->desc == "(FFF)V") return 36;
        if (mm->name == "postRotate" && mm->desc == "(FFFF)V") return 53;
        if (mm->name == "postMultiply" && mm->desc == "(Ljavax/microedition/m3g/Transform;)V") return 54;
        if (mm->name == "get" && mm->desc == "([F)V") return 55;
        if (mm->name == "set" && mm->desc == "([F)V") return 56;
        return 0;
    }
    if (cls.batch5_class == B5Object3D) {
        if (mm->name == "find" && mm->desc == "(I)Ljavax/microedition/m3g/Object3D;") return 33;
        if (mm->name == "animate" && mm->desc == "(I)I") return 42;
        return 0;
    }
    if (cls.name == "javax/microedition/m3g/Graphics3D") {
        if (mm->name == "clear" && mm->desc == "(Ljavax/microedition/m3g/Background;)V") return 16;
        if (mm->name == "renderSprite" && mm->desc == "(Ljavax/microedition/m3g/Sprite3D;Ljavax/microedition/m3g/Transform;I)V") return 17;
        if (mm->name == "queueNode" && mm->desc == "(Ljavax/microedition/m3g/Node;Ljavax/microedition/m3g/Transform;I)V") return 18;
        if (mm->name == "renderSubmesh" && mm->desc == "(Ljavax/microedition/m3g/VertexBuffer;Ljavax/microedition/m3g/IndexBuffer;Ljavax/microedition/m3g/Appearance;Ljavax/microedition/m3g/Transform;II)V") return 19;
        if (cls.batch5_class == B5Graphics3D) {
            if (mm->name == "positionLights" && mm->desc == "(Ljavax/microedition/m3g/World;Ljavax/microedition/m3g/Group;)V") return 20;
            if (mm->name == "flushRenderQueue" && mm->desc == "()V") return 21;
            if (mm->name == "setCamera" && mm->desc == "(Ljavax/microedition/m3g/Camera;Ljavax/microedition/m3g/Transform;)V") return 61;
            if (mm->name == "resetLights" && mm->desc == "()V") return 62;
        }
    }
    if (const uint8_t m3d = micro3d_native::classify_method(cls, mm)) return m3d;
    return 0;
}

static inline bool dispatch(uint8_t kind, Method* mm, const Value* a, Value& result) {
    if ((kind >= 22 && kind <= 39) || (kind >= 43 && kind <= 60)) return intrinsic_leaf_batch5(kind, mm, a, result);
    if (kind == 40 || kind == 41) return intrinsic_group_pick(kind, a, result);
    if (kind == 42) return intrinsic_animate(a[0].ref, a[1].i, result);
    if (kind >= 70 && kind <= 73) return micro3d_native::dispatch(kind, a);
    switch (kind) {
        case 16: { NativeScope scope; return intrinsic_clear(a[0].ref, a[1].ref); }
        case 17: { NativeScope scope; return intrinsic_render_sprite(a[0].ref, a[1].ref, a[2].ref, a[3].i); }
        case 18: { NativeScope scope; return intrinsic_queue_node(a[0].ref, a[1].ref, a[2].ref, a[3].i); }
        case 19: { NativeScope scope; return intrinsic_render_submesh(a[0].ref, a[1].ref, a[2].ref, a[3].ref, a[4].ref, a[5].i, a[6].i); }
        case 20: return intrinsic_position_lights(a[0].ref, a[1].ref, a[2].ref);
        case 21: return intrinsic_flush_render_queue(a[0].ref);
        case 61: return intrinsic_set_camera(a[0].ref, a[1].ref, a[2].ref);
        case 62: return intrinsic_reset_lights(a[0].ref);
        case 63: return intrinsic_node_transform_to(a[0].ref, a[1].ref, a[2].ref, result);
        default: return false;
    }
}

static void report() {
    log_line("M3GBATCH4 schema=1 clear_on=" + std::to_string(clear_enabled ? 1 : 0) +
             " frontend_on=" + std::to_string(frontend_enabled ? 1 : 0) +
             " near_clip_on=" + std::to_string(m3g_submesh242::near_clip_enabled ? 1 : 0) +
             " base208_on=" + std::to_string(m3g_submesh242::base208_enabled ? 1 : 0) +
             " clear_hits=" + std::to_string(stats.clear_hits) +
             " clear_fb=" + std::to_string(stats.clear_fallbacks) +
             " sprite_hits=" + std::to_string(stats.sprite_hits) +
             " sprite_fb=" + std::to_string(stats.sprite_fallbacks) +
             " queue_hits=" + std::to_string(stats.queue_hits) +
             " queue_fb=" + std::to_string(stats.queue_fallbacks) +
             " submesh_hits=" + std::to_string(stats.submesh_hits) +
             " submesh_fb=" + std::to_string(stats.submesh_fallbacks) +
             " near_clip_hits=" + std::to_string(m3g_submesh242::near_clip_handled) +
             " base208_draws=" + std::to_string(m3g_submesh242::base208_draws) +
             " base208_tris=" + std::to_string(m3g_submesh242::base208_tris) +
             " scope=process_cumulative");
    log_line("M3GBATCH5 schema=1 leaf_on=" + std::to_string(leaf5_enabled ? 1 : 0) +
             " scene_on=" + std::to_string(scene5_enabled ? 1 : 0) +
             " raster_on=" + std::to_string(m3g_row240::m3g_half_fused::batch5_raster_enabled ? 1 : 0) +
             " vec_hits=" + std::to_string(stats.vector_hits) +
             " vec_fb=" + std::to_string(stats.vector_fallbacks) +
             " grp_hits=" + std::to_string(stats.group_hits) +
             " grp_fb=" + std::to_string(stats.group_fallbacks) +
             " tr_hits=" + std::to_string(stats.transform_hits) +
             " tr_fb=" + std::to_string(stats.transform_fallbacks) +
             " lights_hits=" + std::to_string(stats.lights_hits) +
             " lights_fb=" + std::to_string(stats.lights_fallbacks) +
             " flush_hits=" + std::to_string(stats.flush_hits) +
             " flush_fb=" + std::to_string(stats.flush_fallbacks) +
             " morph_hits=" + std::to_string(stats.morph_hits) +
             " morph_blends=" + std::to_string(stats.morph_blends) +
             " skin_hits=" + std::to_string(stats.skin_hits) +
             " skin_blends=" + std::to_string(stats.skin_blends) +
             " raster_reuses=" + std::to_string(g_owned_raster_cache.reuses) +
             " raster_chunks=" + std::to_string(m3g_row240::m3g_half_fused::chunk_groups) +
             " raster_visits=" + std::to_string(m3g_row240::m3g_half_fused::chunk_visits) +
             " backup_skips=" + std::to_string(VMS_RS(m3g_a2_backup).proven_safe_skips) +
             " scope=process_cumulative");
    log_line("M3GP1PERF schema=1 lit5_on=" + std::to_string(lit5_enabled ? 1 : 0) +
             " pick_on=" + std::to_string(pick_enabled ? 1 : 0) +
             " lit_submesh_hits=" + std::to_string(stats.lit_submesh_hits) +
             " cull_short_hits=" + std::to_string(stats.cull_short_hits) +
             " aabb_cull_hits=" + std::to_string(stats.aabb_cull_hits) +
             " lights_added=" + std::to_string(stats.lights_added) +
             " find_hits=" + std::to_string(stats.find_hits) +
             " find_fb=" + std::to_string(stats.find_fallbacks) +
             " pick_hits=" + std::to_string(stats.pick_hits) +
             " pick_fb=" + std::to_string(stats.pick_fallbacks) +
             " pick_aabb_culls=" + std::to_string(stats.pick_aabb_culls) +
             " va_hits=" + std::to_string(stats.va_hits) +
             " cam_dirty_hits=" + std::to_string(stats.cam_dirty_hits) +
             " vec_indexof_hits=" + std::to_string(stats.vec_indexof_hits) +
             " base208_fast_draws=" + std::to_string(m3g_submesh242::base208_fast_draws) +
             " base208_neon_quads=" + std::to_string(m3g_submesh242::base208_neon_quads) +
             " parallel_base208_draws=" + std::to_string(m3g_submesh242::parallel_base208_draws) +
             " parallel_mip_draws=" + std::to_string(m3g_submesh242::parallel_mip_draws) +
             " parallel_sprite_draws=" + std::to_string(m3g_submesh242::parallel_sprite_draws) +
             " queue_parallel_flushes=" + std::to_string(m3g_submesh242::queue_parallel_flushes) +
             " animate_hits=" + std::to_string(stats.animate_hits) +
             " animate_fb=" + std::to_string(stats.animate_fallbacks) +
             " animate_tracks=" + std::to_string(stats.animate_tracks) +
             " tf_hits=" + std::to_string(stats.transformable_hits) +
             " tf_fb=" + std::to_string(stats.transformable_fallbacks) +
             " neon_chunks=" + std::to_string(m3g_row240::m3g_half_fused::neon_chunks) +
             " envelope_skips=" + std::to_string(VMS_RS(m3g_a2_backup).envelope_skips) +
             " node_tr_hits=" + std::to_string(stats.node_tr_hits) +
             " depth_clear_skips=" + std::to_string(stats.depth_clear_skips) +
             " scope=process_cumulative");
}

} // namespace m3g_batch4

// Reuse is valid only for the pinned Graphics3D implementation and its pinned
// raw-array helper, with no loaded Java peer capable of capturing rasterData.
// The negative latch is process-sticky (including failed restore probes): a
// resource epoch bump is NOT evidence that an escaped alias disappeared.
static bool m3g_raster_cache_eligible(int g3d_ref, int current_array) {
    struct Scan {
        bool escaped = false;
        uint64_t epoch = 0;
        size_t classes = size_t(-1);
    };
    static Scan scan;
    const auto& classes = VMS_CL(g_classes);
    const auto& heap = VMS_HEAP(g_heap);
    if (scan.escaped || g3d_ref <= 0 || size_t(g3d_ref) >= heap.size()) return false;
    const auto& gobj = heap[size_t(g3d_ref)];
    if (gobj.cls < 0 || size_t(gobj.cls) >= classes.size() ||
        classes[size_t(gobj.cls)].batch5_class != m3g_batch4::B5Graphics3D ||
        classes[size_t(gobj.cls)].init_state != 2 ||
        !m3g_batch4::batch5_dependency_ready("javax/microedition/m3g/M3GArrays", m3g_batch4::B5Arrays)) return false;
    if (scan.epoch != resver::g_epoch || scan.classes != classes.size()) {
        for (const auto& c : classes) {
            if (c.batch5_class == m3g_batch4::B5Graphics3D) continue;
            auto tag = [&](int i, int t) { return i > 0 && size_t(i) < c.cp.size() && c.cp[size_t(i)].tag == t; };
            for (size_t i = 1; i < c.cp.size(); ++i) {
                const auto& e = c.cp[i];
                if (e.tag != 9 && e.tag != 10 && e.tag != 11) continue;
                if (!tag(e.a, 7) || !tag(e.b, 12)) { scan.escaped = true; return false; }
                const auto& nt = c.cp[size_t(e.b)];
                if (!tag(c.cp[size_t(e.a)].a, 1) || !tag(nt.a, 1) || !tag(nt.b, 1)) {
                    scan.escaped = true; return false;
                }
                // Deliberately ignore the symbolic owner: inherited Fieldrefs
                // may name a subclass. False-positive declines are harmless.
                const auto& name = c.cp[size_t(nt.a)].utf;
                const auto& desc = c.cp[size_t(nt.b)].utf;
                if ((e.tag == 9 && name == "rasterData" && desc == "[I") ||
                    (e.tag != 9 && name == "_readTarget" && desc == "(Ljavax/microedition/lcdui/Graphics;)[I")) {
                    scan.escaped = true; return false;
                }
            }
        }
        scan.epoch = resver::g_epoch;
        scan.classes = classes.size();
    }
    if (!current_array) return true;
    const Field* rf = find_field(gobj.cls, "rasterData", "[I");
    return rf && !rf->is_static && rf->slot >= 0 && size_t(rf->slot) < gobj.fields.size() &&
           gobj.fields[size_t(rf->slot)].ref == current_array;
}
