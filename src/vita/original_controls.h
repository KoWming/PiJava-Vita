#pragma once
// Hardware translation only. Stable keymap IDs and original phone keys remain
// shared with the Switch frontend; no Vita-only replacement mapping format.
#include <algorithm>
#include <cstdlib>
#include <cstdint>
#include "../host_keymap.h"
#include "../controller_skin_labels.h"
#include "../logical_screen.h"

namespace vita_original_controls {
inline uint32_t bit(int input) { return uint32_t(1) << input; }
inline uint32_t analog(unsigned lx,unsigned ly,unsigned rx,unsigned ry) {
    uint32_t result=0;
    if(lx<64)result|=bit(host_keymap::SLeft);else if(lx>192)result|=bit(host_keymap::SRight);
    if(ly<64)result|=bit(host_keymap::SUp);else if(ly>192)result|=bit(host_keymap::SDown);
    if(rx<64)result|=bit(host_keymap::RLeft);else if(rx>192)result|=bit(host_keymap::RRight);
    if(ry<64)result|=bit(host_keymap::RUp);else if(ry>192)result|=bit(host_keymap::RDown);
    return result;
}
// Four rear-pad corners replace controls absent on Vita. A large central dead
// zone avoids turning ordinary resting fingers into game input. Coordinates
// have already been calibrated against the rear panel's advertised Aa range.
inline uint32_t rear(int x,int y) {
    if(x<0||x>=960||y<0||y>=544)return 0;
    const bool left=x<240,right=x>=720,top=y<180,bottom=y>=364;
    if(left&&top)return bit(host_keymap::ZL);
    if(right&&top)return bit(host_keymap::ZR);
    if(left&&bottom)return bit(host_keymap::Plus);
    if(right&&bottom)return bit(host_keymap::R3);
    return 0;
}
struct Touch { int input=-1,code=0;bool menu=false; };
inline Touch skin_touch(int bezel,int x,int y) {
    Touch target;
    if(host_controller::mapped_skin(bezel)) {
        for(const auto& a:host_controller::game_layout(bezel)) {
            if(x<a.x-8||x>=a.x+a.w+8||y<a.y-8||y>=a.y+a.h+8)continue;
            if(a.input==host_controller::Menu)target.menu=true;
            else target.input=a.input==host_controller::Zero?host_keymap::R3:a.input;
            return target;
        }
    } else if(bezel>=1&&bezel<=3) {
        // Original phone artwork: left navigation/call buttons and the 3x4
        // numeric bank on the right. Do not add a new keypad or move the canvas.
        if(x>=940&&x<1240&&y>=155&&y<595) {
            static constexpr int codes[4][3]={{49,50,51},{52,53,54},{55,56,57},{42,48,35}};
            target.code=codes[std::min(3,(y-155)/110)][(x-940)/100];return target;
        }
        if(x>=52&&x<325&&y>=185&&y<455) {
            const int dx=x-190,dy=y-320;
            if(dx*dx+dy*dy<52*52)target.code=-5;
            else if(std::abs(dx)>std::abs(dy))target.code=dx<0?-3:-4;
            else target.code=dy<0?-1:-2;
        } else if(x>=52&&x<185&&y>=470&&y<595)target.code=-6;
        else if(x>=195&&x<325&&y>=470&&y<595)target.code=-7;
    }
    return target;
}
inline bool to_original(int x,int y,int& ox,int& oy) {
    if(x<0||x>=960||y<2||y>=542)return false;
    ox=x*4/3;oy=(y-2)*4/3;return true;
}
inline bool to_game(int x,int y,int width,int height,int& gx,int& gy) {
    int ox=0,oy=0;
    return to_original(x,y,ox,oy)&&logical_screen::View(width,height).host_point(ox,oy,gx,gy);
}
inline bool to_game_scaled(int x,int y,int width,int height,int scale_mode,int& gx,int& gy) {
    if(!logical_screen::valid(width,height))return false;
    if(scale_mode==int(logical_screen::DisplayScale::Stretch))return to_game(x,y,width,height,gx,gy);
    const auto vp=logical_screen::fit_viewport(300,32,360,480,width,height,scale_mode);
    if(vp.w<=0||vp.h<=0||x<vp.x||y<vp.y||x>=vp.x+vp.w||y>=vp.y+vp.h)return false;
    gx=int(int64_t(x-vp.x)*width/vp.w);
    gy=int(int64_t(y-vp.y)*height/vp.h);
    return true;
}
inline bool to_game_rotated(int x,int y,int width,int height,int scale_mode,int rotation,int& gx,int& gy) {
    const int rot=((rotation%4)+4)%4;
    if(rot==0)return to_game_scaled(x,y,width,height,scale_mode,gx,gy);
    if(!logical_screen::valid(width,height))return false;
    const auto vp=logical_screen::fit_viewport_rotated(300,32,360,480,width,height,scale_mode,rot);
    if(vp.w<=0||vp.h<=0||x<vp.x||y<vp.y||x>=vp.x+vp.w||y>=vp.y+vp.h)return false;
    const int64_t dx=x-vp.x,dy=y-vp.y;
    const int64_t rx=vp.w-1-dx,ry=vp.h-1-dy;
    if(rot==1) {
        gx=int(dy*width/vp.h);
        gy=int(rx*height/vp.w);
    } else if(rot==2) {
        gx=int(rx*width/vp.w);
        gy=int(ry*height/vp.h);
    } else {
        gx=int(ry*width/vp.h);
        gy=int(dx*height/vp.w);
    }
    return true;
}
} // namespace vita_original_controls
