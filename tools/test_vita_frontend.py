#!/usr/bin/env python3
"""Host-side geometry, input ownership and real presenter tests (no VitaSDK)."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
ROOT = Path(__file__).resolve().parents[1]
SDK = r'''
#pragma once
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <vector>
constexpr int SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR=1;
constexpr int SCE_GXM_TEXTURE_FILTER_POINT=1,SCE_GXM_TEXTURE_FILTER_LINEAR=2;
constexpr size_t guards=8;
constexpr uint32_t canary=0xa6c9e25bu;
struct vita2d_texture {
    int width=0,height=0,stride=0,min_filter=0,mag_filter=0;
    bool missing_data=false;
    std::vector<uint32_t> storage,expected;
    uint32_t* data(){return storage.data()+guards;}
    const uint32_t* data()const{return storage.data()+guards;}
    void guard_check()const {for(size_t i=0;i<guards;++i){assert(storage[i]==canary);assert(storage[storage.size()-1-i]==canary);}}
};
inline std::vector<vita2d_texture*> textures;
inline int fences=0,draws=0,frees=0,creates=0,clears=0;
inline bool fail_next_create=false,missing_next_data=false,last_was_fence=false;
inline const vita2d_texture* last_texture=nullptr;
inline float crop_w=0,crop_h=0,scale_x=0,scale_y=0,draw_x=0,draw_y=0;
inline void snapshot_all(){for(auto* t:textures){t->guard_check();t->expected=t->storage;}}
inline void reset_stub(){assert(textures.empty());fences=draws=frees=creates=clears=0;fail_next_create=missing_next_data=last_was_fence=false;last_texture=nullptr;}
inline vita2d_texture* vita2d_create_empty_texture_format(int w,int h,int format) {
    assert(format==SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR);last_was_fence=false;
    if(fail_next_create){fail_next_create=false;return nullptr;}
    auto* t=new vita2d_texture;t->width=w;t->height=h;t->stride=w+16;
    t->missing_data=missing_next_data;missing_next_data=false;
    t->storage.assign(guards+size_t(t->stride)*h+guards,canary);t->expected=t->storage;textures.push_back(t);++creates;return t;
}
inline void* vita2d_texture_get_datap(vita2d_texture* t){last_was_fence=false;return t->missing_data?nullptr:t->data();}
inline unsigned vita2d_texture_get_stride(vita2d_texture* t){return unsigned(t->stride*4);}
inline void vita2d_texture_set_filters(vita2d_texture* t,int min,int mag){t->min_filter=min;t->mag_filter=mag;}
inline void vita2d_wait_rendering_done(){
    // Test commits a snapshot after every successful CPU upload. At the NEXT
    // fence nothing may have changed yet: moving a fence AFTER CPU writes is
    // caught, not just removing it. Fresh allocations start with canaries.
    for(auto* t:textures){t->guard_check();assert(t->storage==t->expected);}
    ++fences;last_was_fence=true;
}
inline void vita2d_free_texture(vita2d_texture* t){
    assert(last_was_fence);last_was_fence=false;t->guard_check();
    auto it=std::find(textures.begin(),textures.end(),t);assert(it!=textures.end());textures.erase(it);++frees;delete t;
}
inline void vita2d_clear_screen(){++clears;}
inline void vita2d_draw_texture_part_scale(const vita2d_texture* t,float x,float y,float u,float v,float w,float h,float sx,float sy){
    assert(u==0&&v==0&&w<=t->width&&h<=t->height);t->guard_check();
    ++draws;last_was_fence=false;last_texture=t;draw_x=x;draw_y=y;crop_w=w;crop_h=h;scale_x=sx;scale_y=sy;
}
inline void vita2d_draw_texture_scale(const vita2d_texture* t,float x,float y,float sx,float sy){vita2d_draw_texture_part_scale(t,x,y,0,0,float(t->width),float(t->height),sx,sy);}
inline void vita2d_draw_texture_part_scale_rotate(const vita2d_texture* t,float x,float y,float a,float b,float w,float h,float sx,float sy,float){vita2d_draw_texture_part_scale(t,x,y,a,b,w,h,sx,sy);}
'''
UNIT = r'''
#include <cassert>
#include <cmath>
#include <utility>
#include "vita/frontend.h"
#include "vita/vita_present.h"
using namespace vita_frontend;
std::vector<uint32_t> expected_upload(const vita2d_texture& texture,const std::vector<uint32_t>& pixels,int w,int h) {
    auto expected=texture.storage;
    for(int y=0;y<h;++y){auto row=guards+size_t(y)*texture.stride;for(int x=0;x<w;++x)expected[row+x]=pixels[size_t(y)*w+x];if(w<640)expected[row+w]=expected[row+w-1];}
    if(h<640)for(int x=0;x<w+(w<640);++x)expected[guards+size_t(h)*texture.stride+x]=expected[guards+size_t(h-1)*texture.stride+x];
    return expected;
}
std::vector<uint32_t> converted(const std::vector<uint8_t>& rgb){std::vector<uint32_t> pixels(rgb.size()/3);for(size_t i=0;i<pixels.size();++i)pixels[i]=0xff000000u|uint32_t(rgb[i*3])|(uint32_t(rgb[i*3+1])<<8)|(uint32_t(rgb[i*3+2])<<16);return pixels;}
void presenter_checks(){
    reset_stub();j2me_present_vita::Presenter p;
    std::vector<uint8_t> rgb(240*320*3,0);rgb[0]=1;rgb[1]=2;rgb[2]=3;
    assert(!p.upload(rgb,240,320)&&!p.upload_rgba(std::vector<uint32_t>(16*32),16,32));
    assert(!p.upload_ui({})&&textures.empty()&&fences==0);
    assert(p.init()&&p.init()&&creates==1&&textures.size()==1);
    auto* game=textures.front();assert(game->width==640&&game->height==640&&game->stride>640);
    assert(game->min_filter==SCE_GXM_TEXTURE_FILTER_POINT&&game->mag_filter==SCE_GXM_TEXTURE_FILTER_POINT);
    for(size_t i=guards;i<game->storage.size()-guards;++i)assert(game->storage[i]==0);
    snapshot_all();p.draw_view({300,32,360,480});p.draw_ui();assert(draws==0&&fences==0&&!p.uploaded());
    assert(!p.upload(rgb,0,320)&&!p.upload(rgb,641,320)&&!p.upload(rgb,240,-1));assert(fences==0);
    auto wanted=expected_upload(*game,converted(rgb),240,320);
    assert(p.upload(rgb,240,320)&&fences==1&&p.uploaded()&&p.width()==240&&p.height()==320);
    assert(game->storage==wanted&&game->data()[0]==0xff030201);snapshot_all();
    auto view=viewport(240,320,false);p.draw_view(view);
    assert(draws==1&&last_texture==game&&crop_w==240&&crop_h==320&&std::fabs(scale_x-1.7f)<0.001f&&scale_x==scale_y);
    p.draw_view(view);assert(fences==1&&draws==2); // Cached game heartbeat does not rewrite/fence.
    rgb.pop_back();assert(!p.upload(rgb,240,320)&&fences==1);
    game->missing_data=true;assert(!p.upload(std::vector<uint8_t>(3),1,1)&&!p.upload_rgba(std::vector<uint32_t>(1),1,1)&&fences==1);game->missing_data=false;
    std::vector<uint32_t> chrome(1280*720);
    for(int y=0;y<720;++y)for(int x=0;x<1280;++x)chrome[size_t(y)*1280+x]=0x7f000000u|uint32_t(x&255)|(uint32_t(y&255)<<8)|(uint32_t((x+y)&255)<<16);
    const auto game_before_ui=game->storage;
    assert(p.upload_ui(chrome)&&fences==2&&textures.size()==2&&creates==2);
    auto* ui=textures.back();assert(ui!=game&&ui->width==1280&&ui->height==720&&ui->stride>1280);
    assert(ui->min_filter==SCE_GXM_TEXTURE_FILTER_LINEAR&&ui->mag_filter==SCE_GXM_TEXTURE_FILTER_LINEAR);
    for(int y=0;y<720;++y){for(int x=0;x<1280;++x)assert(ui->data()[size_t(y)*ui->stride+x]==chrome[size_t(y)*1280+x]);for(int x=1280;x<ui->stride;++x)assert(ui->data()[size_t(y)*ui->stride+x]==canary);}
    assert(game->storage==game_before_ui&&p.width()==240&&p.height()==320);snapshot_all();
    p.draw_ui();assert(draws==3&&last_texture==ui&&draw_x==0&&draw_y==2&&crop_w==1280&&crop_h==720&&scale_x==.75f&&scale_y==.75f);
    assert(crop_w*scale_x==960&&draw_y+crop_h*scale_y==542); // Exactly two black rows above AND below.
    const auto ui_cached=ui->storage;chrome[0]^=0xffffffffu;
    p.draw_ui();p.draw_view(view);assert(fences==2&&creates==2&&ui->storage==ui_cached&&game->storage==game_before_ui);
    // CPU-source changes alone cannot dirty/copy the cached chrome texture.
    assert(p.upload_ui(chrome)&&fences==3&&creates==2&&ui->data()[0]==chrome[0]);snapshot_all();
    assert(!p.upload_ui(std::vector<uint32_t>(1280*720-1))&&fences==3);
    ui->missing_data=true;assert(!p.upload_ui(chrome)&&fences==3);ui->missing_data=false;
    p.filtering(false);assert(game->min_filter==SCE_GXM_TEXTURE_FILTER_LINEAR);
    p.filtering(true);assert(game->min_filter==SCE_GXM_TEXTURE_FILTER_POINT&&ui->min_filter==SCE_GXM_TEXTURE_FILTER_LINEAR);
    auto rgba_upload=[&](const std::vector<uint32_t>& pixels,int w,int h){auto target=expected_upload(*game,pixels,w,h);int before=fences;assert(p.upload_rgba(pixels,w,h)&&fences==before+1);assert(game->storage==target&&ui->storage==ui->expected);snapshot_all();};
    std::vector<uint32_t> rgba(16*32);for(size_t i=0;i<rgba.size();++i)rgba[i]=0x7f332211u+uint32_t(i);
    rgba_upload(rgba,16,32);assert(game->data()[0]==0x7f332211u&&p.width()==16&&p.height()==32); // No RGB/ABGR swap or alpha replacement.
    int before=fences;assert(!p.upload_rgba(rgba,0,32)&&!p.upload_rgba(rgba,641,32)&&!p.upload_rgba(rgba,16,641)&&!p.upload_rgba({},16,32)&&fences==before);
    std::vector<uint32_t> filtered(480*640,0xff918273u);rgba_upload(filtered,480,640);
    p.draw_view({300,32,360,480});assert(last_texture==game&&crop_w==480&&crop_h==640&&draw_x==300&&draw_y==32&&scale_x==.75f&&scale_y==.75f);
    rgba_upload(std::vector<uint32_t>(640*640,0x40806020u),640,640); // Maximum canvas has no out-of-allocation border row/column.
    rgb.assign(640*640*3,0);rgb[0]=7;rgb[1]=8;rgb[2]=9;wanted=expected_upload(*game,converted(rgb),640,640);before=fences;
    assert(p.upload(rgb,640,640)&&fences==before+1&&game->storage==wanted&&game->data()[0]==0xff090807);snapshot_all();
    before=fences;p.shutdown();assert(fences==before+2&&frees==2&&textures.empty()&&!p.uploaded()&&p.width()==0&&p.height()==0);
    p.shutdown();assert(fences==before+2&&frees==2); // Idempotent; destructor is safe too.
    reset_stub();
    {j2me_present_vita::Presenter failed;fail_next_create=true;assert(!failed.init()&&creates==0&&fences==0);missing_next_data=true;assert(!failed.init()&&creates==1&&frees==1&&fences==1&&textures.empty());}
    reset_stub();
    {j2me_present_vita::Presenter only_ui;fail_next_create=true;assert(!only_ui.upload_ui(chrome)&&textures.empty()&&fences==0);only_ui.draw_ui();assert(draws==0);assert(only_ui.upload_ui(chrome)&&textures.size()==1&&fences==1);snapshot_all();only_ui.draw_ui();assert(draws==1&&last_texture==textures[0]);}
    assert(textures.empty()&&frees==1&&fences==2);reset_stub();
}
// Clock observations inspect real destination storage as well as fence order:
// wait ends before the first CPU write, copy ends after it, and the unequal
// deterministic intervals cannot be swapped or reported as the entire upload.
std::vector<int64_t> timing_ticks;
std::vector<int> timing_fences;
std::vector<bool> timing_changed;
size_t timing_index=0;
vita2d_texture* timing_texture=nullptr;
int64_t upload_clock(){
    assert(timing_index<timing_ticks.size());
    auto* target=timing_texture?timing_texture:textures.back();
    target->guard_check();timing_fences.push_back(fences);
    timing_changed.push_back(target->storage!=target->expected);
    return timing_ticks[timing_index++];
}
void arm_clock(vita2d_texture* texture,std::vector<int64_t> ticks){
    timing_texture=texture;timing_ticks=std::move(ticks);timing_index=0;
    timing_fences.clear();timing_changed.clear();
}
void timing_checks(){
    using vita_pipeline::UploadTiming;
    reset_stub();j2me_present_vita::Presenter p;
    UploadTiming timing{91,92};
    arm_clock(nullptr,{});
    assert(!p.upload(std::vector<uint8_t>(3),1,1,&timing,upload_clock));
    assert(timing.wait_us==0&&timing.copy_us==0&&timing_index==0&&textures.empty());
    timing={91,92};assert(!p.upload_rgba(std::vector<uint32_t>(1),1,1,&timing,upload_clock));
    assert(timing.wait_us==0&&timing.copy_us==0&&timing_index==0);
    timing={91,92};assert(!p.upload_ui({},&timing,upload_clock));
    assert(timing.wait_us==0&&timing.copy_us==0&&timing_index==0&&fences==0);
    assert(p.init());snapshot_all();auto* game=textures.front();
    std::vector<uint8_t> rgb(12,0x31);
    std::vector<uint32_t> rgba(4,0x71325394u),chrome(1280*720,0x19283746u);
    auto upload=[&](int kind,UploadTiming* sample,vita_pipeline::Clock clock){
        if(kind==0)return p.upload(rgb,2,2,sample,clock);
        if(kind==1)return p.upload_rgba(rgba,2,2,sample,clock);
        return p.upload_ui(chrome,sample,clock);
    };
    auto change_source=[&](int kind){if(kind==0)rgb[0]^=0x7f;else if(kind==1)rgba[0]^=0x10203040u;else chrome[0]^=0x10203040u;};
    for(int kind=0;kind<3;++kind){
        auto* target=kind==2?nullptr:game;int before=fences;
        arm_clock(target,{100,129,136});timing={91,92};change_source(kind);
        assert(upload(kind,&timing,upload_clock));
        assert(timing.wait_us==29&&timing.copy_us==7&&timing_index==3);
        assert((timing_fences==std::vector<int>{before,before+1,before+1}));
        assert((timing_changed==std::vector<bool>{false,false,true}));snapshot_all();
        target=kind==2?textures.back():game;
        // Zero is a valid clock origin, not an unavailable-clock sentinel.
        before=fences;arm_clock(target,{0,11,16});change_source(kind);
        assert(upload(kind,&timing,upload_clock)&&timing.wait_us==11&&timing.copy_us==5);
        assert((timing_fences==std::vector<int>{before,before+1,before+1}));snapshot_all();
        // Backward/unavailable readings clamp only the affected interval.
        for(const auto& ticks:std::vector<std::vector<int64_t>>{{50,40,47},{-1,20,25},{50,60,55}}){
            arm_clock(target,ticks);change_source(kind);assert(upload(kind,&timing,upload_clock));
            const uint64_t wanted_wait=ticks[0]<0||ticks[1]<ticks[0]?0:uint64_t(ticks[1]-ticks[0]);
            const uint64_t wanted_copy=ticks[1]<0||ticks[2]<ticks[1]?0:uint64_t(ticks[2]-ticks[1]);
            assert(timing.wait_us==wanted_wait&&timing.copy_us==wanted_copy&&timing_index==3);snapshot_all();
        }
        // Optional pointer/clock combinations preserve uploads and never sample
        // an unwanted clock. Existing presenter_checks keeps every old call form.
        arm_clock(target,{});timing={91,92};change_source(kind);
        assert(upload(kind,&timing,nullptr)&&timing.wait_us==0&&timing.copy_us==0&&timing_index==0);snapshot_all();
        timing={91,92};change_source(kind);
        const bool default_clock=kind==0?p.upload(rgb,2,2,&timing):kind==1?p.upload_rgba(rgba,2,2,&timing):p.upload_ui(chrome,&timing);
        assert(default_clock&&timing.wait_us==0&&timing.copy_us==0&&timing_index==0);snapshot_all();
        change_source(kind);assert(upload(kind,nullptr,upload_clock)&&timing_index==0);snapshot_all();
        change_source(kind);assert(upload(kind,nullptr,nullptr)&&timing_index==0);snapshot_all();
        const auto stored=target->storage;before=fences;
        auto invalid=[&](){
            timing={91,92};bool ok=kind==0?p.upload(rgb,0,2,&timing,upload_clock):kind==1?p.upload_rgba(rgba,2,641,&timing,upload_clock):p.upload_ui({},&timing,upload_clock);
            assert(!ok&&timing.wait_us==0&&timing.copy_us==0&&timing_index==0&&fences==before&&target->storage==stored);
        };invalid();
        target->missing_data=true;timing={91,92};assert(!upload(kind,&timing,upload_clock));target->missing_data=false;
        assert(timing.wait_us==0&&timing.copy_us==0&&timing_index==0&&fences==before&&target->storage==stored);
    }
    p.shutdown();assert(textures.empty());reset_stub();
    {j2me_present_vita::Presenter ui;fail_next_create=true;timing={91,92};arm_clock(nullptr,{});
        assert(!ui.upload_ui(chrome,&timing,upload_clock)&&timing.wait_us==0&&timing.copy_us==0&&timing_index==0&&textures.empty()&&fences==0);}
    reset_stub();
}
int main(){
    auto r=viewport(240,320,false);assert(r.x==276&&r.y==0&&r.w==408&&r.h==544);
    int x=-1,y=-1;assert(to_game(r,240,320,276,0,x,y)&&x==0&&y==0);
    assert(to_game(r,240,320,683,543,x,y)&&x==239&&y==319);
    assert(!to_game(r,240,320,684,543,x,y));assert(!to_game(r,240,320,275,0,x,y));
    assert(viewport(0,320,false).w==0&&viewport(641,320,false).w==0);
    assert(viewport(240,320,true).w==408&&viewport(240,320,true).x==136);
    assert(viewport(240,320,false,true).w==240);
    assert(viewport(640,640,false,true).w==544); // Oversized canvas still shrinks.
    assert(panel_axis(0,0,1919,960)==0&&panel_axis(1919,0,1919,960)==959);
    assert(panel_axis(-20,0,1919,960)==0&&panel_axis(9999,0,1919,960)==959);
    assert(panel_axis(100,100,2019,960)==0&&panel_axis(2019,100,2019,960)==959);
    assert(panel_axis(1,2,1,960)==0);
    for(const auto& k:keypad())assert(keypad_hit(int(k.rect.x+2),int(k.rect.y+2))==k.code);
    assert(keypad_hit(680,200)==0&&keypad_hit(936,200)==0);
    Keys keys;std::vector<std::pair<int,bool>> edges;
    auto emit=[&](int code,bool up){edges.emplace_back(code,up);};
    keys.update({-1,-1,53,0},emit);assert(edges.size()==2);
    keys.update({53,-1},emit);assert(edges.size()==2); // Two sources, no repeat/false release.
    keys.update({53},emit);assert(edges.size()==3&&edges.back()==std::make_pair(-1,true));
    keys.clear(emit);assert(edges.size()==4&&edges.back()==std::make_pair(53,true));
    keys.clear(emit);assert(edges.size()==4);
    {
        Keys latched;edges.clear();
        auto deliver=[&](std::vector<int> codes){latched.update(std::move(codes),emit);};
        // 1-frame (16 ms) tap stays held across a 60 ms 15-FPS sleep, then releases cleanly.
        latched.poll_latched({-5},true,0,10,deliver);
        assert(edges.size()==1&&edges.back()==std::make_pair(-5,false));
        latched.poll_latched({},true,16000,10,deliver);assert(edges.size()==1);
        latched.poll_latched({},true,50000,11,deliver);assert(edges.size()==1);
        latched.poll_latched({},true,83000,12,deliver);
        assert(edges.size()==2&&edges.back()==std::make_pair(-5,true));
        // Rapid tap A -> tap B flushes release(A) strictly before press(B).
        edges.clear();
        latched.poll_latched({52},true,100000,20,deliver);
        latched.poll_latched({},true,116000,20,deliver);
        latched.poll_latched({53},true,132000,20,deliver);
        assert(edges.size()==3&&edges[0]==std::make_pair(52,false)&&
               edges[1]==std::make_pair(52,true)&&edges[2]==std::make_pair(53,false));
        // Long hold (>=90 ms) releases immediately with zero extra delay.
        latched.poll_latched({53},true,230000,22,deliver);
        latched.poll_latched({},true,246000,22,deliver);
        assert(edges.size()==4&&edges.back()==std::make_pair(53,true));
    }
    Repeat repeat;assert(repeat.poll(1,1,0)==1);assert(repeat.poll(1,1,359)==0);
    assert(repeat.poll(1,1,360)==1&&repeat.poll(1,1,449)==0&&repeat.poll(1,1,450)==1);
    assert(repeat.poll(0,1,451)==0&&repeat.poll(2,1,452)==2&&repeat.poll(2,1,900)==0);
    presenter_checks();
    timing_checks();
}
'''
def compile_unit(directory, header=None):
    directory.mkdir(parents=True, exist_ok=True)
    (directory/"vita2d.h").write_text(SDK)
    (directory/"test.cpp").write_text(UNIT)
    if header is not None:
        (directory/"vita").mkdir()
        (directory/"vita/vita_present.h").write_text(header)
    cmd=shlex.split(os.environ.get("CXX","c++"))+["-std=c++17","-Wall","-Wextra","-Werror","-O2","-I"+str(directory),"-I"+str(ROOT/"src"),"-I"+str(ROOT/"src/vita"),str(directory/"test.cpp"),"-o",str(directory/"test")]
    subprocess.run(cmd,check=True,timeout=45)
    return directory/"test"


def mutant_checks(directory):
    original=(ROOT/"src/vita/vita_present.h").read_text()
    mutations=[
        ("total_as_copy", "timing->copy_us=vita_pipeline::elapsed(copy_start,end);", "timing->copy_us=vita_pipeline::elapsed(wait_start,end);"),
        ("swapped_wait_copy", "timing->wait_us=vita_pipeline::elapsed(wait_start,copy_start);timing->copy_us=vita_pipeline::elapsed(copy_start,end);", "timing->wait_us=vita_pipeline::elapsed(copy_start,end);timing->copy_us=vita_pipeline::elapsed(wait_start,copy_start);"),
        ("stale_timing", "if(timing)*timing={};", "/* deliberately preserve stale timing */"),
        ("removed_upload_fences", "        vita2d_wait_rendering_done();", "        /* deliberately removed upload fence */"),
        ("fence_after_cpu_write", "        if(timing&&clock){const int64_t end=clock();", "        vita2d_wait_rendering_done();\n        if(timing&&clock){const int64_t end=clock();"),
        ("packed_stride", "const unsigned stride=vita2d_texture_get_stride(texture_);", "const unsigned stride=MaxSide*4;"),
        ("rgb_channel_swap", "uint32_t(src[x*3])|(uint32_t(src[x*3+1])<<8)|(uint32_t(src[x*3+2])<<16)", "uint32_t(src[x*3+2])|(uint32_t(src[x*3+1])<<8)|(uint32_t(src[x*3])<<16)"),
        ("rgba_alpha_replacement", "std::memcpy(row,pixels.data()+size_t(y)*w,size_t(w)*4);", "std::memcpy(row,pixels.data()+size_t(y)*w,size_t(w)*4);row[0]|=0xff000000u;"),
        ("cached_ui_fence", "void draw_ui() {if(ui_)", "void draw_ui() {vita2d_wait_rendering_done();if(ui_)"),
    ]
    for name,old,new in mutations:
        if old not in original:
            raise AssertionError("Missing mutation anchor: "+name)
        mutated=original.replace(old,new)
        if name=="fence_after_cpu_write":
            mutated=mutated.replace("        vita2d_wait_rendering_done();\n        const int64_t copy_start", "        const int64_t copy_start")
        binary=compile_unit(directory/name,mutated)
        result=subprocess.run([str(binary)],capture_output=True,text=True,timeout=10)
        if result.returncode==0 or "Assertion" not in result.stderr:
            raise AssertionError("Mutant survived or failed outside assertions: "+name+"\n"+result.stdout+result.stderr)
        print("MUTANT killed="+name,flush=True)
    print("PASS frontend_runtime_negative_controls="+str(len(mutations)),flush=True)


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mutants",action="store_true",help="reject wrong temporary presenter headers without editing production")
    args=parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="pijava-vita-frontend-") as d:
        d=Path(d)
        subprocess.run([str(compile_unit(d/"baseline"))],check=True,timeout=10)
        if args.mutants:mutant_checks(d/"mutants")
    print("Vita frontend PASS: aspect/integer fit, calibrated touch, boundaries, legacy keypad helpers, merged edges, repeat; actual presenter padded-stride RGB/ABGR uploads, fence-before-write, 1280x720 cached UI, 3/4 letterbox transform, separate textures, failure paths and fenced/idempotent dual shutdown; all three optional timing APIs, zero/backward clocks, wait/copy storage scopes, null/reset/failure paths (host-only; no performance claim)")
if __name__=="__main__":main()
