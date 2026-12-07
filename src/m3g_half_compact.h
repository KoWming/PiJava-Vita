#ifndef J2ME_M3G_HALF_COMPACT_H
#define J2ME_M3G_HALF_COMPACT_H
// SPDX-License-Identifier: GPL-3.0-or-later
// Version 1: scratch ownership and opt-in scalar diagnostics only.
// No VM references, global mutable state, clocks, I/O, callbacks or suspension.
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <type_traits>

namespace m3g_half_compact {
constexpr unsigned LayoutVersion=1;
constexpr std::size_t MaxRows=1024;
constexpr std::size_t MaxSlots=524288;
constexpr uint64_t OldSlotBytes=9;
constexpr uint64_t BudgetSlotBytes=7;
constexpr uint64_t ReserveBytes=2048; // heuristic, NOT allocator overhead proof

struct Control {
    bool requested_enable;
    bool reference;
    bool diagnostics;
    bool effective_enable() const noexcept {return requested_enable&&!reference;}
};

enum class Route : unsigned {
    Off,Reference,SmallBudget,InvalidSpans,Budget,
    NullMetadata,NullOut,NullDepth,NullPlan,Compact,Count
};
struct Counters {
    uint64_t half_attempts,native_disabled,admitted;
    uint64_t routes[unsigned(Route::Count)];
    uint64_t compact_successes,compact_declines;
    uint64_t logical_rectangle_slots,metadata_rows_visited;
    // Geometry of selected layouts (including late-declined calls), not stores.
    uint64_t selected_rectangle_slots,selected_compact_slots;
    // Successful value-initializing constructors, including storage abandoned
    // before old fallback. Payload only, NOT allocator/RSS/bus traffic.
    uint64_t metadata_value_init_bytes,compact_value_init_bytes;
    uint64_t old_value_init_bytes;
    // Completed commit inner-loop tests, NOT planned geometry or store counts.
    uint64_t actual_commit_tests,compact_commit_tests;
};
// Value-initialize State{} in the existing RuntimeState-owned row Stats tail.
struct State {Control control;Counters counters;};
static_assert(std::is_trivial<State>::value&&std::is_standard_layout<State>::value,
              "derived compact state must remain plain POD, without a global owner");

struct RowSpan {uint32_t base;uint16_t left,count;};
static_assert(sizeof(RowSpan)==8,"compact row metadata must be eight bytes");

inline bool metadata_budget_possible(std::size_t rows,std::size_t old_slots) noexcept {
    return rows>0&&rows<=MaxRows&&old_slots<=MaxSlots&&
        uint64_t(rows)*sizeof(RowSpan)+ReserveBytes<=BudgetSlotBytes*uint64_t(old_slots);
}
inline bool compact_budget_passes(std::size_t rows,std::size_t old_slots,std::size_t slots) noexcept {
    return metadata_budget_possible(rows,old_slots)&&slots<=old_slots&&
        uint64_t(rows)*sizeof(RowSpan)+OldSlotBytes*uint64_t(slots)+ReserveBytes<=
            BudgetSlotBytes*uint64_t(old_slots);
}

// Local to one draw_half invocation. No allocation happens in the default
// constructor. Caller performs exact original-f32 edge prepass into spans().
// Extent/null failures always release ALL candidate storage before returning;
// they select old native storage, not a new Java decline.
enum class AllocationFailure : unsigned {None,Extent,Metadata,Out,Depth,Plan};
class Scratch {
public:
    Scratch() noexcept=default;
    Scratch(const Scratch&)=delete;
    Scratch& operator=(const Scratch&)=delete;
    ~Scratch()=default;

    void reset() noexcept {
        plan_.reset();depth_.reset();out_.reset();rows_.reset();
        row_count_=0;slot_count_=0;
    }
    bool empty() const noexcept {return !rows_&&!out_&&!depth_&&!plan_;}
    RowSpan* spans() noexcept {return rows_.get();}
    const RowSpan* spans() const noexcept {return rows_.get();}
    uint32_t* out() noexcept {return out_.get();}
    int32_t* depth() noexcept {return depth_.get();}
    uint8_t* plan() noexcept {return plan_.get();}
    std::size_t rows() const noexcept {return row_count_;}
    std::size_t slots() const noexcept {return slot_count_;}

    AllocationFailure allocate_metadata(std::size_t count,Counters* work=nullptr) noexcept {
        reset();
        if(count>MaxRows)return AllocationFailure::Extent;
        if(!count)return AllocationFailure::None; // caller retains old R0 path
        rows_.reset(new(std::nothrow) RowSpan[count]());
        if(!rows_)return AllocationFailure::Metadata;
        row_count_=count;
        if(work)work->metadata_value_init_bytes+=uint64_t(count)*sizeof(RowSpan);
        return AllocationFailure::None;
    }
    AllocationFailure allocate_pixels(std::size_t count,Counters* work=nullptr) noexcept {
        plan_.reset();depth_.reset();out_.reset();slot_count_=0;
        if(!rows_||count>MaxSlots){reset();return AllocationFailure::Extent;}
        if(!count){slot_count_=0;return AllocationFailure::None;}
        out_.reset(new(std::nothrow) uint32_t[count]());
        if(!out_){reset();return AllocationFailure::Out;}
        if(work)work->compact_value_init_bytes+=uint64_t(count)*sizeof(uint32_t);
        depth_.reset(new(std::nothrow) int32_t[count]());
        if(!depth_){reset();return AllocationFailure::Depth;}
        if(work)work->compact_value_init_bytes+=uint64_t(count)*sizeof(int32_t);
        plan_.reset(new(std::nothrow) uint8_t[count]());
        if(!plan_){reset();return AllocationFailure::Plan;}
        if(work)work->compact_value_init_bytes+=uint64_t(count)*sizeof(uint8_t);
        slot_count_=count;
        return AllocationFailure::None;
    }
private:
    std::unique_ptr<RowSpan[]> rows_;
    std::unique_ptr<uint32_t[]> out_;
    std::unique_ptr<int32_t[]> depth_;
    std::unique_ptr<uint8_t[]> plan_;
    std::size_t row_count_=0,slot_count_=0;
};

inline Route allocation_route(AllocationFailure failure) noexcept {
    switch(failure){
        case AllocationFailure::Metadata:return Route::NullMetadata;
        case AllocationFailure::Out:return Route::NullOut;
        case AllocationFailure::Depth:return Route::NullDepth;
        case AllocationFailure::Plan:return Route::NullPlan;
        default:return Route::InvalidSpans;
    }
}
inline void record_route(State& state,Route route) noexcept {
    if(state.control.diagnostics&&unsigned(route)<unsigned(Route::Count))
        ++state.counters.routes[unsigned(route)];
}
} // namespace m3g_half_compact
#endif
