// P2 M0.1: bounded case197 observation ONLY. No Java handles, roots or pointers.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
namespace p2_multi {
constexpr size_t Capacity=64, RowsPerReport=4;
struct Identity {
    int32_t class_id=-1, method_index=-1, op_pc=-1, cp_index=-1;
    uint16_t rank=0, dims=0;
};
struct Context { Identity id{}; uint64_t generation=0; bool started=false, attributed=false; };
struct Entry {
    Identity id{};
    uint32_t length=0;
    uint16_t depth=0;
    uint8_t kind=0, used=0;
    uint64_t publications=0, bytes=0;
};
struct Census {
    bool enabled=false, epoch_known=false;
    uint32_t epoch=0;
    uint64_t epoch_changes=0, generation=0, invalidations=0;
    std::array<Entry,Capacity> entries{};
    size_t used=0, cursor=0;
    uint64_t scan_cycle=0, rows_emitted=0;
    // All counters below are PROCESS cumulative, never reset by table invalidation.
    uint64_t started=0, completed=0, rejected_before_begin=0, r4_skipped=0;
    uint64_t publications=0, bytes=0, outer=0, children=0;
    uint64_t unattributed=0, unattributed_bytes=0, overflow=0, overflow_bytes=0;
    uint64_t invalid_metadata_operations=0, stale_context_publications=0;
    // These four describe only the CURRENT identity epoch/table generation.
    uint64_t epoch_publications=0, epoch_bytes=0, epoch_unattributed=0, epoch_overflow=0;
    bool saturated=false, generation_exhausted=false, scan_cycle_exhausted=false;
    uint64_t saturation_events=0, generation_exhausted_operations=0, generation_exhausted_publications=0;
    uint64_t format_failures=0;
    Context active{}; // Pure integers only; never captured by the recursion lambda.
    uint32_t active_depth=0;
    bool active_unattributed=false, active_depth_exhausted=false;
    uint64_t active_overlap_operations=0, active_unattributed_publications=0;
    uint64_t abandoned_active_scopes=0, active_completions_without_begin=0;
    static constexpr uint64_t Max=UINT64_MAX;
    void saturation() {
        saturated=true;
        if(saturation_events<Max) ++saturation_events; // This counter itself never wraps.
    }
    void add(uint64_t& value,uint64_t amount=1) {
        if(amount>Max-value) { value=Max; saturation(); }
        else value+=amount;
    }
    void next_cycle() {
        if(scan_cycle==Max) scan_cycle_exhausted=true;
        add(scan_cycle);
    }
    void sync_epoch(uint32_t current,uint64_t changes) {
        if(!enabled || (epoch_known && epoch==current && epoch_changes==changes)) return;
        if(epoch_known) add(invalidations);
        abandon_active(); // A fatal longjmp/restore cannot retain an old operation identity.
        epoch_known=true; epoch=current; epoch_changes=changes;
        // Generation is an identity token, not a saturating reusable counter.
        // Once no fresh token exists, attribution stays disabled for this process.
        if(generation==Max) { generation_exhausted=true; saturation(); }
        else ++generation;
        entries={}; used=cursor=0; scan_cycle=0; scan_cycle_exhausted=false;
        epoch_publications=epoch_bytes=epoch_unattributed=epoch_overflow=0;
    }
    void reject(bool r4) {
        if(!enabled) return;
        if(r4) add(r4_skipped); else add(rejected_before_begin);
    }
    Context begin(const Identity& id,bool valid,bool r4) {
        Context c;
        if(!enabled) return c;
        if(r4) { add(r4_skipped); return c; }
        add(started); c.started=true; c.generation=generation; c.id=id;
        c.attributed=valid && !generation_exhausted;
        if(!valid) add(invalid_metadata_operations);
        if(generation_exhausted) add(generation_exhausted_operations);
        return c;
    }
    static bool same(const Identity& a,const Identity& b) {
        return a.class_id==b.class_id && a.method_index==b.method_index && a.op_pc==b.op_pc &&
            a.cp_index==b.cp_index && a.rank==b.rank && a.dims==b.dims;
    }
    void publish(const Context& c,unsigned depth,uint32_t length,uint8_t kind,uint64_t payload) {
        if(!enabled || !c.started) return;
        add(publications); add(bytes,payload); if(depth==0) add(outer); else add(children);
        add(epoch_publications); add(epoch_bytes,payload);
        if(generation_exhausted || c.generation!=generation || !c.attributed || depth>=c.id.dims || depth>=c.id.rank) {
            add(unattributed); add(unattributed_bytes,payload); add(epoch_unattributed);
            if(c.generation!=generation) add(stale_context_publications);
            if(generation_exhausted) add(generation_exhausted_publications);
            return;
        }
        for(size_t i=0;i<used;++i) {
            auto& e=entries[i];
            if(same(e.id,c.id) && e.depth==depth && e.length==length && e.kind==kind) {
                add(e.publications); add(e.bytes,payload); return;
            }
        }
        if(used==Capacity) {
            add(unattributed); add(unattributed_bytes,payload); add(epoch_unattributed);
            add(overflow); add(overflow_bytes,payload); add(epoch_overflow); return;
        }
        auto& e=entries[used++]; e.id=c.id; e.depth=uint16_t(depth); e.length=length;
        e.kind=kind; e.used=1; e.publications=1; e.bytes=payload;
    }
    void complete(const Context& c) { if(enabled && c.started) add(completed); }
    void activate(const Context& c) {
        if(!enabled) return;
        if(active_depth==0) { active=c; active_unattributed=false; }
        else { active_unattributed=true; add(active_overlap_operations); }
        if(active_depth==UINT32_MAX) { active_depth_exhausted=true; saturation(); }
        else ++active_depth; // Bounded scope gauge, never wraps; not an identity token.
    }
    void publish_active(unsigned depth,uint32_t length,uint8_t kind,uint64_t payload) {
        if(!enabled) return;
        Context c=active;
        if(active_depth==0 || !c.started || active_unattributed || active_depth_exhausted) {
            c={}; c.generation=generation; c.started=true;
            add(active_unattributed_publications); // Known publication, unknown operation identity.
        }
        publish(c,depth,length,kind,payload);
    }
    void finish_active(const Context& c) {
        if(!enabled) return;
        complete(c);
        if(active_depth==0) { add(active_completions_without_begin); return; }
        if(!active_depth_exhausted) --active_depth;
        if(active_depth==0) { active={}; active_unattributed=false; }
    }
    void abandon_active() {
        if(!enabled || active_depth==0) return;
        add(abandoned_active_scopes,active_depth);
        active={}; active_depth=0; active_unattributed=false;
        // Exhaustion is permanent failclosed; a boundary never re-enables attribution.
    }
};
static_assert(sizeof(Census)<=16*1024,"case197 census must remain <=16KiB fixed native storage");
static Census state;
} // namespace p2_multi
