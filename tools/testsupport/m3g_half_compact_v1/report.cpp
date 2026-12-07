// Actual production report/configuration compile view; no VM or renderer.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <iostream>
#include "m3g_p1b_stats.h"
#include "m3g_half_compact.h"
namespace m3g_row240 {struct ReportOwner {m3g_p1b::Stats p1b{};m3g_half_compact::State compact{};};static ReportOwner stats;}
static std::vector<std::string> logs;
static void log_line(const std::string& line){logs.push_back(line);}
#include "m3g_p1b_report.inc"
static void require(bool condition){if(!condition)std::abort();}
int main(){
 unsetenv("J2ME_M3G_P1B_DIAGNOSTICS");
 unsetenv("J2ME_M3G_HALF_COMPACT_ENABLE");unsetenv("J2ME_M3G_HALF_COMPACT_REFERENCE");
 unsetenv("J2ME_M3G_HALF_COMPACT_DIAGNOSTICS");configure_m3g_p1b_diagnostics();
 require(!m3g_row240::stats.compact.control.effective_enable());
 require(!m3g_row240::stats.compact.control.diagnostics);require(logs.size()==2);
 const size_t before=logs.size();report_m3g_p1b_diagnostics();require(logs.size()==before);
 setenv("J2ME_M3G_HALF_COMPACT_ENABLE","1",1);
 setenv("J2ME_M3G_HALF_COMPACT_REFERENCE","1",1);
 setenv("J2ME_M3G_HALF_COMPACT_DIAGNOSTICS","1",1);configure_m3g_p1b_diagnostics();
 require(!m3g_row240::stats.compact.control.effective_enable());
 require(logs.back().find("renderer_unchanged=1")!=std::string::npos);
 // All fields in Counters are uint64_t. Max-format exercise must never silently
 // publish literal %z/zu, truncate, or claim allocator/CPU/full-call latency.
 std::memset(&m3g_row240::stats.compact.counters,255,sizeof(m3g_half_compact::Counters));
 report_m3g_p1b_diagnostics();
 require(logs.back().find("M3GHALFCOMPACT schema=1 ")==0);
 require(logs.back().find("18446744073709551615")!=std::string::npos);
 require(logs.back().find('%')==std::string::npos);
 require(logs.back().find("allocator_peak_proven=0")!=std::string::npos);
 unsetenv("J2ME_M3G_HALF_COMPACT_REFERENCE");configure_m3g_p1b_diagnostics();
 require(m3g_row240::stats.compact.control.effective_enable());
 require(logs.back().find("renderer_unchanged=0")!=std::string::npos);
 for(const auto& line:logs)std::cout<<line<<'\n';
 std::cout<<"REPORT_CONFIG_MAX_U64_HOST_ONLY_PASS\n";
}
