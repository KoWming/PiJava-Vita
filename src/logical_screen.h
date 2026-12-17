#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cerrno>
#include <string>
// Java canvas dimensions are independent of the fixed 480x640 host viewport.
namespace logical_screen {
inline bool valid(int w,int h) { return w>=16&&h>=16&&w<=640&&h<=640; }
inline bool parse(std::string text,int& w,int& h) {
    if(text.size()>32)return false;
    if(!text.empty()&&text.back()=='\n')text.pop_back();
    if(!text.empty()&&text.back()=='\r')text.pop_back();
    size_t x=text.find('x');if(x==std::string::npos||x==0||x+1==text.size())return false;
    int a=0,b=0;
    for(size_t i=0;i<text.size();++i) {
        if(i==x)continue;
        if(text[i]<'0'||text[i]>'9')return false;
        int& n=i<x?a:b;n=n*10+(text[i]-'0');if(n>640)return false;
    }
    if(!valid(a,b))return false;w=a;h=b;return true;
}
// Missing sidecar is the default. Bad/unreadable files never select a size.
inline int sidecar(const std::string& jar,int& w,int& h) {
    w=240;h=320;if(jar.empty())return 0;
    const std::string path=jar+".screen";FILE* f=std::fopen(path.c_str(),"rb");
    if(!f)return errno==ENOENT?0:-1;
    char bytes[33];size_t n=std::fread(bytes,1,sizeof(bytes),f);bool ok=!std::ferror(f);ok=std::fclose(f)==0&&ok;
    return ok&&n<=32&&parse(std::string(bytes,n),w,h)?1:-1;
}
inline bool is_standard_dim(int d) {
    switch(d) {
        case 64: case 65: case 80: case 96: case 101: case 120: case 128:
        case 130: case 132: case 160: case 176: case 208: case 220: case 240:
        case 280: case 300: case 320: case 352: case 360: case 400: case 416:
        case 480: case 640: return true;
        default: return false;
    }
}
// Extracts an explicit handset resolution tag such as "(208x208)", "（176×208）",
// "[128x160]", or "_320x240" from a JAR filename stem without false-positiving on
// ordinary titles or version numbers.
inline bool filename_hint(const std::string& jar,int& w,int& h) {
    if(jar.empty())return false;
    size_t slash=jar.find_last_of("/\\");
    std::string stem=slash==std::string::npos?jar:jar.substr(slash+1);
    if(stem.size()>=4) {
        const std::string ext=stem.substr(stem.size()-4);
        if(ext==".jar"||ext==".JAR"||ext==".Jar")stem.resize(stem.size()-4);
    }
    auto is_digit=[](char c){return c>='0'&&c<='9';};
    auto bracket_open=[&](size_t pos){
        if(pos==0)return false;
        const char c=stem[pos-1];
        if(c=='('||c=='['||c=='{')return true;
        if(pos>=3) {
            const unsigned char b0=(unsigned char)stem[pos-3],b1=(unsigned char)stem[pos-2],b2=(unsigned char)stem[pos-1];
            if(b0==0xEF&&b1==0xBC&&b2==0x88)return true; // '（'
            if(b0==0xE3&&b1==0x80&&b2==0x90)return true; // '【'
        }
        return false;
    };
    auto bracket_close=[&](size_t pos){
        if(pos>=stem.size())return false;
        const char c=stem[pos];
        if(c==')'||c==']'||c=='}')return true;
        if(pos+2<stem.size()) {
            const unsigned char b0=(unsigned char)stem[pos],b1=(unsigned char)stem[pos+1],b2=(unsigned char)stem[pos+2];
            if(b0==0xEF&&b1==0xBC&&b2==0x89)return true; // '）'
            if(b0==0xE3&&b1==0x80&&b2==0x91)return true; // '】'
        }
        return false;
    };
    bool found=false;int best_w=240,best_h=320;
    for(size_t i=0;i<stem.size();++i) {
        if(!is_digit(stem[i])||(i>0&&is_digit(stem[i-1])))continue;
        size_t j=i;int a=0;
        while(j<stem.size()&&is_digit(stem[j])&&j-i<4){a=a*10+(stem[j]-'0');++j;}
        if(j==i||(j<stem.size()&&is_digit(stem[j])))continue;
        size_t sep_end=j;
        while(sep_end<stem.size()&&stem[sep_end]==' ')++sep_end;
        size_t k=0;
        if(sep_end<stem.size()&&(stem[sep_end]=='x'||stem[sep_end]=='X'||stem[sep_end]=='*'))k=sep_end+1;
        else if(sep_end+1<stem.size()&&(unsigned char)stem[sep_end]==0xC3&&(unsigned char)stem[sep_end+1]==0x97)k=sep_end+2; // '×'
        if(!k)continue;
        while(k<stem.size()&&stem[k]==' ')++k;
        if(k>=stem.size()||!is_digit(stem[k]))continue;
        size_t m=k;int b=0;
        while(m<stem.size()&&is_digit(stem[m])&&m-k<4){b=b*10+(stem[m]-'0');++m;}
        if(m==k||(m<stem.size()&&is_digit(stem[m])))continue;
        if(!valid(a,b))continue;
        const bool bracketed=bracket_open(i)&&bracket_close(m);
        if((is_standard_dim(a)&&is_standard_dim(b))||(bracketed&&a>=96&&b>=96)) {
            best_w=a;best_h=b;found=true;
        }
    }
    if(found){w=best_w;h=best_h;}
    return found;
}
enum class DisplayScale : int {
    AspectFit = 0,     // 等比适应居中 (default)
    Stretch = 1,       // 拉伸铺满
    IntegerCenter = 2  // 整数倍居中
};
inline constexpr int scale_count = 3;
struct ViewportRect { int x=0,y=0,w=0,h=0; };
inline ViewportRect fit_viewport(int box_x,int box_y,int box_w,int box_h,int src_w,int src_h,int scale_mode) {
    if(box_w<=0||box_h<=0||src_w<=0||src_h<=0)return {box_x,box_y,box_w,box_h};
    if(scale_mode==int(DisplayScale::Stretch))return {box_x,box_y,box_w,box_h};
    if(scale_mode==int(DisplayScale::IntegerCenter)) {
        const int k=std::min(box_w/src_w,box_h/src_h);
        if(k>=1) {
            const int vw=src_w*k,vh=src_h*k;
            return {box_x+(box_w-vw)/2,box_y+(box_h-vh)/2,vw,vh};
        }
    }
    // Default (0) and oversized IntegerCenter fallback: aspect-preserving fit + center.
    const int64_t lhs=int64_t(src_w)*box_h,rhs=int64_t(src_h)*box_w;
    if(lhs==rhs)return {box_x,box_y,box_w,box_h};
    if(lhs>rhs) {
        const int vh=std::max(1,std::min(box_h,int((int64_t(box_w)*src_h+src_w/2)/src_w)));
        return {box_x,box_y+(box_h-vh)/2,box_w,vh};
    }
    const int vw=std::max(1,std::min(box_w,int((int64_t(box_h)*src_w+src_h/2)/src_h)));
    return {box_x+(box_w-vw)/2,box_y,vw,box_h};
}
inline ViewportRect fit_viewport_rotated(int box_x,int box_y,int box_w,int box_h,int src_w,int src_h,int scale_mode,int rotation) {
    const int rot=((rotation%4)+4)%4;
    const int eff_w=(rot&1)?src_h:src_w;
    const int eff_h=(rot&1)?src_w:src_h;
    return fit_viewport(box_x,box_y,box_w,box_h,eff_w,eff_h,scale_mode);
}
struct View {
    // Legacy output policy: fixed 480x640 game viewport. The Java canvas
    // resolution is only the source sampling grid; it never changes the
    // host output rectangle or adds aspect-ratio-dependent letterboxing.
    int x=0,y=0,w=480,h=640,sw=240,sh=320;
    explicit View(int width,int height):sw(width),sh(height) {
        if(!valid(width,height)){w=h=0;return;}
    }
    bool point(int px,int py,int& sx,int& sy) const {
        if(px<0||py<0||px>=w||py>=h)return false;
        sx=int(int64_t(px)*sw/w);sy=int(int64_t(py)*sh/h);return true;
    }
    // No rotation or resolution-dependent fit: all logical canvas sizes are
    // stretched into the same fixed 480x640 host viewport.
    bool host_point(int px,int py,int& sx,int& sy) const {
        if(px<400||py<40||px>=880||py>=680)return false;
        return point(px-400,py-40,sx,sy);
    }
    uint32_t sample(const uint8_t* rgb,int px,int py) const {
        int sx=0,sy=0;if(!point(px,py,sx,sy))return 0xff000000u;
        const auto* p=rgb+(size_t(sy)*sw+sx)*3;
        return uint32_t(p[0])|(uint32_t(p[1])<<8)|(uint32_t(p[2])<<16)|0xff000000u;
    }
};
}
