#!/usr/bin/env python3
"""Regression tests for PS Vita RMS free-space queries and sub-tick tap latching.

Covers the two root causes behind unresponsive Confirm (-5) / 5 (53) keys on PS Vita:
1. RecordStore.getSizeAvailable() returning 0 on PS Vita due to VitaSDK newlib
   statvfs() bug + missing sceAppMgrGetDevInfo() fallback.
2. Sub-tick (<60 ms) capacitive/button taps cancelling keyDown before a 15 FPS
   polling Canvas/FullCanvas/GameCanvas(false) worker thread wakes from sleep.
"""
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def extract_function(source: str, signature: str) -> str:
    start = source.index(signature)
    opening = source.index("{", start)
    depth, state, index = 0, "code", opening
    while index < len(source):
        ch = source[index]
        nxt = source[index:index + 2]
        if state == "line":
            if ch == "\n":
                state = "code"
        elif state == "block":
            if nxt == "*/":
                state = "code"
                index += 1
        elif state in ('"', "'"):
            if ch == "\\":
                index += 1
            elif ch == state:
                state = "code"
        elif nxt == "//":
            state = "line"
            index += 1
        elif nxt == "/*":
            state = "block"
            index += 1
        elif ch in ('"', "'"):
            state = ch
        elif ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                return source[start:index + 1]
        index += 1
    raise ValueError("Unclosed function: " + signature)


HARNESS = r'''
#include <cassert>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
#include "rms_catalog.h"
#include "host_keymap.h"
#include "vita/frontend.h"
#include "vita/original_controls.h"

#define VMS_EXEC(name) name
#define VMS_PLAT(name) name
#define VMS_RS(name) name
#define VMS_CL(name) name

enum class MidletState { Empty, Active, Paused, Destroyed };
struct SceCtrlData {
    uint32_t buttons=0;
    uint8_t lx=128,ly=128,rx=128,ry=128;
};
struct SceTouchReport {uint8_t id=0;int x=0,y=0;};
struct SceTouchData {unsigned reportNum=0;SceTouchReport report[6]{};};
struct SceTouchPanelInfo {int minAaX=0,maxAaX=1919,minAaY=0,maxAaY=1087;};
constexpr uint32_t SCE_CTRL_CROSS=1u<<0,SCE_CTRL_CIRCLE=1u<<1,SCE_CTRL_SQUARE=1u<<2;
constexpr uint32_t SCE_CTRL_LTRIGGER=1u<<3,SCE_CTRL_RTRIGGER=1u<<4,SCE_CTRL_SELECT=1u<<5;
constexpr uint32_t SCE_CTRL_UP=1u<<6,SCE_CTRL_DOWN=1u<<7,SCE_CTRL_LEFT=1u<<8;
constexpr uint32_t SCE_CTRL_RIGHT=1u<<9,SCE_CTRL_TRIANGLE=1u<<10,SCE_CTRL_START=1u<<11;

struct MenuSettings {
    int bezel=4; // 手柄米白 (user screenshot skin)
    int scale=0;
    int rotation=0;
};
MenuSettings g_menu_settings;
MidletState g_midlet_state=MidletState::Active;
bool g_thread_live=true, g_host_paused=false;
int g_current=1, g_shown=1, g_screen_w=240, g_screen_h=320;
int g_key_states=0, g_game_frames=0;
int64_t mock_clock_us=0;
int64_t paint_clock_us() { return mock_clock_us; }

struct State {
    host_keymap::Config mapping;
    vita_frontend::Keys keys;
    SceTouchPanelInfo panel, rear_panel;
    bool rear_touch_enabled=false;
    uint64_t rear_grip_ids[2]{};
    int touch_id=-1, pointer_target=0, px=0, py=0, menu_touch=-1;
    int active_view_w=240, active_view_h=320;
} s;

struct Value { int i=0; };
bool is_game_canvas=false;
Value canvas_held{0}, canvas_latched{0}, canvas_suppress{0};
Value* game_canvas_state(int canvas, const char* name, const char* = "I") {
    if (canvas <= 0 || !is_game_canvas) return nullptr;
    const std::string field(name);
    if (field == "keyHeld") return &canvas_held;
    if (field == "keyLatched") return &canvas_latched;
    if (field == "suppressKeyEvents") return &canvas_suppress;
    return nullptr;
}

bool standard_game_keys() { return false; }
int pause_calls=0;
void pause_game(const std::string&) { ++pause_calls; }
void pointer_event(const char*, int, int, int) {}

@GAME_KEY_ACTION@

// Simulates the exact input state of 宠物王国4-白金 / 宠物王国5-彩虹:
// keyPressed sets key_down=true, key_code=code; keyReleased unconditionally sets key_down=false!
struct PollingGame {
    bool key_down=false;
    int key_code=0;
    std::vector<std::pair<int,bool>> edges;
    void on_edge(int code, bool release) {
        edges.emplace_back(code, release);
        if (!release) {
            key_down = true;
            key_code = code;
        } else {
            key_down = false;
        }
    }
    int poll_tick() {
        ++g_game_frames;
        if (!key_down) return 0;
        const int observed = key_code;
        key_down = false;
        key_code = 0;
        return observed;
    }
} guest;

void dispatch_key(int code, bool release) {
    if (is_game_canvas) {
        const int action = game_key_action(code);
        if (action) {
            const int bit = 1 << action;
            if (release) canvas_held.i &= ~bit;
            else {
                canvas_held.i |= bit;
                canvas_latched.i |= bit;
            }
            if (canvas_suppress.i) return;
        }
    }
    guest.on_edge(code, release);
}

@MAPPED_BUTTONS@
@REAR_BUTTONS@
@DELIVER_CODES@
@RELEASE_INPUT@
@GAME_INPUT@

static SceTouchData front_touch_960x544(int x960, int y544, uint8_t id=1) {
    SceTouchData td{};
    td.reportNum = 1;
    td.report[0].id = id;
    td.report[0].x = x960 * 2;
    td.report[0].y = y544 * 2;
    return td;
}

static void test_vita_rms_free_bytes() {
    using j2me_rms::vita_mount_device;
    using j2me_rms::vita_query_free_bytes;
    using j2me_rms::growth_available;

    assert(vita_mount_device("ux0:data/PiJava/rms/suites/0123") == "ux0:");
    assert(vita_mount_device("ux0:/data/PiJava/rms") == "ux0:");
    assert(vita_mount_device("uma0:data/PiJava/rms") == "uma0:");
    assert(vita_mount_device("imc0:PiJava") == "imc0:");
    assert(vita_mount_device("/tmp/j2me-rms") == "ux0:");
    assert(vita_mount_device("") == "ux0:");

    // 1. sceIoDevctl succeeds -> uses exact free_size and cluster_size, > 15360 threshold.
    uint64_t bytes = 0, block = 0;
    int appmgr_calls = 0;
    bool ok = vita_query_free_bytes(
        "ux0:data/PiJava/rms/suites/abcd", bytes, block,
        [](const char* dev, int64_t& free_out, uint64_t& cluster_out) {
            assert(std::string(dev) == "ux0:");
            free_out = 512LL * 1024 * 1024;
            cluster_out = 32768;
            return true;
        },
        [&](const char*, uint64_t&, uint64_t&) {
            ++appmgr_calls;
            return true;
        });
    assert(ok && appmgr_calls == 0 && bytes == 512ULL * 1024 * 1024 && block == 32768);
    assert(growth_available(bytes, block, 28) > 15360);

    // 2. sceIoDevctl reports cluster_size == 0 -> safe block=1 (never divides by 0).
    ok = vita_query_free_bytes(
        "ux0:data/PiJava/rms", bytes, block,
        [](const char*, int64_t& free_out, uint64_t& cluster_out) {
            free_out = 65536;
            cluster_out = 0;
            return true;
        },
        [](const char*, uint64_t&, uint64_t&) { return false; });
    assert(ok && bytes == 65536 && block == 1 && growth_available(bytes, block, 28) == 65508);

    // 3. sceIoDevctl fails in usermode -> sceAppMgrGetDevInfo fallback succeeds!
    ok = vita_query_free_bytes(
        "ux0:data/PiJava/rms/suites/ef01", bytes, block,
        [](const char*, int64_t&, uint64_t&) { return false; },
        [&](const char* dev, uint64_t& max_out, uint64_t& free_out) {
            ++appmgr_calls;
            assert(std::string(dev) == "ux0:");
            max_out = 64ULL * 1024 * 1024 * 1024;
            free_out = 12ULL * 1024 * 1024 * 1024;
            return true;
        });
    assert(ok && appmgr_calls == 1 && bytes == 12ULL * 1024 * 1024 * 1024 && block == 1);
    assert(growth_available(bytes, block, 28) == INT32_MAX - 28);
    assert(growth_available(bytes, block, 28) > 15360);

    // 4. Both fail -> conservatively returns false (0 available).
    ok = vita_query_free_bytes(
        "uma0:data/PiJava/rms", bytes, block,
        [](const char* dev, int64_t&, uint64_t&) {
            assert(std::string(dev) == "uma0:");
            return false;
        },
        [](const char* dev, uint64_t&, uint64_t&) {
            assert(std::string(dev) == "uma0:");
            return false;
        });
    assert(!ok);
}

static void reset_host() {
    s.keys.forget();
    s.touch_id = -1;
    s.pointer_target = 0;
    guest = {};
    is_game_canvas = false;
    canvas_held = {0};
    canvas_latched = {0};
    canvas_suppress = {0};
    g_thread_live = true;
    g_host_paused = false;
    g_midlet_state = MidletState::Active;
    g_game_frames = 100;
    g_key_states = 0;
    mock_clock_us = 1000000;
}

static void test_subtick_skin_and_button_taps() {
    const SceCtrlData no_pad{};
    const SceTouchData no_touch{};

    // Test BOTH physical buttons (Cross -> -5, Triangle -> 53) AND 手柄米白 touch buttons
    // ("确认" at (812,287) -> -5, "5" at (813,171) -> 53, "0" at (768,391) -> 48, "左软" at (759,229) -> -6).
    struct TapCase {
        uint32_t button;
        int tx, ty;
        int expected_code;
    };
    const std::vector<TapCase> cases = {
        {SCE_CTRL_CROSS, 0, 0, -5},
        {SCE_CTRL_TRIANGLE, 0, 0, 53},
        {0, 812, 287, -5},
        {0, 813, 171, 53},
        {0, 768, 391, 48},
        {0, 759, 229, -6},
    };

    for (const auto& tc : cases) {
        reset_host();
        SceCtrlData pad{};
        pad.buttons = tc.button;
        SceTouchData touch = tc.button ? no_touch : front_touch_960x544(tc.tx, tc.ty);

        // Host frame 0 (t = 0 ms): 1-frame tap while 15 FPS worker thread just started sleeping 60 ms.
        game_input(pad, touch, no_touch);
        assert(guest.key_down && guest.key_code == tc.expected_code);
        // Simulate mid-frame tail paint before Thread.sleep(60).
        ++g_game_frames;

        // Host frames 1..4 (t = 16, 33, 50, 67 ms): user ALREADY lifted finger/button!
        for (int step = 1; step <= 4; ++step) {
            mock_clock_us += 16667;
            game_input(no_pad, no_touch, no_touch);
            assert(guest.key_down && guest.key_code == tc.expected_code);
        }

        // At t = 67 ms, 15 FPS worker wakes from Thread.sleep(60) and MUST observe the tap!
        assert(guest.poll_tick() == tc.expected_code);

        // Next host frame (t = 83 ms): 2nd guest frame turn seen -> keyReleased delivered cleanly!
        mock_clock_us += 16667;
        game_input(no_pad, no_touch, no_touch);
        assert(!guest.key_down);
        assert(guest.edges.size() == 2);
        assert(guest.edges[0] == std::make_pair(tc.expected_code, false));
        assert(guest.edges[1] == std::make_pair(tc.expected_code, true));
    }

    // Sequential taps (4 -> 确认 within 32 ms) MUST release 4 before pressing 确认 so
    // keyReleased(52) never clears key_down=false after keyPressed(-5)!
    reset_host();
    game_input(no_pad, front_touch_960x544(145, 360), no_touch); // '4' on 手柄米白 -> 52
    assert(guest.key_down && guest.key_code == 52);
    mock_clock_us += 16000;
    game_input(no_pad, no_touch, no_touch); // lifted '4', still latched
    assert(guest.key_down && guest.key_code == 52);
    mock_clock_us += 16000;
    game_input(no_pad, front_touch_960x544(812, 287), no_touch); // tap '确认' -> -5
    assert(guest.key_down && guest.key_code == -5);
    assert(guest.edges.size() == 3);
    assert(guest.edges[0] == std::make_pair(52, false));
    assert(guest.edges[1] == std::make_pair(52, true));
    assert(guest.edges[2] == std::make_pair(-5, false));

    // release_input() (opening pause menu / exiting game) MUST flush latched releases immediately.
    release_input();
    assert(!guest.key_down && guest.edges.size() == 4 && guest.edges.back() == std::make_pair(-5, true));

    // GameCanvas(false) (used by 33+ Chinese RPGs): latches keyReleased for worker loop,
    // while GameCanvas.keyHeld clears on the exact physical release frame!
    reset_host();
    is_game_canvas = true;
    canvas_suppress.i = 0;
    SceCtrlData cross{};
    cross.buttons = SCE_CTRL_CROSS;
    game_input(cross, no_touch, no_touch);
    const int fire_bit = 1 << game_key_action(-5);
    assert(guest.key_down && guest.key_code == -5);
    assert(g_key_states == fire_bit && canvas_held.i == fire_bit && canvas_latched.i == fire_bit);
    mock_clock_us += 16000;
    game_input(no_pad, no_touch, no_touch);
    assert(guest.key_down && guest.key_code == -5); // keyReleased still latched for worker
    assert(g_key_states == 0 && canvas_held.i == 0 && canvas_latched.i == fire_bit); // getKeyStates keyHeld cleared immediately!
}

int main() {
    test_vita_rms_free_bytes();
    test_subtick_skin_and_button_taps();
    return 0;
}
'''


def check_static_vita_guards():
    rms = (ROOT / "src/rms_catalog.h").read_text(encoding="utf-8")
    fb = extract_function(rms, "inline bool free_bytes(")
    assert "#elif defined(__vita__)" in fb, "Missing __vita__ branch in free_bytes()"
    vita_branch = fb.split("#elif defined(__vita__)", 1)[1].split("#else", 1)[0]
    code_only = re.sub(r"//[^\n]*", "", vita_branch)
    assert "sceIoDevctl(" in code_only and "0x3001" in code_only
    assert "sceAppMgrGetDevInfo(" in code_only
    assert "statvfs(" not in code_only, "Vita branch must not call broken VitaSDK statvfs()"


def build_source() -> str:
    vm = (ROOT / "src/j2mevm.cpp").read_text(encoding="utf-8")
    host = (ROOT / "src/vita/vita_host.inc").read_text(encoding="utf-8")
    snippets = {
        "GAME_KEY_ACTION": extract_function(vm, "static int game_key_action(int code) {"),
        "MAPPED_BUTTONS": extract_function(host, "static uint32_t mapped_buttons(const SceCtrlData& pad) {"),
        "REAR_BUTTONS": extract_function(host, "static uint32_t rear_buttons(const SceTouchData& rear) {"),
        "DELIVER_CODES": extract_function(host, "static void deliver_codes(std::vector<int> codes) {"),
        "RELEASE_INPUT": extract_function(host, "static void release_input() {"),
        "GAME_INPUT": extract_function(host, "static void game_input(const SceCtrlData& pad,const SceTouchData& touch,const SceTouchData& rear) {"),
    }
    src = HARNESS
    for k, v in snippets.items():
        src = src.replace("@" + k + "@", v)
    assert not re.search(r"@[A-Z_]+@", src), "Unexpanded placeholder in harness"
    return src


def main():
    check_static_vita_guards()
    src = build_source()
    cxx = shlex.split(os.environ.get("CXX", "c++"))
    with tempfile.TemporaryDirectory(prefix="pijava-vita-rms-tap-") as tmp:
        tmp_dir = Path(tmp)
        cpp = tmp_dir / "test.cpp"
        exe = tmp_dir / "test"
        cpp.write_text(src, encoding="utf-8")
        subprocess.run(
            cxx + ["-std=c++17", "-Wall", "-Wextra", "-Wno-misleading-indentation", "-Werror", "-O2",
                   "-DJ2ME_HOST_VITA=1", "-I" + str(ROOT / "src"), str(cpp), "-o", str(exe)],
            check=True, timeout=45,
        )
        subprocess.run([str(exe)], check=True, timeout=15)

        # Negative controls: verify assertions fail if either fix is disabled.
        negatives = [
            ("appmgr-fallback", "if (appmgr_query(dev.c_str(), max_size, free_size))",
             "if (false && appmgr_query(dev.c_str(), max_size, free_size))",
             (ROOT / "src/rms_catalog.h")),
            ("tap-latch-disabled", "const bool latch_taps=",
             "const bool latch_taps=false && ",
             None),
        ]
        for idx, (name, old, new, header_path) in enumerate(negatives):
            mut_dir = tmp_dir / f"mut_{idx}"
            mut_dir.mkdir()
            inc_args = ["-I" + str(ROOT / "src")]
            mut_src = src
            if header_path is not None:
                text = header_path.read_text(encoding="utf-8")
                assert old in text, f"Missing negative-control target {name}"
                (mut_dir / header_path.name).write_text(text.replace(old, new, 1), encoding="utf-8")
                inc_args.insert(0, "-I" + str(mut_dir))
            else:
                assert old in mut_src, f"Missing negative-control target {name}"
                mut_src = mut_src.replace(old, new, 1)
            mut_cpp = mut_dir / "test.cpp"
            mut_exe = mut_dir / "test"
            mut_cpp.write_text(mut_src, encoding="utf-8")
            subprocess.run(
                cxx + ["-std=c++17", "-O2", "-DJ2ME_HOST_VITA=1"] + inc_args + [str(mut_cpp), "-o", str(mut_exe)],
                check=True, timeout=45,
            )
            res = subprocess.run([str(mut_exe)], capture_output=True, text=True, timeout=15)
            assert res.returncode != 0 and "Assertion" in res.stderr, (
                f"Negative control {name} was not caught: rc={res.returncode} stderr={res.stderr}"
            )

    print("Vita RMS & tap-latch PASS: sceIoDevctl + sceAppMgrGetDevInfo free-space fallback, "
          "手柄米白 touch & physical sub-tick tap hold across 15 FPS sleeps, sequential tap flush, "
          "immediate pause release, GameCanvas keyHeld isolation; 2 negative controls rejected")


if __name__ == "__main__":
    main()
