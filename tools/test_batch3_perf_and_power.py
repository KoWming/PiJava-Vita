#!/usr/bin/env python3
"""HOST differential, unit, and ASan+UBSan verification for APP 00.62 (Fix 0 + Batch 3)."""
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def run_cmd(cmd, label):
    r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError(f"{label} failed ({r.returncode}):\nSTDOUT:\n{r.stdout}\nSTDERR:\n{r.stderr}")
    return r.stdout


def test_fix0_power_callback(tmp: Path):
    src = (ROOT / "src/vita/vita_host.inc").read_text(encoding="utf-8")
    code_only = "\n".join(line.split("//", 1)[0] for line in src.splitlines())
    assert "SCE_POWER_CB_AFTER_SYSTEM_RESUME" not in code_only, \
        "0x80 SCE_POWER_CB_AFTER_SYSTEM_RESUME must not be matched in vita_host.inc code!"
    assert "SCE_POWER_CB_SYSTEM_SUSPEND" in code_only and "SCE_POWER_CB_APP_SUSPEND" in code_only
    assert "SCE_POWER_CB_SYSTEM_RESUME" in code_only and "SCE_POWER_CB_APP_RESUME" in code_only
    assert "power_was_suspended" in code_only

    harness = tmp / "power_cb_test.cpp"
    harness.write_text(r'''
#include <cassert>
#include <cstdio>
#include <cstdint>
#include <initializer_list>

constexpr int SCE_POWER_CB_AFTER_SYSTEM_RESUME = 0x00000080;
constexpr int SCE_POWER_CB_BATTERY_ONLINE      = 0x00000100;
constexpr int SCE_POWER_CB_POWER_ONLINE        = 0x00001000;
constexpr int SCE_POWER_CB_SYSTEM_SUSPEND      = 0x00010000;
constexpr int SCE_POWER_CB_SYSTEM_RESUME       = 0x00040000;
constexpr int SCE_POWER_CB_APP_RESUME          = 0x00200000;
constexpr int SCE_POWER_CB_APP_SUSPEND         = 0x00400000;

struct MockState {
    bool in_game = true;
    volatile bool power_suspending = false;
    volatile bool power_resumed = false;
    bool power_was_suspended = false;
    int pauses = 0, drains = 0, clocks = 0;
} s;

static int power_callback(int /*id*/, int /*cnt*/, int powerInfo, void* /*c*/) {
    if (powerInfo & (SCE_POWER_CB_SYSTEM_SUSPEND | SCE_POWER_CB_APP_SUSPEND)) s.power_suspending = true;
    if (powerInfo & (SCE_POWER_CB_SYSTEM_RESUME | SCE_POWER_CB_APP_RESUME)) s.power_resumed = true;
    return 0;
}

static void poll_power() {
    if (s.power_suspending) {
        s.power_suspending = false;
        s.power_was_suspended = true;
        if (s.in_game) ++s.pauses;
        ++s.drains;
    }
    if (s.power_resumed) {
        s.power_resumed = false;
        ++s.clocks;
        if (s.power_was_suspended) {
            s.power_was_suspended = false;
            if (s.in_game) ++s.pauses;
        }
    }
}

int main() {
    // Routine Vita battery callbacks carrying 0x80 must never pause or touch clocks.
    for (int mask : {SCE_POWER_CB_AFTER_SYSTEM_RESUME,
                     SCE_POWER_CB_AFTER_SYSTEM_RESUME | SCE_POWER_CB_BATTERY_ONLINE,
                     SCE_POWER_CB_AFTER_SYSTEM_RESUME | SCE_POWER_CB_POWER_ONLINE | SCE_POWER_CB_BATTERY_ONLINE}) {
        power_callback(0, 0, mask, nullptr);
        poll_power();
        assert(s.pauses == 0 && s.drains == 0 && s.clocks == 0 && !s.power_was_suspended);
    }
    // Resume bit without prior suspend: re-applies clocks, does not force-pause.
    power_callback(0, 0, SCE_POWER_CB_APP_RESUME, nullptr);
    poll_power();
    assert(s.clocks == 1 && s.pauses == 0 && !s.power_was_suspended);
    // Real suspend followed by real resume: pauses on suspend, drains log, restores clocks on resume.
    power_callback(0, 0, SCE_POWER_CB_SYSTEM_SUSPEND, nullptr);
    poll_power();
    assert(s.pauses == 1 && s.drains == 1 && s.power_was_suspended);
    power_callback(0, 0, SCE_POWER_CB_SYSTEM_RESUME, nullptr);
    poll_power();
    assert(s.clocks == 2 && s.pauses == 2 && !s.power_was_suspended);
    std::printf("[fix0-power] PASS (0x80 ignored, spurious resume clock-only, real suspend/resume handled)\n");
    return 0;
}
''', encoding="utf-8")
    exe = tmp / "power_cb_test"
    run_cmd(["c++", "-std=c++17", "-O2", "-fsanitize=address,undefined", str(harness), "-o", str(exe)], "compile fix0")
    print(run_cmd([str(exe)], "run fix0").strip())


def test_vm_gc_and_threaded_interp(tmp: Path, label: str, extra_flags):
    harness = tmp / f"vm_batch3_{label}.cpp"
    harness.write_text(r'''
#define main j2mevm_desktop_main
#include "j2mevm.cpp"
#undef main
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

static void emit_u8(std::vector<uint8_t>& c, uint8_t v) { c.push_back(v); }
static void emit_u16(std::vector<uint8_t>& c, uint16_t v) { c.push_back(uint8_t(v >> 8)); c.push_back(uint8_t(v & 255)); }
static void emit_s16(std::vector<uint8_t>& c, int16_t v) { emit_u16(c, uint16_t(v)); }
static void emit_s32(std::vector<uint8_t>& c, int32_t v) {
    c.push_back(uint8_t((uint32_t(v) >> 24) & 255));
    c.push_back(uint8_t((uint32_t(v) >> 16) & 255));
    c.push_back(uint8_t((uint32_t(v) >> 8) & 255));
    c.push_back(uint8_t(uint32_t(v) & 255));
}

static void test_adaptive_gc() {
    // Populate 16,000 live objects pinned via a root array so gc_last_live = ~16000.
    Class c; c.name = "Batch3GcHolder"; c.init_state = 2;
    const int cid = int(VMS_CL(g_classes).size());
    VMS_CL(g_classes).push_back(c);
    VMS_CL(g_class_index)[c.name] = cid;

    int root_arr = alloc_array("[Ljava/lang/Object;", 16000);
    for (int i = 0; i < 16000; ++i) {
        int obj = alloc_obj(cid);
        VMS_HEAP(g_heap)[size_t(root_arr)].elems.set(size_t(i), Value::of_ref(obj));
    }
    // Pin via class static field so it stays live across gc_collect.
    VMS_CL(g_classes)[size_t(cid)].statics.push_back(Value::of_ref(root_arr));

    gc_collect("seed");
    assert(VMS_HEAP(g_gc_last_live) >= 16000);

    // Reference mode (adaptive OFF): 300 allocations triggers GC at 256.
    g_adaptive_gc_enabled = false;
    r4::state.active = false;
    VMS_HEAP(g_alloc_since) = 0;
    VMS_HEAP(g_array_alloc_since_gc) = 0;
    uint64_t cycles0 = VMS_HEAP(g_gc_cycles);
    for (int i = 0; i < 300; ++i) (void)alloc_obj(cid);
    gc_safepoint(GcPoint::Paint);
    assert(VMS_HEAP(g_gc_cycles) == cycles0 + 1);

    // Adaptive ON: obj_limit = clamp(live/4, 256, 4096) = 4000..4096.
    // 1000 allocations must NOT trigger GC!
    g_adaptive_gc_enabled = true;
    VMS_HEAP(g_alloc_since) = 0;
    VMS_HEAP(g_array_alloc_since_gc) = 0;
    cycles0 = VMS_HEAP(g_gc_cycles);
    for (int i = 0; i < 1000; ++i) (void)alloc_obj(cid);
    gc_safepoint(GcPoint::Paint);
    assert(VMS_HEAP(g_gc_cycles) == cycles0);

    // Reaching 4096 allocations MUST trigger GC!
    for (int i = 0; i < 3100; ++i) (void)alloc_obj(cid);
    gc_safepoint(GcPoint::Paint);
    assert(VMS_HEAP(g_gc_cycles) == cycles0 + 1);

    // Exceeding 8 MiB array allocations MUST trigger GC even with < 4096 objects!
    VMS_HEAP(g_alloc_since) = 0;
    VMS_HEAP(g_array_alloc_since_gc) = 0;
    cycles0 = VMS_HEAP(g_gc_cycles);
    (void)alloc_array("[B", 4u * 1024u * 1024u + 16u);
    gc_safepoint(GcPoint::Paint);
    assert(VMS_HEAP(g_gc_cycles) == cycles0); // 4 MiB < 8 MiB adaptive cap
    (void)alloc_array("[B", 4u * 1024u * 1024u + 16u);
    gc_safepoint(GcPoint::Paint);
    assert(VMS_HEAP(g_gc_cycles) == cycles0 + 1); // > 8 MiB triggers GC

    // R4 active MUST strictly enforce legacy 256 threshold even when adaptive ON.
    r4::state.active = true;
    VMS_HEAP(g_alloc_since) = 0;
    VMS_HEAP(g_array_alloc_since_gc) = 0;
    cycles0 = VMS_HEAP(g_gc_cycles);
    for (int i = 0; i < 260; ++i) (void)alloc_obj(cid);
    gc_safepoint(GcPoint::Paint);
    assert(VMS_HEAP(g_gc_cycles) == cycles0 + 1);
    r4::state.active = false;

    // Clean up pinned static root so later tests start lean.
    VMS_CL(g_classes)[size_t(cid)].statics.clear();
    gc_collect("cleanup");
    gc_verify_frames("batch3_adaptive_gc");
    assert(g_gc_verify.dead == 0);
}

struct InterpRun {
    Value ret;
    int64_t total_ops = 0;
    int32_t field_out = 0;
    int32_t static_out = 0;
    std::vector<int32_t> iarr;
    std::vector<int32_t> sarr;
    std::vector<int32_t> barr;
    std::vector<int32_t> carr;
    std::vector<int32_t> farr;
    int32_t null_slot_ref = -1;
};

static InterpRun run_torture_method(bool ref_mode, bool timing_on, bool fast_float, int loop_iters) {
    g_interpreter_fast3_reference = ref_mode;
    VMS_EXEC(g_timing_on) = timing_on;
    VMS_EXEC(g_fast_float241_enabled) = fast_float;

    Class c;
    c.name = "Batch3InterpTorture";
    c.init_state = 2;
    c.cp.resize(8);
    c.cp[1].tag = 3; c.cp[1].a = 1234567;                // int const
    c.cp[2].tag = 4; c.cp[2].a = f_bits(2.75f);          // float const
    c.cp[3].tag = 5; c.cp[3].l = 0x123456789ABCDEF0LL;   // long const
    c.cp[4].tag = 6; c.cp[4].l = d_bits(-42.625);        // double const
    c.statics.resize(2);
    c.statics[0] = Value::of_i(77);
    c.statics[1] = Value::of_i(0);

    const int cid = int(VMS_CL(g_classes).size());
    VMS_CL(g_classes).push_back(c);

    int obj = alloc_obj(cid);
    VMS_HEAP(g_heap)[size_t(obj)].fields.resize(2);
    VMS_HEAP(g_heap)[size_t(obj)].fields[0] = Value::of_i(19);
    VMS_HEAP(g_heap)[size_t(obj)].fields[1] = Value::of_i(0);

    int ia = alloc_array("[I", 8);
    int sa = alloc_array("[S", 4);
    int ba = alloc_array("[B", 4);
    int ca = alloc_array("[C", 4);
    int fa = alloc_array("[F", 4);
    int oa = alloc_array("[Ljava/lang/Object;", 4);
    VMS_HEAP(g_heap)[size_t(oa)].elems.set(0, Value::of_ref(obj));

    // Build bytecode covering int/long/float/double/conv/stack/array/fields/tableswitch/lookupswitch/loop.
    // Locals: 0=obj, 1=ia, 2=sa, 3=ba, 4=ca, 5=fa, 6=oa, 7=iters, 8=acc(int), 9=i, 10=lacc(long), 12=facc(float)
    std::vector<uint8_t> code;
    std::vector<QuickSite> q;
    auto bind_q = [&](size_t at, int qcid, int slot) {
        if (q.size() <= at) q.resize(at + 1);
        q[at].kind = 1; q[at].a = qcid; q[at].b = slot;
    };

    // acc = 0; i = 0; lacc = ldc2_w #3; facc = ldc #2
    emit_u8(code, 3); emit_u8(code, 54); emit_u8(code, 8);       // iconst_0; istore 8
    emit_u8(code, 3); emit_u8(code, 54); emit_u8(code, 9);       // iconst_0; istore 9
    emit_u8(code, 20); emit_u16(code, 3); emit_u8(code, 55); emit_u8(code, 10); // ldc2_w #3; lstore 10
    emit_u8(code, 18); emit_u8(code, 2); emit_u8(code, 56); emit_u8(code, 12);  // ldc #2; fstore 12

    // Test quickened getfield/putfield/getstatic/putstatic
    emit_u8(code, 42); // aload_0
    size_t gf_pc = code.size(); emit_u8(code, 180); emit_u16(code, 0); bind_q(gf_pc, cid, 0);
    size_t gs_pc = code.size(); emit_u8(code, 178); emit_u16(code, 0); bind_q(gs_pc, cid, 0);
    emit_u8(code, 96); // iadd (19 + 77 = 96)
    emit_u8(code, 89); // dup
    emit_u8(code, 42); emit_u8(code, 95); // aload_0; swap
    size_t pf_pc = code.size(); emit_u8(code, 181); emit_u16(code, 0); bind_q(pf_pc, cid, 1);
    size_t ps_pc = code.size(); emit_u8(code, 179); emit_u16(code, 0); bind_q(ps_pc, cid, 1);

    // Test aastore(null) on oa[0]
    emit_u8(code, 25); emit_u8(code, 6); // aload 6 (oa)
    emit_u8(code, 3);                    // iconst_0
    emit_u8(code, 1);                    // aconst_null
    emit_u8(code, 83);                   // aastore (null -> fast path!)

    // Test bastore/castore/sastore/fastore + arraylength
    emit_u8(code, 25); emit_u8(code, 3); emit_u8(code, 3); emit_u8(code, 17); emit_s16(code, 300); emit_u8(code, 84); // ba[0] = (byte)300 = 44
    emit_u8(code, 25); emit_u8(code, 4); emit_u8(code, 4); emit_u8(code, 16); emit_u8(code, uint8_t(-5)); emit_u8(code, 85); // ca[1] = (char)-5 = 65531
    emit_u8(code, 25); emit_u8(code, 2); emit_u8(code, 5); emit_u8(code, 17); emit_s16(code, -1234); emit_u8(code, 86); // sa[2] = -1234
    emit_u8(code, 25); emit_u8(code, 5); emit_u8(code, 3); emit_u8(code, 12); emit_u8(code, 13); emit_u8(code, 98); emit_u8(code, 81); // fa[0] = 1f+2f = 3f

    // Test long ops (ladd/lmul/lneg/lshl/lshr/lushr/land/lor/lxor/lcmp/dup2) + double/float conversions
    emit_u8(code, 22); emit_u8(code, 10); // lload 10
    emit_u8(code, 92);                    // dup2 (is_long=1 -> dup 1 slot!)
    emit_u8(code, 10);                    // lconst_1
    emit_u8(code, 97);                    // ladd
    emit_u8(code, 117);                   // lneg
    emit_u8(code, 6);                     // iconst_3
    emit_u8(code, 121);                   // lshl
    emit_u8(code, 5);                     // iconst_2
    emit_u8(code, 123);                   // lshr
    emit_u8(code, 4);                     // iconst_1
    emit_u8(code, 125);                   // lushr
    emit_u8(code, 131);                   // lxor with duped lacc -> [res]
    emit_u8(code, 92);                    // dup2 -> [res, res]
    emit_u8(code, 92);                    // dup2 -> [res, res, res]
    emit_u8(code, 148);                   // lcmp -> [res, 0]
    emit_u8(code, 87);                    // pop  -> [res]
    emit_u8(code, 55); emit_u8(code, 10); // lstore 10 -> []

    // Test double/float/int conversions including dconst_0/1, i2d, d2i, d2l, d2f, f2d, f2l, l2f, l2d, i2b, i2c, i2s
    emit_u8(code, 20); emit_u16(code, 4); // ldc2_w #4 (-42.625)
    emit_u8(code, 142);                   // d2i (-42)
    emit_u8(code, 135);                   // i2d
    emit_u8(code, 144);                   // d2f
    emit_u8(code, 141);                   // f2d
    emit_u8(code, 143);                   // d2l
    emit_u8(code, 137);                   // l2f
    emit_u8(code, 139);                   // f2i
    emit_u8(code, 145);                   // i2b
    emit_u8(code, 146);                   // i2c
    emit_u8(code, 147);                   // i2s
    emit_u8(code, 21); emit_u8(code, 8); emit_u8(code, 96); emit_u8(code, 54); emit_u8(code, 8);

    // Main loop: while (i < iters) { tableswitch(i & 3) + lookupswitch(i & 7) + ia[i & 7] = acc; i++; }
    size_t loop_head = code.size();
    emit_u8(code, 21); emit_u8(code, 9);  // iload 9 (i)
    emit_u8(code, 21); emit_u8(code, 7);  // iload 7 (iters)
    size_t loop_exit_j = code.size();
    emit_u8(code, 162); emit_s16(code, 0); // if_icmpge loop_end (patched later)

    // tableswitch on (i & 3): low=0, high=2, default handles 3
    emit_u8(code, 21); emit_u8(code, 9); emit_u8(code, 6); emit_u8(code, 126); // i & 3
    size_t ts_pc = code.size();
    emit_u8(code, 170);
    while (code.size() % 4 != 0) emit_u8(code, 0);
    size_t ts_def = code.size(); emit_s32(code, 0);
    emit_s32(code, 0); emit_s32(code, 2);
    size_t ts_t0 = code.size(); emit_s32(code, 0);
    size_t ts_t1 = code.size(); emit_s32(code, 0);
    size_t ts_t2 = code.size(); emit_s32(code, 0);

    size_t case0 = code.size();
    emit_u8(code, 21); emit_u8(code, 8); emit_u8(code, 16); emit_u8(code, 7); emit_u8(code, 96); emit_u8(code, 54); emit_u8(code, 8);
    size_t g0 = code.size(); emit_u8(code, 167); emit_s16(code, 0);

    size_t case1 = code.size();
    emit_u8(code, 21); emit_u8(code, 8); emit_u8(code, 16); emit_u8(code, 13); emit_u8(code, 130); emit_u8(code, 54); emit_u8(code, 8);
    size_t g1 = code.size(); emit_u8(code, 167); emit_s16(code, 0);

    size_t case2 = code.size();
    emit_u8(code, 21); emit_u8(code, 8); emit_u8(code, 16); emit_u8(code, 5); emit_u8(code, 104); emit_u8(code, 54); emit_u8(code, 8);
    size_t g2 = code.size(); emit_u8(code, 167); emit_s16(code, 0);

    size_t cased = code.size();
    emit_u8(code, 21); emit_u8(code, 8); emit_u8(code, 4); emit_u8(code, 100); emit_u8(code, 54); emit_u8(code, 8);

    size_t after_ts = code.size();
    auto patch_s32 = [&](size_t pos, int32_t v) {
        code[pos] = uint8_t((uint32_t(v) >> 24) & 255); code[pos+1] = uint8_t((uint32_t(v) >> 16) & 255);
        code[pos+2] = uint8_t((uint32_t(v) >> 8) & 255); code[pos+3] = uint8_t(uint32_t(v) & 255);
    };
    auto patch_s16 = [&](size_t pos, int16_t v) {
        code[pos] = uint8_t((uint16_t(v) >> 8) & 255); code[pos+1] = uint8_t(uint16_t(v) & 255);
    };
    patch_s32(ts_def, int32_t(cased - ts_pc));
    patch_s32(ts_t0, int32_t(case0 - ts_pc));
    patch_s32(ts_t1, int32_t(case1 - ts_pc));
    patch_s32(ts_t2, int32_t(case2 - ts_pc));
    patch_s16(g0 + 1, int16_t(after_ts - g0));
    patch_s16(g1 + 1, int16_t(after_ts - g1));
    patch_s16(g2 + 1, int16_t(after_ts - g2));

    // lookupswitch on (i & 7): match 1 -> +11, match 5 -> +29, default -> +1
    emit_u8(code, 21); emit_u8(code, 9); emit_u8(code, 16); emit_u8(code, 7); emit_u8(code, 126);
    size_t ls_pc = code.size();
    emit_u8(code, 171);
    while (code.size() % 4 != 0) emit_u8(code, 0);
    size_t ls_def = code.size(); emit_s32(code, 0);
    emit_s32(code, 2);
    emit_s32(code, 1); size_t ls_o1 = code.size(); emit_s32(code, 0);
    emit_s32(code, 5); size_t ls_o5 = code.size(); emit_s32(code, 0);
    size_t l1 = code.size(); emit_u8(code, 16); emit_u8(code, 11); size_t lg1 = code.size(); emit_u8(code, 167); emit_s16(code, 0);
    size_t l5 = code.size(); emit_u8(code, 16); emit_u8(code, 29); size_t lg5 = code.size(); emit_u8(code, 167); emit_s16(code, 0);
    size_t ld = code.size(); emit_u8(code, 4);
    size_t after_ls = code.size();
    patch_s32(ls_def, int32_t(ld - ls_pc));
    patch_s32(ls_o1, int32_t(l1 - ls_pc));
    patch_s32(ls_o5, int32_t(l5 - ls_pc));
    patch_s16(lg1 + 1, int16_t(after_ls - lg1));
    patch_s16(lg5 + 1, int16_t(after_ls - lg5));
    emit_u8(code, 21); emit_u8(code, 8); emit_u8(code, 96); emit_u8(code, 54); emit_u8(code, 8);

    // ia[i & 7] = acc; facc = facc * 1.0001f + float(acc & 15)
    emit_u8(code, 43); // aload_1 (ia)
    emit_u8(code, 21); emit_u8(code, 9); emit_u8(code, 16); emit_u8(code, 7); emit_u8(code, 126);
    emit_u8(code, 21); emit_u8(code, 8);
    emit_u8(code, 79); // iastore
    emit_u8(code, 23); emit_u8(code, 12); // fload 12
    emit_u8(code, 21); emit_u8(code, 8); emit_u8(code, 16); emit_u8(code, 15); emit_u8(code, 126); emit_u8(code, 134); // i2f
    emit_u8(code, 98); // fadd
    emit_u8(code, 56); emit_u8(code, 12); // fstore 12

    // i++ ; goto loop_head
    emit_u8(code, 132); emit_u8(code, 9); emit_u8(code, 1);
    size_t back_j = code.size();
    emit_u8(code, 167); emit_s16(code, int16_t(int(loop_head) - int(back_j)));

    size_t loop_end = code.size();
    patch_s16(loop_exit_j + 1, int16_t(loop_end - loop_exit_j));

    // Return acc ^ f2i(facc) ^ l2i(lacc) ^ ia.length
    emit_u8(code, 21); emit_u8(code, 8);
    emit_u8(code, 23); emit_u8(code, 12); emit_u8(code, 139); emit_u8(code, 130);
    emit_u8(code, 22); emit_u8(code, 10); emit_u8(code, 136); emit_u8(code, 130);
    emit_u8(code, 43); emit_u8(code, 190); emit_u8(code, 130); // arraylength; ixor
    emit_u8(code, 172); // ireturn

    Method m;
    m.class_id = cid;
    m.name = "torture";
    m.desc = "()I";
    m.max_locals = 16;
    m.max_stack = 16;
    m.code = std::move(code);
    q.resize(m.code.size());
    m.quick = std::move(q);

    uint64_t ops0 = VMS_EXEC(g_fast_ops) + VMS_EXEC(g_slow_ops);
    std::vector<Value> args = {
        Value::of_ref(obj), Value::of_ref(ia), Value::of_ref(sa),
        Value::of_ref(ba), Value::of_ref(ca), Value::of_ref(fa),
        Value::of_ref(oa), Value::of_i(loop_iters)
    };
    Value ret = run(&m, args);
    uint64_t ops1 = VMS_EXEC(g_fast_ops) + VMS_EXEC(g_slow_ops);

    InterpRun out;
    out.ret = ret;
    out.total_ops = int64_t(ops1 - ops0);
    out.field_out = VMS_HEAP(g_heap)[size_t(obj)].fields[1].i;
    out.static_out = VMS_CL(g_classes)[size_t(cid)].statics[1].i;
    for (size_t i = 0; i < 8; ++i) out.iarr.push_back(VMS_HEAP(g_heap)[size_t(ia)].elems.get(i).i);
    for (size_t i = 0; i < 4; ++i) {
        out.sarr.push_back(VMS_HEAP(g_heap)[size_t(sa)].elems.get(i).i);
        out.barr.push_back(VMS_HEAP(g_heap)[size_t(ba)].elems.get(i).i);
        out.carr.push_back(VMS_HEAP(g_heap)[size_t(ca)].elems.get(i).i);
        out.farr.push_back(VMS_HEAP(g_heap)[size_t(fa)].elems.get(i).i);
    }
    out.null_slot_ref = VMS_HEAP(g_heap)[size_t(oa)].elems.get(0).ref;
    return out;
}

int main() {
    test_adaptive_gc();
    for (bool timing : {false, true}) {
        for (bool ff : {true, false}) {
            auto ref = run_torture_method(true, timing, ff, 500);
            auto thd = run_torture_method(false, timing, ff, 500);
            assert(ref.ret.i == thd.ret.i);
            assert(ref.total_ops == thd.total_ops);
            assert(ref.field_out == thd.field_out && ref.field_out == 96);
            assert(ref.static_out == thd.static_out && ref.static_out == 96);
            assert(ref.iarr == thd.iarr);
            assert(ref.sarr == thd.sarr);
            assert(ref.barr == thd.barr);
            assert(ref.carr == thd.carr);
            assert(ref.farr == thd.farr);
            assert(ref.null_slot_ref == 0 && thd.null_slot_ref == 0);
        }
    }
    // Microbench on HOST (informational only; not hardware FPS).
    auto t0 = std::chrono::steady_clock::now();
    auto r1 = run_torture_method(true, false, true, 50000);
    auto t1 = std::chrono::steady_clock::now();
    auto r2 = run_torture_method(false, false, true, 50000);
    auto t2 = std::chrono::steady_clock::now();
    assert(r1.ret.i == r2.ret.i && r1.total_ops == r2.total_ops);
    double ref_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    double thd_ms = std::chrono::duration<double, std::milli>(t2 - t1).count();
    std::printf("[vm-batch3] PASS (adaptive_gc + threaded_interp exact across 4 modes, ret=0x%08x, ops=%lld, HOST ref=%.2fms thd=%.2fms %.2fx)\n",
                uint32_t(r2.ret.i), (long long)r2.total_ops, ref_ms, thd_ms, ref_ms / std::max(0.01, thd_ms));
    return 0;
}
''', encoding="utf-8")
    puff_obj = tmp / f"puff_{label}.o"
    run_cmd(["cc", "-std=gnu11", *extra_flags, "-c", "src/puff.c", "-o", str(puff_obj)], f"compile puff_{label}")
    exe = tmp / f"vm_batch3_{label}"
    run_cmd(["c++", "-std=c++17", "-Isrc", *extra_flags, str(harness), str(puff_obj), "-o", str(exe)],
            f"compile vm_batch3_{label}")
    print(run_cmd([str(exe)], f"run vm_batch3_{label}").strip(), flush=True)


def test_m3g_direct_write(tmp: Path):
    import os
    sys.path.insert(0, str(ROOT / "tools"))
    import test_m3g_a2_backup as a2test

    stage = tmp / "m3g_direct_stage"
    stage.mkdir(parents=True, exist_ok=True)
    scene_list = a2test.cases()
    a2test.stage_inputs(stage, scene_list)

    adapter = r'''
static void direct_case(Writer& out, const std::string& name, const Meta& m,
                        int gfxCid, int app, int texCoordsRef, int vb, int poolRef) {
    const char* env_direct = std::getenv("BATCH3_DIRECT");
    const char* env_plain = std::getenv("BATCH3_PLAIN");
    const bool use_direct = !(env_direct && std::strcmp(env_direct, "0") == 0);
    m3g_float_rounding::plain = !(env_plain && std::strcmp(env_plain, "0") == 0);
    m3g_row240::m3g_half_fused::direct_write_reference = !use_direct;

    auto& policy = m3g_submesh242::backup_policy;
    policy.packed = true;
    policy.tight_reuse = true;
    policy.observing = true;
    const uint64_t prev_dh = m3g_row240::m3g_half_fused::direct_halves;
    const uint64_t prev_rb = policy.rollbacks;

    bool accepted = m3g_submesh242::raster(triCid, gfx, app, texCoordsRef, vb,
        &arr(poolRef), m.triCount, m.hasTexture != 0, m.perspective != 0,
        m.units, m.defColor);
    bool canaries = true;
    for (const auto& o : g_heap) {
        if (o.is_array && !o.elems.canaries()) canaries = false;
    }
    write_snapshot(out, gfx, gfxCid, m.units, accepted, canaries);
    for (int i = 0; i < 4; ++i) out.u(0);
    std::cout << "BATCH3 " << name
        << " accepted=" << int(accepted)
        << " canaries=" << int(canaries)
        << " direct_halves=" << (m3g_row240::m3g_half_fused::direct_halves - prev_dh)
        << " rollbacks=" << (policy.rollbacks - prev_rb) << '\n';
}
'''
    main_anchor = "int main(int argc, char** argv) {"
    call_anchor = "        bool accepted = m3g_submesh242::raster(triCid, gfx, app, texCoordsRef, vb, &arr(poolRef), m.triCount,"
    text = a2test.replace_one(a2test.gate.CPP.read_text(), main_anchor, adapter + "\n" + main_anchor)
    text = a2test.replace_one(text, call_anchor,
        "        direct_case(out, name, m, gfxCid, app, texCoordsRef, vb, poolRef);\n"
        "        continue;\n" + call_anchor)
    end_anchor = '<< " commit_slots=" << m3g_row240::m3g_half_fused::commit_slots << "\\n";\n    return 0;\n}'
    text = a2test.replace_one(text, end_anchor,
        '<< " commit_slots=" << m3g_row240::m3g_half_fused::commit_slots << "\\n";\n'
        "    m3g_row240::m3g_half_fused::release_scratch();\n"
        "    m3g_a2_backup::release_pool();\n"
        "    return 0;\n}")
    (stage / "a2direct.cpp").write_text(text, encoding="utf-8")

    for label, flags in (
        ("O2", ["-O2", "-fno-fast-math", "-ffp-contract=off"]),
        ("ASAN", ["-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-fno-omit-frame-pointer", "-fno-pie", "-no-pie"]),
    ):
        exe = stage / f"a2direct_{label}"
        run_cmd(["g++", "-std=c++17", *flags, "-Isrc", str(stage / "a2direct.cpp"), "-o", str(exe)],
                f"compile a2direct_{label}")
        for plain in ("1", "0"):
            env_st = os.environ.copy()
            env_st.update(BATCH3_DIRECT="0", BATCH3_PLAIN=plain, J2ME_M3G_HALF_FUSED="1",
                          ASAN_OPTIONS="detect_leaks=0:abort_on_error=1")
            out_st = subprocess.run([str(exe), str(stage / "inputs.bin"), str(stage / "staged.bin")],
                                    cwd=stage, env=env_st, capture_output=True, text=True, check=True).stdout
            env_dr = os.environ.copy()
            env_dr.update(BATCH3_DIRECT="1", BATCH3_PLAIN=plain, J2ME_M3G_HALF_FUSED="1",
                          ASAN_OPTIONS="detect_leaks=0:abort_on_error=1")
            out_dr = subprocess.run([str(exe), str(stage / "inputs.bin"), str(stage / "direct.bin")],
                                    cwd=stage, env=env_dr, capture_output=True, text=True, check=True).stdout
            st_bytes = (stage / "staged.bin").read_bytes()
            dr_bytes = (stage / "direct.bin").read_bytes()
            if st_bytes != dr_bytes:
                raise RuntimeError(f"m3g-direct-{label} plain={plain}: binary snapshot differs from staged reference!")
            dh = sum(int(dict(x.split("=") for x in l.split()[2:])["direct_halves"])
                     for l in out_dr.splitlines() if l.startswith("BATCH3 "))
            rb = sum(int(dict(x.split("=") for x in l.split()[2:])["rollbacks"])
                     for l in out_dr.splitlines() if l.startswith("BATCH3 "))
            st_dh = sum(int(dict(x.split("=") for x in l.split()[2:])["direct_halves"])
                        for l in out_st.splitlines() if l.startswith("BATCH3 "))
            assert st_dh == 0 and dh > 0 and rb > 0, (st_dh, dh, rb)
            print(f"[m3g-direct-{label} plain={plain}] PASS (13 scenes EXACT byte-identical snapshot, direct_halves={dh}, rollbacks={rb})")


def main():
    with tempfile.TemporaryDirectory(prefix="pijava-batch3-host-") as td:
        tmp = Path(td)
        test_fix0_power_callback(tmp)
        test_vm_gc_and_threaded_interp(tmp, "O2", ["-O2"])
        test_vm_gc_and_threaded_interp(tmp, "ASAN", ["-O1", "-g", "-fsanitize=address,undefined", "-fno-omit-frame-pointer"])
        test_m3g_direct_write(tmp)
    print("ALL BATCH 3 HOST SUITES PASSED")


if __name__ == "__main__":
    main()
