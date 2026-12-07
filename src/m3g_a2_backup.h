// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <vector>

namespace m3g_a2_backup {

struct State {
    bool packed = false, observing = false, tight_reuse = false;
    // Dry-run preflight (00.73): when every half of a submesh proves it will
    // succeed with stores suppressed, the rollback capture is pure overhead.
    bool dryrun = false;
    // Reverted default to false in 00.76: real-hardware profiling on APP 00.73
    // proved per-pixel out-of-line UndoLog::save + per-submesh vector realloc
    // regressed 3D Snake III by 14-22% vs pooled tight-bbox PackedRect. Keep
    // opt-in via m3g-a2-rowundo.enable / J2ME_M3G_A2_ROWUNDO=1 for A/B.
    bool row_undo = false;
    // P1 (00.79): mathematically verified chunk_safe envelope skip for direct
    // mip-POT submeshes where every scanline is proved decline-free before any write.
    // Defaults false in zero-init State{} (so legacy HOST backup tests see captures)
    // and is enabled by configure_m3g_a2_backup() unless reference toggle is set.
    bool envelope_skip = false;
    uint64_t dry_skips = 0, dry_rejects = 0;
    uint64_t undo_cells = 0, undo_rollbacks = 0;
    uint64_t packed_captures = 0, legacy_captures = 0, allocation_failures = 0;
    uint64_t color_bytes = 0, depth_bytes = 0, rollbacks = 0;
    uint64_t pool_reuses = 0, empty_skips = 0, proven_safe_skips = 0, envelope_skips = 0;
};

// Bounded single-owner reusable buffer for tight A2 backup captures.
// Eliminates per-submesh malloc/free while capping resident memory to 512 KiB
// and releasing oversized one-off allocations as soon as the submesh finishes.
struct ReusablePool {
    static constexpr std::size_t RetainBytes = 512u * 1024u;
    std::unique_ptr<uint8_t[]> bytes;
    std::size_t cap = 0;
    bool in_use = false;

    uint8_t* acquire(std::size_t need, bool& reused) noexcept {
        reused = false;
        if (in_use) return nullptr;
        if (need > cap) {
            const std::size_t rounded = need <= RetainBytes
                ? std::min<std::size_t>(RetainBytes, (need + 4095u) & ~std::size_t(4095u))
                : need;
            std::unique_ptr<uint8_t[]> next(new(std::nothrow) uint8_t[rounded]);
            if (!next) return nullptr;
            bytes = std::move(next);
            cap = rounded;
        } else {
            reused = true;
        }
        in_use = true;
        return bytes.get();
    }
    void release_use() noexcept {
        in_use = false;
        if (cap > RetainBytes) clear();
    }
    void clear() noexcept {
        bytes.reset();
        cap = 0;
    }
};

inline ReusablePool& shared_pool() noexcept {
    static ReusablePool pool;
    return pool;
}
inline void release_pool() noexcept {
    ReusablePool& p = shared_pool();
    if (!p.in_use) p.clear();
}
inline void force_release_pool() noexcept {
    ReusablePool& p = shared_pool();
    p.in_use = false;
    p.clear();
}

// Buffers and the first index are already checked by A2. The scratch has
// exactly one owner and contains only copied bytes; no target pointer escapes.
class PackedRect {
    std::unique_ptr<uint8_t[]> bytes_;
    uint8_t* ptr_ = nullptr;
    ReusablePool* pool_ = nullptr;

    static void copy_rows(uint8_t* dst, std::size_t dst_stride,
                          const uint8_t* src, std::size_t src_stride,
                          std::size_t width, std::size_t rows) noexcept {
        if (dst_stride == width && src_stride == width) {
            std::memcpy(dst, src, width * rows);
        } else {
            for (std::size_t r = 0; r < rows; ++r)
                std::memcpy(dst + r * dst_stride, src + r * src_stride, width);
        }
    }

    void reset_storage() noexcept {
        if (pool_) {
            pool_->release_use();
            pool_ = nullptr;
        }
        bytes_.reset();
        ptr_ = nullptr;
    }

public:
    PackedRect() noexcept = default;
    PackedRect(const PackedRect&) = delete;
    PackedRect& operator=(const PackedRect&) = delete;
    ~PackedRect() { reset_storage(); }

    explicit operator bool() const noexcept { return ptr_ != nullptr; }

    // Same backed-up rectangle as the scalar route, bounded by the A2 caller
    // to at most 1024*1024 elements, with positive rows/columns.
    bool capture(const int32_t* color, const int16_t* depth, std::size_t first,
                 std::size_t stride, std::size_t rows, std::size_t cols,
                 bool with_depth) noexcept {
        reset_storage();
        const std::size_t pixels = rows * cols;
        const std::size_t color_bytes = pixels * sizeof(*color);
        bytes_.reset(new(std::nothrow) uint8_t[color_bytes + (with_depth ? pixels * sizeof(*depth) : 0)]);
        if (!bytes_) return false;
        ptr_ = bytes_.get();
        copy_rows(ptr_, cols * sizeof(*color),
                  reinterpret_cast<const uint8_t*>(color + first), stride * sizeof(*color),
                  cols * sizeof(*color), rows);
        if (with_depth)
            copy_rows(ptr_ + color_bytes, cols * sizeof(*depth),
                      reinterpret_cast<const uint8_t*>(depth + first), stride * sizeof(*depth),
                      cols * sizeof(*depth), rows);
        return true;
    }

    bool capture_pooled(ReusablePool& pool, const int32_t* color, const int16_t* depth,
                        std::size_t first, std::size_t stride, std::size_t rows,
                        std::size_t cols, bool with_depth, bool& reused) noexcept {
        reset_storage();
        const std::size_t pixels = rows * cols;
        const std::size_t color_bytes = pixels * sizeof(*color);
        const std::size_t total = color_bytes + (with_depth ? pixels * sizeof(*depth) : 0);
        uint8_t* dst = pool.acquire(total, reused);
        if (!dst) return false;
        pool_ = &pool;
        ptr_ = dst;
        copy_rows(ptr_, cols * sizeof(*color),
                  reinterpret_cast<const uint8_t*>(color + first), stride * sizeof(*color),
                  cols * sizeof(*color), rows);
        if (with_depth)
            copy_rows(ptr_ + color_bytes, cols * sizeof(*depth),
                      reinterpret_cast<const uint8_t*>(depth + first), stride * sizeof(*depth),
                      cols * sizeof(*depth), rows);
        return true;
    }

    void restore(int32_t* color, int16_t* depth, std::size_t first,
                 std::size_t stride, std::size_t rows, std::size_t cols,
                 bool with_depth) const noexcept {
        if (!ptr_) return;
        copy_rows(reinterpret_cast<uint8_t*>(color + first), stride * sizeof(*color),
                  ptr_, cols * sizeof(*color), cols * sizeof(*color), rows);
        if (with_depth)
            copy_rows(reinterpret_cast<uint8_t*>(depth + first), stride * sizeof(*depth),
                      ptr_ + rows * cols * sizeof(*color), cols * sizeof(*depth),
                      cols * sizeof(*depth), rows);
    }
};
}  // namespace m3g_a2_backup
