#pragma once
#include <cstddef>
#include <cstdint>
#include "runtime/value.h"
#include "array_storage.h"

// State is owned by the VM RenderStorage, not by a process-global worker.
// Only normal, exclusive-executor native calls may use this path. No callbacks,
// safepoints or observers can run between the payload stores and version publish.
namespace m3g_fill {
struct Stats {
    uint64_t calls = 0, hits = 0, elements = 0, bypasses = 0;
    uint64_t guard_declines = 0, storage_declines = 0;
};
struct State {
    bool observing = false, enabled = false, reference = false;
    bool target_copy = false;
    Stats stats{};
    uint64_t target_reads = 0, target_read_pixels = 0;
    uint64_t target_writes = 0, target_write_pixels = 0;

    void configure(bool requested, bool use_reference, bool default_fast = false,
                   bool buffer_reference = false) {
        reference = use_reference || buffer_reference;
        observing = requested || reference;
        enabled = (requested || default_fast) && !reference;
        target_copy = default_fast && !buffer_reference;
    }
    bool target_copy_allowed(bool r4_active, bool profiled) const {
        return target_copy && !r4_active && !profiled;
    }
};
inline bool try_fill(State& state, ArrayStorage& array, std::size_t from,
                     std::size_t count, Value value, bool exact_method,
                     bool r4_active, bool profiled) {
    const bool observe = state.observing;
    if (observe) ++state.stats.calls;
    if (!state.enabled || state.reference) {
        if (observe) ++state.stats.bypasses;
        return false;
    }
    if (!exact_method || r4_active || profiled) {
        if (observe) ++state.stats.guard_declines;
        return false;
    }
    if (!array.fill_primitive_preserving_versions(from, count, value)) {
        if (observe) ++state.stats.storage_declines;
        return false;
    }
    if (observe) {
        ++state.stats.hits;
        state.stats.elements += static_cast<uint64_t>(count);
    }
    return true;
}
} // namespace m3g_fill
