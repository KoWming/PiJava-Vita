#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

// Host-only, fixed viewport effects. No allocation, source writes or VM state.
namespace display_filter {
enum class Filter : int { Original=0, Bilinear, Scale2x, Lcd, Crt, ScanlinesDX };
constexpr int count=6, width=480, height=640;
inline bool valid(Filter filter){return int(filter)>=0&&int(filter)<count;}
inline Filter normalized(Filter filter){return valid(filter)?filter:Filter::Original;}
inline const char* name(Filter filter){
    switch(normalized(filter)){
    case Filter::Bilinear:return "双线性";
    case Filter::Scale2x:return "Scale2x";
    case Filter::Lcd:return "LCD 网格";
    case Filter::Crt:return "CRT 扫描线";
    case Filter::ScanlinesDX:return "ScanlinesDX";
    default:return "原画";
    }
}
namespace detail {
inline uint32_t rgb(const uint8_t* source,int w,int x,int y){
    const auto* p=source+(size_t(y)*w+x)*3;
    return 0xff000000u|uint32_t(p[0])|(uint32_t(p[1])<<8)|(uint32_t(p[2])<<16);
}
inline uint32_t gain(uint32_t c,unsigned numerator,unsigned denominator){
    uint32_t out=0xff000000u;
    for(int shift=0;shift<24;shift+=8)
        out|=std::min(255u,(((c>>shift)&255u)*numerator+denominator/2)/denominator)<<shift;
    return out;
}
inline uint32_t bilinear(const uint8_t* source,int w,int h,int x,int y){
    // Center-aligned coordinates: ((output+.5)*source/output_size)-.5.
    int nx=(2*x+1)*w-width,ny=(2*y+1)*h-height;
    int sx=0,sy=0,fx=0,fy=0;
    if(nx>0){sx=nx/(2*width);fx=nx%(2*width);}
    if(ny>0){sy=ny/(2*height);fy=ny%(2*height);}
    if(sx>=w-1){sx=w-1;fx=0;}
    if(sy>=h-1){sy=h-1;fy=0;}
    const int right=std::min(sx+1,w-1),bottom=std::min(sy+1,h-1);
    const uint32_t c[]={rgb(source,w,sx,sy),rgb(source,w,right,sy),rgb(source,w,sx,bottom),rgb(source,w,right,bottom)};
    const unsigned weights[]={unsigned((2*width-fx)*(2*height-fy)),unsigned(fx*(2*height-fy)),unsigned((2*width-fx)*fy),unsigned(fx*fy)};
    constexpr unsigned denominator=4*width*height;
    uint32_t out=0xff000000u;
    for(int shift=0;shift<24;shift+=8){
        unsigned sum=0;for(int i=0;i<4;++i)sum+=((c[i]>>shift)&255u)*weights[i];
        out|=((sum+denominator/2)/denominator)<<shift;
    }
    return out;
}
inline uint32_t scale2x(const uint8_t* source,int w,int h,int x,int y){
    const int vx=int(int64_t(x)*w*2/width),vy=int(int64_t(y)*h*2/height);
    const int sx=vx/2,sy=vy/2;
    const uint32_t b=rgb(source,w,sx,std::max(0,sy-1)),d=rgb(source,w,std::max(0,sx-1),sy),
        e=rgb(source,w,sx,sy),f=rgb(source,w,std::min(w-1,sx+1),sy),hue=rgb(source,w,sx,std::min(h-1,sy+1));
    if(b==hue||d==f)return e;
    if(!(vy&1))return !(vx&1)?(d==b?d:e):(b==f?f:e);
    return !(vx&1)?(d==hue?d:e):(hue==f?f:e);
}
inline const std::array<uint16_t,48*64>& scanlinesdx_gains(){
    // Formula reference: R-YaTian/DraStic_rev_i18n at
    // 090c4ec0e914f415bf13d38ce642d7ef5918178b,
    // universal/assets/shaders/ScanlinesdX.dsd and .dfx (nearest sampling).
    // amount=170, intensity=.5; .6*1.1*.8*(cos(sum)+cos(diff)).
    // Center UVs reduce to exact integer phases modulo 384. The 48x64
    // period needs only 6 KiB; lazy Q12 storage has no heap/OOM path and
    // removes every trigonometric call from subsequent frame rendering.
    static const std::array<uint16_t,48*64> table=[] {
        std::array<uint16_t,48*64> values{};
        for(int y=0;y<64;++y)for(int x=0;x<48;++x){
            const int sum=(136*x+102*y+119)%384;
            const int delta=136*x-102*y+17;
            const int difference=(delta%384+384)%384; // GLSL fract for negatives.
            const double a=(double(sum)/384.0-.5)*3.1415926*.5;
            const double b=(double(difference)/384.0-.5)*3.1415926*.5;
            values[size_t(y)*48+x]=uint16_t(.6*1.1*.8*(std::cos(a)+std::cos(b))*4096.0+.5);
        }
        return values;
    }();
    return table;
}
}
// Callers validate the fixed destination and logical source before rendering.
// Source RGB888 is tightly packed; output pitch is in uint32_t pixels.
// Wave 4: precompute 1D coordinate LUTs on the stack (eliminating 614,400+
// 64-bit divisions per frame on ARMv7) and specialize per filter, 100% bit-exact.
inline void render(uint32_t* output,size_t pitch,const uint8_t* source,int w,int h,Filter filter){
    filter=normalized(filter);
    if(filter==Filter::Bilinear){
        int sx_t[width],right_t[width],fx_t[width];
        for(int x=0;x<width;++x){
            const int nx=(2*x+1)*w-width;
            int sx=0,fx=0;
            if(nx>0){sx=nx/(2*width);fx=nx%(2*width);}
            if(sx>=w-1){sx=w-1;fx=0;}
            sx_t[x]=sx*3; right_t[x]=std::min(sx+1,w-1)*3; fx_t[x]=fx;
        }
        constexpr unsigned denom=4u*width*height;
        for(int y=0;y<height;++y){
            const int ny=(2*y+1)*h-height;
            int sy=0,fy=0;
            if(ny>0){sy=ny/(2*height);fy=ny%(2*height);}
            if(sy>=h-1){sy=h-1;fy=0;}
            const uint8_t* row0=source+size_t(sy)*size_t(w)*3u;
            const uint8_t* row1=source+size_t(std::min(sy+1,h-1))*size_t(w)*3u;
            const unsigned iy=unsigned(2*height-fy), ufy=unsigned(fy);
            uint32_t* dst=output+size_t(y)*pitch;
            for(int x=0;x<width;++x){
                const uint8_t* p00=row0+sx_t[x], *p10=row0+right_t[x];
                const uint8_t* p01=row1+sx_t[x], *p11=row1+right_t[x];
                const unsigned ufx=unsigned(fx_t[x]), ix=unsigned(2*width-fx_t[x]);
                const unsigned w00=ix*iy, w10=ufx*iy, w01=ix*ufy, w11=ufx*ufy;
                const unsigned r=(p00[0]*w00+p10[0]*w10+p01[0]*w01+p11[0]*w11+denom/2)/denom;
                const unsigned g=(p00[1]*w00+p10[1]*w10+p01[1]*w01+p11[1]*w11+denom/2)/denom;
                const unsigned b=(p00[2]*w00+p10[2]*w10+p01[2]*w01+p11[2]*w11+denom/2)/denom;
                dst[x]=0xff000000u|r|(g<<8)|(b<<16);
            }
        }
        return;
    }
    if(filter==Filter::Scale2x){
        int vx_t[width],sx_t[width],left_t[width],right_t[width];
        for(int x=0;x<width;++x){
            const int vx=int(int64_t(x)*w*2/width);
            const int sx=vx>>1;
            vx_t[x]=vx&1; sx_t[x]=sx*3;
            left_t[x]=std::max(0,sx-1)*3; right_t[x]=std::min(w-1,sx+1)*3;
        }
        auto load3=[](const uint8_t* p)->uint32_t{
            return 0xff000000u|uint32_t(p[0])|(uint32_t(p[1])<<8)|(uint32_t(p[2])<<16);
        };
        for(int y=0;y<height;++y){
            const int vy=int(int64_t(y)*h*2/height);
            const int sy=vy>>1;
            const uint8_t* r_top=source+size_t(std::max(0,sy-1))*size_t(w)*3u;
            const uint8_t* r_mid=source+size_t(sy)*size_t(w)*3u;
            const uint8_t* r_bot=source+size_t(std::min(h-1,sy+1))*size_t(w)*3u;
            uint32_t* dst=output+size_t(y)*pitch;
            const bool odd_y=(vy&1)!=0;
            for(int x=0;x<width;++x){
                const int cx=sx_t[x];
                const uint32_t b=load3(r_top+cx), d=load3(r_mid+left_t[x]),
                    e=load3(r_mid+cx), f=load3(r_mid+right_t[x]), hue=load3(r_bot+cx);
                uint32_t out=e;
                if(b!=hue&&d!=f){
                    if(!odd_y) out=!vx_t[x]?(d==b?d:e):(b==f?f:e);
                    else out=!vx_t[x]?(d==hue?d:e):(hue==f?f:e);
                }
                dst[x]=out;
            }
        }
        return;
    }
    const bool is_dx=(filter==Filter::ScanlinesDX);
    size_t x_off[width], y_off[height];
    for(int x=0;x<width;++x)
        x_off[x]=size_t(is_dx?int(int64_t(2*x+1)*w/(2*width)):int(int64_t(x)*w/width))*3u;
    for(int y=0;y<height;++y)
        y_off[y]=size_t(is_dx?int(int64_t(2*y+1)*h/(2*height)):int(int64_t(y)*h/height))*size_t(w)*3u;

    if(filter==Filter::Original){
        for(int y=0;y<height;++y){
            const uint8_t* row=source+y_off[y];
            uint32_t* dst=output+size_t(y)*pitch;
            for(int x=0;x<width;++x){
                const uint8_t* p=row+x_off[x];
                dst[x]=0xff000000u|uint32_t(p[0])|(uint32_t(p[1])<<8)|(uint32_t(p[2])<<16);
            }
        }
    } else if(filter==Filter::Crt){
        for(int y=0;y<height;++y){
            const uint8_t* row=source+y_off[y];
            uint32_t* dst=output+size_t(y)*pitch;
            if(y&1){
                for(int x=0;x<width;++x){
                    const uint8_t* p=row+x_off[x];
                    const uint32_t r=(unsigned(p[0])*3u)>>2;
                    const uint32_t g=(unsigned(p[1])*3u)>>2;
                    const uint32_t b=(unsigned(p[2])*3u)>>2;
                    dst[x]=0xff000000u|r|(g<<8)|(b<<16);
                }
            } else {
                for(int x=0;x<width;++x){
                    const uint8_t* p=row+x_off[x];
                    dst[x]=0xff000000u|uint32_t(p[0])|(uint32_t(p[1])<<8)|(uint32_t(p[2])<<16);
                }
            }
        }
    } else if(filter==Filter::Lcd){
        for(int y=0;y<height;++y){
            const uint8_t* row=source+y_off[y];
            uint32_t* dst=output+size_t(y)*pitch;
            const bool odd_y=(y&1)!=0;
            for(int x=0;x<width;x+=3){
                // 480 is divisible by 3: unroll exact RGB subpixel triad without modulo!
                const uint8_t* p0=row+x_off[x];
                const uint8_t* p1=row+x_off[x+1];
                const uint8_t* p2=row+x_off[x+2];
                unsigned r0=p0[0], g0=(unsigned(p0[1])*3u)>>2, b0=(unsigned(p0[2])*3u)>>2;
                unsigned r1=(unsigned(p1[0])*3u)>>2, g1=p1[1], b1=(unsigned(p1[2])*3u)>>2;
                unsigned r2=(unsigned(p2[0])*3u)>>2, g2=(unsigned(p2[1])*3u)>>2, b2=p2[2];
                if(odd_y){
                    r0=(r0*7u)>>3; g0=(g0*7u)>>3; b0=(b0*7u)>>3;
                    r1=(r1*7u)>>3; g1=(g1*7u)>>3; b1=(b1*7u)>>3;
                    r2=(r2*7u)>>3; g2=(g2*7u)>>3; b2=(b2*7u)>>3;
                }
                dst[x]  =0xff000000u|r0|(g0<<8)|(b0<<16);
                dst[x+1]=0xff000000u|r1|(g1<<8)|(b1<<16);
                dst[x+2]=0xff000000u|r2|(g2<<8)|(b2<<16);
            }
        }
    } else { // ScanlinesDX
        const auto& gains=detail::scanlinesdx_gains();
        for(int y=0;y<height;++y){
            const uint8_t* row=source+y_off[y];
            uint32_t* dst=output+size_t(y)*pitch;
            const uint16_t* g_row=gains.data()+size_t(y&63)*48u;
            for(int block=0;block<width;block+=48){
                for(int phase=0;phase<48;++phase){
                    const uint8_t* p=row+x_off[block+phase];
                    const unsigned gq=g_row[phase];
                    const unsigned r=std::min(255u,(unsigned(p[0])*gq+2048u)>>12);
                    const unsigned g=std::min(255u,(unsigned(p[1])*gq+2048u)>>12);
                    const unsigned b=std::min(255u,(unsigned(p[2])*gq+2048u)>>12);
                    dst[block+phase]=0xff000000u|r|(g<<8)|(b<<16);
                }
            }
        }
    }
}
}
