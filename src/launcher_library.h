#pragma once

#include "game_names.h"
#include "pinyin_initials.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

// Launcher game-library filtering: Favorites tab + A-Z/# initial-letter index.
// Supports ASCII Latin, full-width Latin, Mandarin Pinyin initials for CJK
// Unified Ideographs (U+4E00..U+9FFF), and '#' for digits/symbols/other scripts.
namespace launcher_library {

inline constexpr int bucket_count = 27; // 0..25 = 'A'..'Z', 26 = '#'
inline constexpr int bucket_other = 26;

inline char bucket_char(int bucket) {
    if (bucket >= 0 && bucket < 26) return char('A' + bucket);
    if (bucket == bucket_other) return '#';
    return '\0';
}

inline std::string bucket_label(int bucket) {
    const char c = bucket_char(bucket);
    return c ? std::string(1, c) : std::string();
}

// Decode the first non-whitespace codepoint of a UTF-8 title and map it to
// 0..25 ('A'..'Z') or 26 ('#').
inline int initial_bucket(const std::string& text) {
    size_t i = 0;
    const size_t n = text.size();
    while (i < n) {
        const uint8_t b0 = uint8_t(text[i]);
        uint32_t cp = 0;
        size_t step = 1;
        if (b0 < 0x80u) {
            cp = b0;
        } else if ((b0 & 0xE0u) == 0xC0u && i + 1 < n && (uint8_t(text[i + 1]) & 0xC0u) == 0x80u) {
            cp = ((uint32_t(b0 & 0x1Fu) << 6) | uint32_t(uint8_t(text[i + 1]) & 0x3Fu));
            step = 2;
            if (cp < 0x80u) cp = 0xFFFDu;
        } else if ((b0 & 0xF0u) == 0xE0u && i + 2 < n &&
                   (uint8_t(text[i + 1]) & 0xC0u) == 0x80u &&
                   (uint8_t(text[i + 2]) & 0xC0u) == 0x80u) {
            cp = ((uint32_t(b0 & 0x0Fu) << 12) |
                  (uint32_t(uint8_t(text[i + 1]) & 0x3Fu) << 6) |
                  uint32_t(uint8_t(text[i + 2]) & 0x3Fu));
            step = 3;
            if (cp < 0x800u || (cp >= 0xD800u && cp <= 0xDFFFu)) cp = 0xFFFDu;
        } else if ((b0 & 0xF8u) == 0xF0u && i + 3 < n &&
                   (uint8_t(text[i + 1]) & 0xC0u) == 0x80u &&
                   (uint8_t(text[i + 2]) & 0xC0u) == 0x80u &&
                   (uint8_t(text[i + 3]) & 0xC0u) == 0x80u) {
            cp = ((uint32_t(b0 & 0x07u) << 18) |
                  (uint32_t(uint8_t(text[i + 1]) & 0x3Fu) << 12) |
                  (uint32_t(uint8_t(text[i + 2]) & 0x3Fu) << 6) |
                  uint32_t(uint8_t(text[i + 3]) & 0x3Fu));
            step = 4;
            if (cp < 0x10000u || cp > 0x10FFFFu) cp = 0xFFFDu;
        } else {
            return bucket_other;
        }
        i += step;
        // Skip leading ASCII whitespace, C0 controls, and CJK ideographic space.
        if (cp <= 0x20u || cp == 0x3000u || cp == 0xFEFFu) continue;
        if (cp >= 'A' && cp <= 'Z') return int(cp - 'A');
        if (cp >= 'a' && cp <= 'z') return int(cp - 'a');
        if (cp >= 0xFF21u && cp <= 0xFF3Au) return int(cp - 0xFF21u);
        if (cp >= 0xFF41u && cp <= 0xFF5Au) return int(cp - 0xFF41u);
        if (const char py = pinyin_initials::lookup(cp)) return int(py - 'A');
        return bucket_other;
    }
    return bucket_other;
}

struct SortInfo {
    int64_t last_utc = 0;
    int64_t elapsed_ms = 0;
};

// Codepoint-wise UTF-8 comparison so CJK titles order deterministically.
inline bool utf8_less(const std::string& a, const std::string& b) {
    size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        const auto decode = [](const std::string& s, size_t& at) -> uint32_t {
            const uint8_t b0 = uint8_t(s[at]);
            if (b0 < 0x80u) { ++at; return b0; }
            if ((b0 & 0xE0u) == 0xC0u && at + 1 < s.size()) {
                const uint32_t cp = (uint32_t(b0 & 0x1Fu) << 6) | uint32_t(uint8_t(s[at + 1]) & 0x3Fu);
                at += 2; return cp;
            }
            if ((b0 & 0xF0u) == 0xE0u && at + 2 < s.size()) {
                const uint32_t cp = (uint32_t(b0 & 0x0Fu) << 12) |
                    (uint32_t(uint8_t(s[at + 1]) & 0x3Fu) << 6) | uint32_t(uint8_t(s[at + 2]) & 0x3Fu);
                at += 3; return cp;
            }
            if ((b0 & 0xF8u) == 0xF0u && at + 3 < s.size()) {
                const uint32_t cp = (uint32_t(b0 & 0x07u) << 18) |
                    (uint32_t(uint8_t(s[at + 1]) & 0x3Fu) << 12) |
                    (uint32_t(uint8_t(s[at + 2]) & 0x3Fu) << 6) | uint32_t(uint8_t(s[at + 3]) & 0x3Fu);
                at += 4; return cp;
            }
            ++at;
            return 0xFFFDu;
        };
        const uint32_t ca = decode(a, i), cb = decode(b, j);
        if (ca != cb) return ca < cb;
    }
    return a.size() < b.size();
}

// order: 0 = catalog order, 1 = recent first, 2 = playtime first, 3 = name.
template <class Entry, class Info>
void sort_items(std::vector<Entry>& items, int order, const Info& info) {
    if (order <= 0) return;
    if (order == 3) {
        std::stable_sort(items.begin(), items.end(),
                         [](const Entry& a, const Entry& b) { return utf8_less(a.label, b.label); });
        return;
    }
    std::stable_sort(items.begin(), items.end(), [&](const Entry& a, const Entry& b) {
        const SortInfo x = info(a), y = info(b);
        if (order == 1) {
            if (x.last_utc != y.last_utc) return x.last_utc > y.last_utc;
        } else {
            if (x.elapsed_ms != y.elapsed_ms) return x.elapsed_ms > y.elapsed_ms;
        }
        return utf8_less(a.label, b.label);
    });
}

struct View {
    bool favorites_only = false;
    int initial = -1; // -1 = all, 0..25 = 'A'..'Z', 26 = '#'

    bool active() const { return initial >= 0 && initial < bucket_count; }
    void clear_initial() { initial = -1; }
    void set_initial(int bucket) {
        initial = (bucket >= 0 && bucket < bucket_count) ? bucket : -1;
    }

    template <class Entry, class Favorite>
    std::array<int, bucket_count> bucket_counts(const std::vector<Entry>& catalog,
                                                const Favorite& is_favorite) const {
        std::array<int, bucket_count> counts{};
        for (const auto& item : catalog) {
            if (favorites_only && !is_favorite(item.path)) continue;
            const int b = initial_bucket(item.label);
            if (b >= 0 && b < bucket_count) ++counts[size_t(b)];
        }
        return counts;
    }

    template <class Entry, class Favorite>
    void rebuild(const std::vector<Entry>& catalog, const Favorite& is_favorite,
                 std::vector<Entry>& items, int& selected) const {
        const std::string chosen =
            (selected >= 0 && size_t(selected) < items.size()) ? items[size_t(selected)].path : std::string();
        items.clear();
        const int target = active() ? initial : -1;
        for (const auto& item : catalog) {
            if (favorites_only && !is_favorite(item.path)) continue;
            if (target >= 0 && initial_bucket(item.label) != target) continue;
            items.push_back(item);
        }
        if (items.empty()) {
            selected = 0;
            return;
        }
        if (!chosen.empty()) {
            for (size_t i = 0; i < items.size(); ++i) {
                if (items[i].path == chosen) {
                    selected = int(i);
                    return;
                }
            }
        }
        if (selected < 0) selected = 0;
        if (size_t(selected) >= items.size()) selected = int(items.size()) - 1;
    }
};

} // namespace launcher_library
