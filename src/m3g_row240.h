#include "vm_rs_fallback.h"
#ifndef J2ME_M3G_ROW240_H
#define J2ME_M3G_ROW240_H
// SPDX-License-Identifier: GPL-3.0-or-later
// Stage240: one bounded scanline invocation, one prepare, one atomic commit.
// Arithmetic translated from bundled FreeJ2ME Graphics3D and M3GMath.
// The unchanged stage239 kernel remains an independent fallback.
// Exact eight-pixel alignment/perspective/fog arithmetic is retained. No FMA,
// reciprocal substitution, resolution reduction, skipped effects or callbacks.
// All heap references are invocation-local; there is no Java allocation, GC,
// suspension, re-entry, persistent pointer cache, or frame publication here.
#ifndef J2ME_OPT_M3G_ROW240
#define J2ME_OPT_M3G_ROW240 1
#endif
 VMS_RS_ACCESSOR(g_m3g_row240_enabled, bool)
namespace m3g_row240 {
using namespace m3g_span239;
constexpr int MaxPixels=1024;
struct Stats : m3g_span239::Stats { uint64_t subspans=0,max_pixels=0; };
 VMS_RS_NSREF(vms_ref_stats, stats, Stats)
struct Input : m3g_span239::Input {
    bool perspective=false;
    int fog_mode=0;
    float fog_far_norm=0,inv_fog_div=0,fog_density=0;
};
// Java f2i is defined for NaN, infinities and overflow; avoid C++ undefined casts.
static int32_t java_f2i(float f){
    return std::isnan(f)?0:f>=2147483648.0f?INT32_MAX:f<=-2147483648.0f?INT32_MIN:int32_t(f);
}
static float java_exp(float f){
    // Intentionally preserve M3GMath.exp(float), not libm expf.
    return bits_f(java_f2i(add(mul(12102203.0f,f),float(1064866805))));
}
static float clamp_fog(float f){return f<0.0f?0.0f:f>255.0f?255.0f:f;}
static bool draw(int g,int cid,const Input& in) {
    if(!VMS_RS(g_m3g_row240_enabled))return false;
    const bool timed=(++stats.attempts&63u)==1u;
    int64_t start=timed?paint_clock_us():0,prepared=0,rendered=0;
    int reason=Shape;
    auto decline=[&](){++stats.declines[reason];return false;};
    if(in.count<1||in.count>MaxPixels||in.index<0||in.x<0||in.x>1023||in.y<0||in.y>1023||
       in.count>MaxPixels-in.x||in.flags<0||(in.flags&~63))return decline();
    if(!exact_class(g,"javax/microedition/m3g/Graphics3D")){reason=Callback;return decline();}
    auto* pixels=m3g_array(m3g_ref(g,"rasterData","[I"),"[I",size_t(in.index)+in.count);
    auto* depths=m3g_array(m3g_ref(g,"depthBuffer","[S"),"[S",size_t(in.index)+in.count);
    Value* paint=stat(cid,1,"paintPixel","I");
    if(!pixels||!depths||!paint)return decline();
    // Fog lives outside the Java y-loop. Return its POST-row value and final
    // subspan step. No native pointer or row-local value survives this call.
    Value* of=m3g_field(g,"rowFog240","I"),*ofs=m3g_field(g,"rowFogStep240","I");
    if(!of||!ofs)return decline();
    float inv_span[9]={};
    ArrayStorage* inv_table=nullptr;
    if(in.perspective){
        auto* table=stat(cid,19,"INV_SPAN_TABLE","[F");
        auto* values=table?m3g_array(table->ref,"[F",9):nullptr;
        if(!values)return decline();
        inv_table=values;
        for(int i=1;i<=8;++i)inv_span[i]=bits_f(values->get(i).i);
    }
    int alpha_factor;if(!m3g_int(g,"currAlphaFactor","I",alpha_factor)||alpha_factor<0||alpha_factor>256)return decline();
    const char* cn[]={"ALPHA","ALPHA_ADD","MODULATE","MODULATE_X2","PASSTHROUGH"};
    const int comp=kind(m3g_ref(g,"compBlender","Ljavax/microedition/m3g/Graphics3DPipelines$CompositingBlender;"),"javax/microedition/m3g/Graphics3DPipelines$CompositingBlenders","Ljavax/microedition/m3g/Graphics3DPipelines$CompositingBlender;",cn,5);
    const char* tn[]={"NO_UNIT","SINGLE_UNIT","MULTI_UNIT"};
    const int tex=kind(m3g_ref(g,"texMode","Ljavax/microedition/m3g/Graphics3D$TexturingMode;"),"javax/microedition/m3g/Graphics3D$TexturingModes","Ljavax/microedition/m3g/Graphics3D$TexturingMode;",tn,3);
    if(comp<0||tex<=0){reason=Callback;return decline();}
    TextureBatch batch;
    if(in.flags&Texture){
        auto* active=stat(cid,0,"ACTIVE_TEXTURE_UNITS","B");if(!active)return decline();
        if((tex==2&&active->i!=1)||(tex==3&&(active->i<2||active->i>4))||tex==1){reason=Callback;return decline();}
        if(!prepare_texture(cid,active->i,pixels,batch,reason))return decline();
        if(inv_table && (inv_table==batch.cur_s || inv_table==batch.cur_t)){reason=Alias;return decline();}
    }else if(tex!=1){reason=Callback;return decline();}
    Value* delta[4]={};uint32_t colors[4]={},steps[4]={};
    const char* dn[]={"deltaA","deltaR","deltaG","deltaB"};const char* sn[]={"stepA","stepR","stepG","stepB"};
    if(in.flags&Colors)for(int k=0;k<4;++k){
        delta[k]=m3g_field(g,dn[k],"I");auto* s=m3g_field(g,sn[k],"I");if(!delta[k]||!s)return decline();
        colors[k]=uint32_t(delta[k]->i);steps[k]=uint32_t(s->i);
    }
    if(timed)prepared=paint_clock_us();
    uint32_t output[MaxPixels]={};int z_out[MaxPixels]={};
    bool color_write[MaxPixels]={},depth_write[MaxPixels]={};
    uint32_t p=uint32_t(paint->i),fog=uint32_t(in.fog);
    float z=in.z,pw=in.pw,inv=in.inv_pw,inv_step=in.inv_pw_step;
    int fog_step=in.fog_step;
    int next_perspective=0;
    uint64_t dr=0,ar=0,ts=0,ms=0,cw=0,dw=0,subspans=0;
    int32_t* raw_pixels = pixels->int_data();
    int16_t* raw_depths = depths->short_data();
    for(int k=0;k<in.count;++k){
        if(k){z=add(z,in.z_step);pw=add(pw,in.pw_step);inv=add(inv,inv_step);fog+=uint32_t(fog_step);}
        if(in.perspective && k==next_perspective){
            const int len=std::min(in.count-k,8-((in.x+k)&7));
            const float denom=mul(pw,add(pw,mul(in.pw_step,float(len))));
            float inv_denom=bits_f(int_bits(0x7ef127eau-uint32_t(f_bits(denom))));
            inv_denom=mul(inv_denom,sub(2.0f,mul(denom,inv_denom)));
            inv_step=mul(-in.pw_step,inv_denom);
            if(in.flags&Fog){
                const float end=add(inv,mul(inv_step,float(len)));
                float fs,fe;
                if(in.fog_mode==81){ // javax.microedition.m3g.Fog.LINEAR
                    fs=mul(sub(in.fog_far_norm,mul(inv,in.inv_fog_div)),256.0f);
                    fe=mul(sub(in.fog_far_norm,mul(end,in.inv_fog_div)),256.0f);
                }else{
                    fs=mul(java_exp(mul(-in.fog_density,inv)),256.0f);
                    fe=mul(java_exp(mul(-in.fog_density,end)),256.0f);
                }
                fog=uint32_t(java_f2i(mul(clamp_fog(fs),256.0f)));
                fog_step=java_f2i(mul(mul(sub(clamp_fog(fe),mul(float(int_bits(fog)),0.00390625f)),inv_span[len]),256.0f));
            }
            next_perspective+=len;++subspans;
        }
        const int depth=depth_short(z);
        const bool rejected=raw_depths ? (raw_depths[size_t(in.index)+k]<int16_t(depth)) : (depths->get(size_t(in.index)+k).i<depth);
        if(in.flags&Colors){
            if(!rejected){p=0;for(int c=0;c<4;++c)p|=((colors[c]>>16)&255)<<(24-c*8);}
            for(int c=0;c<4;++c)colors[c]+=steps[c];
        }else if(!rejected)p=uint32_t(in.color);
        if(batch.count){
            for(int unit=0;unit<batch.count;++unit){
                auto& u=batch.units[unit];
                if(!rejected){
                    if(!sample_unit(u,batch,inv,in.x+k,in.y,p)){reason=Coordinate;return decline();}
                    ++ts;if(u.mip)++ms;
                }
                u.s=add(u.s,u.ds);u.t=add(u.t,u.dt);
                if(!std::isfinite(u.s)||!std::isfinite(u.t)){reason=Coordinate;return decline();}
            }
        }
        if(rejected){++dr;continue;}
        const int alpha=int(((p>>24)*uint32_t(alpha_factor))>>8);
        if(alpha<in.alpha_threshold){++ar;continue;}
        if(alpha==0)p|=0xff000000u;
        if(in.flags&DepthWrite){depth_write[k]=true;z_out[k]=depth;++dw;}
        if(!(in.flags&ColorWrite))continue;
        if(in.flags&Fog){
            uint32_t amount=uint32_t(sar(fog,8));
            uint32_t rb=(uint32_t(in.fog_rb)+uint32_t(sar(((p&0x00ff00ffu)-uint32_t(in.fog_rb))*amount,8)))&0x00ff00ffu;
            uint32_t gg=uint32_t(in.fog_g)+uint32_t(sar((((p>>8)&255)-uint32_t(in.fog_g))*amount,8));
            p=(p&0xff000000u)|rb|(gg<<8);
        }
        if(in.flags&Dither){
            uint32_t x=uint32_t(in.x+k),y=uint32_t(in.y);
            int d=int((((x^y)&1)<<3)|((y&1)<<2)|(((x^y)&2)<<1)|((y&2)>>1));
            uint32_t out=p&0xff000000u;
            for(unsigned sh:{16u,8u,0u}){int v=int((p>>sh)&255)+d;v=(v|sar(uint32_t(255-v),31))&255;out|=uint32_t(v)<<sh;}
            p=out;
        }
        const uint32_t bg_pix = raw_pixels ? uint32_t(raw_pixels[size_t(in.index)+k]) : uint32_t(pixels->get(size_t(in.index)+k).i);
        output[k]=composite(bg_pix,p,alpha,comp);color_write[k]=true;++cw;
    }
    if(timed)rendered=paint_clock_us();
    // No operation below can fail or invoke Java. All output locations and all
    // read dependencies were validated, and native scratch is now complete.
    for(int k=0;k<in.count;++k){
        if(depth_write[k]){
            if(raw_depths) raw_depths[size_t(in.index)+k] = int16_t(z_out[k]);
            else depths->set(size_t(in.index)+k,Value::of_i(z_out[k]));
        }
        if(color_write[k]){
            if(raw_pixels) raw_pixels[size_t(in.index)+k] = int32_t(output[k]);
            else pixels->set(size_t(in.index)+k,Value::of_i(int_bits(output[k])));
        }
    }
    *paint=Value::of_i(int_bits(p));
    if(in.flags&Colors)for(int k=0;k<4;++k)*delta[k]=Value::of_i(int_bits(colors[k]));
    for(int k=0;k<batch.count;++k){batch.cur_s->set(k,Value::of_i(f_bits(batch.units[k].s)));batch.cur_t->set(k,Value::of_i(f_bits(batch.units[k].t)));}
    *of=Value::of_i(int_bits(fog+uint32_t(fog_step)));*ofs=Value::of_i(fog_step);
    stats.subspans+=subspans;
    stats.max_pixels=std::max(stats.max_pixels,uint64_t(in.count));
    ++stats.calls;stats.pixels+=in.count;stats.texture_samples+=ts;stats.mip_samples+=ms;
    stats.depth_rejects+=dr;stats.alpha_rejects+=ar;stats.color_writes+=cw;stats.depth_writes+=dw;
    if(timed){const int64_t end=paint_clock_us();++stats.timed_calls;
        stats.prepare_us+=uint64_t(prepared-start);stats.raster_us+=uint64_t(rendered-prepared);stats.commit_us+=uint64_t(end-rendered);
        stats.max_sample_us=std::max(stats.max_sample_us,uint64_t(end-start));}
    return true;
}
// Stage242 half-triangle rasterizer: one prepare per half instead of one per
// row. The row body below is a statement-for-statement port of the Java
// renderTriangleHalf row that feeds draw(), including the eight-pixel
// perspective/fog subspan refresh, DDA texture advance and 16.16 vertex colors
// anchored at the Triangle corner. Everything is validated before the first
// pixel; outputs are buffered for the whole half and committed only on
// success, so a decline changes no state and the Java per-row fallback re-runs
// the half from scratch with no partial draws to double-blend.
static float fast_recip242(float x){
    const float y=bits_f(int_bits(0x7EF127EAu-uint32_t(f_bits(x))));
    const float e=sub(1.0f,mul(x,y));
    return mul(mul(y,add(1.0f,e)),add(1.0f,mul(e,e)));  // M3GMath.fastReciprocal
}
struct HalfIn {
    int y_start=0,y_end=0,def_color=0,flags=0,alpha_threshold=0;
    int uses_depth=0,perspective=0,has_colors=0,has_texture=0;
    int fog_rb=0,fog_g=0,fog_mode=0;
    float z_step=0,pw_step=0,depth_offset=0;
    float dxl_dy=0,dxr_dy=0,dzl_dy=0,dpwl_dy=0,xl=0,xr=0,zl=0,pwl=0;
    float fog_far_norm=0,inv_fog_div=0,fog_density=0;
};
static bool draw_half(int g,int cid,int tri,const HalfIn& hin) {
    if(!VMS_RS(g_m3g_row240_enabled))return false;
    const bool timed=(++stats.attempts&63u)==1u;
    int64_t start=timed?paint_clock_us():0,prepared=0,rendered=0;
    int reason=Shape;
    auto decline=[&](){++stats.declines[reason];return false;};
    if(hin.y_start<0||hin.y_end>1024||hin.y_start>hin.y_end||hin.flags<0||(hin.flags&~63))return decline();
    if(!exact_class(g,"javax/microedition/m3g/Graphics3D")){reason=Callback;return decline();}
    int canvas_w=0,ox=0,oy=0,vx=0,vy=0,cl=0,cr=0;
    if(!m3g_int(g,"canvasWidth","I",canvas_w)||!m3g_int(g,"originX","I",ox)||!m3g_int(g,"originY","I",oy)||
       !m3g_int(g,"viewx","I",vx)||!m3g_int(g,"viewy","I",vy)||
       !m3g_int(g,"viewClipL","I",cl)||!m3g_int(g,"viewClipR","I",cr))return decline();
    if(canvas_w<1||canvas_w>MaxPixels||cl<0||cr>canvas_w||cl>=cr)return decline();
    const int64_t last_idx=int64_t(oy+vy+hin.y_end-1)*canvas_w+int64_t(ox+vx)+cr;
    if(last_idx<0||last_idx>=int64_t(MaxPixels)*1024)return decline();
    auto* pixels=m3g_array(m3g_ref(g,"rasterData","[I"),"[I",size_t(last_idx)+1);
    auto* depths=m3g_array(m3g_ref(g,"depthBuffer","[S"),"[S",size_t(last_idx)+1);
    Value* paint=stat(cid,1,"paintPixel","I");
    if(!pixels||!depths||!paint)return decline();
    float inv_span[9]={};
    if(hin.perspective){
        auto* table=stat(cid,19,"INV_SPAN_TABLE","[F");
        auto* values=table?m3g_array(table->ref,"[F",9):nullptr;
        if(!values)return decline();
        for(int i=1;i<=8;++i)inv_span[i]=bits_f(values->get(i).i);
    }
    int alpha_factor;if(!m3g_int(g,"currAlphaFactor","I",alpha_factor)||alpha_factor<0||alpha_factor>256)return decline();
    const char* cn[]={"ALPHA","ALPHA_ADD","MODULATE","MODULATE_X2","PASSTHROUGH"};
    const int comp=kind(m3g_ref(g,"compBlender","Ljavax/microedition/m3g/Graphics3DPipelines$CompositingBlender;"),"javax/microedition/m3g/Graphics3DPipelines$CompositingBlenders","Ljavax/microedition/m3g/Graphics3DPipelines$CompositingBlender;",cn,5);
    const char* tn[]={"NO_UNIT","SINGLE_UNIT","MULTI_UNIT"};
    const int tex=kind(m3g_ref(g,"texMode","Ljavax/microedition/m3g/Graphics3D$TexturingMode;"),"javax/microedition/m3g/Graphics3D$TexturingModes","Ljavax/microedition/m3g/Graphics3D$TexturingMode;",tn,3);
    if(comp<0||tex<=0){reason=Callback;return decline();}
    const int flags=hin.flags;
    float s_row[MaxUnits]={},t_row[MaxUnits]={},s_step[MaxUnits]={},t_step[MaxUnits]={},s_dy[MaxUnits]={},t_dy[MaxUnits]={};
    TextureBatch batch;
    if(flags&Texture){
        auto* active=stat(cid,0,"ACTIVE_TEXTURE_UNITS","B");if(!active)return decline();
        if((tex==2&&active->i!=1)||(tex==3&&(active->i<2||active->i>4))||tex==1){reason=Callback;return decline();}
        if(!prepare_texture(cid,active->i,pixels,batch,reason))return decline();
        // Row-start s/t live in the same float[] fields the fallback loop uses.
        const int units=batch.count;
        auto* sl=m3g_array(m3g_ref(g,"sL","[F"),"[F",size_t(units));
        auto* tl=m3g_array(m3g_ref(g,"tL","[F"),"[F",size_t(units));
        auto* ss=m3g_array(m3g_ref(g,"stepS","[F"),"[F",size_t(units));
        auto* ts=m3g_array(m3g_ref(g,"stepT","[F"),"[F",size_t(units));
        auto* sdy=m3g_array(m3g_ref(g,"dsL_dy","[F"),"[F",size_t(units));
        auto* tdy=m3g_array(m3g_ref(g,"dtL_dy","[F"),"[F",size_t(units));
        if(!sl||!tl||!ss||!ts||!sdy||!tdy)return decline();
        for(int u=0;u<units;++u){
            s_row[u]=bits_f(sl->get(u).i);t_row[u]=bits_f(tl->get(u).i);
            s_step[u]=bits_f(ss->get(u).i);t_step[u]=bits_f(ts->get(u).i);
            s_dy[u]=bits_f(sdy->get(u).i);t_dy[u]=bits_f(tdy->get(u).i);
            if(!std::isfinite(s_row[u])||!std::isfinite(t_row[u])||!std::isfinite(s_step[u])||
               !std::isfinite(t_step[u])||!std::isfinite(s_dy[u])||!std::isfinite(t_dy[u])){reason=Coordinate;return decline();}
        }
    }
    float anchor_x=0,anchor_y=0,step_x[4]={},step_y[4]={};uint32_t anchor_color=0,step_c[4]={};
    if(flags&Colors){
        auto* v=m3g_array(m3g_ref(tri,"v","[F"),"[F",2);
        auto* cols=m3g_array(m3g_ref(tri,"colors","[I"),"[I",1);
        if(!v||!cols)return decline();
        anchor_x=bits_f(v->get(0).i);anchor_y=bits_f(v->get(1).i);anchor_color=uint32_t(cols->get(0).i);
        const char* xn[]={"aStepX","rStepX","gStepX","bStepX"};
        const char* yn[]={"aStepY","rStepY","gStepY","bStepY"};
        for(int c=0;c<4;++c){
            Value* sx=m3g_field(g,xn[c],"F"),*sy=m3g_field(g,yn[c],"F");
            if(!sx||!sy)return decline();
            step_x[c]=bits_f(sx->i);step_y[c]=bits_f(sy->i);
            // Java line ~1076: stepA..B = (int)(xStep * 65536.0f), once per triangle.
            step_c[c]=uint32_t(java_f2i(mul(step_x[c],65536.0f)));
        }
    }
    // Every float consumed by scan conversion must be finite up front so the
    // buffered pixel body can never fail after validation.
    {
        const float checks[]={hin.xl,hin.xr,hin.zl,hin.pwl,hin.dxl_dy,hin.dxr_dy,hin.dzl_dy,hin.dpwl_dy,
                              hin.z_step,hin.pw_step,hin.depth_offset,hin.fog_far_norm,hin.inv_fog_div,hin.fog_density};
        for(const float f:checks)if(!std::isfinite(f)){reason=Coordinate;return decline();}
    }
    if(timed)prepared=paint_clock_us();
    const int rows=hin.y_end-hin.y_start;
    const int64_t total=int64_t(rows)*canvas_w;
    if(total>524288)return decline(); // Giant half: the per-row path amortizes fine.
    std::vector<uint32_t> out(size_t(total),0u);
    std::vector<int32_t> zout(size_t(total),0);
    std::vector<uint8_t> plan(size_t(total),0u); // bit0=color write, bit1=depth write
    int32_t* raw_pixels=pixels->int_data();
    int16_t* raw_depths=depths->short_data();
    float xL=hin.xl,xR=hin.xr,zL=hin.zl,pwL=hin.pwl;
    uint32_t fog=65535u;int fog_step=0;
    const int64_t row_base=int64_t(oy+vy)*canvas_w+ox+vx;
    uint32_t p_last=uint32_t(paint->i);
    uint64_t dr=0,ar=0,tsn=0,msn=0,cwn=0,dwn=0,px=0,max_count=0;
    for(int y=hin.y_start;y<hin.y_end;++y,xL+=hin.dxl_dy,xR+=hin.dxr_dy,zL+=hin.dzl_dy,pwL+=hin.dpwl_dy){
        if(y!=hin.y_start&&(flags&Texture))for(int u=0;u<batch.count;++u){s_row[u]=add(s_row[u],s_dy[u]);t_row[u]=add(t_row[u],t_dy[u]);}
        int ixL=java_f2i(add(xL,0.999999f)),ixR=java_f2i(add(xR,0.999999f));
        if(ixL<cl)ixL=cl;
        if(ixR>cr)ixR=cr;
        if(ixL>=ixR)continue;
        uint32_t colors[4]={};
        if(flags&Colors){
            const float dx=sub(float(ixL),anchor_x),dyv=sub(float(y),anchor_y);
            const unsigned sh[4]={24u,16u,8u,0u};
            for(int c=0;c<4;++c)
                colors[c]=uint32_t(java_f2i(mul(add(add(float(uint32_t(anchor_color>>sh[c])&255u),mul(dx,step_x[c])),mul(dyv,step_y[c])),65536.0f)));
        }
        const int index=int(row_base+int64_t(y)*canvas_w)+ixL,count=ixR-ixL;
        const float diffX=sub(float(ixL),xL);
        float pw=hin.perspective?add(pwL,mul(diffX,hin.pw_step)):0.0f;
        float inv=hin.perspective?fast_recip242(pw):1.0f;
        float inv_step=0.0f;
        float z=hin.uses_depth?add(add(zL,mul(diffX,hin.z_step)),hin.depth_offset):-32768.0f;
        if(flags&Texture)for(int u=0;u<batch.count;++u){
            batch.units[u].s=add(s_row[u],mul(diffX,s_step[u]));
            batch.units[u].t=add(t_row[u],mul(diffX,t_step[u]));
        }
        const size_t out_base=size_t((y-hin.y_start)*canvas_w);
        uint32_t p=uint32_t(paint->i);
        int next_perspective=0;
        px+=uint64_t(count);max_count=std::max(max_count,uint64_t(count));
        for(int k=0;k<count;++k){
            if(k){z=add(z,hin.z_step);pw=add(pw,hin.pw_step);inv=add(inv,inv_step);fog+=uint32_t(fog_step);}
            if(hin.perspective&&k==next_perspective){
                const int len=std::min(count-k,8-((ixL+k)&7));
                const float denom=mul(pw,add(pw,mul(hin.pw_step,float(len))));
                float inv_denom=bits_f(int_bits(0x7ef127eau-uint32_t(f_bits(denom))));
                inv_denom=mul(inv_denom,sub(2.0f,mul(denom,inv_denom)));
                inv_step=mul(-hin.pw_step,inv_denom);
                if(flags&Fog){
                    const float end=add(inv,mul(inv_step,float(len)));
                    float fs,fe;
                    if(hin.fog_mode==81){ // javax.microedition.m3g.Fog.LINEAR
                        fs=mul(sub(hin.fog_far_norm,mul(inv,hin.inv_fog_div)),256.0f);
                        fe=mul(sub(hin.fog_far_norm,mul(end,hin.inv_fog_div)),256.0f);
                    }else{
                        fs=mul(java_exp(mul(-hin.fog_density,inv)),256.0f);
                        fe=mul(java_exp(mul(-hin.fog_density,end)),256.0f);
                    }
                    fog=uint32_t(java_f2i(mul(clamp_fog(fs),256.0f)));
                    fog_step=java_f2i(mul(mul(sub(clamp_fog(fe),mul(float(int_bits(fog)),0.00390625f)),inv_span[len]),256.0f));
                }
                next_perspective+=len;
            }
            const int depth=depth_short(z);
            const bool rejected=raw_depths?(raw_depths[size_t(index)+k]<int16_t(depth)):(depths->get(size_t(index)+k).i<depth);
            if(flags&Colors){
                if(!rejected){p=0;for(int c=0;c<4;++c)p|=((colors[c]>>16)&255)<<(24-c*8);}
                for(int c=0;c<4;++c)colors[c]+=step_c[c];
            }else if(!rejected)p=uint32_t(hin.def_color);
            if(batch.count){
                for(int u=0;u<batch.count;++u){
                    auto& unit=batch.units[u];
                    if(!rejected){
                        if(!sample_unit(unit,batch,inv,ixL+k,y,p)){reason=Coordinate;return decline();}
                        ++tsn;if(unit.mip)++msn;
                    }
                    unit.s=add(unit.s,unit.ds);unit.t=add(unit.t,unit.dt);
                    if(!std::isfinite(unit.s)||!std::isfinite(unit.t)){reason=Coordinate;return decline();}
                }
            }
            if(rejected){++dr;continue;}
            const int alpha=int(((p>>24)*uint32_t(alpha_factor))>>8);
            if(alpha<hin.alpha_threshold){++ar;continue;}
            if(alpha==0)p|=0xff000000u;
            const size_t slot=out_base+size_t(ixL+k);
            if(flags&DepthWrite){plan[slot]|=2;zout[slot]=depth;++dwn;}
            if(!(flags&ColorWrite))continue;
            if(flags&Fog){
                uint32_t amount=uint32_t(sar(fog,8));
                uint32_t rb=(uint32_t(hin.fog_rb)+uint32_t(sar(((p&0x00ff00ffu)-uint32_t(hin.fog_rb))*amount,8)))&0x00ff00ffu;
                uint32_t gg=uint32_t(hin.fog_g)+uint32_t(sar((((p>>8)&255)-uint32_t(hin.fog_g))*amount,8));
                p=(p&0xff000000u)|rb|(gg<<8);
            }
            if(flags&Dither){
                uint32_t x=uint32_t(ixL+k),yy=uint32_t(y);
                int d=int((((x^yy)&1)<<3)|((yy&1)<<2)|(((x^yy)&2)<<1)|((yy&2)>>1));
                uint32_t o=p&0xff000000u;
                for(unsigned sh:{16u,8u,0u}){int v=int((p>>sh)&255)+d;v=(v|sar(uint32_t(255-v),31))&255;o|=uint32_t(v)<<sh;}
                p=o;
            }
            const uint32_t bg_pix=raw_pixels?uint32_t(raw_pixels[size_t(index)+k]):uint32_t(pixels->get(size_t(index)+k).i);
            out[slot]=composite(bg_pix,p,alpha,comp);plan[slot]|=1;++cwn;
            p_last=p;
        }
        fog+=uint32_t(fog_step); // rowFog240 round trip: POST-row value incl. final step
    }
    if(timed)rendered=paint_clock_us();
    // Commit: nothing below can fail; every output was produced with no Java
    // callback, allocation or suspension after validation passed.
    for(int y=hin.y_start;y<hin.y_end;++y){
        const int64_t rowIdx=row_base+int64_t(y)*canvas_w;
        for(int x=cl;x<cr;++x){
            const size_t slot=size_t((y-hin.y_start)*canvas_w+x);
            if(!(plan[slot]&3))continue;
            const size_t at=size_t(rowIdx)+size_t(x);
            if(plan[slot]&2){if(raw_depths)raw_depths[at]=int16_t(zout[slot]);else depths->set(at,Value::of_i(zout[slot]));}
            if(plan[slot]&1){if(raw_pixels)raw_pixels[at]=int32_t(out[slot]);else pixels->set(at,Value::of_i(int_bits(out[slot])));}
        }
    }
    *paint=Value::of_i(int_bits(p_last));
    ++stats.calls;stats.pixels+=px;stats.max_pixels=std::max(stats.max_pixels,max_count);
    if(timed){const int64_t end=paint_clock_us();++stats.timed_calls;
        stats.prepare_us+=uint64_t(prepared-start);stats.raster_us+=uint64_t(rendered-prepared);stats.commit_us+=uint64_t(end-rendered);
        stats.max_sample_us=std::max(stats.max_sample_us,uint64_t(end-start));}
    stats.texture_samples+=tsn;stats.mip_samples+=msn;
    stats.depth_rejects+=dr;stats.alpha_rejects+=ar;stats.color_writes+=cwn;stats.depth_writes+=dwn;
    return true;
}
} // namespace m3g_row240
#endif
