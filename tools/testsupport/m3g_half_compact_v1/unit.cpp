// NEW HOST-only source tests. No VM/Java/API or golden producer is run.
#include "allocator.inc"
#include "m3g_half_compact.h"
#include <iostream>
#include <vector>
static void require(bool condition){if(!condition)std::abort();}
int main(){
 using namespace m3g_half_compact;
 static_assert(std::is_trivial<State>::value,"State must be POD");
 for(unsigned bits=0;bits<8;++bits){
  State s{};s.control={bool(bits&1),bool(bits&2),bool(bits&4)};
  require(s.control.effective_enable()==(bool(bits&1)&&!bool(bits&2)));
  record_route(s,Route::Compact);
  require(s.counters.routes[unsigned(Route::Compact)]==uint64_t(bool(bits&4)));
 }
 require(!metadata_budget_possible(0,0));require(!metadata_budget_possible(1025,524288));
 require(!metadata_budget_possible(2,524289));require(!metadata_budget_possible(4,96));
 require(compact_budget_passes(125,16000,62));require(!compact_budget_passes(125,16000,16000));
 require(!compact_budget_passes(125,16000,16001));
 private_probe::begin();{Scratch scratch;require(scratch.empty());}
 auto empty=private_probe::end();require(empty.allocations==0&&private_probe::event_count==0);
 for(int fault=1;fault<=4;++fault){
  private_probe::fault=fault;private_probe::begin();Counters c{};
  {
   Scratch scratch;auto failure=scratch.allocate_metadata(125,&c);
   if(failure==AllocationFailure::None)failure=scratch.allocate_pixels(62,&c);
   require(unsigned(failure)==unsigned(AllocationFailure::Metadata)+unsigned(fault-1));
   require(scratch.empty()&&private_probe::rec.candidate_live==0);
   require(private_probe::rec.nothrow_nulls==1&&private_probe::rec.fault_used);
   require(c.metadata_value_init_bytes==uint64_t(fault==1?0:1000));
   require(c.compact_value_init_bytes==uint64_t(fault<=2?0:fault==3?248:496));
   // This old allocation must not overlap ANY metadata/partial candidate.
   std::vector<uint32_t> old(16000,0u);require(old.size()==16000);
  }
  auto r=private_probe::end();require(r.candidate_live==0);
 }
 private_probe::fault=0;private_probe::begin();
 {
  Counters c{};Scratch scratch;
  require(scratch.allocate_metadata(125,&c)==AllocationFailure::None);
  require(scratch.allocate_pixels(0,&c)==AllocationFailure::None);
  require(scratch.rows()==125&&scratch.slots()==0&&!scratch.out()&&!scratch.depth()&&!scratch.plan());
  require(private_probe::rec.nothrow_calls==1&&c.metadata_value_init_bytes==1000);
  scratch.reset();require(scratch.empty());
 }
 require(private_probe::end().candidate_live==0);
 private_probe::begin();
 {
  Scratch scratch;require(scratch.allocate_metadata(1025)==AllocationFailure::Extent);
  require(scratch.empty());require(scratch.allocate_metadata(1)==AllocationFailure::None);
  require(scratch.allocate_pixels(524289)==AllocationFailure::Extent&&scratch.empty());
 }
 require(private_probe::end().candidate_live==0);
 std::cout<<"UNIT_SOURCE_SHAPE_AND_OWNERSHIP_PASS state_bytes="<<sizeof(State)<<'\n';
}
