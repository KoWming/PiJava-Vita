#pragma once
// Vita adaptation of the ORIGINAL PiJava host UI, not a second UI design.
// Paint into an ABGR 1280x720 CPU surface using the shared renderers; upload
// only when dirty and draw it at (0,2), scale 0.75, on the 960x544 Vita screen.
// Font callbacks must rasterize at original coordinates/em sizes (host_font
// with trusted packaged TTFs is suitable). The final GPU scale includes text.
#include "../host_menu.h"
#include "../host_keymap_ui.h"
#include "../chapter_save_ui.h"
#include "vita_button_icons.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>

namespace vita_original_ui {
inline constexpr int width=host_menu::width,height=host_menu::height;
struct Point { int x=-1,y=-1; };
struct Rect {
    int x,y,w,h;
    bool contains(int px,int py) const {
        return px>=x && py>=y && int64_t(px)<int64_t(x)+w && int64_t(py)<int64_t(y)+h;
    }
};
inline constexpr Rect presentation{0,2,960,540};
inline constexpr Rect game{host_menu::game_x,host_menu::game_y,host_menu::game_width,host_menu::game_height};
inline constexpr Rect screen_game{300,32,360,480};

// Pixel-center inverse of the same uniform 3/4 GPU transform. Both letterbox
// rows on each side are excluded; failed conversions do not modify outputs.
inline bool to_original(int sx,int sy,int& x,int& y) {
    if(!presentation.contains(sx,sy))return false;
    x=((sx-presentation.x)*4+2)/3;
    y=((sy-presentation.y)*4+2)/3;
    return true;
}
inline Point to_screen(int x,int y) {
    if(x<0||y<0||x>=width||y>=height)return {};
    return {((2*x+1)*3)/8,presentation.y+((2*y+1)*3)/8};
}
inline Rect screen_rect(const Rect& r) {
    const int x=r.x*3/4,y=r.y*3/4;
    return {x,presentation.y+y,(r.x+r.w)*3/4-x,(r.y+r.h)*3/4-y};
}
inline bool hit_original(const Rect& rect,int sx,int sy) {
    int x=0,y=0;return to_original(sx,sy,x,y)&&rect.contains(x,y);
}

// Keep the existing controller skins and their traced geometry. The two
// special on-screen anchors mean fixed menu and right-stick-click respectively.
// Return the append-only host_keymap::Input ID, or host_controller::Menu, or -1.
inline int controller_hit_original(int bezel,int x,int y) {
    if(!host_controller::mapped_skin(bezel)||x<0||y<0||x>=width||y>=height||game.contains(x,y))return host_keymap::none;
    for(const auto& a:host_controller::game_layout(bezel)) {
        if(Rect{a.x,a.y,a.w,a.h}.contains(x,y))
            return a.input==host_controller::Zero?host_keymap::R3:a.input;
    }
    return host_keymap::none;
}
inline int controller_hit(int bezel,int sx,int sy) {
    int x=0,y=0;return to_original(sx,sy,x,y)?controller_hit_original(bezel,x,y):host_keymap::none;
}

// Only platform instructions are translated, never arbitrary JAR names or
// notes containing unrelated A/B/X characters. State and persistence stay in
// the shared host models / caller; rendering cannot commit a keymap or save.
inline void replace_all(std::string& value,const std::string& from,const std::string& to) {
    size_t at=0;
    while((at=value.find(from,at))!=std::string::npos){value.replace(at,from.size(),to);at+=to.size();}
}
inline std::string platform_text(std::string value) {
    if(value=="已恢复默认，请按 + 保存"||value=="已切换为全局映射，请按 + 保存"||
       value=="已切换为当前游戏映射，请按 + 保存"||value=="已修改，按 + 保存")
        replace_all(value,"按 + 保存","按 SELECT 保存");
    else if(value=="完成后按 A 正常开始游戏，勿用 X 继续旧即时存档。")
        value="完成后按 × 正常开始游戏，勿用 □ 继续旧即时存档。";
    else if(value=="A 确认导入    B 返回选择")value="× 确认导入    ○ 返回选择";
    else if(value=="↑ ↓ 选择  L / R 翻页  A 下一步  B 取消")value="↑ ↓ 选择  L / R 翻页  × 下一步  ○ 取消";
    return value;
}
inline host_menu::Text translated_text(const host_menu::Text& text) {
    if(!text)return {};
    return [text](int x,int y,const std::string& value,uint32_t color,int px,int max_width){
        text(x,y,platform_text(value),color,px,max_width);
    };
}

inline const char* input_name(int input) {
    static constexpr const char* names[]={"×","○","□","L","R","后左上","后右上","后左下","SELECT","后右下",
        "十字↑","十字↓","十字←","十字→","左摇↑","左摇↓","左摇←","左摇→","△","右摇↑","右摇↓","右摇←","右摇→"};
    static_assert(sizeof(names)/sizeof(*names)==host_keymap::InputCount,"Vita labels must cover every stable input ID");
    return input>=0&&input<host_keymap::InputCount?names[input]:"—";
}
inline const char* input_symbol(int input) {
    switch(input) {
    case host_keymap::ZL:return "后↖";
    case host_keymap::ZR:return "后↗";
    case host_keymap::Plus:return "后↙";
    case host_keymap::R3:return "后↘";
    case host_keymap::Minus:return "SEL";
    default:
        if(host_keymap::is_direction(input))return host_keymap::input_symbol(input);
        return input_name(input);
    }
}

// Render user-supplied PlayStation Vita button sprites cleanly with zero halo.
// If frame == nullptr, returns drawn pixel width without drawing.
inline int draw_key_badge(uint32_t* frame,size_t pitch,int cx,int cy,const char* key,int height) {
    using vita_button_icons::Icon;
    if(!key||!*key||height<=0)return 0;
    Icon icon=Icon::Count;
    int target_h=height;
    if(!std::strcmp(key,"A")||!std::strcmp(key,"×"))icon=Icon::Cross;
    else if(!std::strcmp(key,"B")||!std::strcmp(key,"○"))icon=Icon::Circle;
    else if(!std::strcmp(key,"X")||!std::strcmp(key,"□"))icon=Icon::Square;
    else if(!std::strcmp(key,"Y")||!std::strcmp(key,"△"))icon=Icon::Triangle;
    else if(!std::strcmp(key,"L"))icon=Icon::L;
    else if(!std::strcmp(key,"R"))icon=Icon::R;
    else if(!std::strcmp(key,"START")||!std::strcmp(key,"+"))icon=Icon::Start;
    else if(!std::strcmp(key,"SELECT")||!std::strcmp(key,"SEL"))icon=Icon::Select;
    else if(!std::strcmp(key,"DPAD"))icon=Icon::DPad;
    else if(!std::strcmp(key,"LSTICK"))icon=Icon::LStick;
    else if(!std::strcmp(key,"RSTICK"))icon=Icon::RStick;
    else return 0;
    const int w=vita_button_icons::scaled_width(icon,target_h);
    if(frame)vita_button_icons::draw(frame,pitch,cx,cy,target_h,icon);
    return w;
}

inline bool button_icon(uint32_t* frame,size_t pitch,int cx,int cy,char key,
                        const host_menu::CenteredText& center={}) {
    (void)center;
    if(!frame||pitch<size_t(width))return false;
    using vita_button_icons::Icon;
    if(key=='+')return vita_button_icons::draw(frame,pitch,cx,cy,22,Icon::Start);
    if(key=='A')return vita_button_icons::draw(frame,pitch,cx,cy,32,Icon::Cross);
    if(key=='B')return vita_button_icons::draw(frame,pitch,cx,cy,32,Icon::Circle);
    if(key=='X')return vita_button_icons::draw(frame,pitch,cx,cy,32,Icon::Square);
    if(key=='Y')return vita_button_icons::draw(frame,pitch,cx,cy,32,Icon::Triangle);
    return false;
}
inline host_menu::PlatformHints menu_hints(const host_menu::Text& text={},const host_menu::CenteredText& center={}) {
    (void)text;
    host_menu::PlatformHints hints;
    hints.games_hint="请将 JAR 游戏放入 ux0:data/PiJava/games/";
    hints.inherit_key="△";hints.confirm_key="×";hints.back_key="○";
    hints.footer_note="START+SELECT 退出";
    hints.button_icon=[center](uint32_t* f,size_t p,int x,int y,char key){return button_icon(f,p,x,y,key,center);};
    hints.key_badge=[](uint32_t* f,size_t p,int x,int y,const char* key,int h){return draw_key_badge(f,p,x,y,key,h);};
    return hints;
}

inline int draw_keymap_prompt(uint32_t* f,size_t pitch,int cx,int cy,const std::string& key,int size) {
    if(size<=0)return 0;
    int h=size;
    if(key=="SELECT"||key=="SEL"||key=="START"||key=="+")h=std::max(16,size*24/30);
    else if(key=="L"||key=="R")h=std::max(16,size*26/30);
    return draw_key_badge(f,pitch,cx,cy,key.c_str(),h);
}

inline bool draw_keymap_input(uint32_t* f,size_t pitch,int cx,int cy,int input,int size) {
    if(!f||pitch<size_t(width)||size<=0)return false;
    using vita_button_icons::Icon;
    Icon icon=Icon::Count;
    int dir=-1;
    switch(input) {
    case host_keymap::A:icon=Icon::Cross;break;
    case host_keymap::B:icon=Icon::Circle;break;
    case host_keymap::X:icon=Icon::Square;break;
    case host_keymap::Y:icon=Icon::Triangle;break;
    case host_keymap::L:icon=Icon::L;break;
    case host_keymap::R:icon=Icon::R;break;
    case host_keymap::Minus:icon=Icon::Select;break;
    case host_keymap::ZL:icon=Icon::RearTL;break;
    case host_keymap::ZR:icon=Icon::RearTR;break;
    case host_keymap::Plus:icon=Icon::RearBL;break;
    case host_keymap::R3:icon=Icon::RearBR;break;
    case host_keymap::DUp:icon=Icon::DPad;dir=0;break;
    case host_keymap::DDown:icon=Icon::DPad;dir=1;break;
    case host_keymap::DLeft:icon=Icon::DPad;dir=2;break;
    case host_keymap::DRight:icon=Icon::DPad;dir=3;break;
    case host_keymap::SUp:icon=Icon::LStick;dir=0;break;
    case host_keymap::SDown:icon=Icon::LStick;dir=1;break;
    case host_keymap::SLeft:icon=Icon::LStick;dir=2;break;
    case host_keymap::SRight:icon=Icon::LStick;dir=3;break;
    case host_keymap::RUp:icon=Icon::RStick;dir=0;break;
    case host_keymap::RDown:icon=Icon::RStick;dir=1;break;
    case host_keymap::RLeft:icon=Icon::RStick;dir=2;break;
    case host_keymap::RRight:icon=Icon::RStick;dir=3;break;
    default:return false;
    }
    // Keep 3 side-by-side icons inside a 102px phone key cell non-overlapping (size<=24),
    // while giving full aspect breathing room inside 164px slots and choice rows.
    const int max_w=(size<=24)?28:(size<=30?40:78);
    const int max_h=size;
    return vita_button_icons::draw_in_box(f,pitch,cx,cy,max_w,max_h,icon,dir);
}

// Hardware-only preview occupying the original mapping page's preview box.
// It depicts a Vita handheld, not the Switch Pro Controller. Phone grid,
// mapping slots, tabs, sheets and footer are still host_keymap::render.
inline void render_controller(uint32_t* f,size_t pitch,const host_keymap::Config& config,bool standard,int selected,
                              const host_menu::Text& text,const host_menu::CenteredText& center,
                              host_controller::InkMeasure ink_measure=nullptr) {
    (void)ink_measure;
    if(!f||pitch<size_t(width))return;
    using host_menu::color;using host_menu::rect;using vita_button_icons::Icon;
    const auto edge=color(0x141a21),body=color(0x303842),glass=color(0x101820),white=color(0xffffff),muted=color(0xaeb9c7),red=color(0xc81e41);
    host_keymap::rounded(f,pitch,586,209,518,230,48,color(0xcbd4df));
    host_keymap::rounded(f,pitch,588,206,514,230,46,edge);
    host_keymap::rounded(f,pitch,592,210,506,222,43,body);
    host_keymap::rounded(f,pitch,696,230,288,166,6,edge);
    rect(f,pitch,702,236,276,154,glass);
    const auto caption=[&](int x,int y,const std::string& value,uint32_t ink,int px,int max_width) {
        if(center)center(x,y,value,ink,px,max_width);
        else if(text)text(x-max_width/2,y-px/2,value,ink,px,max_width);
    };
    const auto halo_round=[&](int cx,int cy,int radius) {
        host_keymap::rounded(f,pitch,cx-radius,cy-radius,2*radius,2*radius,radius,red);
    };
    const auto halo_box=[&](int cx,int cy,int w,int h,int r) {
        host_keymap::rounded(f,pitch,cx-w/2,cy-h/2,w,h,r,red);
    };
    // Top L/R shoulder triggers.
    if(selected==host_keymap::L)halo_box(648,201,46,29,9);
    if(selected==host_keymap::R)halo_box(1042,201,46,29,9);
    vita_button_icons::draw(f,pitch,648,201,23,Icon::L);
    vita_button_icons::draw(f,pitch,1042,201,23,Icon::R);
    // D-Pad (with directional highlight when DUp..DRight is selected).
    const int d_dir=(selected>=host_keymap::DUp&&selected<=host_keymap::DRight)?(selected-host_keymap::DUp):-1;
    if(d_dir>=0)halo_round(646,267,27);
    vita_button_icons::draw(f,pitch,646,267,46,Icon::DPad,d_dir);
    // Left & Right analog sticks (with directional highlight when selected).
    const int l_dir=(selected>=host_keymap::SUp&&selected<=host_keymap::SRight)?(selected-host_keymap::SUp):-1;
    const int r_dir=(selected>=host_keymap::RUp&&selected<=host_keymap::RRight)?(selected-host_keymap::RUp):-1;
    if(l_dir>=0)halo_round(646,352,25);
    if(r_dir>=0)halo_round(1042,352,25);
    vita_button_icons::draw(f,pitch,646,352,42,Icon::LStick,l_dir);
    vita_button_icons::draw(f,pitch,1042,352,42,Icon::RStick,r_dir);
    // Face-button diamond (△ top, □ left, ○ right, × bottom).
    const auto face=[&](int x,int y,Icon icon,int input) {
        if(selected==input)halo_round(x,y,16);
        vita_button_icons::draw(f,pitch,x,y,26,icon);
    };
    face(1042,243,Icon::Triangle,host_keymap::Y);
    face(1018,267,Icon::Square,host_keymap::X);
    face(1066,267,Icon::Circle,host_keymap::B);
    face(1042,291,Icon::Cross,host_keymap::A);
    // SELECT & START pills.
    if(selected==host_keymap::Minus)halo_box(1014,408,48,24,11);
    vita_button_icons::draw(f,pitch,1014,408,19,Icon::Select);
    vita_button_icons::draw(f,pitch,1068,408,19,Icon::Start);
    caption(646,411,"PS",muted,12,40);
    caption(840,253,"PS Vita",muted,18,250);
    const auto bindings=host_keymap::effective(config,standard);
    std::string phones;
    if(selected>=0&&selected<host_keymap::InputCount) {
        for(int p=0;p<host_keymap::PhoneCount;++p) {
            const auto& slots=bindings[p];
            if(std::find(slots.begin(),slots.end(),selected)!=slots.end()) {
                if(!phones.empty())phones+=" / ";phones+=host_controller::phone_name(p);
            }
        }
    }
    caption(840,283,input_name(selected),white,19,252);
    // This is supplementary preview text; every mapping remains fully shown
    // in the unchanged phone grid and three slots even if this line is clipped.
    caption(840,310,phones.empty()?"未设置":phones,muted,15,252);
    const int rear_ids[]={host_keymap::ZL,host_keymap::ZR,host_keymap::Plus,host_keymap::R3};
    const Icon rear_icons[]={Icon::RearTL,Icon::RearTR,Icon::RearBL,Icon::RearBR};
    const char* rear_names[]={"后左上","后右上","后左下","后右下"};
    for(int i=0;i<4;++i) {
        const int x=716+(i%2)*128,y=333+(i/2)*26;
        host_keymap::rounded(f,pitch,x,y,120,22,6,selected==rear_ids[i]?red:color(0x3c4858));
        vita_button_icons::draw(f,pitch,x+18,y+11,18,rear_icons[i]);
        caption(x+74,y+11,rear_names[i],white,12,76);
    }
}
inline host_keymap::Platform keymap_platform() {
    host_keymap::Platform p;
    p.confirm="×";p.back="○";p.reset="□";p.global="△";p.save="SELECT";
    p.controller="PS Vita";
    p.navigation_hint="方向键选择 · × 确认 · ○ 返回 · START 菜单";
    p.input_name=input_name;p.input_symbol=input_symbol;
    p.draw_prompt=[](uint32_t* f,size_t pitch,int cx,int cy,const std::string& key,int sz){
        return draw_keymap_prompt(f,pitch,cx,cy,key,sz);
    };
    p.draw_input=[](uint32_t* f,size_t pitch,int cx,int cy,int input,int sz){
        return draw_keymap_input(f,pitch,cx,cy,input,sz);
    };
    p.preview=render_controller;
    return p;
}

// These adapters deliberately forward to the actual shared renderers, not a
// transcription of their geometry. The optional hints override is useful for
// exact legacy-output regression tests; production uses the Vita hints above.
inline void render_menu(uint32_t* frame,size_t pitch,const std::vector<std::string>& labels,int selected,
                        host_menu::Focus focus,const host_menu::Settings& settings,const std::string& status,
                        const host_menu::Text& text,const host_menu::CenteredText& center={},
                        const std::string& speed="原生",const std::vector<uint8_t>& saved={},
                        const std::function<int(const std::string&,int)>& advance={},
                        const std::vector<std::string>& details={},int64_t scroll_ms=0,bool* scrolling=nullptr,
                        bool status_error=false,bool status_neutral=true,const host_menu::PlatformHints* hints_override=nullptr,
                        const host_menu::LibraryState* library=nullptr,
                        const host_menu::LibraryPartial* partial=nullptr) {
    const auto hints=hints_override?*hints_override:menu_hints(text,center);
    host_menu::render_menu(frame,pitch,labels,selected,focus,settings,status,text,center,speed,saved,advance,details,scroll_ms,scrolling,status_error,status_neutral,hints,library,partial);
}
inline void render_delete(uint32_t* frame,size_t pitch,const menu_actions::Deletion& state,
                          const host_menu::Text& text,const host_menu::CenteredText& center={}) {
    host_menu::render_delete(frame,pitch,state,text,center,menu_hints(text,center));
}
inline void render_initial_index(uint32_t* frame,size_t pitch,const host_menu::InitialIndexState& state,
                                 const host_menu::Text& text,const host_menu::CenteredText& center={}) {
    host_menu::render_initial_index(frame,pitch,state,text,center,menu_hints(text,center));
}
inline void render_chapter(uint32_t* frame,size_t pitch,const chapter_ui::State& state,const host_menu::Text& text,
                           bool graphic_hints=false) {
    if(graphic_hints) {
        const auto hints=menu_hints(text);
        chapter_ui::render(frame,pitch,state,translated_text(text),&hints);
    } else {
        chapter_ui::render(frame,pitch,state,translated_text(text));
    }
}
inline void render_editor(uint32_t* frame,size_t pitch,const host_keymap::Editor& editor,
                          const host_menu::Text& text,const host_menu::CenteredText& center,
                          const host_keymap::TextRight& right={},host_controller::InkMeasure ink_measure=nullptr,
                          const host_keymap::Platform* platform_override=nullptr) {
    host_keymap::render(frame,pitch,editor,platform_override?text:translated_text(text),center,right,nullptr,ink_measure,
                        platform_override?*platform_override:keymap_platform());
}
inline void render_exit_sheet(uint32_t* frame,size_t pitch,const host_menu::Text& text,
                              const host_menu::CenteredText& center,const std::string& note) {
    host_menu::render_exit_sheet(frame,pitch,text,center,platform_text(note),menu_hints(text,center));
}
inline void render_bezel(uint32_t* frame,size_t pitch,int bezel,const host_menu::Text& text,
                         const uint32_t* texture=nullptr,size_t texture_count=0) {
    host_menu::render_bezel(frame,pitch,bezel,text,texture,texture_count);
}
inline void render_fps(uint32_t* frame,size_t pitch,int bezel,const std::string& value,const host_menu::Text& text,
                       int value_bearing=0,int prefix_advance=0,int tens_advance=0,int slot_w=0,int slot_h=0,int slot_x=0,int slot_y=0) {
    host_menu::render_fps(frame,pitch,bezel,value,text,value_bearing,prefix_advance,tens_advance,slot_w,slot_h,slot_x,slot_y);
}

// Adapts the original trusted-font rasterizer without installing a different
// font renderer or hardcoded 8x8 recreation of the menu. Font bytes must outlive
// the Font, and these callbacks must not outlive either Font or target surface.
struct TextCallbacks {
    host_menu::Text text,center;
    host_keymap::TextRight advance,right;
};
template<class Font> inline TextCallbacks font_callbacks(Font& font,uint32_t* frame,size_t pitch) {
    TextCallbacks result;
    result.text=[&font,frame,pitch](int x,int y,const std::string& s,uint32_t color,int px,int max_width){font.draw(frame,pitch,x,y,s,color,px,max_width,width,height);};
    result.center=[&font,frame,pitch](int x,int y,const std::string& s,uint32_t color,int px,int max_width){font.draw_centered(frame,pitch,x,y,s,color,px,max_width,width,height);};
    result.advance=[&font](const std::string& s,int px){const auto m=font.measure(s,px);return m.ok?m.advance:host_menu::text_advance(s,px);};
    result.right=[&font](const std::string& s,int px){const auto m=font.measure(s,px);return m.ok?m.x+m.w:host_menu::text_advance(s,px);};
    return result;
}
} // namespace vita_original_ui
