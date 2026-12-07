#pragma once
#include "scanlinesdx.h"
#include "present_pipeline.h"
#include <vector>

// Opt-in, pre-game CPU-only diagnostic. Never enabled by a packaged resource.
// No Canvas/RMS/state or GXM object is accessed; elapsed_us is calling-thread wall
// time for 12 renders plus one deterministic input-byte edit/witness per render.
namespace vita_scanlinesdx {
inline uint32_t benchmark_checksum(const std::vector<uint32_t>& pixels) {
    uint32_t h=2166136261u;
    for(uint32_t p:pixels)for(unsigned b=0;b<32;b+=8){h^=(p>>b)&255u;h*=16777619u;}
    return h;
}
inline std::string benchmark(bool enabled,vita_pipeline::Clock clock) {
    constexpr unsigned iterations=12;
    const int sizes[][2]={{208,208},{240,320},{640,640}};
    bool all_equal=true;std::string cases;
    for(const auto& size:sizes) {
        const int w=size[0],h=size[1];std::vector<uint8_t> source(size_t(w)*h*3);
        uint32_t seed=0x51fd263bu;
        for(auto& v:source){seed=1664525u*seed+1013904223u;v=uint8_t(seed>>24);}
        std::vector<uint32_t> pixels(size_t(480)*640),reference(pixels.size());Plan plan;
        display_filter::render(reference.data(),480,source.data(),w,h,display_filter::Filter::ScanlinesDX);
        bool equal=plan.render(pixels.data(),480,source.data(),w,h)&&pixels==reference;
        volatile uint32_t witness=0;
        const int64_t start=clock();
        for(unsigned i=0;i<iterations;++i) {
            source[(size_t(i)*101u)%source.size()]^=uint8_t(i+1);
            if(enabled)equal=plan.render(pixels.data(),480,source.data(),w,h)&&equal;
            else display_filter::render(pixels.data(),480,source.data(),w,h,display_filter::Filter::ScanlinesDX);
            witness=witness^pixels[(size_t(i)*7919u)%pixels.size()];
        }
        const uint64_t elapsed_us=vita_pipeline::elapsed(start,clock());
        display_filter::render(reference.data(),480,source.data(),w,h,display_filter::Filter::ScanlinesDX);
        equal=equal&&pixels==reference;all_equal=all_equal&&equal;
        if(!cases.empty())cases+=",";
        cases+="{\"width\":"+std::to_string(w)+",\"height\":"+std::to_string(h)+
            ",\"iterations\":"+std::to_string(iterations)+",\"elapsed_us\":"+std::to_string(elapsed_us)+
            ",\"checksum\":"+std::to_string(benchmark_checksum(pixels))+",\"witness\":"+std::to_string(uint32_t(witness))+
            ",\"equal\":"+(equal?"true":"false")+"}";
    }
    return "{\"schema\":1,\"filter_id\":5,\"enabled\":"+std::string(enabled?"true":"false")+
        ",\"all_equal\":"+(all_equal?"true":"false")+",\"cases\":["+cases+
        "],\"scope\":\"synthetic_CPU_filter_wall_not_game_FPS\"}\n";
}
}
