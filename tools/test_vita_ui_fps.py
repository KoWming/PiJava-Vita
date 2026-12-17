#!/usr/bin/env python3
"""Actual Game branch/present excerpt: real fonts/skins, full CPU/padded GPU oracle.
No VM, SDK, device, Native benchmark or performance claim. Fixed underlay is static.
"""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
from test_vita_frontend import SDK
from test_vita_lifecycle import function
ROOT = Path(__file__).resolve().parents[1]
PRELUDE = r'''
#include <array>
#include <cassert>
#include <climits>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <sys/stat.h>
#include "vita/ui_fps.h"
#include "vita/ui_menu_partial.h"
#include "vita/original_ui.h"
#include "vita/vita_present.h"
#include "vita/scanlinesdx.h"
#include "vita/frame_delivery.h"
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#include "host_skin.h"
#pragma GCC diagnostic pop
#define VMS_PLAT(x) x
#define VMS_RS(x) x
namespace j2me_paths {
 std::string root;
 std::string join(const std::string& p){return root+"/"+p;}
 std::string asset(const std::string& p){return root+"/romfs/"+p;}
 int root_entry_stat(const char* name){struct stat st{};return stat(join(name).c_str(),&st);}
}
namespace diag_probe { inline void phase_end(std::string&){} }
std::vector<std::string> lines;void log_line(const std::string& line){lines.push_back(line);}
void log_drain(){}namespace j2melog {void request_flush(){}}
struct Realtime{bool reference=false;}g_vita_realtime;
host_menu::Settings g_menu_settings;
enum class Scene{Game,Library,Editor,LegacyImport};
struct State {
 Scene scene=Scene::Game;bool in_game=false,ui_dirty=true,fps_dirty=false,ui_fps_enabled=true,scanlinesdx_enabled=true,ui_menu_partial_enabled=false,running=true,scrolling=false;
 int target_screen_w=0,target_screen_h=0,active_view_w=240,active_view_h=320;
 int64_t scroll_started=0;
 std::vector<uint8_t> cropped_fb;
 std::vector<uint32_t> chrome,filtered,bezel_cache;
 bool bezel_cache_valid=false,bezel_cache_auto=false,bezel_cache_std_keys=false;
 int bezel_cache_bezel=-1;
 host_keymap::Bindings bezel_cache_bindings{};
 host_font::Font font;host_skin::Cache skin;
 host_keymap::Config mapping;host_controller::Legends legends;vita_ui_fps::Cache fps_cache;
 vita_ui_menu::Cache lib_cache;
 bool ui_fps_diagnostics=false;vita_ui_fps::Observer ui_fps_observer;
 vita_scanlinesdx::Plan scanlinesdx;vita_pipeline::Window pipeline;std::string fps="--";
} s;
static_assert(vita_ui_fps::Cache::PixelBytes==327680);
static_assert(sizeof(vita_ui_fps::Cache)<327800);
j2me_present_vita::Presenter g_presenter;VitaFrameDelivery g_vita_delivery;
std::vector<uint8_t> g_fb;int g_screen_w=240,g_screen_h=320;bool g_fb_dirty=false;
struct Stats{void add(int64_t,int64_t,int64_t,int64_t,int64_t){}} g_present_stats;
int64_t tick=0;int64_t paint_clock_us(){return tick++;}
int64_t monotonic_ms(){return 0;}
int boundaries=0,full_composes=0;bool standard=true;
void audio_refill_boundary(){++boundaries;}
bool standard_game_keys(){return standard;}
int advance(const std::string& text,int px){return s.font.measure(text,px).advance;}
host_menu::Text text_callback(bool centered=false){return centered?host_menu::Text([](int x,int y,const std::string& text,uint32_t c,int px,int w){s.font.draw_centered(s.chrome.data(),1280,x,y,text,c,px,w);}):host_menu::Text([](int x,int y,const std::string& text,uint32_t c,int px,int w){s.font.draw(s.chrome.data(),1280,x,y,text,c,px,w);});}
vita_frontend::Rect active_game_rect(){return {300,32,360,480};}
vita_ui_menu::Snapshot build_library_snapshot(int64_t){return {};}
void draw_library_partial(const host_menu::LibraryPartial&,int64_t,bool){}
void vita2d_start_drawing(){}void vita2d_end_drawing(){}void vita2d_swap_buffers(){}
[[noreturn]] void die(const char* message){throw std::runtime_error(message);}
void draw_ui(int64_t=-1){
 ++full_composes;s.fps_cache.invalidate();s.chrome.resize(1280*720);
 const auto text=text_callback(),center=text_callback(true);
 if(s.scene!=Scene::Game){std::fill(s.chrome.begin(),s.chrome.end(),0xff193743u);return;}
 @GAME@
}
@PRESENT@
@FLUSH@
void configure_ui_fps(){@CONFIG@}
std::vector<unsigned char> bytes(const std::string& p){std::ifstream f(p,std::ios::binary);assert(f);return {std::istreambuf_iterator<char>(f),{}};}
// Independent unchanged full-reference rendering, NOT cache/Layout/prepare.
std::vector<uint32_t> reference(){
 std::vector<uint32_t> frame(1280*720);
 if(s.scene!=Scene::Game){std::fill(frame.begin(),frame.end(),0xff193743u);return frame;}
 auto cb=vita_original_ui::font_callbacks(s.font,frame.data(),1280);
 const int bezel=g_menu_settings.bezel;
 vita_original_ui::render_bezel(frame.data(),1280,bezel,cb.text,s.skin.data(),s.skin.size());
 host_controller::Legends legends;legends.update(s.mapping,standard,bezel,advance);
 if(s.skin.data())legends.render(frame.data(),1280,bezel,cb.text,host_controller::Context::Game,cb.center);
 for(int y=40;y<680;++y)std::fill_n(frame.data()+size_t(y)*1280+400,480,0u);
 if(g_menu_settings.show_fps){
  const auto prefix=s.font.measure("FPS ",24),tens=s.font.measure("8",24),slot=s.font.measure("FPS 88",24),num=s.font.measure(s.fps,24);
  host_menu::render_fps(frame.data(),1280,bezel,s.fps,cb.text,num.ok?num.x:0,prefix.ok?prefix.advance:0,tens.ok?tens.advance:0,slot.ok?slot.w:0,slot.ok?slot.h:0,slot.ok?slot.x:0,slot.ok?slot.y:0);
 }
 return frame;
}
uint64_t hash=14695981039346656037ull;int checks=0,partials=0;
void check(bool partial,bool gpu_retry=false){
 const auto obs=s.ui_fps_observer;
 const bool eligible=!s.ui_dirty&&s.fps_dirty&&s.scene==Scene::Game&&g_menu_settings.show_fps;
 const int full_before=full_composes,before=fences,bound=boundaries;
 present_frame();assert(boundaries==bound+4);assert(!s.ui_dirty&&!s.fps_dirty);
 assert(full_composes==full_before+(partial?0:1));assert(fences==before+1);
 const auto& after=s.ui_fps_observer;
 if(s.ui_fps_diagnostics){
  assert(after.fps_only_eligible==obs.fps_only_eligible+eligible);
  assert(after.full_uploads==obs.full_uploads+!partial&&after.partial_uploads==obs.partial_uploads+partial);
  assert(after.gpu_declines==obs.gpu_declines+gpu_retry);
  assert(after.cache_bounds_declines==obs.cache_bounds_declines+(eligible&&s.ui_fps_enabled&&!partial&&!gpu_retry));
  const auto pixels=after.partial_pixels-obs.partial_pixels,bytes=after.partial_bytes-obs.partial_bytes,rows=after.partial_rows-obs.partial_rows;
  assert((pixels>0)==partial&&bytes==pixels*4&&bytes<=327680&&(rows>0)==partial&&rows<=64);
 }else assert(after.line()==obs.line());
 const auto expected=reference();assert(s.chrome==expected);
 auto* ui=textures.back();assert(ui->width==1280&&ui->height==720&&ui->stride>1280);
 assert(last_texture==ui&&draw_x==0&&draw_y==2&&crop_w==1280&&crop_h==720&&scale_x==.75f&&scale_y==.75f);
 assert(ui->min_filter==SCE_GXM_TEXTURE_FILTER_LINEAR&&ui->mag_filter==SCE_GXM_TEXTURE_FILTER_LINEAR);
 for(int y=0;y<720;++y){for(int x=0;x<1280;++x){uint32_t pixel=expected[size_t(y)*1280+x];assert(ui->data()[size_t(y)*ui->stride+x]==pixel);hash^=pixel;hash*=1099511628211ull;}for(int x=1280;x<ui->stride;++x)assert(ui->data()[size_t(y)*ui->stride+x]==canary);}
 ui->guard_check();snapshot_all();++checks;partials+=partial;const auto pipeline=s.pipeline.take();assert(pipeline.calls==1&&pipeline.ui_wait_us==1&&pipeline.ui_copy_us==1);
}
void full(){s.ui_dirty=true;check(false);}void change(const std::string& text,bool partial=true){s.fps=text;s.fps_dirty=true;check(partial);}
void bounds_checks(){
 std::vector<uint32_t> pixels(1280*720,0);
 for(const std::string text:{"jW","FPS ","--","18446744073709551615","中文"})
 for(int x:{-30,0,7,1270})for(int y:{-20,0,27,710})for(int width:{1,19,1250}){
  std::fill(pixels.begin(),pixels.end(),0);
  auto b=s.font.draw_bounds(x,y,text,24,width);assert(b.ok);
  s.font.draw(pixels.data(),1280,x,y,text,0xffffffffu,24,width);
  for(int yy=0;yy<720;++yy)for(int xx=0;xx<1280;++xx)if(pixels[size_t(yy)*1280+xx])assert(xx>=b.x&&yy>=b.y&&xx<int64_t(b.x)+b.w&&yy<int64_t(b.y)+b.h);
 }
 assert(!s.font.draw_bounds(0,0,"x",257,20).ok);
 assert(!s.font.draw_bounds(0,0,std::string(129,'x'),24,20).ok);
 assert(!vita_ui_fps::valid({0,0,INT_MAX,INT_MAX}));
}
void invalid_uploads(){
 auto* ui=textures.back();const auto stored=ui->storage;const int before=fences;vita_pipeline::UploadTiming timing{4,5};
 for(const auto& r:std::vector<vita_ui_fps::Rect>{{0,0,0,1},{-1,0,1,1},{0,-1,1,1},{1279,0,2,1},{0,719,1,2},{INT_MAX,0,INT_MAX,1},{0,0,1,INT_MAX}}){assert(!g_presenter.upload_ui_region(s.chrome,r.x,r.y,r.w,r.h,&timing,paint_clock_us));assert(timing.wait_us==0&&timing.copy_us==0);}
 assert(!g_presenter.upload_ui_region({},0,0,1,1));
 ui->missing_data=true;assert(!g_presenter.upload_ui_region(s.chrome,0,0,1,1));ui->missing_data=false;
 int stride=ui->stride;ui->stride=1279;assert(!g_presenter.upload_ui_region(s.chrome,0,0,1,1));ui->stride=stride;
 assert(fences==before&&stored==ui->storage);
 j2me_present_vita::Presenter empty;assert(empty.ui_generation()==0&&!empty.upload_ui_region(s.chrome,0,0,1,1));
}
int main(int argc,char** argv){
 assert(argc==3);j2me_paths::root=argv[2];configure_ui_fps();assert(s.ui_fps_enabled&&!s.ui_fps_diagnostics);
 {std::ofstream marker(j2me_paths::join("ui-fps-reference.enable"));marker<<"test";std::ofstream diagnostic(j2me_paths::join("ui-fps-diagnostics.enable"));diagnostic<<"test";}
 assert(s.ui_fps_enabled&&!s.ui_fps_diagnostics); // markers have no live effect without init
 configure_ui_fps();assert(!s.ui_fps_enabled&&s.ui_fps_diagnostics);
 assert(lines.back().find("diagnostics=1")!=std::string::npos);
 s.ui_fps_enabled=true;s.ui_fps_diagnostics=false;j2me_paths::root=argv[1];reset_stub();
 vita_ui_fps::Observer saturated;saturated.partial_bytes=UINT64_MAX-1;vita_ui_fps::Observer::add(saturated.partial_bytes,4);assert(saturated.partial_bytes==UINT64_MAX);
 auto latin=bytes(j2me_paths::asset("font/DejaVuSans.ttf")),cjk=bytes(j2me_paths::asset("font/DroidSansFallbackFull.ttf"));
 assert(s.font.add_font(latin.data(),latin.size())&&s.font.add_font(cjk.data(),cjk.size()));
 bounds_checks();
 // All six real skins, bezel0, absent and malformed-size cached fallbacks.
 for(int mode=0;mode<3;++mode)for(int bezel=0;bezel<7;++bezel)for(bool keys:{false,true}){
  s.ui_fps_diagnostics=!(mode==0&&bezel==0&&!keys);
  s.skin=host_skin::Cache{};s.bezel_cache_valid=false;g_menu_settings.bezel=bezel;standard=keys;
  if(mode){s.skin.select(bezel,[](const std::string&){},[&](const char*,host_skin::Pixels& p,std::string&){if(mode==2)p.assign(9,0x7f312849u);return mode==2;});}
  s.mapping.automatic=keys;s.mapping.bindings=host_keymap::empty_bindings();s.mapping.bindings[host_keymap::N5][0]=host_keymap::A;
  s.legends.invalidate();s.fps="--";g_menu_settings.show_fps=true;full();
  for(const char* text:{"0","7","9","10","9","59","60","99","100","99","120","18446744073709551615","0"})change(text);
  s.fps="999";s.fps_dirty=true;s.fps="8";change("100"); // only committed old footprint matters
  g_menu_settings.show_fps=false;full();change("60",false);g_menu_settings.show_fps=true;full();change("61");
  s.mapping.automatic=!keys;s.legends.invalidate();s.fps="7";s.fps_dirty=true;full();change("100");
 }
 invalid_uploads();
 // Uncertain input/cache/font/texture generations always take the reference.
 change(std::string(21,'9'),false);change("7",false);change("8");
 s.fps_cache.invalidate();change("9",false);change("10");
 assert(s.font.add_font(latin.data(),latin.size()));change("11",false);change("12");
 for(auto scene:{Scene::Editor,Scene::Library,Scene::LegacyImport}){s.scene=scene;full();s.scene=Scene::Game;full();change("120");}
 const auto partial_before_reference=s.ui_fps_observer.partial_uploads;
 s.ui_fps_enabled=false;change("13",false);assert(s.ui_fps_observer.partial_uploads==partial_before_reference);
 s.ui_fps_enabled=true;change("14",false);change("15");
 decline_next_stride=true;s.fps="18";s.fps_dirty=true;check(false,true);change("19"); // bad partial counted as one full, not two successes
 const auto before_failed=s.ui_fps_observer;decline_next_stride=2;s.fps="20";s.fps_dirty=true;
 lines.clear();present_frame();
 assert(!lines.empty()&&lines.back().find("ERROR Vita original UI texture upload failed")!=std::string::npos&&!s.fps_dirty&&s.ui_fps_observer.full_uploads==before_failed.full_uploads&&s.ui_fps_observer.partial_uploads==before_failed.partial_uploads&&s.ui_fps_observer.gpu_declines==before_failed.gpu_declines+1);
 s.fps_dirty=true;check(false);
 const auto cumulative=s.ui_fps_observer.line();lines.clear();flush_log_periodically(9000000,true);
 assert(lines.back()==cumulative&&s.ui_fps_observer.line()==cumulative);
 lines.clear();flush_log_periodically(9000001);assert(lines.empty());flush_log_periodically(10000000,true);assert(lines.back()==cumulative);
 assert(cumulative.find("scope=process_cumulative")!=std::string::npos&&s.ui_fps_observer.partial_rows>0);
 s.ui_fps_diagnostics=false;lines.clear();flush_log_periodically(11000000,true);for(const auto& line:lines)assert(line.find("VITAUIFPSOBS ")!=0);assert(s.ui_fps_observer.line()==cumulative);s.ui_fps_diagnostics=true;
 const auto generation=g_presenter.ui_generation();g_presenter.shutdown();assert(textures.empty()&&g_presenter.ui_generation()==0);
 change("16",false);assert(g_presenter.ui_generation()!=generation);change("17");
 g_presenter.shutdown();fail_next_create=true;s.running=true;s.fps="18";s.fps_dirty=true;
 present_frame();
 assert(!s.running&&textures.empty()&&g_presenter.ui_generation()==0&&!s.fps_dirty);
 s.running=true;s.fps_dirty=true;check(false);change("19");
 g_presenter.shutdown();missing_next_data=true;s.running=true;s.fps="20";s.fps_dirty=true;
 present_frame();
 assert(!s.running&&textures.empty()&&g_presenter.ui_generation()==0&&!s.fps_dirty);
 s.running=true;s.fps_dirty=true;check(false);change("21");
 // Exact same-value cached heartbeat neither writes nor fences/recomposes.
 const int before=fences,full_before=full_composes;const auto stored=textures.back()->storage;present_frame();assert(fences==before&&full_composes==full_before&&textures.back()->storage==stored);snapshot_all();
 g_presenter.shutdown();assert(textures.empty());std::cout<<"PASS full_frames="<<checks<<" partial_frames="<<partials<<" all_pixels=921600 padded_GPU=1 fence_before_write=1 hash="<<std::hex<<hash<<"\n";
}
'''

def source():
    host=(ROOT/'src/vita/vita_host.inc').read_text()
    draw=function(host,'static void draw_ui(int64_t lib_scroll_ms=-1) {')
    game=draw[draw.index('        const int bezel='):]
    assert game.endswith('    }\n}')
    game=game[:-len('    }\n}')]
    # Preserve production Game composition and cache capture verbatim.
    config=host[host.index('    s.ui_fps_enabled=j2me_paths::root_entry_stat('):host.index('    s.ui_menu_partial_enabled=')]
    present=function(host,'static void present_frame() {');flush=function(host,'static void flush_log_periodically(int64_t now,bool force=false) {')
    assert host.count('"ui-fps-diagnostics.enable"')==1 and 'stat(' not in present+flush
    return PRELUDE.replace('@GAME@',game).replace('@PRESENT@',present).replace('@FLUSH@',flush).replace('@CONFIG@',config)

def compile_unit(tmp,unit,sanitize=False,override=None):
    tmp.mkdir(parents=True)
    sdk=SDK.replace('inline unsigned vita2d_texture_get_stride(vita2d_texture* t){return unsigned(t->stride*4);}', 'inline int decline_next_stride=0;inline unsigned vita2d_texture_get_stride(vita2d_texture* t){if(decline_next_stride){--decline_next_stride;return 1;}return unsigned(t->stride*4);}')
    assert sdk!=SDK
    (tmp/'vita2d.h').write_text(sdk);(tmp/'unit.cpp').write_text(unit)
    if override:
        name,text=override;(tmp/'vita').mkdir();(tmp/'vita'/name).write_text(text)
        for name in ('host_font.h','host_menu.h'):
            (tmp/name).write_text('#include "'+str(ROOT/'src'/name)+'"\n')
    flags=['-std=c++17','-O2','-Wall','-Wextra','-Werror','-Wno-misleading-indentation']
    if sanitize: flags+=['-O1','-fsanitize=address,undefined','-fno-omit-frame-pointer']
    subprocess.run([*shlex.split(os.environ.get('CXX','c++')),*flags,'-I'+str(tmp),'-I'+str(ROOT/'src'),'-I'+str(ROOT/'src/vita'),str(tmp/'unit.cpp'),'-o',str(tmp/'unit')],check=True,timeout=60)
    return [str(tmp/'unit'),str(ROOT),str(tmp)]

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sanitize',action='store_true')
    parser.add_argument('--mutants',action='store_true')
    args=parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='vita-ui-fps-') as temp:
        tmp=Path(temp);unit=source()
        subprocess.run(compile_unit(tmp/'baseline',unit,args.sanitize),check=True,timeout=120)
        if args.mutants:
            cases=[
                ('old_ink_not_restored','ui_fps.h','damage=unite(old_,next);','damage=next;'),
                ('panel_only_crop','ui_fps.h','result=unite(unite({p.x,p.y,p.w,p.h},{a.x,a.y,a.w,a.h}),{b.x,b.y,b.w,b.h});','result={p.x,p.y,p.w,p.h};'),
                ('restore_from_composited','ui_fps.h','std::memcpy(chrome.data()+size_t(y)*Width+damage.x,base_.data()+size_t(y)*Width+damage.x,size_t(damage.w)*4);','/* no underlay restoration */;'),
                ('packed_patch_stride','vita_present.h','dst+size_t(row)*stride+size_t(x)*4','dst+size_t(row)*width*4+size_t(x)*4'),
                ('patch_fence_removed','vita_present.h','        vita2d_wait_rendering_done();\n        const int64_t copy_start=timing&&clock?clock():0;\n        for(int row=y;row<y+h;++row)','        /* removed patch fence */\n        const int64_t copy_start=timing&&clock?clock():0;\n        for(int row=y;row<y+h;++row)'),
            ]
            for name,header,old,new in cases:
                original=(ROOT/'src/vita'/header).read_text();assert old in original
                altered=original.replace(old,new)
                result=subprocess.run(compile_unit(tmp/name,unit,override=(header,altered)),capture_output=True,text=True,timeout=120)
                assert result.returncode!=0 and 'Assertion' in result.stderr,(name,result.stdout,result.stderr)
                print('MUTANT killed='+name,flush=True)
if __name__=='__main__':main()
