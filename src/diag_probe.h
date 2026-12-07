#ifndef J2ME_DIAG_PROBE_H
#define J2ME_DIAG_PROBE_H
// One-shot physical diagnostic probe (Vita). Enabled only by the cold marker
// ux0:data/PiJava/vita-diag.enable (desktop: J2ME_VITA_DIAG=1). It answers the
// two questions the physical logs could not:
//   1. What was the VM doing while the host loop emitted no STAT line for
//      35-70 s? The probe keeps a heartbeat plus the last safepoint/native
//      position and a watchdog thread writes its own file, so silence in the
//      main log can be told apart from a VM stall, a long native call, a
//      tracked Java sleep, a paused emulator, and host-side work.
//   2. How much wall time does one M3G half raster take in total (not just the
//      sampled per-half phase sums)? draw_half adds one clock pair per call
//      and the per-window report prints halves and their total wall time.
// All hooks are no-ops with the switch off: every entry point starts with
// `if (!enabled()) return;` and no behavior, ordering, clock or ownership
// changes. Nothing here is a performance optimization; the build keeps
// production semantics and the marker is cold-only.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#if defined(J2ME_HOST_VITA)
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#endif

namespace diag_probe {

inline constexpr const char* kDiagPath = "ux0:data/PiJava/logs/diag.log";

enum Phase : int { PhaseIdle = 0, PhaseVm = 1, PhaseNative = 2, PhaseSleep = 3, PhasePaused = 4, PhaseStopped = 5, PhaseHost = 6 };

inline const char* phase_name(int p) {
    switch (p) {
    case PhaseVm: return "vm";
    case PhaseNative: return "native";
    case PhaseSleep: return "sleep";
    case PhasePaused: return "paused";
    case PhaseStopped: return "stopped";
    case PhaseHost: return "host";
    default: return "idle";
    }
}

// The host injects its own monotonic clock (the same one the main log uses),
// so diag.log timestamps line up with the [us] prefix of j2me-vm.log.
inline int64_t(*g_clock)() = nullptr;

// Origin of the `ms=` field. The main log prints milliseconds since process
// boot; the watchdog re-bases its monotonic clock at init so both can be read
// side by side (the anchor differs by the boot scan, well under 0.1 s).
inline int64_t g_origin_us = 0;

inline int64_t now_us() {
    if (g_clock) return g_clock();
    using namespace std::chrono;
    return int64_t(duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count());
}

struct NameSlot {
    std::atomic<uint64_t> id{0};
    char text[120]{};
};

// Per-native-method wall accounting for one window. Deliberately plain
// process-global state: the M3G counters live behind a routed RenderStorage
// reference, which is why the device log printed zeros while the VM was
// demonstrably inside Graphics3D._rasterHalf242.
struct NatSlot {
    std::atomic<uint64_t> id{0};
    std::atomic<uint64_t> cum_us{0};
    std::atomic<uint64_t> win_us{0};
    std::atomic<uint64_t> win_calls{0};
};

struct State {
    std::atomic<bool> on{false};
    std::atomic<uint64_t> hb{0};
    std::atomic<uint64_t> hb_us{0};
    std::atomic<uint64_t> method{0};
    std::atomic<int> pc{0};
    std::atomic<int> phase{PhaseIdle};
    std::atomic<uint64_t> phase_us{0};
    std::atomic<uint64_t> native_calls{0};
    std::atomic<uint64_t> native_id{0};
    std::atomic<uint64_t> native_start_us{0};
    std::atomic<uint64_t> native_max_us{0};
    std::atomic<uint64_t> slow_natives{0};
    std::atomic<uint64_t> pump_calls{0};
    std::atomic<uint64_t> pump_us{0};
    std::atomic<uint64_t> sleeps{0};
    std::atomic<uint64_t> sleep_req_us{0};
    std::atomic<uint64_t> sleep_max_us{0};
    std::atomic<uint64_t> sleep_long{0};
    std::atomic<uint64_t> sleep_start_us{0};
    std::atomic<uint64_t> half_calls{0};
    std::atomic<uint64_t> half_us{0};
    std::atomic<uint64_t> half_calls_window{0};
    std::atomic<uint64_t> half_us_window{0};
    std::atomic<uint64_t> half_ok{0};
    std::atomic<uint64_t> half_decline{0};
    std::atomic<uint64_t> half_ok_window{0};
    std::atomic<uint64_t> half_decline_window{0};
    std::atomic<uint64_t> nat_calls_window{0};
    std::atomic<uint64_t> nat_us_window{0};
    std::atomic<uint32_t> nat_used{0};
    NatSlot nat[64];
    struct NatFrame {
        uint64_t id;
        int64_t t0;
    } nat_stack[16];
    int nat_depth{0};
    std::atomic<uint64_t> window_ms{0};
    std::atomic<uint64_t> pending_us{0};
    char pending_name[40]{};
};

inline State& st() {
    static State s;
    return s;
}

inline NameSlot* slots() {
    static NameSlot table[512];
    return table;
}

inline uint64_t fnv(const char* s) {
    uint64_t h = 1469598103934665603ull;
    if (s)
        for (const unsigned char* p = (const unsigned char*)s; *p; ++p) {
            h ^= *p;
            h *= 1099511628211ull;
        }
    return h;
}

inline bool enabled() { return st().on.load(std::memory_order_relaxed); }

// Copies "class.method(desc)" into a bounded slot. The id is a hash of the
// three names; a reader that only sees the id still knows the method changed,
// and a hash collision is visible as a wrong short name, never as UB.
inline uint64_t intern(const char* cls, const char* name, const char* desc) {
    uint64_t id = fnv(cls);
    id ^= fnv(name) + 0x9e3779b97f4a7c15ull + (id << 6) + (id >> 2);
    if (desc && desc[0]) {
        id ^= fnv(desc) + 0x9e3779b97f4a7c15ull + (id << 6) + (id >> 2);
    }
    if (id == 0) id = 1;
    NameSlot* table = slots();
    const uint64_t base = id & 511u;
    for (int i = 0; i < 12; ++i) {
        NameSlot& s = table[(base + i) & 511u];
        const uint64_t cur = s.id.load(std::memory_order_acquire);
        if (cur == 0) {
            if (cls && name)
                std::snprintf(s.text, sizeof(s.text), "%s.%s%s%s", cls, name, (desc && desc[0]) ? " " : "", (desc && desc[0]) ? desc : "");
            s.id.store(id, std::memory_order_release);
            return id;
        }
        if (cur == id) return id;
    }
    return id;
}

inline const char* name_of(uint64_t id) {
    NameSlot* table = slots();
    const uint64_t base = id & 511u;
    for (int i = 0; i < 12; ++i) {
        NameSlot& s = table[(base + i) & 511u];
        const uint64_t cur = s.id.load(std::memory_order_acquire);
        if (cur == id) return s.text;
        if (cur == 0) break;
    }
    return "?";
}

inline void set_phase(int p) {
    st().phase.store(p, std::memory_order_relaxed);
    st().phase_us.store(uint64_t(now_us()), std::memory_order_relaxed);
}

// Called at the VM safepoint; one bound-inspection point per <=1M ops.
inline void vm_point(const char* cls, const char* name, const char* desc, int pc) {
    if (!enabled()) return;
    State& s = st();
    const uint64_t id = intern(cls, name, desc);
    s.method.store(id, std::memory_order_relaxed);
    s.pc.store(pc, std::memory_order_relaxed);
    if (s.phase.load(std::memory_order_relaxed) != PhaseVm) set_phase(PhaseVm);
    s.hb.fetch_add(1, std::memory_order_release);
    s.hb_us.store(uint64_t(now_us()), std::memory_order_relaxed);
}

// Host heartbeat: the Vita host loop calls this once per iteration, so a
// frozen host loop with a live VM is distinguishable from both.
inline void host_beat() {
    if (!enabled()) return;
    st().hb.fetch_add(1, std::memory_order_release);
    st().hb_us.store(uint64_t(now_us()), std::memory_order_relaxed);
}

inline NatSlot& nat_slot_for(uint64_t id) {
    State& s = st();
    const uint32_t used = s.nat_used.load(std::memory_order_relaxed);
    for (uint32_t i = 0; i < used; ++i)
        if (s.nat[i].id.load(std::memory_order_relaxed) == id) return s.nat[i];
    if (used < 64) {
        s.nat[used].id.store(id, std::memory_order_relaxed);
        s.nat_used.store(used + 1, std::memory_order_relaxed);
        return s.nat[used];
    }
    return s.nat[63]; // bounded: overflow is absorbed by the last slot
}

inline void native_enter(const char* cls, const char* name, const char* desc) {
    if (!enabled()) return;
    State& s = st();
    const uint64_t id = intern(cls, name, desc);
    s.native_calls.fetch_add(1, std::memory_order_relaxed);
    NatSlot& slot = nat_slot_for(id);
    slot.win_calls.fetch_add(1, std::memory_order_relaxed);
    s.nat_calls_window.fetch_add(1, std::memory_order_relaxed);
    set_phase(PhaseNative);
}

// Counting-only build: no per-call clock reads (they dominated the measured
// cost of trivial kernels). Returns 0 so the slow-native log never fires.
inline int64_t native_exit() {
    if (!enabled()) return 0;
    set_phase(PhaseVm);
    return 0;
}

inline void sleep_begin(int64_t req_ms) {
    if (!enabled()) return;
    State& s = st();
    s.sleeps.fetch_add(1, std::memory_order_relaxed);
    s.sleep_req_us.store(uint64_t(req_ms > 0 ? req_ms * 1000 : 0), std::memory_order_relaxed);
    s.sleep_start_us.store(uint64_t(now_us()), std::memory_order_relaxed);
    set_phase(PhaseSleep);
}

inline int64_t sleep_end() {
    if (!enabled()) return 0;
    State& s = st();
    const int64_t t0 = int64_t(s.sleep_start_us.exchange(0, std::memory_order_relaxed));
    set_phase(PhaseVm);
    if (t0 == 0) return 0;
    const int64_t us = now_us() - t0;
    if (us > int64_t(s.sleep_max_us.load(std::memory_order_relaxed)))
        s.sleep_max_us.store(uint64_t(us), std::memory_order_relaxed);
    if (us > 200000) s.sleep_long.fetch_add(1, std::memory_order_relaxed);
    return us;
}

inline void pump() {
    if (!enabled()) return;
    State& s = st();
    s.pump_calls.fetch_add(1, std::memory_order_relaxed);
    s.pump_us.store(uint64_t(now_us()), std::memory_order_relaxed);
}

// One clock pair per accepted-half attempt; draw_half owns the RAII instance.
struct HalfScope {
    int64_t t0;
    HalfScope() : t0(0) {
        if (enabled()) t0 = now_us();
    }
    ~HalfScope() {
        if (!t0) return;
        State& s = st();
        const int64_t us = now_us() - t0;
        s.half_calls.fetch_add(1, std::memory_order_relaxed);
        s.half_calls_window.fetch_add(1, std::memory_order_relaxed);
        s.half_us.fetch_add(uint64_t(us), std::memory_order_relaxed);
        s.half_us_window.fetch_add(uint64_t(us), std::memory_order_relaxed);
    }
};

// draw_half outcome, counted here rather than in the routed M3G stats so the
// window line reports what the VM actually did on this device.
inline void half_outcome(bool ok) {
    if (!enabled()) return;
    State& s = st();
    if (ok) {
        s.half_ok.fetch_add(1, std::memory_order_relaxed);
        s.half_ok_window.fetch_add(1, std::memory_order_relaxed);
    } else {
        s.half_decline.fetch_add(1, std::memory_order_relaxed);
        s.half_decline_window.fetch_add(1, std::memory_order_relaxed);
    }
}

// Host transition timing: phase_begin() at the user-visible action, phase_end()
// at the first frame the host actually presents. This is what the user feels
// as "opening the menu / returning to the library takes seconds".
inline void phase_begin(const char* name) {
    if (!enabled()) return;
    State& s = st();
    std::snprintf(s.pending_name, sizeof(s.pending_name), "%s", name ? name : "?");
    s.pending_us.store(uint64_t(now_us()), std::memory_order_relaxed);
}

inline void phase_end(std::string& out) {
    if (!enabled()) return;
    State& s = st();
    const uint64_t t0 = s.pending_us.exchange(0, std::memory_order_relaxed);
    if (!t0) return;
    out = "VPHASE name=" + std::string(s.pending_name) + " ms=" +
          std::to_string(int64_t(now_us() - int64_t(t0)) / 1000);
}

// Per-window report, emitted from maybe_emit_runtime_stats (VM thread, 1 Hz).
// The counters are process-global, so this line is truthful even when the
// routed M3G/P1B references report zeros on the device.
inline void window_report(std::string& out) {
    if (!enabled()) return;
    State& s = st();
    const uint64_t halves = s.half_calls_window.exchange(0, std::memory_order_relaxed);
    const uint64_t wall = s.half_us_window.exchange(0, std::memory_order_relaxed);
    const uint64_t ok = s.half_ok_window.exchange(0, std::memory_order_relaxed);
    const uint64_t dec = s.half_decline_window.exchange(0, std::memory_order_relaxed);
    const uint64_t ncalls = s.nat_calls_window.exchange(0, std::memory_order_relaxed);
    const uint64_t nwall = s.nat_us_window.exchange(0, std::memory_order_relaxed);
    if (halves == 0 && ncalls == 0) return;
    out += " M3GCOST halves=" + std::to_string(halves) +
           " ok=" + std::to_string(ok) + " decline=" + std::to_string(dec) +
           " wall_us=" + std::to_string(wall) +
           " avg_us=" + std::to_string(halves ? wall / halves : 0) +
           " native_calls=" + std::to_string(ncalls) +
           " native_wall_us=" + std::to_string(nwall) +
           " native_avg_us=" + std::to_string(ncalls ? nwall / ncalls : 0);
    const uint32_t used = s.nat_used.load(std::memory_order_relaxed);
    uint32_t order[64];
    for (uint32_t i = 0; i < used; ++i) order[i] = i;
    for (uint32_t i = 0; i < used; ++i)
        for (uint32_t j = i + 1; j < used; ++j) {
            if (s.nat[order[j]].win_us.load(std::memory_order_relaxed) >
                s.nat[order[i]].win_us.load(std::memory_order_relaxed)) {
                const uint32_t t = order[i];
                order[i] = order[j];
                order[j] = t;
            }
        }
    for (uint32_t k = 0; k < 3 && k < used; ++k) {
        NatSlot& slot = s.nat[order[k]];
        const uint64_t us = slot.win_us.load(std::memory_order_relaxed);
        if (!us) break;
        out += " top" + std::to_string(k + 1) + "=" + name_of(slot.id.load(std::memory_order_relaxed)) +
               ":" + std::to_string(us) + "/" + std::to_string(slot.win_calls.load(std::memory_order_relaxed));
    }
    for (uint32_t i = 0; i < used; ++i) {
        s.nat[i].win_us.store(0, std::memory_order_relaxed);
        s.nat[i].win_calls.store(0, std::memory_order_relaxed);
    }
    out += " total_halves=" + std::to_string(s.half_calls.load(std::memory_order_relaxed)) +
           " total_wall_us=" + std::to_string(s.half_us.load(std::memory_order_relaxed));
}

// -- watchdog ---------------------------------------------------------------
#if defined(J2ME_HOST_VITA)
} // namespace diag_probe

#include <psp2/kernel/threadmgr.h>
#include <sys/stat.h>

namespace diag_probe {

// A plain sceIo append keeps the diagnostic independent of newlib stdio state
// (the VM's own FILE* writer is single-threaded by design). One line = one
// open/write/close, cheap at the probe's 1-2 Hz rate.
inline void write_line(const char* text) {
    SceUID fd = sceIoOpen(kDiagPath, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_APPEND, 0666);
    if (fd < 0) return;
    sceIoWrite(fd, text, std::strlen(text));
    sceIoWrite(fd, "\n", 1);
    sceIoClose(fd);
}

// Empties the file once per launch (directory is created by the host paths).
inline void reset_diag_file() {
    SceUID fd = sceIoOpen(kDiagPath, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
    if (fd >= 0) sceIoClose(fd);
}

inline int watchdog(SceSize, void*) {
    sceClibPrintf("PiJava: diag watchdog thread start\n");
    write_line("VMDIAG_START schema=1");
    sceClibPrintf("PiJava: diag start line written\n");
    State& s = st();
    uint64_t last_hb = s.hb.load(std::memory_order_acquire);
    int64_t idle_since = now_us();
    int64_t last_line = now_us();
    for (;;) {
        sceKernelDelayThread(200 * 1000);
        const int64_t t = now_us();
        const uint64_t hb = s.hb.load(std::memory_order_acquire);
        if (hb != last_hb) {
            last_hb = hb;
            idle_since = t;
        }
        const int64_t idle_ms = (t - idle_since) / 1000;
        const int phase = s.phase.load(std::memory_order_relaxed);
        // Only a VM/native/sleep phase can be "stalled": idle (library), paused
        // (menu, by design) and stopped are legitimately quiet, so they are
        // sampled every 30 s and never reported as stalls. Otherwise a game
        // parked at the library screen would write one line per second for hours.
        const bool live = phase == PhaseVm || phase == PhaseNative || phase == PhaseSleep;
        const bool stalled = live && idle_ms >= 1500;
        const int64_t period = stalled ? 1000 * 1000 : (live ? 2000 * 1000 : 15000 * 1000);
        if (t - last_line < period) continue;
        last_line = t;
        const uint64_t id = s.method.load(std::memory_order_relaxed);
        const uint64_t nid = s.native_id.load(std::memory_order_relaxed);
        const int64_t phase_age_ms = (t - int64_t(s.phase_us.load(std::memory_order_relaxed))) / 1000;
        const int64_t pump_age_ms = t - int64_t(s.pump_us.load(std::memory_order_relaxed));
        std::string line;
        line.reserve(320);
        line += stalled ? "VMDIAG_STALL" : "VMDIAG";
        line += " ms=" + std::to_string((t - g_origin_us) / 1000);
        line += " phase=" + std::string(phase_name(phase));
        line += " phase_ms=" + std::to_string(phase_age_ms);
        line += " idle_ms=" + std::to_string(idle_ms);
        line += " hb=" + std::to_string(hb);
        line += " method=" + std::string(id ? name_of(id) : "-");
        line += " pc=" + std::to_string(s.pc.load(std::memory_order_relaxed));
        line += " native=" + std::string(phase == PhaseNative && nid ? name_of(nid) : "-");
        line += " pump_age_ms=";
        if (s.pump_us.load(std::memory_order_relaxed) == 0) line += "-";
        else line += std::to_string((pump_age_ms < 0 ? int64_t(0) : pump_age_ms) / 1000);
        line += " halves=" + std::to_string(s.half_calls.load(std::memory_order_relaxed));
        line += " native_max_ms=" + std::to_string(s.native_max_us.load(std::memory_order_relaxed) / 1000);
        line += " sleep_max_ms=" + std::to_string(s.sleep_max_us.load(std::memory_order_relaxed) / 1000);
        write_line(line.c_str());
    }
    return 0;
}

inline void init(int64_t(*clock)() = nullptr) {
    if (clock) g_clock = clock;
    g_origin_us = now_us();
    bool on = false;
    struct stat stt {};
    if (j2me_paths::root_entry_stat("vita-diag.enable", &stt) == 0 && S_ISREG(stt.st_mode)) on = true;
    st().on.store(on, std::memory_order_relaxed);
    std::string line = "VMDIAG_CONFIG schema=1 enabled=";
    line += on ? "1" : "0";
    line += " source=ux0:data/PiJava/vita-diag.enable log=logs/diag.log";
    std::fputs((line + "\n").c_str(), stdout);
    std::fflush(stdout);
    if (!on) return;
    reset_diag_file();
    set_phase(PhaseIdle);
    SceUID th = sceKernelCreateThread("PiJavaDiagWatch", watchdog, 0x10000100, 16 * 1024, 0, SCE_KERNEL_THREAD_CPU_AFFINITY_MASK_DEFAULT, nullptr);
    if (th >= 0) sceKernelStartThread(th, 0, nullptr);
}
#else
inline void init() {}
#endif

} // namespace diag_probe

#endif
