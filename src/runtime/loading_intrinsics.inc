// Independent P1-A guarded loading path. Included AFTER library_intrinsics.inc.
// No checkpoint fields, persistent handles, host policy or exception synthesis.
#include "loading_algorithms.h"

enum LoadingClass : uint8_t { LoadingUntrusted, LoadingString, LoadingDataStream, LoadingByteStream, LoadingStringBuilder, LoadingSystem, LoadingObject };
enum LoadingIntrinsic : uint8_t {
    LoadingNone, LoadingReplace, LoadingReadUTF, LoadingReadUTFStatic,
    LoadingReadFully, LoadingReadFullyRange, LoadingStringHash, LoadingIntrinsicCount
};
struct LoadingIntrinsicStats {
    uint64_t hits[LoadingIntrinsicCount]{}, fallbacks[LoadingIntrinsicCount]{};
    uint64_t utf_bytes = 0, fully_bytes = 0, replace_bytes = 0;
    uint64_t hash_bytes = 0, hash_units = 0;
};
namespace loading_intrinsics {
struct State {
    bool enabled = true, hash_enabled = true;
    LoadingIntrinsicStats counters;
    uint64_t cid_epoch = UINT64_MAX;
    int cached_cid[7] = {-1, -1, -1, -1, -1, -1, -1};
};
static State& state() { static State value; return value; }
static const char* class_sha(int kind) {
    switch (kind) {
    case LoadingString: return "3d3d6603ada831fb02597eab1dfca4b3680f27ee5a36dcb2e06484a59fa670f6";
    case LoadingDataStream: return "18eeb9bd3fbed455353049160ff821f54b40e7cef7ffb1c3ff33ef57b5a6f846";
    case LoadingByteStream: return "ae92c73aeb6d71a6bdab2a05026fadf18778d8d85ca623bbbf4f3a252b07a910";
    case LoadingStringBuilder: return "94c511b2aa2d50840d3e45922c336103dbdb2698accc3b3fca2bb0012f68c53c";
    case LoadingSystem: return "cdf6aecd81568a0a29df3b73b8c5d9b8a4967361beabb375b4dfd17b56986139";
    case LoadingObject: return "543ec848b8ff7743e1cec9600968103c680ff14e77302515b090837d62d73e2f";
    default: return "";
    }
}
static bool valid_class(int cid) { return cid >= 0 && size_t(cid) < VMS_CL(g_classes).size(); }
static bool valid_ref(int ref) { return ref > 0 && size_t(ref) < VMS_HEAP(g_heap).size(); }
static bool exact(int ref, int kind) {
    if (!valid_ref(ref) || VMS_HEAP(g_heap)[ref].is_array) return false;
    const int cid = VMS_HEAP(g_heap)[ref].cls;
    return valid_class(cid) && VMS_CL(g_classes)[cid].loading_class == kind &&
        VMS_CL(g_classes)[cid].init_state == 2 &&
        VMS_HEAP(g_heap)[ref].fields.size() == size_t(VMS_CL(g_classes)[cid].instance_fields);
}
static bool byte_array(int ref) {
    return valid_ref(ref) && VMS_HEAP(g_heap)[ref].is_array &&
        VMS_HEAP(g_heap)[ref].elems.kind() == 'B' &&
        (VMS_HEAP(g_heap)[ref].elems.empty() || VMS_HEAP(g_heap)[ref].elems.read_bytes());
}
static int cached_class_id(const char* name, int kind) {
    auto& st = state();
    if (st.cid_epoch != resver::g_epoch) {
        st.cid_epoch = resver::g_epoch;
        for (int& c : st.cached_cid) c = -1;
    }
    int cid = (kind > 0 && kind < 7) ? st.cached_cid[kind] : -1;
    if (valid_class(cid) && VMS_CL(g_classes)[cid].loading_class == kind) return cid;
    // NEVER probe ensure_class here: its load/init is observable on the Java path.
    const auto it = VMS_CL(g_class_index).find(name);
    if (it == VMS_CL(g_class_index).end() || !valid_class(it->second) ||
        VMS_CL(g_classes)[it->second].loading_class != kind) return -1;
    cid = it->second;
    if (kind > 0 && kind < 7) st.cached_cid[kind] = cid;
    return cid;
}
static bool class_ready(const char* name, int kind) {
    const int cid = cached_class_id(name, kind);
    return cid >= 0 && VMS_CL(g_classes)[cid].init_state == 2;
}
static bool string_ready() { return class_ready("java/lang/String", LoadingString); }
} // namespace loading_intrinsics

// Host-facing rollback/diagnostics API. Counters are call counts, NOT CPU time;
// they and the enable flag contain no handles and are never serialized.
static void loading_intrinsics_set_enabled(bool enabled) { loading_intrinsics::state().enabled = enabled; }
static bool loading_intrinsics_enabled() { return J2ME_OPT_LOADING_INTRINSICS && loading_intrinsics::state().enabled; }
// The overall rollback remains authoritative; hash-only rollback leaves the
// five earlier loading paths enabled and changes no persisted VM state.
static void string_hash_intrinsics_set_enabled(bool enabled) { loading_intrinsics::state().hash_enabled = enabled; }
static bool string_hash_intrinsics_enabled() { return loading_intrinsics_enabled() && loading_intrinsics::state().hash_enabled; }
static LoadingIntrinsicStats loading_intrinsics_stats() { return loading_intrinsics::state().counters; }
static void loading_intrinsics_reset_stats() { loading_intrinsics::state().counters = LoadingIntrinsicStats{}; }

static void bind_loading_layout(int cid, const std::vector<uint8_t>& bytes) {
#if J2ME_OPT_LOADING_INTRINSICS
    if (!loading_intrinsics::valid_class(cid)) return;
    auto& c = VMS_CL(g_classes)[cid];
    c.loading_class = LoadingUntrusted;
    const int kind = c.name == "java/lang/String" ? LoadingString :
        c.name == "java/io/DataInputStream" ? LoadingDataStream :
        c.name == "java/io/ByteArrayInputStream" ? LoadingByteStream :
        c.name == "java/lang/StringBuilder" ? LoadingStringBuilder :
        c.name == "java/lang/System" ? LoadingSystem :
        c.name == "java/lang/Object" ? LoadingObject : LoadingUntrusted;
    if (!kind || rms_jar_identity(bytes.data(), bytes.size()) != loading_intrinsics::class_sha(kind)) return;
    // The allocation paths skip Object.<init>; a fieldless namesake is NOT proof
    // of that constructor's semantics. Object has no superclass of its own.
    if (kind == LoadingObject) {
        if (c.super_id == -1 && c.instance_fields == 0 && c.fields.empty()) c.loading_class = LoadingObject;
        return;
    }
    const bool object_super = kind == LoadingString || kind == LoadingStringBuilder || kind == LoadingSystem;
    if (!loading_intrinsics::valid_class(c.super_id) ||
        VMS_CL(g_classes)[c.super_id].name != (object_super ? "java/lang/Object" : "java/io/InputStream") ||
        VMS_CL(g_classes)[c.super_id].instance_fields != 0 ||
        (object_super && VMS_CL(g_classes)[c.super_id].loading_class != LoadingObject)) return;
    // System is an initialization dependency only; no static fields are read.
    if (kind == LoadingSystem) {
        if (c.instance_fields == 0) c.loading_class = LoadingSystem;
        return;
    }
    const int expected = kind == LoadingString ? 0 : kind == LoadingDataStream || kind == LoadingStringBuilder ? 1 : 4;
    if (c.instance_fields != expected || c.fields.size() != size_t(expected)) return;
    static const char* const names[] = {"buf", "pos", "mark", "count"};
    for (int slot = 0; slot < expected; ++slot) {
        const auto& f = c.fields[size_t(slot)];
        const char* name = kind == LoadingDataStream ? "in" : kind == LoadingStringBuilder ? "capacity" : names[slot];
        const char* desc = kind == LoadingDataStream ? "Ljava/io/InputStream;" : kind == LoadingStringBuilder ? "I" : slot == 0 ? "[B" : "I";
        const unsigned flags = kind == LoadingStringBuilder ? 0x0002 : 0x0004;
        if (f.name != name || f.desc != desc || f.slot != slot || f.owner != cid || f.is_static || f.flags != flags) return;
    }
    c.loading_class = uint8_t(kind);
#else
    (void)cid; (void)bytes;
#endif
}

static int loading_intrinsic_kind(const Method* method) {
#if J2ME_OPT_LOADING_INTRINSICS
    if (!method || method->native || (method->flags & (0x0020 | 0x0400 | 0x0100)) ||
        !loading_intrinsics::valid_class(method->class_id)) return LoadingNone;
    const int cls = VMS_CL(g_classes)[method->class_id].loading_class;
    const bool is_static = method->flags & 0x0008;
    if (cls == LoadingString && !is_static) {
        if (method->name == "replace" && method->desc == "(CC)Ljava/lang/String;") return LoadingReplace;
        if (method->name == "hashCode" && method->desc == "()I") return LoadingStringHash;
    }
    if (cls == LoadingDataStream) {
        if (method->name == "readUTF") {
            if (!is_static && method->desc == "()Ljava/lang/String;") return LoadingReadUTF;
            if (is_static && method->desc == "(Ljava/io/DataInput;)Ljava/lang/String;") return LoadingReadUTFStatic;
        }
        if (!is_static && method->name == "readFully") {
            if (method->desc == "([B)V") return LoadingReadFully;
            if (method->desc == "([BII)V") return LoadingReadFullyRange;
        }
    }
#else
    (void)method;
#endif
    return LoadingNone;
}

static bool loading_intrinsic_dispatch(int kind, const Method* method, Value* args, Value& result,
                                       bool deterministic_active) {
    if (kind <= LoadingNone || kind >= LoadingIntrinsicCount) return false;
    auto& counters = loading_intrinsics::state().counters;
    auto fallback = [&]() { ++counters.fallbacks[kind]; return false; };
#if J2ME_OPT_LOADING_INTRINSICS
    // No R4 instruction-count certificate exists for these bounded shortcuts.
    if (!loading_intrinsics_enabled() || deterministic_active || loading_intrinsic_kind(method) != kind) return fallback();
    // Do not skip an observable root-constructor dependency or load/init it early.
    // readFully shares this conservative gate although it allocates no object.
    if (!loading_intrinsics::class_ready("java/lang/Object", LoadingObject)) return fallback();
    int self = args[0].ref, stream = 0, buf = 0, output = 0;
    if (kind == LoadingStringHash) {
        // Profiling must retain the Java length/charAt call tree. Neither this
        // gate nor any readiness probe may initialize/load a class or callback.
        if (!string_hash_intrinsics_enabled() || VMS_EXEC(g_execution_profile).enabled ||
            !loading_intrinsics::exact(self, LoadingString) || VMS_HEAP(g_heap)[self].cls != method->class_id) return fallback();
        const int string_cid = loading_intrinsics::cached_class_id("java/lang/String", LoadingString);
        if (string_cid != method->class_id || VMS_CL(g_classes)[string_cid].init_state != 2) return fallback();
        int32_t hash;
        size_t units;
        if (!j2me_loading::string_hash_code(VMS_HEAP(g_heap)[self].text, hash, units, utf8_next)) return fallback();
        result = Value::of_i(hash);
        ++counters.hits[kind];
        counters.hash_bytes += VMS_HEAP(g_heap)[self].text.size();
        counters.hash_units += units;
        return true;
    }
    if (kind == LoadingReplace) {
        if (!loading_intrinsics::exact(self, LoadingString) || VMS_HEAP(g_heap)[self].cls != method->class_id ||
            !loading_intrinsics::string_ready() ||
            !loading_intrinsics::class_ready("java/lang/StringBuilder", LoadingStringBuilder)) return fallback();
        std::string built;
        if (!j2me_loading::replace_code_units(VMS_HEAP(g_heap)[self].text, args[1].i, args[2].i,
                                             built, utf8_next, utf8_append)) return fallback();
        const size_t input_bytes = VMS_HEAP(g_heap)[self].text.size();
        RootScope roots(ReentrySite::RunArgs, {&self, &output});
        output = make_string(built); // ALWAYS new identity, including no match/from==to/empty.
        result = Value::of_ref(output);
        ++counters.hits[kind]; counters.replace_bytes += input_bytes;
        return true;
    }
    // For static readUTF(DataInput), args[0] is the DataInput, not a receiver.
    // Both forms require exact pinned DIS; CP owner alone proves nothing.
    if (!loading_intrinsics::exact(self, LoadingDataStream) || VMS_HEAP(g_heap)[self].cls != method->class_id ||
        !loading_intrinsics::class_ready("java/lang/System", LoadingSystem)) return fallback();
    stream = VMS_HEAP(g_heap)[self].fields[0].ref;
    if (!loading_intrinsics::exact(stream, LoadingByteStream)) return fallback();
    buf = VMS_HEAP(g_heap)[stream].fields[0].ref;
    const int pos = VMS_HEAP(g_heap)[stream].fields[1].i;
    const int count = VMS_HEAP(g_heap)[stream].fields[3].i;
    if (!loading_intrinsics::byte_array(buf) || pos < 0 || count < pos ||
        size_t(count) > VMS_HEAP(g_heap)[buf].elems.size()) return fallback();
    if (kind == LoadingReadFully || kind == LoadingReadFullyRange) {
        const int dst = args[1].ref;
        if (!loading_intrinsics::byte_array(dst)) return fallback();
        const int off = kind == LoadingReadFully ? 0 : args[2].i;
        const int len = kind == LoadingReadFully ? int(VMS_HEAP(g_heap)[dst].elems.size()) : args[3].i;
        if (off < 0 || len < 0 || size_t(len) > j2me_loading::max_fully_bytes ||
            size_t(off) > VMS_HEAP(g_heap)[dst].elems.size() ||
            size_t(len) > VMS_HEAP(g_heap)[dst].elems.size() - size_t(off) || len > count - pos) return fallback();
        // All rejection checks precede copy or pos change. ArrayStorage uses
        // memmove (including aliasing) and the existing content dirty barrier.
        if (!VMS_HEAP(g_heap)[dst].elems.copy_from(VMS_HEAP(g_heap)[buf].elems, size_t(pos), size_t(off), size_t(len))) return fallback();
        VMS_HEAP(g_heap)[stream].fields[1] = Value::of_i(pos + len);
        ++counters.hits[kind]; counters.fully_bytes += size_t(len);
        return true;
    }
    if (!loading_intrinsics::string_ready() || count - pos < 2) return fallback();
    std::string built;
    int len;
    {
        const uint8_t* bytes = VMS_HEAP(g_heap)[buf].elems.read_bytes();
        len = (int(bytes[pos]) << 8) | bytes[pos + 1];
        if (len > count - pos - 2 ||
            !j2me_loading::decode_modified_utf(bytes + pos + 2, size_t(len), built, utf8_append)) return fallback();
    } // No borrowed heap/class/array/text reference crosses make_string.
    RootScope roots(ReentrySite::RunArgs, {&self, &stream, &buf, &output});
    output = make_string(built);
    VMS_HEAP(g_heap)[stream].fields[1] = Value::of_i(pos + 2 + len);
    result = Value::of_ref(output);
    ++counters.hits[kind]; counters.utf_bytes += size_t(len);
    return true;
#else
    (void)method; (void)args; (void)result; (void)deterministic_active;
    return fallback();
#endif
}
