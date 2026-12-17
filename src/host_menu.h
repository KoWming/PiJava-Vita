#pragma once
#include "game_icons.h"
#include "menu_actions.h"
#include "menu_stats.h"
#include "presentation/filters.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cmath>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "switch_buttons.h"

// Native host UI only. Pitch is measured in uint32_t pixels, not bytes.
// The text callback owns glyph drawing and must honor maxWidth (in pixels).
namespace host_menu {

constexpr int width = 1280;
constexpr int height = 720;
constexpr int visible_rows = 9;
constexpr int bezel_count = 7;
inline constexpr std::array<int,bezel_count> bezel_choices={{4,5,6,1,2,3,0}};
inline int next_bezel(int current){
    for(size_t i=0;i<bezel_choices.size();++i)if(bezel_choices[i]==current)return bezel_choices[(i+1)%bezel_choices.size()];
    return bezel_choices[0];
}
constexpr int game_x = 400;
constexpr int game_y = 40;
constexpr int game_width = 480;
constexpr int game_height = 640;

struct Settings {
    int bezel = 4;
    bool show_fps = true;
    display_filter::Filter filter = display_filter::Filter::Original;
    int order = 0;     // launcher list order: 0 default, 1 recent, 2 playtime, 3 name
    int scale = 0;     // display scaling: 0 AspectFit (default), 1 Stretch, 2 IntegerCenter
    int rotation = 0;  // screen rotation: 0=0°, 1=90° CW, 2=180°, 3=270° CW
};

inline constexpr int order_count = 4;
inline const char* order_name(int order) {
    switch (order) {
        case 1: return "最近游玩";
        case 2: return "游戏时长";
        case 3: return "游戏名称";
        default: return "默认顺序";
    }
}
inline int next_order(int order) { return ((order % order_count) + order_count + 1) % order_count; }

inline constexpr int scale_count = 3;
inline const char* scale_name(int scale) {
    switch (scale) {
        case 1: return "拉伸铺满";
        case 2: return "整数倍居中";
        default: return "等比适应居中";
    }
}
inline int next_scale(int scale) { return ((scale % scale_count) + scale_count + 1) % scale_count; }
inline int prev_scale(int scale) { return ((scale % scale_count) + scale_count - 1) % scale_count; }
inline constexpr int rotation_count = 4;
inline const char* rotation_name(int rotation) {
    switch (((rotation % rotation_count) + rotation_count) % rotation_count) {
        case 1: return "顺时针 90°";
        case 2: return "倒置 180°";
        case 3: return "逆时针 270°";
        default: return "不旋转 (0°)";
    }
}
inline int next_rotation(int rotation) { return ((rotation % rotation_count) + rotation_count + 1) % rotation_count; }
inline int prev_rotation(int rotation) { return ((rotation % rotation_count) + rotation_count - 1) % rotation_count; }
inline constexpr int more_row_step(int items) { return items > 6 ? 50 : 58; }

enum class Focus { Games = 0, Bezel = 1, Filter = 2, Speed = 3, Fps = 4, Order = 5 };

// last defaults to Fps so the upstream Switch host keeps its four options.
inline Focus option_step(Focus focus, int direction, int last = int(Focus::Fps)) {
    const int limit = std::max(int(Focus::Bezel), last);
    const int current = std::max(int(Focus::Bezel), std::min(limit, int(focus)));
    return static_cast<Focus>(std::max(int(Focus::Bezel),
                                       std::min(limit, current + (direction > 0 ? 1 : direction < 0 ? -1 : 0))));
}
inline bool change_filter(Settings& settings,int direction){
    if(!direction)return false;
    const int current=int(display_filter::normalized(settings.filter));
    settings.filter=static_cast<display_filter::Filter>((current+(direction>0?1:display_filter::count-1))%display_filter::count);
    return true;
}

using Text = std::function<void(int x, int y, const std::string& text,
                               uint32_t packed, int pixelHeight, int maxWidth)>;
// Same signature, but x/y identify the center of the rendered glyph ink.
using CenteredText = Text;

// Hardware hints only: the original layout, colors, labels and Switch output
// remain unchanged unless a platform explicitly supplies these overrides.
struct PlatformHints {
    const char* games_hint = "请将 JAR 游戏放入 /switch/j2me/games/";
    const char* inherit_key = "Y";
    const char* confirm_key = "A";
    const char* back_key = "B";
    const char* footer_note = "";
    // Return true when this hardware key was drawn. False keeps the original
    // Switch icon, including its exact alpha coverage and geometry.
    std::function<bool(uint32_t*, size_t, int, int, char)> button_icon;
    // Optional graphical key badge drawer returning drawn pixel width (0 = fallback to text).
    // If frame is nullptr, returns width only without drawing.
    // Keys: "A"(×), "B"(○), "X"(□), "Y"(△), "L", "R", "START", "SELECT", "DPAD", "LSTICK", "RSTICK".
    std::function<int(uint32_t*, size_t, int, int, const char*, int)> key_badge;
};

struct LibraryRect {
    int x = 0, y = 0, w = 0, h = 0;
    constexpr bool hit(int px, int py) const {
        return px >= x && px < x + w && py >= y && py < y + h;
    }
};

enum class LibraryHeaderAction {
    None = 0,
    TabFavorites = 1,
    TabAll = 2,
    InitialIndex = 3,
    ClearInitial = 4,
    ToggleFavorite = 5,
    MoreSettings = 6,
};

inline constexpr LibraryRect library_favorites_rect{40, 30, 186, 56};
inline constexpr LibraryRect library_all_rect{232, 30, 186, 56};
// 00.70b: the A-Z pill keeps its left edge but grows right so "按首字母定位"
// is never truncated; the two action pills sit exactly above the footer
// 继续/开始 buttons (same x and width: 936+140 and 1092+140), height unchanged.
inline constexpr LibraryRect library_search_rect{424, 35, 204, 46};
// Clear stays inside the pill, at its right edge (see library_header_action).
inline constexpr LibraryRect library_search_clear_rect{592, 43, 30, 30};
inline constexpr LibraryRect library_favorite_btn_rect{936, 35, 140, 46};
inline constexpr LibraryRect library_more_rect{1092, 35, 140, 46};
inline constexpr LibraryRect library_footer_clear_rect{680, 638, 240, 55};

inline LibraryHeaderAction library_header_hit(int x, int y, bool has_initial) {
    if (library_favorites_rect.hit(x, y)) return LibraryHeaderAction::TabFavorites;
    if (library_all_rect.hit(x, y)) return LibraryHeaderAction::TabAll;
    if (has_initial && library_search_clear_rect.hit(x, y)) return LibraryHeaderAction::ClearInitial;
    if (library_search_rect.hit(x, y)) return LibraryHeaderAction::InitialIndex;
    if (library_favorite_btn_rect.hit(x, y)) return LibraryHeaderAction::ToggleFavorite;
    if (library_more_rect.hit(x, y)) return LibraryHeaderAction::MoreSettings;
    if (has_initial && library_footer_clear_rect.hit(x, y)) return LibraryHeaderAction::ClearInitial;
    return LibraryHeaderAction::None;
}

inline constexpr int initial_cols = 9;
inline constexpr int initial_rows = 3;
inline constexpr int initial_tiles = 27; // 0..25 = 'A'..'Z', 26 = '#'
inline constexpr LibraryRect initial_card_rect{190, 134, 900, 434};
inline constexpr LibraryRect initial_all_rect{894, 164, 152, 44};
inline constexpr int initial_grid_x = 233;
inline constexpr int initial_grid_y = 236;
inline constexpr int initial_tile_w = 78;
inline constexpr int initial_tile_h = 68;
inline constexpr int initial_step_x = 92;
inline constexpr int initial_step_y = 84;

inline LibraryRect initial_tile_rect(int idx) {
    if (idx < 0 || idx >= initial_tiles) return LibraryRect{};
    return LibraryRect{
        initial_grid_x + (idx % initial_cols) * initial_step_x,
        initial_grid_y + (idx / initial_cols) * initial_step_y,
        initial_tile_w,
        initial_tile_h,
    };
}

inline char initial_symbol(int idx) {
    if (idx >= 0 && idx < 26) return char('A' + idx);
    if (idx == 26) return '#';
    return '\0';
}

struct InitialIndexHit {
    enum class Kind { Outside = 0, InsideCard = 1, AllButton = 2, Tile = 3 };
    Kind kind = Kind::Outside;
    int tile = -1;
};

inline InitialIndexHit initial_index_hit(int x, int y) {
    if (!initial_card_rect.hit(x, y)) return InitialIndexHit{InitialIndexHit::Kind::Outside, -1};
    if (initial_all_rect.hit(x, y)) return InitialIndexHit{InitialIndexHit::Kind::AllButton, -1};
    for (int i = 0; i < initial_tiles; ++i) {
        if (initial_tile_rect(i).hit(x, y)) return InitialIndexHit{InitialIndexHit::Kind::Tile, i};
    }
    return InitialIndexHit{InitialIndexHit::Kind::InsideCard, -1};
}

struct InitialIndexState {
    bool open = false;
    bool favorites_only = false;
    int active_initial = -1; // -1 = all, 0..26 = A..Z,#
    int cursor = 0;          // -1 = top-right All pill, 0..26 = tile
    int total_in_tab = 0;
    std::array<int, initial_tiles> counts{};
    std::string feedback;

    void open_with(bool fav_only, int active, int total, const std::array<int, initial_tiles>& bucket_counts) {
        open = true;
        favorites_only = fav_only;
        active_initial = (active >= 0 && active < initial_tiles) ? active : -1;
        total_in_tab = std::max(0, total);
        counts = bucket_counts;
        feedback.clear();
        if (active_initial >= 0) {
            cursor = active_initial;
        } else {
            cursor = -1;
            for (int i = 0; i < initial_tiles; ++i) {
                if (counts[size_t(i)] > 0) { cursor = i; break; }
            }
        }
    }
    void close() {
        open = false;
        feedback.clear();
    }
    void move(int dx, int dy) {
        if (!open) return;
        feedback.clear();
        if (cursor < 0) {
            if (dy > 0) cursor = initial_cols - 1;       // right-most tile of row 0 ('I') directly beneath pill
            else if (dy < 0) cursor = initial_tiles - 1; // wrap to '#'
            else if (dx < 0) cursor = initial_cols - 1;
            else if (dx > 0) cursor = 0;
            return;
        }
        int row = cursor / initial_cols;
        int col = cursor % initial_cols;
        if (dy < 0) {
            if (row == 0) { cursor = -1; return; }
            row -= 1;
        } else if (dy > 0) {
            if (row == initial_rows - 1) { cursor = -1; return; }
            row += 1;
        }
        if (dx < 0) col = (col + initial_cols - 1) % initial_cols;
        else if (dx > 0) col = (col + 1) % initial_cols;
        cursor = row * initial_cols + col;
    }
};

struct MoreSettingsState {
    bool open = false;
    std::vector<std::string> items;
    int selected = 0;
};

struct AboutState {
    bool open = false;
};

struct LibraryPartial {
    uint16_t row_mask = 0;   // bit r (0..visible_rows-1) -> redraw row r
    bool detail = false;     // redraw bottom detail/status strip
};

inline constexpr LibraryRect library_row_rect(int row) {
    return {24, 122 + row * 50, 836, 50};
}
inline constexpr LibraryRect library_detail_rect{44, 576, 816, 44};

struct LibraryState {
    bool favorites_only = false;
    int favorite_count = 0;
    int total_count = 0;
    int initial = -1; // -1 = all, 0..25 = 'A'..'Z', 26 = '#'
    const std::vector<uint8_t>* favorites = nullptr;
    bool selected_favorite = false;

    // Upstream-aligned row extras (all opt-in; empty state keeps the old look).
    bool show_numbers = false;
    bool show_icons = false;
    bool show_playtime = false;
    const game_icons::Store* icons = nullptr;
    const std::vector<std::string>* paths = nullptr;
    const std::vector<std::string>* identities = nullptr;
    const std::vector<int64_t>* play_ms = nullptr;
    const std::vector<int64_t>* play_last = nullptr;
    const MoreSettingsState* more = nullptr;
    const AboutState* about = nullptr;
    // About panel copy: attribution and project address shown by "更多设置 → 关于".
    std::string about_text =
        "Pi Java 是面向 Nintendo Switch 自制软件环境的 J2ME / MIDP 模拟器。"
        "它可以加载 Java 手机游戏的 JAR，支持即时存档、按游戏设置按键和画面，"
        "并兼容部分 M3G、MascotCapsule Micro3D 和厂商扩展接口。";
    std::string about_author = "原作者 B 站 UP：乔治的蛋";
    std::string about_address = "项目地址：https://github.com/incuryou/PiJava";
    std::string about_port = "移植适配到PSVita 使JAR手机游戏能够在PSVita游玩。";
    std::string about_thanks = "感谢开源！";
    // Optional per-row icon source (previews, tests); the runtime uses `icons`.
    std::function<game_icons::Ptr(size_t index)> icon_at;

    bool initial_active() const { return initial >= 0 && initial < initial_tiles; }
    char initial_char() const { return initial_symbol(initial); }
    bool styled() const { return show_numbers || show_icons; }
};

inline uint32_t color(uint32_t rgb) {
    return 0xff000000u | ((rgb & 0xffu) << 16) | (rgb & 0xff00u) |
           ((rgb >> 16) & 0xffu);
}

// Blends one premultiplied RGBA tile (game_icons::side square) into the frame.
// Memory order is R,G,B,A, so the low byte of a packed pixel is red.
inline void blend_icon(uint32_t* frame, size_t pitch, int x, int y, const game_icons::Ptr& icon) {
    if (!frame || !icon) return;
    const size_t expected = size_t(game_icons::side) * game_icons::side * 4;
    if (icon->rgba.size() != expected) return;
    for (int r = 0; r < game_icons::side; ++r) {
        const int fy = y + r;
        if (fy < 0 || fy >= height) continue;
        uint32_t* row = frame + size_t(fy) * pitch;
        for (int c = 0; c < game_icons::side; ++c) {
            const int fx = x + c;
            if (fx < 0 || fx >= width) continue;
            const uint8_t* px = &icon->rgba[(size_t(r) * game_icons::side + size_t(c)) * 4];
            const unsigned a = px[3];
            if (!a) continue;
            const unsigned inv = 255u - a;
            const uint32_t dst = row[size_t(fx)];
            const unsigned dr = dst & 0xffu, dg = (dst >> 8) & 0xffu, db = (dst >> 16) & 0xffu;
            const unsigned rr = std::min(255u, unsigned(px[0]) + (dr * inv + 127u) / 255u);
            const unsigned gg = std::min(255u, unsigned(px[1]) + (dg * inv + 127u) / 255u);
            const unsigned bb = std::min(255u, unsigned(px[2]) + (db * inv + 127u) / 255u);
            row[size_t(fx)] = 0xff000000u | (bb << 16) | (gg << 8) | rr;
        }
    }
}

inline void rect(uint32_t* frame, size_t pitch, int x, int y, int w, int h,
                 uint32_t packed) {
    if (!frame || pitch < size_t(width) || w <= 0 || h <= 0) return;
    const int64_t right = int64_t(x) + w;
    const int64_t bottom = int64_t(y) + h;
    const int left = int(std::max<int64_t>(0, x));
    const int top = int(std::max<int64_t>(0, y));
    const int clipped_right = int(std::min<int64_t>(width, right));
    const int clipped_bottom = int(std::min<int64_t>(height, bottom));
    if (left >= clipped_right || top >= clipped_bottom) return;
    for (int row = top; row < clipped_bottom; ++row) {
        uint32_t* begin = frame + size_t(row) * pitch + size_t(left);
        std::fill(begin, begin + (clipped_right - left), packed);
    }
}

inline const char* bezel_name(int bezel) {
    switch (bezel) {
    case 1: return "银蓝塑料";
    case 2: return "黑银金属";
    case 3: return "复古米灰";
    case 4: return "手柄米白";
    case 5: return "手柄蓝";
    case 6: return "手柄黑";
    default: return "无边框";
    }
}

// Status line under the list (P8.11-r2 geometry): same right edge as the list text (82 + 754 = 836), 17 px.
constexpr int status_px = 17;
constexpr int status_width = 82 + 754 - 48;

inline int text_advance(const std::string& text, int size) {
    int width = 0;
    for (size_t i = 0; i < text.size();) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        int step = 1;
        if (c < 128) width += size / 2;
        else {
            width += size;
            if ((c & 0xe0) == 0xc0) step = 2;
            else if ((c & 0xf0) == 0xe0) step = 3;
            else if ((c & 0xf8) == 0xf0) step = 4;
        }
        if (i + size_t(step) > text.size()) break;
        i += size_t(step);
    }
    return width;
}

// P8.11: ping-pong scroll offset for a line wider than its box. Pauses 1.2 s at
// each end, moves 60 px/s. Returns 0 when the text fits. Pure function of time.
constexpr int scroll_pause_ms = 1200;
constexpr int scroll_px_per_s = 60;
inline int scroll_offset(int text_width, int box_width, int64_t ms) {
    const int over = text_width - box_width;
    if (over <= 0 || ms < 0) return 0;
    const int64_t move = int64_t(over) * 1000 / scroll_px_per_s;
    const int64_t cycle = 2 * (scroll_pause_ms + move);
    int64_t t = ms % cycle;
    if (t < scroll_pause_ms) return 0;
    t -= scroll_pause_ms;
    if (t < move) return int(t * scroll_px_per_s / 1000);
    t -= move;
    if (t < scroll_pause_ms) return over;
    t -= scroll_pause_ms;
    return over - int(t * scroll_px_per_s / 1000);
}

inline void render_menu(uint32_t* frame, size_t pitch,
                        const std::vector<std::string>& labels, int sel,
                        Focus focus, const Settings& settings,
                        const std::string& status, const Text& text,
                        const CenteredText& centered = CenteredText{},
                        const std::string& speed_label = "原生",
                        const std::vector<uint8_t>& saved = {},
                        const std::function<int(const std::string&, int)>& advance = {},
                        const std::vector<std::string>& details = {},
                        int64_t scroll_ms = 0,
                        bool* scrolling = nullptr,
                        bool status_error = false,
                        bool status_neutral = true,
                        const PlatformHints& platform = PlatformHints{},
                        const LibraryState* library = nullptr,
                        const LibraryPartial* partial = nullptr) {
    if (scrolling) *scrolling = false;
    if (!frame || pitch < size_t(width)) return;
    (void)centered;
    const uint32_t background = color(0xf3f3f3);
    const uint32_t selected = color(0xf4dddd);
    const uint32_t foreground = color(0x262626);
    const uint32_t secondary = color(0x696969);
    const uint32_t line_color = color(0xd5d5d5);
    const uint32_t accent = color(0xd91526);
    const uint32_t on_accent = color(0xffffff);
    const bool partial_ok = partial != nullptr && library != nullptr && library->styled() &&
        !labels.empty() && !(library->more && library->more->open) &&
        !(library->about && library->about->open);
    if (!partial_ok) {
        rect(frame, pitch, 0, 0, width, height, background);
        rect(frame, pitch, 0, 0, width, 6, accent);
    }
    const auto label = [&](int x, int y, const std::string& s, uint32_t c,
                           int px, int max_width) {
        if (text && !s.empty()) text(x, y, s, c, px, max_width);
    };
    const auto measure = [&](const std::string& s, int px) {
        int adv = advance ? advance(s, px) : text_advance(s, px);
        return adv < 0 ? 0 : adv;
    };
    // Draws s inside [x, x+box) scrolled by the time-based offset. Pixels the
    // shifted text would put left of the box are restored, so nothing leaves
    // the line; the right edge is honoured through maxWidth as before.
    const auto scrolled = [&](int x, int y, const std::string& s, uint32_t c, int px, int box) {
        if (!text || s.empty() || box <= 0) return;
        const int w = measure(s, px);
        if (w > box && scrolling) *scrolling = true;  // keep repainting through the end pauses
        const int off = scroll_offset(w, box, scroll_ms);
        if (off <= 0) { text(x, y, s, c, px, box); return; }
        const int x0 = std::max(0, x - off), y0 = std::max(0, y - px), y1 = std::min(height, y + 2 * px);
        std::vector<uint32_t> keep(size_t(std::max(0, x - x0)) * size_t(std::max(0, y1 - y0)));
        for (int yy = y0, k = 0; yy < y1; ++yy) for (int xx = x0; xx < x; ++xx) keep[size_t(k++)] = frame[size_t(yy) * pitch + size_t(xx)];
        text(x - off, y, s, c, px, box + off);
        for (int yy = y0, k = 0; yy < y1; ++yy) for (int xx = x0; xx < x; ++xx) frame[size_t(yy) * pitch + size_t(xx)] = keep[size_t(k++)];
    };
    // Shapes use a one-pixel coverage boundary in the existing CPU buffer.
    const auto pixel = [&](int x, int y, uint32_t c, float coverage) {
        if (x < 0 || x >= width || y < 0 || y >= height || coverage <= 0) return;
        uint32_t& dst = frame[size_t(y) * pitch + size_t(x)];
        if (coverage >= 1) { dst = c; return; }
        uint32_t mixed = 0xff000000u;
        for (int shift = 0; shift < 24; shift += 8) {
            const float from = float((dst >> shift) & 255u);
            const float to = float((c >> shift) & 255u);
            mixed |= uint32_t(from + (to - from) * coverage + 0.5f) << shift;
        }
        dst = mixed;
    };
    const auto rounded = [&](int x, int y, int w, int h, float radius, uint32_t c) {
        const float cx = float(x) + float(w) * 0.5f;
        const float cy = float(y) + float(h) * 0.5f;
        const float inner_x = float(w) * 0.5f - radius;
        const float inner_y = float(h) * 0.5f - radius;
        for (int yy = y; yy < y + h; ++yy) {
            const float dy = std::max(0.0f, std::fabs(float(yy) + 0.5f - cy) - inner_y);
            // dx is exactly 0 for the rows' interior span, so the coverage there is the
            // same float expression whatever the column: sqrt(0*0 + dy*dy).  Compute it
            // once per row (bit-identical) and keep the per-pixel path only for the two
            // rounded caps.  Interior rows whose coverage saturates can be filled.
            const float inner_coverage = std::min(1.0f, radius + 0.5f - std::sqrt(dy * dy));
            const int x_end = x + w;
            const int flat_lo = std::max(0, std::max(x, int(std::ceil(cx - inner_x))));
            const int flat_hi = std::min(width, std::min(x_end, int(std::floor(cx + inner_x))));
            if (inner_coverage >= 1.0f) {
                if (yy >= 0 && yy < height && flat_hi > flat_lo) {
                    uint32_t* row = frame + size_t(yy) * size_t(pitch);
                    std::fill(row + flat_lo, row + flat_hi, c);
                }
            } else {
                for (int xx = flat_lo; xx < flat_hi; ++xx) pixel(xx, yy, c, inner_coverage);
            }
            for (int xx = x; xx < flat_lo; ++xx) {
                const float dx = std::max(0.0f, std::fabs(float(xx) + 0.5f - cx) - inner_x);
                const float coverage = std::min(1.0f, radius + 0.5f - std::sqrt(dx * dx + dy * dy));
                pixel(xx, yy, c, coverage);
            }
            for (int xx = std::max(flat_hi, x); xx < x_end; ++xx) {
                const float dx = std::max(0.0f, std::fabs(float(xx) + 0.5f - cx) - inner_x);
                const float coverage = std::min(1.0f, radius + 0.5f - std::sqrt(dx * dx + dy * dy));
                pixel(xx, yy, c, coverage);
            }
        }
    };
    // Kenney Nintendo Switch face buttons: one dark disk, white letter inside.
    const auto switch_key = [&](int cx, int cy, char key) {
        if (platform.button_icon && platform.button_icon(frame, pitch, cx, cy, key)) return;
        if(key=='+') {
            rounded(cx-15,cy-15,30,30,15.0f,color(0x2a2a2a));
            rect(frame,pitch,cx-7,cy-1,15,3,on_accent);
            rect(frame,pitch,cx-1,cy-7,3,15,on_accent);
            return;
        }
        constexpr int n = kSwitchButtonN;
        const uint32_t* icon = switch_button_icon(key);
        const int left = cx - n / 2;
        const int top = cy - n / 2;
        for (int y = 0; y < n; ++y) {
            for (int x = 0; x < n; ++x) {
                const uint32_t sample = icon[y * n + x];
                const unsigned alpha = sample >> 24;
                if (!alpha) continue;
                pixel(left + x, top + y, sample | 0xff000000u, alpha / 255.0f);
            }
        }
    };

    const auto favorite_star = [&](int cx, int cy, int diameter, uint32_t fill) {
        const float outer = float(diameter) * 0.5f;
        const float inner = outer * 0.42f;
        std::array<float, 10> vx{}, vy{};
        for (int i = 0; i < 10; ++i) {
            const float angle = -1.5707963f + float(i) * 0.62831853f;
            const float r = (i & 1) ? inner : outer;
            vx[size_t(i)] = float(cx) + std::cos(angle) * r;
            vy[size_t(i)] = float(cy) + std::sin(angle) * r;
        }
        auto inside = [&](float px, float py) {
            bool hit = false;
            for (int i = 0, j = 9; i < 10; j = i++) {
                const bool cross = ((vy[size_t(i)] > py) != (vy[size_t(j)] > py)) &&
                    (px < (vx[size_t(j)] - vx[size_t(i)]) * (py - vy[size_t(i)]) / (vy[size_t(j)] - vy[size_t(i)]) + vx[size_t(i)]);
                if (cross) hit = !hit;
            }
            return hit;
        };
        const int half = diameter / 2 + 1;
        for (int yy = cy - half; yy <= cy + half; ++yy) {
            for (int xx = cx - half; xx <= cx + half; ++xx) {
                int hits = 0;
                for (int sy = 0; sy < 2; ++sy) for (int sx = 0; sx < 2; ++sx) {
                    if (inside(float(xx) + 0.25f + 0.5f * float(sx), float(yy) + 0.25f + 0.5f * float(sy))) ++hits;
                }
                if (hits) pixel(xx, yy, fill, float(hits) * 0.25f);
            }
        }
    };
    const auto clear_glyph = [&](int cx, int cy, uint32_t stroke) {
        for (int yy = cy - 6; yy <= cy + 6; ++yy) {
            for (int xx = cx - 6; xx <= cx + 6; ++xx) {
                const float dx = float(xx - cx), dy = float(yy - cy);
                if (std::fabs(dx) > 4.8f || std::fabs(dy) > 4.8f) continue;
                const float d1 = std::fabs(dx - dy) * 0.70710678f;
                const float d2 = std::fabs(dx + dy) * 0.70710678f;
                const float cov = 1.35f - std::min(d1, d2);
                if (cov > 0.0f) pixel(xx, yy, stroke, std::min(1.0f, cov));
            }
        }
    };

    const size_t count = labels.size();
    const size_t selected_index = count == 0 ? 0 :
        std::min<size_t>(sel < 0 ? 0 : size_t(sel), count - 1);
    const size_t first = (selected_index / visible_rows) * visible_rows;
    const std::string position = count == 0 ? "0 / 0" :
        std::to_string(selected_index + 1) + " / " + std::to_string(count);

    if (!partial_ok) {
    if (!library) {
        label(48, 40, "游戏", foreground, 34, 100);
        rect(frame, pitch, 164, 47, 1, 27, line_color);
        label(184, 48, "J2ME", secondary, 20, 120);
        switch_key(1125, 59, '+');
        label(1151, 47, "删除", secondary, 18, 80);
        rect(frame, pitch, 892, 124, 1, 466, line_color);
        label(740, 51, position, secondary, 20, 120);
    } else {
        const auto tab = [&](int x, bool active, const std::string& caption) {
            if (active) rounded(x + 4, 43, 5, 28, 2.5f, accent);
            int px = 24;
            while (px > 18 && measure(caption, px) > 160) px -= 2;
            label(x + 18, 57 - px / 2, caption, active ? foreground : secondary, px, 160);
        };
        tab(library_favorites_rect.x, library->favorites_only,
            "收藏列表 " + std::to_string(std::max(0, library->favorite_count)));
        rect(frame, pitch, 228, 44, 1, 28, line_color);
        tab(library_all_rect.x, !library->favorites_only,
            "全部游戏 " + std::to_string(std::max(0, library->total_count)));

        const bool filtering = library->initial_active();
        rounded(library_search_rect.x, library_search_rect.y,
                library_search_rect.w, library_search_rect.h, 23.0f,
                filtering ? accent : line_color);
        rounded(library_search_rect.x + 2, library_search_rect.y + 2,
                library_search_rect.w - 4, library_search_rect.h - 4, 21.0f,
                color(0xffffff));
        // Content groups are centred in their pill instead of hugging the left edge.
        const auto group_x = [&](const LibraryRect& box, int icon_w, int gap,
                                 const std::string& text, int px) {
            int adv = measure(text, px);
            if (adv <= 0) adv = text_advance(text, px);
            const int total = icon_w + (icon_w > 0 ? gap : 0) + adv;
            return box.x + std::max(0, (box.w - total) / 2);
        };
        if (filtering) {
            const std::string sym(1, library->initial_char());
            const int gx = group_x(library_search_rect, 30, 8, "首字母定位", 18);
            rounded(gx, library_search_rect.y + 11, 30, 24, 7.0f, accent);
            if (centered) centered(gx + 15, library_search_rect.y + 23, sym, on_accent, 16, 26);
            else label(gx + 9, library_search_rect.y + 14, sym, on_accent, 16, 22);
            label(gx + 38, library_search_rect.y + 13, "首字母定位", foreground, 18, 84);
            rounded(library_search_clear_rect.x + 3, library_search_clear_rect.y + 2,
                    26, 26, 13.0f, color(0xe4e4e4));
            clear_glyph(library_search_clear_rect.x + 16, library_search_clear_rect.y + 15,
                        foreground);
        } else {
            // Left-aligned while the × is shown, so the label never runs under it.
            const int gx = group_x(library_search_rect, 34, 6, "按首字母定位", 18);
            rounded(gx, library_search_rect.y + 10, 34, 26, 8.0f, color(0xefeff1));
            if (centered) centered(gx + 17, library_search_rect.y + 23, "A-Z", secondary, 13, 30);
            else label(gx + 4, library_search_rect.y + 16, "A-Z", secondary, 13, 30);
            label(gx + 40, library_search_rect.y + 13, "按首字母定位", color(0x6e7681), 18, 126);
        }

        if (library->styled()) {
            rounded(library_more_rect.x, library_more_rect.y, library_more_rect.w,
                    library_more_rect.h, 23.0f, line_color);
            rounded(library_more_rect.x + 2, library_more_rect.y + 2, library_more_rect.w - 4,
                    library_more_rect.h - 4, 21.0f, color(0xffffff));
            const int gx = group_x(library_more_rect, 26, 8, "更多设置", 18);
            // A plus inside a ring, not a key badge: this opens a sheet, it is not
            // a physical button, and a START badge here would read as "delete".
            rounded(gx, library_more_rect.y + 11, 26, 26, 13.0f, color(0xf0f1f3));
            rect(frame, pitch, gx + 6, library_more_rect.y + 23, 14, 2, foreground);
            rect(frame, pitch, gx + 12, library_more_rect.y + 17, 2, 14, foreground);
            label(gx + 34, library_more_rect.y + 13, "更多设置", foreground, 18, 84);
        } else {
            label(736, 51, position, secondary, 20, 136);
        }

        const bool has_item = count != 0;
        const bool fav_selected = has_item && library->selected_favorite;
        const uint32_t fav_border = !has_item ? color(0xdcdcdc) :
            (fav_selected ? color(0xe0b23a) : line_color);
        const uint32_t fav_fill = !has_item ? color(0xeaeaea) :
            (fav_selected ? color(0xfff7dc) : color(0xffffff));
        const uint32_t fav_star = fav_selected ? color(0xf4c542) : color(0xaeb5bd);
        rounded(library_favorite_btn_rect.x, library_favorite_btn_rect.y,
                library_favorite_btn_rect.w, library_favorite_btn_rect.h, 23.0f, fav_border);
        rounded(library_favorite_btn_rect.x + 2, library_favorite_btn_rect.y + 2,
                library_favorite_btn_rect.w - 4, library_favorite_btn_rect.h - 4, 21.0f, fav_fill);
        const std::string fav_text = fav_selected ? "取消收藏" : "收藏游戏";
        {
            const int gx = group_x(library_favorite_btn_rect, 18, 6, fav_text, 18);
            favorite_star(gx + 9, library_favorite_btn_rect.y + 23, 18, fav_star);
            label(gx + 24, library_favorite_btn_rect.y + 13, fav_text,
                  has_item ? foreground : secondary, 18, 84);
        }
        // 删除 now lives in the 更多设置 sheet; the header keeps only the three
        // primary actions so the row fits without a second START badge.
        rect(frame, pitch, 892, 124, 1, 466, line_color);
    }
    }

    if (count == 0) {
        if (library && library->initial_active()) {
            const std::string sym(1, library->initial_char());
            label(82, 164, "首字母「" + sym + "」下暂无游戏", secondary, 24, 754);
            label(82, 211, "请切换其他首字母，按 " + std::string(platform.back_key) + " 或点击顶部 × 清除定位", secondary, 20, 754);
        } else if (library && library->favorites_only) {
            label(82, 164, "暂无收藏游戏", secondary, 24, 754);
            label(82, 211, "请在全部游戏中点击右上角「收藏游戏」或下拨右摇杆收藏", secondary, 20, 754);
        } else {
            label(82, 164, "暂无游戏", secondary, 24, 754);
            label(82, 211, platform.games_hint, secondary, 20, 754);
        }
    } else {
        const bool styled = library && library->styled();
        // Long Chinese titles are cut on a code-point boundary and marked with an
        // ellipsis, because the playtime column fixes the text width.
        const auto fit_name = [&](const std::string& text, int px, int limit) -> std::string {
            auto width_of = [&](const std::string& value) {
                int adv = measure(value, px);
                if (adv <= 0) adv = text_advance(value, px);
                return adv;
            };
            if (width_of(text) <= limit) return text;
            const std::string dots = "…";
            const int budget = limit - width_of(dots);
            std::string out;
            for (size_t i = 0; i < text.size();) {
                const unsigned char lead = static_cast<unsigned char>(text[i]);
                const size_t len = lead < 0x80 ? 1 : (lead >> 5) == 0x6 ? 2
                                 : (lead >> 4) == 0xe ? 3 : (lead >> 3) == 0x1e ? 4 : 1;
                if (i + len > text.size()) break;
                const std::string next = out + text.substr(i, len);
                if (width_of(next) > budget) break;
                out = next;
                i += len;
            }
            return out.empty() ? std::string() : out + dots;
        };
        for (int row = 0; row < visible_rows && first + size_t(row) < count; ++row) {
            if (partial_ok) {
                if ((partial->row_mask & (1u << row)) == 0) continue;
                const LibraryRect rr = library_row_rect(row);
                rect(frame, pitch, rr.x, rr.y, rr.w, rr.h, background);
            }
            const size_t index = first + size_t(row);
            const int y = 124 + row * 50;
            if (index == selected_index) {
                if (focus == Focus::Games) rounded(styled ? 24 : 48, y, styled ? 836 : 812, 46, 12.0f, selected);
                rounded(styled ? 36 : 64, y + 19, 8, 8, 4.0f, focus == Focus::Games ? accent : secondary);
            }
            const bool mark = index < saved.size() && saved[index];
            const bool fav_mark = library && !library->favorites_only && library->favorites &&
                index < library->favorites->size() && (*library->favorites)[index];
            constexpr int badge = 28, star = 22, gap = 8;
            const bool with_playtime = styled && library->show_playtime;
            const int title_x = styled ? 164 : 82;
            const int text_right = with_playtime ? 700 : 836;
            int name_limit = text_right - title_x;
            if (mark) name_limit -= badge + gap;
            if (fav_mark) name_limit -= star + gap;
            if (name_limit < 40) name_limit = 40;
            if (styled && library->show_numbers) {
                const std::string number = std::to_string(index + 1) + ".";
                int adv = measure(number, 24);
                if (adv <= 0) adv = text_advance(number, 24);
                label(108 - adv, y + 11, number, secondary, 24, 60);
            }
            if (styled && library->show_icons) {
                const std::string identity = library->identities && index < library->identities->size()
                    ? (*library->identities)[index] : labels[index];
                const game_icons::Ptr icon = library->icon_at ? library->icon_at(index)
                    : (library->icons ? library->icons->lookup(identity) : game_icons::Ptr());
                // Only the game's own JAR icon is drawn; no placeholder art.
                if (icon) blend_icon(frame, pitch, 116, y + 3, icon);
            }
            const std::string shown_name = styled ? fit_name(labels[index], 24, name_limit) : labels[index];
            if (index == selected_index) scrolled(title_x, y + 11, labels[index], foreground, 24, name_limit);
            else label(title_x, y + 11, shown_name, foreground, 24, name_limit);
            if (mark || fav_mark) {
                int adv = measure(shown_name, 24);
                if (adv > name_limit) adv = name_limit;
                int bx = title_x + adv + gap;
                if (fav_mark) {
                    favorite_star(bx + star / 2, y + 23, star, color(0xf4c542));
                    bx += star + gap;
                }
                if (mark) {
                    rounded(bx, y + 9, badge, 28, 8.0f, accent);
                    label(bx + 6, y + 15, "存", on_accent, 16, badge - 8);
                }
            }
            if (with_playtime) {
                if (library->play_ms && index < library->play_ms->size()) {
                    const int64_t played = (*library->play_ms)[index];
                    // "0m" reads like a glitch on a row that was never launched;
                    // a dash keeps the column aligned without a fake zero.
                    const std::string duration =
                        played > 0 ? menu_stats::duration_label(played) : "—";
                    int adv = measure(duration, 20);
                    if (adv <= 0) adv = text_advance(duration, 20);
                    label(836 - adv, y + 4, duration, played > 0 ? foreground : secondary, 20, 132);
                }
                if (library->play_last && index < library->play_last->size()) {
                    const std::string recent = menu_stats::recent_label((*library->play_last)[index]);
                    int adv = measure(recent, 16);
                    if (adv <= 0) adv = text_advance(recent, 16);
                    label(836 - adv, y + 27, recent, secondary, 16, 160);
                }
            }
        }
    }

    if (!partial_ok) {
    const auto option = [&](int y, Focus option_focus, const std::string& name,
                            const std::string& value, bool enabled, int max_width) {
        if (focus == option_focus) {
            rounded(908, y - 10, 332, 96, 12.0f, selected);
        }
        label(920, y, name, secondary, 20, 310);
        label(920, y + 37, value, enabled ? foreground : secondary, 24, max_width);
    };
    // The library pane has five rows (it adds 列表顺序); the legacy game menu
    // keeps the original four so its calibrated goldens stay byte-identical.
    const bool with_order = library != nullptr;
    const int option_step_px = with_order ? 92 : 108;
    int option_y = 138;
    option(option_y, Focus::Bezel, "遮罩", bezel_name(settings.bezel), true, 272);
    rect(frame, pitch, 920, option_y + option_step_px - 12, 310, 1, line_color);
    option_y += option_step_px;
    option(option_y, Focus::Filter, "滤镜", display_filter::name(settings.filter), true, 272);
    rect(frame, pitch, 920, option_y + option_step_px - 12, 310, 1, line_color);
    option_y += option_step_px;
    option(option_y, Focus::Speed, "速度", speed_label.empty() ? "原生" : speed_label, true, 120);
    rect(frame, pitch, 920, option_y + option_step_px - 12, 310, 1, line_color);
    option_y += option_step_px;
    option(option_y, Focus::Fps, "显示帧数", settings.show_fps ? "开启" : "关闭", true, 190);
    rounded(1178, option_y + 36, 52, 30, 15.0f, settings.show_fps ? accent : secondary);
    rounded(settings.show_fps ? 1203 : 1182, option_y + 40, 22, 22, 11.0f, on_accent);
    if (with_order) {
        rect(frame, pitch, 920, option_y + option_step_px - 12, 310, 1, line_color);
        option_y += option_step_px;
        option(option_y, Focus::Order, "列表顺序", order_name(settings.order), true, 272);
    }
    }

    // P8.11: no status -> the selected JAR's manifest name (details), else its label.
    // P8.11-r2: same right edge as the list text (82 + 754 = 836), left of the divider at 892.
    constexpr int detail_width = status_width;
    if (!partial_ok || partial->detail) {
        if (partial_ok) {
            rect(frame, pitch, library_detail_rect.x, library_detail_rect.y,
                 library_detail_rect.w, library_detail_rect.h, background);
        }
        if (!status.empty()) label(48, 586, status, color(status_error?0xc81e41:status_neutral?0x718094:0x208351), status_px, detail_width);
        else if (count != 0)
            scrolled(48, 586, selected_index < details.size() && !details[selected_index].empty()
                                  ? details[selected_index] : labels[selected_index], secondary, 20, detail_width);
    }
    if (partial_ok) return;
    rect(frame, pitch, 48, 621, 1184, 1, line_color);
    // Match the approved preview: three compact hints, one confirm action.
    // Keep the same footer in either pane; X/B remain optional shortcuts.
    if (library && platform.key_badge) {
        const auto badge_at = [&](int cx, int cy, const char* key, int h) {
            return platform.key_badge(frame, pitch, cx, cy, key, h);
        };
        badge_at(60, 665, "DPAD", 24);
        label(78, 653, "选择", secondary, 18, 46);
        badge_at(146, 665, "RSTICK", 24);
        label(164, 653, "收藏 / 定位", secondary, 18, 120);
        badge_at(348, 665, "L", 22);
        label(369, 653, "/", secondary, 18, 14);
        badge_at(398, 665, "R", 22);
        label(422, 653, "翻页", secondary, 18, 52);
        badge_at(514, 665, "Y", 24);
        label(532, 653, "继承存档", secondary, 18, 110);
        if (library->initial_active()) {
            badge_at(702, 665, "B", 24);
            label(720, 653, "清除定位", accent, 18, 180);
        } else {
            badge_at(718, 665, "START", 21);
            label(747, 653, "+", secondary, 18, 16);
            badge_at(788, 665, "SELECT", 21);
            label(820, 653, "退出", secondary, 18, 70);
        }
    } else {
        label(48, 653, "↑ ↓ 选择", secondary, 18, 90);
        label(160, 653, "← → 游戏 / 选项", secondary, 18, 148);
        label(326, 653, "L / R 翻页", secondary, 18, 148);
        label(500, 653, std::string(platform.inherit_key) + " 继承存档", secondary, 18, 160);
        if (library && library->initial_active())
            label(690, 653, std::string(platform.back_key) + " 清除定位", accent, 18, 230);
        else if (platform.footer_note && *platform.footer_note)
            label(690, 653, platform.footer_note, secondary, 18, 230);
    }
    rounded(936, 638, 140, 55, 27.5f, accent);
    switch_key(969, 665, 'X');
    label(995, 653, "继续", on_accent, 24, 65);
    rounded(1092, 638, 140, 55, 27.5f, accent);
    switch_key(1125, 665, 'A');
    label(1151, 653, "开始", on_accent, 24, 65);

    if (library && library->more && library->more->open) {
        const MoreSettingsState& more = *library->more;
        const int items = std::max<int>(1, int(more.items.size()));
        const int step = more_row_step(items);
        const int box_h = items > 6 ? 44 : 50;
        const int box_off = items > 6 ? 6 : 8;
        const int card_h = 96 + items * step + 56;
        const int card_y = (720 - card_h) / 2;
        rect(frame, pitch, 300, card_y + 8, 680, card_h, color(0xdfe5e4));
        rect(frame, pitch, 300, card_y, 680, card_h, color(0xffffff));
        rect(frame, pitch, 300, card_y, 680, 4, accent);
        label(332, card_y + 28, "更多设置", foreground, 28, 400);
        rect(frame, pitch, 332, card_y + 72, 616, 1, line_color);
        for (int i = 0; i < int(more.items.size()); ++i) {
            const int y = card_y + 86 + i * step;
            if (i == more.selected) rounded(320, y - box_off, 640, box_h, 10.0f, selected);
            label(348, y + 2, more.items[size_t(i)], foreground, 24, 592);
        }
        // Footer badges get breathing room: the glyph centre sits 8 px below the
        // divider and the label is vertically centred on it.
        const int foot_y = card_y + card_h - 34;
        rect(frame, pitch, 332, foot_y - 20, 616, 1, line_color);
        switch_key(348, foot_y + 4, 'A');
        label(376, foot_y - 5, "确认", secondary, 18, 80);
        switch_key(470, foot_y + 4, 'B');
        label(498, foot_y - 5, "返回", secondary, 18, 80);
    }

    if (library && library->about && library->about->open) {
        // Greedy wrap on UTF-8 code points so the introduction paragraph fits
        // the card at any font scale (the advance callback is the real one).
        const auto measured = [&](const std::string& s, int px) {
            const int adv = advance ? advance(s, px) : text_advance(s, px);
            return adv > 0 ? adv : host_menu::text_advance(s, px);
        };
        constexpr int pad_x = 332;
        constexpr int body_w = 616;
        constexpr int body_px = 20;
        constexpr int body_line = 30;
        std::vector<std::string> para;
        {
            const std::string& src = library->about_text;
            std::string line;
            size_t i = 0;
            while (i < src.size()) {
                const unsigned char lead = (unsigned char)src[i];
                const size_t n = lead < 0x80 ? 1 : (lead < 0xE0 ? 2 : (lead < 0xF0 ? 3 : 4));
                const std::string cp = src.substr(i, std::min(n, src.size() - i));
                const std::string probe = line + cp;
                if (!line.empty() && measured(probe, body_px) > body_w) {
                    para.push_back(line);
                    line = cp;
                } else {
                    line = probe;
                }
                i += n;
            }
            if (!line.empty()) para.push_back(line);
            if (para.empty()) para.push_back(std::string());
        }
        const int content_h = int(para.size()) * body_line + 12 + 46 * 4;
        const int card_h = 90 + content_h + 56;
        const int card_y = std::max(12, (720 - card_h) / 2);
        rect(frame, pitch, 300, card_y + 8, 680, card_h, color(0xdfe5e4));
        rect(frame, pitch, 300, card_y, 680, card_h, color(0xffffff));
        rect(frame, pitch, 300, card_y, 680, 4, accent);
        label(pad_x, card_y + 28, "关于", foreground, 28, 400);
        rect(frame, pitch, pad_x, card_y + 72, body_w, 1, line_color);
        int line_y = card_y + 92;
        for (const auto& line : para) {
            label(pad_x, line_y + 2, line, secondary, body_px, body_w);
            line_y += body_line;
        }
        line_y += 12;
        label(pad_x, line_y + 2, library->about_author, foreground, 22, body_w);
        line_y += 46;
        label(pad_x, line_y + 2, library->about_address, secondary, 20, body_w);
        line_y += 46;
        label(pad_x, line_y + 2, library->about_port, foreground, 20, body_w);
        line_y += 46;
        label(pad_x, line_y + 2, library->about_thanks, foreground, 22, body_w);
        const int foot_y = card_y + card_h - 34;
        rect(frame, pitch, pad_x, foot_y - 20, body_w, 1, line_color);
        switch_key(348, foot_y + 4, 'B');
        label(376, foot_y - 5, "返回", secondary, 18, 80);
    }
}

inline void render_delete(uint32_t* frame,size_t pitch,const menu_actions::Deletion& deletion,
                          const Text& text,const CenteredText& centered,
                          const PlatformHints& platform = PlatformHints{}) {
    if(!frame || pitch<size_t(width) || !deletion.open)return;
    // Reuse the launcher's rounded cards and controller icons.
    rect(frame,pitch,292,180,696,360,color(0xe4e9ee));
    rect(frame,pitch,296,184,688,352,color(0xffffff));
    const auto ink=color(0x26313e),muted=color(0x718094),red=color(0xc81e41);
    if(text){
        text(330,208,deletion.confirming?"确认删除":"删除选项",ink,26,620);
        text(330,250,deletion.label,muted,20,620);
        if(deletion.confirming){
            text(330,305,deletion.selection==0?"删除此游戏 JAR？":"删除此游戏的即时存档？",red,23,620);
            text(330,350,deletion.selection==0?"游戏存档、映射和设置将保留。":"删除后将无法继续此即时存档。",muted,17,620);
            text(330,383,"此操作无法撤销，请确认后执行。",muted,17,620);
        }else{
            for(int i=0;i<2;++i){
                rect(frame,pitch,326,293+i*62,628,50,color(i==deletion.selection?0xffe7ed:0xf2f4f7));
                text(344,306+i*62,i==0?"删除游戏":"删除即时存档",i==deletion.selection?red:ink,23,588);
            }
        }
        text(377,479,"确认",ink,18,80);text(553,479,"取消",ink,18,80);
    }
    const auto icon=[&](int x,const std::string& key){
        const char physical = key == platform.confirm_key ? 'A' : 'B';
        if(platform.button_icon && platform.button_icon(frame,pitch,x,489,physical))return;
        // Same centered circular token as the mapping page.
        for(int yy=-15;yy<=15;++yy)for(int xx=-15;xx<=15;++xx)
            if(xx*xx+yy*yy<=225)rect(frame,pitch,x+xx,489+yy,1,1,color(0x2a2a2a));
        if(centered)centered(x,489,key,color(0xffffff),16,26);
    };
    icon(350,platform.confirm_key);icon(526,platform.back_key);
}

inline void render_initial_index(uint32_t* frame, size_t pitch, const InitialIndexState& state,
                                 const Text& text, const CenteredText& centered,
                                 const PlatformHints& platform = PlatformHints{}) {
    if (!frame || pitch < size_t(width) || !state.open) return;
    // Soft translucent backdrop over the launcher frame.
    const uint32_t veil = color(0x141920);
    for (int yy = 0; yy < height; ++yy) {
        uint32_t* row = frame + size_t(yy) * pitch;
        for (int xx = 0; xx < width; ++xx) {
            const uint32_t dst = row[xx];
            uint32_t out = 0xff000000u;
            for (int shift = 0; shift < 24; shift += 8) {
                const uint32_t from = (dst >> shift) & 255u;
                const uint32_t to = (veil >> shift) & 255u;
                out |= ((from * 150u + to * 105u + 127u) / 255u) << shift;
            }
            row[xx] = out;
        }
    }
    const auto pixel = [&](int x, int y, uint32_t c, float coverage) {
        if (x < 0 || x >= width || y < 0 || y >= height || coverage <= 0.0f) return;
        uint32_t& dst = frame[size_t(y) * pitch + size_t(x)];
        if (coverage >= 1.0f) { dst = c; return; }
        uint32_t mixed = 0xff000000u;
        for (int shift = 0; shift < 24; shift += 8) {
            const float from = float((dst >> shift) & 255u);
            const float to = float((c >> shift) & 255u);
            mixed |= uint32_t(from + (to - from) * coverage + 0.5f) << shift;
        }
        dst = mixed;
    };
    const auto rounded = [&](int x, int y, int w, int h, float radius, uint32_t c) {
        const float cx = float(x) + float(w) * 0.5f;
        const float cy = float(y) + float(h) * 0.5f;
        const float inner_x = float(w) * 0.5f - radius;
        const float inner_y = float(h) * 0.5f - radius;
        for (int yy = y; yy < y + h; ++yy) {
            for (int xx = x; xx < x + w; ++xx) {
                const float dx = std::max(0.0f, std::fabs(float(xx) + 0.5f - cx) - inner_x);
                const float dy = std::max(0.0f, std::fabs(float(yy) + 0.5f - cy) - inner_y);
                const float coverage = std::min(1.0f, radius + 0.5f - std::sqrt(dx * dx + dy * dy));
                pixel(xx, yy, c, coverage);
            }
        }
    };
    const auto draw_center = [&](int cx, int cy, const std::string& s, uint32_t c, int px, int max_w) {
        if (centered) centered(cx, cy, s, c, px, max_w);
        else if (text) text(cx - text_advance(s, px) / 2, cy - px / 2, s, c, px, max_w);
    };

    const uint32_t accent = color(0xd91526);
    const uint32_t ink = color(0x1b2028);
    const uint32_t muted = color(0x6a737d);
    const uint32_t white = color(0xffffff);

    // Card with subtle border.
    rounded(initial_card_rect.x - 2, initial_card_rect.y - 2,
            initial_card_rect.w + 4, initial_card_rect.h + 4, 26.0f, color(0xdde2e8));
    rounded(initial_card_rect.x, initial_card_rect.y,
            initial_card_rect.w, initial_card_rect.h, 24.0f, white);

    if (text) text(initial_grid_x, 173, "按首字母定位", ink, 26, 360);

    // Top-right "全部游戏" / "全部收藏" reset pill.
    const std::string all_label = state.favorites_only ? "全部收藏" : "全部游戏";
    const bool all_focused = (state.cursor < 0);
    const bool all_active = (state.active_initial < 0 || state.active_initial >= initial_tiles);
    if (all_focused) {
        rounded(initial_all_rect.x, initial_all_rect.y,
                initial_all_rect.w, initial_all_rect.h, 22.0f, accent);
        draw_center(initial_all_rect.x + initial_all_rect.w / 2,
                    initial_all_rect.y + initial_all_rect.h / 2,
                    all_label, white, 20, initial_all_rect.w - 16);
    } else if (all_active) {
        rounded(initial_all_rect.x, initial_all_rect.y,
                initial_all_rect.w, initial_all_rect.h, 22.0f, color(0xf0a3a8));
        draw_center(initial_all_rect.x + initial_all_rect.w / 2,
                    initial_all_rect.y + initial_all_rect.h / 2,
                    all_label, white, 20, initial_all_rect.w - 16);
    } else {
        rounded(initial_all_rect.x, initial_all_rect.y,
                initial_all_rect.w, initial_all_rect.h, 22.0f, accent);
        rounded(initial_all_rect.x + 2, initial_all_rect.y + 2,
                initial_all_rect.w - 4, initial_all_rect.h - 4, 20.0f, color(0xfdecef));
        draw_center(initial_all_rect.x + initial_all_rect.w / 2,
                    initial_all_rect.y + initial_all_rect.h / 2,
                    all_label, color(0xc81e41), 20, initial_all_rect.w - 16);
    }

    // 3x9 A-Z + '#' tile grid.
    for (int i = 0; i < initial_tiles; ++i) {
        const LibraryRect r = initial_tile_rect(i);
        const bool populated = state.counts[size_t(i)] > 0;
        const bool is_cursor = (state.cursor == i);
        const bool is_active = (state.active_initial == i);
        uint32_t letter_ink = populated ? ink : color(0xc5c9d0);
        if (is_cursor && populated) {
            rounded(r.x, r.y, r.w, r.h, 16.0f, accent);
            letter_ink = white;
        } else if (is_cursor && !populated) {
            rounded(r.x, r.y, r.w, r.h, 16.0f, accent);
            rounded(r.x + 2, r.y + 2, r.w - 4, r.h - 4, 14.0f, color(0xf8f8f9));
            letter_ink = color(0x8c939d);
        } else if (is_active) {
            rounded(r.x, r.y, r.w, r.h, 16.0f, accent);
            rounded(r.x + 2, r.y + 2, r.w - 4, r.h - 4, 14.0f, color(0xfdecef));
            letter_ink = color(0xc81e41);
        } else {
            rounded(r.x, r.y, r.w, r.h, 16.0f, populated ? color(0xefeff1) : color(0xf8f8f9));
        }
        const std::string sym(1, initial_symbol(i));
        draw_center(r.x + r.w / 2, r.y + r.h / 2, sym, letter_ink, 24, r.w - 8);
    }

    // Subtle divider & footer strip inside card.
    rect(frame, pitch, initial_grid_x, 496, 814, 1, color(0xe8ecf0));
    if (text) {
        if (!state.feedback.empty()) {
            text(initial_grid_x, 514, state.feedback, color(0xc81e41), 17, 420);
        } else if (state.cursor < 0) {
            text(initial_grid_x, 514,
                 all_label + " · 共 " + std::to_string(state.total_in_tab) + " 款",
                 muted, 17, 420);
        } else {
            const int cnt = state.counts[size_t(state.cursor)];
            const std::string sym(1, initial_symbol(state.cursor));
            const std::string summary = cnt > 0
                ? ("首字母 " + sym + " · 共 " + std::to_string(cnt) + " 款")
                : ("首字母 " + sym + " · 暂无游戏");
            text(initial_grid_x, 514, summary, muted, 17, 420);
        }
        if (platform.key_badge) {
            constexpr int ih = 22, iy = 523, ty = 514;
            int x = 724;
            const auto step = [&](const char* key, const char* caption, int text_w) {
                const int w = std::max(22, platform.key_badge(nullptr, 0, 0, 0, key, ih));
                platform.key_badge(frame, pitch, x + w / 2, iy, key, ih);
                text(x + w + 6, ty, caption, muted, 17, text_w);
                x += w + 6 + text_w + 16;
            };
            step("DPAD", "选择", 40);
            step("A", "定位", 40);
            step("X", "全部", 40);
            step("B", "返回", 40);
        } else {
            const std::string hint =
                "方向键选择 · " + std::string(platform.confirm_key) + " 定位 · □ 全部 · " +
                std::string(platform.back_key) + " 返回";
            text(668, 514, hint, muted, 17, 380);
        }
    }
}

inline void render_exit_sheet(uint32_t* frame, size_t pitch, const Text& text,
                              const CenteredText& centered, const std::string& note,
                              const PlatformHints& platform = PlatformHints{}) {
    if (!frame || pitch < size_t(width)) return;
    (void)centered;
    const uint32_t card = color(0xf7f7f7);
    const uint32_t ink = color(0x262626);
    const uint32_t muted = color(0x696969);
    constexpr int w = 360;
    constexpr int h = 266;
    const int x = (width - w) / 2;
    const int y = (height - h) / 2;
    rect(frame, pitch, x, y, w, h, card);
    if (text) text(x + 28, y + 18, "即时存档", ink, 26, w - 56);
    const char* names[] = {"保存即时存档", "删除即时存档", "返回游戏", "退出游戏"};
    const char keys[] = {'A', 'X', 'Y', 'B'};
    for (int i = 0; i < 4; ++i) {
        const int cy = y + 72 + i * 46;
        const int cx = x + 44;
        const bool custom = platform.button_icon && platform.button_icon(frame,pitch,cx,cy,keys[i]);
        constexpr int n = kSwitchButtonN;
        const uint32_t* icon = switch_button_icon(keys[i]);
        const int left = cx - n / 2, top = cy - n / 2;
        for (int row = 0; !custom && row < n; ++row) for (int col = 0; col < n; ++col) {
            const uint32_t sample = icon[row * n + col];
            const unsigned alpha = sample >> 24;
            if (!alpha) continue;
            const int xx = left + col, yy = top + row;
            if ((unsigned)xx >= (unsigned)width || (unsigned)yy >= (unsigned)height) continue;
            uint32_t& dst = frame[size_t(yy) * pitch + xx];
            if (alpha >= 255) { dst = sample | 0xff000000u; continue; }
            uint32_t mixed = 0xff000000u;
            for (int shift = 0; shift < 24; shift += 8) {
                const float from = float((dst >> shift) & 255u);
                const float to = float((sample >> shift) & 255u);
                mixed |= uint32_t(from + (to - from) * (alpha / 255.0f) + 0.5f) << shift;
            }
            dst = mixed;
        }
        if (text) text(x + 72, cy - 12, names[i], ink, 24, w - 96);
    }
    if (text && !note.empty()) text(x + 28, y + h - 24, note, muted, 16, w - 56);
}

struct BezelPalette { uint32_t body, edge, accent, key, background, panel, detail, ink; };

inline const BezelPalette& bezel_palette(int bezel) {
    static constexpr BezelPalette palettes[] = {
        {0, 0, 0, 0, 0, 0, 0, 0xffffff},
        {0xb5c2d0, 0x6e839b, 0x365778, 0xd5dde4, 0x293e55, 0x304860, 0x8199b0, 0xe7edf4},
        {0x2e3339, 0xa4abb2, 0x707983, 0xc2c8cd, 0x202932, 0x2b3540, 0x8995a1, 0xe9eef3},
        {0xd4d0c1, 0x969589, 0x646962, 0xe8e4d6, 0x4c5048, 0x5a5e54, 0xa3a692, 0xf1eee1}
    };
    if(bezel>=4&&bezel<=6)bezel=bezel==4?3:bezel==5?1:2;
    return palettes[bezel > 0 && bezel < 4 ? bezel : 0];
}

// Static decoration is painted only when entering a game / clearing the
// framebuffer ring. The exact 480x640 game viewport remains unobstructed.
inline void render_bezel(uint32_t* frame, size_t pitch, int bezel, const Text& text,
                         const uint32_t* texture = nullptr, size_t texture_count = 0) {
    if (!frame || pitch < size_t(width)) return;
    (void)text;
    const BezelPalette& p = bezel_palette(bezel);
    // Only a complete active skin can use a texture. In particular, no-bezel
    // remains black even if a caller accidentally passes an earlier skin.
    if (bezel > 0 && bezel < bezel_count && texture &&
        texture_count == size_t(width) * height) {
        for (int y = 0; y < height; ++y) {
            uint32_t* dst = frame + size_t(y) * pitch;
            const uint32_t* src = texture + size_t(y) * width;
            if (y < game_y || y >= game_y + game_height) {
                std::copy(src, src + width, dst);
            } else {
                std::copy(src, src + game_x, dst);
                std::fill(dst + game_x, dst + game_x + game_width, color(0));
                std::copy(src + game_x + game_width, src + width, dst + game_x + game_width);
            }
        }
        return;
    }
    rect(frame, pitch, 0, 0, width, height, color(p.background));
    if (bezel <= 0 || bezel >= bezel_count) return;
    const auto block = [&](int x, int y, int w, int h, uint32_t rgb) {
        rect(frame, pitch, x, y, w, h, color(rgb));
    };
    const auto rounded = [&](int x, int y, int w, int h, float radius, uint32_t rgb) {
        const uint32_t c = color(rgb);
        const float cx = x + w * 0.5f, cy = y + h * 0.5f;
        for (int yy = y; yy < y + h; ++yy) for (int xx = x; xx < x + w; ++xx) {
            if (xx < 0 || xx >= width || yy < 0 || yy >= height) continue;
            const float dx = std::max(0.0f, std::fabs(xx + 0.5f - cx) - (w * 0.5f - radius));
            const float dy = std::max(0.0f, std::fabs(yy + 0.5f - cy) - (h * 0.5f - radius));
            const float a = std::min(1.0f, radius + 0.5f - std::sqrt(dx * dx + dy * dy));
            if (a <= 0) continue;
            uint32_t& dst = frame[size_t(yy) * pitch + size_t(xx)];
            uint32_t out = 0xff000000u;
            for (int shift = 0; shift < 24; shift += 8) {
                const float from = float((dst >> shift) & 255u), to = float((c >> shift) & 255u);
                out |= uint32_t(from + (to - from) * a + 0.5f) << shift;
            }
            dst = out;
        }
    };
    // Native geometry is the bounded fallback for a missing/malformed asset.
    // It uses only the three current palettes and keeps the game area black.
    block(348, 0, 584, height, p.edge);
    block(354, 0, 572, height, p.body);
    rounded(384, 25, 512, 670, 14, p.accent);
    block(396, 36, 488, 648, 0x151719);
    block(game_x, game_y, game_width, game_height, 0);
    rounded(604, 15, 72, 6, 3, p.edge);
    rounded(604, 701, 72, 6, 3, p.edge);
    rounded(366, 280, 12, 160, 6, p.key);
    rounded(902, 280, 12, 160, 6, p.key);
    for (int x : {40, 972}) {
        block(x, 152, 268, 1, p.panel);
        block(x, 568, 268, 1, p.panel);
        for (int i = 0; i < 3; ++i) rounded(x + 108 + i * 18, 588, 10, 3, 1.5f, p.detail);
    }
    rounded(115, 302, 118, 118, 24, p.edge);
    rounded(119, 306, 110, 110, 22, p.panel);
    rounded(158, 322, 32, 78, 6, p.key);
    rounded(135, 345, 78, 32, 6, p.key);
    rounded(164, 351, 20, 20, 4, p.accent);
    for (int row = 0; row < 4; ++row) for (int col = 0; col < 3; ++col) {
        const int x = 1046 + col * 44, y = 310 + row * 30;
        rounded(x, y, 32, 20, 6, p.edge);
        rounded(x + 2, y + 2, 28, 16, 5, p.panel);
        block(x + 11, y + 8, 10, 2, p.detail);
    }
}

constexpr int fps_font = 24;
constexpr int fps_margin = 4;
constexpr int fps_pad = 2;

struct FpsPlace {
    int x = 0, y = 0, w = 0, h = 0;
    int prefix_x = 0, number_x = 0, text_y = 0, max_width = 1;
};

inline int fps_fallback_width(const std::string& label) {
    int w = 0;
    for (unsigned char ch : label) w += ch < 128 ? fps_font / 2 : fps_font;
    return w;
}

// Background width is the ink of "FPS 88" and does not change for one digit.
// "FPS" stays on that two-digit origin. A single digit is drawn in the ones column.
inline FpsPlace place_fps(const std::string& value, int value_bearing, int prefix_advance,
                          int tens_advance, int slot_w, int slot_h, int slot_x, int slot_y) {
    if (prefix_advance <= 0 || tens_advance <= 0 || slot_w <= 0 || slot_h <= 0) {
        prefix_advance = fps_fallback_width("FPS ");
        tens_advance = fps_fallback_width("8");
        slot_w = fps_fallback_width("FPS 88");
        slot_h = fps_font;
        slot_x = 0;
        slot_y = 0;
        value_bearing = 0;
    }
    FpsPlace p;
    p.x = fps_margin;
    p.y = fps_margin;
    p.w = slot_w + fps_pad * 2;
    p.h = slot_h + fps_pad * 2;
    p.prefix_x = p.x + fps_pad - slot_x;
    p.text_y = p.y + fps_pad - slot_y;
    const int ones = value.size() == 1 ? tens_advance : 0;
    p.number_x = p.prefix_x + prefix_advance + ones - value_bearing;
    const int left = std::min(p.prefix_x, p.number_x);
    p.max_width = std::max(1, width - std::max(p.prefix_x, p.number_x));
    (void)left;
    return p;
}

inline void render_fps(uint32_t* frame, size_t pitch, int bezel,
                       const std::string& value, const Text& text,
                       int value_bearing = 0, int prefix_advance = 0, int tens_advance = 0,
                       int slot_w = 0, int slot_h = 0, int slot_x = 0, int slot_y = 0) {
    if (!frame || pitch < size_t(width)) return;
    const BezelPalette& p = bezel_palette(bezel);
    const FpsPlace box = place_fps(value, value_bearing, prefix_advance, tens_advance,
                                   slot_w, slot_h, slot_x, slot_y);
    rect(frame, pitch, box.x, box.y, box.w, box.h, color(p.panel));
    if (!text) return;
    text(box.prefix_x, box.text_y, "FPS ", color(p.ink), fps_font, box.max_width);
    text(box.number_x, box.text_y, value, color(p.ink), fps_font, box.max_width);
}

} // namespace host_menu
