#pragma once
#include <cstddef>
#include <cstdint>

// Pure policy: no I/O, VM state, threads, Java callbacks or game-clock changes.
namespace vita_realtime {
struct Policy {
    bool configured = false, reference = false, full = false;
    static constexpr uint64_t DiagnosticBudgetUs = 8000;
    static constexpr uint64_t RefillBudgetUs = 2000;
    static constexpr size_t RefillBlocks = 2;
    void configure(bool old_reference, bool explicit_full) {
        reference = old_reference; full = old_reference || explicit_full; configured = true;
    }
};

// Cooperative budget BETWEEN diagnostic families. An admitted family or PCM
// render is indivisible: an overrun is measured, never disguised as preemption.
struct DiagnosticBudget {
    bool active = false, limited = false;
    int64_t began = 0;
    uint64_t admitted = 0, deferred = 0;
    static constexpr uint64_t MaxFamilies = 64;
    void begin(int64_t now, bool reference) {
        active = true; limited = !reference; began = now; admitted = deferred = 0;
    }
    void exclude(int64_t delta) {
        if (active && delta > 0) began += delta;
    }
    bool allow(int64_t now) {
        if (!active) return true;
        if (limited && (now < began || uint64_t(now - began) >= Policy::DiagnosticBudgetUs || admitted >= MaxFamilies)) {
            ++deferred; return false;
        }
        ++admitted; return true;
    }
    uint64_t finish(int64_t now) {
        active = false;
        return now >= began ? uint64_t(now - began) : 0;
    }
};
} // namespace vita_realtime
