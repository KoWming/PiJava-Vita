#!/usr/bin/env python3
"""HOST O2 + ASan/UBSan verification for Vita Favorites & A-Z/# Initial-Letter Index.

Covers:
1. game_favorites.h persistence, atomic .previous recovery, corrupted-file rejection,
   and original catalog order preservation.
2. pinyin_initials.h & launcher_library.h: GB2312 L1 + Unihan 15.0 CJK Pinyin initials,
   Traditional/rare CJK, ASCII/fullwidth Latin, digits/symbols -> '#', dynamic per-tab
   bucket_counts, selection preservation, 5000-item scale, and real 477-game library audit.
3. host_menu.h & vita_original_ui.h: header hit-testing, 3x9 InitialIndexState geometry
   & gamepad navigation, zero rect overlaps, zero native IME symbols, and real-font
   1280x720 visual preview rendering.
"""
from __future__ import annotations

import argparse
import os
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

HARNESS_CPP = r"""
#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <string>
#include <vector>

#include "game_favorites.h"
#include "host_font.h"
#include "host_menu.h"
#include "launcher_library.h"
#include "vita/original_ui.h"

namespace fs = std::filesystem;

struct Entry {
    std::string label;
    std::string path;
};

static std::vector<uint8_t> read_bytes(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    assert(in.good());
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)),
                                std::istreambuf_iterator<char>());
}

static void write_text(const fs::path& p, const std::string& data) {
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    assert(out.good());
    out.write(data.data(), std::streamsize(data.size()));
    assert(out.good());
}

static void write_rgba_raw(const fs::path& p, const std::vector<uint32_t>& frame) {
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    assert(out.good());
    out.write(reinterpret_cast<const char*>(frame.data()),
              std::streamsize(frame.size() * sizeof(uint32_t)));
    assert(out.good());
}

static void test_favorites(const fs::path& dir) {
    const fs::path cfg = dir / "favorites.cfg";
    const fs::path prev = dir / "favorites.cfg.previous";

    // Missing file -> writable empty store.
    game_favorites::Store st;
    assert(st.load(cfg.string()));
    assert(st.writable);
    assert(st.paths.empty());

    // Add, persist, reload.
    assert(st.set(cfg.string(), "/games/b.jar", true));
    assert(st.set(cfg.string(), "/games/中文游戏.jar", true));
    assert(st.contains("/games/b.jar"));
    assert(st.contains("/games/中文游戏.jar"));
    assert(!st.contains("/games/a.jar"));

    game_favorites::Store reloaded;
    assert(reloaded.load(cfg.string()));
    assert(reloaded.writable);
    assert(reloaded.paths == st.paths);

    // Order preserves original catalog order.
    std::vector<Entry> catalog = {
        {"A", "/games/a.jar"},
        {"中文游戏", "/games/中文游戏.jar"},
        {"B", "/games/b.jar"},
    };
    const auto ordered = reloaded.order(catalog);
    assert(ordered.size() == 2);
    assert(ordered[0].path == "/games/中文游戏.jar");
    assert(ordered[1].path == "/games/b.jar");

    // Atomic .previous recovery when primary is missing.
    fs::rename(cfg, prev);
    game_favorites::Store recovered;
    assert(recovered.load(cfg.string()));
    assert(recovered.writable);
    assert(recovered.paths == st.paths);
    assert(recovered.set(cfg.string(), "/games/b.jar", false));
    assert(!recovered.contains("/games/b.jar"));
    assert(recovered.contains("/games/中文游戏.jar"));

    // Corrupted files must fail closed and refuse overwrite.
    const std::vector<std::string> bad_payloads = {
        "WRONG_HEADER 1\n",
        "J2ME_FAVORITES 1\n\n",
        "J2ME_FAVORITES 1\n2f61", // missing trailing newline
        "J2ME_FAVORITES 1\nzz\n",
        "J2ME_FAVORITES 1\n2f61\n2f61\n", // duplicate
        "J2ME_FAVORITES 1\n00\n",         // NUL byte
    };
    for (size_t i = 0; i < bad_payloads.size(); ++i) {
        const fs::path bad = dir / ("bad_" + std::to_string(i) + ".cfg");
        write_text(bad, bad_payloads[i]);
        game_favorites::Store bad_st;
        assert(!bad_st.load(bad.string()));
        assert(!bad_st.writable);
        assert(!bad_st.set(bad.string(), "/games/x.jar", true));
        // Original corrupted bytes untouched.
        const auto after = read_bytes(bad);
        assert(std::string(after.begin(), after.end()) == bad_payloads[i]);
    }
}

static void test_pinyin_and_library(const fs::path& real_games_dir) {
    // ASCII, full-width, whitespace, BOM, digits, symbols.
    assert(launcher_library::initial_bucket("Alpha") == 0);
    assert(launcher_library::initial_bucket("alpha") == 0);
    assert(launcher_library::initial_bucket("   snake") == 'S' - 'A');
    assert(launcher_library::initial_bucket("\xef\xbb\xbf\xe3\x80\x80Zelda") == 'Z' - 'A');
    assert(launcher_library::initial_bucket("\xef\xbc\xa1\xef\xbc\xa2") == 0); // fullwidth A
    assert(launcher_library::initial_bucket("\xef\xbd\x93nake") == 'S' - 'A'); // fullwidth s
    assert(launcher_library::initial_bucket("6270原装贪吃蛇") == launcher_library::bucket_other);
    assert(launcher_library::initial_bucket("(新)月夜弯刃") == launcher_library::bucket_other);
    assert(launcher_library::initial_bucket("（幻世）真龙") == launcher_library::bucket_other);
    assert(launcher_library::initial_bucket("") == launcher_library::bucket_other);
    assert(launcher_library::initial_bucket("   ") == launcher_library::bucket_other);
    assert(launcher_library::initial_bucket(std::string("\xff\xfe", 2)) == launcher_library::bucket_other);

    // Mainland GB2312 L1 primary readings + polyphonic checks.
    const std::vector<std::pair<std::string, char>> cjk_cases = {
        {"傲世奇侠", 'A'}, {"八仙过海", 'B'}, {"长安幻想", 'C'}, {"长生诀", 'C'},
        {"大话西游", 'D'}, {"封神榜", 'F'}, {"古剑奇谭", 'G'}, {"豪侠传", 'H'},
        {"九天仙境", 'J'}, {"傀儡师", 'K'}, {"龙虎山客栈", 'L'}, {"吕洞宾", 'L'},
        {"梦幻西游", 'M'}, {"哪吒闹海", 'N'}, {"盘古开天", 'P'}, {"七侠五义", 'Q'},
        {"热血传奇", 'R'}, {"三国志", 'S'}, {"贪吃蛇", 'T'}, {"武林外传", 'W'},
        {"仙剑奇侠传", 'X'}, {"厦门风云", 'X'}, {"月夜弯刃", 'Y'}, {"曾国藩", 'Z'},
        {"重装机兵", 'Z'}, {"泊舟记", 'B'},
        // GB2312 L2 / Unihan fallback & Traditional Chinese
        {"喋血街头", 'D'}, {"弑神传", 'S'}, {"逍遥游", 'X'},
        {"龍虎門", 'L'}, {"劍俠情緣", 'J'}, {"俠客行", 'X'}, {"聖劍傳說", 'S'}, {"戰神", 'Z'},
    };
    for (const auto& kv : cjk_cases) {
        const int got = launcher_library::initial_bucket(kv.first);
        const char gc = launcher_library::bucket_char(got);
        if (gc != kv.second) {
            std::cerr << "PINYIN MISMATCH for " << kv.first << ": got=" << gc << " want=" << kv.second << "\n";
            std::abort();
        }
    }

    // Dynamic bucket counts across All vs Favorites tab + rebuild selection preservation.
    std::vector<Entry> catalog = {
        {"6270原装贪吃蛇", "/g/6270.jar"},
        {"傲世奇侠", "/g/asqx.jar"},
        {"九天仙境", "/g/jtxj.jar"},
        {"龙虎山客栈", "/g/lhskz.jar"},
        {"七侠五义", "/g/qxwy.jar"},
        {"三国志", "/g/sgz.jar"},
        {"SnakeIII", "/g/snake.jar"},
        {"仙剑奇侠传", "/g/xj.jar"},
    };
    std::set<std::string> favs = {"/g/asqx.jar", "/g/snake.jar", "/g/6270.jar"};
    auto is_fav = [&](const std::string& p) { return favs.count(p) != 0; };

    launcher_library::View view;
    const auto all_counts = view.bucket_counts(catalog, is_fav);
    assert(all_counts['A' - 'A'] == 1);
    assert(all_counts['S' - 'A'] == 2); // 三国志 + SnakeIII
    assert(all_counts['J' - 'A'] == 1);
    assert(all_counts['L' - 'A'] == 1);
    assert(all_counts['Q' - 'A'] == 1);
    assert(all_counts['X' - 'A'] == 1);
    assert(all_counts[launcher_library::bucket_other] == 1); // 6270
    assert(all_counts['E' - 'A'] == 0);

    std::vector<Entry> visible;
    int sel = 0;
    view.rebuild(catalog, is_fav, visible, sel);
    assert(visible.size() == 8);
    sel = 6; // SnakeIII
    view.set_initial('S' - 'A');
    view.rebuild(catalog, is_fav, visible, sel);
    assert(visible.size() == 2);
    assert(visible[size_t(sel)].path == "/g/snake.jar");

    // Switch to favorites while initial == 'S' -> only SnakeIII remains, still selected!
    view.favorites_only = true;
    const auto fav_counts = view.bucket_counts(catalog, is_fav);
    assert(fav_counts['A' - 'A'] == 1);
    assert(fav_counts['S' - 'A'] == 1);
    assert(fav_counts[launcher_library::bucket_other] == 1);
    assert(fav_counts['J' - 'A'] == 0);
    view.rebuild(catalog, is_fav, visible, sel);
    assert(visible.size() == 1);
    assert(sel == 0 && visible[0].path == "/g/snake.jar");

    // Clear initial inside favorites -> 3 favorites, SnakeIII still selected!
    view.clear_initial();
    view.rebuild(catalog, is_fav, visible, sel);
    assert(visible.size() == 3);
    assert(visible[size_t(sel)].path == "/g/snake.jar");

    // 5000-item scale test.
    std::vector<Entry> big;
    big.reserve(5000);
    for (int i = 0; i < 5000; ++i) {
        char lead = (i % 27 < 26) ? char('A' + (i % 27)) : '0';
        big.push_back({std::string(1, lead) + "Game_" + std::to_string(i), "/big/" + std::to_string(i) + ".jar"});
    }
    launcher_library::View bv;
    auto big_counts = bv.bucket_counts(big, [](const std::string&) { return false; });
    int big_sum = 0;
    for (int c : big_counts) big_sum += c;
    assert(big_sum == 5000);
    bv.set_initial('M' - 'A');
    std::vector<Entry> big_vis;
    int big_sel = 0;
    bv.rebuild(big, [](const std::string&) { return false; }, big_vis, big_sel);
    assert(int(big_vis.size()) == big_counts['M' - 'A']);

    // Optional real 477-game Chinese library audit.
    if (!real_games_dir.empty() && fs::is_directory(real_games_dir)) {
        std::vector<Entry> real_cat;
        for (const auto& de : fs::directory_iterator(real_games_dir)) {
            if (!de.is_regular_file()) continue;
            if (de.path().extension() == ".jar") {
                real_cat.push_back({de.path().stem().string(), de.path().string()});
            }
        }
        assert(real_cat.size() >= 400);
        launcher_library::View rv;
        auto rc = rv.bucket_counts(real_cat, [](const std::string&) { return false; });
        int total = 0, populated = 0;
        for (int i = 0; i < launcher_library::bucket_count; ++i) {
            total += rc[size_t(i)];
            if (rc[size_t(i)] > 0) ++populated;
        }
        assert(total == int(real_cat.size()));
        assert(populated >= 20);
        // Verify specific real games map to expected letters.
        assert(rc['A' - 'A'] >= 15);
        assert(rc['S' - 'A'] >= 50);
        assert(rc['Z' - 'A'] >= 30);
        assert(rc[launcher_library::bucket_other] >= 5);
        std::cout << "REAL_LIBRARY_AUDIT jars=" << total << " populated_buckets=" << populated << "\n";
    }
}

static bool rects_overlap(const host_menu::LibraryRect& a, const host_menu::LibraryRect& b) {
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

static void test_ui_geometry_and_navigation() {
    using namespace host_menu;
    // Header widgets must not overlap each other or existing delete/options/list/footer widgets.
    const std::vector<LibraryRect> header_boxes = {
        library_favorites_rect,
        library_all_rect,
        library_search_rect,
        library_favorite_btn_rect,
        library_more_rect,
        {48, 124, 812, 450},  // 9-row list
        {908, 128, 332, 428}, // right options
        {320, 638, 160, 55},  // L/R
        {490, 638, 190, 55},  // inherit
        library_footer_clear_rect,
        {936, 638, 140, 55},  // continue
        {1092, 638, 140, 55}, // start
    };
    for (size_t i = 0; i < header_boxes.size(); ++i) {
        for (size_t j = i + 1; j < header_boxes.size(); ++j) {
            assert(!rects_overlap(header_boxes[i], header_boxes[j]));
        }
    }
    // Clear button lies cleanly inside search pill.
    assert(library_search_clear_rect.x >= library_search_rect.x);
    assert(library_search_clear_rect.x + library_search_clear_rect.w <= library_search_rect.x + library_search_rect.w);

    assert(library_header_hit(100, 55, false) == LibraryHeaderAction::TabFavorites);
    assert(library_header_hit(300, 55, false) == LibraryHeaderAction::TabAll);
    // 00.70 header: A-Z pill 424..628; favorites 996..1112, more 1124..1244 (right margin).
    assert(library_header_hit(500, 55, false) == LibraryHeaderAction::InitialIndex);
    assert(library_header_hit(1180, 55, false) == LibraryHeaderAction::MoreSettings);
    assert(library_header_hit(607, 55, true) == LibraryHeaderAction::ClearInitial);
    assert(library_header_hit(1050, 55, false) == LibraryHeaderAction::ToggleFavorite);
    // The A-Z pill grew rightward but keeps its left edge.
    assert(library_header_hit(430, 55, false) == LibraryHeaderAction::InitialIndex);
    assert(library_header_hit(625, 55, false) == LibraryHeaderAction::InitialIndex);
    assert(library_header_hit(635, 55, false) == LibraryHeaderAction::None);
    assert(library_header_hit(1250, 55, true) == LibraryHeaderAction::None);
    assert(library_header_hit(740, 660, false) == LibraryHeaderAction::None);
    assert(library_header_hit(740, 660, true) == LibraryHeaderAction::ClearInitial);
    assert(library_header_hit(900, 55, true) == LibraryHeaderAction::None);

    // 3x9 InitialIndex overlay geometry: zero tile overlaps, symmetric inside card, no overlap with All button.
    for (int i = 0; i < initial_tiles; ++i) {
        const LibraryRect r = initial_tile_rect(i);
        assert(r.x > initial_card_rect.x && r.x + r.w < initial_card_rect.x + initial_card_rect.w);
        assert(r.y > initial_card_rect.y && r.y + r.h < initial_card_rect.y + initial_card_rect.h);
        assert(!rects_overlap(r, initial_all_rect));
        for (int j = i + 1; j < initial_tiles; ++j) {
            assert(!rects_overlap(r, initial_tile_rect(j)));
        }
        const auto h = initial_index_hit(r.x + r.w / 2, r.y + r.h / 2);
        assert(h.kind == InitialIndexHit::Kind::Tile && h.tile == i);
    }
    assert(initial_index_hit(initial_all_rect.x + 20, initial_all_rect.y + 20).kind == InitialIndexHit::Kind::AllButton);
    assert(initial_index_hit(initial_card_rect.x - 10, initial_card_rect.y).kind == InitialIndexHit::Kind::Outside);
    assert(initial_index_hit(initial_card_rect.x + 10, initial_card_rect.y + 10).kind == InitialIndexHit::Kind::InsideCard);

    // Gamepad navigation inside InitialIndexState.
    InitialIndexState st;
    std::array<int, initial_tiles> counts{};
    counts[2] = 5;  // 'C'
    counts[18] = 9; // 'S'
    st.open_with(false, -1, 14, counts);
    assert(st.open && st.cursor == 2); // first populated bucket
    st.move(0, -1); // row 0 up -> All pill (-1)
    assert(st.cursor == -1);
    st.move(0, 1);  // down from All pill -> 'I' (8)
    assert(st.cursor == 8);
    st.move(1, 0);  // right wrap -> 'A' (0)
    assert(st.cursor == 0);
    st.move(-1, 0); // left wrap -> 'I' (8)
    assert(st.cursor == 8);
    st.move(0, 1);  // row 1 'R' (17)
    assert(st.cursor == 17);
    st.move(0, 1);  // row 2 '#' (26)
    assert(st.cursor == 26);
    st.move(0, 1);  // row 2 down -> All pill (-1)
    assert(st.cursor == -1);
    st.open_with(true, 18, 9, counts);
    assert(st.cursor == 18 && st.active_initial == 18 && st.favorites_only);
}

static void render_previews(const fs::path& repo_root, const fs::path& preview_dir) {
    if (preview_dir.empty()) return;
    fs::create_directories(preview_dir);

    host_font::Font font;
    auto f0 = read_bytes(repo_root / "romfs/font/DejaVuSans.ttf");
    auto f1 = read_bytes(repo_root / "romfs/font/DroidSansFallbackFull.ttf");
    assert(font.add_font(f0.data(), f0.size()));
    assert(font.add_font(f1.data(), f1.size()));

    std::vector<uint32_t> frame(size_t(host_menu::width) * host_menu::height, 0);
    auto cb = vita_original_ui::font_callbacks(font, frame.data(), host_menu::width);
    host_menu::Settings settings;
    settings.bezel = 4;
    settings.filter = display_filter::Filter::Original;
    settings.show_fps = true;

    const std::vector<std::string> all_labels = {
        "6270原装贪吃蛇", "傲世奇侠", "九天仙境", "龙虎山客栈",
        "七侠五义", "三国志", "SnakeIII", "仙剑奇侠传", "月夜弯刃"
    };
    const std::vector<uint8_t> all_saved = {1, 0, 1, 0, 0, 1, 0, 0, 0};
    const std::vector<uint8_t> all_favs = {1, 1, 0, 0, 0, 0, 1, 0, 0};

    // 1. Main Library header with Favorites + A-Z trigger pill.
    // Playtime columns: rows show "1h 19m" / "尚未游玩" like the upstream list.
    std::vector<std::string> row_paths;
    std::vector<std::string> row_ids;
    std::vector<int64_t> play_ms;
    std::vector<int64_t> play_last;
    for (size_t i = 0; i < all_labels.size(); ++i) {
        row_paths.push_back(all_labels[i] + ".jar");
        row_ids.push_back("id" + std::to_string(i));
        play_ms.push_back(i % 3 == 0 ? int64_t(79 * 60000) : (i % 3 == 1 ? int64_t(0) : int64_t(3600000)));
        play_last.push_back(i % 3 == 0 ? int64_t(1764401640) : int64_t(0));
    }

    host_menu::LibraryState lib;
    lib.favorites_only = false;
    lib.favorite_count = 3;
    lib.total_count = 477;
    lib.initial = -1;
    lib.favorites = &all_favs;
    lib.selected_favorite = true;
    lib.show_numbers = true;
    lib.show_playtime = true;
    lib.paths = &row_paths;
    lib.identities = &row_ids;
    lib.play_ms = &play_ms;
    lib.play_last = &play_last;
    vita_original_ui::render_menu(frame.data(), host_menu::width, all_labels, 0,
        host_menu::Focus::Games, settings, "", cb.text, cb.center, "原生",
        all_saved, cb.advance, {}, 0, nullptr, false, true, nullptr, &lib);
    write_rgba_raw(preview_dir / "01-all-header.rgba", frame);

    // 2. "按首字母定位" overlay matching user's reference style (All pill active coral-pink, populated vs empty tiles).
    host_menu::InitialIndexState idx;
    std::array<int, host_menu::initial_tiles> counts = {
        22, 9, 41, 19, 0, 9, 0, 18, 0,
        31, 7, 24, 31, 0, 0, 0, 24, 0,
        69, 25, 0, 0, 10, 37, 24, 43, 11
    };
    idx.open_with(false, -1, 477, counts);
    idx.cursor = 0; // Focus on 'A'
    // First save one with cursor on All pill? No, let's show cursor on 'S' with All active, AND one with cursor on All!
    idx.cursor = -1; // All focused? Wait: to match user's screenshot closely with coral-pink All pill + gray tiles, put cursor on 'S' in 03 and cursor on 'A' in 02.
    idx.cursor = 0;
    vita_original_ui::render_initial_index(frame.data(), host_menu::width, idx, cb.text, cb.center);
    write_rgba_raw(preview_dir / "02-index-overlay-all.rgba", frame);

    // 3. Re-render base filtered to 'S', then overlay with active='S' and cursor='E' (empty feedback demo).
    const std::vector<std::string> s_labels = {"三国志", "SnakeIII"};
    const std::vector<uint8_t> s_saved = {1, 0};
    const std::vector<uint8_t> s_favs = {0, 1};
    lib.initial = 'S' - 'A';
    lib.favorites = &s_favs;
    lib.selected_favorite = false;
    vita_original_ui::render_menu(frame.data(), host_menu::width, s_labels, 0,
        host_menu::Focus::Games, settings, "", cb.text, cb.center, "原生",
        s_saved, cb.advance, {}, 0, nullptr, false, true, nullptr, &lib);
    write_rgba_raw(preview_dir / "04-filtered-active.rgba", frame);

    idx.open_with(false, 'S' - 'A', 477, counts);
    idx.cursor = 'E' - 'A';
    idx.feedback = "首字母「E」下暂无游戏";
    vita_original_ui::render_initial_index(frame.data(), host_menu::width, idx, cb.text, cb.center);
    write_rgba_raw(preview_dir / "03-index-overlay-active.rgba", frame);

    // 5. Filtered empty state (e.g. Favorites tab + initial 'L' after unfavoriting last item).
    lib.favorites_only = true;
    lib.initial = 'L' - 'A';
    lib.favorites = nullptr;
    lib.selected_favorite = false;
    vita_original_ui::render_menu(frame.data(), host_menu::width, {}, 0,
        host_menu::Focus::Games, settings, "", cb.text, cb.center, "原生",
        {}, cb.advance, {}, 0, nullptr, false, true, nullptr, &lib);
    write_rgba_raw(preview_dir / "05-filtered-empty.rgba", frame);
}

int main(int argc, char** argv) {
    assert(argc >= 3);
    const fs::path tmp_dir = argv[1];
    const fs::path repo_root = argv[2];
    const fs::path preview_dir = argc >= 4 ? fs::path(argv[3]) : fs::path();
    test_favorites(tmp_dir);
    test_pinyin_and_library(repo_root / "docs" / "JAVA中文游戏");
    test_ui_geometry_and_navigation();
    render_previews(repo_root, preview_dir);
    std::cout << "VITA_FAVORITES_INDEX_SUITE_OK\n";
    return 0;
}
"""


def rgba_to_png(raw_path: Path, png_path: Path, width: int = 1280, height: int = 720) -> None:
    data = raw_path.read_bytes()
    assert len(data) == width * height * 4
    rows = []
    stride = width * 4
    for y in range(height):
        rows.append(b"\x00" + data[y * stride:(y + 1) * stride])
    compressed = zlib.compress(b"".join(rows), 6)

    def chunk(tag: bytes, payload: bytes) -> bytes:
        return struct.pack(">I", len(payload)) + tag + payload + struct.pack(">I", zlib.crc32(tag + payload) & 0xFFFFFFFF)

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", compressed) + chunk(b"IEND", b"")
    png_path.write_bytes(png)
    raw_path.unlink()


def check_no_native_ime_refs() -> None:
    forbidden = ("ime_dialog", "SceIme", "apputil", "SceAppUtil", "ime_text", "vita2d_common_dialog_update")
    assert not (ROOT / "src" / "vita" / "ime_text.h").exists(), "obsolete src/vita/ime_text.h still exists"
    for p in (ROOT / "src").rglob("*"):
        if not p.is_file():
            continue
        text = p.read_text(encoding="utf-8", errors="ignore")
        for token in forbidden:
            assert token not in text, f"forbidden native IME token {token!r} found in {p}"


def run_mode(tmp: Path, label: str, flags: list[str], preview_dir: Path | None) -> None:
    src = tmp / f"harness_{label}.cpp"
    exe = tmp / f"harness_{label}"
    work = tmp / f"work_{label}"
    work.mkdir(parents=True, exist_ok=True)
    src.write_text(HARNESS_CPP, encoding="utf-8")

    cmd = ["g++", "-std=c++17", "-Wall", "-Wextra", "-Wno-misleading-indentation", "-Werror", *flags,
           "-I", str(ROOT / "src"), str(src), "-o", str(exe)]
    comp = subprocess.run(cmd, capture_output=True, text=True)
    if comp.returncode != 0:
        raise RuntimeError(f"[{label}] compile failed:\n{comp.stdout}\n{comp.stderr}")

    args = [str(exe), str(work), str(ROOT)]
    if preview_dir is not None:
        args.append(str(preview_dir))
    env = dict(os.environ)
    env["ASAN_OPTIONS"] = "detect_leaks=1:halt_on_error=1:abort_on_error=1"
    env["UBSAN_OPTIONS"] = "print_stacktrace=1:halt_on_error=1"
    res = subprocess.run(args, capture_output=True, text=True, env=env)
    if res.returncode != 0 or "VITA_FAVORITES_INDEX_SUITE_OK" not in res.stdout or res.stderr.strip():
        raise RuntimeError(f"[{label}] run failed rc={res.returncode}\nstdout={res.stdout}\nstderr={res.stderr}")
    print(f"[{label}] PASS: {res.stdout.strip()}", flush=True)


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--preview-dir", type=Path, default=None)
    args = ap.parse_args()

    check_no_native_ime_refs()
    print("[static] PASS: zero native SceImeDialog/SceAppUtil/ime_text references in src/", flush=True)

    with tempfile.TemporaryDirectory(prefix="pijava-fav-idx-") as td:
        tmp = Path(td)
        run_mode(tmp, "o2", ["-O2"], args.preview_dir)
        run_mode(tmp, "asan_ubsan", ["-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-fno-omit-frame-pointer"], None)

    if args.preview_dir is not None:
        for raw in sorted(args.preview_dir.glob("*.rgba")):
            rgba_to_png(raw, raw.with_suffix(".png"))
            print(f"[preview] wrote {raw.with_suffix('.png')}", flush=True)


if __name__ == "__main__":
    main()
