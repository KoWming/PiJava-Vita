#!/usr/bin/env python3
"""Run focused production-excerpt Vita lifecycle regressions, without VitaSDK.

Only small temporary host test programs are compiled; no application build or
repository outputs are touched. Mocked services surround exact frontend/VM
function bodies, so these tests exercise production decisions rather than a
second implementation of their policy.
"""
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def function(source, signature):
    """Extract a C++ definition, balancing braces outside comments/strings."""
    start = source.index(signature)
    opening = source.index("{", start)
    depth, state, index = 0, "code", opening
    while index < len(source):
        char = source[index]
        following = source[index:index + 2]
        if state == "line":
            if char == "\n":
                state = "code"
        elif state == "block":
            if following == "*/":
                state = "code"
                index += 1
        elif state in ('"', "'"):
            if char == "\\":
                index += 1
            elif char == state:
                state = "code"
        elif following == "//":
            state = "line"
            index += 1
        elif following == "/*":
            state = "block"
            index += 1
        elif char in ('"', "'"):
            state = char
        elif char == "{":
            depth += 1
        elif char == "}":
            depth -= 1
            if depth == 0:
                return source[start:index + 1]
        index += 1
    raise ValueError("Unclosed function: " + signature)


PRELUDE = r'''
#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <climits>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>
#include <sys/stat.h>
#include "vita/frontend.h"
#include "host_keymap.h"
#include "host_speed.h"
#include "vita/frame_delivery.h"
#include "vita/present_pipeline.h"
#define J2ME_VITA_BUILD_FINGERPRINT "lifecycle-fixture-build"
#include "vita/perf_identity.h"
namespace vita_original_controls {
@CONTROL_BIT@
@CONTROL_ANALOG@
@CONTROL_REAR@
}
#define VMS_EXEC(name) name
#define VMS_PLAT(name) name
#define VMS_RS(name) name
#define VMS_CL(name) name

// Production clocks are tested independently from the deterministic VM clock.
namespace real_clock {
namespace r4 { struct State { bool active=false; int64_t us() const {return 0;} }; State state; }
@MONOTONIC@
@PAINT_CLOCK@
}

enum class MidletState { Empty, Active, Paused, Destroyed };
enum class ThreadState { Running, Sleeping, Waiting, Terminated };
struct JavaThreadContext {
    int ref=0;
    ThreadState state=ThreadState::Sleeping;
    int64_t wake=0, wake_us=0, sleep_sample_due=0;
    int sleep_request=0, monitor=0, restore_depth=0, join_target=0;
    int unhandled=0, init_wait=-1, reacquire=0;
    bool interrupt_exception=false, begun=false;
    std::vector<int> frames;
};
struct SavThread {
    int ref=0, state=0;
    bool has_wake=false, has_sample=false, has_wake_us=false;
    int64_t wake_delta=0, sample_delta=0, wake_us_delta=0;
    int sleep_request=0, monitor=0, restore_depth=0, join_target=0;
    int unhandled=0, init_wait=-1, reacquire=0;
    bool interrupt_exception=false, begun=false;
    std::string init_wait_class;
    std::vector<int> frames;
};
int sav_frame(int frame) {return frame;}
struct Class {std::string name;};
std::vector<Class> g_classes;
struct SaveClock {bool valid=false; uint64_t exec_epoch=0, anchor_epoch=0; int64_t ms=0,us=0;};
SaveClock g_save_clock;
struct GameClock {void start(int64_t,int64_t) {}};
GameClock g_game_clock;
struct Startup {void pause(int64_t) {} void resume(int64_t) {}};
Startup g_farm_startup;
MidletState g_midlet_state=MidletState::Active;
bool g_host_paused=false, g_host_frozen236=false, g_notify_destroyed=false;
bool g_game_clock_inherited=false, g_fb_dirty=false, audio_paused=false;
int g_key_states=0, lifecycle_callbacks=0;
int64_t g_host_freeze_started236=0, g_alert_deadline=0, g_alert_remaining=-1;
int64_t host_us=10000000;
int64_t monotonic_ms() {return host_us/1000;}
int64_t paint_clock_us() {return host_us;}
int64_t now_ms() {return 1700000000000LL+host_us/1000;}
JavaThreadContext g_main_thread;
std::vector<JavaThreadContext> g_threads;
void release_game_keys() {g_key_states=0;}
void lifecycle_pause(bool) {++lifecycle_callbacks;}
void lifecycle_resume() {++lifecycle_callbacks;}
void speed_sync_clock() {}
void speed_pause_clock(bool) {}
void audio_suspend(bool value) {audio_paused=value;}
void reset_runtime_stats() {}
std::vector<std::string> logged_lines;
void log_line(const std::string& line) {logged_lines.push_back(line);}
VitaFrameDelivery g_vita_delivery;
int g_speed_cap=0;
host_menu::Settings g_menu_settings;
int log_drain_calls=0,log_request_calls=0;
struct RealtimePolicy {bool reference=false;} g_vita_realtime;
namespace j2melog {bool request_flush(){++log_request_calls;return true;}}
void log_drain() {++log_drain_calls;}

int g_current=0, g_shown=0, g_midlet=0, g_display=0;
int show_callbacks=0;
// This is the exact visibility-selection expression from display_visibility().
// It matters because Empty is deliberately allowed during MIDlet construction.
void host_events(bool = true) {
    @VISIBILITY_TARGET@
    if(target && target!=g_shown) {g_shown=target;++show_callbacks;}
}
bool host_boundary242_active() {return true;}
@LIFECYCLE_POLL@
@HOST_FREEZE@
@SAVE_FROZEN@
@SAVE_MS@
@SAVE_US@
@SAV_THREAD@

// Only the fields referenced by the production hardware helpers are needed.
struct SceCtrlData {
    uint32_t buttons=0;
    uint8_t lx=128,ly=128,rx=128,ry=128;
};
struct SceTouchReport {unsigned id=0,x=0,y=0;};
struct SceTouchData {unsigned reportNum=0;SceTouchReport report[6]{};};
struct SceTouchPanelInfo {int minAaX=0,maxAaX=1919,minAaY=0,maxAaY=1087;};
constexpr uint32_t SCE_CTRL_CROSS=1u<<0,SCE_CTRL_CIRCLE=1u<<1,SCE_CTRL_SQUARE=1u<<2;
constexpr uint32_t SCE_CTRL_LTRIGGER=1u<<3,SCE_CTRL_RTRIGGER=1u<<4,SCE_CTRL_SELECT=1u<<5;
constexpr uint32_t SCE_CTRL_UP=1u<<6,SCE_CTRL_DOWN=1u<<7,SCE_CTRL_LEFT=1u<<8;
constexpr uint32_t SCE_CTRL_RIGHT=1u<<9,SCE_CTRL_TRIANGLE=1u<<10,SCE_CTRL_START=1u<<11;
@SCENES@
struct State {
    Scene scene=Scene::Library;
    bool running=true, in_game=false, gate=false, ui_dirty=false;
    bool rear_touch_opt_in=false, rear_touch_enabled=false;
    uint64_t rear_grip_ids[2]{};
    uint32_t last_rstick_dirs=0;
    bool system_overlay=false, status_error=false;
    int pointer_target=0, touch_id=-1;
    int64_t fps_started=0;
    uint64_t fps_frames=0,perf_session_id=0,perf_launch_id=0;
    struct Editor {bool open=false,was_paused=false;} editor;
    struct Repeat:menu_actions::Repeat {
        int resets=0;
        void reset(){++resets;menu_actions::Repeat::reset();}
    } repeat;
    struct Modal {
        bool open=false;
        void close(){open=false;}
    } chapter,deletion,initial_index,more;
    menu_stats::Store stats;
    std::string play_key;
    int64_t play_started_ms=0;
    std::atomic<bool> power_suspending{false}, power_resumed{false};
    bool power_was_suspended=false;
    host_menu::Focus focus=host_menu::Focus::Games;
    SceTouchPanelInfo rear_panel;
    vita_frontend::Keys keys;
    vita_pipeline::Window pipeline;
    // Mock-only members referenced by the actual Stage1 periodic-flush body.
    // Pixel/scalar observer semantics are exercised by test_vita_ui_fps.py.
    bool ui_fps_diagnostics=false;
    struct Observer {
        int calls=0;
        std::string line(){++calls;return "TEST_UIFPS_OBSERVER projection=only";}
    } ui_fps_observer;
    std::string status;
};
namespace diag_probe {
enum Phase { PhaseIdle, PhaseVm, PhasePaused };
void phase_begin(const char*){}
void set_phase(Phase){}
}
std::string path_basename(const std::string& p){return p;}
int sceKernelCheckCallback(){return 0;}
void apply_vita_clocks(){}
namespace j2me_paths {
std::string join(const std::string& path){return path;}
std::string asset(const std::string& path){return path;}
}
std::unordered_map<std::string,std::vector<uint8_t>> g_jar_files;
std::unordered_map<std::string,std::string> g_props;
std::unordered_map<std::string,int> g_class_index;
struct Obj {};
std::vector<Obj> g_heap(1);
std::vector<int> g_free, g_frame_buffer_pool, g_gc_work_scratch;
std::vector<char> g_gc_mark_scratch;
std::vector<int> g_exception_traces, g_gfx_color, g_gfx_target, g_gfx_tx, g_gfx_ty, g_clip;
namespace m3g_field_cache { void clear(){} }
namespace m3g_span239 { void clear_unit_cache(){} }
namespace j2me_rms_fast_cache { void flush_all(){} }
#define VMS_HEAP(name) name
#define VMS_DIAG(name) name
State s;
@PERIODIC_LOG_FLUSH@
@GAME_KEY_ACTION@
struct Value {int i=0;};
Value canvas_held,canvas_latched;
bool canvas_fields=true;
Value* game_canvas_state(int canvas,const char* name,const char* desc="I") {
    (void)desc;
    if(canvas<=0||!canvas_fields)return nullptr;
    if(std::string(name)=="keyHeld")return &canvas_held;
    if(std::string(name)=="keyLatched")return &canvas_latched;
    return nullptr;
}
struct KeyEdge {int code=0;bool release=false;};
std::vector<KeyEdge> dispatch_edges;
void dispatch_key(int code,bool release) {
    dispatch_edges.push_back({code,release});
    @DISPATCH_GUARD@
    const int send=code;
    // Exact VM GameCanvas field updates, with lookup/VM execution mocked away.
    @DISPATCH_CANVAS_UPDATE@
}
@DELIVER_CODES@
@MAPPED_BUTTONS@
@UPDATE_REAR_GRIP@
@REAR_BUTTONS@
@INPUT_RELEASED@
int input_sleeps=0;
void host_sleep(int64_t milliseconds){assert(milliseconds==16);++input_sleeps;}
bool gate_turn(const SceCtrlData& pad,const SceTouchData& touch,const SceTouchData& rear) {
    // Preserve the real main-loop continue decision in a single-iteration loop.
    for(int once=0;once<1;++once) {
        @RELEASE_GATE@
        return true;
    }
    return false;
}
uint32_t library_repeat_turn(uint32_t held,uint32_t pressed,int64_t milliseconds) {
    host_us=milliseconds*1000;
    const uint32_t rpressed=0;
    auto switch_library_tab=[](bool){};
    auto open_initial_index=[]{};
    auto toggle_favorite=[]{};
    (void)switch_library_tab;(void)open_initial_index;(void)toggle_favorite;
    @LIBRARY_REPEAT@
    return pressed;
}
@RESUME_GAME@
int apply_calls=0, scan_calls=0;
bool icon_worker_paused=false;
void apply_settings() {++apply_calls;s.ui_dirty=true;}
void scan_games() {++scan_calls;}
void quiesce_icon_worker_for_launch() {icon_worker_paused=true;}
void resume_icon_worker() {icon_worker_paused=false;}
void note(const std::string& text,bool error=false,bool=false) {
    s.status=text;s.status_error=error;s.ui_dirty=true;
}

// Model the SDK's pending-event count and the current Vita3K empty-queue stub.
// Receive defaults to a fabricated successful RESUME, so zero-queue assertions
// catch unconditional calls even if the frontend later changes event handling.
struct SceAppMgrAppState {
    uint32_t systemEventNum=0, appEventNum=0;
    int isSystemUiOverlaid=0;
};
struct SceAppMgrSystemEvent {int systemEvent=0;};
constexpr int SCE_APPMGR_SYSTEMEVENT_ON_RESUME=0x10000003;
struct MockSystemEvent {int result=0, type=SCE_APPMGR_SYSTEMEVENT_ON_RESUME;};
SceAppMgrAppState mock_app_state;
std::vector<MockSystemEvent> mock_events;
int app_state_result=0, app_state_calls=0, receive_calls=0, pause_game_calls=0;
std::string pause_reason;
int _sceAppMgrGetAppState(SceAppMgrAppState* app, size_t size, int version) {
    assert(size==sizeof(*app) && version==1);
    ++app_state_calls;*app=mock_app_state;return app_state_result;
}
int sceAppMgrReceiveSystemEvent(SceAppMgrSystemEvent* event) {
    const size_t index=static_cast<size_t>(receive_calls++);
    const MockSystemEvent value=index<mock_events.size()?mock_events[index]:MockSystemEvent{};
    event->systemEvent=value.type;return value.result;
}
void pause_game(const std::string& reason) {
    ++pause_game_calls;pause_reason=reason;s.scene=Scene::Editor;
}
@POLL_SYSTEM@

@LIBRARY@

int g_screen_w=2, g_screen_h=2;
uint64_t g_present_frames=37;
std::vector<uint8_t> g_fb;
std::vector<std::string> g_classpath;
std::string g_launched_path;
struct LaunchFixture {
    bool read_ok=true,unzip_ok=true,nested_ok=true,recover_ok=true,restore_ok=false;
    std::string main="test.Main",fallback;
    int reads=0,unzips=0,nested=0,props=0,jads=0,recovers=0,selections=0;
    int restores=0,manifests=0,searches=0,screens=0,cold_starts=0;
    bool imported=false;
    std::string launched_main;
    std::vector<std::string> events;
} launch_fixture;
bool read_whole(const std::string&,std::vector<uint8_t>& bytes) {
    ++launch_fixture.reads;bytes={1,2,3};return launch_fixture.read_ok;
}
bool unzip(const std::vector<uint8_t>&,decltype(g_jar_files)& files,std::string& error) {
    ++launch_fixture.unzips;
    if(!launch_fixture.unzip_ok){error="broken ZIP";return false;}
    files["Main.class"]={1};return true;
}
std::string rms_jar_identity(const uint8_t* data,size_t size) {
    assert(data && size==3);return "fixture-identity";
}
bool unpack_nested_jars(std::string& error) {
    ++launch_fixture.nested;
    if(!launch_fixture.nested_ok)error="nested budget";
    return launch_fixture.nested_ok;
}
void load_props(){++launch_fixture.props;}
void load_sidecar_jad(const std::string&){++launch_fixture.jads;}
namespace chapter_save {
bool recover(const std::string&,const std::string&,std::string& error) {
    ++launch_fixture.recovers;
    if(!launch_fixture.recover_ok)error="recovery failed";
    return launch_fixture.recover_ok;
}
}
void select_game(const std::string&,const std::string& identity) {
    assert(identity=="fixture-identity");++launch_fixture.selections;
}
bool restore_instant_state(const std::string&,const std::string& identity) {
    assert(identity=="fixture-identity");++launch_fixture.restores;
    launch_fixture.events.push_back("restore");
    if(launch_fixture.restore_ok){g_current=99;g_fb.assign(12,73);}
    return launch_fixture.restore_ok;
}
std::string manifest_midlet(){++launch_fixture.manifests;return launch_fixture.main;}
std::string find_midlet_class(){++launch_fixture.searches;return launch_fixture.fallback;}
void select_screen_sidecar(const std::string&,const std::string&){++launch_fixture.screens;}
void launch_class(const std::string& main,const std::string&,bool imported) {
    // Calling this service is the cold constructor/startApp path under review.
    ++launch_fixture.cold_starts;launch_fixture.imported=imported;
    launch_fixture.launched_main=main;launch_fixture.events.push_back("cold-start");
}
@LAUNCH_JAR@
void clear_cold_launch_surface() {
    const std::string path="test.jar", identity="test";
@COLD_SURFACE@
}

void reset_system_test() {
    s.scene=Scene::Game;s.in_game=true;s.system_overlay=false;
    mock_app_state={};mock_events.clear();app_state_result=0;
    app_state_calls=receive_calls=pause_game_calls=0;pause_reason.clear();
}
void test_system_events() {
    // Empty queues must not call a backend that spuriously returns RESUME.
    reset_system_test();poll_system();poll_system();
    assert(app_state_calls==2 && receive_calls==0 && pause_game_calls==0);
    assert(s.scene==Scene::Game && !s.system_overlay);

    reset_system_test();mock_app_state.systemEventNum=1;poll_system();
    assert(receive_calls==1 && pause_game_calls==1 && s.scene==Scene::Editor);
    assert(pause_reason=="Resumed: press START to continue");

    reset_system_test();mock_app_state.systemEventNum=1;
    mock_events={{0,0x10000001}};poll_system();
    assert(receive_calls==1 && pause_game_calls==0 && s.scene==Scene::Game);

    // Both a large backlog and the full unsigned range remain bounded to eight.
    for(uint32_t count:{12u,UINT32_MAX}) {
        reset_system_test();mock_app_state.systemEventNum=count;
        mock_events.assign(8,MockSystemEvent{0,0x10000001});poll_system();
        assert(receive_calls==8 && pause_game_calls==0);
    }

    // A failed receive must stop the drain and must not use its output payload.
    reset_system_test();mock_app_state.systemEventNum=3;
    mock_events={{-1,SCE_APPMGR_SYSTEMEVENT_ON_RESUME}};poll_system();
    assert(receive_calls==1 && pause_game_calls==0 && s.scene==Scene::Game);
    reset_system_test();mock_app_state.systemEventNum=3;
    mock_events={{0,0x10000001},{-1,SCE_APPMGR_SYSTEMEVENT_ON_RESUME}};poll_system();
    assert(receive_calls==2 && pause_game_calls==0);

    // Overlay entry is edge-triggered even without a pending system event.
    reset_system_test();mock_app_state.isSystemUiOverlaid=1;poll_system();
    assert(s.system_overlay && receive_calls==0 && pause_game_calls==1);
    assert(pause_reason=="System overlay: press START to resume");
    s.scene=Scene::Game;poll_system();assert(pause_game_calls==1);
    mock_app_state.isSystemUiOverlaid=0;poll_system();assert(!s.system_overlay);
    mock_app_state.isSystemUiOverlaid=1;poll_system();assert(pause_game_calls==2);

    // State failures supply no usable event count/overlay update, even if the
    // backend writes those fields before returning an error.
    reset_system_test();app_state_result=-1;
    mock_app_state.systemEventNum=1;mock_app_state.isSystemUiOverlaid=1;poll_system();
    assert(receive_calls==0 && pause_game_calls==0 && !s.system_overlay);
    reset_system_test();app_state_result=-1;s.system_overlay=true;poll_system();
    assert(s.system_overlay && receive_calls==0 && pause_game_calls==0);

    // Startup/library events may be consumed, but cannot freeze a nonexistent game.
    reset_system_test();s.scene=Scene::Library;mock_app_state.systemEventNum=1;poll_system();
    assert(receive_calls==1 && pause_game_calls==0 && s.scene==Scene::Library);
}
void test_periodic_log_flush() {
    constexpr int64_t start=10000000;
    using Status=VitaFrameDelivery::UploadStatus;
    g_vita_delivery={};logged_lines.clear();log_drain_calls=log_request_calls=0;g_vita_realtime.reference=false;
    g_vita_delivery.completed();g_vita_delivery.submitted(true,Status::Succeeded);
    g_vita_delivery.completed();g_vita_delivery.submitted(true,Status::Failed);
    g_vita_delivery.submitted(true,Status::Skipped);
    // A runtime-stat drain must not steal the host's separate upload window.
    const auto runtime=g_vita_delivery.take();
    assert(runtime.upload_attempts==2 && runtime.upload_skips==1 && runtime.upload_failures==1);
    flush_log_periodically(start);assert((log_drain_calls+log_request_calls)==1 && logged_lines.size()==1);
    assert(logged_lines.back()=="VITAUPLOAD schema=1 attempted=2 skipped=1 failed=1 scope=window attempted_includes_failures=1");
    assert(g_vita_delivery.upload_window.attempted==0 && g_vita_delivery.upload_window.skipped==0 && g_vita_delivery.upload_window.failed==0);

    g_vita_delivery.submitted(true,Status::Failed);
    g_vita_delivery.submitted(true,Status::Skipped);
    // Regular frame/overlay turns must neither flush nor consume pending counts.
    for(int64_t now=start+16667;now<start+1000000;now+=16667) {
        flush_log_periodically(now);assert((log_drain_calls+log_request_calls)==1 && logged_lines.size()==1);
        assert(g_vita_delivery.upload_window.attempted==1 && g_vita_delivery.upload_window.skipped==1 && g_vita_delivery.upload_window.failed==1);
    }
    flush_log_periodically(start+999999);assert((log_drain_calls+log_request_calls)==1);
    flush_log_periodically(start+1000000);assert((log_drain_calls+log_request_calls)==2 && logged_lines.size()==2);
    assert(logged_lines.back()=="VITAUPLOAD schema=1 attempted=1 skipped=1 failed=1 scope=window attempted_includes_failures=1");
    flush_log_periodically(start+1000000);assert((log_drain_calls+log_request_calls)==2);
    flush_log_periodically(start+1999999);assert((log_drain_calls+log_request_calls)==2);
    flush_log_periodically(start+2000000);assert((log_drain_calls+log_request_calls)==3 && logged_lines.size()==2);

    assert(log_drain_calls==0&&log_request_calls==3);
    // Exit's force=true bypasses only the cadence, not upload accounting/reset.
    const int64_t forced=start+2000017;
    g_vita_delivery.submitted(true,Status::Succeeded);
    flush_log_periodically(forced,true);assert((log_drain_calls+log_request_calls)==4 && logged_lines.size()==3);
    assert(logged_lines.back()=="VITAUPLOAD schema=1 attempted=1 skipped=0 failed=0 scope=window attempted_includes_failures=1");
    assert(g_vita_delivery.upload_window.attempted==0 && g_vita_delivery.upload_window.skipped==0 && g_vita_delivery.upload_window.failed==0);
    flush_log_periodically(forced,true);assert((log_drain_calls+log_request_calls)==5 && logged_lines.size()==3);
    flush_log_periodically(forced+999999);assert((log_drain_calls+log_request_calls)==5);
    flush_log_periodically(forced+1000000);assert((log_drain_calls+log_request_calls)==6 && logged_lines.size()==3);
    assert(log_drain_calls==2&&log_request_calls==4);
    g_vita_realtime.reference=true;
    flush_log_periodically(forced+2000000);
    assert(log_drain_calls==3&&log_request_calls==4);
    g_vita_realtime.reference=false;
    // Diagnostic observers are opt-in, follow the same flush cadence, and do
    // not replace the original upload accounting or blocking-reference tests.
    assert(s.ui_fps_observer.calls==0);
    s.ui_fps_diagnostics=true;
    flush_log_periodically(forced+3000000);
    assert(log_drain_calls==3&&log_request_calls==5);
    assert(s.ui_fps_observer.calls==1&&logged_lines.size()==4);
    assert(logged_lines.back()=="TEST_UIFPS_OBSERVER projection=only");
    flush_log_periodically(forced+3999999);
    assert(s.ui_fps_observer.calls==1&&log_request_calls==5);
    s.ui_fps_diagnostics=false;
    flush_log_periodically(forced+4000000);
    assert(s.ui_fps_observer.calls==1&&log_request_calls==6);
}
void test_clock_epoch() {
    const int64_t before=real_clock::monotonic_ms();
    const int64_t us=real_clock::paint_clock_us();
    const int64_t after=real_clock::monotonic_ms();
    assert(before<=us/1000 && us/1000<=after);
}
void test_recovery_library() {
    g_current=g_shown=41;g_midlet=7;g_display=8;
    g_midlet_state=MidletState::Empty; // stop_thread() leaves these object refs.
    g_host_paused=false;s.scene=Scene::Game;s.in_game=true;
    s.pointer_target=41;s.touch_id=3;s.gate=false;s.ui_dirty=false;
    s.editor.open=true;
    int edges=0;s.keys.update({-1},[&](int,bool){++edges;});
    library();
    assert(g_current==0 && g_shown==0 && g_midlet==0 && g_display==0);
    assert(s.scene==Scene::Library && !s.in_game && s.gate && s.ui_dirty);
    assert(s.pointer_target==0 && s.touch_id==-1 && !s.editor.open);
    assert(apply_calls==1 && scan_calls==1);
    s.keys.clear([&](int,bool){++edges;});assert(edges==1);
    host_lifecycle_poll242();assert(show_callbacks==0 && g_shown==0);
}
void test_frozen_snapshot_deadlines() {
    g_save_clock={};g_midlet_state=MidletState::Active;
    host_us=10000000;g_host_frozen236=false;g_game_clock_inherited=false;
    g_main_thread={};g_main_thread.wake=10100;g_main_thread.wake_us=10100000;
    g_main_thread.sleep_sample_due=10100;
    JavaThreadContext worker;worker.wake=10200;worker.wake_us=10200000;
    g_threads={worker};g_alert_deadline=10300;g_alert_remaining=-1;
    host_freeze236(true);
    assert(g_host_frozen236 && g_host_paused && audio_paused);
    assert(g_host_freeze_started236==10000000 && lifecycle_callbacks==0);
    assert(g_alert_deadline==0 && g_alert_remaining==300);
    host_us+=5000000;
    const auto first=sav_thread(g_main_thread);
#if J2ME_HOST_VITA
    assert(save_now_ms()==10000 && save_now_us()==10000000);
    assert(first.has_wake && first.wake_delta==100);
    assert(first.has_wake_us && first.wake_us_delta==100000);
    assert(first.has_sample && first.sample_delta==100);
    assert(sav_thread(g_threads.front()).wake_delta==200);
#else
    // The fix must remain Vita-only, not change shared Switch/desktop clocks.
    assert(save_now_ms()==15000 && save_now_us()==15000000);
    assert(first.wake_delta==-4900 && first.wake_us_delta==-4900000);
#endif
    host_us+=2000000;
#if J2ME_HOST_VITA
    const auto second=sav_thread(g_main_thread);
    assert(second.wake_delta==first.wake_delta && second.wake_us_delta==first.wake_us_delta);
#endif
    host_freeze236(false);
    assert(!g_host_frozen236 && !g_host_paused && !audio_paused);
    assert(g_main_thread.wake==17100 && g_main_thread.wake_us==17100000);
    assert(g_threads.front().wake==17200 && g_threads.front().wake_us==17200000);
    assert(g_main_thread.sleep_sample_due==0 && lifecycle_callbacks==0);
    assert(g_alert_deadline==17300 && g_fb_dirty);
    assert(sav_thread(g_main_thread).wake_delta==100);
    assert(sav_thread(g_main_thread).wake_us_delta==100000);
    // Restore's byte-stable no-execution clock still works outside host freeze.
    g_save_clock={true,9,9,1234,1234000};
    assert(save_now_ms()==1234 && save_now_us()==1234000);
    ++g_save_clock.exec_epoch;
    assert(save_now_ms()==17000 && save_now_us()==17000000);
}
void reset_launch_test() {
    launch_fixture={};s.scene=Scene::Library;s.in_game=false;
    s.gate=false;s.ui_dirty=false;s.status.clear();s.status_error=false;
    s.editor.open=false;g_launched_path.clear();g_fb.assign(12,99);g_fb_dirty=false;
    apply_calls=scan_calls=0;icon_worker_paused=false;g_current=g_shown=41;g_midlet=7;g_display=8;
    s.perf_session_id=1234;s.perf_launch_id=7;logged_lines.clear();
    g_speed_cap=60;g_menu_settings.filter=display_filter::Filter::Bilinear;
}
size_t perf_launch_lines() {
    return std::count_if(logged_lines.begin(),logged_lines.end(),[](const std::string& line){
        return line.find("VITAPERF schema=1 event=launch ")==0;
    });
}
void assert_no_perf_launch() {
    assert(s.perf_session_id==1234 && s.perf_launch_id==7 && perf_launch_lines()==0);
}
void assert_perf_launch(const char* stage,uint64_t launch_id=8) {
    assert(s.perf_session_id==1234 && s.perf_launch_id==launch_id);
    assert(perf_launch_lines()==launch_id-7);
    vita_perf::LaunchIdentity expected;
    expected.session_id=1234;expected.launch_id=launch_id;
    expected.game_sha256="fixture-identity";
    expected.logical_width=g_screen_w;expected.logical_height=g_screen_h;
    expected.speed_fps=host_speed::normalize(g_speed_cap);
    expected.filter_id=int(display_filter::normalized(g_menu_settings.filter));
    expected.build_fingerprint="lifecycle-fixture-build";
    assert(!logged_lines.empty() && logged_lines.back()==vita_perf::launch_line(expected,stage,paint_clock_us()));
}
void assert_no_cold_start() {
    assert(launch_fixture.cold_starts==0 && launch_fixture.manifests==0);
    assert(launch_fixture.searches==0 && launch_fixture.screens==0);
}
void test_launch_contract() {
    // Missing and malformed instant saves share restore's failure result. Neither
    // can fall through to a constructor/startApp or reset the cold framebuffer.
    reset_launch_test();
    assert(!launch_jar("test.jar",true));assert_no_cold_start();assert_no_perf_launch();
    assert(launch_fixture.restores==1 && launch_fixture.events==std::vector<std::string>{"restore"});
    assert(!s.in_game && s.scene==Scene::Library && s.gate && s.status_error);
    assert(g_current==0 && g_shown==0 && g_midlet==0 && g_display==0);
    assert(g_launched_path.empty() && scan_calls==1 && !icon_worker_paused);
    assert(std::all_of(g_fb.begin(),g_fb.end(),[](uint8_t v){return v==99;}));

    reset_launch_test();launch_fixture.restore_ok=true;
    assert(launch_jar("test.jar",true,true));assert_no_cold_start();assert_perf_launch("continue");
    assert(launch_fixture.restores==1 && g_current==99 && icon_worker_paused);
    assert(s.in_game && s.scene==Scene::Game && s.gate && s.ui_dirty);
    assert(g_launched_path=="test.jar" && s.fps_frames==g_present_frames);
    assert(scan_calls==0 && std::all_of(g_fb.begin(),g_fb.end(),[](uint8_t v){return v==73;}));

    // Normal start resolves only the cold branch and propagates legacy import.
    for(bool imported:{false,true}) {
        reset_launch_test();
        assert(launch_jar("test.jar",false,imported));assert_perf_launch("cold_start");
        assert(launch_fixture.restores==0 && launch_fixture.cold_starts==1);
        assert(launch_fixture.manifests==1 && launch_fixture.searches==0);
        assert(launch_fixture.launched_main=="test/Main" && launch_fixture.imported==imported);
        assert(g_fb_dirty && g_launched_path=="test.jar" && s.in_game && s.scene==Scene::Game && icon_worker_paused);
        assert(std::all_of(g_fb.begin(),g_fb.end(),[](uint8_t v){return v==0;}));
    }
    reset_launch_test();launch_fixture.main.clear();launch_fixture.fallback="fallback.Main";
    assert(launch_jar("test.jar",false));assert_perf_launch("cold_start");
    assert(launch_fixture.searches==1 && launch_fixture.launched_main=="fallback/Main");
    reset_launch_test();launch_fixture.main.clear();
    assert(!launch_jar("test.jar",false));assert_no_perf_launch();
    assert(launch_fixture.searches==1 && launch_fixture.cold_starts==0 && !s.in_game && !icon_worker_paused);

    // Earlier I/O/ZIP/nested/recovery failures cannot invoke either VM startup.
    for(int failure=0;failure<4;++failure) {
        reset_launch_test();
        if(failure==0)launch_fixture.read_ok=false;
        if(failure==1)launch_fixture.unzip_ok=false;
        if(failure==2)launch_fixture.nested_ok=false;
        if(failure==3)launch_fixture.recover_ok=false;
        assert(!launch_jar("test.jar",true));assert_no_cold_start();assert_no_perf_launch();
        assert(launch_fixture.restores==0 && !s.in_game && !icon_worker_paused);
    }
    reset_launch_test();assert(!launch_jar("missing.jar",true));
    assert_no_cold_start();assert_no_perf_launch();
    assert(launch_fixture.reads==0 && launch_fixture.restores==0);

    // Host identity is monotonic across Library and captures normalized settings.
    reset_launch_test();g_speed_cap=17;g_menu_settings.filter=static_cast<display_filter::Filter>(99);
    assert(launch_jar("test.jar",false));assert_perf_launch("cold_start");
    library();g_speed_cap=30;g_menu_settings.filter=display_filter::Filter::Bilinear;
    launch_fixture.restore_ok=true;
    assert(launch_jar("test.jar",true));assert_perf_launch("continue",9);
    library();launch_fixture.restore_ok=false;
    assert(!launch_jar("test.jar",true));
    assert(s.perf_session_id==1234 && s.perf_launch_id==9 && perf_launch_lines()==2);
}
void test_cold_surface_dirty() {
    g_fb.assign(12,99);g_fb_dirty=false;
    clear_cold_launch_surface();
    assert(g_fb.size()==12 && std::all_of(g_fb.begin(),g_fb.end(),[](uint8_t v){return v==0;}));
    assert(g_fb_dirty); // An already-uploaded texture from the old game is stale.
}
void reset_input_delivery() {
    s.keys.forget();dispatch_edges.clear();g_current=g_shown=41;
    g_host_paused=false;g_notify_destroyed=false;g_midlet_state=MidletState::Active;
    g_key_states=0;canvas_held.i=0;canvas_latched.i=1<<14;canvas_fields=true;
}
void test_action_or_delivery() {
    // Releasing either alias must not clear the remaining alias's GameCanvas bit.
    for(const auto& pair:std::vector<std::pair<int,int>>{{-1,50},{-5,53}}) {
        const int action=1<<game_key_action(pair.first);
        for(bool keep_first:{false,true}) {
            reset_input_delivery();deliver_codes({pair.first,pair.second});
            assert(dispatch_edges.size()==2 && !dispatch_edges[0].release && !dispatch_edges[1].release);
            assert(g_key_states==action && canvas_held.i==action);
            const int latched=canvas_latched.i;
            assert(latched==((1<<14)|action));
            dispatch_edges.clear();deliver_codes({keep_first?pair.first:pair.second});
            assert(dispatch_edges.size()==1 && dispatch_edges[0].release);
            assert(dispatch_edges[0].code==(keep_first?pair.second:pair.first));
            assert(g_key_states==action && canvas_held.i==action && canvas_latched.i==latched);
            dispatch_edges.clear();deliver_codes({});
            assert(dispatch_edges.size()==1 && dispatch_edges[0].release);
            assert(g_key_states==0 && canvas_held.i==0 && canvas_latched.i==latched);
        }
    }
    // Exact duplicates/zero sources must not generate duplicate Java callbacks.
    reset_input_delivery();deliver_codes({0,-1,-1,50,50,0});
    assert(dispatch_edges.size()==2 && dispatch_edges[0].code==-1 && dispatch_edges[1].code==50);
    const int latched=canvas_latched.i;
    dispatch_edges.clear();deliver_codes({50,-1,50,-1});
    assert(dispatch_edges.empty() && canvas_latched.i==latched);
    deliver_codes({-1,-1});assert(dispatch_edges.size()==1 && dispatch_edges[0].code==50 && dispatch_edges[0].release);
    assert(g_key_states==(1<<1) && canvas_held.i==(1<<1) && canvas_latched.i==latched);
    dispatch_edges.clear();deliver_codes({0});
    assert(dispatch_edges.size()==1 && dispatch_edges[0].code==-1 && dispatch_edges[0].release);
    assert(g_key_states==0 && canvas_held.i==0 && canvas_latched.i==latched);

    reset_input_delivery();deliver_codes({-1,50,-5,53});
    assert(g_key_states==((1<<1)|(1<<8)) && canvas_held.i==g_key_states);
    const int combined_latched=canvas_latched.i;
    deliver_codes({-5,53});
    assert(g_key_states==(1<<8) && canvas_held.i==g_key_states && canvas_latched.i==combined_latched);

    for(int mode=0;mode<3;++mode) {
        reset_input_delivery();deliver_codes({-1,50});
        const int before=canvas_latched.i;
        if(mode==0)g_host_paused=true;
        if(mode==1)g_midlet_state=MidletState::Paused;
        if(mode==2)g_midlet_state=MidletState::Destroyed;
        deliver_codes({-5,53});
        assert(g_key_states==0 && canvas_held.i==0 && canvas_latched.i==before);
    }
    // A non-GameCanvas display has no keyHeld field to dereference.
    reset_input_delivery();canvas_fields=false;canvas_held.i=77;
    deliver_codes({-1});assert(g_key_states==(1<<1) && canvas_held.i==77 && canvas_latched.i==(1<<14));
    reset_input_delivery();
}
void test_release_gate() {
    SceCtrlData pad{};SceTouchData touch{},rear{};
    s.scene=Scene::Library;
    s.rear_touch_enabled=true;
    s.rear_grip_ids[0]=s.rear_grip_ids[1]=0;
    // Non-zero panel origins make raw-coordinate implementations fail visibly.
    s.rear_panel={100,2019,300,1387};
    auto check=[&](bool released) {
        assert(input_released(pad,touch,rear)==released);
        s.gate=true;s.repeat.resets=0;input_sleeps=0;
        assert(gate_turn(pad,touch,rear)==released && s.gate==!released);
        assert(s.repeat.resets==(released?1:0) && input_sleeps==(released?0:1));
    };
    check(true);
    const SceTouchReport center{1,1060,844};
    rear.reportNum=1;rear.report[0]=center;
    assert(rear_buttons(rear)==0);check(true); // Ordinary resting finger is not an input.
    rear.reportNum=4;
    rear.report[1]={2,1000,800};rear.report[2]={3,1100,900};rear.report[3]=center;
    assert(rear_buttons(rear)==0);check(true);

    struct Corner {unsigned x,y;int input;};
    const Corner corners[]={{100,300,host_keymap::ZL},{2019,300,host_keymap::ZR},
        {100,1387,host_keymap::Plus},{2019,1387,host_keymap::R3}};
    uint32_t all=0;rear.reportNum=1;
    for(const auto& corner:corners) {
        rear.report[0]={1,corner.x,corner.y};
        const uint32_t expected=vita_original_controls::bit(corner.input);all|=expected;
        assert(rear_buttons(rear)==expected);check(false);
    }
    rear.reportNum=4;
    for(unsigned i=0;i<4;++i)rear.report[i]={i,corners[i].x,corners[i].y};
    assert(rear_buttons(rear)==all);check(false);
    rear.reportNum=2;rear.report[0]=center;rear.report[1]={2,2019,1387};
    assert(rear_buttons(rear)==vita_original_controls::bit(host_keymap::R3));check(false);
    rear.reportNum=1;rear.report[0]=center;

    // Default auto-keymap disables rear corners so PS Vita hand-grip never injects '7' (code=55) or freezes s.gate.
    s.rear_touch_enabled=false;
    rear.reportNum=1;rear.report[0]={7,100,300};
    assert(rear_buttons(rear)==0);check(true);

    // Even when rear touch is enabled, pre-existing grip IDs latched in Library are ignored until lifted.
    s.rear_touch_enabled=true;
    update_rear_grip(rear,true);
    assert(rear_buttons(rear)==0);check(true);
    rear.reportNum=0;update_rear_grip(rear,false);
    rear.reportNum=1;rear.report[0]={7,100,300};
    assert(rear_buttons(rear)==vita_original_controls::bit(host_keymap::ZL));check(false);
    rear.reportNum=1;rear.report[0]=center;

    // In Scene::Game, holding an un-released button keeps s.gate=true to suppress input leakage,
    // WITHOUT sleeping/continuing over sched_game_work and frame presentation!
    s.scene=Scene::Game;
    pad.buttons=SCE_CTRL_CROSS;
    s.gate=true;s.repeat.resets=0;input_sleeps=0;
    assert(!input_released(pad,touch,rear));
    assert(gate_turn(pad,touch,rear) && s.gate && input_sleeps==0);
    pad.buttons=0;
    assert(gate_turn(pad,touch,rear) && !s.gate && s.repeat.resets==1 && input_sleeps==0);
    s.scene=Scene::Library;

    // Even unmapped physical buttons (START/unknown) and all four analog axes block.
    for(uint32_t button:{SCE_CTRL_CROSS,SCE_CTRL_CIRCLE,SCE_CTRL_SQUARE,SCE_CTRL_LTRIGGER,
            SCE_CTRL_RTRIGGER,SCE_CTRL_SELECT,SCE_CTRL_UP,SCE_CTRL_DOWN,SCE_CTRL_LEFT,
            SCE_CTRL_RIGHT,SCE_CTRL_TRIANGLE,SCE_CTRL_START,uint32_t(1)<<31}) {
        pad.buttons=button;check(false);
    }
    pad.buttons=0;
    for(auto axis:{&SceCtrlData::lx,&SceCtrlData::ly,&SceCtrlData::rx,&SceCtrlData::ry}) {
        for(int value:{0,63,193,255}){pad={};pad.*axis=static_cast<uint8_t>(value);check(false);}
        for(int value:{64,128,192}){pad={};pad.*axis=static_cast<uint8_t>(value);check(true);}
    }
    pad={};touch.reportNum=1;check(false);
    touch.reportNum=0;check(true);
}
void test_library_repeat_wiring() {
    s.scene=Scene::Library;s.chapter.open=s.deletion.open=false;s.focus=host_menu::Focus::Games;
    const int applied=apply_calls;
    struct Navigation {uint32_t button;int direction;};
    for(const auto& nav:std::vector<Navigation>{{SCE_CTRL_UP,-1},{SCE_CTRL_DOWN,1},
            {SCE_CTRL_LTRIGGER,-9},{SCE_CTRL_RTRIGGER,9}}) {
        s.repeat.reset();
        assert(library_repeat_turn(nav.button,nav.button|SCE_CTRL_CROSS,1000)==(nav.button|SCE_CTRL_CROSS));
        assert(s.repeat.direction==nav.direction && s.repeat.next==1300 && !s.repeat.browsing);
        assert(library_repeat_turn(nav.button,0,1299)==0);
        assert(library_repeat_turn(nav.button,0,1300)==nav.button && s.repeat.browsing);
        assert(s.repeat.next==1380 && library_repeat_turn(nav.button,0,1379)==0);
        assert(library_repeat_turn(nav.button,0,1380)==nav.button);
    }
    // Opposites cancel, rather than choosing Up or paging through L+R.
    for(uint32_t opposed:{SCE_CTRL_UP|SCE_CTRL_DOWN,SCE_CTRL_LTRIGGER|SCE_CTRL_RTRIGGER,
            SCE_CTRL_UP|SCE_CTRL_DOWN|SCE_CTRL_RTRIGGER}) {
        s.repeat.reset();assert(library_repeat_turn(opposed,opposed,2000)==0);
        assert(s.repeat.direction==0 && !s.repeat.browsing);
    }
    s.repeat.reset();
    assert(library_repeat_turn(SCE_CTRL_UP|SCE_CTRL_RTRIGGER,SCE_CTRL_UP|SCE_CTRL_RTRIGGER,2000)==SCE_CTRL_UP);
    assert(s.repeat.direction==-1); // Vertical movement takes precedence over page movement.
    assert(library_repeat_turn(SCE_CTRL_DOWN,0,2020)==SCE_CTRL_DOWN && s.repeat.next==2320);
    assert(library_repeat_turn(0,0,2100)==0 && s.repeat.direction==0);
    assert(library_repeat_turn(SCE_CTRL_UP,0,2101)==SCE_CTRL_UP && s.repeat.next==2401);

    // Option rows retain only physical edges: holding a direction cannot repeat
    // an option change or implicitly persist settings via this main-loop block.
    for(auto focus:{host_menu::Focus::Bezel,host_menu::Focus::Filter,host_menu::Focus::Speed,host_menu::Focus::Fps}) {
        s.focus=focus;s.repeat.direction=9;s.repeat.next=1;s.repeat.browsing=true;
        assert(library_repeat_turn(SCE_CTRL_UP,SCE_CTRL_UP,3000)==SCE_CTRL_UP);
        assert(s.repeat.direction==0 && !s.repeat.browsing);
        assert(library_repeat_turn(SCE_CTRL_UP,0,3300)==0);
        assert(library_repeat_turn(SCE_CTRL_UP,0,3380)==0);
        assert(library_repeat_turn(SCE_CTRL_RTRIGGER,SCE_CTRL_RTRIGGER,3400)==SCE_CTRL_RTRIGGER);
        assert(library_repeat_turn(SCE_CTRL_RTRIGGER,0,3700)==0);
        assert(apply_calls==applied);
    }
    // Chapter/deletion modals and other scenes must not consume/reset this repeat.
    s.focus=host_menu::Focus::Games;
    for(int excluded=0;excluded<4;++excluded) {
        s.scene=excluded==2?Scene::Editor:excluded==3?Scene::LegacyImport:Scene::Library;
        s.chapter.open=excluded==0;s.deletion.open=excluded==1;
        s.repeat.direction=9;s.repeat.next=111;s.repeat.browsing=true;
        assert(library_repeat_turn(SCE_CTRL_UP,SCE_CTRL_UP,4000)==SCE_CTRL_UP);
        assert(s.repeat.direction==9 && s.repeat.next==111 && s.repeat.browsing);
    }
    assert(apply_calls==applied);
    s.chapter.open=s.deletion.open=false;s.repeat.reset();
}
void test_resume_fps_window() {
    for(bool paused:{false,true})for(bool overlay:{false,true}) {
        g_midlet_state=MidletState::Active;g_notify_destroyed=false;
        g_host_frozen236=g_host_paused=false;g_game_clock_inherited=false;
        g_main_thread={};g_threads.clear();g_alert_deadline=0;g_alert_remaining=-1;
        host_us=10000000;host_freeze236(true);host_us+=80000000;
        s.editor={true,paused};s.system_overlay=overlay;s.scene=Scene::Editor;s.in_game=true;
        s.gate=s.ui_dirty=g_fb_dirty=false;s.fps_started=1;s.fps_frames=999;
        s.perf_session_id=4321;s.perf_launch_id=12;logged_lines.clear();
        resume_game();
        // A real unfreeze also emits its existing HOSTFREEZE diagnostic.
        assert(logged_lines.size()==(paused||overlay?2u:3u));
        if(!paused&&!overlay)assert(logged_lines.front()=="HOSTFREEZE frozen=0 callbacks=none shifted_deadlines_ms=80000");
        assert(logged_lines[logged_lines.size()-2]==vita_perf::stage_line(4321,12,"resume",host_us));
        assert(logged_lines.back()=="KEYMAP close blocked_until_release=1");
        assert(s.perf_session_id==4321 && s.perf_launch_id==12);
        assert(!s.editor.open && s.scene==Scene::Game && s.gate && s.ui_dirty && g_fb_dirty);
        assert(s.fps_started==host_us && s.fps_frames==0); // Exclude the entire paused wall-time window.
        const bool remain_paused=paused||overlay;
        assert(g_host_frozen236==remain_paused && g_host_paused==remain_paused && audio_paused==remain_paused);
        host_freeze236(false);
    }
    s.system_overlay=false;
}
int main() {
    test_system_events();test_periodic_log_flush();test_clock_epoch();test_recovery_library();test_frozen_snapshot_deadlines();
    test_launch_contract();test_cold_surface_dirty();test_action_or_delivery();test_release_gate();
    test_library_repeat_wiring();test_resume_fps_window();
}
'''


def build_unit():
    vm = (ROOT / "src/j2mevm.cpp").read_text()
    host = (ROOT / "src/vita/vita_host.inc").read_text()
    snapshots = (ROOT / "src/instant_state.inc").read_text()
    controls = (ROOT / "src/vita/original_controls.h").read_text()
    main_loop = function(host, "int main(int,char**) {")
    loop_at = main_loop.index("while(s.running)")
    flush_call = "flush_log_periodically(paint_clock_us());"
    assert main_loop.count(flush_call) == 1, "Expected one periodic flush call"
    assert (loop_at < main_loop.index(flush_call) < main_loop.index("poll_system();")
            < main_loop.index("if(s.system_overlay)")), "Flush must precede the overlay early-continue"
    forced_flush = "flush_log_periodically(paint_clock_us(),true);"
    assert main_loop.count(forced_flush) == 1, "Expected one final forced upload/log drain"
    shutdown_at = main_loop.index("    if(s.in_game)stop_game();")
    assert (shutdown_at < main_loop.index(forced_flush)
            < main_loop.index("log_shutdown();", shutdown_at)), "Final upload/log drain must precede shutdown"
    visibility = function(vm, "static void display_visibility() {")
    target = re.search(r"^\s*(int target=.*;)", visibility, re.MULTILINE).group(1)
    dispatch = function(vm, "static void dispatch_key(int code, bool release) {")
    dispatch_guard = re.search(r"^\s*(if \(!code.*return;)", dispatch, re.MULTILINE).group(1)
    canvas_update = dispatch[dispatch.index("const int action = game_key_action(send);"):
                             dispatch.index("if(release)VMS_PLAT(g_pressed_keys)")]
    launch = function(host, "static bool launch_jar(")
    cold_start = launch.index("        select_screen_sidecar(")
    cold_end = launch.index('        log_line("LAUNCH ', cold_start)
    snippets = {
        "MONOTONIC": function(vm, "static int64_t monotonic_ms() {"),
        "PAINT_CLOCK": function(vm, "static int64_t paint_clock_us() {"),
        "VISIBILITY_TARGET": target,
        "LIFECYCLE_POLL": function(vm, "static void host_lifecycle_poll242(){"),
        "HOST_FREEZE": function(vm, "static void host_freeze236(bool freeze) {"),
        "SAVE_FROZEN": function(snapshots, "static bool save_clock_frozen() {"),
        "SAVE_MS": function(snapshots, "static int64_t save_now_ms() {"),
        "SAVE_US": function(snapshots, "static int64_t save_now_us() {"),
        "SAV_THREAD": function(snapshots, "static SavThread sav_thread("),
        "LIBRARY": function(host, "static void library() {"),
        "SCENES": re.search(r"enum class Scene\s*\{[^}]+\};", host).group(0),
        "LAUNCH_JAR": launch,
        "POLL_SYSTEM": function(host, "static void poll_system() {"),
        "COLD_SURFACE": launch[cold_start:cold_end],
        "PERIODIC_LOG_FLUSH": function(host, "static void flush_log_periodically(int64_t now,bool force=false) {"),
        "GAME_KEY_ACTION": function(vm, "static int game_key_action(int code) {"),
        "DISPATCH_GUARD": dispatch_guard,
        "DISPATCH_CANVAS_UPDATE": canvas_update,
        "DELIVER_CODES": function(host, "static void deliver_codes(std::vector<int> codes) {"),
        "MAPPED_BUTTONS": function(host, "static uint32_t mapped_buttons(const SceCtrlData& pad) {"),
        "UPDATE_REAR_GRIP": function(host, "static void update_rear_grip(const SceTouchData& rear,bool latch_new) {"),
        "REAR_BUTTONS": function(host, "static uint32_t rear_buttons(const SceTouchData& rear) {"),
        "INPUT_RELEASED": function(host, "static bool input_released(const SceCtrlData& pad,"),
        "RELEASE_GATE": function(main_loop, "if(s.gate) {"),
        "CONTROL_BIT": function(controls, "inline uint32_t bit(int input) {"),
        "CONTROL_ANALOG": function(controls, "inline uint32_t analog(unsigned lx,unsigned ly,unsigned rx,unsigned ry) {"),
        "CONTROL_REAR": function(controls, "inline uint32_t rear(int x,int y) {"),
        "LIBRARY_REPEAT": function(main_loop, "if(s.scene==Scene::Library&&!s.chapter.open&&!s.deletion.open&&!s.initial_index.open) {"),
        "RESUME_GAME": function(host, "static void resume_game() {"),
    }
    unit = PRELUDE
    for key, snippet in snippets.items():
        unit = unit.replace("@" + key + "@", snippet)
    if re.search(r"@[A-Z_]+@", unit):
        raise AssertionError("Unexpanded test snippet")
    return unit


def negative_controls(unit):
    """Mutate only generated temporary excerpts, never production sources."""
    cases = [
        ("recovery refs", "static void library() {",
         "VMS_RS(g_current)=VMS_RS(g_shown)=0;VMS_EXEC(g_midlet)=0;VMS_RS(g_display)=0;", ""),
        ("frozen milliseconds", "static int64_t save_now_ms() {",
         "if(VMS_PLAT(g_host_frozen236))return VMS_PLAT(g_host_freeze_started236)/1000;", ""),
        ("frozen microseconds", "static int64_t save_now_us() {",
         "if(VMS_PLAT(g_host_frozen236))return VMS_PLAT(g_host_freeze_started236);", ""),
        ("cold surface dirty", "void clear_cold_launch_surface() {", "VMS_RS(g_fb_dirty)=true;", ""),
        ("flush cadence", "static void flush_log_periodically(int64_t now,bool force=false) {",
         "if(!force&&now-last_flush<1000000)return;", "if(false && !force&&now-last_flush<1000000)return;"),
        ("empty event queue", "static void poll_system() {", "count<pending&&", "count<8&&"),
        ("bounded event queue", "static void poll_system() {",
         "std::min<uint32_t>(app.systemEventNum,8)", "app.systemEventNum"),
        ("failed state output", "static void poll_system() {",
         "_sceAppMgrGetAppState(&app,sizeof(app),1)>=0", "(_sceAppMgrGetAppState(&app,sizeof(app),1),true)"),
        ("failed receive output", "static void poll_system() {",
         "sceAppMgrReceiveSystemEvent(&event)>=0", "(sceAppMgrReceiveSystemEvent(&event),true)"),
        ("overlay edge", "static void poll_system() {", "overlay&&!s.system_overlay", "overlay"),
        ("continue cold fallback", "static bool launch_jar(", "if(load_saved) {", "if(load_saved && false) {"),
        ("GameCanvas alias action OR", "static void deliver_codes(std::vector<int> codes) {",
         "held->i=VMS_PLAT(g_key_states);", "(void)held;"),
        ("rear resting-finger release gate", "static bool input_released(const SceCtrlData& pad,",
         "rear_buttons(rear)==0", "rear.reportNum==0"),
        ("game scene gate never freezes loop", "bool gate_turn(const SceCtrlData& pad,const SceTouchData& touch,const SceTouchData& rear) {",
         "else if(s.scene!=Scene::Game)", "else"),
    ]
    for name, signature, old, new in cases:
        excerpt = function(unit, signature)
        assert excerpt.count(old) == 1, "Missing mutation target: " + name
        yield name, unit.replace(excerpt, excerpt.replace(old, new), 1)


def main():
    unit = build_unit()
    mutations = list(negative_controls(unit))
    with tempfile.TemporaryDirectory(prefix="pijava-vita-lifecycle-") as directory:
        directory = Path(directory)
        (directory / "test.jar").write_bytes(b"fixture")
        source = directory / "test.cpp"

        def compile_unit(contents, vita, name, mutation=False):
            source.write_text(contents)
            binary = directory / name
            command = shlex.split(os.environ.get("CXX", "c++")) + [
                "-std=c++17", "-Wall", "-Wextra", "-Werror", "-O2",
                "-DJ2ME_HOST_VITA=" + str(vita), "-I" + str(ROOT / "src"),
                str(source), "-o", str(binary),
            ]
            if mutation:
                # Removing a decision can intentionally leave its local unused.
                command[1:1] = ["-Wno-unused-variable", "-Wno-unused-but-set-variable"]
            subprocess.run(command, check=True)
            return subprocess.run([str(binary)], timeout=10, cwd=directory,
                                  capture_output=mutation, check=not mutation)

        for vita in (1, 0):
            compile_unit(unit, vita, "test-vita" if vita else "test-shared")
        for index, (name, mutated) in enumerate(mutations):
            result = compile_unit(mutated, 1, "mutation-" + str(index), True)
            assert result.returncode < 0 and b"Assertion" in result.stderr, (
                "Negative control was not rejected by a regression assertion: " + name,
                result.returncode, result.stderr.decode(errors="replace"))
    print("Vita lifecycle PASS: recovery refs/visibility, frozen snapshot deadlines, "
          "steady clock anchor, Vita-only clock policy, direct Continue vs cold/legacy start, "
          "cold surface dirty, periodic/forced upload-log windows and overlay wiring, host launch/stage identity, pending system "
          "events/overlay edges, GameCanvas alias action OR/latches, calibrated rear inputs "
          "and main-loop release gate, original Library repeat/option/modal wiring, resume "
          "FPS window reset; " + str(len(mutations)) + " negative controls rejected")


if __name__ == "__main__":
    main()
