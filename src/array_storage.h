#ifndef J2ME_VM_ARRAY_STORAGE_H
#define J2ME_VM_ARRAY_STORAGE_H

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <vector>
#include "resource_version.h"
#include "m3g_buffer_ops.h"
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

// The including translation unit must define Value before including this file.
// Each Java element occupies only its JVM storage width. Floating-point values
// use Value's integer fields, preserving their raw bits without conversion.
class ArrayStorage {
public:
    bool reset(const std::string& descriptor, std::size_t length) {
        char kind = 0;
        std::size_t width = 0;
        if (!parse_descriptor(descriptor, kind, width) ||
            length > static_cast<std::size_t>(std::numeric_limits<int32_t>::max()) ||
            length > std::numeric_limits<std::size_t>::max() / width ||
            length > bytes_.max_size() / width) {
            return false;
        }
        // Invalid requests leave the old contents intact. As with std::vector
        // elsewhere in the VM, allocation failure is fatal with -fno-exceptions.
        const std::size_t byte_len = length * width;
        if (byte_len <= bytes_.capacity()) {
            bytes_.assign(byte_len, uint8_t{0});
        } else {
            std::vector<uint8_t> replacement(byte_len, uint8_t{0});
            bytes_.swap(replacement);
        }
        length_ = static_cast<uint32_t>(length);
        width_ = static_cast<uint8_t>(width);
        kind_ = kind;
        ++reference_version_; last_reference_write_=SIZE_MAX;
        layout_version_ = content_version_ = resver::tick(); ++resver::g_stats.array_layout;
        return true;
    }

    std::size_t size() const noexcept { return length_; }
    bool empty() const noexcept { return length_ == 0; }
    bool references() const noexcept { return kind_ == 'R'; }
    char kind() const noexcept { return kind_; }
    uint8_t width() const noexcept { return width_; }
    const uint8_t* raw_data() const noexcept { return bytes_.data(); }
    uint8_t* raw_data_untracked() noexcept { return bytes_.data(); }
    void stamp_content_version(uint64_t clock_val) noexcept { content_version_ = clock_val; }
    void bump_ref_write(std::size_t idx) noexcept { ++reference_version_; last_reference_write_ = idx; }
    uint64_t reference_version() const noexcept { return reference_version_; }
    size_t last_reference_write() const noexcept { return last_reference_write_; }
    std::size_t payload_bytes() const noexcept { return bytes_.size(); }
    std::size_t capacity_bytes() const noexcept { return bytes_.capacity(); }

    // Bulk float access for [F arrays. Byte payloads are copied with memcpy so
    // unaligned storage stays defined; the fast matrix path uses this to avoid
    // 48 per-element Value boxes and 16 separate version bumps.
    bool read_floats(std::size_t index, float* out, std::size_t count) const {
        if (kind_ != 'F' || count > length_ || index > length_ - count) return false;
        std::memcpy(out, bytes_.data() + index * width_, count * sizeof(float));
        return true;
    }
    bool write_floats(std::size_t index, const float* in, std::size_t count) {
        if (kind_ != 'F' || count > length_ || index > length_ - count) return false;
        content_version_ = resver::tick(); ++resver::g_stats.array_content; // P2.5 dirty barrier
        std::memcpy(bytes_.data() + index * width_, in, count * sizeof(float));
        return true;
    }

    bool read_ints(std::size_t index, int32_t* out, std::size_t count) const {
        if (kind_ != 'I' || count > length_ || index > length_ - count) return false;
        std::memcpy(out, bytes_.data() + index * width_, count * sizeof(int32_t));
        return true;
    }
    bool write_ints(std::size_t index, const int32_t* in, std::size_t count) {
        if (kind_ != 'I' || count > length_ || index > length_ - count) return false;
        content_version_ = resver::tick(); ++resver::g_stats.array_content; // P2.5 dirty barrier
        std::memcpy(bytes_.data() + index * width_, in, count * sizeof(int32_t));
        return true;
    }

    // Exact-final-version primitive fill for a VM-owned, non-suspending native
    // call. No allocation, callback, safepoint or version consumer may run here:
    // intermediate set() stamps are deliberately not published. Keep the same
    // final payload, clock and element-write count as count individual set()s,
    // including the existing unsigned wrap semantics. Other kinds fall back.
    bool fill_primitive_preserving_versions(std::size_t index, std::size_t count,
                                           Value value) {
        if ((kind_ != 'I' && kind_ != 'S') || count > length_ ||
            index > length_ - count) return false;
        if (count == 0) return true;
        uint8_t* const begin = bytes_.data() + index * width_;
        if (kind_ == 'I') m3g_buffer::fill(begin, count, static_cast<uint32_t>(value.i));
        else m3g_buffer::fill(begin, count, static_cast<uint16_t>(value.i));
        publish_bulk_element_writes(count);
        return true;
    }

    // The two native Graphics target transfers use distinct, pre-sized buffers.
    // Preserve set()'s final version for import and get()'s read-only behavior
    // for export; neither transfer exposes a mutable VM pointer to the caller.
    bool import_m3g_rgb(const uint8_t* rgb, const uint8_t* alpha, std::size_t count) {
        if (kind_ != 'I' || count != length_ || (count && !rgb)) return false;
        if (!count) return true;
        if (alpha) m3g_buffer::rgb_to_argb<true>(bytes_.data(), rgb, alpha, count);
        else m3g_buffer::rgb_to_argb<false>(bytes_.data(), rgb, nullptr, count);
        publish_bulk_element_writes(count);
        return true;
    }
    bool export_m3g_rgb(uint8_t* rgb, std::size_t stride, std::size_t top,
                        std::size_t left, std::size_t rows, std::size_t columns) const {
        if (kind_ != 'I' || !stride || left > stride || columns > stride - left) return false;
        const std::size_t height = length_ / stride;
        if (height * stride != length_ || top > height || rows > height - top) return false;
        if (!rows || !columns) return true;
        if (!rgb) return false;
        std::size_t i = top * stride + left;
        if (columns == stride) {
            m3g_buffer::argb_to_rgb(rgb + 3 * i, bytes_.data() + 4 * i, rows * stride);
        } else {
            for (std::size_t row = 0; row < rows; ++row, i += stride)
                m3g_buffer::argb_to_rgb(rgb + 3 * i, bytes_.data() + 4 * i, columns);
        }
        return true;
    }
    // Prefix-bounded variants for callers whose backing [I array may be reused
    // across smaller render targets (e.g. Micro3D Graphics3D.frameBuffer).
    bool import_m3g_rgb_prefix(const uint8_t* rgb, const uint8_t* alpha, std::size_t count) {
        if (kind_ != 'I' || count > length_ || (count && !rgb)) return false;
        if (!count) return true;
        if (alpha) m3g_buffer::rgb_to_argb<true>(bytes_.data(), rgb, alpha, count);
        else m3g_buffer::rgb_to_argb<false>(bytes_.data(), rgb, nullptr, count);
        publish_bulk_element_writes(count);
        return true;
    }
    bool import_m3g_rgb_rect(const uint8_t* rgb, const uint8_t* alpha,
                             std::size_t stride, std::size_t height,
                             std::size_t top, std::size_t left,
                             std::size_t rows, std::size_t columns) {
        if (kind_ != 'I' || !stride || !height || stride > length_ / height ||
            left > stride || columns > stride - left ||
            top > height || rows > height - top) return false;
        if (!rows || !columns) return true;
        if (!rgb) return false;
        std::size_t i = top * stride + left;
        if (columns == stride) {
            const std::size_t n = rows * stride;
            if (alpha) m3g_buffer::rgb_to_argb<true>(bytes_.data() + 4 * i, rgb + 3 * i, alpha + i, n);
            else m3g_buffer::rgb_to_argb<false>(bytes_.data() + 4 * i, rgb + 3 * i, nullptr, n);
        } else {
            for (std::size_t row = 0; row < rows; ++row, i += stride) {
                if (alpha) m3g_buffer::rgb_to_argb<true>(bytes_.data() + 4 * i, rgb + 3 * i, alpha + i, columns);
                else m3g_buffer::rgb_to_argb<false>(bytes_.data() + 4 * i, rgb + 3 * i, nullptr, columns);
            }
        }
        publish_bulk_element_writes(rows * columns);
        return true;
    }
    bool export_m3g_rgb_prefix(uint8_t* rgb, std::size_t stride, std::size_t height,
                               std::size_t top, std::size_t left,
                               std::size_t rows, std::size_t columns) const {
        if (kind_ != 'I' || !stride || !height || stride > length_ / height ||
            left > stride || columns > stride - left ||
            top > height || rows > height - top) return false;
        if (!rows || !columns) return true;
        if (!rgb) return false;
        std::size_t i = top * stride + left;
        if (columns == stride) {
            m3g_buffer::argb_to_rgb(rgb + 3 * i, bytes_.data() + 4 * i, rows * stride);
        } else {
            for (std::size_t row = 0; row < rows; ++row, i += stride)
                m3g_buffer::argb_to_rgb(rgb + 3 * i, bytes_.data() + 4 * i, columns);
        }
        return true;
    }

    // Bulk float geometry transforms for VM-owned native M3G calls. Preserve
    // Java's exact row-major evaluation order, byte-safe memcpy load/store,
    // and exact per-element final content version and write count.
    bool transform_floats_4(const float m[16]) {
        if (kind_ != 'F' || (length_ & 3u)) return false;
        if (!length_) return true;
        uint8_t* const p = bytes_.data();
#if defined(__ARM_NEON)
        const float c0_arr[4] = {m[0], m[4], m[8],  m[12]};
        const float c1_arr[4] = {m[1], m[5], m[9],  m[13]};
        const float c2_arr[4] = {m[2], m[6], m[10], m[14]};
        const float c3_arr[4] = {m[3], m[7], m[11], m[15]};
        const float32x4_t c0 = vld1q_f32(c0_arr);
        const float32x4_t c1 = vld1q_f32(c1_arr);
        const float32x4_t c2 = vld1q_f32(c2_arr);
        const float32x4_t c3 = vld1q_f32(c3_arr);
        if ((reinterpret_cast<std::uintptr_t>(p) & 3u) == 0u) {
            float* fp = reinterpret_cast<float*>(p);
            for (std::size_t i = 0; i < length_; i += 4) {
                float32x4_t acc = vaddq_f32(vmulq_n_f32(c0, fp[i]), vmulq_n_f32(c1, fp[i + 1]));
                acc = vaddq_f32(acc, vmulq_n_f32(c2, fp[i + 2]));
                acc = vaddq_f32(acc, vmulq_n_f32(c3, fp[i + 3]));
                vst1q_f32(fp + i, acc);
            }
        } else {
            for (std::size_t i = 0; i < length_; i += 4) {
                float v[4], o[4];
                std::memcpy(v, p + i * sizeof(float), sizeof(v));
                float32x4_t acc = vaddq_f32(vmulq_n_f32(c0, v[0]), vmulq_n_f32(c1, v[1]));
                acc = vaddq_f32(acc, vmulq_n_f32(c2, v[2]));
                acc = vaddq_f32(acc, vmulq_n_f32(c3, v[3]));
                vst1q_f32(o, acc);
                std::memcpy(p + i * sizeof(float), o, sizeof(o));
            }
        }
#else
        for (std::size_t i = 0; i < length_; i += 4) {
            float v[4], o[4];
            std::memcpy(v, p + i * sizeof(float), sizeof(v));
            for (int r = 0; r < 4; ++r)
                o[r] = m[4 * r] * v[0] + m[4 * r + 1] * v[1] + m[4 * r + 2] * v[2] + m[4 * r + 3] * v[3];
            std::memcpy(p + i * sizeof(float), o, sizeof(o));
        }
#endif
        publish_bulk_element_writes(length_);
        return true;
    }
    bool transform_floats_2(const float m[16]) {
        if (kind_ != 'F' || (length_ & 1u)) return false;
        if (!length_) return true;
        uint8_t* const p = bytes_.data();
        for (std::size_t i = 0; i < length_; i += 2) {
            float v[2], o[2];
            std::memcpy(v, p + i * sizeof(float), sizeof(v));
            o[0] = m[0] * v[0] + m[1] * v[1] + m[3];
            o[1] = m[4] * v[0] + m[5] * v[1] + m[7];
            std::memcpy(p + i * sizeof(float), o, sizeof(o));
        }
        publish_bulk_element_writes(length_);
        return true;
    }
    bool transform_vertices_from(const ArrayStorage& src, std::size_t count, int dims,
                                 bool w_one, const float m[16]) {
        if (this == &src || kind_ != 'F' || (dims != 2 && dims != 3)) return false;
        if (src.kind_ != 'B' && src.kind_ != 'S') return false;
        if (count > length_ / 4u || count > src.length_ / std::size_t(dims)) return false;
        if (!count) return true;
        const float w = w_one ? 1.0f : 0.0f;
        uint8_t* const dst = bytes_.data();
        const uint8_t* const in = src.bytes_.data();
#if defined(__ARM_NEON)
        const float c0_arr[4] = {m[0], m[4], m[8],  m[12]};
        const float c1_arr[4] = {m[1], m[5], m[9],  m[13]};
        const float c2_arr[4] = {m[2], m[6], m[10], m[14]};
        const float c3_arr[4] = {m[3] * w, m[7] * w, m[11] * w, m[15] * w};
        const float32x4_t c0 = vld1q_f32(c0_arr);
        const float32x4_t c1 = vld1q_f32(c1_arr);
        const float32x4_t c2 = vld1q_f32(c2_arr);
        const float32x4_t c3 = vld1q_f32(c3_arr);
        const bool dst_aligned = (reinterpret_cast<std::uintptr_t>(dst) & 3u) == 0u;
        float* const dfp = dst_aligned ? reinterpret_cast<float*>(dst) : nullptr;
        if (src.kind_ == 'B') {
            for (std::size_t i = 0; i < count; ++i) {
                const std::size_t s = i * std::size_t(dims);
                const float x = float(static_cast<int8_t>(in[s]));
                const float y = float(static_cast<int8_t>(in[s + 1]));
                const float z = dims == 3 ? float(static_cast<int8_t>(in[s + 2])) : 0.0f;
                float32x4_t acc = vaddq_f32(vmulq_n_f32(c0, x), vmulq_n_f32(c1, y));
                acc = vaddq_f32(acc, vmulq_n_f32(c2, z));
                acc = vaddq_f32(acc, c3);
                if (dfp) { vst1q_f32(dfp + i * 4u, acc); }
                else { float o[4]; vst1q_f32(o, acc); std::memcpy(dst + i * 4 * sizeof(float), o, sizeof(o)); }
            }
        } else {
            const bool src_aligned = (reinterpret_cast<std::uintptr_t>(in) & 1u) == 0u;
            const int16_t* const sin = src_aligned ? reinterpret_cast<const int16_t*>(in) : nullptr;
            for (std::size_t i = 0; i < count; ++i) {
                const std::size_t s = i * std::size_t(dims);
                float x, y, z;
                if (sin) {
                    x = float(sin[s]); y = float(sin[s + 1]); z = dims == 3 ? float(sin[s + 2]) : 0.0f;
                } else {
                    int16_t raw[3] = {0, 0, 0};
                    std::memcpy(raw, in + s * sizeof(int16_t), std::size_t(dims) * sizeof(int16_t));
                    x = float(raw[0]); y = float(raw[1]); z = dims == 3 ? float(raw[2]) : 0.0f;
                }
                float32x4_t acc = vaddq_f32(vmulq_n_f32(c0, x), vmulq_n_f32(c1, y));
                acc = vaddq_f32(acc, vmulq_n_f32(c2, z));
                acc = vaddq_f32(acc, c3);
                if (dfp) { vst1q_f32(dfp + i * 4u, acc); }
                else { float o[4]; vst1q_f32(o, acc); std::memcpy(dst + i * 4 * sizeof(float), o, sizeof(o)); }
            }
        }
#else
        if (src.kind_ == 'B') {
            for (std::size_t i = 0; i < count; ++i) {
                const std::size_t s = i * std::size_t(dims);
                const float x = float(static_cast<int8_t>(in[s]));
                const float y = float(static_cast<int8_t>(in[s + 1]));
                const float z = dims == 3 ? float(static_cast<int8_t>(in[s + 2])) : 0.0f;
                float o[4];
                for (int r = 0; r < 4; ++r)
                    o[r] = m[4 * r] * x + m[4 * r + 1] * y + m[4 * r + 2] * z + m[4 * r + 3] * w;
                std::memcpy(dst + i * 4 * sizeof(float), o, sizeof(o));
            }
        } else {
            for (std::size_t i = 0; i < count; ++i) {
                const std::size_t s = i * std::size_t(dims);
                int16_t raw[3] = {0, 0, 0};
                std::memcpy(raw, in + s * sizeof(int16_t), std::size_t(dims) * sizeof(int16_t));
                const float x = float(raw[0]);
                const float y = float(raw[1]);
                const float z = dims == 3 ? float(raw[2]) : 0.0f;
                float o[4];
                for (int r = 0; r < 4; ++r)
                    o[r] = m[4 * r] * x + m[4 * r + 1] * y + m[4 * r + 2] * z + m[4 * r + 3] * w;
                std::memcpy(dst + i * 4 * sizeof(float), o, sizeof(o));
            }
        }
#endif
        publish_bulk_element_writes(count * 4u);
        return true;
    }

    Value get(std::size_t index) const {
        assert(index < length_);
        const uint8_t* element = bytes_.data() + index * width_;
        switch (kind_) {
        case 'Z': return Value::of_i(element[0] & 1u);
        case 'B': {
            const int32_t bits = element[0];
            return Value::of_i(bits < 128 ? bits : bits - 256);
        }
        case 'C': return Value::of_i(load<uint16_t>(element));
        case 'S': {
            const int32_t bits = load<uint16_t>(element);
            return Value::of_i(bits < 32768 ? bits : bits - 65536);
        }
        case 'I':
        case 'F': return Value::of_i(load<int32_t>(element));
        case 'J':
        case 'D': return Value::of_l(load<int64_t>(element));
        case 'R': return Value::of_ref(load<int32_t>(element));
        default: assert(false); return Value::of_i(0);
        }
    }

    void set(std::size_t index, Value value) {
        assert(index < length_);
        content_version_ = resver::tick(); ++resver::g_stats.array_content; // P2.5 dirty barrier
        uint8_t* element = bytes_.data() + index * width_;
        switch (kind_) {
        case 'Z': element[0] = static_cast<uint8_t>(value.i) & 1u; break;
        case 'B': element[0] = static_cast<uint8_t>(value.i); break;
        case 'C':
        case 'S': store(element, static_cast<uint16_t>(value.i)); break;
        case 'I':
        case 'F': store(element, value.i); break;
        case 'J':
        case 'D': store(element, value.l); break;
        case 'R': { const int32_t ref=value.ref; store(element, ref); ++reference_version_; last_reference_write_=index; break; }
        default: assert(false); break;
        }
    }

    // The caller performs Java reference assignability checks. Reference array
    // descriptors share the same storage kind; primitive kinds must match.
    bool copy_from(const ArrayStorage& source, std::size_t source_index,
                   std::size_t destination_index, std::size_t count) {
        if (kind_ == 0 || kind_ != source.kind_ ||
            source_index > source.length_ || destination_index > length_ ||
            count > source.length_ - source_index ||
            count > length_ - destination_index) {
            return false;
        }
        if (count != 0) {
            std::memmove(bytes_.data() + destination_index * width_,
                         source.bytes_.data() + source_index * width_,
                         count * width_);
            content_version_ = resver::tick(); ++resver::g_stats.array_content; // P2.5 dirty barrier
            if(references()){++reference_version_;last_reference_write_=SIZE_MAX;}
        }
        return true;
    }

    const uint8_t* byte_data() const {
        return kind_ == 'B' || kind_ == 'Z' ? bytes_.data() : nullptr;
    }

    // P2.5: the mutable byte view IS a write barrier (short borrow: write immediately, keep nothing).
    // Read-only callers use the const overload / read_bytes().
    uint8_t* byte_data() {
        if (kind_ != 'B' && kind_ != 'Z') return nullptr;
        content_version_ = resver::tick(); ++resver::g_stats.array_view;
        return bytes_.data();
    }
    const uint8_t* read_bytes() const { return byte_data(); }
    uint64_t layout_version() const { return layout_version_; }
    uint64_t content_version() const { return content_version_; }
    // Raw payload for verification hashing only (read-only).
    const uint8_t* raw_payload() const { return bytes_.data(); }
    const int32_t* ref_data() const {
        return kind_ == 'R' ? reinterpret_cast<const int32_t*>(bytes_.data()) : nullptr;
    }
    // Untracked raw [I write pointer for VM-owned bulk loops that publish their
    // exact element-write count via publish_bulk_element_writes() before returning.
    int32_t* raw_int_write_untracked() {
        return kind_ == 'I' ? reinterpret_cast<int32_t*>(bytes_.data()) : nullptr;
    }
    void clear_to_empty() {
        if (!bytes_.empty() || bytes_.capacity() > 0) {
            std::vector<uint8_t>().swap(bytes_);
        }
        length_ = 0;
        width_ = 0;
        kind_ = 0;
        reference_version_ = 0;
        layout_version_ = 0;
        content_version_ = 0;
        last_reference_write_ = SIZE_MAX;
    }
    void recycle_to_empty() {
        if (bytes_.capacity() > 256u) {
            std::vector<uint8_t>().swap(bytes_);
        } else {
            bytes_.clear();
        }
        length_ = 0;
        width_ = 0;
        kind_ = 0;
        reference_version_ = 0;
        layout_version_ = 0;
        content_version_ = 0;
        last_reference_write_ = SIZE_MAX;
    }
    const int32_t* int_data() const {
        return kind_ == 'I' || kind_ == 'F' ? reinterpret_cast<const int32_t*>(bytes_.data()) : nullptr;
    }
    int32_t* int_data() {
        if (kind_ != 'I' && kind_ != 'F') return nullptr;
        content_version_ = resver::tick(); ++resver::g_stats.array_view;
        return reinterpret_cast<int32_t*>(bytes_.data());
    }
    const int16_t* short_data() const {
        return kind_ == 'S' || kind_ == 'C' ? reinterpret_cast<const int16_t*>(bytes_.data()) : nullptr;
    }
    int16_t* short_data() {
        if (kind_ != 'S' && kind_ != 'C') return nullptr;
        content_version_ = resver::tick(); ++resver::g_stats.array_view;
        return reinterpret_cast<int16_t*>(bytes_.data());
    }
    // Same final payload/stamps as count float set() calls. VM-owned native
    // caller only: no Java callback, allocation, safepoint or version observer
    // may run while the bytes are copied and their final stamp is published.
    bool copy_floats_preserving_versions(std::size_t index, const float* in, std::size_t count) {
        if (kind_ != 'F' || count > length_ || index > length_ - count) return false;
        if (!count) return true;
        if (!in) return false;
        std::memcpy(bytes_.data() + index * sizeof(float), in, count * sizeof(float));
        publish_bulk_element_writes(count);
        return true;
    }
    // A single Java primitive-arraycopy destination barrier, not an element
    // store or a dirty read-view. Only bounded B/S copies use this lease; the
    // native caller must finish without callbacks/GC and must not retain it.
    uint8_t* begin_primitive_copy_write(char expected_kind) {
        if ((expected_kind != 'B' && expected_kind != 'S') || kind_ != expected_kind) return nullptr;
        content_version_ = resver::tick(); ++resver::g_stats.array_content;
        return bytes_.data();
    }
    void publish_bulk_element_writes(std::size_t count) {
        if (!count) return;
        resver::g_clock += static_cast<uint64_t>(count);
        content_version_ = resver::g_clock;
        resver::g_stats.array_content += static_cast<uint64_t>(count);
    }

private:
    // Hot fields first so Obj's primary cache line covers bytes_/length_/width_/kind_.
    std::vector<uint8_t> bytes_;
    uint32_t length_ = 0;
    uint8_t width_ = 0;
    char kind_ = 0;
    uint64_t reference_version_ = 0;
    uint64_t layout_version_ = 0, content_version_ = 0;
    size_t last_reference_write_ = SIZE_MAX;
    template <typename T>
    static T load(const uint8_t* source) {
        T result;
        std::memcpy(&result, source, sizeof(result));
        return result;
    }

    template <typename T>
    static void store(uint8_t* destination, T value) {
        std::memcpy(destination, &value, sizeof(value));
    }

    static bool parse_descriptor(const std::string& descriptor, char& kind,
                                 std::size_t& width) {
        if (descriptor.size() < 2 || descriptor[0] != '[') return false;
        std::size_t dimensions = 0;
        while (dimensions < descriptor.size() && descriptor[dimensions] == '[') {
            ++dimensions;
        }
        if (dimensions > 255 || dimensions == descriptor.size()) return false;
        const char leaf = descriptor[dimensions];
        if (leaf == 'L') {
            if (descriptor.size() < dimensions + 3 || descriptor.back() != ';') {
                return false;
            }
            // A nonempty internal class name consists of nonempty slash-separated
            // names, with no descriptor punctuation, dots, or embedded NULs.
            bool segment_empty = true;
            for (std::size_t i = dimensions + 1; i + 1 < descriptor.size(); ++i) {
                const char c = descriptor[i];
                if (c == '.' || c == ';' || c == '[' || c == '\0') return false;
                if (c == '/') {
                    if (segment_empty) return false;
                    segment_empty = true;
                } else {
                    segment_empty = false;
                }
            }
            if (segment_empty) return false;
        } else {
            if (dimensions + 1 != descriptor.size()) return false;
            switch (leaf) {
            case 'Z': case 'B': case 'C': case 'S':
            case 'I': case 'F': case 'J': case 'D': break;
            default: return false;
            }
        }

        kind = dimensions > 1 || leaf == 'L' ? 'R' : leaf;
        switch (kind) {
        case 'Z': case 'B': width = 1; break;
        case 'C': case 'S': width = 2; break;
        case 'I': case 'F': case 'R': width = 4; break;
        case 'J': case 'D': width = 8; break;
        default: return false;
        }
        return true;
    }
};

#endif // J2ME_VM_ARRAY_STORAGE_H
