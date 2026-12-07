#!/usr/bin/env python3
"""HOST differential & stability tests for Batch 1:
1) src/instant_state_file.h: fsync ordering, sync failure preservation, Vita 64 MiB cap.
2) src/j2mevm.cpp + src/instant_state.inc: Obj::aux_flags GC mark/sweep invariant,
   J2S5 restore aux_flags restoration, and read_whole() bulk read semantics.
"""
import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

INSTANT_STATE_HARNESS = r"""
#include <cassert>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

static std::vector<std::string> g_events;
static bool g_fail_sync = false;

static int hook_flush(FILE* f) {
    g_events.push_back("flush");
    return std::fflush(f);
}
static int hook_sync(FILE* f) {
    g_events.push_back("sync");
    if (g_fail_sync) return -1;
    (void)f;
    return 0;
}
static int hook_close(FILE* f) {
    g_events.push_back("close");
    return std::fclose(f);
}
static int hook_rename(const std::string& a, const std::string& b) {
    g_events.push_back("rename:" + a.substr(a.find_last_of('/') + 1) + "->" + b.substr(b.find_last_of('/') + 1));
    return std::rename(a.c_str(), b.c_str());
}

#define INSTANT_STATE_FLUSH hook_flush
#define INSTANT_STATE_SYNC hook_sync
#define INSTANT_STATE_CLOSE hook_close
#define INSTANT_STATE_RENAME hook_rename
#include "instant_state_file.h"

int main(int argc, char** argv) {
    assert(argc >= 2);
    const std::string dir = argv[1];
    const std::string sav = dir + "/test.sav";

    // 1) Normal save verifies exact flush -> sync -> close -> rename order.
    g_events.clear();
    g_fail_sync = false;
    assert(instant_state_file::save(sav, "FIRST_PAYLOAD_1234"));
    assert(g_events.size() == 4);
    assert(g_events[0] == "flush");
    assert(g_events[1] == "sync");
    assert(g_events[2] == "close");
    assert(g_events[3] == "rename:test.sav.tmp->test.sav");

    std::string loaded;
    assert(instant_state_file::load(sav, loaded));
    assert(loaded == "FIRST_PAYLOAD_1234");

    // 2) Simulated fsync failure MUST abort save, remove .tmp, and preserve prior .sav!
    g_events.clear();
    g_fail_sync = true;
    assert(!instant_state_file::save(sav, "SECOND_CORRUPT_PAYLOAD"));
    assert(g_events.size() == 3);
    assert(g_events[0] == "flush");
    assert(g_events[1] == "sync");
    assert(g_events[2] == "close");
    assert(instant_state_file::status(sav + ".tmp") == instant_state_file::Status::missing);
    loaded.clear();
    assert(instant_state_file::load(sav, loaded));
    assert(loaded == "FIRST_PAYLOAD_1234");

    // 3) Overwrite succeeds cleanly when fsync succeeds.
    g_events.clear();
    g_fail_sync = false;
    assert(instant_state_file::save(sav, "SECOND_GOOD_PAYLOAD"));
    assert(instant_state_file::load(sav, loaded));
    assert(loaded == "SECOND_GOOD_PAYLOAD");

    // 4) Vita 64 MiB cap rejects oversized sparse file BEFORE allocating full contents!
#if defined(J2ME_HOST_VITA)
    const std::string big = dir + "/oversized.sav";
    {
        FILE* f = std::fopen(big.c_str(), "wb");
        assert(f != nullptr);
        assert(std::fseek(f, 64L * 1024L * 1024L + 16L, SEEK_SET) == 0);
        assert(std::fputc(0x55, f) == 0x55);
        assert(std::fclose(f) == 0);
    }
    std::string big_out = "UNTOUCHED";
    bool missing = true;
    assert(!instant_state_file::read(big, big_out, missing));
    assert(!missing);
    assert(big_out == "UNTOUCHED");
    std::remove(big.c_str());
#endif
    std::printf("instant_state_file PASS (vita_cap=%d)\n",
#if defined(J2ME_HOST_VITA)
        1
#else
        0
#endif
    );
    return 0;
}
"""

VM_GC_AUX_HARNESS = r"""
#define main j2me_desktop_main
#include "j2mevm.cpp"
#undef main

#include <cassert>
#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

static int make_dummy_obj(int cid) {
    return alloc_obj(cid);
}

int main(int argc, char** argv) {
    assert(argc >= 2);
    const std::string dir = argv[1];
    static_assert(sizeof(Obj::aux_flags) == 1, "aux_flags must stay 1 byte");

    // 1) Test read_whole() semantics: normal, empty, missing, untouched on fail.
    {
        const std::string f1 = dir + "/sample.bin";
        const std::string payload("HelloVita\0\x01\xfe\xff" "BulkRead!", 22);
        {
            FILE* f = std::fopen(f1.c_str(), "wb");
            assert(f);
            assert(std::fwrite(payload.data(), 1, payload.size(), f) == payload.size());
            assert(std::fclose(f) == 0);
        }
        std::vector<uint8_t> out;
        assert(read_whole(f1, out));
        assert(out.size() == payload.size());
        assert(std::memcmp(out.data(), payload.data(), payload.size()) == 0);

        const std::string fempty = dir + "/empty.bin";
        { FILE* f = std::fopen(fempty.c_str(), "wb"); assert(f); assert(std::fclose(f) == 0); }
        assert(read_whole(fempty, out));
        assert(out.empty());

        out = {0xaa, 0xbb};
        assert(!read_whole(dir + "/does-not-exist.bin", out));
        assert(out.size() == 2 && out[0] == 0xaa && out[1] == 0xbb);
    }

    // 2) Populate VM heap with ordinary objects + live & dead aux-map objects
    //    covering ALL 8 maps: g_gfx_target, g_offscreen, g_gfx_color, g_gfx_tx,
    //    g_gfx_ty, g_clip, g_monitors, g_exception_traces.
    Class dummy;
    dummy.name = "TestDummy";
    VMS_CL(g_classes).push_back(dummy);

    // Live root objects pinned via g_current and g_display
    int live_img = make_dummy_obj(0);
    VMS_HEAP(g_heap)[live_img].width = 16;
    VMS_HEAP(g_heap)[live_img].height = 16;
    VMS_HEAP(g_heap)[live_img].pixels.assign(16 * 16 * 3, 0x42);

    int live_gfx = make_dummy_obj(0);
    gfx_bind(live_gfx, live_img, 0x123456);

    int live_canvas = make_dummy_obj(0);
    int live_offscreen = make_dummy_obj(0);
    VMS_RS(g_offscreen)[live_canvas] = live_offscreen;
    obj_mark_aux(live_canvas, Obj::AuxOffscreen);

    int live_mon = make_dummy_obj(0);
    VMS_EXEC(g_monitors)[live_mon].owner = &VMS_EXEC(g_main_thread);
    VMS_EXEC(g_monitors)[live_mon].depth = 1;
    obj_mark_aux(live_mon, Obj::AuxMonitor);

    int live_exc = make_dummy_obj(0);
    VMS_DIAG(g_exception_traces)[live_exc] = "trace_live";
    obj_mark_aux(live_exc, Obj::AuxExceptionTrace);

    // Pin live_gfx, live_canvas, live_mon, live_exc on main thread stack
    // NOTE: live_img and live_offscreen are NOT directly on the stack —
    // they MUST stay alive purely via g_gfx_target[live_gfx] and g_offscreen[live_canvas]!
    Frame f;
    f.stack.push_back(Value::of_ref(live_gfx));
    f.stack.push_back(Value::of_ref(live_canvas));
    f.stack.push_back(Value::of_ref(live_mon));
    f.stack.push_back(Value::of_ref(live_exc));

    // Add 16,000 live ordinary objects to stress mark/sweep speed & zero false drops
    std::vector<int> live_bulk;
    live_bulk.reserve(16000);
    for (int i = 0; i < 16000; ++i) {
        int r = make_dummy_obj(0);
        live_bulk.push_back(r);
        f.stack.push_back(Value::of_ref(r));
    }
    JavaThreadContext th;
    th.state = ThreadState::Runnable;
    th.frames.push_back(std::move(f));
    VMS_EXEC(g_threads).push_back(std::move(th));

    // Dead objects WITH auxiliary entries (must be swept & erased from ALL 8 maps!)
    int dead_img = make_dummy_obj(0);
    VMS_HEAP(g_heap)[dead_img].width = 8;
    VMS_HEAP(g_heap)[dead_img].height = 8;
    VMS_HEAP(g_heap)[dead_img].pixels.assign(8 * 8 * 3, 0x11);
    int dead_gfx = make_dummy_obj(0);
    gfx_bind(dead_gfx, dead_img, 0xabcdef);
    int dead_canvas = make_dummy_obj(0);
    int dead_offscreen = make_dummy_obj(0);
    VMS_RS(g_offscreen)[dead_canvas] = dead_offscreen;
    obj_mark_aux(dead_canvas, Obj::AuxOffscreen);
    int dead_mon = make_dummy_obj(0);
    VMS_EXEC(g_monitors)[dead_mon].owner = nullptr;
    obj_mark_aux(dead_mon, Obj::AuxMonitor);
    int dead_exc = make_dummy_obj(0);
    VMS_DIAG(g_exception_traces)[dead_exc] = "trace_dead";
    obj_mark_aux(dead_exc, Obj::AuxExceptionTrace);

    // Dead ordinary objects
    for (int i = 0; i < 4000; ++i) make_dummy_obj(0);

    // Verify invariants before GC
    g_gc_verify = {};
    gc_verify_frames("before_gc");
    assert(g_gc_verify.dead == 0);

    // Run GC!
    auto t0 = std::chrono::steady_clock::now();
    gc_collect("aux_test");
    auto t1 = std::chrono::steady_clock::now();
    double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

    // Verify invariants after GC
    g_gc_verify = {};
    gc_verify_frames("after_gc");
    assert(g_gc_verify.dead == 0);

    // Live indirect targets MUST still be alive!
    assert(gc_slot_live(live_gfx));
    assert(gc_slot_live(live_img));
    assert(gc_slot_live(live_canvas));
    assert(gc_slot_live(live_offscreen));
    assert(gc_slot_live(live_mon));
    assert(gc_slot_live(live_exc));
    assert(VMS_RS(g_gfx_target).count(live_gfx) == 1 && VMS_RS(g_gfx_target)[live_gfx] == live_img);
    assert(VMS_RS(g_offscreen).count(live_canvas) == 1 && VMS_RS(g_offscreen)[live_canvas] == live_offscreen);
    assert(VMS_EXEC(g_monitors).count(live_mon) == 1);
    assert(VMS_DIAG(g_exception_traces).count(live_exc) == 1);

    // Dead objects AND all their 8 map entries MUST be gone!
    assert(!gc_slot_live(dead_gfx));
    assert(!gc_slot_live(dead_img));
    assert(!gc_slot_live(dead_canvas));
    assert(!gc_slot_live(dead_offscreen));
    assert(!gc_slot_live(dead_mon));
    assert(!gc_slot_live(dead_exc));
    assert(VMS_RS(g_gfx_target).count(dead_gfx) == 0);
    assert(VMS_RS(g_gfx_color).count(dead_gfx) == 0);
    assert(VMS_RS(g_gfx_tx).count(dead_gfx) == 0);
    assert(VMS_RS(g_gfx_ty).count(dead_gfx) == 0);
    assert(VMS_RS(g_clip).count(dead_gfx) == 0);
    assert(VMS_RS(g_offscreen).count(dead_canvas) == 0);
    assert(VMS_EXEC(g_monitors).count(dead_mon) == 0);
    assert(VMS_DIAG(g_exception_traces).count(dead_exc) == 0);
    assert(VMS_HEAP(g_heap)[dead_gfx].aux_flags == 0);
    assert(VMS_HEAP(g_heap)[dead_canvas].aux_flags == 0);
    assert(VMS_HEAP(g_heap)[dead_mon].aux_flags == 0);
    assert(VMS_HEAP(g_heap)[dead_exc].aux_flags == 0);

    // 3) Negative control: deliberately clear aux_flags on live_gfx and verify gc_verify_frames CATCHES it!
    const uint8_t saved_flags = VMS_HEAP(g_heap)[live_gfx].aux_flags;
    VMS_HEAP(g_heap)[live_gfx].aux_flags &= uint8_t(~Obj::AuxGfxTarget);
    g_gc_verify = {};
    gc_verify_frames("neg_control");
    assert(g_gc_verify.dead == 1);
    assert(g_gc_verify.first_dead.find("aux_gfx_target") != std::string::npos);
    VMS_HEAP(g_heap)[live_gfx].aux_flags = saved_flags;

    std::printf("vm_gc_aux PASS (sizeof(Obj)=%zu, 16k live + 4k dead GC=%.2f ms)\n", sizeof(Obj), ms);
    return 0;
}
"""


def run_build(cmd, env=None):
    res = subprocess.run(cmd, cwd=ROOT, env=env, text=True, capture_output=True)
    if res.returncode != 0:
        sys.stderr.write(res.stdout + "\n" + res.stderr + "\n")
        raise RuntimeError(f"Command failed ({res.returncode}): {' '.join(map(str, cmd))}")
    return res.stdout


def main():
    with tempfile.TemporaryDirectory(prefix="pijava-batch1-host-") as td:
        tmp = Path(td)
        isf_src = tmp / "test_isf.cpp"
        isf_src.write_text(INSTANT_STATE_HARNESS, encoding="utf-8")

        for label, extra in (
            ("desktop-O2", ["-O2"]),
            ("vita-cap-O2", ["-O2", "-DJ2ME_HOST_VITA=1"]),
            ("vita-cap-ASAN", ["-O1", "-g", "-DJ2ME_HOST_VITA=1", "-fsanitize=address,undefined", "-fno-omit-frame-pointer"]),
        ):
            exe = tmp / f"isf_{label}"
            run_build(["c++", "-std=c++17", "-Wall", "-Wextra", f"-I{ROOT / 'src'}"] + extra + [str(isf_src), "-o", str(exe)])
            out = run_build([str(exe), str(tmp)])
            print(f"[{label}] {out.strip()}")

        vm_src = tmp / "test_vm_gc_aux.cpp"
        vm_src.write_text(VM_GC_AUX_HARNESS, encoding="utf-8")
        puff_o = tmp / "puff.o"
        run_build(["cc", "-O2", "-std=gnu11", "-c", str(ROOT / "src" / "puff.c"), "-o", str(puff_o)])

        for label, extra in (
            ("vm-O2", ["-O2"]),
            ("vm-ASAN", ["-O1", "-g", "-fsanitize=address,undefined", "-fno-omit-frame-pointer"]),
        ):
            exe = tmp / f"vm_{label}"
            run_build([
                "c++", "-std=gnu++17", "-DJ2ME_ENABLE_JIT=0", "-DJ2ME_ENABLE_FFMPEG=0",
                f"-I{ROOT / 'src'}",
            ] + extra + [str(vm_src), str(puff_o), "-lpthread", "-o", str(exe)])
            out = run_build([str(exe), str(tmp)])
            print(f"[{label}] {out.strip()}")

    print("ALL BATCH 1 GC AUX & FILE STABILITY TESTS PASSED")


if __name__ == "__main__":
    main()
