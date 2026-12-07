// HOST TEST ONLY. No production allocation hooks. Fixed trace storage performs
// no heap requests while observing draw_half. Usable sizes are host-only.
#include <cstdlib>
#include <malloc.h>
#include <new>
#include <cstddef>
#include <cstdint>
namespace private_probe {
struct Record {
 uint64_t allocations=0,requested_live=0,requested_peak=0,usable_live=0,usable_peak=0;
 uint64_t zero_fill=0,commit_scan=0,buffered=0,metadata_capacity=0,scratch_capacity=0,old_slots=0,slots=0;
 uint64_t nothrow_calls=0,nothrow_nulls=0,candidate_live=0,fallback_checks=0;
 bool compact=false,fault_used=false;
};
struct Event {char kind;uint64_t ordinal,size;unsigned stage;};
static Event events[4096];static size_t event_count=0;
static Record rec;static bool on=false;static uint64_t generation=0,ordinal=0;
static unsigned stage=0;static int fault=0;
static void event(char kind,uint64_t id,uint64_t n,unsigned s){
 if(event_count>=4096)std::abort();events[event_count++]={kind,id,n,s};
}
static void begin(){++generation;rec={};stage=0;ordinal=0;event_count=0;on=true;}
static Record end(){if(rec.candidate_live)std::abort();on=false;stage=0;return rec;}
}
struct alignas(std::max_align_t) HcAllocation {
 size_t requested,usable;uint64_t generation,ordinal;unsigned stage;
};
void* operator new(std::size_t n){
 using namespace private_probe;
 // All preparation requests precede candidate storage. This catches any old
 // fallback request while a metadata/partial candidate allocation survives.
 if(on&&!stage&&rec.candidate_live)std::abort();
 if(on&&stage&&fault==int(stage)&&!rec.fault_used){
  rec.fault_used=true;event('N',0,n,stage);throw std::bad_alloc();
 }
 if(n>SIZE_MAX-sizeof(HcAllocation))throw std::bad_alloc();
 auto* p=static_cast<HcAllocation*>(std::malloc((n?n:1)+sizeof(HcAllocation)));
 if(!p)throw std::bad_alloc();
 p->requested=n;p->usable=malloc_usable_size(p);p->generation=on?generation:0;
 p->stage=on?stage:0;p->ordinal=on?++ordinal:0;
 if(on){event('+',p->ordinal,n,p->stage);++rec.allocations;
  if(stage)rec.candidate_live+=n;
  rec.requested_live+=n;rec.usable_live+=p->usable;
  if(rec.requested_live>rec.requested_peak)rec.requested_peak=rec.requested_live;
  if(rec.usable_live>rec.usable_peak)rec.usable_peak=rec.usable_live;
 }
 return p+1;
}
void operator delete(void* v)noexcept{
 if(!v)return;auto* p=static_cast<HcAllocation*>(v)-1;
 if(private_probe::on&&p->generation==private_probe::generation){
  using namespace private_probe;event('-',p->ordinal,p->requested,p->stage);
  if(p->stage)rec.candidate_live-=p->requested;
  rec.requested_live-=p->requested;rec.usable_live-=p->usable;
 }
 std::free(p);
}
void* operator new[](std::size_t n){return ::operator new(n);}
void operator delete[](void* p)noexcept{::operator delete(p);}
void operator delete(void* p,std::size_t)noexcept{::operator delete(p);}
void operator delete[](void* p,std::size_t)noexcept{::operator delete(p);}
void* operator new(std::size_t n,const std::nothrow_t&)noexcept{
 if(private_probe::on)private_probe::stage=unsigned(++private_probe::rec.nothrow_calls);
 try{void* p=::operator new(n);private_probe::stage=0;return p;}
 catch(...){if(private_probe::on)++private_probe::rec.nothrow_nulls;private_probe::stage=0;return nullptr;}
}
void* operator new[](std::size_t n,const std::nothrow_t& tag)noexcept{return ::operator new(n,tag);}
void operator delete(void* p,const std::nothrow_t&)noexcept{::operator delete(p);}
void operator delete[](void* p,const std::nothrow_t&)noexcept{::operator delete(p);}
