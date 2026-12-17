// Java handles, packed values, class/method layout and cooperative call frames.
// Included once by the runtime composition unit; not a standalone TU.
struct Obj {
    static constexpr uint8_t AuxGfxTarget      = 1u << 0; // VMS_RS(g_gfx_target)
    static constexpr uint8_t AuxOffscreen      = 1u << 1; // VMS_RS(g_offscreen)
    static constexpr uint8_t AuxGfxState       = 1u << 2; // g_gfx_color / g_gfx_tx / g_gfx_ty / g_clip
    static constexpr uint8_t AuxMonitor        = 1u << 3; // VMS_EXEC(g_monitors)
    static constexpr uint8_t AuxExceptionTrace = 1u << 4; // VMS_DIAG(g_exception_traces)
    // Hot cache line 0: every field/array/GC-mark/sweep header check stays in the first 32 bytes.
    bool indexed_key = false; // Native derived indexes never become Java roots.
    uint8_t aux_flags = 0;    // Non-serialized presence mask for auxiliary host maps.
    bool is_array = false;
    int cls = -1;
    int elem_cls = -1;        // Non-serialized cached 1D [LFoo; component class id for fast aastore.
    uint32_t generation = 0;  // P2.5 (never serialized): slot generation survives Obj{} resets.
    std::vector<Value> fields;
    ArrayStorage elems;
    // Cold String / array descriptor / Image payload fields: untouched on ordinary object mark/getfield.
    std::string text, array_desc;
    int width = 0, height = 0;
    uint64_t image_layout_version = 0, image_content_version = 0;
    std::vector<uint8_t> pixels, alpha;

    void recycle_slot(bool bump_gen) {
        indexed_key = false;
        aux_flags = 0;
        is_array = false;
        cls = -1;
        elem_cls = -1;
        if (fields.capacity() > 16) {
            std::vector<Value>().swap(fields);
        } else {
            fields.clear();
        }
        elems.recycle_to_empty();
        if (text.capacity() > 64) std::string().swap(text); else text.clear();
        if (array_desc.capacity() > 64) std::string().swap(array_desc); else array_desc.clear();
        if (!pixels.empty() || pixels.capacity() > 0) std::vector<uint8_t>().swap(pixels);
        if (!alpha.empty() || alpha.capacity() > 0) std::vector<uint8_t>().swap(alpha);
        width = 0;
        height = 0;
        if (bump_gen) ++generation;
        image_layout_version = 0;
        image_content_version = 0;
    }
};
struct Handler { int start = 0, end = 0, pc = 0, catch_cp = 0; };
struct Field { std::string name, desc; uint16_t flags = 0; int slot = -1, owner = -1; bool is_static = false; int const_idx = 0; };
// One slot per bytecode. The first execution resolves the constant pool;
// later executions at this pc use the stored field or method.
struct QuickSite {
    uint8_t kind = 0;      // 1 field, 3 invokestatic/special, 4 invokevirtual/interface
    uint8_t argc = 0;
    uint8_t flags = 0;     // bit 0: returns void; bits 1..4: stream intrinsic
    uint8_t intrinsic = 0; // 1 drawImage, 2 drawRegion, 3 fillRect
    uint8_t library_intrinsic = 0; // Verified bundled class-library leaf methods.
    uint8_t loading_intrinsic = 0; // Derived P1-A guard; never serialized.
    uint8_t residual_sleep = 0; // 0 unchecked, 1 rejected, 2 clock in remainder sleep.
    uint8_t frame_wait = 0; // 0 unchecked/eligible, 1 structurally not a frame remainder wait.
    int a = 0, b = 0;
    int rechecked_deadline = -1; // structural cache, 0 rejected, >0 pattern index
    int compensated_sleep = -1;
    int cached_elapsed = -1; // -1 unchecked, 0 rejected, >0 pattern index
    int time_gate = -1; // -1 unchecked, 0 ordinary clock read, >0 pattern index
    int vclass = -1, va = 0, vb = 0;
};
struct Method {
    std::string name, desc;
    uint16_t flags = 0, max_locals = 0, max_stack = 0;
    std::vector<uint8_t> code;
    std::vector<Handler> handlers;
    std::vector<QuickSite> quick;
    std::vector<TimeGatePattern> time_gates;
    std::vector<RecheckedDeadlinePattern> rechecked_deadlines;
    bool has_rechecked_deadline=false;
    std::vector<CachedElapsedPattern> cached_elapsed_gates;
    std::vector<CompensatedSleepPattern> compensated_sleep_patterns;
    bool native = false;
    int class_id = -1;
    MethodCpuCounters cpu_profile;
    uint8_t read_leaf_kind=0; // derived eligibility; never serialized
    uint64_t read_leaf_calls=0,read_leaf_fallbacks=0;
    jit236::Site jit_site; // nonserialized, epoch-checked native code cache ticket
    std::vector<uint8_t> jitr_skip; uint64_t jitr_skip_epoch = 0; // P6.8: nonserialized per-pc 'region JIT: never try again' bits, valid only for jitr_skip_epoch
    std::vector<private_int_scratch::Plan> int_scratch_sites; // nonserialized escape-proven local int[] scratch plans
};
struct CpEntry { uint8_t tag = 0; int a = 0, b = 0; std::string utf; int64_t l = 0; };
// Derived lookup only. Strong ownership is the ordinary Java static array in
// j2me/internal/StringLiterals, so J2S5 needs no new fields or record layout.
struct LiteralCache {
    uint64_t epoch = 0;
    int roots = 0;
    std::unordered_map<std::string, int> refs;
    StringPositions positions;
};
struct Class {
    // Private M3G metadata only: no Java roots, never serialized.
    std::vector<std::pair<int,int>> m3g_slots238;
    uint8_t trusted_library = 0;
    uint8_t loading_class = 0; // Whole-class SHA + layout pin, rebuilt at load; not a snapshot field.
    uint8_t batch5_class = 0;  // Non-serialized Batch 5 SHA + slot pin, rebuilt at load.
    int batch5_slot0 = -1, batch5_slot1 = -1, batch5_slot2 = -1;
    bool is_java_thread = false, layout_cached = false;
    bool has_ref_fields = true, ref_mask_exact = false; // Non-serialized GC mark hints (layout_class).
    uint64_t ref_slot_mask = 0;                         // Non-serialized bitmask of reference instance slots < 64.
    int sb_cap_slot = -2;                               // Non-serialized StringBuilder.capacity slot (-2 uncached).
    int stream_in_slot = -2, stream_buf_slot = -2, stream_pos_slot = -2, stream_mark_slot = -2, stream_count_slot = -2;
    std::vector<int> wide_instance_slots; // Non-serialized J/D instance field slots for O(1) alloc_obj.
    int library_value_slot = -1, library_keys_slot = -1, library_count_slot = -1;
    std::string name;
    NativeClassId native_id = NativeClassId::Unresolved;
    int super_id = -1;
    std::vector<int> interfaces;
    std::vector<Field> fields;
    std::vector<Method> methods;
    std::vector<CpEntry> cp;
    int instance_fields = 0;
    vm_type::Relation relation;
    std::vector<Value> statics;
    int init_state = 0, init_error = 0; // prepared / initializing / initialized / erroneous
    void* init_owner = nullptr;
    Method init_stub;
    uint16_t flags = 0;
};
 VMS_HEAP_ACCESSOR(g_frame_buffer_pool, FrameBufferPool<Value>)
template <size_t InlineCap = 16>
class SmallValueVec {
    static_assert(std::is_trivially_copyable<Value>::value && std::is_trivially_destructible<Value>::value,
                  "SmallValueVec requires trivially copyable/destructible Value");
    alignas(Value) unsigned char inline_raw_[InlineCap * sizeof(Value)];
    Value* ptr_ = inline_ptr();
    uint32_t sz_ = 0;
    uint32_t cap_ = uint32_t(InlineCap);
    Value* inline_ptr() noexcept { return reinterpret_cast<Value*>(inline_raw_); }
    const Value* inline_ptr() const noexcept { return reinterpret_cast<const Value*>(inline_raw_); }
    bool is_heap() const noexcept { return ptr_ != inline_ptr(); }
    static Value* alloc_raw(size_t count) {
        return static_cast<Value*>(::operator new(count * sizeof(Value)));
    }
    static void free_raw(Value* p) noexcept { ::operator delete(p); }
#if defined(__GNUC__)
    [[gnu::noinline]]
#endif
    void grow_to(size_t need) {
        size_t next = cap_ < 32 ? 32 : size_t(cap_) * 2;
        if (next < need) next = need;
        Value* mem = alloc_raw(next);
        if (sz_) std::memcpy(mem, ptr_, size_t(sz_) * sizeof(Value));
        if (is_heap()) free_raw(ptr_);
        ptr_ = mem;
        cap_ = uint32_t(next);
    }
public:
    SmallValueVec() noexcept : ptr_(inline_ptr()), sz_(0), cap_(uint32_t(InlineCap)) {}
    ~SmallValueVec() noexcept { if (is_heap()) free_raw(ptr_); }
    SmallValueVec(const SmallValueVec& o) : ptr_(inline_ptr()), sz_(0), cap_(uint32_t(InlineCap)) {
        if (o.sz_ > InlineCap) grow_to(o.sz_);
        if (o.sz_) std::memcpy(ptr_, o.ptr_, size_t(o.sz_) * sizeof(Value));
        sz_ = o.sz_;
    }
    SmallValueVec& operator=(const SmallValueVec& o) {
        if (this == &o) return *this;
        if (o.sz_ > cap_) grow_to(o.sz_);
        if (o.sz_) std::memcpy(ptr_, o.ptr_, size_t(o.sz_) * sizeof(Value));
        sz_ = o.sz_;
        return *this;
    }
    SmallValueVec(SmallValueVec&& o) noexcept : ptr_(inline_ptr()), sz_(o.sz_), cap_(uint32_t(InlineCap)) {
        if (o.is_heap()) {
            ptr_ = o.ptr_; cap_ = o.cap_;
            o.ptr_ = o.inline_ptr(); o.cap_ = uint32_t(InlineCap); o.sz_ = 0;
        } else {
            if (sz_) std::memcpy(inline_ptr(), o.inline_ptr(), size_t(sz_) * sizeof(Value));
            o.sz_ = 0;
        }
    }
    SmallValueVec& operator=(SmallValueVec&& o) noexcept {
        if (this == &o) return *this;
        if (is_heap()) { free_raw(ptr_); ptr_ = inline_ptr(); cap_ = uint32_t(InlineCap); }
        sz_ = o.sz_;
        if (o.is_heap()) {
            ptr_ = o.ptr_; cap_ = o.cap_;
            o.ptr_ = o.inline_ptr(); o.cap_ = uint32_t(InlineCap); o.sz_ = 0;
        } else {
            if (sz_) std::memcpy(inline_ptr(), o.inline_ptr(), size_t(sz_) * sizeof(Value));
            o.sz_ = 0;
        }
        return *this;
    }
    void swap(SmallValueVec& o) noexcept {
        if (this == &o) return;
        if (is_heap() && o.is_heap()) {
            std::swap(ptr_, o.ptr_); std::swap(sz_, o.sz_); std::swap(cap_, o.cap_);
        } else if (!is_heap() && !o.is_heap()) {
            alignas(Value) unsigned char tmp_raw[InlineCap * sizeof(Value)];
            if (sz_) std::memcpy(tmp_raw, inline_raw_, size_t(sz_) * sizeof(Value));
            if (o.sz_) std::memcpy(inline_raw_, o.inline_raw_, size_t(o.sz_) * sizeof(Value));
            if (sz_) std::memcpy(o.inline_raw_, tmp_raw, size_t(sz_) * sizeof(Value));
            std::swap(sz_, o.sz_);
        } else if (is_heap()) {
            Value* hp = ptr_; uint32_t hs = sz_, hc = cap_;
            ptr_ = inline_ptr(); cap_ = uint32_t(InlineCap); sz_ = o.sz_;
            if (sz_) std::memcpy(inline_ptr(), o.inline_ptr(), size_t(sz_) * sizeof(Value));
            o.ptr_ = hp; o.sz_ = hs; o.cap_ = hc;
        } else {
            o.swap(*this);
        }
    }
    size_t size() const noexcept { return sz_; }
    size_t capacity() const noexcept { return cap_; }
    void set_size_raw(size_t n) noexcept { sz_ = uint32_t(n); }
    bool empty() const noexcept { return sz_ == 0; }
    Value* data() noexcept { return ptr_; }
    const Value* data() const noexcept { return ptr_; }
    Value* begin() noexcept { return ptr_; }
    Value* end() noexcept { return ptr_ + sz_; }
    const Value* begin() const noexcept { return ptr_; }
    const Value* end() const noexcept { return ptr_ + sz_; }
    Value& operator[](size_t i) noexcept { return ptr_[i]; }
    const Value& operator[](size_t i) const noexcept { return ptr_[i]; }
    Value& back() noexcept { return ptr_[sz_ - 1]; }
    const Value& back() const noexcept { return ptr_[sz_ - 1]; }
    void clear() noexcept { sz_ = 0; }
    void reserve(size_t n) { if (n > cap_) grow_to(n); }
    void resize(size_t n) {
        if (n > cap_) grow_to(n);
        if (n > sz_) for (size_t i = sz_; i < n; ++i) ptr_[i] = Value{};
        sz_ = uint32_t(n);
    }
    void assign(size_t n, const Value& v) {
        if (n > cap_) grow_to(n);
        for (size_t i = 0; i < n; ++i) ptr_[i] = v;
        sz_ = uint32_t(n);
    }
    void assign(const Value* first, const Value* last) {
        const size_t n = size_t(last - first);
        if (n > cap_) grow_to(n);
        if (n) std::memcpy(ptr_, first, n * sizeof(Value));
        sz_ = uint32_t(n);
    }
    void push_back(const Value& v) {
        if (sz_ == cap_) grow_to(size_t(cap_) + 1);
        ptr_[sz_++] = v;
    }
    void pop_back() noexcept { --sz_; }
};
struct Frame {
    Method* method = nullptr;
    SmallValueVec<16> locals, stack;
    int pc = 0, op_pc = 0;
    int int_scratch_site = -1;
    ResourceKey int_scratch_ref{};
    int sync_monitor = 0, init_class = -1;
    bool sync_acquired = false, entry_checked = false, return_object = false, init_super_pending = false;
    Value constructed;
    Frame() = default;
    Frame(const Frame&) = default;
    Frame& operator=(const Frame&) = default;
    Frame(Frame&&) noexcept = default;
    Frame& operator=(Frame&&) noexcept = default;
};
