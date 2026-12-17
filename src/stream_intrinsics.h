#ifndef J2ME_VM_STREAM_INTRINSICS_H
#define J2ME_VM_STREAM_INTRINSICS_H

// This header follows the VM's object, method, field and exception helpers.
// Classify the resolved method, never the constant-pool owner. In particular,
// inherited methods and invokespecial still require an exact runtime class.
enum StreamIntrinsicKind {
    StreamNone, StreamRead, StreamReadBytes, StreamAvailable, StreamSkip,
    StreamMark, StreamReset, StreamUnsignedByte, StreamUnsignedShort, StreamInt
};
static int stream_intrinsic_kind(const Method* method) {
    if (!method || method->native || (method->flags & (0x0008 | 0x0020))) return StreamNone;
    const std::string& owner = VMS_CL(g_classes)[method->class_id].name;
    const std::string& name = method->name;
    const std::string& desc = method->desc;
    if (owner == "java/io/ByteArrayInputStream") {
        if (name == "read" && desc == "()I") return StreamRead;
        if (name == "read" && desc == "([BII)I") return StreamReadBytes;
        if (name == "available" && desc == "()I") return StreamAvailable;
        if (name == "skip" && desc == "(J)J") return StreamSkip;
        if (name == "mark" && desc == "(I)V") return StreamMark;
        if (name == "reset" && desc == "()V") return StreamReset;
    } else if (owner == "java/io/DataInputStream" && desc == "()I") {
        if (name == "readUnsignedByte") return StreamUnsignedByte;
        if (name == "readUnsignedShort") return StreamUnsignedShort;
        if (name == "readInt") return StreamInt;
    }
    return StreamNone;
}
static bool stream_intrinsic_dispatch(int kind, const Method* method, Value* args, Value& result) {
    auto& heap = VMS_HEAP(g_heap);
    auto& classes = VMS_CL(g_classes);
    const int receiver = args[0].ref;
    if (receiver <= 0 || size_t(receiver) >= heap.size() ||
        heap[size_t(receiver)].cls != method->class_id) return false;
    int stream = receiver;
    const bool data_input = kind >= StreamUnsignedByte;
    if (data_input) {
        Class& mc = classes[size_t(method->class_id)];
        int in_slot = mc.stream_in_slot;
        if (in_slot == -2) {
            Field* input = find_field(method->class_id, "in", "Ljava/io/InputStream;");
            in_slot = input ? input->slot : -1;
            mc.stream_in_slot = in_slot;
        }
        if (in_slot < 0 || size_t(in_slot) >= heap[size_t(receiver)].fields.size()) return false;
        stream = heap[size_t(receiver)].fields[size_t(in_slot)].ref;
        // Let the Java method deliver null/foreign-input behavior. Calling a
        // subclass's inherited read may itself contain overridden operations.
        if (stream <= 0 || size_t(stream) >= heap.size()) return false;
        int cls = heap[size_t(stream)].cls;
        if (cls < 0 || size_t(cls) >= classes.size()) return false;
        const Class& sc = classes[size_t(cls)];
        if (sc.stream_buf_slot < 0 && sc.name != "java/io/ByteArrayInputStream") return false;
    }
    const int cls = heap[size_t(stream)].cls;
    Class& sc = classes[size_t(cls)];
    if (sc.stream_pos_slot == -2) {
        Field* pos_field = find_field(cls, "pos", "I");
        Field* count_field = find_field(cls, "count", "I");
        Field* mark_field = find_field(cls, "mark", "I");
        Field* buf_field = find_field(cls, "buf", "[B");
        if (pos_field && count_field && mark_field && buf_field) {
            sc.stream_pos_slot = pos_field->slot;
            sc.stream_count_slot = count_field->slot;
            sc.stream_mark_slot = mark_field->slot;
            sc.stream_buf_slot = buf_field->slot;
        } else {
            sc.stream_pos_slot = -1;
            sc.stream_count_slot = -1;
            sc.stream_mark_slot = -1;
            sc.stream_buf_slot = -1;
        }
    }
    if (sc.stream_pos_slot < 0) return false;
    const size_t pos_slot = size_t(sc.stream_pos_slot);
    const size_t count_slot = size_t(sc.stream_count_slot);
    const size_t mark_slot = size_t(sc.stream_mark_slot);
    const size_t buf_slot = size_t(sc.stream_buf_slot);
    Obj& source = heap[size_t(stream)];
    int32_t pos = source.fields[pos_slot].i;
    const int32_t count = source.fields[count_slot].i;
    if (kind == StreamAvailable) {
        result = Value::of_i(int_bits(uint32_t(count) - uint32_t(pos))); return true;
    }
    if (kind == StreamMark) {
        source.fields[mark_slot] = Value::of_i(pos); return true;
    }
    if (kind == StreamReset) {
        source.fields[pos_slot] = source.fields[mark_slot]; return true;
    }
    if (kind == StreamSkip) {
        int64_t skipped = args[1].l;
        if (skipped <= 0) skipped = 0;
        else skipped = std::min<int64_t>(skipped, int_bits(uint32_t(count) - uint32_t(pos)));
        source.fields[pos_slot] = Value::of_i(int_bits(uint32_t(pos) + uint32_t(skipped)));
        result = Value::of_l(skipped); return true;
    }
    if (kind == StreamReadBytes) {
        const int dst = args[1].ref, off = args[2].i, len = args[3].i;
        // Java checks the destination and range before zero length and EOF.
        if (!dst) return false;
        if (dst < 0 || size_t(dst) >= heap.size() || !heap[size_t(dst)].is_array || heap[size_t(dst)].elems.kind() != 'B') return false;
        if (off < 0 || len < 0 || off > (int)heap[size_t(dst)].elems.size() - len) {
            return false;
        }
        if (!len) { result = Value::of_i(0); return true; }
        if (pos >= count) { result = Value::of_i(-1); return true; }
    } else if (pos >= count) {
        if (data_input) return false;
        result = Value::of_i(-1);
        return true;
    }
    const int buf = source.fields[buf_slot].ref;
    // Corrupted/protected state must retain Java's exception and mutation order.
    if (buf <= 0 || size_t(buf) >= heap.size() || !heap[size_t(buf)].is_array || heap[size_t(buf)].elems.kind() != 'B' ||
        pos < 0 || count < pos || size_t(count) > heap[size_t(buf)].elems.size()) return false;
    if (kind == StreamReadBytes) {
        const int amount = std::min(args[3].i, count - pos);
        if (!heap[size_t(args[1].ref)].elems.copy_from(heap[size_t(buf)].elems, pos, args[2].i, amount)) return false;
        source.fields[pos_slot] = Value::of_i(pos + amount);
        result = Value::of_i(amount); return true;
    }
    const int needed = kind == StreamUnsignedShort ? 2 : kind == StreamInt ? 4 : 1;
    const int amount = std::min(needed, count - pos);
    // Java constructs the exception itself, preserving its null message,
    // initialization and stack trace. Retry before consuming partial input;
    // the sequential Java reads consume the remainder in their normal order.
    if (amount != needed) return false;
    const uint8_t* bytes = heap[size_t(buf)].elems.read_bytes();
    uint32_t value = 0;
    if (needed == 1) value = bytes[pos];
    else if (needed == 2) value = (uint32_t(bytes[pos]) << 8) | bytes[pos + 1];
    else value = (uint32_t(bytes[pos]) << 24) | (uint32_t(bytes[pos + 1]) << 16) | (uint32_t(bytes[pos + 2]) << 8) | bytes[pos + 3];
    source.fields[pos_slot] = Value::of_i(pos + amount);
    result = Value::of_i(int_bits(value));
    return true;
}

#endif
