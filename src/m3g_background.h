#include "vm_rs_fallback.h"
#ifndef J2ME_M3G_BACKGROUND_H
#define J2ME_M3G_BACKGROUND_H
#include <vector>
 VMS_RS_ACCESSOR(g_m3g_native_backgrounds, uint64_t) VMS_RS_ACCESSOR(g_m3g_native_background_pixels, uint64_t) VMS_RS_ACCESSOR(g_m3g_native_sorts, uint64_t)
template<class S>
static auto m3g_bg_raw_int_write(S& s,int)->decltype(s.raw_int_write_untracked(),s.publish_bulk_element_writes(size_t(0)),(int32_t*)nullptr) {
    return s.raw_int_write_untracked();
}
template<class S>
static int32_t* m3g_bg_raw_int_write(S&,long) { return nullptr; }
template<class S>
static auto m3g_bg_publish_writes(S& s,size_t n,int)->decltype(s.publish_bulk_element_writes(n),void()) {
    s.publish_bulk_element_writes(n);
}
template<class S>
static void m3g_bg_publish_writes(S&,size_t,long) {}
static bool m3g_clear_to_target(int g,int background,int image,bool imageTarget) {
    int cw=0,ch=0,cropx=0,cropy=0,cropw=0,croph=0,modex=0,modey=0,vieww=0,viewh=0,vx=0,vy=0,ox=0,oy=0,l=0,t=0,r=0,b=0,hints=0,iw=0,ih=0;
    if(!m3g_int(background,"cropx","I",cropx)||!m3g_int(background,"cropy","I",cropy)||!m3g_int(background,"cropw","I",cropw)||!m3g_int(background,"croph","I",croph)||
       !m3g_int(background,"modex","I",modex)||!m3g_int(background,"modey","I",modey)||!m3g_int(image,"width","I",iw)||!m3g_int(image,"height","I",ih)||
       !m3g_int(g,"vieww","I",vieww)||!m3g_int(g,"viewh","I",viewh)||!m3g_int(g,"viewx","I",vx)||!m3g_int(g,"viewy","I",vy)||
       !m3g_int(g,"viewClipL","I",l)||!m3g_int(g,"viewClipT","I",t)||!m3g_int(g,"viewClipR","I",r)||!m3g_int(g,"viewClipB","I",b)||!m3g_int(g,"hints","I",hints))return false;
    if(vieww<=0||viewh<=0||iw<=0||ih<=0||int64_t(iw)*ih>INT32_MAX||(modex!=32&&modex!=33)||(modey!=32&&modey!=33))return false;
    ArrayStorage* source=m3g_array(m3g_ref(image,"image","[I"),"[I",size_t(iw)*ih),*dest=nullptr;
    if(imageTarget) {
        int target=m3g_ref(g,"target","Ljava/lang/Object;");
        if(!m3g_int(target,"width","I",cw)||!m3g_int(target,"height","I",ch))return false;
        if(cw<=0||ch<=0||int64_t(cw)*ch>INT32_MAX)return false;
        dest=m3g_array(m3g_ref(target,"image","[I"),"[I",size_t(cw)*ch);
    } else {
        if(!m3g_int(g,"canvasWidth","I",cw)||!m3g_int(g,"canvasHeight","I",ch)||!m3g_int(g,"originX","I",ox)||!m3g_int(g,"originY","I",oy))return false;
        if(cw<=0||ch<=0||int64_t(cw)*ch>INT32_MAX)return false;
        dest=m3g_array(m3g_ref(g,"rasterData","[I"),"[I",size_t(cw)*ch);
    }
    if(!source||!dest)return false;
    if(cropw<=0)cropw=iw;
    if(croph<=0)croph=ih;
    // Java's 16.16 arithmetic wraps at 32 bits. Unsigned operations preserve that
    // behavior without C++ signed-overflow UB, including negative crop origins.
    int32_t sx=int32_t(uint32_t(cropw)<<16)/vieww,sy=int32_t(uint32_t(croph)<<16)/viewh;
    int64_t originX=int64_t(ox)+vx,originY=int64_t(oy)+vy;
    int64_t left=std::max<int64_t>(l,-originX),right=std::min<int64_t>(r,int64_t(cw)-originX);
    int64_t top=std::max<int64_t>(t,-originY),bottom=std::min<int64_t>(b,int64_t(ch)-originY);
    ++VMS_RS(g_m3g_native_backgrounds);if(left>=right||top>=bottom)return true;
    const int cols = int(right - left);
    const int32_t* src_raw = (source != dest) ? static_cast<const ArrayStorage&>(*source).int_data() : nullptr;
    int32_t* dst_raw = (source != dest) ? m3g_bg_raw_int_write(*dest, 0) : nullptr;
    if (src_raw && dst_raw && !(hints & 4) && iw <= (1 << 24) && ih <= (1 << 24)) {
        auto wrap_int = [](int v, int sz, bool rep) -> int {
            if (!rep) return v;
            if ((sz & (sz - 1)) == 0) return int(uint32_t(v) & uint32_t(sz - 1));
            int rem = v % sz;
            return rem < 0 ? rem + sz : rem;
        };
        int stack_x[1024];
        std::vector<int> heap_x;
        int* x_idx = cols <= 1024 ? stack_x : (heap_x.resize(size_t(cols)), heap_x.data());
        int32_t cx = int32_t((uint32_t(cropx) << 16) + uint32_t(left) * uint32_t(sx));
        int valid_cols = 0;
        for (int c = 0; c < cols; ++c, cx = int32_t(uint32_t(cx) + uint32_t(sx))) {
            const int tx = cx >> 16;
            if (modex == 32 && (tx < 0 || tx >= iw)) {
                x_idx[c] = -1;
            } else {
                x_idx[c] = wrap_int(tx, iw, modex == 33);
                ++valid_cols;
            }
        }
        if (valid_cols == 0) return true;
        const bool full_row_valid = (valid_cols == cols);
        // Detect contiguous 1:1 horizontal spans (e.g. sx==65536 scrolling/static 240x320 background).
        int span0_len = 0;
        if (full_row_valid && sx == 65536) {
            span0_len = 1;
            while (span0_len < cols && x_idx[span0_len] == x_idx[span0_len - 1] + 1) ++span0_len;
        }
        bool two_span_contig = (span0_len > 0 && span0_len == cols);
        if (!two_span_contig && span0_len > 0) {
            int rem = span0_len;
            bool ok = true;
            for (int c = rem + 1; c < cols; ++c) {
                if (x_idx[c] != x_idx[c - 1] + 1) { ok = false; break; }
            }
            if (ok) two_span_contig = true;
        }

        uint64_t written = 0;
        int prev_yy = -1;
        int32_t* prev_dst = nullptr;
        for (int y = int(top); y < int(bottom); ++y) {
            const int32_t cy = int32_t((uint32_t(cropy) << 16) + uint32_t(y) * uint32_t(sy));
            const int ty = cy >> 16;
            if (modey == 32 && (ty < 0 || ty >= ih)) continue;
            const int yy = wrap_int(ty, ih, modey == 33);
            int32_t* __restrict__ drow = dst_raw + size_t(originY + y) * size_t(cw) + size_t(originX + left);
            if (full_row_valid && yy == prev_yy && prev_dst) {
                std::memcpy(drow, prev_dst, size_t(cols) * sizeof(int32_t));
                written += uint64_t(cols);
                continue;
            }
            const int32_t* __restrict__ srow = src_raw + size_t(yy) * size_t(iw);
            if (two_span_contig) {
                std::memcpy(drow, srow + x_idx[0], size_t(span0_len) * sizeof(int32_t));
                if (span0_len < cols) {
                    std::memcpy(drow + span0_len, srow + x_idx[span0_len], size_t(cols - span0_len) * sizeof(int32_t));
                }
                written += uint64_t(cols);
            } else if (full_row_valid) {
                for (int c = 0; c < cols; ++c) drow[c] = srow[x_idx[c]];
                written += uint64_t(cols);
            } else {
                for (int c = 0; c < cols; ++c) {
                    const int xx = x_idx[c];
                    if (xx >= 0) drow[c] = srow[xx];
                }
                written += uint64_t(valid_cols);
            }
            prev_yy = yy;
            prev_dst = drow;
        }
        m3g_bg_publish_writes(*dest, size_t(written), 0);
        VMS_RS(g_m3g_native_background_pixels) += written;
        return true;
    }
    for(int y=int(top);y<int(bottom);++y) {
        int32_t cy=int32_t((uint32_t(cropy)<<16)+uint32_t(y)*uint32_t(sy));
        int32_t cx=int32_t((uint32_t(cropx)<<16)+uint32_t(left)*uint32_t(sx));
        int ty=cy>>16;
        for(int x=int(left);x<int(right);++x,cx=int32_t(uint32_t(cx)+uint32_t(sx))) {
            int tx=cx>>16;
            if((modex==32&&(tx<0||tx>=iw))||(modey==32&&(ty<0||ty>=ih)))continue;
            int xx=m3g_wrap(tx,iw,modex==33),yy=m3g_wrap(ty,ih,modey==33);
            uint32_t pixel=source->get(size_t(yy)*iw+xx).i;
            if(hints&4) {
                int amount=(((x^y)&1)<<3)|((y&1)<<2)|(((x^y)&2)<<1)|((y&2)>>1),c[4];m3g_unpack(pixel,c);
                for(int k=1;k<4;++k)c[k]=std::min(255,c[k]+amount);
                pixel=m3g_pack(c);
            }
            dest->set(size_t(originY+y)*cw+size_t(originX+x),Value::of_i(int32_t(pixel)));++VMS_RS(g_m3g_native_background_pixels);
        }
    }
    return true;
}
static bool m3g_sort_front_to_back(int array,int count) {
    if(count<0)return false;
    ArrayStorage* triangles=m3g_array(array,"[Ljavax/microedition/m3g/Triangle;",size_t(count));if(!triangles)return false;
    if(count<2)return true;
    struct Entry {int ref;float z;};std::vector<Entry> order;order.reserve(count);
    for(int i=0;i<count;++i){int ref=triangles->get(i).ref;Value* z=m3g_field(ref,"sortZ","F");if(!z||!std::isfinite(bits_f(z->i)))return false;order.push_back({ref,bits_f(z->i)});}
    // The Java insertion sort moves larger sortZ first and preserves ties.
    std::stable_sort(order.begin(),order.end(),[](const Entry& a,const Entry& b){return a.z>b.z;});
    for(int i=0;i<count;++i)triangles->set(i,Value::of_ref(order[i].ref));
    ++VMS_RS(g_m3g_native_sorts);return true;
}
#endif
