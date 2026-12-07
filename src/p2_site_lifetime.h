// Default-OFF, case197 numeric-site observation only; NOT a lifetime/optimization oracle.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
namespace p2_site {
constexpr size_t SlotCap=32768, Capacity=64;
struct Counts {
    uint64_t publications=0, bound=0, unknown=0;
    uint64_t survived_first=0, survived_later_visits=0, died_first=0, died_later=0;
    uint64_t pending_first=0, pending_later=0, lost_before_first=0, lost_after_first=0;
};
struct Row { Counts counts{}; uint64_t payload_bytes=0; bool payload_known=false; };
// SOA: low seven tag bits are row+1; high bit means first live sweep seen.
// Large default storage is zero BSS, not a constructor-time heap allocation.
struct Storage { uint32_t generation[SlotCap]{}; uint8_t tags[SlotCap]{}; };
struct State {
    bool enabled=false, epoch_known=false, saturated=false;
    uint32_t epoch=0;
    uint64_t epoch_changes=0, table_generation=0;
    Counts totals{};
    std::array<Row,Capacity> rows{};
    uint64_t invalidations=0, scope_changes=0, slot_overflow=0, generation_mismatch=0;
    uint64_t stale_or_vacant=0, duplicate_publications=0, payload_mismatch=0;
    uint64_t accounting_errors=0, saturation_events=0, format_failures=0, unknown_scope=0;
    bool accounting_failed=false;
    explicit State(Storage& storage) : storage_(storage) {}
    static constexpr uint64_t Max=UINT64_MAX;
    void add(uint64_t& value,uint64_t amount=1) {
        if(amount>Max-value) {
            value=Max; saturated=true;
            if(saturation_events<Max) ++saturation_events;
        } else value+=amount;
    }
    void configure(bool on) {
        if(on==enabled) return;
        if(!on) { invalidate(); enabled=false; }
        else { enabled=true; epoch_known=false; }
    }
    void sync(uint32_t new_epoch,uint64_t new_changes,uint64_t new_table_generation) {
        if(!enabled) return;
        if(epoch_known && epoch==new_epoch && epoch_changes==new_changes && table_generation==new_table_generation) return;
        if(initialized_) {
            if(epoch_known) invalidate();
            add(scope_changes);
        }
        rows={};
        epoch=new_epoch; epoch_changes=new_changes; table_generation=new_table_generation;
        epoch_known=true; initialized_=true;
    }
    void invalidate() {
        if(!enabled) return;
        add(invalidations);
        lose_pending(totals);
        for(auto& row:rows) lose_pending(row.counts);
        for(size_t slot=0;slot<SlotCap;++slot) storage_.tags[slot]=0;
        epoch_known=false;
    }
    void reuse(size_t slot) {
        if(!enabled) return;
        if(slot>=SlotCap) { add(slot_overflow); return; }
        if(storage_.tags[slot]) censor(slot);
    }
    void publication(size_t slot,uint32_t slot_generation,int row,uint64_t payload) {
        if(!enabled) return;
        add(totals.publications);
        Row* r=(row>=0 && size_t(row)<Capacity)?&rows[size_t(row)]:nullptr;
        if(r) add(r->counts.publications);
        bool reject=false;
        if(slot>=SlotCap) { add(slot_overflow); reject=true; }
        else if(storage_.tags[slot]) {
            add(duplicate_publications); censor(slot); reject=true;
        }
        if(!epoch_known) { add(unknown_scope); reject=true; }
        if(r && epoch_known) {
            if(!r->payload_known) { r->payload_known=true; r->payload_bytes=payload; }
            else if(r->payload_bytes!=payload) { add(payload_mismatch); reject=true; }
        }
        if(!r || reject || saturated || accounting_failed) {
            add(totals.unknown); if(r) add(r->counts.unknown); return;
        }
        storage_.generation[slot]=slot_generation;
        storage_.tags[slot]=uint8_t(row+1);
        pair_add(r->counts,&Counts::bound);
        pair_add(r->counts,&Counts::pending_first);
    }
    void sweep(size_t slot,uint32_t slot_generation,bool live,bool occupied) {
        if(!enabled) return;
        if(slot>=SlotCap) { add(slot_overflow); return; }
        if(!storage_.tags[slot]) return;
        if(storage_.generation[slot]!=slot_generation) {
            add(generation_mismatch); censor(slot); return;
        }
        if(!occupied) { add(stale_or_vacant); censor(slot); return; }
        const uint8_t tag=storage_.tags[slot];
        const size_t row=size_t(tag&0x7f)-1;
        if(row>=Capacity) { error(); storage_.tags[slot]=0; return; }
        Counts& c=rows[row].counts;
        const bool seen=(tag&0x80)!=0;
        if(live) {
            if(seen) pair_add(c,&Counts::survived_later_visits);
            else {
                if(!take_pending(c,false)) { storage_.tags[slot]=0; return; }
                pair_add(c,&Counts::pending_later);
                pair_add(c,&Counts::survived_first);
                storage_.tags[slot]=uint8_t(tag|0x80);
            }
        } else {
            if(take_pending(c,seen)) pair_add(c,seen?&Counts::died_later:&Counts::died_first);
            storage_.tags[slot]=0;
        }
    }
private:
    Storage& storage_;
    bool initialized_=false;
    void error() { add(accounting_errors); accounting_failed=true; }
    void pair_add(Counts& row,uint64_t Counts::* field) { add(totals.*field); add(row.*field); }
    bool take_pending(Counts& row,bool seen) {
        uint64_t& g=seen?totals.pending_later:totals.pending_first;
        uint64_t& r=seen?row.pending_later:row.pending_first;
        if(g==0 || r==0) { error(); return false; }
        --g; --r; return true;
    }
    void lose_pending(Counts& c) {
        add(c.lost_before_first,c.pending_first); add(c.lost_after_first,c.pending_later);
        c.pending_first=0; c.pending_later=0;
    }
    void censor(size_t slot) {
        const uint8_t tag=storage_.tags[slot];
        storage_.tags[slot]=0;
        const size_t row=size_t(tag&0x7f)-1;
        if(row>=Capacity) { error(); return; }
        const bool seen=(tag&0x80)!=0;
        Counts& c=rows[row].counts;
        if(take_pending(c,seen)) pair_add(c,seen?&Counts::lost_after_first:&Counts::lost_before_first);
    }
};
static_assert(sizeof(Storage)+sizeof(State)<=192*1024,"site observer fixed Storage+State must fit 192KiB");
static Storage storage;
static State state(storage);
} // namespace p2_site
