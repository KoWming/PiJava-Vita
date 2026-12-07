// HOST checks for the upstream-aligned launcher list (numbers, icons, playtime
// columns, list order, more-settings sheet) and their persisted state.
// Renders with a recording text callback so geometry is asserted exactly.
#include "game_icons.h"
#include "host_menu.h"
#include "host_menu_settings.h"
#include "launcher_library.h"
#include "logical_screen.h"
#include "menu_stats.h"
#include "vita/original_controls.h"
#include "vita/ui_menu_partial.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

int failures = 0;
int checks = 0;

#define CHECK(cond, what)                                                   \
    do {                                                                    \
        ++checks;                                                           \
        if (!(cond)) {                                                      \
            ++failures;                                                     \
            std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, (what));     \
        }                                                                   \
    } while (0)

struct Call {
    std::string text;
    int x = 0;
    int y = 0;
    int px = 0;
    int maxw = 0;
};

std::vector<Call> calls;

int fake_advance(const std::string& text, int size) {
    // 1 byte ~ 1 code unit; keep it deterministic and width-proportional.
    (void)size;
    return int(text.size()) * 12;
}

void record_text(int x, int y, const std::string& text, uint32_t ink, int px, int maxw) {
    calls.push_back(Call{text, x, y, px, maxw});
    // Draw a distinguishable bar so pixel probes can see the ink.
    (void)ink;
    (void)maxw;
    (void)px;
    (void)y;
    (void)x;
}

void text_cb(int x, int y, const std::string& text, uint32_t ink, int px, int maxw) {
    record_text(x, y, text, ink, px, maxw);
}

void center_cb(int x, int y, const std::string& text, uint32_t ink, int px, int maxw) {
    record_text(x, y, text, ink, px, maxw);
}

const Call* find_call(const std::string& text) {
    for (const auto& call : calls) {
        if (call.text == text) return &call;
    }
    return nullptr;
}

bool has_call(const std::string& text) { return find_call(text) != nullptr; }

void reset_calls() { calls.clear(); }

uint32_t pixel(const std::vector<uint32_t>& frame, int x, int y) {
    return frame[size_t(y) * 1280u + size_t(x)];
}

std::string temp_path(const char* name) {
    const char* dir = std::getenv("PJ_TEST_DIR");
    return std::string(dir ? dir : "/tmp") + "/" + name;
}

std::string read_file(const std::string& path) {
    std::FILE* file = std::fopen(path.c_str(), "rb");
    if (!file) return std::string();
    std::string out;
    char buffer[4096];
    size_t got = 0;
    while ((got = std::fread(buffer, 1, sizeof(buffer), file)) > 0) out.append(buffer, got);
    std::fclose(file);
    return out;
}

void write_file(const std::string& path, const std::string& text) {
    std::FILE* file = std::fopen(path.c_str(), "wb");
    if (!file) return;
    std::fwrite(text.data(), 1, text.size(), file);
    std::fclose(file);
}

// --- settings -------------------------------------------------------------

void test_settings() {
    host_menu::Settings settings;
    settings.bezel = 5;
    settings.show_fps = false;
    settings.filter = static_cast<display_filter::Filter>(2);
    settings.order = 2;
    const std::string path = temp_path("settings.cfg");
    std::remove(path.c_str());
    CHECK(host_menu::save_settings(path, settings), "save v3");
    const std::string text = read_file(path);
    CHECK(text.compare(0, 12, "J2ME_MENU 3\n") == 0, "v3 header");
    CHECK(text.find("order=2\n") != std::string::npos, "order recorded");

    host_menu::Settings loaded;
    CHECK(host_menu::load_settings(path, loaded), "load v3");
    CHECK(loaded.bezel == 5 && !loaded.show_fps && int(loaded.filter) == 2 && loaded.order == 2,
          "v3 round trip");

    // v2 records stay readable and default to the catalog order.
    write_file(path, "J2ME_MENU 2\nbezel=3\nshow_fps=1\nfilter=1\n");
    host_menu::Settings v2;
    CHECK(host_menu::load_settings(path, v2), "load v2");
    CHECK(v2.bezel == 3 && v2.show_fps && int(v2.filter) == 1 && v2.order == 0, "v2 compat");

    // An out-of-range order must not discard the validated bezel/FPS.
    write_file(path, "J2ME_MENU 3\nbezel=2\nshow_fps=1\norder=9\n");
    host_menu::Settings bad_order;
    CHECK(host_menu::load_settings(path, bad_order), "invalid order tolerated");
    CHECK(bad_order.bezel == 2 && bad_order.order == 0, "invalid order falls back");

    // Non-numeric order is corruption.
    write_file(path, "J2ME_MENU 3\nbezel=2\nshow_fps=1\norder=abc\n");
    host_menu::Settings corrupt;
    CHECK(!host_menu::load_settings(path, corrupt), "corrupt order rejected");

    // v1 migrates to bezel 0 and keeps FPS (v1 only defines bezels 0..6).
    write_file(path, "J2ME_MENU 1\nbezel=3\nshow_fps=0\n");
    host_menu::Settings legacy;
    CHECK(host_menu::load_settings(path, legacy), "load v1");
    CHECK(legacy.bezel == 0 && !legacy.show_fps && legacy.order == 0, "v1 migration");

    // Order 0 and default scale 0 (等比适应居中) keep writing the legacy v2 shape.
    host_menu::Settings plain;
    plain.order = 0;
    CHECK(plain.scale == 0 && std::strcmp(host_menu::scale_name(plain.scale), "等比适应居中") == 0,
          "default display scale is AspectFit");
    CHECK(host_menu::save_settings(path, plain), "save v2 shape");
    CHECK(read_file(path).compare(0, 12, "J2ME_MENU 2\n") == 0, "no order/scale line when default");

    // Display scale round-trips via v3 when non-default (1 Stretch, 2 IntegerCenter).
    host_menu::Settings sc_set;
    sc_set.bezel = 4;
    sc_set.scale = 1;
    CHECK(host_menu::save_settings(path, sc_set), "save v3 scale=1");
    CHECK(read_file(path).find("scale=1\n") != std::string::npos, "scale=1 recorded");
    host_menu::Settings sc_loaded;
    CHECK(host_menu::load_settings(path, sc_loaded) && sc_loaded.scale == 1, "load v3 scale=1");
    sc_set.scale = 2;
    sc_set.order = 3;
    CHECK(host_menu::save_settings(path, sc_set), "save v3 scale=2+order=3");
    CHECK(host_menu::load_settings(path, sc_loaded) && sc_loaded.scale == 2 && sc_loaded.order == 3,
          "load v3 scale=2+order=3");
    write_file(path, "J2ME_MENU 3\nbezel=4\nshow_fps=1\nscale=9\n");
    CHECK(host_menu::load_settings(path, sc_loaded) && sc_loaded.scale == 0, "out-of-range scale falls back to 0");
    write_file(path, "J2ME_MENU 3\nbezel=4\nshow_fps=1\nscale=abc\n");
    CHECK(!host_menu::load_settings(path, sc_loaded), "non-numeric scale rejected");
    std::remove(path.c_str());

    // Filename resolution hints and fit_viewport / scaled touch geometry.
    int fw = 0, fh = 0;
    CHECK(logical_screen::filename_hint("ux0:data/PiJava/games/郑渊洁童话之309暗室(208x208).jar", fw, fh) &&
          fw == 208 && fh == 208, "filename hint 208x208");
    CHECK(logical_screen::filename_hint("侏罗纪公园-巨兽归来(208x208).jar", fw, fh) && fw == 208 && fh == 208,
          "filename hint 208x208 #2");
    CHECK(logical_screen::filename_hint("游戏（176×208）.JAR", fw, fh) && fw == 176 && fh == 208,
          "filename hint fullwidth 176x208");
    CHECK(logical_screen::filename_hint("游戏[128x160].jar", fw, fh) && fw == 128 && fh == 160,
          "filename hint bracket 128x160");
    CHECK(logical_screen::filename_hint("游戏_320*240.jar", fw, fh) && fw == 320 && fh == 240,
          "filename hint star 320x240");
    CHECK(!logical_screen::filename_hint("6270原装贪吃蛇.jar", fw, fh), "no false hint on plain name");
    CHECK(!logical_screen::filename_hint("3D赛车2x2.jar", fw, fh), "no false hint on tiny 2x2");
    CHECK(!logical_screen::filename_hint("Synthetic.jar", fw, fh), "no false hint on Synthetic.jar");

    const auto vp240 = logical_screen::fit_viewport(300, 32, 360, 480, 240, 320, 0);
    CHECK(vp240.x == 300 && vp240.y == 32 && vp240.w == 360 && vp240.h == 480, "240x320 AspectFit unchanged");
    const auto vp208_fit = logical_screen::fit_viewport(300, 32, 360, 480, 208, 208, 0);
    CHECK(vp208_fit.x == 300 && vp208_fit.y == 92 && vp208_fit.w == 360 && vp208_fit.h == 360,
          "208x208 AspectFit centered 360x360");
    const auto vp208_str = logical_screen::fit_viewport(300, 32, 360, 480, 208, 208, 1);
    CHECK(vp208_str.x == 300 && vp208_str.y == 32 && vp208_str.w == 360 && vp208_str.h == 480,
          "208x208 Stretch full 360x480");
    const auto vp208_int = logical_screen::fit_viewport(300, 32, 360, 480, 208, 208, 2);
    CHECK(vp208_int.x == 376 && vp208_int.y == 168 && vp208_int.w == 208 && vp208_int.h == 208,
          "208x208 IntegerCenter 1x");
    const auto vp176_int = logical_screen::fit_viewport(300, 32, 360, 480, 176, 208, 2);
    CHECK(vp176_int.x == 304 && vp176_int.y == 64 && vp176_int.w == 352 && vp176_int.h == 416,
          "176x208 IntegerCenter 2x");
    int tgx = -1, tgy = -1;
    CHECK(!vita_original_controls::to_game_scaled(480, 60, 208, 208, 0, tgx, tgy),
          "top letterbox bar ignores touch");
    CHECK(!vita_original_controls::to_game_scaled(480, 470, 208, 208, 0, tgx, tgy),
          "bottom letterbox bar ignores touch");
    CHECK(vita_original_controls::to_game_scaled(480, 272, 208, 208, 0, tgx, tgy) &&
          tgx == 104 && tgy == 104, "centered 208x208 center touch maps to (104,104)");
}

// --- play history ---------------------------------------------------------

void test_stats() {
    // Real epochs only: the store drops timestamps outside 2020..2100 so a
    // platform clock that reports uptime can never render as 1970-01-01.
    const int64_t base = 1764401640;  // 2025-11-29T06:14:00Z
    menu_stats::Store store;
    store.add("a.jar", 60000, base);
    store.add("a.jar", 120000, base + 3600);
    store.add("b.jar", 5000, base - 86400);
    CHECK(store.get("a.jar").elapsed_ms == 180000, "accumulates");
    CHECK(store.get("a.jar").last_utc == base + 3600, "last played updates");
    CHECK(menu_stats::recent_label(2580) == "尚未游玩", "uptime stamp rejected");
    CHECK(menu_stats::recent_label(1700000000).size() == 16, "real date formatted");
    CHECK(menu_stats::duration_label(0) == "0m", "0m");
    CHECK(menu_stats::duration_label(30000) == "<1m", "<1m");
    CHECK(menu_stats::duration_label(4 * 60000) == "4m", "4m");
    CHECK(menu_stats::duration_label(79 * 60000) == "1h 19m", "1h 19m");
    CHECK(menu_stats::recent_label(0) == "尚未游玩", "never played");

    const std::string path = temp_path("playtime.cfg");
    std::remove(path.c_str());
    CHECK(store.save(path), "save stats");
    menu_stats::Store reloaded;
    CHECK(reloaded.load(path), "load stats");
    CHECK(reloaded.entries.size() == 2, "entry count");
    CHECK(reloaded.get("a.jar").elapsed_ms == 180000, "elapsed survives");
    CHECK(reloaded.get("b.jar").last_utc == base - 86400, "date survives");
    // A stored uptime value is scrubbed on load but the duration is kept.
    write_file(path, "J2ME_STATS 1\n632e6a6172\t5000\t2580\n");
    menu_stats::Store legacy;
    CHECK(legacy.load(path), "legacy uptime loads");
    CHECK(legacy.get("c.jar").elapsed_ms == 5000, "legacy duration kept");
    CHECK(legacy.get("c.jar").last_utc == 0, "legacy uptime scrubbed");

    write_file(path, "J2ME_STATS 2\n");
    menu_stats::Store wrong;
    CHECK(!wrong.load(path), "wrong header rejected");
    write_file(path, "J2ME_STATS 1\n616a6172\t1000\n");
    menu_stats::Store truncated;
    CHECK(!truncated.load(path), "truncated record rejected");
    write_file(path, "J2ME_STATS 1\n612f62\t1\t2\n");
    menu_stats::Store slash;
    CHECK(!slash.load(path), "path separator rejected");
    // Saturating clock: a negative delta must never subtract.
    menu_stats::Store clamp;
    clamp.add("c.jar", -5, 0);
    CHECK(clamp.get("c.jar").elapsed_ms == 0, "negative rejected");
    std::remove(path.c_str());
}

// --- list order -----------------------------------------------------------

struct Item {
    std::string label;
    std::string path;
};

void test_sort() {
    std::vector<Item> items = {{"丙", "3.jar"}, {"甲", "1.jar"}, {"乙", "2.jar"}};
    const auto info = [](const Item& item) {
        if (item.path == "1.jar") return launcher_library::SortInfo{300, 60};
        if (item.path == "2.jar") return launcher_library::SortInfo{100, 600};
        return launcher_library::SortInfo{0, 0};
    };
    std::vector<Item> by_name = items;
    launcher_library::sort_items(by_name, 3, info);
    CHECK(by_name[0].label == "丙" && by_name[1].label == "乙" && by_name[2].label == "甲",
          "name order uses codepoints (丙 U+4E19 < 乙 U+4E59 < 甲 U+7532)");

    std::vector<Item> recent = items;
    launcher_library::sort_items(recent, 1, info);
    CHECK(recent[0].path == "1.jar" && recent[1].path == "2.jar" && recent[2].path == "3.jar",
          "recent first");

    std::vector<Item> playtime = items;
    launcher_library::sort_items(playtime, 2, info);
    CHECK(playtime[0].path == "2.jar" && playtime[1].path == "1.jar" && playtime[2].path == "3.jar",
          "playtime first");

    std::vector<Item> natural = items;
    launcher_library::sort_items(natural, 0, info);
    CHECK(natural[0].path == "3.jar" && natural[1].path == "1.jar", "order 0 keeps catalog order");
}

// --- icons ----------------------------------------------------------------

bool stub_decode(const std::vector<uint8_t>& bytes, std::vector<uint8_t>& rgba, int& w, int& h) {
    if (bytes.size() < 8 || bytes[0] != 0x89 || bytes[1] != 'P') return false;
    w = h = 4;
    rgba.assign(size_t(w) * h * 4, 0);
    for (size_t i = 0; i < size_t(w) * h; ++i) {
        rgba[i * 4] = 255;      // red, premultiplied
        rgba[i * 4 + 3] = 255;
    }
    return true;
}

void test_icons(const std::string& jar) {
    std::string manifest;
    CHECK(game_names::read_manifest_only(jar, manifest), "manifest read");
    const auto props = game_names::parse_manifest(manifest);
    CHECK(game_icons::icon_declaration(props) == "icon.png", "MIDlet-Icon declaration");

    std::vector<uint8_t> stored;
    CHECK(game_icons::entry_bytes(jar, "icon.png", stored), "stored member");
    CHECK(stored.size() > 8 && stored[0] == 0x89 && stored[1] == 'P', "png signature");

    std::vector<uint8_t> deflated;
    CHECK(game_icons::entry_bytes(jar, "data.bin", deflated), "deflated member");
    CHECK(std::string(deflated.begin(), deflated.end()) == "HELLO-ICON-PAYLOAD",
          "deflate round trip");

    CHECK(!game_icons::entry_bytes(jar, "missing.png", deflated), "missing member rejected");

    std::vector<uint8_t> square;
    std::vector<uint8_t> rgba(size_t(4) * 4 * 4, 128);
    CHECK(game_icons::fit_square(rgba, 4, 4, square), "fit 4x4");
    CHECK(square.size() == size_t(game_icons::side) * game_icons::side * 4, "square size");
    const size_t center = (size_t(20) * game_icons::side + 20) * 4;
    CHECK(square[center + 3] == 128, "4x4 centred with transparent letterbox");
    const size_t corner = 0;
    CHECK(square[corner + 3] == 0, "letterbox transparent");

    game_icons::Store store;
    store.decode = stub_decode;
    game_icons::Ptr icon = store.get(jar, "identity-a");
    CHECK(icon && icon->rgba.size() == size_t(game_icons::side) * game_icons::side * 4, "icon built");
    CHECK(store.get(jar, "identity-a") == icon, "cache hit");
    CHECK(store.hits == 1, "hit counter");
    CHECK(!store.lookup("identity-b"), "lookup never builds");

    // Single-open manifest + icon extractor parity
    std::vector<uint8_t> single_png;
    std::string single_manifest, single_err;
    uint64_t single_size = 0;
    CHECK(game_icons::extract_jar_icon_and_manifest(jar, single_png, &single_manifest, &single_size, single_err),
          "single-open icon+manifest extract");
    CHECK(single_png == stored, "single-open icon bytes match entry_bytes");
    CHECK(single_manifest == manifest && single_size > 22, "single-open manifest and jar size match");

    // Persistent binary disk cache round-trip (positive + negative) and corruption rejection
    store.insert_resolved("identity-neg", game_icons::Ptr(), true);
    CHECK(store.dirty, "store marked dirty before save_cache");
    const std::string cache_path = temp_path("icons.cache");
    std::remove(cache_path.c_str());
    CHECK(store.save_cache(cache_path), "save icons.cache");
    CHECK(!store.dirty, "save_cache clears dirty flag");

    game_icons::Store reloaded;
    CHECK(reloaded.load_cache(cache_path), "load icons.cache");
    CHECK(!reloaded.dirty, "loaded icons.cache starts clean");
    game_icons::Ptr loaded_icon = reloaded.lookup("identity-a");
    CHECK(loaded_icon && loaded_icon->rgba == icon->rgba, "loaded icon rgba exact match");
    CHECK(reloaded.negative.count("identity-neg") == 1 && !reloaded.lookup("identity-neg"),
          "negative entry preserved in icons.cache");

    // Flip 1 payload byte -> CRC32 must reject without clobbering existing store!
    std::string raw_cache = read_file(cache_path);
    CHECK(raw_cache.size() > 32, "cache file non-trivial");
    raw_cache[20] ^= char(0x5a);
    write_file(cache_path, raw_cache);
    CHECK(!reloaded.load_cache(cache_path), "corrupted icons.cache rejected by CRC32");
    CHECK(reloaded.lookup("identity-a") == loaded_icon, "failed load_cache leaves existing store intact");

    // Truncated cache rejected
    write_file(cache_path, raw_cache.substr(0, 14));
    CHECK(!reloaded.load_cache(cache_path), "truncated icons.cache rejected");
    std::remove(cache_path.c_str());
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: %s fixture.jar\n", argv[0]);
        return 2;
    }
    test_settings();
    test_stats();
    test_sort();
    test_icons(argv[1]);

    // --- rendering ---
    const uint32_t canvas = 0xfff3f3f3u;  // host_menu fills its own background
    std::vector<uint32_t> frame(size_t(1280) * 720, canvas);
    host_menu::Settings settings;
    const std::string long_name =
        "这是一个特别特别长的中文游戏名称用来验证省略号截断是否按码点工作";
    std::vector<std::string> labels = {"开心农场", "帝国时代3", "轩辕剑：天之痕", long_name};
    std::vector<uint8_t> saved = {1, 0, 0, 0};
    std::vector<std::string> details = {"开心农场", "帝国时代3", "轩辕剑：天之痕", long_name};
    host_menu::PlatformHints hints;
    host_menu::LibraryState lib;
    lib.favorites_only = false;
    lib.favorite_count = 0;
    lib.total_count = int(labels.size());
    lib.favorites = nullptr;
    lib.show_numbers = true;
    lib.show_icons = true;
    lib.show_playtime = true;
    game_icons::Store store;
    store.decode = stub_decode;
    lib.icons = &store;
    std::vector<std::string> row_paths = {argv[1], argv[1], argv[1], argv[1]};
    std::vector<std::string> row_ids = {"a", "b", "c", "d"};  // "d" has no cached icon
    std::vector<int64_t> play_ms = {79 * 60000, 0, 3600000, 0};
    std::vector<int64_t> play_last = {1764401640, 0, 0, 0};
    lib.paths = &row_paths;
    lib.identities = &row_ids;
    lib.play_ms = &play_ms;
    lib.play_last = &play_last;

    // Cache the same identities the rows will look up (render never builds).
    (void)store.get(argv[1], "a");
    (void)store.get(argv[1], "b");
    (void)store.get(argv[1], "c");
    bool scrolling = false;
    reset_calls();
    host_menu::render_menu(frame.data(), 1280, labels, 0, host_menu::Focus::Games, settings, std::string(),
                           text_cb, center_cb, "原生", saved, fake_advance, details, 0, &scrolling,
                           false, true, hints, &lib);

    const Call* number = find_call("1.");
    CHECK(number != nullptr, "row number drawn");
    if (number) CHECK(number->x + fake_advance("1.", 24) == 108, "number right edge 108");
    const Call* second = find_call("2.");
    CHECK(second != nullptr && second->y == number->y + 50, "numbers follow the row step");
    const Call* title = find_call("开心农场");
    CHECK(title != nullptr && title->x == 164, "title starts at 164");
    const Call* duration = find_call("1h 19m");
    CHECK(duration != nullptr && duration->x + fake_advance("1h 19m", 20) == 836, "duration right aligned");
    const Call* recent = find_call(menu_stats::recent_label(1764401640));
    CHECK(recent != nullptr && recent->x + fake_advance(recent->text, 16) == 836, "date right aligned");
    CHECK(find_call("—") != nullptr, "unplayed row shows a dash, not 0m");
    CHECK(find_call("尚未游玩") != nullptr, "unplayed row shows 尚未游玩");
    // Long titles are cut on a code-point boundary and marked with an ellipsis.
    bool ellipsized = false;
    for (const auto& call : calls) {
        if (call.text.size() >= 3 && call.text.compare(call.text.size() - 3, 3, "\xE2\x80\xA6") == 0) {
            ellipsized = true;
        }
    }
    CHECK(ellipsized, "long title ellipsized");
    // Row 4 has no cached icon: the column stays empty (no invented placeholder).
    CHECK(pixel(frame, 124, 274 + 3 + 8) == canvas, "no icon means no placeholder");
    CHECK(find_call("列表顺序") != nullptr, "fifth option present in the library pane");
    CHECK(find_call("默认顺序") != nullptr, "order value shown");
    CHECK(find_call("1 / 4") == nullptr, "position counter replaced by the more button");
    CHECK(find_call("更多设置") != nullptr, "more-settings button");

    // Highlight starts at x=24 and the marker dot sits at 36 for styled rows.
    int first_ink = -1;
    // Sample the vertical middle of the row: the 12 px corner is inset at y=130.
    for (int x = 0; x < 200; ++x) {
        if (pixel(frame, x, 147) != canvas) { first_ink = x; break; }
    }
    CHECK(first_ink == 24, "selected row highlight starts at 24");

    // Icon lands at 116 with the 4x4 red tile centred at 18..21.
    const uint32_t icon_px = pixel(frame, 116 + 20, 124 + 3 + 20);
    CHECK((icon_px & 0xffu) == 0xffu && ((icon_px >> 16) & 0xffu) == 0x00u, "icon blended at 116");

    // --- legacy path must not gain numbers/icons/playtime ---
    reset_calls();
    frame.assign(size_t(1280) * 720, canvas);
    host_menu::render_menu(frame.data(), 1280, labels, 0, host_menu::Focus::Games, settings, std::string(),
                           text_cb, center_cb, "原生", saved, fake_advance, details, 0, &scrolling,
                           false, true, hints, nullptr);
    CHECK(find_call("1.") == nullptr, "legacy has no numbers");
    CHECK(find_call("1h 19m") == nullptr, "legacy has no playtime");
    CHECK(find_call("列表顺序") == nullptr, "legacy keeps four options");
    const Call* legacy_title = find_call("开心农场");
    CHECK(legacy_title != nullptr && legacy_title->x == 82, "legacy title x unchanged");
    CHECK(find_call("1 / 4") != nullptr, "legacy keeps the position counter");

    // --- more-settings sheet ---
    host_menu::MoreSettingsState more;
    more.open = true;
    more.selected = 1;
    more.items = {"搜索游戏", "重命名", "继承存档", "删除游戏", "删除即时存档", "关于"};
    lib.more = &more;
    reset_calls();
    host_menu::render_menu(frame.data(), 1280, labels, 0, host_menu::Focus::Games, settings, std::string(),
                           text_cb, center_cb, "原生", saved, fake_advance, details, 0, &scrolling,
                           false, true, hints, &lib);
    CHECK(find_call("更多设置") != nullptr, "sheet title");
    CHECK(find_call("重命名") != nullptr, "sheet item");
    CHECK(find_call("删除即时存档") != nullptr, "sheet item 5");
    CHECK(find_call("删除游戏") != nullptr, "sheet hosts game deletion");
    CHECK(find_call("确认") != nullptr && find_call("返回") != nullptr, "sheet footer");
    CHECK(find_call("关于") != nullptr, "sheet offers the about panel");

    // 8-item sheet (with 显示缩放 + 画布尺寸) fits cleanly inside 1280x720.
    more.items = {"搜索游戏", "显示缩放：等比适应居中", "画布尺寸：自动 (208x208)",
                  "重命名", "继承存档", "删除游戏", "删除即时存档", "关于"};
    more.selected = 1;
    reset_calls();
    host_menu::render_menu(frame.data(), 1280, labels, 0, host_menu::Focus::Games, settings, std::string(),
                           text_cb, center_cb, "原生", saved, fake_advance, details, 0, &scrolling,
                           false, true, hints, &lib);
    CHECK(find_call("显示缩放：等比适应居中") != nullptr, "8-item sheet renders display scale");
    CHECK(find_call("画布尺寸：自动 (208x208)") != nullptr, "8-item sheet renders canvas preset");
    CHECK(find_call("关于") != nullptr, "8-item sheet renders about row");

    // --- about panel: attribution, upstream address and the thanks line ---
    host_menu::AboutState about_state;
    about_state.open = true;
    more.open = false;
    lib.more = nullptr;
    lib.about = &about_state;
    reset_calls();
    frame.assign(size_t(1280) * 720, canvas);
    host_menu::render_menu(frame.data(), 1280, labels, 0, host_menu::Focus::Games, settings, std::string(),
                           text_cb, center_cb, "原生", saved, fake_advance, details, 0, &scrolling,
                           false, true, hints, &lib);
    CHECK(find_call("关于") != nullptr, "about title");
    bool intro = false;
    for (const auto& call : calls) {
        if (call.text.rfind("Pi Java 是面向", 0) == 0) intro = true;
    }
    CHECK(intro, "about introduction paragraph wrapped and drawn");
    CHECK(find_call("原作者 B 站 UP：乔治的蛋") != nullptr, "about author line");
    CHECK(find_call("项目地址：https://github.com/incuryou/PiJava") != nullptr, "about address line");
    CHECK(find_call("移植适配到PSVita 使JAR手机游戏能够在PSVita游玩。") != nullptr, "about port line");
    CHECK(find_call("感谢开源！") != nullptr, "about thanks line");
    CHECK(find_call("返回") != nullptr, "about footer");
    // The card is opaque and covers the middle of the frame.
    CHECK(pixel(frame, 640, 360) != canvas, "about card painted");
    CHECK((pixel(frame, 320, 360) & 0xffffffu) == 0xffffffu, "about card body is white");
    lib.about = nullptr;

    // --- P2: self-verifying partial redraw must be 100% pixel-identical to full redraw ---
    {
        std::vector<uint32_t> partial_frame(size_t(1280) * 720, canvas);
        std::vector<uint32_t> gpu_tex(size_t(1280) * 720, canvas);
        std::vector<uint32_t> full_frame(size_t(1280) * 720, canvas);

        std::vector<uint32_t>* draw_target = &partial_frame;
        auto pixel_text = [&](int x, int y, const std::string& text, uint32_t ink, int px, int maxw) {
            // Deterministic glyph-box ink inside [x, x+min(adv,maxw)) x [y, y+px) so
            // partial vs full memcmp catches any 1-pixel clipping or stale-background bug.
            const int w = std::min(maxw, fake_advance(text, px));
            if (w <= 0 || px <= 0) return;
            for (int yy = std::max(0, y); yy < std::min(720, y + px); ++yy) {
                for (int xx = std::max(0, x); xx < std::min(1280, x + w); ++xx) {
                    const uint32_t h = uint32_t((xx - x) * 31 + (yy - y) * 17 + int(text.size()) * 13);
                    if ((h & 3u) == 0u) (*draw_target)[size_t(yy) * 1280 + size_t(xx)] = ink;
                }
            }
        };
        auto pixel_center = [&](int cx, int cy, const std::string& text, uint32_t ink, int px, int maxw) {
            const int w = std::min(maxw, fake_advance(text, px));
            pixel_text(cx - w / 2, cy - px / 2, text, ink, px, maxw);
        };

        std::vector<std::string> p_labels = {
            "贪吃蛇 3D", "超级长名字测试一二三四五六七八九十十一十二超长游戏标题用于验证跑马灯",
            "七侠五义", "三国志", "九天仙境", "仙剑奇侠传", "傲世奇侠", "月夜弯刃", "长安幻想"
        };
        std::vector<std::string> p_details = {
            "Snake III · 版本 1.3 · 253 KB",
            "超长详情字符串测试用于验证底部详情行跑马灯滚动在局部重绘与全量重绘下的逐像素一致性 · 版本 9.9 · 999 KB",
            "七侠五义 · 800 KB", "三国志 · 400 KB", "九天仙境 · 500 KB",
            "仙剑奇侠传 · 600 KB", "傲世奇侠 · 700 KB", "月夜弯刃 · 300 KB", "长安幻想 · 550 KB"
        };
        std::vector<uint8_t> p_saved = {1, 0, 1, 0, 0, 1, 0, 0, 0};
        std::vector<uint8_t> p_favs = {0, 0, 0, 0, 0, 0, 0, 0, 0};
        std::vector<int64_t> p_ms = {4740000, 0, 120000, 0, 0, 0, 0, 60000, 0};
        std::vector<int64_t> p_last = {1764401640, 0, 1764401640, 0, 0, 0, 0, 1764401640, 0};
        std::vector<game_icons::Ptr> p_icons(9);
        const game_icons::Ptr red_icon = store.lookup("a");
        CHECK(red_icon != nullptr, "lookup red_icon for partial test");
        p_icons[0] = red_icon;

        host_menu::LibraryState plib;
        plib.favorites_only = false;
        plib.favorite_count = 0;
        plib.total_count = 9;
        plib.favorites = &p_favs;
        plib.selected_favorite = false;
        plib.show_numbers = true;
        plib.show_icons = true;
        plib.show_playtime = true;
        plib.play_ms = &p_ms;
        plib.play_last = &p_last;
        plib.icon_at = [&](size_t idx) { return idx < p_icons.size() ? p_icons[idx] : game_icons::Ptr(); };

        auto make_snap = [&](int sel, int64_t scroll_ms, bool scrolling_flag,
                             const std::string& spd, const std::string& st) {
            vita_ui_menu::Snapshot sn;
            sn.eligible = true;
            sn.page_first = 0;
            sn.visible_count = 9;
            sn.total_items = 9;
            sn.selected = sel;
            sn.focus = host_menu::Focus::Games;
            sn.bezel = settings.bezel;
            sn.filter = int(settings.filter);
            sn.show_fps = settings.show_fps;
            sn.order = int(settings.order);
            sn.favorites_only = plib.favorites_only;
            sn.favorite_count = plib.favorite_count;
            sn.total_count = plib.total_count;
            sn.initial = plib.initial;
            sn.selected_favorite = plib.selected_favorite;
            sn.speed = spd;
            sn.status = st;
            sn.status_error = false;
            sn.status_neutral = true;
            sn.detail = p_details[size_t(sel)];
            sn.scroll_ms = scroll_ms;
            sn.scrolling = scrolling_flag;
            for (size_t r = 0; r < 9; ++r) {
                sn.labels[r] = p_labels[r];
                sn.saved[r] = p_saved[r];
                sn.favorites[r] = p_favs[r];
                sn.play_ms[r] = p_ms[r];
                sn.play_last[r] = p_last[r];
                sn.icon_ptrs[r] = p_icons[r].get();
            }
            return sn;
        };

        vita_ui_menu::Cache mcache;
        bool p_scroll = false, f_scroll = false;
        // Initial full render at sel=0.
        draw_target = &partial_frame;
        host_menu::render_menu(partial_frame.data(), 1280, p_labels, 0, host_menu::Focus::Games, settings, "",
                               pixel_text, pixel_center, "原生", p_saved, fake_advance, p_details, 0, &p_scroll,
                               false, true, hints, &plib, nullptr);
        gpu_tex = partial_frame;
        mcache.commit(make_snap(0, 0, p_scroll, "原生", ""), 1, false);

        auto verify_partial_step = [&](const char* tag, int sel, int64_t scroll_ms, size_t max_rects) {
            auto sn = make_snap(sel, scroll_ms, p_scroll, "原生", "");
            vita_ui_menu::Plan plan;
            const bool ok = mcache.prepare(sn, 1, plan);
            CHECK(ok, tag);
            CHECK(plan.rect_count >= 1 && plan.rect_count <= max_rects, tag);
            size_t area = 0;
            for (size_t i = 0; i < plan.rect_count; ++i) area += size_t(plan.rects[i].w) * size_t(plan.rects[i].h);
            CHECK(area < size_t(1280) * 720 / 4, tag);
            draw_target = &partial_frame;
            host_menu::render_menu(partial_frame.data(), 1280, p_labels, sel, host_menu::Focus::Games, settings, "",
                                   pixel_text, pixel_center, "原生", p_saved, fake_advance, p_details, scroll_ms,
                                   plan.update_scrolling ? &p_scroll : nullptr, false, true, hints, &plib, &plan.partial);
            for (size_t i = 0; i < plan.rect_count; ++i) {
                const auto& r = plan.rects[i];
                for (int yy = r.y; yy < r.y + r.h; ++yy) {
                    std::memcpy(gpu_tex.data() + size_t(yy) * 1280 + r.x,
                                partial_frame.data() + size_t(yy) * 1280 + r.x, size_t(r.w) * 4);
                }
            }
            sn.scrolling = p_scroll;
            mcache.commit(sn, 1, true);

            draw_target = &full_frame;
            host_menu::render_menu(full_frame.data(), 1280, p_labels, sel, host_menu::Focus::Games, settings, "",
                                   pixel_text, pixel_center, "原生", p_saved, fake_advance, p_details, scroll_ms,
                                   &f_scroll, false, true, hints, &plib, nullptr);
            CHECK(partial_frame == full_frame, tag);
            CHECK(gpu_tex == full_frame, tag);
            CHECK(p_scroll == f_scroll, tag);
        };

        // 1. Adjacent move down onto long-title scrolling row 1 (coalesced 2-row box + detail = 2 rects).
        verify_partial_step("partial move 0->1 (coalesced adjacent rows)", 1, 0, 2);
        // 2. Marquee scroll tick on row 1 + long detail (row 1 + detail = 2 rects).
        verify_partial_step("partial marquee scroll tick t=1800ms", 1, 1800, 2);
        verify_partial_step("partial marquee scroll tick t=2600ms", 1, 2600, 2);
        // 3. Single icon arrives asynchronously on row 3 while row 1 stays selected & scrolling (1 rect!).
        p_icons[3] = red_icon;
        verify_partial_step("partial async icon load on row 3", 1, 2600, 1);
        // 4. Non-adjacent jump 1->8 (row 1, row 8, detail = 3 rects).
        verify_partial_step("partial non-adjacent jump 1->8", 8, 0, 3);
        // 5. Row 4 playtime + saved update + detail resolve while on row 8.
        p_ms[4] = 90000; p_last[4] = 1764401640; p_saved[4] = 1;
        verify_partial_step("partial row metadata update", 8, 0, 1);

        // 6. Conservative fallback guards: ANY static field mismatch must return prepare()==false.
        vita_ui_menu::Plan fb_plan;
        auto bad = make_snap(8, 0, p_scroll, "原生", "");
        CHECK(!mcache.prepare(bad, 1, fb_plan), "unknown dirty with zero delta falls back to full");
        CHECK(!mcache.prepare(make_snap(8, 0, p_scroll, "原生", ""), 2, fb_plan), "generation mismatch falls back");
        CHECK(!mcache.prepare(make_snap(8, 0, p_scroll, "60帧", ""), 1, fb_plan), "per-game speed change falls back");
        CHECK(!mcache.prepare(make_snap(8, 0, p_scroll, "原生", "已保存"), 1, fb_plan), "status change falls back");
        auto fav_flip = make_snap(8, 0, p_scroll, "原生", ""); fav_flip.selected_favorite = true;
        CHECK(!mcache.prepare(fav_flip, 1, fb_plan), "selected_favorite flip falls back");
        auto focus_chg = make_snap(8, 0, p_scroll, "原生", ""); focus_chg.focus = host_menu::Focus::Bezel;
        CHECK(!mcache.prepare(focus_chg, 1, fb_plan), "focus switch falls back");
        auto inelig = make_snap(8, 0, p_scroll, "原生", ""); inelig.eligible = false;
        CHECK(!mcache.prepare(inelig, 1, fb_plan), "overlay/non-library falls back");

        // 7. Full 9-row L/R page turn (20 items: page 0 -> page 9 uses 2 coalesced rects & exact pixels;
        //    page 9 -> page 18 with visible_count=2 falls back so rows 2..8 are cleared cleanly).
        {
            std::vector<std::string> labels20(20), details20(20);
            std::vector<uint8_t> saved20(20, 0), favs20(20, 0);
            std::vector<int64_t> ms20(20, 0), last20(20, 0);
            std::vector<game_icons::Ptr> icons20(20);
            for (size_t i = 0; i < 20; ++i) {
                labels20[i] = p_labels[i % 9] + " #" + std::to_string(i + 1);
                details20[i] = p_details[i % 9];
                saved20[i] = uint8_t((i % 3) == 0);
                if (i == 0 || i == 11) icons20[i] = red_icon;
            }
            host_menu::LibraryState plib20 = plib;
            plib20.total_count = 20;
            plib20.favorites = &favs20;
            plib20.play_ms = &ms20;
            plib20.play_last = &last20;
            plib20.icon_at = [&](size_t idx) { return idx < icons20.size() ? icons20[idx] : game_icons::Ptr(); };

            auto make_snap20 = [&](int sel, bool sc) {
                vita_ui_menu::Snapshot sn;
                sn.eligible = true;
                sn.page_first = size_t((sel / 9) * 9);
                sn.visible_count = std::min<size_t>(9, 20 - sn.page_first);
                sn.total_items = 20;
                sn.selected = sel;
                sn.focus = host_menu::Focus::Games;
                sn.bezel = settings.bezel;
                sn.filter = int(settings.filter);
                sn.show_fps = settings.show_fps;
                sn.order = int(settings.order);
                sn.total_count = 20;
                sn.speed = "原生";
                sn.status_neutral = true;
                sn.detail = details20[size_t(sel)];
                sn.scrolling = sc;
                for (size_t r = 0; r < sn.visible_count; ++r) {
                    const size_t idx = sn.page_first + r;
                    sn.labels[r] = labels20[idx];
                    sn.saved[r] = saved20[idx];
                    sn.favorites[r] = favs20[idx];
                    sn.play_ms[r] = ms20[idx];
                    sn.play_last[r] = last20[idx];
                    sn.icon_ptrs[r] = icons20[idx].get();
                }
                return sn;
            };

            vita_ui_menu::Cache pcache;
            bool ps20 = false, fs20 = false;
            draw_target = &partial_frame;
            host_menu::render_menu(partial_frame.data(), 1280, labels20, 2, host_menu::Focus::Games, settings, "",
                                   pixel_text, pixel_center, "原生", saved20, fake_advance, details20, 0, &ps20,
                                   false, true, hints, &plib20, nullptr);
            gpu_tex = partial_frame;
            pcache.commit(make_snap20(2, ps20), 1, false);

            auto sn_p2 = make_snap20(11, ps20);
            vita_ui_menu::Plan p2_plan;
            CHECK(pcache.prepare(sn_p2, 1, p2_plan), "full 9-row L/R page turn uses partial redraw");
            CHECK(p2_plan.rect_count == 2, "full 9-row page turn coalesces into 1 list rect + 1 detail rect");
            draw_target = &partial_frame;
            host_menu::render_menu(partial_frame.data(), 1280, labels20, 11, host_menu::Focus::Games, settings, "",
                                   pixel_text, pixel_center, "原生", saved20, fake_advance, details20, 0,
                                   p2_plan.update_scrolling ? &ps20 : nullptr, false, true, hints, &plib20, &p2_plan.partial);
            for (size_t i = 0; i < p2_plan.rect_count; ++i) {
                const auto& r = p2_plan.rects[i];
                for (int yy = r.y; yy < r.y + r.h; ++yy) {
                    std::memcpy(gpu_tex.data() + size_t(yy) * 1280 + r.x,
                                partial_frame.data() + size_t(yy) * 1280 + r.x, size_t(r.w) * 4);
                }
            }
            sn_p2.scrolling = ps20;
            pcache.commit(sn_p2, 1, true);

            draw_target = &full_frame;
            host_menu::render_menu(full_frame.data(), 1280, labels20, 11, host_menu::Focus::Games, settings, "",
                                   pixel_text, pixel_center, "原生", saved20, fake_advance, details20, 0,
                                   &fs20, false, true, hints, &plib20, nullptr);
            CHECK(partial_frame == full_frame, "full 9-row page turn partial buffer pixel-identical");
            CHECK(gpu_tex == full_frame, "full 9-row page turn GPU uploaded rects pixel-identical");
            CHECK(ps20 == fs20, "full 9-row page turn scrolling flag identical");

            vita_ui_menu::Plan p3_plan;
            CHECK(!pcache.prepare(make_snap20(18, ps20), 1, p3_plan),
                  "partial tail page (visible_count=2 < 9) falls back to full redraw");
        }
    }

    std::printf("VITA_LIBRARY_UI checks=%d failures=%d\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
