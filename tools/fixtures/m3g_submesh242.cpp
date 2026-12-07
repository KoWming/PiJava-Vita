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
static bool g_m3g_mesh242_enabled = true;
static bool g_m3g_submesh242_enabled = true;
static bool g_m3g_half_fused_enabled = false;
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
        if (!in) throw std::runtime_error("truncated input");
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

static int make_vertexarray(int n, int comps, int type, const std::vector<int32_t>& values) {
    int va = newobject(root + "VertexArray");
    put(va, "numVertices", n);
    put(va, "numComponents", comps);
    put(va, "componentType", type);
    if (type == 1) {
        int aref = newarray("[B", size_t(n) * comps);
        for (size_t i = 0; i < values.size(); ++i) arr(aref).set(i, Value::of_i(values[i]));
        put(va, "vertArrayByteSize", aref);
        put(va, "vertArrayShortSize", 0);
    } else {
        int aref = newarray("[S", size_t(n) * comps);
        for (size_t i = 0; i < values.size(); ++i) arr(aref).set(i, Value::of_i(values[i]));
        put(va, "vertArrayByteSize", 0);
        put(va, "vertArrayShortSize", aref);
    }
    return va;
}

static void make_pool(int totalTris, bool shortPool, bool sentinel) {
    int poolSize = shortPool ? std::max(0, totalTris * 2 - 1) : totalTris * 2;
    poolFieldRef = newarray("[Ljavax/microedition/m3g/Triangle;", size_t(poolSize));
    for (int i = 0; i < poolSize; ++i) {
        int t = newobject(root + "Triangle");
        int v = mkfloatarray(12), iw = mkfloatarray(3), cs = newarray("[I", 3);
        int ts = newarray("[[F", size_t(units));
        for (int u = 0; u < units; ++u) {
            int a = mkfloatarray(6);
            for (int j = 0; j < 6; ++j) setf(a, size_t(j), sentinel ? 7.25f : 0.0f);
            arr(ts).set(size_t(u), Value::of_ref(a));
        }
        for (int j = 0; j < 12; ++j) setf(v, size_t(j), sentinel ? 1234.5f : 0.0f);
        for (int j = 0; j < 3; ++j) setf(iw, size_t(j), sentinel ? 42.0f : 1.0f);
        for (int j = 0; j < 3; ++j) arr(cs).set(size_t(j), Value::of_i(sentinel ? 0x11223344 : 0));
        put(t, "v", v);
        put(t, "invW", iw);
        put(t, "t", ts);
        put(t, "colors", cs);
        put(t, "sortZ", f_bits(sentinel ? 99.0f : 0.0f));
        put(t, "hasVertexColors", sentinel ? 1 : 0);
        put(t, "edgeABBoundary", sentinel ? 1 : 0);
        put(t, "edgeBCBoundary", sentinel ? 1 : 0);
        put(t, "edgeCABoundary", sentinel ? 1 : 0);
        arr(poolFieldRef).set(size_t(i), Value::of_ref(t));
        poolRefs.push_back(t);
    }
    bindref(triCid, "result", "[Ljavax/microedition/m3g/Triangle;", poolFieldRef);
}

static std::vector<uint32_t> pool_state() {
    std::vector<uint32_t> w;
    for (int t : poolRefs) {
        auto* v = m3g_array(m3g_ref(t, "v", "[F"), "[F", 12);
        auto* iw = m3g_array(m3g_ref(t, "invW", "[F"), "[F", 3);
        auto* ts = m3g_array(m3g_ref(t, "t", "[[F"), "[[F", size_t(units));
        auto* cs = m3g_array(m3g_ref(t, "colors", "[I"), "[I", 3);
        for (int j = 0; j < 12; ++j) w.push_back(uint32_t(v->get(size_t(j)).i));
        for (int j = 0; j < 3; ++j) w.push_back(uint32_t(iw->get(size_t(j)).i));
        for (int u = 0; u < units; ++u) {
            auto* a = m3g_array(ts->get(size_t(u)).ref, "[F", 6);
            for (int j = 0; j < 6; ++j) w.push_back(uint32_t(a->get(size_t(j)).i));
        }
        for (int j = 0; j < 3; ++j) w.push_back(uint32_t(cs->get(size_t(j)).i));
        auto* sz = m3g_field(t, "sortZ", "F");
        auto* hc = m3g_field(t, "hasVertexColors", "Z");
        auto* ab = m3g_field(t, "edgeABBoundary", "Z");
        auto* bc = m3g_field(t, "edgeBCBoundary", "Z");
        auto* ca = m3g_field(t, "edgeCABoundary", "Z");
        w.push_back(uint32_t(sz ? sz->i : 0));
        w.push_back(uint32_t(hc ? hc->i : 0));
        w.push_back(uint32_t(ab ? ab->i : 0));
        w.push_back(uint32_t(bc ? bc->i : 0));
        w.push_back(uint32_t(ca ? ca->i : 0));
    }
    return w;
}

static void write_case(Writer& w, const std::string& name, bool accepted, int renderableValue,
                       bool noWrite, int count) {
    uint16_t n = uint16_t(name.size());
    w.b(uint8_t(n >> 8)); w.b(uint8_t(n & 255));
    w.out.write(name.data(), name.size());
    w.b(accepted ? 1 : 0);
    w.u(uint32_t(renderableValue));
    w.b(noWrite ? 1 : 0);
    w.u(uint32_t(count));
    for (int i = 0; i < count; ++i) {
        int t = arr(poolFieldRef).get(size_t(i)).ref;
        auto* v = m3g_array(m3g_ref(t, "v", "[F"), "[F", 12);
        auto* iw = m3g_array(m3g_ref(t, "invW", "[F"), "[F", 3);
        auto* ts = m3g_array(m3g_ref(t, "t", "[[F"), "[[F", size_t(units));
        auto* cs = m3g_array(m3g_ref(t, "colors", "[I"), "[I", 3);
        for (int j = 0; j < 12; ++j) w.f(bits_f(v->get(size_t(j)).i));
        for (int j = 0; j < 3; ++j) w.f(bits_f(iw->get(size_t(j)).i));
        for (int u = 0; u < units; ++u) {
            auto* a = m3g_array(ts->get(size_t(u)).ref, "[F", 6);
            for (int j = 0; j < 6; ++j) w.f(bits_f(a->get(size_t(j)).i));
        }
        for (int j = 0; j < 3; ++j) w.u(uint32_t(cs->get(size_t(j)).i));
        w.f(bits_f(m3g_field(t, "sortZ", "F")->i));
        w.b(uint8_t(m3g_field(t, "hasVertexColors", "Z")->i));
        w.b(uint8_t(m3g_field(t, "edgeABBoundary", "Z")->i));
        w.b(uint8_t(m3g_field(t, "edgeBCBoundary", "Z")->i));
        w.b(uint8_t(m3g_field(t, "edgeCABoundary", "Z")->i));
    }
}

int main(int argc, char** argv) {
    try {
        if (argc != 3) throw std::runtime_error("usage: host inputs.bin native.bin");
        Reader r(argv[1]);
        Writer w(argv[2]);
        if (r.u() != 0x4d335332u) throw std::runtime_error("magic");
        if (r.i() != 1) throw std::runtime_error("version");
        int cases = r.i();
        w.u(0x4d33534fu);
        w.u(uint32_t(cases));
        for (int k = 0; k < cases; ++k) {
            reset();
            std::string name = r.str();
            int expectDecline = r.b();
            int n = r.i();
            units = r.i();
            if (n < 1 || n > 65535 || units < 0 || units > 5)
                throw std::runtime_error("bad n/units");
            vert = mkfloatarray(size_t(n) * 4);
            for (int i = 0; i < n * 4; ++i) setf(vert, size_t(i), r.f());
            texc = newarray("[[F", 4);
            for (int u = 0; u < 4; ++u) {
                int present = r.b();
                if (!present) { arr(texc).set(size_t(u), Value::of_ref(0)); continue; }
                int a = mkfloatarray(size_t(n) * 4);
                for (int i = 0; i < n * 4; ++i) setf(a, size_t(i), r.f());
                arr(texc).set(size_t(u), Value::of_ref(a));
            }
            int hasColors = r.b();
            int comp = r.i();
            int colorArray = 0;
            if (hasColors) {
                std::vector<int32_t> values(size_t(n) * comp);
                for (int i = 0; i < n * comp; ++i) values[size_t(i)] = r.b();
                colorArray = make_vertexarray(n, comp, 1, values);
            }
            int defaultColor = r.i();
            vb = newobject(root + "VertexBuffer");
            put(vb, "colors", colorArray);
            put(vb, "defaultColor", defaultColor);
            int hasNormals = r.b();
            int normalType = r.i();
            norm = 0;
            if (hasNormals) {
                std::vector<int32_t> values(size_t(n) * 3);
                for (int i = 0; i < n * 3; ++i) values[size_t(i)] = r.i();
                norm = make_vertexarray(n, 3, normalType, values);
            }
            int hasMaterial = r.b();
            int ambient = r.i(), diffuse = r.i(), specular = r.i(), emissive = r.i();
            float shininess = r.f();
            int tracking = r.b();
            material = 0;
            if (hasMaterial) {
                material = newobject(root + "Material");
                put(material, "ambientColor", ambient);
                put(material, "diffuseColor", diffuse);
                put(material, "specularColor", specular);
                put(material, "emissiveColor", emissive);
                put(material, "shininess", f_bits(shininess));
                put(material, "tracking", tracking);
            }
            int lightCount = r.i();
            if (lightCount < 0 || lightCount > 32) throw std::runtime_error("lights");
            int vec = newobject("java/util/Vector");
            put(vec, "elementCount", lightCount);
            int elementData = newarray("[Ljava/lang/Object;", size_t(lightCount));
            put(vec, "elementData", elementData);
            m3gvec = newobject(root + "M3GVector");
            put(m3gvec, "elements", vec);
            for (int l = 0; l < lightCount; ++l) {
                int light = newobject(root + "Light");
                put(light, "rendering", r.b());
                put(light, "scope", r.i());
                put(light, "mode", r.i());
                put(light, "color", r.i());
                put(light, "intensity", f_bits(r.f()));
                put(light, "constant", f_bits(r.f()));
                put(light, "linear", f_bits(r.f()));
                put(light, "quadratic", f_bits(r.f()));
                put(light, "cutoffCos", f_bits(r.f()));
                put(light, "exponent", f_bits(r.f()));
                arr(elementData).set(size_t(l), Value::of_ref(light));
            }
            lp = mkfloatarray(size_t(lightCount) * 4);
            ld = mkfloatarray(size_t(lightCount) * 4);
            for (int i = 0; i < lightCount * 4; ++i) setf(lp, size_t(i), r.f());
            for (int i = 0; i < lightCount * 4; ++i) setf(ld, size_t(i), r.f());
            eye = mkfloatarray(size_t(n) * 4);
            for (int i = 0; i < n * 4; ++i) setf(eye, size_t(i), r.f());
            matrix = newobject(root + "Transform");
            int m = mkfloatarray(16);
            for (int i = 0; i < 16; ++i) setf(m, size_t(i), r.f());
            put(matrix, "matrix", m);
            int triCount = r.i();
            if (triCount < 0) throw std::runtime_error("triCount");
            tris = newarray("[I", size_t(triCount) * 3);
            for (int i = 0; i < triCount * 3; ++i) arr(tris).set(size_t(i), Value::of_i(r.i()));
            int cull = r.i();
            int clockwise = r.b();
            int perspective = r.b();
            int aa = r.b();
            int shade = r.i();
            int twoSide = r.b();
            int local = r.b();
            int scope = r.i();
            int shortPool = r.b();

            // Triangle statics consumed by assembly/lighting.
            int inV = mkfloatarray(12), inC = newarray("[I", 3);
            int inT = newarray("[[F", size_t(std::max(1, units)));
            for (int u = 0; u < std::max(1, units); ++u) {
                int a = mkfloatarray(12);
                arr(inT).set(size_t(u), Value::of_ref(a));
            }
            bindref(triCid, "inV", "[F", inV);
            bindref(triCid, "inT", "[[F", inT);
            bindref(triCid, "inC", "[I", inC);
            bindref(triCid, "N_EYE", "[F", mkfloatarray(4));
            bindref(triCid, "V_EYE", "[F", mkfloatarray(4));
            bindref(triCid, "L_MAT", "[F", mkfloatarray(16));
            const char* scalars[13] = {"maR", "mdR", "msR", "meR", "maG", "mdG", "msG",
                                       "meG", "maB", "mdB", "msB", "meB", "shininess"};
            for (int j = 0; j < 13; ++j) bind(triCid, scalars[j], "F", 0);
            bind(triCid, "lightAlpha", "I", 0);
            bind(triCid, "matAmbient", "I", 0);
            bind(triCid, "matDiffuse", "I", 0);
            bind(triCid, "matSpecular", "I", 0);
            bind(triCid, "matEmissive", "I", 0);
            make_pool(triCount, shortPool != 0, true);
            renderable = newarray("[I", 1);
            arr(renderable).set(0, Value::of_i(0x7fffffff));
            int g3dCid = g_heap[gfx].cls;
            bind(g3dCid, "ACTIVE_TEXTURE_UNITS", "B", units);

            auto before = pool_state();
            bool accepted = m3g_submesh242::run(
                triCid, vert, texc, material, shade, twoSide != 0, local != 0, eye, norm,
                matrix, m3gvec, lp, ld, scope, tris, renderable, cull, vb,
                clockwise != 0, perspective != 0, aa != 0);
            auto after = pool_state();
            int renderableValue = arr(renderable).get(0).i;
            bool noWrite = before == after;
            int count = accepted ? renderableValue : 0;
            if (count < 0 || size_t(count) > poolRefs.size())
                throw std::runtime_error("count out of range");
            write_case(w, name, accepted, renderableValue, noWrite, count);
        }
        if (r.in.peek() != EOF) throw std::runtime_error("trailing input");
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << ex.what() << "\n";
        return 1;
    }
}
