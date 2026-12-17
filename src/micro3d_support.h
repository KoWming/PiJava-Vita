#pragma once
// Private Micro3D/MIDP pixel transfer. All owning state stays in Java Graphics,
// Images and arrays. No allocation, callback, suspension or retained pointer.
// Uses local ARM NEON m3g_buffer helpers when target_copy_allowed() holds,
// preserving exact resource versions and full scalar + alpha-plane fallback.
struct Micro3DTargetView {
    int target = 0, width = 0, height = 0;
    const std::vector<uint8_t>* pixels = nullptr;
    const std::vector<uint8_t>* alpha = nullptr;
};

static bool micro3d_target_view(int graphics, Micro3DTargetView& out) {
    if (graphics <= 0 || size_t(graphics) >= VMS_HEAP(g_heap).size()) return false;
    auto it = VMS_RS(g_gfx_target).find(graphics);
    if (it == VMS_RS(g_gfx_target).end()) return false;
    const int cls = VMS_HEAP(g_heap)[size_t(graphics)].cls;
    if (cls < 0 || size_t(cls) >= VMS_CL(g_classes).size() ||
        VMS_CL(g_classes)[size_t(cls)].name != "javax/microedition/lcdui/Graphics") return false;
    out.target = it->second;
    if (out.target == 0) {
        out.width = VMS_RS(g_screen_w);
        out.height = VMS_RS(g_screen_h);
        out.pixels = &VMS_RS(g_fb);
        out.alpha = nullptr;
    } else {
        if (out.target <= 0 || size_t(out.target) >= VMS_HEAP(g_heap).size()) return false;
        const auto& image = VMS_HEAP(g_heap)[size_t(out.target)];
        if (image.cls < 0 || size_t(image.cls) >= VMS_CL(g_classes).size()) return false;
        const auto* flag = find_field(image.cls, "mutable", "Z");
        if (!flag || flag->is_static || flag->slot < 0 ||
            size_t(flag->slot) >= image.fields.size() || !image.fields[size_t(flag->slot)].i) return false;
        out.width = image.width;
        out.height = image.height;
        out.pixels = &image.pixels;
        out.alpha = &image.alpha;
    }
    if (out.width <= 0 || out.height <= 0) return false;
    const uint64_t count = uint64_t(out.width) * uint64_t(out.height);
    return count <= INT32_MAX &&
           out.pixels->size() == count * 3 &&
           (!out.alpha || out.alpha->empty() || out.alpha->size() == count);
}

static int micro3d_target_dimension(int graphics, bool height) {
    Micro3DTargetView target;
    if (!micro3d_target_view(graphics, target)) return 0;
    return height ? target.height : target.width;
}

static ArrayStorage* micro3d_int_array(int array, size_t min_len) {
    if (array <= 0 || size_t(array) >= VMS_HEAP(g_heap).size()) return nullptr;
    auto& obj = VMS_HEAP(g_heap)[size_t(array)];
    return (obj.is_array && obj.array_desc == "[I" && obj.elems.size() >= min_len) ? &obj.elems : nullptr;
}

static bool micro3d_read_target(int graphics, int array, int x = 0, int y = 0, int width = INT32_MAX, int height = INT32_MAX) {
    Micro3DTargetView target;
    if (width < 0 || height < 0 || !micro3d_target_view(graphics, target)) return false;
    const size_t count = size_t(target.width) * size_t(target.height);
    auto* dest = micro3d_int_array(array, count);
    if (!dest) return false;
    const auto clip = raster_primitives::intersect(
        {0, 0, target.width, target.height},
        {x, y, int64_t(x) + width, int64_t(y) + height});
    if (clip.left >= clip.right || clip.top >= clip.bottom) return true;
    const uint8_t* alpha = (target.alpha && !target.alpha->empty()) ? target.alpha->data() : nullptr;
    const size_t rows = size_t(clip.bottom - clip.top);
    const size_t columns = size_t(clip.right - clip.left);
    auto& policy = VMS_RS(m3g_primitive_fill);
    if (policy.target_copy_allowed(r4::state.active, VMS_EXEC(g_execution_profile).enabled)) {
#if defined(J2ME_P7_WORKER_H)
        int32_t* raw_dst = dest->int_data();
        if (raw_dst && !r4::state.active && p7::pool().enabled() &&
            rows >= 24 && rows * columns >= 24576) {
            const uint8_t* rgb_src = target.pixels->data();
            const size_t tw = size_t(target.width);
            const size_t top = size_t(clip.top), left = size_t(clip.left);
            uint8_t* dst_bytes = reinterpret_cast<uint8_t*>(raw_dst);
            p7::pool().parallel_3way([&](int band) {
                const size_t r0 = (rows * size_t(band)) / 3u;
                const size_t r1 = (rows * size_t(band + 1)) / 3u;
                if (r0 >= r1) return;
                size_t i = (top + r0) * tw + left;
                if (columns == tw) {
                    const size_t n = (r1 - r0) * tw;
                    if (alpha) m3g_buffer::rgb_to_argb<true>(dst_bytes + 4 * i, rgb_src + 3 * i, alpha + i, n);
                    else m3g_buffer::rgb_to_argb<false>(dst_bytes + 4 * i, rgb_src + 3 * i, nullptr, n);
                } else {
                    for (size_t rr = r0; rr < r1; ++rr, i += tw) {
                        if (alpha) m3g_buffer::rgb_to_argb<true>(dst_bytes + 4 * i, rgb_src + 3 * i, alpha + i, columns);
                        else m3g_buffer::rgb_to_argb<false>(dst_bytes + 4 * i, rgb_src + 3 * i, nullptr, columns);
                    }
                }
            });
            dest->publish_bulk_element_writes(rows * columns);
            return true;
        }
#endif
        if (dest->import_m3g_rgb_rect(target.pixels->data(), alpha, size_t(target.width), size_t(target.height),
                                      size_t(clip.top), size_t(clip.left), rows, columns)) {
            return true;
        }
    }
    for (int64_t yy = clip.top; yy < clip.bottom; ++yy) {
        for (int64_t xx = clip.left; xx < clip.right; ++xx) {
            const size_t i = size_t(yy) * size_t(target.width) + size_t(xx);
            const uint32_t a = alpha ? uint32_t(alpha[i]) : 255u;
            const uint32_t pixel = (a << 24) |
                (uint32_t((*target.pixels)[i * 3]) << 16) |
                (uint32_t((*target.pixels)[i * 3 + 1]) << 8) |
                uint32_t((*target.pixels)[i * 3 + 2]);
            dest->set(i, Value::of_i(int_bits(pixel)));
        }
    }
    return true;
}

static bool micro3d_write_target(int graphics, int array, int x, int y, int width, int height) {
    Micro3DTargetView target;
    if (width < 0 || height < 0 || !micro3d_target_view(graphics, target)) return false;
    const size_t count = size_t(target.width) * size_t(target.height);
    const auto* src = micro3d_int_array(array, count);
    if (!src) return false;
    const auto clip = raster_primitives::intersect(
        {0, 0, target.width, target.height},
        {x, y, int64_t(x) + width, int64_t(y) + height});
    if (clip.left >= clip.right || clip.top >= clip.bottom) return true;
    // Validation is complete. Borrow writable target buffers only at commit time.
    int w = 0, h = 0;
    auto* pixels = pixels_of(target.target, w, h);
    if (!pixels || w != target.width || h != target.height || pixels->size() != count * 3) return false;
    auto* alpha = (target.target && target.alpha && !target.alpha->empty())
        ? &VMS_HEAP(g_heap)[size_t(target.target)].alpha : nullptr;
    const size_t rows = size_t(clip.bottom - clip.top);
    const size_t columns = size_t(clip.right - clip.left);
    auto& policy = VMS_RS(m3g_primitive_fill);
    if (!alpha &&
        policy.target_copy_allowed(r4::state.active, VMS_EXEC(g_execution_profile).enabled)) {
#if defined(J2ME_P7_WORKER_H)
        const int32_t* raw_src = src->int_data();
        if (raw_src && !r4::state.active && p7::pool().enabled() &&
            rows >= 24 && rows * columns >= 24576) {
            uint8_t* rgb_dst = pixels->data();
            const uint8_t* src_bytes = reinterpret_cast<const uint8_t*>(raw_src);
            const size_t tw = size_t(target.width);
            const size_t top = size_t(clip.top), left = size_t(clip.left);
            p7::pool().parallel_3way([&](int band) {
                const size_t r0 = (rows * size_t(band)) / 3u;
                const size_t r1 = (rows * size_t(band + 1)) / 3u;
                if (r0 >= r1) return;
                size_t i = (top + r0) * tw + left;
                if (columns == tw) {
                    m3g_buffer::argb_to_rgb(rgb_dst + 3 * i, src_bytes + 4 * i, (r1 - r0) * tw);
                } else {
                    for (size_t rr = r0; rr < r1; ++rr, i += tw)
                        m3g_buffer::argb_to_rgb(rgb_dst + 3 * i, src_bytes + 4 * i, columns);
                }
            });
            if (!target.target) VMS_RS(g_fb_dirty) = true;
            return true;
        }
#endif
        if (src->export_m3g_rgb_prefix(pixels->data(), size_t(target.width), size_t(target.height),
                                       size_t(clip.top), size_t(clip.left), rows, columns)) {
            if (!target.target) VMS_RS(g_fb_dirty) = true;
            return true;
        }
    }
    if (const int32_t* raw_src = src->int_data()) {
        uint8_t* const px = pixels->data();
        uint8_t* const al = alpha ? alpha->data() : nullptr;
        const size_t tw = size_t(target.width);
        for (int64_t yy = clip.top; yy < clip.bottom; ++yy) {
            const size_t row_off = size_t(yy) * tw + size_t(clip.left);
            const int32_t* srow = raw_src + row_off;
            uint8_t* prow = px + row_off * 3u;
            uint8_t* arow = al ? (al + row_off) : nullptr;
            for (size_t c = 0; c < columns; ++c) {
                const uint32_t pixel = uint32_t(srow[c]);
                prow[c * 3u + 0u] = uint8_t(pixel >> 16);
                prow[c * 3u + 1u] = uint8_t(pixel >> 8);
                prow[c * 3u + 2u] = uint8_t(pixel);
                if (arow) arow[c] = uint8_t(pixel >> 24);
            }
        }
        if (!target.target) VMS_RS(g_fb_dirty) = true;
        return true;
    }
    for (int64_t yy = clip.top; yy < clip.bottom; ++yy) {
        for (int64_t xx = clip.left; xx < clip.right; ++xx) {
            const size_t i = size_t(yy) * size_t(target.width) + size_t(xx);
            const uint32_t pixel = uint32_t(src->get(i).i);
            (*pixels)[i * 3] = uint8_t(pixel >> 16);
            (*pixels)[i * 3 + 1] = uint8_t(pixel >> 8);
            (*pixels)[i * 3 + 2] = uint8_t(pixel);
            if (alpha) (*alpha)[i] = uint8_t(pixel >> 24);
        }
    }
    if (!target.target) VMS_RS(g_fb_dirty) = true;
    return true;
}
