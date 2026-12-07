#!/usr/bin/env python3
"""No-SDK regression of the actual original PiJava UI and its Vita adapter.

Golden frame AND text-callback hashes were captured from the original shared
renderers before adding the optional Vita hardware extension points. No VPK,
VM recompilation, emulation, GPU, downloaded font or third-party Python module
is needed. Packaged trusted TTFs and original skin files are exercised too.
"""
from pathlib import Path
import os
import shlex
import struct
import subprocess
import tempfile
import zlib

ROOT = Path(__file__).resolve().parents[1]
# Filled from the original pre-adapter renderer, not the Vita implementation.
GOLDENS = {
    "menu-empty": ("3d6e1df0702fc349", "2e1cf15bd8ee67e5"),
    "menu-focus-0": ("faf41170ddbffbad", "45f916dfe3ecf2ef"),
    "menu-focus-1": ("8918b4894813bd26", "fc87b33641e060a9"),
    "menu-focus-2": ("9482de46ca1826d2", "6f44478f203603e8"),
    "menu-focus-3": ("6792eeb49f0367fe", "7d5818ff6b11d8dd"),
    "menu-focus-4": ("ab7f6e52f42d2576", "5235de818aed52cb"),
    "menu-error-clamped": ("ec6de801702394a1", "d71bfd48871c8d64"),
    "delete-0-0": ("278c89ca18f4279", "c7914cb48f7fce6c"),
    "delete-0-1": ("ec054a244900fb5d", "3c2535777b064fcc"),
    "delete-1-0": ("c5705a4efd69fb79", "d05f5a2fd1e63f41"),
    "delete-1-1": ("38602420433efa05", "c3d453ee00a5e1fd"),
    "exit-sheet": ("7ae6959cbe0a2ee4", "4305431ce7943b22"),
    "bezel-0": ("52bda05e66a4a325", "cbf29ce484222325"),
    "bezel-1": ("d4b533377482272d", "cbf29ce484222325"),
    "bezel-2": ("c93ba0ea07327d", "cbf29ce484222325"),
    "bezel-3": ("f5a7489dcffdb20d", "cbf29ce484222325"),
    "bezel-4": ("f5a7489dcffdb20d", "cbf29ce484222325"),
    "bezel-5": ("d4b533377482272d", "cbf29ce484222325"),
    "bezel-6": ("c93ba0ea07327d", "cbf29ce484222325"),
    "fps-7": ("4e574ae245dbde11", "c29da3ea9e8211e"),
    "fps-59": ("28ebc573647b5a5", "3ff5ca4c8a65e398"),
    "save-row-0": ("ee71fe9d0036cbc5", "29703430947eff57"),
    "save-row-1": ("ced98384c89b9a11", "f913a1deeb93347b"),
    "save-row-2": ("6baf6157b90ac065", "4c4537299983e55f"),
    "save-confirm-1": ("120baf2eb5709aea", "41c411d2a97e23e9"),
    "save-confirm-2": ("ace9c5fe87e1ae2a", "f7d7c3fbbb191b10"),
    "mapping-phase-0": ("8bc121f03abaed30", "ee6875ed0387e79f"),
    "mapping-phase-1": ("57b761c564f75b6", "8d731f32f0daf24f"),
    "mapping-phase-2": ("a6292295f0c61083", "481eecf40e51a541"),
    "chapter-choose": ("ecc993170127d764", "c1026cb8b839d2c4"),
    "chapter-confirm": ("3518c4085f809400", "eb89cf25d64a18c9"),
}

UNIT = r'''
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>
#include "host_menu.h"
#include "host_keymap_ui.h"
#include "chapter_save_ui.h"
#ifndef PIJAVA_UI_BASELINE
#include "vita/original_ui.h"
#include "host_font.h"
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#include "host_skin.h"
#pragma GCC diagnostic pop
#endif
constexpr size_t pitch=1296;
constexpr uint32_t guard=0x7a392dc5u;
uint64_t hash(const std::string& text) {
    uint64_t h=14695981039346656037ull;
    for(unsigned char c:text){h^=c;h*=1099511628211ull;}return h;
}
struct Canvas {
    std::vector<uint32_t> storage=std::vector<uint32_t>(16+pitch*720+16,guard);
    std::string calls;
    uint32_t* data(){return storage.data()+16;}
    void clear(){for(int y=0;y<720;++y)std::fill(data()+y*pitch,data()+y*pitch+1280,0xff18212bu);calls.clear();}
    void check() {
        for(int i=0;i<16;++i){assert(storage[i]==guard);assert(storage[storage.size()-1-i]==guard);}
        for(int y=0;y<720;++y)for(size_t x=1280;x<pitch;++x)assert(data()[y*pitch+x]==guard);
    }
    void ink(bool centered,int x,int y,const std::string& value,uint32_t color,int px,int max_width) {
        calls+=(centered?"C ":"T ")+std::to_string(x)+" "+std::to_string(y)+" "+value+" "+std::to_string(color)+" "+std::to_string(px)+" "+std::to_string(max_width)+"\n";
        // A deterministic tiny test ink, not the shipped menu's font. It makes
        // clipped/scrolled callback geometry visible in the golden frame too.
        int w=std::max(0,std::min(max_width,int(value.size())*3+7));
        if(centered){x-=w/2;y-=2;}
        for(int yy=0;yy<std::min(5,px);++yy)for(int xx=0;xx<w;++xx)
            if((xx+yy)%3 && x+xx>=0 && x+xx<1280 && y+yy>=0 && y+yy<720)data()[size_t(y+yy)*pitch+x+xx]=color;
    }
    host_menu::Text text(){return [this](int x,int y,const std::string& s,uint32_t c,int px,int w){ink(false,x,y,s,c,px,w);};}
    host_menu::CenteredText center(){return [this](int x,int y,const std::string& s,uint32_t c,int px,int w){ink(true,x,y,s,c,px,w);};}
    uint64_t pixels(){uint64_t h=14695981039346656037ull;for(int y=0;y<720;++y)for(int x=0;x<1280;++x){uint32_t c=data()[size_t(y)*pitch+x];for(int b=0;b<4;++b){h^=(c>>(b*8))&255;h*=1099511628211ull;}}return h;}
    void emit(const std::string& name){check();std::cout<<"G "<<name<<" "<<std::hex<<pixels()<<" "<<hash(calls)<<std::dec<<"\n";clear();}
};
int advance(const std::string& s,int px){return host_menu::text_advance(s,px);}
host_keymap::Editor editor() {
    host_keymap::Editor e;e.open=true;e.page=host_keymap::Page::Keymap;e.standard=true;
    e.draft.automatic=false;e.draft.bindings=host_keymap::empty_bindings();
    for(int p=0;p<host_keymap::PhoneCount;++p)for(int slot=0;slot<host_keymap::SlotCount;++slot)e.draft.bindings[p][slot]=(p*3+slot)%host_keymap::InputCount;
    e.phone=host_keymap::N5;e.slot=1;return e;
}
void original_goldens(const std::string& root) {
    Canvas c;c.clear();auto text=c.text(),center=c.center();host_menu::Settings settings;
    host_menu::render_menu(c.data(),pitch,{},0,host_menu::Focus::Games,settings,"",text,center);
    c.emit("menu-empty");
    std::vector<std::string> labels,details;std::vector<uint8_t> saved(13);
    for(int i=0;i<13;++i){labels.push_back("Game "+std::to_string(i));details.push_back("Manifest name "+std::to_string(i));}
    labels[10]="Selected "+std::string(120,'W')+" 中文";saved[10]=1;
    for(int focus=0;focus<=4;++focus) {
        settings.filter=static_cast<display_filter::Filter>(focus%display_filter::count);settings.bezel=focus+1;settings.show_fps=focus%2==0;
        bool scrolling=false;
        host_menu::render_menu(c.data(),pitch,labels,10,static_cast<host_menu::Focus>(focus),settings,"",text,center,"原生",saved,advance,details,2000,&scrolling);
        assert(scrolling);c.emit("menu-focus-"+std::to_string(focus));
    }
    host_menu::render_menu(c.data(),pitch,labels,99,host_menu::Focus::Games,settings,"读取失败",text,center,"200%",saved,advance,details,0,nullptr,true,false);
    c.emit("menu-error-clamped");
    menu_actions::Deletion deletion;deletion.open=true;deletion.label="保留游戏与存档";
    for(int confirm=0;confirm<2;++confirm)for(int selection=0;selection<2;++selection){deletion.confirming=confirm;deletion.selection=selection;host_menu::render_delete(c.data(),pitch,deletion,text,center);c.emit("delete-"+std::to_string(confirm)+"-"+std::to_string(selection));}
    host_menu::render_exit_sheet(c.data(),pitch,text,center,"原有即时存档");c.emit("exit-sheet");
    for(int bezel=0;bezel<7;++bezel){host_menu::render_bezel(c.data(),pitch,bezel,text);c.emit("bezel-"+std::to_string(bezel));}
    for(int value:{7,59}){host_menu::render_fps(c.data(),pitch,4,std::to_string(value),text,1,45,13,70,24,1,5);c.emit("fps-"+std::to_string(value));}
    auto e=editor();e.page=host_keymap::Page::SaveExit;
    for(int row=0;row<3;++row){e.save_selection=row;host_keymap::render(c.data(),pitch,e,text,center,advance);c.emit("save-row-"+std::to_string(row));}
    for(auto pending:{host_keymap::Pending::Delete,host_keymap::Pending::Exit}){e.pending=pending;host_keymap::render(c.data(),pitch,e,text,center,advance);c.emit("save-confirm-"+std::to_string(int(pending)));}
    e=editor();host_pro::Preview preview;assert(preview.load((root+"/romfs/ui/pro-controller.rgba").c_str()));
    for(auto phase:{host_keymap::Phase::Phone,host_keymap::Phase::Slot,host_keymap::Phase::Choice}){
        e.phase=phase;e.choice=23;e.note="原有映射提示";e.global=phase==host_keymap::Phase::Slot;
        host_keymap::render(c.data(),pitch,e,text,center,advance,&preview);c.emit("mapping-phase-"+std::to_string(int(phase)));
    }
    chapter_ui::State chapter;chapter.open=true;chapter.target_label="第二章";chapter.sources={{"第一章","one.jar"},{"前传","zero.jar"}};
    chapter_ui::render(c.data(),pitch,chapter,text);c.emit("chapter-choose");
    chapter.confirming=true;chapter.stores=3;chapter_ui::render(c.data(),pitch,chapter,text);c.emit("chapter-confirm");
}
#ifndef PIJAVA_UI_BASELINE
void equal(Canvas& a,Canvas& b){a.check();b.check();assert(a.storage==b.storage);assert(a.calls==b.calls);a.clear();b.clear();}
std::vector<unsigned char> bytes(const std::string& path){std::ifstream f(path,std::ios::binary);assert(f);return {std::istreambuf_iterator<char>(f),{}};}
void dump_ppm(const std::string& path,Canvas& c){std::ofstream f(path,std::ios::binary);assert(f);f<<"P6\n1280 720\n255\n";for(int y=0;y<720;++y)for(int x=0;x<1280;++x){uint32_t p=c.data()[size_t(y)*pitch+x];char rgb[]={char(p),char(p>>8),char(p>>16)};f.write(rgb,3);}}
void native_checks(const std::string& root,const std::string& artifacts) {
    using namespace vita_original_ui;
    int successful=0;
    for(int sy=0;sy<544;++sy)for(int sx=0;sx<960;++sx){int x=-19,y=-29;bool ok=to_original(sx,sy,x,y);assert(ok==(sy>=2&&sy<542));if(!ok){assert(x==-19&&y==-29);continue;}++successful;assert(x>=0&&x<1280&&y>=0&&y<720);auto p=to_screen(x,y);assert(p.x==sx&&p.y==sy);}
    assert(successful==960*540);int x=-1,y=-1;assert(!to_original(-1,20,x,y)&&!to_original(960,20,x,y)&&!to_original(0,544,x,y));
    assert(to_original(959,541,x,y)&&x==1279&&y==719);auto r=screen_rect(game);assert(r.x==300&&r.y==32&&r.w==360&&r.h==480);
    for(int bezel=0;bezel<7;++bezel){assert(controller_hit_original(bezel,640,360)==host_keymap::none);if(bezel<4)continue;for(const auto& a:host_controller::game_layout(bezel)){int px=a.x+a.w/2,py=a.y+a.h/2;int expected=a.input==host_controller::Zero?host_keymap::R3:a.input;assert(controller_hit_original(bezel,px,py)==expected);auto p=to_screen(px,py);assert(controller_hit(bezel,p.x,p.y)==expected);}}
#if defined(J2ME_HOST_VITA)
    // Verify PS Vita controller skin face-button diamond and default bindings:
    // left=□(X)=左软(-6), right=○(B)=右软(-7), bottom=×(A)=确认(-5), top=△(Y)=5(53).
    for(bool std_keys:{false,true}) {
        const auto mask=[](int id){return uint32_t(1u)<<id;};
        const host_keymap::Config auto_cfg{};
        assert(host_keymap::codes(auto_cfg,std_keys,mask(host_keymap::X))==std::set<int>({-6}));
        assert(host_keymap::codes(auto_cfg,std_keys,mask(host_keymap::B))==std::set<int>({-7}));
        assert(host_keymap::codes(auto_cfg,std_keys,mask(host_keymap::A))==std::set<int>({-5}));
        assert(host_keymap::codes(auto_cfg,std_keys,mask(host_keymap::Y))==std::set<int>({53}));
        const auto all=host_keymap::codes(auto_cfg,std_keys,(uint32_t(1u)<<host_keymap::InputCount)-1u);
        assert(all.size()==host_keymap::PhoneCount);
        for(int bezel=4;bezel<=6;++bezel) {
            const auto& lay=host_controller::game_layout(bezel);
            std::vector<host_controller::Anchor> face;
            for(const auto& a:lay)if(a.input==host_keymap::A||a.input==host_keymap::B||a.input==host_keymap::X||a.input==host_keymap::Y)face.push_back(a);
            assert(face.size()==4);
            auto top=*std::min_element(face.begin(),face.end(),[](const auto& u,const auto& v){return u.y<v.y;});
            auto bottom=*std::max_element(face.begin(),face.end(),[](const auto& u,const auto& v){return u.y<v.y;});
            auto left=*std::min_element(face.begin(),face.end(),[](const auto& u,const auto& v){return u.x<v.x;});
            auto right=*std::max_element(face.begin(),face.end(),[](const auto& u,const auto& v){return u.x<v.x;});
            assert(top.input==host_keymap::Y&&left.input==host_keymap::X&&right.input==host_keymap::B&&bottom.input==host_keymap::A);
            assert(controller_hit_original(bezel,top.x+top.w/2,top.y+top.h/2)==host_keymap::Y);
            assert(controller_hit_original(bezel,left.x+left.w/2,left.y+left.h/2)==host_keymap::X);
            assert(controller_hit_original(bezel,right.x+right.w/2,right.y+right.h/2)==host_keymap::B);
            assert(controller_hit_original(bezel,bottom.x+bottom.w/2,bottom.y+bottom.h/2)==host_keymap::A);
            host_controller::Legends leg;leg.update(auto_cfg,std_keys,bezel);
            assert(leg.label(top.input).text=="5");
            assert(leg.label(left.input).text=="左软");
            assert(leg.label(right.input).text=="右软");
            assert(leg.label(bottom.input).text=="确认");
        }
    }
#endif
    assert(controller_hit_original(7,150,100)==host_keymap::none&&controller_hit(4,20,0)==host_keymap::none);
    assert(std::string(input_name(host_keymap::A))=="×"&&std::string(input_name(host_keymap::B))=="○"&&std::string(input_name(host_keymap::X))=="□"&&std::string(input_name(host_keymap::Y))=="△");
    for(int i=0;i<host_keymap::InputCount;++i){assert(*input_name(i)&&*input_symbol(i));assert(std::string(input_name(i)).find("Switch")==std::string::npos);}
    assert(keymap_platform().preview);assert(platform_text("已修改，按 + 保存")=="已修改，按 SELECT 保存");
    assert(platform_text("Game ABXY + SELECT")=="Game ABXY + SELECT");
    assert(platform_text("A Game 按 + 保存.jar")=="A Game 按 + 保存.jar");
    assert(platform_text("完成后按 A 正常开始游戏，勿用 X 继续旧即时存档。 ")=="完成后按 A 正常开始游戏，勿用 X 继续旧即时存档。 ");
    assert(platform_text("完成后按 A 正常开始游戏，勿用 X 继续旧即时存档。")=="完成后按 × 正常开始游戏，勿用 □ 继续旧即时存档。");
    Canvas actual,expected;actual.clear();expected.clear();
    auto at=actual.text(),ac=actual.center(),et=expected.text(),ec=expected.center();
    host_menu::Settings settings;std::vector<std::string> labels={"第一章.jar","Second Game.jar"};std::vector<uint8_t> saved={1,0};
    for(int focus=0;focus<=4;++focus){
        auto hints=menu_hints(et,ec);
        host_menu::render_menu(expected.data(),pitch,labels,0,static_cast<host_menu::Focus>(focus),settings,"",et,ec,"原生",saved,advance,{},2300,nullptr,false,true,hints);
        vita_original_ui::render_menu(actual.data(),pitch,labels,0,static_cast<host_menu::Focus>(focus),settings,"",at,ac,"原生",saved,advance,{},2300);
        const std::string footer_color=std::to_string(host_menu::color(0x696969));
        assert(actual.calls.find("T 48 653 ↑ ↓ 选择 "+footer_color+" 18 90\n")!=std::string::npos);
        assert(actual.calls.find("T 500 653 △ 继承存档 "+footer_color+" 18 160\n")!=std::string::npos);
        assert(actual.calls.find("T 690 653 START+SELECT 退出 "+footer_color+" 18 230\n")!=std::string::npos);
        equal(actual,expected);
    }
    host_menu::PlatformHints legacy;
    host_menu::render_menu(expected.data(),pitch,labels,0,host_menu::Focus::Filter,settings,"",et,ec);
    vita_original_ui::render_menu(actual.data(),pitch,labels,0,host_menu::Focus::Filter,settings,"",at,ac,"原生",{}, {}, {},0,nullptr,false,true,&legacy);equal(actual,expected);
    auto e=editor();
    for(int p=0;p<host_keymap::PhoneCount;++p)for(int phase=0;phase<3;++phase){
        e.phone=p;e.phase=static_cast<host_keymap::Phase>(phase);e.choice=(p+phase)%24;
        host_keymap::render(expected.data(),pitch,e,translated_text(et),ec,advance,nullptr,nullptr,keymap_platform());
        render_editor(actual.data(),pitch,e,at,ac,advance);
        assert(actual.calls.find("选择 PS Vita 按键")!=std::string::npos);
        assert(actual.calls.find("选择 Switch 按键")==std::string::npos);
        assert(actual.calls.find("L3 固定菜单")==std::string::npos);
        equal(actual,expected);
    }
    for(int selected=0;selected<host_keymap::InputCount;++selected){render_controller(actual.data(),pitch,e.draft,e.standard,selected,at,ac);actual.check();actual.clear();}
    std::vector<uint32_t> texture(size_t(width)*height);
    for(size_t i=0;i<texture.size();++i)texture[i]=0xff000000u|uint32_t((i*31337)&0xffffff);
    for(int bezel=0;bezel<7;++bezel)for(int mode=0;mode<3;++mode){auto* tex=mode?texture.data():nullptr;size_t count=mode==2?texture.size()-1:texture.size();host_menu::render_bezel(expected.data(),pitch,bezel,et,tex,count);vita_original_ui::render_bezel(actual.data(),pitch,bezel,at,tex,count);equal(actual,expected);}
    for(int bezel=1;bezel<7;++bezel){std::string error;host_skin::Pixels skin;std::string path=host_skin::path(bezel);assert(host_skin::load_file((root+"/romfs/"+path.substr(7)).c_str(),skin,error));host_menu::render_bezel(expected.data(),pitch,bezel,et,skin.data(),skin.size());vita_original_ui::render_bezel(actual.data(),pitch,bezel,at,skin.data(),skin.size());equal(actual,expected);}
    for(int value:{0,7,59,120}){host_menu::render_fps(expected.data(),pitch,4,std::to_string(value),et);vita_original_ui::render_fps(actual.data(),pitch,4,std::to_string(value),at);equal(actual,expected);}
    menu_actions::Deletion deletion;deletion.open=true;deletion.label="保留原有删除功能";
    for(int confirm=0;confirm<2;++confirm){deletion.confirming=confirm;host_menu::render_delete(expected.data(),pitch,deletion,et,ec,menu_hints(et,ec));vita_original_ui::render_delete(actual.data(),pitch,deletion,at,ac);equal(actual,expected);}
    chapter_ui::State chapter;chapter.open=true;chapter.target_label="A game";chapter.sources={{"X Chapter","x.jar"}};
    for(int confirm=0;confirm<2;++confirm){chapter.confirming=confirm;chapter_ui::render(expected.data(),pitch,chapter,translated_text(et));render_chapter(actual.data(),pitch,chapter,at);assert(actual.calls.find("A game")!=std::string::npos);equal(actual,expected);}
    // Actual packaged scalable fonts: original host_font metrics, centered ink,
    // CJK fallback, max-width clipping and grayscale rasterization, not bitmaps.
    auto latin=bytes(root+"/romfs/font/DejaVuSans.ttf"),cjk=bytes(root+"/romfs/font/DroidSansFallbackFull.ttf");host_font::Font font;
    assert(font.add_font(latin.data(),latin.size())&&font.add_font(cjk.data(),cjk.size()));
    auto callbacks=font_callbacks(font,actual.data(),pitch);
    callbacks.text(36,44,"PiJava 中文",host_menu::color(0),29,250);font.draw(expected.data(),pitch,36,44,"PiJava 中文",host_menu::color(0),29,250,width,height);
    callbacks.center(400,250,"× 确认",host_menu::color(0xd91526),24,120);font.draw_centered(expected.data(),pitch,400,250,"× 确认",host_menu::color(0xd91526),24,120,width,height);
    callbacks.text(800,80,"Long clipped 中文 line",host_menu::color(0),24,19);font.draw(expected.data(),pitch,800,80,"Long clipped 中文 line",host_menu::color(0),24,19,width,height);
    for(int yy=75;yy<120;++yy)for(int xx=819;xx<1000;++xx)assert(actual.data()[yy*pitch+xx]==0xff18212bu);
    equal(actual,expected);
    assert(font.measure("中",24).advance>font.measure("?",24).advance);
    auto m=font.measure("游戏原有风格",24);assert(m.ok&&m.w>0&&m.h>0&&callbacks.advance("游戏原有风格",24)==m.advance&&callbacks.right("游戏原有风格",24)==m.x+m.w);
    auto m_sel=font.measure("↑ ↓ 选择",18),m_quit=font.measure("START+SELECT 退出",18);
    assert(m_sel.ok&&m_quit.ok&&m_quit.advance<=230&&690+m_quit.advance<936);
    assert(m_quit.y==m_sel.y&&m_quit.h==m_sel.h);
    std::fill(actual.data(),actual.data()+pitch*720,0xffffffffu);callbacks.text(30,30,"PiJava 游戏",host_menu::color(0),31,300);bool grayscale=false;for(int yy=20;yy<90;++yy)for(int xx=20;xx<400;++xx){uint32_t c=actual.data()[yy*pitch+xx];unsigned r0=c&255,g=(c>>8)&255,b=(c>>16)&255;grayscale|=r0==g&&g==b&&r0>0&&r0<255;}assert(grayscale);
    // Reset row-padding canaries after the intentional whole-surface white fill.
    for(int yy=0;yy<720;++yy)std::fill(actual.data()+yy*pitch+1280,actual.data()+(yy+1)*pitch,guard);actual.clear();
    if(!artifacts.empty()) {
        auto cb=font_callbacks(font,actual.data(),pitch);vita_original_ui::render_menu(actual.data(),pitch,labels,0,host_menu::Focus::Games,settings,"",cb.text,cb.center,"原生",saved,cb.advance);dump_ppm(artifacts+"/menu.ppm",actual);actual.clear();
        e=editor();render_editor(actual.data(),pitch,e,cb.text,cb.center,cb.right);dump_ppm(artifacts+"/mapping.ppm",actual);actual.clear();
        e.page=host_keymap::Page::SaveExit;render_editor(actual.data(),pitch,e,cb.text,cb.center,cb.right);dump_ppm(artifacts+"/save.ppm",actual);actual.clear();
        for(int bezel:{1,4}){std::string error;host_skin::Pixels skin;std::string path=host_skin::path(bezel);assert(host_skin::load_file((root+"/romfs/"+path.substr(7)).c_str(),skin,error));vita_original_ui::render_bezel(actual.data(),pitch,bezel,cb.text,skin.data(),skin.size());host_controller::Legends legends;if(bezel>=4){legends.update(e.draft,e.standard,bezel);legends.render(actual.data(),pitch,bezel,cb.text,host_controller::Context::Game,cb.center);}vita_original_ui::render_fps(actual.data(),pitch,bezel,"60",cb.text);dump_ppm(artifacts+"/bezel-"+std::to_string(bezel)+".ppm",actual);actual.clear();}
#if defined(J2ME_HOST_VITA)
        for(int bezel:{4,5,6}){std::string error;host_skin::Pixels skin;std::string path=host_skin::path(bezel);assert(host_skin::load_file((root+"/romfs/"+path.substr(7)).c_str(),skin,error));vita_original_ui::render_bezel(actual.data(),pitch,bezel,cb.text,skin.data(),skin.size());host_controller::Legends legends;host_keymap::Config auto_cfg{};legends.update(auto_cfg,false,bezel);legends.render(actual.data(),pitch,bezel,cb.text,host_controller::Context::Game,cb.center);vita_original_ui::render_fps(actual.data(),pitch,bezel,"60",cb.text);dump_ppm(artifacts+"/bezel-"+std::to_string(bezel)+"-vita-default.ppm",actual);actual.clear();}
#endif
    }
}
#endif
int main(int argc,char** argv){assert(argc>=2);original_goldens(argv[1]);
#ifndef PIJAVA_UI_BASELINE
native_checks(argv[1],argc>2?argv[2]:"");
#endif
}
'''


def png_from_ppm(path):
    data = path.read_bytes()
    head, rgb = data.split(b"\n255\n", 1)
    assert head == b"P6\n1280 720" and len(rgb) == 1280 * 720 * 3
    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xffffffff)
    rows = b"".join(b"\0" + rgb[y*1280*3:(y+1)*1280*3] for y in range(720))
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 1280, 720, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(rows, 9)) + chunk(b"IEND", b"")
    path.with_suffix(".png").write_bytes(png)


def main():
    import argparse
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--artifacts", type=Path, help="Optional NEW directory for full-resolution original UI PNG fixtures")
    args = parser.parse_args()
    if args.artifacts:
        args.artifacts.mkdir(parents=True, exist_ok=False)
    with tempfile.TemporaryDirectory(prefix="pijava-vita-original-ui-") as tmp:
        tmp = Path(tmp)
        source = tmp / "test.cpp"
        source.write_text(UNIT)
        for suffix, extra_flags in (("default", []), ("vita", ["-DJ2ME_HOST_VITA=1"])):
            binary = tmp / f"test-{suffix}"
            command = shlex.split(os.environ.get("CXX", "c++")) + ["-std=c++17", "-O2", "-Wall", "-Wextra", "-Werror", "-Wno-misleading-indentation", "-I" + str(ROOT/"src")] + extra_flags + [str(source), "-o", str(binary)]
            subprocess.run(command, check=True)
            run = [str(binary), str(ROOT)]
            if args.artifacts:
                run.append(str(args.artifacts.resolve()))
            result = subprocess.run(run, check=True, text=True, stdout=subprocess.PIPE, timeout=60)
            actual = {}
            for line in result.stdout.splitlines():
                mark, name, pixels, calls = line.split()
                assert mark == "G"
                actual[name] = (pixels, calls)
            assert actual == GOLDENS, f"Original UI changed ({suffix}): { {key:(GOLDENS.get(key), actual.get(key)) for key in GOLDENS.keys() | actual.keys() if GOLDENS.get(key)!=actual.get(key)} }"
    if args.artifacts:
        for path in args.artifacts.glob("*.ppm"):
            png_from_ppm(path)
    print(f"Vita original UI PASS: {len(GOLDENS)} original frame+callback goldens, exact shared-renderer reuse, 7 bezels/6 original skins, scalable CJK fonts, Vita controller preview, all 23 input labels, all 19 phone keys, 3 mapping phases, transform/letterbox and traced-skin touch guards")


if __name__ == "__main__":
    main()
