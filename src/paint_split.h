#pragma once
// Measurement-only paint breakdown. Counts and wall time per Graphics entry,
// default off, never read by a kernel and never serialized.
#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>
namespace paint_split {
enum Kind : int { FillRect=0, DrawImage=1, DrawRegion=2, DrawRGB=3, DrawString=4,
                  DrawLine=5, Triangles=6, OtherGraphics=7, Kinds=8 };
inline bool enabled=false;
inline uint64_t calls[Kinds]{};
inline uint64_t wall_us[Kinds]{};
inline int64_t now_us() {
    return std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
inline int bucket(const std::string& name) {
    if(name=="fillRect")return FillRect;
    if(name=="drawImage")return DrawImage;
    if(name=="drawRegion")return DrawRegion;
    if(name=="drawRGB")return DrawRGB;
    if(name=="drawString"||name=="drawSubstring"||name=="drawChar")return DrawString;
    if(name=="drawLine")return DrawLine;
    if(name=="drawTriangle"||name=="fillTriangle"||name=="drawPolygon"||name=="fillPolygon")return Triangles;
    return OtherGraphics;
}
inline void clear() { for(int i=0;i<Kinds;++i){calls[i]=0;wall_us[i]=0;} }
// Inactive when the caller passes a negative kind, so the disabled path takes no clock.
struct Scope {
    int kind;
    int64_t started;
    explicit Scope(int k) : kind(k), started(k>=0?now_us():0) {}
    ~Scope() {
        if(kind<0)return;
        const int64_t done=now_us();
        ++calls[kind];
        wall_us[kind]+=uint64_t(done>=started?done-started:0);
    }
    Scope(const Scope&)=delete;
    Scope& operator=(const Scope&)=delete;
};
}
