// P2 M0: native-only observation, not an allocator/GC policy or a root owner.
#pragma once
#define J2ME_P2_ALLOCATION_PROBE_OBSERVER 1
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
namespace p2_alloc {
constexpr size_t SlotCap = 65536;
enum Kind : unsigned { Object, Array, KindCount };
enum Reason : unsigned { Eligible, R4, Profile, Untrusted, Init, Receiver, Type,
    Range, Anchor, EncodingBound, Unknown, ReasonCount };
struct Entry { uint32_t generation=0; uint16_t age=0; uint8_t tracked=0, unused=0; };
static_assert(sizeof(Entry)==8, "cohort sidecar must remain bounded");
struct RootCounts { uint64_t attempts=0, valid=0, newly_marked_at_root_visit=0; };
struct Wall { uint64_t calls=0, us=0, max_us=0; };
// Separate all-zero storage guarantees the large sidecar is BSS, not a
// half-megabyte nonzero-initialized data image because class indices are -1.
static std::array<Entry, SlotCap> cohort_storage{};
struct Probe {
    bool enabled=false, r4_gap=false;
    // Native reference to OUR fixed storage, never a Java/native heap handle.
    std::array<Entry, SlotCap>& cohort=cohort_storage;
    uint64_t attempts=0, reserved=0, reused=0, new_slots=0, published[KindCount]{}, logical_bytes[KindCount]{};
    uint64_t string_finishes=0, string_bytes=0, overflow_publications=0;
    uint64_t invalidations=0, generation_mismatch=0, gc_calls=0;
    uint64_t last_gc_live=0, last_gc_freed=0, last_gc_slots=0;
    uint64_t survived_first=0, survived_later=0, died_first=0, died_later=0, baseline_or_untracked=0;
    uint64_t wrappers[3][ReasonCount]{};
    RootCounts roots[7]{};
    Wall phases[4]{}; // scratch, roots, trace, weak-index+sweep (exclusive, not total GC)
    uint64_t backwards=0, epoch=0;
    int graphics_class=-1;
    int dependencies[3]={-1,-1,-1}; // Object/String/StringBuilder; weak native class indices
    void invalidate() {
        if(!enabled) return;
        for(auto& e:cohort) e.tracked=0;
        ++invalidations;
    }
    void heap_epoch(uint64_t current) {
        if(!enabled || epoch==current) return;
        invalidate(); epoch=current; graphics_class=-1;
        for(auto& cid:dependencies) cid=-1;
    }
    void attempt() { if(enabled) ++attempts; }
    void reserve(bool reuse) { if(enabled) { ++reserved; if(reuse) ++reused; else ++new_slots; } }
    void publish(size_t slot,uint32_t generation,Kind kind,uint64_t bytes) {
        if(!enabled) return;
        ++published[kind]; logical_bytes[kind]+=bytes;
        if(slot>=SlotCap) { ++overflow_publications; return; }
        cohort[slot]={generation,0,1,0};
    }
    void string_finish(size_t bytes) { if(enabled) { ++string_finishes; string_bytes+=bytes; } }
    // Called ONLY in the existing sweep, including its live/vacant branches.
    void sweep(size_t slot,uint32_t generation,bool live) {
        if(!enabled) return;
        if(slot>=SlotCap || !cohort[slot].tracked) { ++baseline_or_untracked; return; }
        auto& e=cohort[slot];
        if(e.generation!=generation) { e.tracked=0; ++generation_mismatch; ++baseline_or_untracked; return; }
        if(live) {
            if(e.age==0) ++survived_first; else ++survived_later;
            if(e.age!=UINT16_MAX) ++e.age;
        } else { if(e.age==0) ++died_first; else ++died_later; e.tracked=0; }
    }
    void root(unsigned category,bool valid,bool newly) {
        if(!enabled || category>=7) return;
        auto& r=roots[category]; ++r.attempts; if(valid) ++r.valid;
        if(newly) ++r.newly_marked_at_root_visit;
    }
    void wall(unsigned phase,int64_t begin,int64_t end) {
        if(!enabled || phase>=4) return;
        auto& w=phases[phase]; ++w.calls;
        if(end<begin) { ++backwards; return; }
        uint64_t us=uint64_t(end-begin); w.us+=us; if(us>w.max_us) w.max_us=us;
    }
};
static_assert(sizeof(cohort_storage)+sizeof(Probe)<=528*1024, "P2 observer must remain fixed-size native storage");
static Probe state;
} // namespace p2_alloc
