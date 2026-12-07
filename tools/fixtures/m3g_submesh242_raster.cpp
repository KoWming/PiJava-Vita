// HOST ONLY. Real production m3g_submesh242/m3g_assembly242/m3g_lighting242
// headers; fake VM storage only.  The reference side is the real Java
// Triangle.fromVertAndTris compiled by tools/test_m3g_submesh242.py.
#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

struct Value {
    union { int32_t i; int ref; };
    static Value of_i(int32_t x) { Value v; v.i = x; return v; }
    static Value of_ref(int r) { Value v; v.ref = r; return v; }
};
static int32_t int_bits(uint32_t x) { int32_t v; std::memcpy(&v, &x, 4); return v; }
static int32_t f_bits(float f) { int32_t v; std::memcpy(&v, &f, 4); return v; }
static float bits_f(int32_t i) { float v; std::memcpy(&v, &i, 4); return v; }

struct ArrayStorage {
    std::string type;
    size_t length = 0;
    std::vector<int32_t> ints;
    std::vector<int16_t> shorts;
    ArrayStorage() = default;
    ArrayStorage(std::string t, size_t n) : type(std::move(t)), length(n) {
        if (type == "[S") shorts.assign(n + 8, 0x5a6b);
        else ints.assign(n + 8, int_bits(0x5a6bc7d8u));
    }
    size_t size() const { return length; }
    Value get(size_t n) const {
        if (n >= length) throw std::out_of_range("array get");
        return Value::of_i(type == "[S" ? shorts.at(n + 4) : ints.at(n + 4));
    }
    void set(size_t n, Value v) {
        if (n >= length) throw std::out_of_range("array set");
        if (type == "[S") shorts.at(n + 4) = int16_t(v.i);
        else ints.at(n + 4) = v.i;
    }
    int32_t* int_data() { return type == "[I" ? ints.data() + 4 : nullptr; }
    const int32_t* int_data() const { return type == "[I" ? ints.data() + 4 : nullptr; }
    int16_t* short_data() { return type == "[S" ? shorts.data() + 4 : nullptr; }
    const int16_t* short_data() const { return type == "[S" ? shorts.data() + 4 : nullptr; }
    bool read_floats(size_t n, float* out, size_t count) const {
        if (type != "[F" || n > length || count > length - n) return false;
        for (size_t k = 0; k < count; ++k) {
            int32_t bits = ints.at(n + 4 + k);
            std::memcpy(out + k, &bits, sizeof bits);
        }
        return true;
    }
    bool write_floats(size_t n, const float* in, size_t count) {
        if (type != "[F" || n > length || count > length - n) return false;
        for (size_t k = 0; k < count; ++k) {
            int32_t bits; std::memcpy(&bits, in + k, sizeof bits);
            ints.at(n + 4 + k) = bits;
        }
        return true;
    }
    bool canaries() const {
        for (size_t k = 0; k < 4; k++) {
            if (type == "[S") {
                if (shorts[k] != 0x5a6b || shorts[length + 4 + k] != 0x5a6b) return false;
            } else if (uint32_t(ints[k]) != 0x5a6bc7d8u ||
                       uint32_t(ints[length + 4 + k]) != 0x5a6bc7d8u) return false;
        }
        return true;
    }
};

struct Field { bool is_static = false; int owner = -1, slot = -1; std::string name, desc; };  // R40 field cache needs name/desc
struct Class { std::string name; std::vector<std::pair<int, int>> m3g_slots238; std::vector<Value> statics; std::vector<Field> fields; };  // empty: cache always revalidates via find_field
struct Obj {
    int cls = -1;
    std::vector<Value> fields;
    bool is_array = false;
    std::string array_desc;
    ArrayStorage elems;
};
struct Monitor { int depth = 0; int* owner = nullptr; };

static std::vector<Class> g_classes;
static std::map<std::string, int> g_class_index;
static std::vector<Obj> g_heap;
static std::map<std::pair<int, std::string>, Field> instance_fields;
static std::map<int, int> class_field_count;
static std::map<std::tuple<int, std::string, std::string>, Field> static_fields;
static std::map<int, Monitor> g_monitors;
static int& current_context() { static int ctx = 0; return ctx; }
static void log_line(const std::string&) {}
static int64_t paint_clock_us() { static int64_t n = 0; return ++n; }

#define VMS_CL(n) n
#define VMS_HEAP(n) n
#define VMS_EXEC(n) n

static Field* find_field(int cid, const char* n, const char* d) {
    auto sit = static_fields.find(std::make_tuple(cid, std::string(n), std::string(d)));
    if (sit != static_fields.end()) return &sit->second;
    auto key = std::make_pair(cid, std::string(n));
    auto it = instance_fields.find(key);
    if (it == instance_fields.end()) {
        int slot = class_field_count[cid]++;
        it = instance_fields.emplace(key, Field{false, cid, slot}).first;
    }
    return &it->second;
}

static bool g_m3g_texture238_enabled = true;
static bool g_m3g_span239_enabled = true;
static bool g_m3g_row240_enabled = true;
static bool g_m3g_mesh242_enabled = true;
static bool g_m3g_submesh242_enabled = true;
static bool g_m3g_half_fused_enabled = getenv("J2ME_M3G_HALF_FUSED") != nullptr;
static uint64_t g_m3g_texture238_calls = 0, g_m3g_texture238_units = 0;
static uint64_t g_m3g_texture238_mips = 0, g_m3g_texture238_declined = 0;
static uint64_t g_m3g_native_vectors = 0, g_m3g_native_vertices = 0;
static uint64_t g_m3g_native_matrices = 0;
static uint64_t g_m3g_native_backgrounds = 0, g_m3g_native_background_pixels = 0;
static uint64_t g_m3g_native_sorts = 0;
static uint64_t g_m3g_native_triangles = 0;
static uint64_t g_m3g_native_pixels = 0;
static uint64_t g_m3g_fallback_aa = 0, g_m3g_fallback_dither = 0;
static uint64_t g_m3g_fallback_fog = 0, g_m3g_fallback_mip = 0;
struct Method { int class_id = -1; };
static Method* find_method(int, const char*, const char*, bool) { return nullptr; }
template <class T> static T java_fp_integer(double v) {
    if (std::isnan(v)) return T(0);
    if (v >= double(std::numeric_limits<T>::max())) return std::numeric_limits<T>::max();
    if (v <= double(std::numeric_limits<T>::min())) return std::numeric_limits<T>::min();
    return T(v);
}

#include "m3g_native.h"
#include "m3g_texture238.h"
#include "m3g_span239.h"
#include "m3g_row240.h"
#include "m3g_submesh242.h"

static std::string root = "javax/microedition/m3g/";
static int newclass(const std::string& name) {
    auto it = g_class_index.find(name);
    if (it != g_class_index.end()) return it->second;
    int id = int(g_classes.size());
    g_class_index[name] = id;
    Class c;
    c.name = name;
    g_classes.push_back(c);
    return id;
}
static int newobject(const std::string& cls) {
    int cid = newclass(cls);
    Obj o;
    o.cls = cid;
    g_heap.push_back(std::move(o));
    return int(g_heap.size() - 1);
}
static int newarray(const std::string& type, size_t n) {
    Obj o;
    o.cls = -1;
    o.is_array = true;
    o.array_desc = type;
    o.elems = ArrayStorage(type, n);
    g_heap.push_back(std::move(o));
    return int(g_heap.size() - 1);
}
static ArrayStorage& arr(int ref) { return g_heap[ref].elems; }
static void put(int obj, const std::string& n, int32_t v) {
    int cid = g_heap[obj].cls;
    auto key = std::make_pair(cid, n);
    auto it = instance_fields.find(key);
    if (it == instance_fields.end()) {
        int slot = class_field_count[cid]++;
        it = instance_fields.emplace(key, Field{false, cid, slot}).first;
    }
    auto& f = g_heap[obj].fields;
    if (f.size() <= size_t(it->second.slot)) f.resize(size_t(it->second.slot) + 1);
    f[size_t(it->second.slot)] = Value::of_i(v);
}
static void bind(int cid, const std::string& n, const std::string& d, int32_t v) {
    auto key = std::make_tuple(cid, n, d);
    auto it = static_fields.find(key);
    if (it == static_fields.end()) {
        int slot = int(g_classes[cid].statics.size());
        g_classes[cid].statics.push_back(Value::of_i(v));
        static_fields[key] = {true, cid, slot};
    } else {
        g_classes[cid].statics[it->second.slot] = Value::of_i(v);
    }
}
static void bindref(int cid, const std::string& n, const std::string& d, int ref) {
    bind(cid, n, d, ref);
}

struct Reader {
    std::ifstream in;
    explicit Reader(const std::string& path) : in(path, std::ios::binary) {
        if (!in) throw std::runtime_error("open input");
    }
    uint32_t u() {
        unsigned char b[4];
        in.read(reinterpret_cast<char*>(b), 4);
        if (!in) throw std::runtime_error("truncated input at " + std::to_string((long long)in.tellg()));
        return uint32_t(b[0]) << 24 | uint32_t(b[1]) << 16 | uint32_t(b[2]) << 8 | b[3];
    }
    int32_t i() { return int_bits(u()); }
    float f() { return bits_f(i()); }
    uint8_t b() {
        char c;
        in.read(&c, 1);
        if (!in) throw std::runtime_error("truncated input");
        return uint8_t(c);
    }
    long long tell() { return (long long)in.tellg(); }
    int16_t s() {
        unsigned char b[2];
        in.read(reinterpret_cast<char*>(b), 2);
        if (!in) throw std::runtime_error("truncated input at " + std::to_string((long long)in.tellg()));
        return int16_t(uint16_t(b[0]) << 8 | b[1]);
    }
    std::string str() {
        int len = b() << 8 | b();
        std::string s(size_t(len), '\0');
        in.read(&s[0], len);
        if (!in) throw std::runtime_error("name input");
        return s;
    }
};
struct Writer {
    std::ofstream out;
    explicit Writer(const std::string& p) : out(p, std::ios::binary) {}
    void u(uint32_t v) { for (int s = 24; s >= 0; s -= 8) out.put(char((v >> s) & 255)); }
    void b(uint8_t v) { out.put(char(v)); }
    void h(uint16_t v) { out.put(char((v >> 8) & 255)); out.put(char(v & 255)); }
    void f(float v) { u(uint32_t(f_bits(v))); }
};

static int gfx = 0, triCid = 0;
static int vert = 0, texc = 0, material = 0, eye = 0, norm = 0, matrix = 0;
static int lightsVec = 0, m3gvec = 0, lp = 0, ld = 0, tris = 0, renderable = 0;
static int vb = 0, poolFieldRef = 0;
static std::vector<int> poolRefs;
static int units = 0;

static int mkfloatarray(size_t n) { return newarray("[F", n); }
static void setf(int ref, size_t i, float v) { arr(ref).set(i, Value::of_i(f_bits(v))); }
static int mkobjarray(const std::string& type, size_t n) { return newarray(type, n); }


static void reset() {
    g_classes.clear();
    g_class_index.clear();
    g_heap.clear();
    g_heap.push_back(Obj{});
    instance_fields.clear();
    class_field_count.clear();
    static_fields.clear();
    poolRefs.clear();
    g_m3g_texture238_calls = g_m3g_texture238_units = g_m3g_texture238_mips =
        g_m3g_texture238_declined = 0;
    g_m3g_native_vectors = g_m3g_native_vertices = g_m3g_native_matrices = 0;
    g_m3g_native_backgrounds = g_m3g_native_background_pixels = g_m3g_native_sorts = 0;
    g_m3g_native_triangles = 0;
    gfx = newobject(root + "Graphics3D");
    triCid = newclass(root + "Triangle");
    newclass(root + "Material");
    newclass(root + "VertexBuffer");
    newclass(root + "VertexArray");
    newclass(root + "Transform");
    newclass(root + "M3GVector");
    newclass(root + "Light");
    newclass("java/util/Vector");
}

// ---------------------------------------------------------------------------
// A2 raster gate adapter.  Reads the scene the Java oracle also reads, builds
// the same Graphics3D state in the fake VM, calls production
// m3g_submesh242::raster() and writes the resulting buffers + 21 transients.
// ---------------------------------------------------------------------------
namespace {
struct Meta {
    int canvasW, canvasH, originX, originY, viewx, viewy, vieww, viewh;
    int clipL, clipR, clipT, clipB, hints, currAlpha, depthEnabled;
    float nearV, farV;
    int depthTest, depthWrite, colorWrite, blending, alphaBits, unitsBits, factorBits;
    int fogPresent, fogMode, fogColor, fogNearBits, fogFarBits, fogDensityBits;
    int perspective, units, hasTexture, vertexColors, defColor, triCount;
};

static int unit_holder(const char* holder, const char* obj_cls, const char* desc, const char* const* names, int n) {
    for (int i = 0; i < n; ++i) {
        int obj = newobject(obj_cls);
        bindref(newclass(holder), names[i], desc, obj);
    }
    return 0;
}

static void make_singletons() {
    const char* cn[] = {"ALPHA", "ALPHA_ADD", "MODULATE", "MODULATE_X2", "PASSTHROUGH"};
    const char* tn[] = {"NO_UNIT", "SINGLE_UNIT", "MULTI_UNIT"};
    const char* wn[] = {"POT_REPEAT", "CLAMP", "NPOT_REPEAT"};
    const char* fn[] = {"NEAREST", "BILINEAR"};
    const char* mn[] = {"NEAREST", "LINEAR"};
    const char* bn[] = {"PASSTHROUGH", "REPLACE_ALPHA", "ADD_RGB", "ADD_RGBA", "ALPHA_MUL",
                        "BLEND_RGBA", "BLEND_RGB", "DECAL_RGBA", "MODULATE_RGBA", "MODULATE_RGB"};
    unit_holder("javax/microedition/m3g/Graphics3DPipelines$CompositingBlenders", "javax/microedition/m3g/Graphics3DPipelines$CompositingBlender",
                "Ljavax/microedition/m3g/Graphics3DPipelines$CompositingBlender;", cn, 5);
    unit_holder("javax/microedition/m3g/Graphics3D$TexturingModes", "javax/microedition/m3g/Graphics3D$TexturingMode",
                "Ljavax/microedition/m3g/Graphics3D$TexturingMode;", tn, 3);
    unit_holder("javax/microedition/m3g/Graphics3DPipelines$TextureWrappers", "javax/microedition/m3g/Graphics3DPipelines$TextureWrapper",
                "Ljavax/microedition/m3g/Graphics3DPipelines$TextureWrapper;", wn, 3);
    unit_holder("javax/microedition/m3g/Graphics3D$TextureFilters", "javax/microedition/m3g/Graphics3D$TextureFilter",
                "Ljavax/microedition/m3g/Graphics3D$TextureFilter;", fn, 2);
    unit_holder("javax/microedition/m3g/Graphics3DPipelines$MipmapModes", "javax/microedition/m3g/Graphics3DPipelines$MipmapMode",
                "Ljavax/microedition/m3g/Graphics3DPipelines$MipmapMode;", mn, 2);
    unit_holder("javax/microedition/m3g/Graphics3DPipelines$TextureBlenders", "javax/microedition/m3g/Graphics3DPipelines$TextureBlender",
                "Ljavax/microedition/m3g/Graphics3DPipelines$TextureBlender;", bn, 10);
}

static int holder_ref(const char* holder, const char* name, const char* desc) {
    int cid = newclass(holder);
    Field* f = find_field(cid, name, desc);
    return f && f->is_static ? g_classes[cid].statics[size_t(f->slot)].ref : 0;
}

static int mkfloats(const std::vector<float>& v) {
    int ref = newarray("[F", v.size());
    for (size_t i = 0; i < v.size(); ++i) arr(ref).set(i, Value::of_i(f_bits(v[i])));
    return ref;
}
static void set_objarray(int ref, size_t i, int obj) { arr(ref).set(i, Value::of_ref(obj)); }

static void write_snapshot(Writer& w, int gfx, int gfxCid, int units, bool accepted, bool canaries) {
    int rlen = 0, dlen = 0;
    (void)m3g_ref(gfx, "rasterData", "[I");
    Value* rv = nullptr;
    rv = m3g_field(gfx, "rasterData", "[I");
    ArrayStorage* ra = rv ? m3g_array(rv->ref, "[I", 0) : nullptr;
    Value* dv = m3g_field(gfx, "depthBuffer", "[S");
    ArrayStorage* da = dv ? m3g_array(dv->ref, "[S", 0) : nullptr;
    if (ra) rlen = int(ra->size());
    if (da) dlen = int(da->size());
    w.u(uint32_t(accepted ? 1 : 0));
    w.u(uint32_t(canaries ? 1 : 0));
    w.u(uint32_t(rlen));
    for (int i = 0; i < rlen; ++i) w.u(uint32_t(ra->get(size_t(i)).i));
    w.u(uint32_t(dlen));
    for (int i = 0; i < dlen; ++i) w.h(uint16_t(da->get(size_t(i)).i));
    Value* p = m3g_texture238::stat(gfxCid, 1, "paintPixel", "I");
    w.u(uint32_t(p ? p->i : 0));
    const char* dn[] = {"deltaA", "deltaR", "deltaG", "deltaB"};
    for (const char* n : dn) { int v = 0; m3g_int(gfx, n, "I", v); w.u(uint32_t(v)); }
    const char* an[] = {"curS", "curT"};
    for (int a = 0; a < 2; ++a) {
        Value* s = m3g_texture238::stat(gfxCid, 4 + a, an[a], "[F");
        ArrayStorage* arr4 = s ? m3g_array(s->ref, "[F", 4) : nullptr;
        for (int u = 0; u < 4; ++u) w.f(arr4 ? bits_f(arr4->get(size_t(u)).i) : 0.0f);
    }
    const char* ln[] = {"sL", "tL"};
    for (const char* n : ln) {
        Value* s = m3g_field(gfx, n, "[F");
        ArrayStorage* arr4 = s ? m3g_array(s->ref, "[F", 4) : nullptr;
        for (int u = 0; u < 4; ++u) w.f(arr4 ? bits_f(arr4->get(size_t(u)).i) : 0.0f);
    }
    (void)units;
}

}

int main(int argc, char** argv) {
    if (argc < 3) { std::cerr << "usage: fixture inputs.bin out.bin\n"; return 2; }
    Reader in(argv[1]);
    Writer out(argv[2]);
    if (in.u() != 0x4D335232u) { std::cerr << "bad magic\n"; return 2; }
    const int cases = int(in.i());
    out.u(0x4D335232u); out.u(uint32_t(cases));
    for (int ci = 0; ci < cases; ++ci) {
        reset();
        make_singletons();
        int gfxCid = newclass(root + "Graphics3D");
        std::string name = in.str();

        Meta m{};
        m.canvasW = in.i(); m.canvasH = in.i(); m.originX = in.i(); m.originY = in.i();
        m.viewx = in.i(); m.viewy = in.i(); m.clipL = in.i(); m.clipR = in.i();
        m.clipT = in.i(); m.clipB = in.i(); m.hints = in.i(); m.currAlpha = in.i();
        m.depthEnabled = in.i(); m.nearV = in.f(); m.farV = in.f();
        m.depthTest = in.i(); m.depthWrite = in.i(); m.colorWrite = in.i(); m.blending = in.i();
        m.alphaBits = in.i(); m.unitsBits = in.i(); m.factorBits = in.i();
        m.fogPresent = in.i(); m.fogMode = in.i(); m.fogColor = in.i();
        m.fogNearBits = in.i(); m.fogFarBits = in.i(); m.fogDensityBits = in.i();
        m.perspective = in.i(); m.units = in.i(); m.hasTexture = in.i(); m.vertexColors = in.i();
        m.defColor = in.i(); m.triCount = in.i();
        m.vieww = in.i(); m.viewh = in.i();

        put(gfx, "hints", m.hints);
        put(gfx, "depthEnabled", m.depthEnabled);
        put(gfx, "canvasWidth", m.canvasW); put(gfx, "canvasHeight", m.canvasH);
        put(gfx, "originX", m.originX); put(gfx, "originY", m.originY);
        put(gfx, "viewx", m.viewx); put(gfx, "viewy", m.viewy);
        put(gfx, "viewClipL", m.clipL); put(gfx, "viewClipR", m.clipR);
        put(gfx, "viewClipT", m.clipT); put(gfx, "viewClipB", m.clipB);
        put(gfx, "currAlphaFactor", m.currAlpha);
        put(gfx, "near", f_bits(m.nearV)); put(gfx, "far", f_bits(m.farV));

        int cm = newobject(root + "CompositingMode");
        put(cm, "depthTest", m.depthTest); put(cm, "depthWrite", m.depthWrite);
        put(cm, "colorWrite", m.colorWrite); put(cm, "alphaWrite", 1); put(cm, "blending", m.blending);
        put(cm, "alphaThreshold", m.alphaBits);
        put(cm, "depthOffsetUnits", m.unitsBits); put(cm, "depthOffsetFactor", m.factorBits);

        int fogRef = 0;
        if (m.fogPresent) {
            fogRef = newobject(root + "Fog");
            put(fogRef, "near", m.fogNearBits); put(fogRef, "far", m.fogFarBits);
            put(fogRef, "density", m.fogDensityBits);
            put(fogRef, "mode", m.fogMode); put(fogRef, "color", m.fogColor);
        }
        int app = newobject(root + "Appearance");
        put(app, "fog", fogRef); put(app, "compositingMode", cm);
        put(gfx, "defaultCompositing", cm);

        int vb = newobject(root + "VertexBuffer");
        put(vb, "defaultColor", m.defColor);

        // Triangle pool: NDC vertices, inverse W, texture coords, colours.
        int poolRef = newarray("[Ljavax/microedition/m3g/Triangle;", size_t(m.triCount > 0 ? m.triCount : 1));
        for (int t = 0; t < m.triCount; ++t) {
            int tri = newobject(root + "Triangle");
            std::vector<float> v(12);
            for (float& f : v) f = in.f();
            std::vector<float> iw(3);
            for (float& f : iw) f = in.f();
            int vref = mkfloats(v);
            int iwref = mkfloats(iw);
            put(tri, "v", vref); put(tri, "invW", iwref);
            int tarr = newarray("[[F", size_t(m.units > 0 ? m.units : 1));
            for (int u = 0; u < m.units; ++u) {
                std::vector<float> uv(6);
                for (float& f : uv) f = in.f();
                set_objarray(tarr, size_t(u), mkfloats(uv));
            }
            put(tri, "t", tarr);
            std::vector<int> cols(3);
            for (int& c : cols) c = in.i();
            int cref = newarray("[I", 3);
            for (int i = 0; i < 3; ++i) arr(cref).set(size_t(i), Value::of_i(cols[size_t(i)]));
            put(tri, "colors", cref);
            put(tri, "hasVertexColors", m.vertexColors);
            put(tri, "sortZ", f_bits(0.0f));
            set_objarray(poolRef, size_t(t), tri);
        }
        bindref(triCid, "result", "[Ljavax/microedition/m3g/Triangle;", poolRef);

        // Texture units.
        int texRef = newarray("[Ljavax/microedition/m3g/Texture2D;", 4);
        int wrapRef = newarray("[Ljavax/microedition/m3g/Graphics3DPipelines$TextureWrapper;", 4);
        int filtRef = newarray("[Ljavax/microedition/m3g/Graphics3D$TextureFilter;", 4);
        int mipRef = newarray("[Ljavax/microedition/m3g/Graphics3DPipelines$MipmapMode;", 4);
        int blendRef = newarray("[Ljavax/microedition/m3g/Graphics3DPipelines$TextureBlender;", 4);
        int rsRef = newarray("[Z", 4); int rtRef = newarray("[Z", 4);
        const char* wrapNames[] = {"POT_REPEAT", "CLAMP", "NPOT_REPEAT"};
        const char* filtNames[] = {"NEAREST", "BILINEAR"};
        const char* mipNames[] = {"NEAREST", "LINEAR"};
        const char* blendNames[] = {"PASSTHROUGH", "REPLACE_ALPHA", "ADD_RGB", "ADD_RGBA", "ALPHA_MUL",
                                    "BLEND_RGBA", "BLEND_RGB", "DECAL_RGBA", "MODULATE_RGBA", "MODULATE_RGB"};
        for (int u = 0; u < m.units; ++u) {
            int mipKind = in.i(), filterKind = in.i(), wrapKind = in.i(); in.i();
            int blendKind = in.i(); in.i(); int blendColor = in.i(); int mipCount = in.i();
            int tex = newobject(root + "Texture2D");
            int levels = newarray("[Ljavax/microedition/m3g/Image2D;", size_t(mipCount > 0 ? mipCount : 1));
            for (int l = 0; l < mipCount; ++l) {
                int iw = in.i(), ih = in.i();
                int im = newobject(root + "Image2D");
                put(im, "width", iw); put(im, "height", ih);
                int shift = iw > 0 ? 31 - __builtin_clz((unsigned)iw) : 0;
                put(im, "widthShift", shift);
                put(im, "isPOT", (iw & (iw - 1)) == 0 && (ih & (ih - 1)) == 0);
                int prefs = newarray("[I", size_t(iw) * size_t(ih));
                for (int p = 0; p < iw * ih; ++p) arr(prefs).set(size_t(p), Value::of_i(in.i()));
                put(im, "image", prefs);
                set_objarray(levels, size_t(l), im);
            }
            put(tex, "texImage", arr(levels).get(0).ref);
            put(tex, "mipmaps", levels);
            put(tex, "blendColor", blendColor);
            // Actual Texture2D state consumed by _drawTriangle's mip guard.
            put(tex, "levelFilter", mipKind == 0 ? 208 : mipKind == 1 ? 210 : 209);
            set_objarray(texRef, size_t(u), tex);
            set_objarray(wrapRef, size_t(u), holder_ref("javax/microedition/m3g/Graphics3DPipelines$TextureWrappers",
                                                        wrapNames[wrapKind], "Ljavax/microedition/m3g/Graphics3DPipelines$TextureWrapper;"));
            set_objarray(filtRef, size_t(u), holder_ref("javax/microedition/m3g/Graphics3D$TextureFilters",
                                                        filtNames[filterKind], "Ljavax/microedition/m3g/Graphics3D$TextureFilter;"));
            set_objarray(mipRef, size_t(u), mipKind == 0 ? 0 :
                holder_ref("javax/microedition/m3g/Graphics3DPipelines$MipmapModes",
                           mipNames[mipKind - 1], "Ljavax/microedition/m3g/Graphics3DPipelines$MipmapMode;"));
            set_objarray(blendRef, size_t(u), holder_ref("javax/microedition/m3g/Graphics3DPipelines$TextureBlenders",
                                                         blendNames[blendKind], "Ljavax/microedition/m3g/Graphics3DPipelines$TextureBlender;"));
            arr(rsRef).set(size_t(u), Value::of_i(wrapKind == 0));
            arr(rtRef).set(size_t(u), Value::of_i(wrapKind == 0));
        }
        bindref(gfxCid, "ACTIVE_TEXTURE_UNITS", "B", m.units);
        bindref(gfxCid, "textures", "[Ljavax/microedition/m3g/Texture2D;", texRef);
        bindref(gfxCid, "texWrappers", "[Ljavax/microedition/m3g/Graphics3DPipelines$TextureWrapper;", wrapRef);
        bindref(gfxCid, "texFilter", "[Ljavax/microedition/m3g/Graphics3D$TextureFilter;", filtRef);
        bindref(gfxCid, "mipModes", "[Ljavax/microedition/m3g/Graphics3DPipelines$MipmapMode;", mipRef);
        bindref(gfxCid, "texBlenders", "[Ljavax/microedition/m3g/Graphics3DPipelines$TextureBlender;", blendRef);
        bindref(gfxCid, "texRepeatS", "[Z", rsRef);
        bindref(gfxCid, "texRepeatT", "[Z", rtRef);

        // Transient seeds.
        const char* arrNames[] = {"sL", "tL", "dsL_dy", "dtL_dy", "curS", "curT",
                                  "stepS", "stepT", "sStepX", "tStepX", "sStepY", "tStepY"};
        for (int a = 0; a < 12; ++a) {
            int len = in.i();
            std::vector<float> values(size_t(len), 0.0f);
            for (float& f : values) f = in.f();
            int ref = mkfloats(values);
            if (a < 4) put(gfx, arrNames[a], ref);
            else bindref(gfxCid, arrNames[a], "[F", ref);
        }
        const int dwx = in.i(), dwy = in.i();
        bindref(gfxCid, "dwdx", "F", dwx);
        bindref(gfxCid, "dwdy", "F", dwy);
        // aStepX..bStepY
        const char* stepNames[] = {"aStepX", "rStepX", "gStepX", "bStepX",
                                   "aStepY", "rStepY", "gStepY", "bStepY"};
        for (const char* n : stepNames) put(gfx, n, in.i());
        for (const char* n : {"deltaA", "deltaR", "deltaG", "deltaB"}) put(gfx, n, in.i());
        int paint = in.i();
        bindref(gfxCid, "paintPixel", "I", paint);

        int rlen = in.i();
        int rasterRef = newarray("[I", size_t(rlen));
        for (int i = 0; i < rlen; ++i) arr(rasterRef).set(size_t(i), Value::of_i(in.i()));
        put(gfx, "rasterData", rasterRef);
        int dlen = in.i();
        int depthRef = newarray("[S", size_t(dlen));
        for (int i = 0; i < dlen; ++i) arr(depthRef).set(size_t(i), Value::of_i(in.s()));
        put(gfx, "depthBuffer", depthRef);

        int trRef = newobject(root + "Transform");
        std::vector<float> mtx(16);
        for (float& f : mtx) f = in.f();
        put(trRef, "matrix", mkfloats(mtx));
        int invLen = in.i();
        std::vector<float> inv(size_t(invLen), 0.0f);
        for (float& f : inv) f = in.f();
        bindref(gfxCid, "INV_SPAN_TABLE", "[F", mkfloats(inv));
        put(gfx, "tr", trRef);
        // Actual _submesh242 bridge argument is texVerts ([[F), not trRef.
        // Its elements are already consumed by A1, but the A2 contract must
        // never accidentally interpret this array object as a Transform.
        int texCoordsRef = newarray("[[F", size_t(std::max(1, m.units)));

        // compBlender / texMode singleton fields.
        const int compIdx = m.blending == 64 ? 0 : m.blending == 65 ? 1 : m.blending == 66 ? 2 : m.blending == 67 ? 3 : 4;
        const int texIdx = m.units == 0 ? 0 : m.units == 1 ? 1 : 2;
        const char* compNames[] = {"ALPHA", "ALPHA_ADD", "MODULATE", "MODULATE_X2", "PASSTHROUGH"};
        const char* texNames[] = {"NO_UNIT", "SINGLE_UNIT", "MULTI_UNIT"};
        put(gfx, "compBlender", holder_ref("javax/microedition/m3g/Graphics3DPipelines$CompositingBlenders",
                                           compNames[compIdx], "Ljavax/microedition/m3g/Graphics3DPipelines$CompositingBlender;"));
        put(gfx, "texMode", holder_ref("javax/microedition/m3g/Graphics3D$TexturingModes",
                                       texNames[texIdx], "Ljavax/microedition/m3g/Graphics3D$TexturingMode;"));

        if (triCid == gfxCid) throw std::runtime_error("fixture hid distinct class owners");
        if (!m.fogPresent && !(m.hints & 4) && m.hasTexture) {
            // Execute the actual primitive selector: mip rejection must occur
            // before writes.  Java's _drawTriangle(false) oracle is legitimate
            // for these scenes, not a blanket disabled-native assumption.
            std::vector<int32_t> before;
            for (int i = 0; i < rlen; ++i) before.push_back(arr(rasterRef).get(size_t(i)).i);
            const uint64_t mipBefore = g_m3g_fallback_mip;
            if (m3g_draw_triangle(gfx, arr(poolRef).get(0).ref, app, m.defColor,
                                  m.vertexColors != 0, true, m.perspective != 0) ||
                g_m3g_fallback_mip != mipBefore + 1)
                throw std::runtime_error("mip scene did not exercise original pre-write decline");
            for (int i = 0; i < rlen; ++i)
                if (arr(rasterRef).get(size_t(i)).i != before[size_t(i)])
                    throw std::runtime_error("original mip rejection wrote pixels");
            // BASE_LEVEL must stay outside the batch: its primitive uses a
            // different pixel-center convention.  Unsupported modes stay out.
            std::vector<int> savedLevels;
            for (int u = 0; u < m.units; ++u) {
                const int tex = arr(texRef).get(size_t(u)).ref;
                savedLevels.push_back(m3g_field(tex, "levelFilter", "I")->i);
                put(tex, "levelFilter", 208);
            }
            if (m3g_submesh242::triangle_uses_half(gfx, true, m.units, 0, 0) ||
                m3g_submesh242::triangle_uses_half(gfx, false, 0, 0, 0))
                throw std::runtime_error("BASE_LEVEL/no-texture selector was expanded");
            put(arr(texRef).get(0).ref, "levelFilter", 211);
            if (m3g_submesh242::triangle_uses_half(gfx, true, m.units, 0, 0))
                throw std::runtime_error("unknown mip selector was expanded");
            for (int u = 0; u < m.units; ++u)
                put(arr(texRef).get(size_t(u)).ref, "levelFilter", savedLevels[size_t(u)]);
            std::cout << "SELECTOR_PROOF " << name << " mip_decline=1 base_excluded=1\n";
        }
        bool accepted = m3g_submesh242::raster(triCid, gfx, app, texCoordsRef, vb, &arr(poolRef), m.triCount,
                                               m.hasTexture != 0, m.perspective != 0, m.units, m.defColor);
        bool canaries = arr(rasterRef).canaries() && arr(depthRef).canaries();

        // Decline/atomicity probes.  Both must return false and leave every
        // pixel, depth value and Java transient exactly as they were.
        int decline1 = 0, clean1 = 0, decline2 = 0, clean2 = 0;
        if (accepted) {
            std::vector<int32_t> pxb, depb;
            for (size_t i = 0; i < size_t(rlen); ++i) pxb.push_back(arr(rasterRef).get(i).i);
            for (size_t i = 0; i < size_t(dlen); ++i) depb.push_back(arr(depthRef).get(i).i);
            auto paint_val = [&]() -> int64_t {
                Value* v = m3g_texture238::stat(gfxCid, 1, "paintPixel", "I");
                return v ? (int64_t)v->i : 0;
            };
            auto field_i = [&](int obj, const char* n) -> int64_t {
                Value* f = m3g_field(obj, n, "I");
                return f ? (int64_t)f->i : 0;
            };
            auto arr_i = [&](int obj, const char* n, int u) -> int64_t {
                Value* f = m3g_field(obj, n, "[F");
                ArrayStorage* a = f ? m3g_array(f->ref, "[F", size_t(u + 1)) : nullptr;
                return a ? (int64_t)uint32_t(a->get(size_t(u)).i) : 0;
            };
            auto stat_arr_i = [&](int key, const char* n, int u) -> int64_t {
                Value* f = m3g_texture238::stat(gfxCid, key, n, "[F");
                ArrayStorage* a = f ? m3g_array(f->ref, "[F", size_t(u + 1)) : nullptr;
                return a ? (int64_t)uint32_t(a->get(size_t(u)).i) : 0;
            };
            int64_t tsb[32]; int tn = 0;
            auto snap_ts = [&]() {
                tn = 0;
                tsb[tn++] = paint_val();
                tsb[tn++] = field_i(gfx, "deltaA"); tsb[tn++] = field_i(gfx, "deltaR");
                tsb[tn++] = field_i(gfx, "deltaG"); tsb[tn++] = field_i(gfx, "deltaB");
                for (int u = 0; u < 4; ++u) tsb[tn++] = stat_arr_i(4, "curS", u);
                for (int u = 0; u < 4; ++u) tsb[tn++] = stat_arr_i(5, "curT", u);
                for (int u = 0; u < 4; ++u) tsb[tn++] = arr_i(gfx, "sL", u);
                for (int u = 0; u < 4; ++u) tsb[tn++] = arr_i(gfx, "tL", u);
            };
            auto cmp_ts = [&]() {
                int64_t now[32]; int n2 = 0;
                now[n2++] = paint_val();
                now[n2++] = field_i(gfx, "deltaA"); now[n2++] = field_i(gfx, "deltaR");
                now[n2++] = field_i(gfx, "deltaG"); now[n2++] = field_i(gfx, "deltaB");
                for (int u = 0; u < 4; ++u) now[n2++] = stat_arr_i(4, "curS", u);
                for (int u = 0; u < 4; ++u) now[n2++] = stat_arr_i(5, "curT", u);
                for (int u = 0; u < 4; ++u) now[n2++] = arr_i(gfx, "sL", u);
                for (int u = 0; u < 4; ++u) now[n2++] = arr_i(gfx, "tL", u);
                if (n2 != tn) return false;
                for (int i = 0; i < tn; ++i) if (now[i] != tsb[i]) return false;
                return true;
            };
            snap_ts();
            // 1) colour writes off: raster() declines before touching anything.
            put(cm, "colorWrite", 0);
            decline1 = !m3g_submesh242::raster(triCid, gfx, app, texCoordsRef, vb, &arr(poolRef), m.triCount,
                                              m.hasTexture != 0, m.perspective != 0, m.units, m.defColor);
            clean1 = decline1;
            for (size_t i = 0; i < size_t(rlen); ++i) if (arr(rasterRef).get(i).i != pxb[i]) clean1 = 0;
            for (size_t i = 0; i < size_t(dlen); ++i) if (arr(depthRef).get(i).i != depb[i]) clean1 = 0;
            if (!cmp_ts()) clean1 = 0;
            put(cm, "colorWrite", 1);
            // 2) a valid plan whose draw_half must fail: null texture wrapper.
            if (m.units > 0) {
                int saved = arr(wrapRef).get(0).ref;
                set_objarray(wrapRef, 0, 0);
                decline2 = !m3g_submesh242::raster(triCid, gfx, app, texCoordsRef, vb, &arr(poolRef), m.triCount,
                                                  m.hasTexture != 0, m.perspective != 0, m.units, m.defColor);
                clean2 = decline2;
                for (size_t i = 0; i < size_t(rlen); ++i) if (arr(rasterRef).get(i).i != pxb[i]) clean2 = 0;
                for (size_t i = 0; i < size_t(dlen); ++i) if (arr(depthRef).get(i).i != depb[i]) clean2 = 0;
                if (!cmp_ts()) clean2 = 0;
                set_objarray(wrapRef, 0, saved);
            } else { decline2 = 1; clean2 = 1; }
        }
        write_snapshot(out, gfx, gfxCid, m.units, accepted, canaries);
        out.u(uint32_t(decline1)); out.u(uint32_t(clean1));
        out.u(uint32_t(decline2)); out.u(uint32_t(clean2));
        std::cout << "NATIVE_CASE " << name << " accepted=" << (accepted ? 1 : 0) << "\n";
    }
    std::cout << "FUSED enabled=" << (g_m3g_half_fused_enabled ? 1 : 0)
              << " halves=" << m3g_row240::m3g_half_fused::halves
              << " fallbacks=" << m3g_row240::m3g_half_fused::fallbacks
              << " batch_fallbacks=" << m3g_row240::m3g_half_fused::batch_fallbacks
              << " declines=" << m3g_row240::m3g_half_fused::declines
              << " span_slots=" << m3g_row240::m3g_half_fused::span_slots
              << " commit_slots=" << m3g_row240::m3g_half_fused::commit_slots << "\n";
    return 0;
}
