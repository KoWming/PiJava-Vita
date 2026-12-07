// SPDX-License-Identifier: GPL-3.0-or-later
// Whole-VM adversarial tests, included AFTER j2mevm.cpp. Call after the Java
// harness has initialized Graphics3D and its pipeline singleton holders.
// No alternate rasterizer or synthetic "proven safe" predicate is used here.
#ifndef PIJAVA_BATCH5_CHUNK_SAFETY_INC
#define PIJAVA_BATCH5_CHUNK_SAFETY_INC
#include <array>
#include <limits>
#include <utility>

namespace batch5_chunk_safety_detail {
namespace hf = m3g_row240::m3g_half_fused;
using Half = m3g_row240::HalfIn;
using Params = hf::BatchParams;
static const char* current_case = "setup";
static void require(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL batch5_chunk_safety [%s]: %s\n", current_case, what);
        std::abort();
    }
}
static int32_t ibits(float x) { int32_t b; std::memcpy(&b, &x, sizeof b); return b; }
static ArrayStorage& array(int ref) {
    require(ref > 0 && size_t(ref) < VMS_HEAP(g_heap).size(), "invalid array reference");
    require(VMS_HEAP(g_heap)[size_t(ref)].is_array, "expected real VM array");
    return VMS_HEAP(g_heap)[size_t(ref)].elems;
}
static void putf(int ref, size_t i, float x) { array(ref).set(i, Value::of_i(ibits(x))); }
static Value& field(int ref, const char* name, const char* desc) {
    Value* p = m3g_field(ref, name, desc);
    require(p != nullptr, name);
    return *p;
}
static void seti(int ref, const char* name, const char* desc, int x) {
    field(ref, name, desc) = Value::of_i(x);
}
static void setr(int ref, const char* name, const char* desc, int x) {
    field(ref, name, desc) = Value::of_ref(x);
}
static int singleton(const char* cls, const char* name, const char* desc) {
    const int cid = ensure_class(cls);
    require(cid >= 0, cls);
    Field* f = find_field(cid, name, desc);
    require(f && f->is_static && f->slot >= 0, name);
    const int ref = VMS_CL(g_classes)[size_t(f->owner)].statics[size_t(f->slot)].ref;
    require(ref > 0, "call safety tests AFTER Java pipeline-holder initialization");
    return ref;
}

// Restore process controls/cumulative counters, not merely their on/off bits.
struct Controls {
    bool row = VMS_RS(g_m3g_row240_enabled);
    bool fused = VMS_RS(g_m3g_half_fused_enabled);
    bool plain = m3g_float_rounding::plain;
    bool direct_ref = hf::direct_write_reference;
    bool raster5 = hf::batch5_raster_enabled;
    m3g_row240::Stats row_stats = m3g_row240::stats;
    m3g_a2_backup::State backup = m3g_submesh242::backup_policy;
    std::array<uint64_t*, 15> counters{{
        &hf::halves, &hf::fallbacks, &hf::batch_fallbacks, &hf::declines,
        &hf::span_slots, &hf::commit_slots, &hf::direct_halves,
        &hf::chunk_groups, &hf::chunk_visits,
        &m3g_submesh242::calls, &m3g_submesh242::triangles,
        &m3g_submesh242::culled, &m3g_submesh242::declines,
        &m3g_submesh242::pool_short, &m3g_submesh242::near_clip
    }};
    std::array<uint64_t, 15> old{};
    Controls() {
        for (size_t i = 0; i < old.size(); ++i) old[i] = *counters[i];
        VMS_RS(g_m3g_row240_enabled) = true;
        VMS_RS(g_m3g_half_fused_enabled) = true;
        m3g_float_rounding::plain = true;
        hf::direct_write_reference = false;
    }
    ~Controls() {
        VMS_RS(g_m3g_row240_enabled) = row;
        VMS_RS(g_m3g_half_fused_enabled) = fused;
        m3g_float_rounding::plain = plain;
        hf::direct_write_reference = direct_ref;
        hf::batch5_raster_enabled = raster5;
        m3g_row240::stats = row_stats;
        m3g_submesh242::backup_policy = backup;
        for (size_t i = 0; i < old.size(); ++i) *counters[i] = old[i];
    }
};
static void reset_counters() {
    m3g_row240::stats = {};
    m3g_row240::stats.p1b.enabled = true;
    hf::halves = hf::fallbacks = hf::batch_fallbacks = hf::declines = 0;
    hf::span_slots = hf::commit_slots = hf::direct_halves = 0;
    hf::chunk_groups = hf::chunk_visits = 0;
    m3g_submesh242::backup_policy = {};
    auto& p = m3g_submesh242::backup_policy;
    p.packed = p.tight_reuse = p.observing = true;
}
static std::vector<uint64_t> counter_shape() {
    const auto& s = m3g_row240::stats;
    const auto& h = s.p1b.half;
    std::vector<uint64_t> r{
        s.attempts, s.calls, s.pixels, s.texture_samples, s.mip_samples,
        s.depth_rejects, s.alpha_rejects, s.color_writes, s.depth_writes,
        h.attempts, h.successes, h.bypasses,
        h.scratch_slots, h.actual_span_pixels, h.commit_scan_slots,
        hf::halves, hf::fallbacks, hf::batch_fallbacks, hf::declines,
        hf::span_slots, hf::commit_slots, hf::direct_halves
    };
    for (int i = 0; i < m3g_span239::DeclineCount; ++i) {
        r.push_back(s.declines[i]); r.push_back(h.declines[i]);
    }
    return r; // Deliberately excludes timing/sample clocks and chunk counters.
}

struct Snapshot {
    std::vector<int32_t> pixels;
    std::vector<int16_t> depths;
    std::vector<int32_t> endpoints, scratch;
    int paint = 0;
    bool operator==(const Snapshot& b) const {
        return pixels == b.pixels && depths == b.depths && paint == b.paint &&
               endpoints == b.endpoints && scratch == b.scratch;
    }
    bool restored(const Snapshot& b) const {
        // A2 promises these endpoints, not all preparatory step/gradient fields.
        return pixels == b.pixels && depths == b.depths && paint == b.paint &&
               endpoints == b.endpoints;
    }
};
struct Texture {
    m3g_span239::TextureUnit unit{};
    int texture = 0;
    std::vector<int> pixel_refs;
};
struct Fixture {
    static constexpr int W = 64, N = W * W;
    int gcid = -1, tcid = -1, g = 0, color = 0, depth = 0, pool = 0;
    int triangles[2]{};
    int vertices[2]{}, invws[2]{}, texcoords[2]{};
    int wrapper = 0, filter = 0, mip = 0, single_unit = 0;
    int textures_ref = 0;
    std::vector<int> endpoint_arrays, scratch_arrays;
    std::vector<Texture> textures;
    struct StaticSlot { int owner, slot; Value old; };
    std::vector<StaticSlot> statics;
    const char* delta_names[4] = {"deltaA", "deltaR", "deltaG", "deltaB"};
    const char* step_names[4] = {"stepA", "stepR", "stepG", "stepB"};
    const char* grad_names[8] = {"aStepX", "rStepX", "gStepX", "bStepX",
                                "aStepY", "rStepY", "gStepY", "bStepY"};
    void bind(const char* name, const char* desc, Value v) {
        Field* f = find_field(gcid, name, desc);
        require(f && f->slot >= 0, name);
        if (f->is_static) {
            bool seen = false;
            for (const auto& s : statics) if (s.owner == f->owner && s.slot == f->slot) seen = true;
            if (!seen) statics.push_back({f->owner, f->slot,
                VMS_CL(g_classes)[size_t(f->owner)].statics[size_t(f->slot)]});
        }
        field(g, name, desc) = v;
    }
    int bind_array(const char* name, const char* desc, size_t n) {
        int r = alloc_array(desc, n);
        bind(name, desc, Value::of_ref(r));
        return r;
    }
    Fixture() {
        gcid = ensure_class("javax/microedition/m3g/Graphics3D");
        tcid = ensure_class("javax/microedition/m3g/Triangle");
        const int xcid = ensure_class("javax/microedition/m3g/Transform");
        const int ccid = ensure_class("javax/microedition/m3g/CompositingMode");
        require(gcid >= 0 && tcid >= 0 && xcid >= 0 && ccid >= 0, "load fixture classes");
        wrapper = singleton("javax/microedition/m3g/Graphics3DPipelines$TextureWrappers", "POT_REPEAT",
                            "Ljavax/microedition/m3g/Graphics3DPipelines$TextureWrapper;");
        filter = singleton("javax/microedition/m3g/Graphics3D$TextureFilters", "NEAREST",
                           "Ljavax/microedition/m3g/Graphics3D$TextureFilter;");
        mip = singleton("javax/microedition/m3g/Graphics3DPipelines$MipmapModes", "NEAREST",
                        "Ljavax/microedition/m3g/Graphics3DPipelines$MipmapMode;");
        single_unit = singleton("javax/microedition/m3g/Graphics3D$TexturingModes", "SINGLE_UNIT",
                                "Ljavax/microedition/m3g/Graphics3D$TexturingMode;");
        g = alloc_obj(gcid);
        color = bind_array("rasterData", "[I", N);
        depth = bind_array("depthBuffer", "[S", N); // EXACT size: no sentinel padding hides bottom guard.
        bind("canvasWidth", "I", Value::of_i(W)); bind("canvasHeight", "I", Value::of_i(W));
        for (const char* n : {"originX", "originY", "viewx", "viewy", "viewClipL", "viewClipT", "hints"})
            bind(n, "I", Value::of_i(0));
        bind("viewClipR", "I", Value::of_i(W)); bind("viewClipB", "I", Value::of_i(W));
        bind("depthEnabled", "Z", Value::of_i(1));
        bind("currAlphaFactor", "I", Value::of_i(256));
        bind("paintPixel", "I", Value::of_i(0));
        bind("compBlender", "Ljavax/microedition/m3g/Graphics3DPipelines$CompositingBlender;", Value::of_ref(0));
        bind("texMode", "Ljavax/microedition/m3g/Graphics3D$TexturingMode;", Value::of_ref(single_unit));
        bind("ACTIVE_TEXTURE_UNITS", "B", Value::of_i(1));
        const int cm = alloc_obj(ccid);
        seti(cm, "depthTest", "Z", 1); seti(cm, "depthWrite", "Z", 1); seti(cm, "colorWrite", "Z", 1);
        for (const char* n : {"alphaThreshold", "depthOffsetUnits", "depthOffsetFactor"}) seti(cm, n, "F", ibits(0));
        bind("defaultCompositing", "Ljavax/microedition/m3g/CompositingMode;", Value::of_ref(cm));
        const int tr = alloc_obj(xcid), matrix = alloc_array("[F", 16);
        for (int i = 0; i < 16; ++i) putf(matrix, size_t(i), i % 5 == 0 ? 1.0f : 0.0f);
        setr(tr, "matrix", "[F", matrix);
        bind("tr", "Ljavax/microedition/m3g/Transform;", Value::of_ref(tr));
        for (const char* n : {"curS", "curT", "sL", "tL"}) endpoint_arrays.push_back(bind_array(n, "[F", 4));
        for (const char* n : {"stepS", "stepT", "sStepX", "tStepX", "sStepY", "tStepY", "dsL_dy", "dtL_dy"})
            scratch_arrays.push_back(bind_array(n, "[F", 4));
        for (const char* n : {"dwdx", "dwdy"}) bind(n, "F", Value::of_i(ibits(0)));
        for (const char* n : delta_names) bind(n, "I", Value::of_i(0));
        for (const char* n : step_names) bind(n, "I", Value::of_i(0));
        for (const char* n : grad_names) bind(n, "F", Value::of_i(ibits(0)));
        const int table = bind_array("INV_SPAN_TABLE", "[F", 33);
        for (int i = 1; i <= 32; ++i) putf(table, size_t(i), m3g_row240::fast_recip242(float(i)));
        textures_ref = bind_array("textures", "[Ljavax/microedition/m3g/Texture2D;", 4);
        const int wr = bind_array("texWrappers", "[Ljavax/microedition/m3g/Graphics3DPipelines$TextureWrapper;", 4);
        const int fi = bind_array("texFilter", "[Ljavax/microedition/m3g/Graphics3D$TextureFilter;", 4);
        const int mi = bind_array("mipModes", "[Ljavax/microedition/m3g/Graphics3DPipelines$MipmapMode;", 4);
        bind_array("texBlenders", "[Ljavax/microedition/m3g/Graphics3DPipelines$TextureBlender;", 4); // null = REPLACE_FG
        const int rs = bind_array("texRepeatS", "[Z", 4), rt = bind_array("texRepeatT", "[Z", 4);
        for (int i = 0; i < 4; ++i) {
            array(wr).set(size_t(i), Value::of_ref(wrapper)); array(fi).set(size_t(i), Value::of_ref(filter));
            array(mi).set(size_t(i), Value::of_ref(mip));
            array(rs).set(size_t(i), Value::of_i(1)); array(rt).set(size_t(i), Value::of_i(1));
        }
        textures.push_back(make_texture(16, 4)); textures.push_back(make_texture(4, 16));
        textures.push_back(make_texture(8, 8));
        array(textures_ref).set(0, Value::of_ref(textures[0].texture));
        pool = alloc_array("[Ljavax/microedition/m3g/Triangle;", 2);
        for (int i = 0; i < 2; ++i) {
            triangles[i] = alloc_obj(tcid); vertices[i] = alloc_array("[F", 12);
            invws[i] = alloc_array("[F", 3); texcoords[i] = alloc_array("[F", 6);
            setr(triangles[i], "v", "[F", vertices[i]); setr(triangles[i], "invW", "[F", invws[i]);
            const int ts = alloc_array("[[F", 1);
            array(ts).set(0, Value::of_ref(texcoords[i])); setr(triangles[i], "t", "[[F", ts);
            const int cs = alloc_array("[I", 3);
            array(cs).set(0, Value::of_i(int32_t(0x40402010u)));
            array(cs).set(1, Value::of_i(int32_t(0x80c08020u)));
            array(cs).set(2, Value::of_i(int32_t(0xffe0d030u)));
            setr(triangles[i], "colors", "[I", cs); seti(triangles[i], "hasVertexColors", "Z", 1);
            array(pool).set(size_t(i), Value::of_ref(triangles[i]));
        }
    }
    ~Fixture() {
        for (auto i = statics.rbegin(); i != statics.rend(); ++i)
            VMS_CL(g_classes)[size_t(i->owner)].statics[size_t(i->slot)] = i->old;
    }
    Texture make_texture(int width, int height) {
        Texture t;
        const int icid = ensure_class("javax/microedition/m3g/Image2D");
        const int tc = ensure_class("javax/microedition/m3g/Texture2D");
        require(icid >= 0 && tc >= 0, "texture classes");
        std::vector<int> images;
        for (int level = 0, w = width, h = height;; ++level, w = std::max(1, w / 2), h = std::max(1, h / 2)) {
            require(level < 12, "bounded mip chain");
            const int p = alloc_array("[I", size_t(w * h));
            for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
                const uint32_t alpha[3] = {0u, 128u, 255u};
                const uint32_t pixel = (alpha[(x + y) % 3] << 24) |
                    (uint32_t(40 + 17 * level) << 16) | (uint32_t(3 + y * 13) << 8) | uint32_t(7 + x * 11);
                array(p).set(size_t(y * w + x), Value::of_i(int32_t(pixel)));
            }
            int shift = 0; while ((1 << shift) < w) ++shift;
            const int im = alloc_obj(icid);
            seti(im, "width", "I", w); seti(im, "height", "I", h); seti(im, "widthShift", "I", shift);
            seti(im, "isPOT", "Z", 1); setr(im, "image", "[I", p);
            m3g_span239::Level l;
            l.pixels = &array(p); l.raw_pixels = static_cast<const ArrayStorage&>(array(p)).int_data();
            l.w = w; l.h = h; l.shift = shift;
            t.unit.levels[level] = l; images.push_back(im); t.pixel_refs.push_back(p);
            if (w == 1 && h == 1) break;
        }
        t.unit.level_count = int(images.size()); t.unit.mip = 1; t.unit.base = t.unit.levels[0];
        auto& s = t.unit.sampler;
        s.pixels = t.unit.base.pixels; s.w = width; s.h = height; s.shift = t.unit.base.shift;
        s.wrapper = 1; s.blend = 0; s.pot = true; s.linear = false; s.rs = s.rt = true; s.mip = true;
        t.texture = alloc_obj(tc);
        seti(t.texture, "blendColor", "I", 0);
        seti(t.texture, "levelFilter", "I", 209); // NEAREST selects the Java/A2 half route.
        setr(t.texture, "texImage", "Ljavax/microedition/m3g/Image2D;", images[0]);
        const int mips = alloc_array("[Ljavax/microedition/m3g/Image2D;", images.size());
        for (size_t i = 0; i < images.size(); ++i) array(mips).set(i, Value::of_ref(images[i]));
        setr(t.texture, "mipmaps", "[Ljavax/microedition/m3g/Image2D;", mips);
        return t;
    }
    void reset(int depth_pattern) {
        int32_t* p = array(color).int_data(); int16_t* z = array(depth).short_data();
        for (int i = 0; i < N; ++i) {
            p[i] = int32_t(0x6a000000u | (uint32_t(i) * 4051u & 0x00ffffffu));
            z[i] = depth_pattern == 1 ? (i & 1 ? int16_t(-32768) : int16_t(32767)) :
                   depth_pattern == 2 ? int16_t(-32768) :
                   depth_pattern == 3 ? (i % 3 ? int16_t(32767) : int16_t(0)) : int16_t(32767);
        }
        int n = 0;
        for (int ref : endpoint_arrays) for (int k = 0; k < 4; ++k) putf(ref, size_t(k), float(++n) + .125f);
        for (int ref : scratch_arrays) for (int k = 0; k < 4; ++k) putf(ref, size_t(k), -float(++n) - .25f);
        for (int k = 0; k < 4; ++k) {
            seti(g, delta_names[k], "I", 0x100000 + k * 37);
            seti(g, step_names[k], "I", -0x200000 - k * 19);
        }
        for (int k = 0; k < 8; ++k) seti(g, grad_names[k], "F", ibits(.125f * float(k + 1)));
        seti(g, "dwdx", "F", ibits(0)); seti(g, "dwdy", "F", ibits(0));
        seti(g, "paintPixel", "I", int32_t(0x3a9c1234u));
    }
    Snapshot snapshot() const {
        Snapshot s;
        const auto& ca = static_cast<const ArrayStorage&>(array(color));
        const auto& za = static_cast<const ArrayStorage&>(array(depth));
        s.pixels.assign(ca.int_data(), ca.int_data() + N); s.depths.assign(za.short_data(), za.short_data() + N);
        s.paint = field(g, "paintPixel", "I").i;
        for (int r : endpoint_arrays) for (size_t k = 0; k < array(r).size(); ++k) s.endpoints.push_back(array(r).get(k).i);
        for (const char* n : delta_names) s.endpoints.push_back(field(g, n, "I").i);
        for (int r : scratch_arrays) for (size_t k = 0; k < array(r).size(); ++k) s.scratch.push_back(array(r).get(k).i);
        for (const char* n : step_names) s.scratch.push_back(field(g, n, "I").i);
        for (const char* n : grad_names) s.scratch.push_back(field(g, n, "F").i);
        for (const char* n : {"dwdx", "dwdy"}) s.scratch.push_back(field(g, n, "F").i);
        return s;
    }
    std::vector<uint64_t> texture_versions() const {
        std::vector<uint64_t> out;
        for (const auto& t : textures) for (int r : t.pixel_refs) out.push_back(array(r).content_version());
        return out;
    }
    Params params(int tex) {
        Params b;
        b.canvas_w = W; b.cl = 0; b.cr = W; b.raster_ref = color; b.depth_ref = depth;
        b.alpha_factor = 256; b.comp = 0; b.paint = &field(g, "paintPixel", "I");
        for (int i = 1; i <= 8; ++i) b.inv_span[i] = m3g_row240::fast_recip242(float(i));
        b.batch.count = 1; b.batch.units[0] = textures[size_t(tex)].unit;
        b.batch.cur_s = &array(endpoint_arrays[0]); b.batch.cur_t = &array(endpoint_arrays[1]);
        b.sl[0] = -17.75f; b.tl[0] = -4.125f;
        b.ss[0] = .75f; b.ts[0] = -.3125f; b.sx[0] = 1.0f; b.ty[0] = 1.0f;
        b.ds[0] = .125f; b.dt[0] = -.25f;
        b.ax = 8; b.ay = 4;
        for (int k = 0; k < 4; ++k) { b.step_x[k] = .125f * float(k + 1); b.step_y[k] = -.0625f * float(k + 1); }
        return b;
    }
    void triangle(int which, float x, float y, float width, float height, float right_s) {
        const float v[12] = {x,y,100,1, x+width,y,100,1, x,y+height,100,1};
        for (int i = 0; i < 12; ++i) putf(vertices[which], size_t(i), v[i]);
        for (int i = 0; i < 3; ++i) putf(invws[which], size_t(i), 1);
        const float uv[6] = {-1,-1, right_s,-1, -1,3};
        for (int i = 0; i < 6; ++i) putf(texcoords[which], size_t(i), uv[i]);
    }
};
static Half normal_half(int align, int length, int profile) {
    Half h;
    h.y_start = 4; h.y_end = 4 + 1 + profile % 3;
    h.flags = m3g_span239::Texture | m3g_span239::ColorWrite | m3g_span239::DepthWrite;
    if (profile & 1) h.flags |= m3g_span239::Colors;
    h.uses_depth = h.perspective = h.has_texture = 1; h.has_colors = (profile & 1);
    h.def_color = int32_t(0x90a0b0c0u);
    h.xl = float(8 + align) - .25f; h.xr = h.xl + float(length);
    h.zl = 10.25f; h.z_step = .3125f; h.depth_offset = -.125f;
    h.pwl = profile & 2 ? .75f : 1.25f;
    h.pw_step = profile % 3 == 0 ? 0 : profile % 3 == 1 ? 1.0f/1024 : -1.0f/1024;
    h.dxl_dy = h.dxr_dy = profile & 4 ? .5f : 0;
    h.dzl_dy = -.125f; h.dpwl_dy = .0009765625f;
    return h;
}
static std::pair<uint64_t, uint64_t> geometry(const Half& h) {
    float xl = h.xl, xr = h.xr;
    uint64_t pixels = 0, groups = 0;
    for (int y = h.y_start; y < h.y_end; ++y) {
        int left = m3g_row240::java_f2i(xl + .999999f), right = m3g_row240::java_f2i(xr + .999999f);
        left = std::max(0, left); right = std::min(Fixture::W, right);
        const int count = std::max(0, right - left);
        pixels += uint64_t(count);
        if (count) groups += uint64_t(((left & 7) + count + 7) / 8);
        xl += h.dxl_dy; xr += h.dxr_dy;
    }
    return {pixels, groups};
}
struct Execution {
    int result = 0;
    Snapshot before, partial, after;
    std::vector<uint64_t> counters;
    uint64_t groups = 0, visits = 0;
};
static Execution execute(Fixture& f, const Half& h, const Params& b, int depth_pattern,
                         bool chunk, bool restore_on_decline) {
    f.reset(depth_pattern); reset_counters(); hf::batch5_raster_enabled = chunk;
    const auto versions = f.texture_versions();
    Execution e; e.before = f.snapshot();
    m3g_a2_backup::PackedRect backup;
    if (restore_on_decline) {
        require(backup.capture(static_cast<const ArrayStorage&>(array(f.color)).int_data(),
                               static_cast<const ArrayStorage&>(array(f.depth)).short_data(),
                               0, Fixture::W, Fixture::W, Fixture::W, true), "PackedRect capture");
    }
    e.result = hf::run_half(f.g, f.gcid, f.triangles[0], h, &b);
    e.partial = f.snapshot();
    if (restore_on_decline && e.result != 1)
        backup.restore(array(f.color).int_data(), array(f.depth).short_data(),
                       0, Fixture::W, Fixture::W, Fixture::W, true);
    e.after = f.snapshot(); e.counters = counter_shape();
    e.groups = hf::chunk_groups; e.visits = hf::chunk_visits;
    require(f.texture_versions() == versions, "kernel dirtied read-only texture resource versions");
    require(e.after.endpoints == e.before.endpoints && e.after.scratch == e.before.scratch,
            "direct half must leave A2-owned endpoint/gradient publication untouched");
    if (e.result == 1) {
        const auto geom = geometry(h); const auto& s = m3g_row240::stats;
        require(s.attempts == 1 && s.calls == 1 && s.pixels == geom.first, "success call/pixel counters");
        require(s.texture_samples == s.mip_samples && s.texture_samples == s.color_writes &&
                s.color_writes == s.depth_writes && s.color_writes + s.depth_rejects == s.pixels,
                "depth/sample/write accounting shape");
        require(s.alpha_rejects == 0 && hf::halves == 1 && hf::direct_halves == 1 &&
                hf::span_slots == geom.first && hf::commit_slots == geom.first, "direct-half accounting");
        require(s.p1b.half.attempts == 1 && s.p1b.half.successes == 1 && s.p1b.half.scratch_slots == 0 &&
                s.p1b.half.actual_span_pixels == geom.first && s.p1b.half.commit_scan_slots == geom.first,
                "p1b direct-half accounting");
        if (chunk && m3g_float_rounding::plain)
            require(e.visits == geom.first && e.groups == geom.second, "8pixel group/visit counts");
        else require(e.groups == 0 && e.visits == 0, "scalar path entered chunk loop");
    } else if (e.result == -1) {
        const auto& s = m3g_row240::stats;
        require(s.attempts == 1 && s.calls == 0 && s.pixels == 0 && s.color_writes == 0 &&
                s.depth_writes == 0 && s.declines[m3g_span239::Coordinate] == 1,
                "late decline must not publish successful counters");
        require(s.p1b.half.attempts == 1 && s.p1b.half.successes == 0 &&
                s.p1b.half.declines[m3g_span239::Coordinate] == 1 && hf::direct_halves == 0,
                "late decline probe shape");
        require(e.after.paint == e.before.paint, "decline published paintPixel");
    } else {
        require(e.result == 0 && m3g_row240::stats.attempts == 0 &&
                m3g_row240::stats.p1b.half.attempts == 0 && e.groups == 0 && e.visits == 0,
                "preprobe refusal changed accounting");
        require(e.partial == e.before, "preprobe refusal wrote VM rendering state");
    }
    if (restore_on_decline && e.result != 1) require(e.after == e.before, "PackedRect failed actual restore");
    return e;
}
static Execution pair(Fixture& f, const Half& h, const Params& b, int depth_pattern, int expected,
                      bool restore = false, bool require_partial_prefix = false) {
    const Execution scalar = execute(f, h, b, depth_pattern, false, restore);
    const Execution chunk = execute(f, h, b, depth_pattern, true, restore);
    require(scalar.result == expected && chunk.result == expected, "unexpected kernel disposition");
    require(scalar.after == chunk.after, "scalar/chunk full color/depth/paint/transient mismatch");
    require(scalar.counters == chunk.counters, "scalar/chunk counter shape mismatch");
    require(scalar.groups == 0 && scalar.visits == 0, "reference was not scalar");
    if (require_partial_prefix) {
        require(scalar.partial.pixels != scalar.before.pixels && chunk.partial.pixels != chunk.before.pixels,
                "late-decline case did not actually write a prefix");
        require(chunk.visits > 1 && chunk.groups > 0, "late-decline case never entered chunk sampler");
    }
    return chunk;
}
static Execution a2_execute(Fixture& f, bool chunk, int disposition) {
    f.reset(0); reset_counters(); hf::batch5_raster_enabled = chunk;
    f.triangle(0, 8, 4, 16, 8, 15);
    f.triangle(1, 8, disposition == 2 ? 56.0f : 20.0f, 32, 8,
               disposition == 1 ? 16777216.0f : 31.0f);
    array(f.textures_ref).set(0, Value::of_ref(f.textures[0].texture));
    const auto versions = f.texture_versions();
    Execution e; e.before = f.snapshot();
    e.result = m3g_submesh242::raster(f.tcid, f.g, 0, 0, 0, &array(f.pool),
                                     disposition == 0 ? 1 : 2, true, true, 1, int32_t(0xffa0b0c0u)) ? 1 : 0;
    e.after = f.snapshot(); e.counters = counter_shape();
    e.groups = hf::chunk_groups; e.visits = hf::chunk_visits;
    const auto& p = m3g_submesh242::backup_policy;
    require(p.packed_captures == 1 && p.legacy_captures == 0 && p.proven_safe_skips == 0 &&
            p.color_bytes > 0 && p.depth_bytes > 0 && p.allocation_failures == 0,
            "actual A2 did not capture the required PackedRect transaction");
    require(hf::direct_halves > 0, "actual A2 did not successfully direct-draw its prefix");
    require(f.texture_versions() == versions, "A2 dirtied read-only texture inputs");
    if (disposition == 0) {
        require(e.result == 1 && p.rollbacks == 0 && e.after.pixels != e.before.pixels,
                "actual A2 success did not render");
        require(e.after.endpoints != e.before.endpoints, "actual A2 success did not publish endpoints");
    } else {
        require(e.result == 0 && p.rollbacks == 1 && e.after.restored(e.before),
                "actual A2 failed to rollback full color/depth/paint/promised endpoints");
        if (disposition == 1 && chunk)
            require(e.visits > m3g_row240::stats.pixels + 1,
                    "A2 coordinate decline occurred before a late chunk write prefix");
    }
    if (!chunk) require(e.groups == 0 && e.visits == 0, "A2 reference was not scalar");
    else require(e.groups > 0 && e.visits > 0, "A2 candidate did not enter chunk path");
    return e;
}
} // namespace batch5_chunk_safety_detail

// Returns logical cases executed, each containing OFF/ON production-kernel
// executions. Failures abort with case labels; does not report timing/perf.
static int run_batch5_chunk_safety() {
    using namespace batch5_chunk_safety_detail;
    Controls controls;
    Fixture f;
    int cases = 0;
    uint64_t groups = 0, visits = 0;
    char label[160];
    const int lengths[] = {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,31,32,33};
    for (int align = 0; align < 8; ++align) for (int length : lengths) for (int profile = 0; profile < 9; ++profile) {
        std::snprintf(label, sizeof label, "matrix a=%d n=%d profile=%d", align, length, profile); current_case = label;
        Half h = normal_half(align, length, profile); Params b = f.params(profile % 3);
        const float start[] = {-17.75f,-.125f,31.5f,-128.0f};
        b.sl[0] = start[profile % 4]; b.tl[0] = start[(profile + 1) % 4];
        b.ss[0] = profile & 1 ? -1.25f : .75f; b.ts[0] = profile & 2 ? 2.125f : -.3125f;
        b.sx[0] = float(1 << (profile % 4)); b.ty[0] = .5f * b.sx[0];
        b.dwdx = h.pw_step; b.dwdy = h.dpwl_dy;
        const auto e = pair(f, h, b, profile % 4, 1);
        groups += e.groups; visits += e.visits; ++cases;
    }
    // LOD thresholds are squared-derivative boundaries 4^lod, not 2^lod.
    // Neighbor representable derivatives straddle the actual fast-recip error.
    for (int tex = 0; tex < 3; ++tex) for (int lod = 1; lod < f.textures[size_t(tex)].unit.level_count; ++lod) {
        int min_red = 256, max_red = -1;
        for (int offset : {-4,-1,0,1,4}) {
            std::snprintf(label, sizeof label, "LOD tex=%d transition=%d ulps=%d", tex, lod, offset); current_case = label;
            Half h = normal_half(0, 1, 0); h.pwl = 1; h.pw_step = 0; h.z_step = 0;
            Params b = f.params(tex); b.sl[0] = b.tl[0] = b.ss[0] = b.ts[0] = b.ds[0] = b.dt[0] = 0;
            b.sx[0] = std::ldexp(1.0f, lod) / m3g_row240::fast_recip242(1);
            for (int k = 0; k < std::abs(offset); ++k)
                b.sx[0] = std::nextafter(b.sx[0], offset < 0 ? -std::numeric_limits<float>::infinity() : std::numeric_limits<float>::infinity());
            b.tx[0] = b.sy[0] = b.ty[0] = 0;
            const auto e = pair(f, h, b, 0, 1);
            const int red = (uint32_t(e.after.pixels[4 * Fixture::W + 8]) >> 16) & 255;
            min_red = std::min(min_red, red); max_red = std::max(max_red, red);
            groups += e.groups; visits += e.visits; ++cases;
        }
        require(min_red == 40 + 17 * (lod - 1) && max_red == 40 + 17 * lod,
                "LOD neighbors did not exercise both sides of selected transition");
    }
    const float depths[] = {32767,32768,65535,65536,-32769,-65536,2147483648.0f,-2147483648.0f,
                            std::numeric_limits<float>::max(),-std::numeric_limits<float>::max()};
    for (float z : depths) {
        std::snprintf(label, sizeof label, "depth zbits=%08x", unsigned(ibits(z))); current_case = label;
        Half h = normal_half(7, 17, 0); h.zl = z; h.z_step = 0; h.depth_offset = 0;
        const auto e = pair(f, h, f.params(0), 0, 1);
        require(e.after.depths[4 * Fixture::W + 15] == m3g_span239::depth_short(z), "Java short-wrap endpoint");
        groups += e.groups; visits += e.visits; ++cases;
    }
    current_case = "finite z arithmetic overflows to infinity";
    {
        Half h = normal_half(0, 9, 0); h.zl = h.depth_offset = std::numeric_limits<float>::max(); h.z_step = 0;
        const auto e = pair(f, h, f.params(1), 0, 1);
        require(e.after.depths[4 * Fixture::W + 8] == -1, "positive infinite depth must Java-cast to -1 short");
        groups += e.groups; visits += e.visits; ++cases;
    }
    current_case = "NaN/Infinity HalfIn preprobe refusals";
    for (float z : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
                    -std::numeric_limits<float>::infinity()}) {
        Half h = normal_half(0, 9, 0); h.zl = z;
        pair(f, h, f.params(0), 0, 0, true); ++cases;
    }
    require(m3g_span239::depth_short(std::numeric_limits<float>::quiet_NaN()) == 0 &&
            m3g_span239::depth_short(std::numeric_limits<float>::infinity()) == -1 &&
            m3g_span239::depth_short(-std::numeric_limits<float>::infinity()) == 0,
            "depth_short exceptional Java conversions");
    // These cases MUST render a real prefix before declining, then use the
    // production PackedRect implementation to undo both color and depth writes.
    for (int sign : {-1, 1}) {
        std::snprintf(label, sizeof label, "late bounded coordinate sign=%d", sign); current_case = label;
        Half h = normal_half(3, 17, 0); h.xl = 11; h.xr = 28; h.pwl = 1; h.pw_step = 0; h.z_step = 0;
        Params b = f.params(0); b.sl[0] = float(sign) * 7999990.0f; b.ss[0] = float(sign) * 32.0f;
        b.sx[0] = b.ty[0] = 0; b.ds[0] = b.dt[0] = 0;
        const auto e = pair(f, h, b, 0, -1, true, true);
        groups += e.groups; visits += e.visits; ++cases;
    }
    current_case = "postadvance float overflow with discarded direct writes";
    {
        Half h = normal_half(0, 1, 0); h.xl = 8; h.xr = 9; h.pwl = 1e33f; h.pw_step = 0;
        Params b = f.params(0); b.sl[0] = b.ss[0] = std::numeric_limits<float>::max() * .75f;
        b.tl[0] = b.ts[0] = b.sx[0] = b.tx[0] = b.sy[0] = b.ty[0] = 0;
        const auto e = pair(f, h, b, 0, -1, true);
        require(e.visits == 1 && e.partial.pixels != e.before.pixels,
                "postadvance guard was not exercised after a candidate direct write");
        groups += e.groups; visits += e.visits; ++cases;
    }
    current_case = "exact 64-square bottom guard before probe";
    {
        Half h = normal_half(0, 9, 0); h.y_start = 63; h.y_end = 64;
        pair(f, h, f.params(0), 0, 0, true); ++cases;
    }
    // Non-Plain dispatch must not silently enter the Plain-only chunk loop.
    m3g_float_rounding::plain = false;
    for (int align = 0; align < 8; ++align) {
        std::snprintf(label, sizeof label, "nonPlain dispatch alignment=%d", align); current_case = label;
        pair(f, normal_half(align, 17, 1), f.params(2), 1, 1); ++cases;
    }
    m3g_float_rounding::plain = true;
    for (int disposition = 0; disposition < 3; ++disposition) {
        std::snprintf(label, sizeof label, "actual A2 transaction disposition=%d", disposition); current_case = label;
        const auto scalar = a2_execute(f, false, disposition), chunk = a2_execute(f, true, disposition);
        require(scalar.result == chunk.result && scalar.after == chunk.after,
                "actual A2 scalar/chunk full pixels/depth/paint/transient endpoints differ");
        require(scalar.counters == chunk.counters, "actual A2 counter shapes differ");
        groups += chunk.groups; visits += chunk.visits; ++cases;
    }
    require(groups > 0 && visits > 0, "entire test matrix missed the candidate chunk path");
    std::printf("BATCH5_CHUNK_SAFETY cases=%d chunk_groups=%llu chunk_visits=%llu (coverage, not timing)\n",
                cases, (unsigned long long)groups, (unsigned long long)visits);
    current_case = "complete";
    return cases;
}
#endif // PIJAVA_BATCH5_CHUNK_SAFETY_INC
