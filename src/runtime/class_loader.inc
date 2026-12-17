// Class loading, layout and reviewed-library binding boundary.
// Included once by the runtime composition unit; not a standalone TU.
static void layout_class(int id) {
    Class& c = VMS_CL(g_classes)[id];
    int slot = c.super_id >= 0 ? VMS_CL(g_classes)[c.super_id].instance_fields : 0, sslot = 0;
    for (auto& f : c.fields) {
        f.owner = id;
        f.is_static = (f.flags & 0x0008) != 0;
        f.slot = f.is_static ? sslot++ : slot++;
    }
    c.instance_fields = slot;
    vm_type::seal(VMS_CL(g_classes), id);
    c.statics.assign(sslot, Value{});
    for (const auto& f : c.fields) if (f.is_static && (f.desc == "J" || f.desc == "D")) c.statics[f.slot] = Value::of_l(0);
    c.wide_instance_slots.clear();
    if (c.super_id >= 0) c.wide_instance_slots = VMS_CL(g_classes)[c.super_id].wide_instance_slots;
    uint64_t ref_mask = (c.super_id >= 0) ? VMS_CL(g_classes)[c.super_id].ref_slot_mask : 0u;
    for (const auto& f : c.fields) {
        if (!f.is_static) {
            if (f.desc == "J" || f.desc == "D") c.wide_instance_slots.push_back(f.slot);
            if (!f.desc.empty() && (f.desc[0] == 'L' || f.desc[0] == '[') && f.slot >= 0 && f.slot < 64) {
                ref_mask |= (uint64_t(1) << unsigned(f.slot));
            }
        }
    }
    c.ref_slot_mask = ref_mask;
    c.ref_mask_exact = (c.instance_fields >= 0 && c.instance_fields <= 64) &&
                       (c.super_id < 0 || VMS_CL(g_classes)[c.super_id].ref_mask_exact);
    c.has_ref_fields = !c.ref_mask_exact || (ref_mask != 0u);
    c.is_java_thread = (c.name == "java/lang/Thread") ||
                       (c.super_id >= 0 && VMS_CL(g_classes)[c.super_id].is_java_thread);
    c.layout_cached = true;
}
static int load_class_bytes(const std::string& name, const std::vector<uint8_t>& data);
static int load_class_file(const std::string& name, bool fatal) {
    if (VMS_CL(g_class_index).count(name)) return VMS_CL(g_class_index)[name];
    // Classpath (reviewed library) before the game JAR: a JAR bundling its own
    // javax copy must never shadow the native-accelerated implementation. The
    // one failed classpath probe per game class is index-cached and cheap.
    for (const auto& dir : VMS_CL(g_classpath)) {
        std::vector<uint8_t> data;
        {
            std::ifstream in(dir + "/" + name + ".class", std::ios::binary);
            if (!in) continue;
            data.assign((std::istreambuf_iterator<char>(in)), {});
        }
        return load_class_bytes(name, data);
    }
    auto it = VMS_CL(g_jar_files).find(name + ".class");
    if (it != VMS_CL(g_jar_files).end()) return load_class_bytes(name, it->second);
    if (!fatal) return -1;
    std::string have;
    int shown = 0;
    for (auto& kv : VMS_CL(g_jar_files)) {
        if (shown++ >= 8) { have += ",..."; break; }
        if (!have.empty()) have += ",";
        have += kv.first;
    }
    die("class not found: " + name + " jar=[" + have + "]");
    return -1;
}
static int ensure_class(const std::string& name) { return load_class_file(name); }
static int load_class_bytes(const std::string& name, const std::vector<uint8_t>& data) {
    if (VMS_CL(g_class_index).count(name)) return VMS_CL(g_class_index)[name];
    if (data.size() < 10 || ru32(data.data()) != 0xCAFEBABE) die("bad class " + name);
    size_t p = 8;
    auto need = [&](size_t n) { if (n > data.size() - p) die("truncated " + name); };
    auto u1 = [&]() { need(1); return data[p++]; };
    auto u2 = [&]() { need(2); uint16_t v = ru16(&data[p]); p += 2; return v; };
    auto u4 = [&]() { need(4); uint32_t v = ru32(&data[p]); p += 4; return v; };
    int cp_count = u2();
    if (cp_count < 1) die("bad cp " + name);
    std::vector<CpEntry> cp(cp_count);
    for (int i = 1; i < cp_count; ++i) {
        CpEntry e; e.tag = u1();
        switch (e.tag) {
        case 7: case 8: case 16: case 19: case 20: e.a = u2(); break;
        case 3: case 4: e.a = (int32_t)u4(); break;
        case 5: case 6: e.l = ((int64_t)u4() << 32) | u4(); break;
        case 9: case 10: case 11: case 12: case 17: case 18: e.a = u2(); e.b = u2(); break;
        case 15: u1(); e.a = u2(); break;
        case 1: {
            int len = u2(); need(len);
            // CONSTANT_Utf8 uses modified UTF-8: normalize its encoded NUL to
            // the same internal byte used by char[] and decoded byte[] strings.
            e.utf.reserve(len);
            for (int n = 0; n < len; ++n) {
                if (data[p+n] == 0xc0 && n+1 < len && data[p+n+1] == 0x80) {
                    e.utf.push_back('\0'); ++n;
                } else e.utf.push_back((char)data[p+n]);
            }
            p += len; break;
        }
        default: die("cp tag " + std::to_string(e.tag) + " in " + name);
        }
        cp[i] = e;
        if (e.tag == 5 || e.tag == 6) {
            if (i + 1 >= cp_count) die("bad wide cp " + name);
            ++i;
        }
    }
    auto cp_utf_in = [&](const std::vector<CpEntry>& table, int idx) -> const std::string& {
        if (idx <= 0 || idx >= (int)table.size() || table[idx].tag != 1) die("bad cp utf " + name);
        return table[idx].utf;
    };
    auto cp_cls_in = [&](const std::vector<CpEntry>& table, int idx) -> const std::string& {
        if (idx <= 0 || idx >= (int)table.size() || table[idx].tag != 7) die("bad cp class " + name);
        return cp_utf_in(table, table[idx].a);
    };
    uint16_t class_flags = u2();
    int this_idx = u2(), super_idx = u2();
    int ifc = u2();
    std::vector<int> iface_cp(ifc);
    for (int i = 0; i < ifc; ++i) iface_cp[i] = u2();
    std::string this_name = cp_cls_in(cp, this_idx);
    int id = (int)VMS_CL(g_classes).size();
    VMS_CL(g_classes).push_back(Class{});
    VMS_CL(g_class_index)[this_name] = id;
    VMS_CL(g_class_index)[name] = id;
    VMS_CL(g_classes)[id].name = this_name; VMS_CL(g_classes)[id].flags = class_flags;
    VMS_CL(g_classes)[id].cp = std::move(cp);
    if (super_idx) {
        const std::string super_name = cp_cls_in(VMS_CL(g_classes)[id].cp, super_idx);
        VMS_CL(g_classes)[id].super_id = ensure_class(super_name);
    }
    for (int ix : iface_cp) {
        const std::string iface_name = cp_cls_in(VMS_CL(g_classes)[id].cp, ix);
        VMS_CL(g_classes)[id].interfaces.push_back(ensure_class(iface_name));
    }
    int fc = u2();
    for (int i = 0; i < fc; ++i) {
        Field f; f.flags = u2();
        f.name = cp_utf_in(VMS_CL(g_classes)[id].cp, u2());
        f.desc = cp_utf_in(VMS_CL(g_classes)[id].cp, u2());
        int ac = u2();
        for (int a = 0; a < ac; ++a) {
            int ni = u2(); uint32_t len = u4();
            need(len);
            if (cp_utf_in(VMS_CL(g_classes)[id].cp, ni) == "ConstantValue" && len >= 2) f.const_idx = ru16(&data[p]);
            p += len;
        }
        VMS_CL(g_classes)[id].fields.push_back(f);
    }
    int mc = u2();
    for (int i = 0; i < mc; ++i) {
        Method m; m.flags = u2();
        m.name = cp_utf_in(VMS_CL(g_classes)[id].cp, u2());
        m.desc = cp_utf_in(VMS_CL(g_classes)[id].cp, u2());
        m.native = (m.flags & 0x0100) != 0; m.class_id = id;
        int ac = u2();
        for (int a = 0; a < ac; ++a) {
            int ni = u2(); uint32_t len = u4();
            need(len);
            if (cp_utf_in(VMS_CL(g_classes)[id].cp, ni) == "Code" && len >= 8) {
                size_t q = p;
                size_t attr_end = p + len;
                m.max_stack = ru16(&data[q]);
                m.max_locals = ru16(&data[q + 2]);
                uint32_t clen = ru32(&data[q + 4]);
                if (clen > attr_end - (q + 8)) die("bad code length " + name);
                m.code.assign(data.begin() + q + 8, data.begin() + q + 8 + clen);
                size_t hq = q + 8 + clen;
                if (hq + 2 <= attr_end) {
                    int elen = ru16(&data[hq]); hq += 2;
                    for (int e = 0; e < elen && hq + 8 <= attr_end; ++e) {
                        Handler h;
                        h.start = ru16(&data[hq]); h.end = ru16(&data[hq + 2]);
                        h.pc = ru16(&data[hq + 4]); h.catch_cp = ru16(&data[hq + 6]);
                        m.handlers.push_back(h); hq += 8;
                    }
                }
            }
            p += len;
        }
        VMS_CL(g_classes)[id].methods.push_back(std::move(m));
    }
    layout_class(id);
    bind_library_layout(id, data);
    bind_loading_layout(id, data);
    m3g_batch4::bind_batch5_layout(id, data);
    micro3d_native::bind_layout(id, data);
#ifdef J2ME_P2_ALLOCATION_PROBE_OBSERVER
    p2_probe_bind(id, data); // default-off observer pins the ACTUAL loaded bytes
#endif
    // If loading java/lang/System, mark getProperty as native so midp_bridge can intercept it
    if (this_name == "java/lang/System" || name == "java/lang/System") {
        for (auto& m : VMS_CL(g_classes)[id].methods) {
            if (m.name == "getProperty") {
                m.native = true;
                m.flags |= 0x0100; // ACC_NATIVE
                m.code.clear();
                m.handlers.clear();
            }
        }
    }
    Class& c = VMS_CL(g_classes)[id];
    for (auto& f : c.fields) if (f.is_static && f.const_idx > 0 && f.const_idx < (int)c.cp.size()) {
        const CpEntry& e = c.cp[f.const_idx];
        if (e.tag == 3 || e.tag == 4) c.statics[f.slot] = Value::of_i(e.a);
        else if (e.tag == 5 || e.tag == 6) c.statics[f.slot] = Value::of_l(e.l);
        else if (e.tag == 8) c.statics[f.slot] = Value::of_ref(literal_string(cp_utf(c, e.a)));
    }
    return id;
}

