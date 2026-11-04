#ifndef J2ME_VITA_PRESENT_H
#define J2ME_VITA_PRESENT_H
// Presentation for the Vita: the VM rasterizes the J2ME canvas into a packed
// RGB888 buffer, this uploads it as one RGBA8 texture and lets the GPU scale it.
// No 960x544 host canvas is redrawn on the CPU, unlike the Switch presenter.
#include "host_platform.h"
#include <vita2d.h>
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <vector>

namespace j2me_present_vita {

class Presenter {
public:
    static constexpr int ScreenW = 960;
    static constexpr int ScreenH = 544;
    static constexpr int MaxSide = 640;   // logical_screen::valid caps J2ME canvases here

    Presenter() = default;
    Presenter(const Presenter&) = delete;
    Presenter& operator=(const Presenter&) = delete;
    ~Presenter() { shutdown(); }

    bool init() {
        if (texture_) return true;
        texture_ = vita2d_create_empty_texture_format(
            MaxSide, MaxSide, SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR);
        if (!texture_) return false;
        vita2d_texture_set_filters(texture_,
            SCE_GXM_TEXTURE_FILTER_LINEAR, SCE_GXM_TEXTURE_FILTER_LINEAR);
        rgba_.assign(size_t(MaxSide) * MaxSide, 0xff000000u);
        ready_ = true;
        return true;
    }

    // rgb is w*h*3 bytes, exactly what VMS_RS(g_fb) holds. Returns false when the
    // geometry is outside the supported range or does not match the buffer size.
    bool upload(const std::vector<uint8_t>& rgb, int w, int h) {
        if (!ready_ || w <= 0 || h <= 0 || w > MaxSide || h > MaxSide) return false;
        if (rgb.size() < size_t(w) * size_t(h) * 3) return false;
        void* data = vita2d_texture_get_datap(texture_);
        if (!data) return false;
        const unsigned stride = vita2d_texture_get_stride(texture_);
        const uint8_t* src = rgb.data();
        auto* dst_bytes = static_cast<uint8_t*>(data);

        // Convert RGB888 directly to ABGR8888 destination line by line with loop unrolling for ARM pipeline
        for (int y = 0; y < h; ++y) {
            auto* dst_row = reinterpret_cast<uint32_t*>(dst_bytes + size_t(y) * stride);
            const uint8_t* src_row = src + size_t(y) * size_t(w) * 3;
            int x = 0;
            for (; x + 3 < w; x += 4) {
                const uint8_t* s0 = src_row + (x + 0) * 3;
                const uint8_t* s1 = src_row + (x + 1) * 3;
                const uint8_t* s2 = src_row + (x + 2) * 3;
                const uint8_t* s3 = src_row + (x + 3) * 3;
                dst_row[x + 0] = 0xff000000u | (uint32_t(s0[0])) | (uint32_t(s0[1]) << 8) | (uint32_t(s0[2]) << 16);
                dst_row[x + 1] = 0xff000000u | (uint32_t(s1[0])) | (uint32_t(s1[1]) << 8) | (uint32_t(s1[2]) << 16);
                dst_row[x + 2] = 0xff000000u | (uint32_t(s2[0])) | (uint32_t(s2[1]) << 8) | (uint32_t(s2[2]) << 16);
                dst_row[x + 3] = 0xff000000u | (uint32_t(s3[0])) | (uint32_t(s3[1]) << 8) | (uint32_t(s3[2]) << 16);
            }
            for (; x < w; ++x) {
                const uint8_t* s = src_row + x * 3;
                dst_row[x] = 0xff000000u | (uint32_t(s[0])) | (uint32_t(s[1]) << 8) | (uint32_t(s[2]) << 16);
            }
        }
        w_ = w;
        h_ = h;
        uploaded_ = true;
        return true;
    }

    // Draws the last uploaded frame centred and aspect-preserved. rotate swaps the
    // axes so a landscape J2ME title can use the full height.
    void draw(bool rotate) {
        vita2d_clear_screen();
        if (!ready_ || !uploaded_ || w_ <= 0 || h_ <= 0) return;
        float scale_x = float(ScreenW) / float(w_);
        float scale_y = float(ScreenH) / float(h_);
        if (rotate) {
            // Rotating 90 degrees puts the canvas height along the screen width.
            scale_x = float(ScreenW) / float(h_);
            scale_y = float(ScreenH) / float(w_);
        }
        const float scale = scale_x < scale_y ? scale_x : scale_y;
        const float draw_w = float(w_) * scale;
        const float draw_h = float(h_) * scale;
        const float x = (float(ScreenW) - (rotate ? draw_h : draw_w)) * 0.5f;
        const float y = (float(ScreenH) - (rotate ? draw_w : draw_h)) * 0.5f;
        if (rotate) {
            vita2d_draw_texture_scale_rotate_hotspot(
                texture_, float(ScreenW) * 0.5f, float(ScreenH) * 0.5f,
                scale, scale, 1.5707963267948966f,
                float(w_) * 0.5f, float(h_) * 0.5f);
        } else {
            vita2d_draw_texture_scale(texture_, x, y, scale, scale);
        }
    }

    void shutdown() {
        if (texture_) {
            vita2d_free_texture(texture_);
            texture_ = nullptr;
        }
        ready_ = uploaded_ = false;
        w_ = h_ = 0;
        rgba_.clear();
    }

    int width() const { return w_; }
    int height() const { return h_; }

private:
    vita2d_texture* texture_ = nullptr;
    std::vector<uint32_t> rgba_;
    int w_ = 0, h_ = 0;
    bool ready_ = false, uploaded_ = false;
};

} // namespace j2me_present_vita
#endif
