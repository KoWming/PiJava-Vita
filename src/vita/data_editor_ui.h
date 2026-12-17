#pragma once
// PS Vita in-app Memory Cheat / Data Editor UI with built-in decimal keypad.
// Pure in-app decimal input overlay; no system OS keyboard dialog dependency.
#include "../host_keymap_ui.h"
#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace vita_data_ui {

constexpr size_t visible_rows = 8;

inline const char* type_name(char type) {
    switch (type) {
        case 'S': return "有符号16位 (short)";
        case 'B': return "有符号8位 (byte)";
        case 'J': return "有符号64位 (long)";
        case 'C': return "无符号16位 (char)";
        case '*': return "全部整数";
        default: return "有符号32位 (int)";
    }
}

inline char next_type(char type) {
    switch (type) {
        case 'I': return 'S';
        case 'S': return 'B';
        case 'B': return 'J';
        case 'J': return 'C';
        case 'C': return '*';
        default: return 'I';
    }
}

enum class PadMode { None = 0, Search = 1, Refine = 2, Edit = 3 };

struct NumPad {
    static constexpr int cols = 4;
    static constexpr int rows = 4;
    static constexpr int key_count = cols * rows;
    static constexpr size_t max_len = 20;

    PadMode mode = PadMode::None;
    std::string text;
    int cursor = 15; // default on "确定" when pre-filled, or digit "5" on fresh input

    bool open() const { return mode != PadMode::None; }

    void begin(PadMode m, const std::string& initial = "") {
        mode = m;
        text = initial.substr(0, max_len);
        cursor = initial.empty() ? 5 : 15;
    }

    void close() {
        mode = PadMode::None;
        text.clear();
    }

    void move(int dx, int dy) {
        const int col = ((cursor % cols) + dx + cols) % cols;
        const int row = ((cursor / cols) + dy + rows) % rows;
        cursor = row * cols + col;
    }

    enum class KeyAction { None, Confirm, Cancel };

    static const char* key_label(int idx) {
        static constexpr const char* kLabels[key_count] = {
            "7", "8", "9", "退格",
            "4", "5", "6", "正负",
            "1", "2", "3", "清空",
            "0", "00", "取消", "确定"
        };
        return (idx >= 0 && idx < key_count) ? kLabels[idx] : "";
    }

    KeyAction press(int idx) {
        if (idx < 0 || idx >= key_count) return KeyAction::None;
        cursor = idx;
        switch (idx) {
            case 0: append("7"); break;
            case 1: append("8"); break;
            case 2: append("9"); break;
            case 3: backspace(); break;
            case 4: append("4"); break;
            case 5: append("5"); break;
            case 6: append("6"); break;
            case 7: toggle_sign(); break;
            case 8: append("1"); break;
            case 9: append("2"); break;
            case 10: append("3"); break;
            case 11: text.clear(); break;
            case 12: append("0"); break;
            case 13: append("00"); break;
            case 14: return KeyAction::Cancel;
            case 15: return KeyAction::Confirm;
            default: break;
        }
        return KeyAction::None;
    }

    void append(const char* digits) {
        for (const char* p = digits; *p; ++p) {
            if (text.size() >= max_len) break;
            if (text == "0") text.clear();
            else if (text == "-0") text = "-";
            text.push_back(*p);
        }
    }

    void backspace() {
        if (!text.empty()) text.pop_back();
    }

    void toggle_sign() {
        if (text.empty()) text = "-";
        else if (text[0] == '-') text.erase(text.begin());
        else if (text.size() < max_len) text.insert(text.begin(), '-');
    }

    static int hit_key(int x, int y) {
        // Matches render() card geometry: keys start at (408, 250), step 118x82, size 108x70
        constexpr int gx = 408, gy = 250, sx = 118, sy = 82, kw = 108, kh = 70;
        if (x < gx || y < gy) return -1;
        const int col = (x - gx) / sx;
        const int row = (y - gy) / sy;
        if (col < 0 || col >= cols || row < 0 || row >= rows) return -1;
        if ((x - gx) % sx >= kw || (y - gy) % sy >= kh) return -1;
        return row * cols + col;
    }
};

struct State {
    size_t selection = 0;
    std::string note;
    bool note_error = false;
    NumPad pad;

    void reset_ui() {
        selection = 0;
        note.clear();
        note_error = false;
        pad.close();
    }

    void clamp(size_t count) { selection = count ? std::min(selection, count - 1) : 0; }

    void move(int delta, size_t count) {
        clamp(count);
        if (!count) return;
        if (delta == -1) selection = selection ? selection - 1 : count - 1;
        else if (delta == 1) selection = selection + 1 < count ? selection + 1 : 0;
        else if (delta < 0) selection -= std::min(selection, size_t(-delta));
        else selection += std::min(count - 1 - selection, size_t(delta));
    }

    size_t first() const { return selection / visible_rows * visible_rows; }
};

struct Row {
    std::string location;
    std::string value;
};

struct View {
    size_t count = 0;
    bool busy = false;
    bool ready = false;
    char type = 'I';
    std::string note;
    std::vector<Row> rows;
};

inline void render(uint32_t* f, size_t pitch, const State& st, const View& v,
                   const host_menu::Text& text, const host_menu::CenteredText& center,
                   const host_keymap::TextRight& right, const host_keymap::Platform& platform) {
    if (!f || pitch < 1280) return;
    using host_menu::rect;
    using host_menu::color;
    const auto ink = color(0x26313e), muted = color(0x718094), red = color(0xc81e41), white = color(0xffffff);

    rect(f, pitch, 0, 0, 1280, 720, color(0xf2f4f7));
    rect(f, pitch, 0, 0, 1280, 82, white);
    // 3-tab header matching host_keymap::render when has_data_tab=true
    rect(f, pitch, 496, 27, 5, 30, red);
    if (center) {
        const std::string save_tab = "存档与退出", map_tab = "修改按键映射", data_tab = "内存修改";
        const int save_w = host_menu::text_advance(save_tab, 29);
        const int map_w = host_menu::text_advance(map_tab, 29);
        const int data_w = host_menu::text_advance(data_tab, 29);
        center(49 + save_w / 2, 42, save_tab, muted, 29, save_w);
        center(267 + map_w / 2, 42, map_tab, muted, 29, map_w);
        center(513 + data_w / 2, 42, data_tab, ink, 29, data_w);
    }
    if (platform.draw_prompt && platform.draw_prompt(nullptr, 0, 0, 0, "L", 26) > 0) {
        platform.draw_prompt(f, pitch, 1070, 42, "L", 26);
        platform.draw_prompt(f, pitch, 1116, 42, "R", 26);
    } else {
        host_keymap::prompt(f, pitch, 1080, 42, "L", 30, center);
        host_keymap::prompt(f, pitch, 1122, 42, "R", 30, center);
    }
    if (center) center(1191, 42, "切换页面", muted, 18, 92);
    rect(f, pitch, 32, 625, 1216, 1, color(0xdfe4eb));

    if (text) {
        text(48, 99, "候选数量：" + std::to_string(v.count) + (v.busy ? " · 扫描中…" : ""), ink, 21, 700);
        text(780, 100, std::string("类型：") + type_name(v.type), muted, 20, 452);
        text(48, 132, "位置", muted, 17, 820);
        text(920, 132, "当前值", muted, 17, 300);
    }

    const size_t first = st.first();
    const size_t rows = std::min(visible_rows, v.rows.size());
    const size_t chosen = st.selection >= first ? st.selection - first : visible_rows;
    for (size_t row = 0; row < visible_rows; ++row) {
        const int y = 160 + int(row) * 44;
        const bool selected = row == chosen && row < rows;
        host_keymap::rounded(f, pitch, 48, y, 1184, 40, 7, selected ? color(0xffe7ed) : white);
        if (selected) rect(f, pitch, 48, y + 6, 4, 28, red);
        if (text && row < rows) {
            text(64, y + 9, std::to_string(first + row + 1) + ". " + v.rows[row].location, selected ? red : ink, 18, 832);
            text(920, y + 9, v.rows[row].value, selected ? red : ink, 18, 296);
        }
    }

    if (text) {
        if (v.rows.empty()) {
            const char* hint = v.busy ? "正在扫描游戏堆内存，请稍候；按 ○ 取消"
                             : v.ready ? "没有匹配结果；按 SELECT 重新首次搜索"
                                       : "按 SELECT 输入游戏中显示的整数开始首次搜索";
            text(64, 177, hint, muted, 20, 1150);
        }
        if (v.count) {
            text(48, 530, "当前项：" + std::to_string(st.selection + 1) + " / " + std::to_string(v.count) + " · ↑ / ↓ 逐项 · ← / → 翻页", muted, 17, 1184);
        } else {
            text(48, 530, "返回游戏改变数值后，再进此页按 □ 继续筛选", muted, 17, 1184);
        }
        const std::string& note = st.note.empty() ? v.note : st.note;
        if (!note.empty()) text(48, 563, note, st.note_error ? red : color(0x208351), 17, 1184);
        text(48, 595, "流程：SELECT 首次搜索 → 回游戏改变数值 → □ 继续筛选 → × 修改选中值", muted, 15, 1184);
    }

    if (st.pad.open()) {
        for (int y = 82; y < 625; ++y)
            for (int x = 0; x < 1280; ++x)
                host_keymap::blend(f[size_t(y) * pitch + size_t(x)], color(0x15202b), 128);
        host_keymap::rounded(f, pitch, 380, 114, 520, 488, 16, white);
        const char* title = st.pad.mode == PadMode::Search ? "输入首次搜索数值"
                          : st.pad.mode == PadMode::Refine ? "输入继续筛选数值"
                                                           : "输入修改后的新数值";
        if (text) text(408, 134, title, ink, 24, 464);
        // Display box
        host_keymap::rounded(f, pitch, 408, 176, 464, 56, 10, color(0xf2f4f7));
        host_keymap::rounded(f, pitch, 410, 178, 460, 52, 8, white);
        if (text) {
            const std::string shown = st.pad.text.empty() ? "0" : st.pad.text;
            text(426, 190, shown, st.pad.text.empty() ? muted : ink, 28, 430);
        }
        // 4x4 numeric keypad
        for (int i = 0; i < NumPad::key_count; ++i) {
            const int col = i % NumPad::cols;
            const int row = i / NumPad::cols;
            const int kx = 408 + col * 118;
            const int ky = 250 + row * 82;
            const bool focused = i == st.pad.cursor;
            const bool is_confirm = i == 15;
            const bool is_cancel = i == 14;
            const uint32_t border = focused ? red : is_confirm ? color(0x208351) : color(0xcbd4df);
            const uint32_t bg = focused ? color(0xffe7ed)
                              : is_confirm ? color(0xe8f6ef)
                              : is_cancel ? color(0xf8f9fb)
                                          : white;
            const uint32_t fg = focused ? red : is_confirm ? color(0x208351) : ink;
            host_keymap::rounded(f, pitch, kx, ky, 108, 70, 10, border);
            host_keymap::rounded(f, pitch, kx + 2, ky + 2, 104, 66, 8, bg);
            if (center) center(kx + 54, ky + 35, NumPad::key_label(i), fg, 22, 96);
        }
        host_keymap::footer(f, pitch,
                            {{platform.confirm, "输入/确认"}, {platform.back, "退格/取消"}, {platform.save, "直接确定"}},
                            text, center, right, &platform);
        return;
    }

    host_keymap::footer(f, pitch,
                        {{platform.confirm, "修改"}, {platform.back, v.busy ? "取消扫描" : "返回"},
                         {platform.reset, "继续筛选"}, {platform.global, "切换类型"}, {platform.save, "首次搜索"}},
                        text, center, right, &platform);
}

} // namespace vita_data_ui
