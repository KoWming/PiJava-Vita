#pragma once

#include "host_menu.h"
#include "jpeg_decoder.h"
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

// Static host decoration only. The file format and decoded memory are bounded
// independently of file contents. Reuse the existing bounded JPEG decoder.
namespace host_skin {
constexpr size_t pixel_count = size_t(host_menu::width) * host_menu::height;
constexpr size_t header_size = 20;
constexpr size_t jpeg_limit = 512 * 1024;
constexpr int half_width = host_menu::width / 2;
using Pixels = std::vector<uint32_t>;
using Loader = std::function<bool(const char*, Pixels&, std::string&)>;
using Logger = std::function<void(const std::string&)>;

inline const char* path(int bezel) {
    switch (bezel) {
    case 1: return "romfs:/skins/phone-blue.skin";
    case 2: return "romfs:/skins/phone-black.skin";
    case 3: return "romfs:/skins/phone-ivory.skin";
    case 4: return "romfs:/skins/controller-ivory.skin";
    case 5: return "romfs:/skins/controller-blue.skin";
    case 6: return "romfs:/skins/controller-black.skin";
    default: return nullptr;
    }
}
inline uint16_t le16(const unsigned char* bytes) {
    return uint16_t(bytes[0]) | (uint16_t(bytes[1]) << 8);
}
inline uint32_t le32(const unsigned char* bytes) {
    return uint32_t(le16(bytes)) | (uint32_t(le16(bytes + 2)) << 16);
}
inline void release(Pixels& pixels) { Pixels{}.swap(pixels); }

inline bool load_file(const char* filename, Pixels& pixels, std::string& error) {
    release(pixels);
    error.clear();
    if (!filename || !*filename) { error = "invalid path"; return false; }
    std::FILE* input = std::fopen(filename, "rb");
    if (!input) { error = "open failed"; return false; }
    unsigned char header[header_size];
    bool ok = std::fread(header, 1, sizeof(header), input) == sizeof(header);
    if (!ok) error = "short header";
    uint32_t lengths[2] = {};
    if (ok) {
        lengths[0] = le32(header + 8);
        lengths[1] = le32(header + 12);
        if (header[0] != 'J' || header[1] != '2' || header[2] != 'S' || header[3] != 'J' ||
            le16(header + 4) != host_menu::width || le16(header + 6) != host_menu::height ||
            le32(header + 16) != 0 || lengths[0] == 0 || lengths[0] > jpeg_limit ||
            lengths[1] == 0 || lengths[1] > jpeg_limit) {
            ok = false;
            error = "invalid header";
        }
    }
    // One persistent 3.52 MiB texture; read both bounded 640x720 JPEG halves
    // upfront, then decode across 2 worker cores when p7::pool is active.
    std::vector<uint8_t> half_bytes[2];
    for (int half = 0; ok && half < 2; ++half) {
        half_bytes[half].resize(lengths[half]);
        if (std::fread(half_bytes[half].data(), 1, half_bytes[half].size(), input) != half_bytes[half].size()) {
            ok = false;
            error = "short jpeg payload";
            break;
        }
        // Unlike generic Java JPEG resources, skin streams end exactly at EOI.
        if (half_bytes[half].size() < 4 ||
            half_bytes[half][half_bytes[half].size() - 2] != 0xff ||
            half_bytes[half].back() != 0xd9) {
            ok = false;
            error = "jpeg missing terminal EOI";
            break;
        }
    }
    if (ok && std::fgetc(input) != EOF) { ok = false; error = "trailing bytes"; }
    if (std::ferror(input)) { ok = false; error = "read failed"; }
    if (std::fclose(input) != 0) { ok = false; error = "close failed"; }
    if (ok) {
        pixels.resize(pixel_count);
        auto decode_one_half = [&](int half, std::string& half_err) -> bool {
            std::vector<uint8_t> rgb, alpha;
            int w = 0, h = 0;
            if (!j2me_image::decode_jpeg(half_bytes[half], rgb, alpha, w, h, half_err)) return false;
            std::vector<uint8_t>().swap(half_bytes[half]);
            if (w != half_width || h != host_menu::height) {
                half_err = "invalid jpeg half dimensions";
                return false;
            }
            for (int y = 0; y < h; ++y) {
                uint32_t* const drow = pixels.data() + size_t(y) * host_menu::width + half * half_width;
                const bool game_row = y >= host_menu::game_y && y < host_menu::game_y + host_menu::game_height;
                for (int x = 0; x < w; ++x) {
                    const int dst_x = half * half_width + x;
                    const bool game = game_row && dst_x >= host_menu::game_x &&
                                      dst_x < host_menu::game_x + host_menu::game_width;
                    const size_t src = (size_t(y) * w + x) * 3;
                    drow[x] = game ? host_menu::color(0) :
                        (0xff000000u | uint32_t(rgb[src]) | (uint32_t(rgb[src + 1]) << 8) | (uint32_t(rgb[src + 2]) << 16));
                }
            }
            return true;
        };
#if defined(J2ME_P7_WORKER_H)
        if (p7::pool().enabled()) {
            bool half_ok[2] = {false, false};
            std::string half_err[2];
            p7::pool().parallel_3way([&](int band) {
                if (band < 2) half_ok[band] = decode_one_half(band, half_err[band]);
            });
            if (!half_ok[0]) { ok = false; error = half_err[0]; }
            else if (!half_ok[1]) { ok = false; error = half_err[1]; }
        } else
#endif
        {
            for (int half = 0; ok && half < 2; ++half) {
                if (!decode_one_half(half, error)) ok = false;
            }
        }
    }
    if (!ok) release(pixels);
    return ok;
}

class Cache {
    int attempted_ = -1;
    Pixels pixels_;
public:
    // Call only when clearing the framebuffer ring. A repeated game start or
    // its three buffers reuses the active texture, including a failed attempt.
    bool select(int bezel, const Logger& log = Logger{}, const Loader& loader = load_file) {
        if (bezel == attempted_) return !pixels_.empty();
        attempted_ = bezel;
        release(pixels_);
        const char* filename = path(bezel);
        if (!filename) return false;
        std::string error;
        if (!loader(filename, pixels_, error) || pixels_.size() != pixel_count) {
            release(pixels_);
            if (log) log("SKIN load failed path=" + std::string(filename) + " reason=" +
                         (error.empty() ? "invalid decoded size" : error) + " fallback=native");
            return false;
        }
        return true;
    }
    const uint32_t* data() const { return pixels_.empty() ? nullptr : pixels_.data(); }
    size_t size() const { return pixels_.size(); }
};
} // namespace host_skin
