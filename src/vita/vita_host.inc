// Vita host: main loop, game list, presentation and lifecycle.
//
// This is the Vita counterpart of switch_host.inc. It reuses the shared scheduler
// (sched_game_work / sched_present_turn) and only supplies the three hooks that
// scheduler_core.inc asks a platform for: frame acquisition, host sleep and
// presentation. The menu is drawn into the same 240x320 surface the games use, so
// the first version needs exactly one texture and no host font service.
#include <psp2/ctrl.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/power.h>
#include <vita2d.h>
#include <cerrno>
#include <cstring>
#include <string>
#include <vector>
#include "../host_menu.h"   // Settings lives in PlatformStorage
#include "../host_paths.h"
#include "../n1_paths.h"

// Vita newlib allocates the C heap from one memblock; the SDK default is 128 MiB
// (see newlib/libc/sys/vita/sbrk.c). The Java heap, decoded images, audio
// resources and RMS buffers all live there, so reserve a larger block. If the
// device cannot satisfy it, the BOOT line reports the failure and this number is
// the first thing to lower.
extern "C" {
// `used` keeps both symbols through --gc-sections: newlib and the Vita loader
// read them by name, so nothing in this translation unit references them.
__attribute__((used)) unsigned int _newlib_heap_size_user = 192u * 1024u * 1024u;
__attribute__((used)) unsigned int sceUserMainThreadStackSize = 2u * 1024u * 1024u;
}

namespace vitahost {

// Console breadcrumbs for Vita3K / the debugger. The file log is asynchronous in
// flavour even when synchronous on disk, and the very first startup steps are
// exactly where a crash leaves no usable log, so mirror them here.
#define VITA_TRACE(...) sceClibPrintf(__VA_ARGS__)

struct Entry { std::string label, path; };

static bool ensure_dir(const std::string& path) {
    if (mkdir(path.c_str(), 0777) == 0) return true;
    return errno == EEXIST;
}

// The VPK mount app0: is read-only; everything writable lives under ux0:data.
static void prepare_directories() {
    ensure_dir(j2me_paths::root);
    ensure_dir(j2me_paths::join("games"));
    ensure_dir(j2me_paths::join("rms"));
    ensure_dir(j2me_paths::join("state"));
    ensure_dir(j2me_paths::join("logs"));
}

static void fill_rect(uint8_t* fb, int w, int h, int x0, int y0, int rw, int rh,
                      uint8_t r, uint8_t g, uint8_t b) {
    for (int y = y0; y < y0 + rh; ++y) {
        if (unsigned(y) >= unsigned(h)) break;
        if (y < 0) continue;
        for (int x = x0; x < x0 + rw; ++x) {
            if (unsigned(x) >= unsigned(w)) continue;
            uint8_t* p = fb + (size_t(y) * size_t(w) + size_t(x)) * 3;
            p[0] = r; p[1] = g; p[2] = b;
        }
    }
}

// UTF-8 / CJK supported text rendering using PiJava's builtin cjk16.bin & latin16 fonts.
static void draw_text(uint8_t* fb, int w, int h, int x, int y, const std::string& s,
                      uint8_t r, uint8_t g, uint8_t b) {
    size_t offset = 0;
    int cx = x;
    const int font_size = 16;
    while (offset < s.size()) {
        int cp = utf8_next(s, offset);
        if (cp < 0) break;
        int advance = cp < 128 ? 8 : 16;
        if (cx + advance > w) break;
        const uint8_t* cjk = cp >= 128 ? find_cjk(cp) : nullptr;
        for (int row = 0; row < font_size; ++row) {
            unsigned bits = 0;
            if (cp >= 32 && cp < 127) {
                bits = unsigned(latin16[cp - 32][row]);
            } else if (cjk) {
                bits = (unsigned(cjk[row * 2]) << 8) | cjk[row * 2 + 1];
            } else if (cp >= 128) {
                // missing CJK placeholder
                bits = (row == 0 || row == 15) ? 0xffff : 0x8001;
            }
            if (!bits) continue;
            for (int col = 0; col < advance; ++col) {
                int sx = col * (cp < 128 ? 8 : 16) / advance;
                if (bits & (0x8000u >> sx)) {
                    int xx = cx + col, yy = y + row;
                    if (unsigned(xx) < unsigned(w) && unsigned(yy) < unsigned(h)) {
                        uint8_t* p = fb + (size_t(yy) * size_t(w) + size_t(xx)) * 3;
                        p[0] = r; p[1] = g; p[2] = b;
                    }
                }
            }
        }
        cx += advance;
    }
}

// Vita buttons to J2ME key codes. The negative values are the Series60 set the
// VM already maps: -1..-4 directions, -5 select, -6/-7/-8 soft keys. Soft keys
// reach Canvas.keyPressed directly (they are not GameActions), which is what
// prompts like "yes / no" wait for.
// Vita buttons to J2ME key codes.
// Direction: D-Pad and Left Analog Stick (-1..-4)
// Action: CROSS is Fire/Select (-5), also 5 ('5' = 53)
// Soft keys: SQUARE is SoftL (-6), CIRCLE is SoftR (-7), TRIANGLE is Soft3/Menu (-8)
// Game numbers / shortcuts:
// L-Trigger is '*' (42) or '1' (49)
// R-Trigger is '#' (35) or '3' (51)
struct GameKey { uint32_t button; int code; };
static const GameKey kGameKeys[] = {
    {SCE_CTRL_UP,       -1},
    {SCE_CTRL_DOWN,     -2},
    {SCE_CTRL_LEFT,     -3},
    {SCE_CTRL_RIGHT,    -4},
    {SCE_CTRL_CROSS,    -5},
    {SCE_CTRL_SQUARE,   -6},   // left soft key
    {SCE_CTRL_CIRCLE,   -7},   // right soft key
    {SCE_CTRL_TRIANGLE, 42},   // '*' key (phone_codes[Star] = 42)
    {SCE_CTRL_LTRIGGER, 49},   // '1' key
    {SCE_CTRL_RTRIGGER, 35},   // '#' key
};

static std::vector<Entry> scan_games() {
    std::vector<Entry> items;
    for (auto& game : n1paths::scan_games(j2me_paths::root))
        items.push_back({game.label, game.path});
    log_line("GAMES scan=" + std::string(j2me_paths::root) + "/games count=" + std::to_string(items.size()));
    return items;
}

static void draw_menu(const std::vector<Entry>& items, int selected, const std::string& status) {
    auto& fb = VMS_RS(g_fb);
    const int w = VMS_RS(g_screen_w), h = VMS_RS(g_screen_h);
    fb.assign(size_t(w) * size_t(h) * 3, 0);
    fill_rect(fb.data(), w, h, 0, 0, w, h, 0x1c, 0x20, 0x1f);
    draw_text(fb.data(), w, h, 8, 8, "Pi Java Vita", 0xe4, 0xe9, 0xe5);
    draw_text(fb.data(), w, h, 8, 24, "games " + std::to_string(items.size()), 0xa3, 0xaf, 0xa7);
    const int row_h = 18;
    const int visible = (h - 96) / row_h;
    const int first = selected >= visible ? selected - visible + 1 : 0;
    for (int row = 0; row < visible && first + row < int(items.size()); ++row) {
        const int index = first + row, y = 46 + row * row_h;
        if (index == selected) fill_rect(fb.data(), w, h, 4, y - 1, w - 8, 17, 0x2e, 0x5a, 0x44);
        std::string label = items[size_t(index)].label;
        // Truncate based on display width (max approx 220px)
        size_t off = 0; int total_w = 0; size_t byte_limit = label.size();
        while (off < label.size()) {
            size_t prev = off;
            int cp = utf8_next(label, off);
            int adv = cp < 128 ? 8 : 16;
            if (total_w + adv > 216) { byte_limit = prev; break; }
            total_w += adv;
        }
        if (byte_limit < label.size()) label = label.substr(0, byte_limit) + "..";
        draw_text(fb.data(), w, h, 8, y, label, 0xe4, 0xe9, 0xe5);
    }
    if (items.empty()) {
        draw_text(fb.data(), w, h, 8, 64, "no .jar in", 0xef, 0xb1, 0x6b);
        draw_text(fb.data(), w, h, 8, 80, std::string(j2me_paths::root) + "/games", 0xef, 0xb1, 0x6b);
    }
    draw_text(fb.data(), w, h, 8, h - 28, "X=run  D-pad=select", 0xa3, 0xaf, 0xa7);
    if (!status.empty()) draw_text(fb.data(), w, h, 8, h - 44, status, 0xef, 0xb1, 0x6b);
}

static bool launch_jar(const std::string& path) {
    VMS_CL(g_jar_files).clear();
    VMS_CL(g_props).clear();
    std::vector<uint8_t> bytes;
    if (!read_whole(path, bytes)) { log_line("LAUNCH read_failed " + path); return false; }
    std::string error;
    if (!unzip(bytes, VMS_CL(g_jar_files), error)) { log_line("LAUNCH unzip_failed " + error); return false; }
    load_props();
    load_sidecar_jad(path);
    const std::string identity = rms_jar_identity(bytes.data(), bytes.size());
    std::string main = manifest_midlet();
    if (main.empty()) main = find_midlet_class();
    if (main.empty()) { log_line("LAUNCH no_midlet " + path); return false; }
    for (char& c : main) if (c == '.') c = '/';
    VMS_CL(g_classpath).clear();
    VMS_CL(g_classpath).push_back(j2me_paths::asset("classes"));
    log_line("LAUNCH class=" + main + " jar=" + path);
    launch_class(main, identity, false);
    return true;
}

static void present_frame() {
    auto& presenter = VMS_PLAT(g_presenter);
    // g_fb_dirty stays untouched: p1_host_post_present clears it after this
    // returns, and sched_present_turn counts the frame by observing it there.
    const int64_t started=paint_clock_us();
    const bool upload_ok=presenter.upload(VMS_RS(g_fb), VMS_RS(g_screen_w), VMS_RS(g_screen_h));
    const int64_t uploaded=paint_clock_us();
    vita2d_start_drawing();
    presenter.draw(false);
    vita2d_end_drawing();
    const int64_t drawn=paint_clock_us();
    vita2d_swap_buffers();
    const int64_t swapped=paint_clock_us();
    // acquire=0 (no explicit acquire); prepare=upload; submit=draw/end;
    // gpu_wait=swap wall time, NOT a measured GPU-only fence wait.
    VMS_PLAT(g_present_stats).add(swapped-started,0,uploaded-started,
        drawn-uploaded,swapped-drawn);
    g_vita_delivery.submitted(VMS_RS(g_fb_dirty),upload_ok);
}

// No swapchain is handed to the VM: the texture upload happens in present_frame.
static void acquire_frame() {}

static void host_sleep(int64_t ms) {
    if (ms <= 0) return;
    sceKernelDelayThread(uint32_t(ms) * 1000u);
}

} // namespace vitahost

int main(int, char**) {
    using namespace vitahost;
    VITA_TRACE("PiJava: main enter\n");
    VMS_PLAT(g_boot_ms) = now_ms();
    // Directories must exist before the log path is opened.
    prepare_directories();
    VITA_TRACE("PiJava: directories ready\n");
    log_open(j2me_paths::join("logs/j2me-vm.log").c_str(), true);
    VITA_TRACE("PiJava: log open\n");
    log_line(std::string("==== BOOT ") + kVer + " vita ====");
    // Same configuration the Switch frontend applies: M3G toggles, optimisation
    // switches, the P1 profile and the offline policy. Skipping it left every
    // option at its struct default.
    configure_runtime_diagnostics();
    log_line("P1DIAG enabled=" + std::to_string(VMS_DIAG(g_p1).enabled ? 1 : 0) +
             " hint=create profile.enable to turn host diagnostics back on");
    log_line("HOST root=" + std::string(j2me_paths::root) + " assets=" + std::string(j2me_paths::asset_prefix));

    // Highest available clocks: the interpreter is CPU bound on this device.
    (void)scePowerSetArmClockFrequency(444);
    (void)scePowerSetBusClockFrequency(222);
    VITA_TRACE("PiJava: clocks set\n");
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
    VITA_TRACE("PiJava: ctrl ready, vita2d_init...\n");
    if (vita2d_init() < 0) { VITA_TRACE("PiJava: vita2d_init FAILED\n"); log_line("FATAL vita2d_init"); log_shutdown(); return 1; }
    VITA_TRACE("PiJava: vita2d ready\n");
    vita2d_set_clear_color(0xff101010);
    if (!VMS_PLAT(g_presenter).init()) { VITA_TRACE("PiJava: presenter FAILED\n"); log_line("FATAL presenter init"); vita2d_fini(); log_shutdown(); return 1; }
    VITA_TRACE("PiJava: presenter ready\n");
    const int audio_rc = VMS_PLAT(g_audio_sink).init();
    log_line(audio_rc >= 0 ? "AUDIO 48000Hz stereo PCM16 MIDI/WAV" : "AUDIO unavailable result=" + std::to_string(audio_rc));
    VITA_TRACE(audio_rc >= 0 ? "PiJava: audio ready\n" : "PiJava: audio unavailable\n");

    VMS_RS(g_screen_w) = 240;
    VMS_RS(g_screen_h) = 320;
    VMS_RS(g_fb).assign(size_t(VMS_RS(g_screen_w)) * size_t(VMS_RS(g_screen_h)) * 3, 0);
    VMS_CL(g_classpath).push_back(j2me_paths::asset("classes"));
    log_line("CLASSES path=" + j2me_paths::asset("classes"));

    VITA_TRACE("PiJava: scanning games\n");
    std::vector<Entry> items = scan_games();
    VITA_TRACE("PiJava: games found\n");
    int selected = 0;
    bool in_game = false;
    std::string status;
    uint32_t last_buttons = 0;
    uint32_t game_buttons = 0;   // previous in-game pad state, for edge detection
    draw_menu(items, selected, status);
    VMS_RS(g_fb_dirty) = true;

    // The VM aborts through die()/longjmp on fatal errors; keep the host alive so
    // a broken JAR returns to the menu instead of killing the process.
    g_die_catch = true;
    VITA_TRACE("PiJava: entering main loop\n");

    while (true) {
        if (setjmp(g_die_jmp) != 0) {
            stop_thread();
            in_game = false;
            VMS_RS(g_screen_w) = 240;
            VMS_RS(g_screen_h) = 320;
            VMS_RS(g_fb).assign(size_t(VMS_RS(g_screen_w)) * size_t(VMS_RS(g_screen_h)) * 3, 0);
            status = VMS_EXEC(g_error);
            items = scan_games();
            draw_menu(items, selected, status);
            VMS_RS(g_fb_dirty) = true;
            present_frame();
            continue;
        }

        SceCtrlData pad{};
        if (sceCtrlPeekBufferPositive(0, &pad, 1) < 0) {
            pad.buttons = 0;
        } else {
            // Map Left Analog stick deadzone to D-Pad directions
            if (pad.lx < 64) pad.buttons |= SCE_CTRL_LEFT;
            else if (pad.lx > 192) pad.buttons |= SCE_CTRL_RIGHT;
            if (pad.ly < 64) pad.buttons |= SCE_CTRL_UP;
            else if (pad.ly > 192) pad.buttons |= SCE_CTRL_DOWN;
        }
        const uint32_t pressed = pad.buttons & ~last_buttons;
        last_buttons = pad.buttons;

        if (!in_game) {
            if ((pressed & SCE_CTRL_UP) && selected > 0) { --selected; draw_menu(items, selected, status); VMS_RS(g_fb_dirty) = true; }
            if ((pressed & SCE_CTRL_DOWN) && selected + 1 < int(items.size())) { ++selected; draw_menu(items, selected, status); VMS_RS(g_fb_dirty) = true; }
            if (pressed & SCE_CTRL_START) break;
            if ((pressed & SCE_CTRL_CROSS) && !items.empty()) {
                status.clear();
                if (launch_jar(items[size_t(selected)].path)) {
                    in_game = true;
                } else {
                    status = "launch failed, see log";
                    draw_menu(items, selected, status);
                    VMS_RS(g_fb_dirty) = true;
                }
            }
        } else {
            // SELECT leaves the running MIDlet; the shared lifecycle helper sends
            // destroyApp the same way the Switch exit sheet does.
            if (pressed & SCE_CTRL_SELECT) {
                lifecycle_destroy();
                stop_thread();
                game_buttons = 0;
                in_game = false;
                VMS_RS(g_screen_w) = 240;
                VMS_RS(g_screen_h) = 320;
                VMS_RS(g_fb).assign(size_t(VMS_RS(g_screen_w)) * size_t(VMS_RS(g_screen_h)) * 3, 0);
                items = scan_games();
                draw_menu(items, selected, status);
                VMS_RS(g_fb_dirty) = true;
            }
            // Forward every mapped button as a press/release edge so the MIDlet
            // sees the same sequence a real keypad would produce.
            const uint32_t game_now = pad.buttons;
            const uint32_t game_down = game_now & ~game_buttons;
            const uint32_t game_up = game_buttons & ~game_now;
            for (const auto& key : kGameKeys) {
                if (game_down & key.button) dispatch_key(key.code, false);
                if (game_up & key.button) dispatch_key(key.code, true);
            }
            game_buttons = game_now;
            if (pressed & SCE_CTRL_START) break;
        }

        if (in_game && VMS_EXEC(g_midlet_state) == MidletState::Destroyed) {
            in_game = false;
            game_buttons = 0;
            VMS_RS(g_screen_w) = 240;
            VMS_RS(g_screen_h) = 320;
            VMS_RS(g_fb).assign(size_t(VMS_RS(g_screen_w)) * size_t(VMS_RS(g_screen_h)) * 3, 0);
            status = VMS_EXEC(g_self_exit) ? "MIDlet closed (exit)" : "MIDlet ended";
            items = scan_games();
            draw_menu(items, selected, status);
            VMS_RS(g_fb_dirty) = true;
        }

        if (in_game) {
            // Shared scheduler: pacing, wake budget and present policy live in
            // scheduler_core.inc; this layer supplies only the three hooks.
            sched_game_work(false, acquire_frame, host_sleep);
            maybe_emit_runtime_stats();
        }
        sched_present_turn(in_game, false, false, 3, present_frame);
        // Queued repaint/serial callbacks belong to advance_game_frame's
        // completed-paint budget, never to this post-present epilogue.
        host_lifecycle_poll242();
    }

    VMS_PLAT(g_audio_sink).shutdown();
    VMS_PLAT(g_presenter).shutdown();
    vita2d_fini();
    log_line("exit: user requested");
    log_shutdown();
    sceKernelExitProcess(0);
    return 0;
}
