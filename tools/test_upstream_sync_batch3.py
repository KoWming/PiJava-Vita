#!/usr/bin/env python3
"""Host regression tests for Upstream R53-fit12 Sync Batch 3:
1. GXM hardware screen rotation (0/90/180/270): menu.cfg persistence, rotated viewport fit, inverse touch coordinates.
2. Multi-MIDlet entry picker (host_midlet::choices): ordering, trimming, class filtering, gap stopping.
3. 3-tab pause menu (host_keymap::Editor has_data_tab=false vs true) + Vita Data Editor UI & NumPad.
4. Live VM memory cheat engine (game_data::Session): search, refine, write, range check, epoch invalidation, system-class exclusion.
"""
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

UNIT_HARNESS = r"""
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <unordered_set>
#include <vector>

#include "host_menu.h"
#include "host_menu_settings.h"
#include "logical_screen.h"
#include "host_keymap.h"
#include "host_keymap_ui.h"
#include "host_midlet_choices.h"
#include "vita/original_controls.h"
#include "vita/original_ui.h"
#include "vita/data_editor_ui.h"

static void test_rotation_settings_and_geometry(const std::string& tmpdir) {
    const std::string cfg = tmpdir + "/menu_rot.cfg";
    // Default rotation=0 keeps J2ME_MENU 2
    host_menu::Settings s0;
    assert(s0.rotation == 0);
    assert(host_menu::save_settings(cfg, s0));
    host_menu::Settings r0;
    assert(host_menu::load_settings(cfg, r0));
    assert(r0.rotation == 0);

    // Non-zero rotation persists in J2ME_MENU 3
    for (int rot = 1; rot <= 3; ++rot) {
        host_menu::Settings s;
        s.bezel = 4;
        s.scale = 0;
        s.rotation = rot;
        assert(host_menu::save_settings(cfg, s));
        host_menu::Settings loaded;
        assert(host_menu::load_settings(cfg, loaded));
        assert(loaded.rotation == rot && loaded.bezel == 4 && loaded.scale == 0);
    }

    // Viewport fitting for 240x320 rotated 90° inside 360x480 box -> 320x240 landscape -> 360x270 centered
    const auto vp0 = logical_screen::fit_viewport_rotated(300, 32, 360, 480, 240, 320, 0, 0);
    assert(vp0.x == 300 && vp0.y == 32 && vp0.w == 360 && vp0.h == 480);
    const auto vp90 = logical_screen::fit_viewport_rotated(300, 32, 360, 480, 240, 320, 0, 1);
    assert(vp90.x == 300 && vp90.w == 360 && vp90.h == 270 && vp90.y == 32 + (480 - 270) / 2);
    const auto vp270 = logical_screen::fit_viewport_rotated(300, 32, 360, 480, 240, 320, 0, 3);
    assert(vp270.x == vp90.x && vp270.y == vp90.y && vp270.w == vp90.w && vp270.h == vp90.h);

    // Inverse touch coordinate verification for all 4 rotations (240x320)
    int gx = -1, gy = -1;
    // 0°: top-left -> (0, 0), bottom-right -> (239, 319)
    assert(vita_original_controls::to_game_rotated(vp0.x, vp0.y, 240, 320, 0, 0, gx, gy));
    assert(gx == 0 && gy == 0);
    assert(vita_original_controls::to_game_rotated(vp0.x + vp0.w - 1, vp0.y + vp0.h - 1, 240, 320, 0, 0, gx, gy));
    assert(gx == 239 && gy == 319);

    // 90° CW: screen top-right -> game (0, 0), screen bottom-right -> game (239, 0), screen top-left -> game (0, 319)
    assert(vita_original_controls::to_game_rotated(vp90.x + vp90.w - 1, vp90.y, 240, 320, 0, 1, gx, gy));
    assert(gx == 0 && gy == 0);
    assert(vita_original_controls::to_game_rotated(vp90.x + vp90.w - 1, vp90.y + vp90.h - 1, 240, 320, 0, 1, gx, gy));
    assert(gx == 239 && gy == 0);
    assert(vita_original_controls::to_game_rotated(vp90.x, vp90.y, 240, 320, 0, 1, gx, gy));
    assert(gx == 0 && gy == 319);
    // Out-of-bounds rejected
    assert(!vita_original_controls::to_game_rotated(vp90.x, vp90.y - 1, 240, 320, 0, 1, gx, gy));

    // 180°: screen bottom-right -> game (0, 0), screen top-left -> game (239, 319)
    assert(vita_original_controls::to_game_rotated(vp0.x + vp0.w - 1, vp0.y + vp0.h - 1, 240, 320, 0, 2, gx, gy));
    assert(gx == 0 && gy == 0);
    assert(vita_original_controls::to_game_rotated(vp0.x, vp0.y, 240, 320, 0, 2, gx, gy));
    assert(gx == 239 && gy == 319);

    // 270° CW: screen bottom-left -> game (0, 0), screen top-left -> game (239, 0), screen bottom-right -> game (0, 319)
    assert(vita_original_controls::to_game_rotated(vp270.x, vp270.y + vp270.h - 1, 240, 320, 0, 3, gx, gy));
    assert(gx == 0 && gy == 0);
    assert(vita_original_controls::to_game_rotated(vp270.x, vp270.y, 240, 320, 0, 3, gx, gy));
    assert(gx == 239 && gy == 0);
    assert(vita_original_controls::to_game_rotated(vp270.x + vp270.w - 1, vp270.y + vp270.h - 1, 240, 320, 0, 3, gx, gy));
    assert(gx == 0 && gy == 319);
}

static void test_midlet_choices() {
    std::map<std::string, std::string> props = {
        {"MIDlet-1", "Game One, /a.png, pkg.GameOne"},
        {"midlet-2", " Game Two , , pkg.GameTwo "},
        {"MIDlet-3", "Missing Class, , pkg.Missing"},
        {"MIDlet-5", "After Gap, , pkg.AfterGap"},
    };
    std::unordered_set<std::string> classes = {"pkg/GameOne", "pkg/GameTwo", "pkg/AfterGap"};
    auto list = host_midlet::choices(props, [&](const std::string& c) { return classes.count(c) != 0; });
    assert(list.size() == 2);
    assert(list[0].number == 1 && list[0].label == "Game One" && list[0].class_name == "pkg/GameOne");
    assert(list[1].number == 2 && list[1].label == "Game Two" && list[1].class_name == "pkg/GameTwo");
}

static void test_three_tab_and_data_ui() {
    host_keymap::Store store;
    const std::string id(64, '0');
    host_keymap::Editor e;
    e.begin(store, id, "Test", false, false);
    assert(!e.has_data_tab && e.page == host_keymap::Page::SaveExit);
    // 2-tab mode preserved by default
    host_keymap::act(e, host_keymap::Action::NextPage);
    assert(e.page == host_keymap::Page::Keymap);
    host_keymap::act(e, host_keymap::Action::NextPage);
    assert(e.page == host_keymap::Page::SaveExit);

    // 3-tab mode cycles SaveExit -> Keymap -> Data -> SaveExit
    e.has_data_tab = true;
    host_keymap::act(e, host_keymap::Action::NextPage);
    assert(e.page == host_keymap::Page::Keymap);
    host_keymap::act(e, host_keymap::Action::NextPage);
    assert(e.page == host_keymap::Page::Data);
    host_keymap::act(e, host_keymap::Action::NextPage);
    assert(e.page == host_keymap::Page::SaveExit);
    host_keymap::act(e, host_keymap::Action::PreviousPage);
    assert(e.page == host_keymap::Page::Data);
    host_keymap::act(e, host_keymap::Action::PreviousPage);
    assert(e.page == host_keymap::Page::Keymap);

    // NumPad logic + hit test
    vita_data_ui::State st;
    st.pad.begin(vita_data_ui::PadMode::Search);
    assert(st.pad.open());
    st.pad.press(8);  // "1"
    st.pad.press(13); // "00"
    st.pad.press(7);  // sign -> "-100"
    assert(st.pad.text == "-100");
    st.pad.press(3);  // backspace -> "-10"
    assert(st.pad.text == "-10");
    st.pad.press(7);  // sign -> "10"
    assert(st.pad.text == "10");
    assert(st.pad.press(15) == vita_data_ui::NumPad::KeyAction::Confirm);
    assert(st.pad.press(14) == vita_data_ui::NumPad::KeyAction::Cancel);
    for (int i = 0; i < vita_data_ui::NumPad::key_count; ++i) {
        const int col = i % 4, row = i / 4;
        assert(vita_data_ui::NumPad::hit_key(408 + col * 118 + 50, 250 + row * 82 + 30) == i);
    }
    assert(vita_data_ui::NumPad::hit_key(10, 10) == -1);

    // Render smoke test (guarded buffer to catch any OOB write)
    constexpr uint32_t kGuard = 0xdeadbeefu;
    std::vector<uint32_t> fb(16 + 1280 * 720 + 16, kGuard);
    vita_data_ui::View view;
    view.count = 2;
    view.ready = true;
    view.type = 'I';
    view.rows = {{"#5 Game.gold I", "1000"}, {"static Game.hp I", "1000"}};
    const auto noop_text = [](int, int, const std::string&, uint32_t, int, int) {};
    const auto adv = [](const std::string& s, int px) { return host_menu::text_advance(s, px); };
    const auto plat = vita_original_ui::keymap_platform();
    vita_data_ui::render(fb.data() + 16, 1280, st, view, noop_text, noop_text, adv, plat);
    st.pad.close();
    vita_data_ui::render(fb.data() + 16, 1280, st, view, noop_text, noop_text, adv, plat);
    for (int i = 0; i < 16; ++i) {
        assert(fb[size_t(i)] == kGuard);
        assert(fb[fb.size() - 1 - size_t(i)] == kGuard);
    }
}

int main(int argc, char** argv) {
    assert(argc >= 2);
    test_rotation_settings_and_geometry(argv[1]);
    test_midlet_choices();
    test_three_tab_and_data_ui();
    std::printf("BATCH3_UNIT_PASS\n");
    return 0;
}
"""

VM_DATA_HARNESS = r"""
#define main j2me_desktop_main
#include "j2mevm.cpp"
#undef main
#include "game_data_editor.h"
#include <cassert>
#include <cstdio>

int main() {
    // Parse edge cases
    int64_t parsed = 0;
    assert(game_data::parse_decimal("0", parsed) && parsed == 0);
    assert(game_data::parse_decimal("-9223372036854775808", parsed) && parsed == INT64_MIN);
    assert(game_data::parse_decimal("9223372036854775807", parsed) && parsed == INT64_MAX);
    assert(!game_data::parse_decimal("9223372036854775808", parsed));
    assert(!game_data::parse_decimal("12a", parsed));

    // Set up minimal VM heap with one game class and one system class
    VMS_CL(g_classes).clear();
    VMS_CL(g_class_index).clear();
    VMS_CL(g_jar_files).clear();
    VMS_HEAP(g_heap).assign(1, Obj{});
    VMS_HEAP(g_free).clear();
    resver::bump_epoch();

    // Class 0: game class "Hero"
    VMS_CL(g_jar_files)["Hero.class"] = {0xCA, 0xFE};
    Class hero;
    hero.name = "Hero";
    hero.init_state = 2;
    hero.instance_fields = 2;
    Field f_gold; f_gold.name = "gold"; f_gold.desc = "I"; f_gold.slot = 0; f_gold.is_static = false; f_gold.flags = 0;
    Field f_hp;   f_hp.name = "hp";   f_hp.desc = "S";   f_hp.slot = 1; f_hp.is_static = false; f_hp.flags = 0;
    Field f_score; f_score.name = "score"; f_score.desc = "I"; f_score.slot = 0; f_score.is_static = true; f_score.flags = 0x08;
    hero.fields = {f_gold, f_hp, f_score};
    hero.statics = {Value::of_i(1000)};
    VMS_CL(g_classes).push_back(hero);
    VMS_CL(g_class_index)["Hero"] = 0;

    // Class 1: system class "java/lang/Dummy" (MUST be excluded even if present in jar_files!)
    VMS_CL(g_jar_files)["java/lang/Dummy.class"] = {0xCA, 0xFE};
    Class sys;
    sys.name = "java/lang/Dummy";
    sys.init_state = 2;
    sys.instance_fields = 1;
    Field f_sys; f_sys.name = "secret"; f_sys.desc = "I"; f_sys.slot = 0; f_sys.is_static = true; f_sys.flags = 0x08;
    sys.fields = {f_sys};
    sys.statics = {Value::of_i(1000)};
    VMS_CL(g_classes).push_back(sys);
    VMS_CL(g_class_index)["java/lang/Dummy"] = 1;

    // Heap slot 1: Hero instance (gold=1000, hp=1000)
    Obj inst;
    inst.cls = 0;
    inst.fields = {Value::of_i(1000), Value::of_i(1000)};
    VMS_HEAP(g_heap).push_back(inst);

    // Heap slot 2: int[] array with [50, 1000, 99]
    Obj arr;
    arr.is_array = true;
    arr.array_desc = "[I";
    assert(arr.elems.reset("[I", 3));
    arr.elems.set(0, Value::of_i(50));
    arr.elems.set(1, Value::of_i(1000));
    arr.elems.set(2, Value::of_i(99));
    VMS_HEAP(g_heap).push_back(arr);

    // Must refuse search while NOT frozen!
    VMS_PLAT(g_host_frozen236) = false;
    VMS_PLAT(g_host_paused) = false;
    game_data::Session session;
    assert(!session.begin(1000, false));

    // Freeze VM
    VMS_PLAT(g_host_frozen236) = true;
    VMS_PLAT(g_host_paused) = true;

    // Search type='I' for 1000 -> finds Hero.score (static), Hero.gold (instance), array[1] = 3 matches (NOT java/lang/Dummy, NOT short hp!)
    session.set_type('I');
    assert(session.begin(1000, false));
    session.step_budget_us(50000);
    assert(!session.busy() && session.ready());
    assert(session.count() == 3);

    // Mutate only Hero.gold -> 1250 and refine!
    VMS_HEAP(g_heap)[1].fields[0] = Value::of_i(1250);
    assert(session.begin(1250, true));
    session.step_budget_us(50000);
    assert(!session.busy() && session.ready());
    assert(session.count() == 1);
    int64_t val = 0;
    assert(session.read(0, val) && val == 1250);
    assert(session.label(0).find("Hero.gold") != std::string::npos);

    // Write 99999 to Hero.gold!
    assert(session.write(0, 99999));
    assert(VMS_HEAP(g_heap)[1].fields[0].i == 99999);
    assert(session.read(0, val) && val == 99999);

    // Test short range check on Hero.hp
    session.set_type('S');
    assert(session.begin(1000, false));
    session.step_budget_us(50000);
    assert(session.count() == 1);
    assert(!session.write(0, 99999)); // out of 16-bit signed range!
    assert(VMS_HEAP(g_heap)[1].fields[1].i == 1000);
    assert(session.write(0, 30000));
    assert(VMS_HEAP(g_heap)[1].fields[1].i == 30000);

    // Epoch bump invalidates session cleanly
    resver::bump_epoch();
    assert(!session.valid());
    assert(session.count() == 0);

    std::printf("BATCH3_VM_DATA_PASS\n");
    return 0;
}
"""


def run_cmd(cmd):
    res = subprocess.run(cmd, cwd=ROOT, text=True, capture_output=True)
    if res.returncode != 0:
        sys.stderr.write(res.stdout + "\n" + res.stderr + "\n")
        raise RuntimeError(f"Command failed ({res.returncode}): {' '.join(map(str, cmd))}")
    return res.stdout


def main():
    with tempfile.TemporaryDirectory(prefix="pijava-sync-b3-") as td:
        tmp = Path(td)
        unit_src = tmp / "unit_b3.cpp"
        unit_src.write_text(UNIT_HARNESS, encoding="utf-8")
        for label, extra in (
            ("unit-O2", ["-O2", "-DJ2ME_HOST_VITA=1"]),
            ("unit-ASAN", ["-O1", "-g", "-DJ2ME_HOST_VITA=1", "-fsanitize=address,undefined", "-fno-omit-frame-pointer"]),
        ):
            exe = tmp / f"b3_{label}"
            run_cmd([
                "c++", "-std=gnu++17", "-Wall", "-Wextra", "-Werror", "-Wno-misleading-indentation",
                f"-I{ROOT / 'src'}",
            ] + extra + [str(unit_src), "-o", str(exe)])
            out = run_cmd([str(exe), str(tmp)])
            assert "BATCH3_UNIT_PASS" in out
            print(f"[{label}] {out.strip()}")

        puff_o = tmp / "puff.o"
        run_cmd(["cc", "-O2", "-std=gnu11", "-c", str(ROOT / "src/puff.c"), "-o", str(puff_o)])
        vm_src = tmp / "vm_data_b3.cpp"
        vm_src.write_text(VM_DATA_HARNESS, encoding="utf-8")
        vm_exe = tmp / "vm_data_b3"
        run_cmd([
            "c++", "-std=gnu++17", "-O2", "-DJ2ME_ENABLE_JIT=0", "-DJ2ME_ENABLE_FFMPEG=0",
            f"-I{ROOT / 'src'}", str(vm_src), str(puff_o), "-lpthread", "-o", str(vm_exe),
        ])
        out = run_cmd([str(vm_exe)])
        assert "BATCH3_VM_DATA_PASS" in out
        print(f"[vm-data] {out.strip()}")

    print("ALL BATCH 3 UPSTREAM SYNC TESTS PASSED")


if __name__ == "__main__":
    main()
