#pragma once
// Self-verifying diff cache for Library menu partial redraws on PS Vita.
// Never duplicates rendering geometry: every static field mismatch (header,
// tabs, counts, options, overlays, focus, page, speed, status, GPU generation)
// forces the full original render_menu + upload_ui path. When only rows and/or
// the bottom detail strip changed, emits coalesced dirty rects for
// host_menu::render_menu(..., &partial) + Presenter::upload_ui_regions().
#include "../host_menu.h"
#include "../game_icons.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace vita_ui_menu {

struct Snapshot {
    bool eligible = false; // Scene::Library, !overlays, Focus::Games, !items.empty()
    size_t page_first = 0;
    size_t visible_count = 0;
    size_t total_items = 0;
    int selected = 0;
    host_menu::Focus focus = host_menu::Focus::Games;
    int bezel = 0;
    int filter = 0;
    bool show_fps = false;
    int order = 0;
    bool favorites_only = false;
    int favorite_count = 0;
    int total_count = 0;
    int initial = -1;
    bool selected_favorite = false;
    std::string speed;
    std::string status;
    bool status_error = false;
    bool status_neutral = true;
    std::string detail;
    int64_t scroll_ms = 0;
    bool scrolling = false;
    std::array<std::string, host_menu::visible_rows> labels{};
    std::array<uint8_t, host_menu::visible_rows> saved{};
    std::array<uint8_t, host_menu::visible_rows> favorites{};
    std::array<int64_t, host_menu::visible_rows> play_ms{};
    std::array<int64_t, host_menu::visible_rows> play_last{};
    std::array<const game_icons::Icon*, host_menu::visible_rows> icon_ptrs{};
};

struct Plan {
    host_menu::LibraryPartial partial{};
    std::array<host_menu::LibraryRect, host_menu::visible_rows + 1> rects{};
    size_t rect_count = 0;
    bool update_scrolling = false;
};

struct Cache {
    bool valid = false;
    uint64_t generation = 0;
    Snapshot committed{};
    uint64_t partial_hits = 0;
    uint64_t full_fallbacks = 0;

    void invalidate() {
        valid = false;
        generation = 0;
    }

    bool prepare(const Snapshot& cur, uint64_t ui_generation, Plan& out) const {
        out = {};
        if (!valid || ui_generation == 0 || ui_generation != generation || !cur.eligible) return false;
        if (cur.visible_count == 0 || cur.visible_count > host_menu::visible_rows) return false;
        const Snapshot& prev = committed;
        const bool page_changed = (cur.page_first != prev.page_first);
        if (page_changed &&
            (cur.visible_count != size_t(host_menu::visible_rows) ||
             prev.visible_count != size_t(host_menu::visible_rows))) {
            return false;
        }
        if ((!page_changed && cur.visible_count != prev.visible_count) ||
            cur.total_items != prev.total_items ||
            cur.focus != prev.focus ||
            cur.bezel != prev.bezel ||
            cur.filter != prev.filter ||
            cur.show_fps != prev.show_fps ||
            cur.order != prev.order ||
            cur.favorites_only != prev.favorites_only ||
            cur.favorite_count != prev.favorite_count ||
            cur.total_count != prev.total_count ||
            cur.initial != prev.initial ||
            cur.selected_favorite != prev.selected_favorite ||
            cur.speed != prev.speed ||
            cur.status != prev.status ||
            cur.status_error != prev.status_error ||
            cur.status_neutral != prev.status_neutral) {
            return false;
        }
        const int new_row = cur.selected - int(cur.page_first);
        if (new_row < 0 || new_row >= int(cur.visible_count)) {
            return false;
        }
        uint16_t mask = 0;
        bool detail = false;
        bool update_scrolling = false;

        if (page_changed) {
            mask = uint16_t((1u << host_menu::visible_rows) - 1u);
            detail = true;
            update_scrolling = true;
        } else {
            const int old_row = prev.selected - int(prev.page_first);
            if (old_row < 0 || old_row >= int(cur.visible_count)) {
                return false;
            }
            if (cur.selected != prev.selected) {
                mask |= uint16_t(1u << old_row);
                mask |= uint16_t(1u << new_row);
                detail = true;
                update_scrolling = true;
            }
            if ((prev.scrolling || cur.scrolling) && cur.scroll_ms != prev.scroll_ms) {
                mask |= uint16_t(1u << new_row);
                detail = true;
                update_scrolling = true;
            }
            for (size_t r = 0; r < cur.visible_count; ++r) {
                if (cur.labels[r] != prev.labels[r] ||
                    cur.saved[r] != prev.saved[r] ||
                    cur.favorites[r] != prev.favorites[r] ||
                    cur.play_ms[r] != prev.play_ms[r] ||
                    cur.play_last[r] != prev.play_last[r] ||
                    cur.icon_ptrs[r] != prev.icon_ptrs[r]) {
                    mask |= uint16_t(1u << r);
                    if (int(r) == new_row) update_scrolling = true;
                }
            }
            if (cur.detail != prev.detail) {
                detail = true;
                update_scrolling = true;
            }
        }
        // Unknown dirty trigger (nothing observed changed): fall back to full redraw.
        if (!mask && !detail) return false;
        // If we are updating scrolling state, both selected row and detail must be
        // rendered together so render_menu's *scrolling output reflects both.
        if (update_scrolling) {
            mask |= uint16_t(1u << new_row);
            detail = true;
        }

        out.partial.row_mask = mask;
        out.partial.detail = detail;
        out.update_scrolling = update_scrolling;

        // Coalesce contiguous dirty rows into tight rectangles.
        size_t r = 0;
        while (r < cur.visible_count) {
            if (!(mask & uint16_t(1u << r))) { ++r; continue; }
            const size_t start = r;
            while (r < cur.visible_count && (mask & uint16_t(1u << r))) ++r;
            const auto first_box = host_menu::library_row_rect(int(start));
            const auto last_box = host_menu::library_row_rect(int(r - 1));
            out.rects[out.rect_count++] = host_menu::LibraryRect{
                first_box.x, first_box.y, first_box.w,
                (last_box.y + last_box.h) - first_box.y};
        }
        if (detail) {
            out.rects[out.rect_count++] = host_menu::library_detail_rect;
        }
        return out.rect_count > 0;
    }

    void commit(const Snapshot& cur, uint64_t ui_generation, bool was_partial) {
        if (!cur.eligible || ui_generation == 0) {
            invalidate();
            ++full_fallbacks;
            return;
        }
        committed = cur;
        generation = ui_generation;
        valid = true;
        if (was_partial) ++partial_hits;
        else ++full_fallbacks;
    }
};

} // namespace vita_ui_menu
