#include "vm_rs_fallback.h"
#ifndef J2ME_M3G_ROW240_H
#define J2ME_M3G_ROW240_H
#include "m3g_p1b_stats.h"
#include "m3g_undo_log.h"
#include "m3g_half_compact.h"
#include "m3g_half_timing.h"
#include "diag_probe.h"
#include "m3g_scratch_payload.h"
#include "m3g_commit_span_control.h"
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif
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
 VMS_RS_ACCESSOR(g_m3g_half_fused_enabled, bool)
namespace m3g_row240 {
using namespace m3g_span239;
constexpr int MaxPixels=1024;
// New complete-call observation tail changes source/RuntimeState ABI extent;
// it does not retroactively validate or reinterpret any historical artifact.
struct Stats : m3g_span239::Stats { uint64_t subspans=0,max_pixels=0; m3g_p1b::Stats p1b{}; m3g_half_compact::State compact{}; m3g_half_timing::State half_call{}; m3g_commit_span::Control commit_span{};;
    uint64_t prep_fields_us=0,prep_texture_us=0,prep_shade_us=0,prep_alloc_us=0,prep_marks=0;
    uint64_t prep_tex_resolve_us=0,prep_tex_units_us=0,prep_tex_arrays_us=0; };
 VMS_RS_NSREF(vms_ref_stats, stats, Stats)
struct Input : m3g_span239::Input {
    bool perspective=false;
    int fog_mode=0;
    float fog_far_norm=0,inv_fog_div=0,fog_density=0;
};
// Java f2i is defined for NaN, infinities and overflow; avoid C++ undefined casts.
static inline int32_t java_f2i(float f){
    if(f>-2147483648.0f&&f<2147483648.0f)return int32_t(f);
    return std::isnan(f)?0:f>=2147483648.0f?INT32_MAX:INT32_MIN;
}
static float java_exp(float f){
    // Intentionally preserve M3GMath.exp(float), not libm expf.
    return bits_f(java_f2i(add(mul(12102203.0f,f),float(1064866805))));
}
static float clamp_fog(float f){return f<0.0f?0.0f:f>255.0f?255.0f:f;}
static bool draw(int g,int cid,const Input& in) {
    m3g_p1b::Invocation probe(stats.p1b,m3g_p1b::Kind::Row,VMS_RS(g_m3g_row240_enabled),paint_clock_us);
    if(!VMS_RS(g_m3g_row240_enabled))return false;
    const bool timed=(++stats.attempts&63u)==1u;
    int64_t start=timed?paint_clock_us():0,prepared=0,rendered=0;
    int reason=Shape;
    auto decline=[&](){++stats.declines[reason];probe.decline(reason);return false;};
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
    probe.prepared(MaxPixels);
    uint32_t output[MaxPixels]={};int z_out[MaxPixels]={};
    bool color_write[MaxPixels]={},depth_write[MaxPixels]={};
    probe.scratch_ready();
    probe.span(uint64_t(in.count));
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
    probe.raster_done(uint64_t(in.count));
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
    probe.committed();
    stats.subspans+=subspans;
    stats.max_pixels=std::max(stats.max_pixels,uint64_t(in.count));
    ++stats.calls;stats.pixels+=in.count;stats.texture_samples+=ts;stats.mip_samples+=ms;
    stats.depth_rejects+=dr;stats.alpha_rejects+=ar;stats.color_writes+=cw;stats.depth_writes+=dw;
    if(timed){const int64_t end=paint_clock_us();++stats.timed_calls;
        stats.prepare_us+=uint64_t(prepared-start);stats.raster_us+=uint64_t(rendered-prepared);stats.commit_us+=uint64_t(end-rendered);
        stats.max_sample_us=std::max(stats.max_sample_us,uint64_t(end-start));}
    probe.success();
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
template <bool Plain>
static inline float fast_recip242_t(float x){
    using m3g_texture238::add_t;
    using m3g_texture238::sub_t;
    using m3g_texture238::mul_t;
    const float y=bits_f(int_bits(0x7EF127EAu-uint32_t(f_bits(x))));
    const float e=sub_t<Plain>(1.0f,mul_t<Plain>(x,y));
    return mul_t<Plain>(mul_t<Plain>(y,add_t<Plain>(1.0f,e)),add_t<Plain>(1.0f,mul_t<Plain>(e,e)));  // M3GMath.fastReciprocal
}
static float fast_recip242(float x){
    if(m3g_float_rounding::plain)return fast_recip242_t<true>(x);
    return fast_recip242_t<false>(x);
}
struct HalfIn {
    int y_start=0,y_end=0,def_color=0,flags=0,alpha_threshold=0;
    int uses_depth=0,perspective=0,has_colors=0,has_texture=0;
    int fog_rb=0,fog_g=0,fog_mode=0;
    float z_step=0,pw_step=0,depth_offset=0;
    float dxl_dy=0,dxr_dy=0,dzl_dy=0,dpwl_dy=0,xl=0,xr=0,zl=0,pwl=0;
    float fog_far_norm=0,inv_fog_div=0,fog_density=0;
};
// Fused batch half kernel (defined in m3g_half_fused.h, included at the bottom
// of this namespace). Forward declarations so draw_half can dispatch to it.
namespace m3g_half_fused { struct BatchParams;
// Process-cumulative fused accounting (inline variables, C++17; shared ledger
// for both callers, one definition across translation units).
inline uint64_t halves=0,fallbacks=0,batch_fallbacks=0,declines=0,span_slots=0,commit_slots=0,direct_halves=0;
// Batch 3: A2 direct-write reference switch (false = single-pass direct write
// when called under A2 transactional backup; true = staged scratch+commit).
inline bool direct_write_reference=false;
// Batch 5: guarded 8-pixel control-flow specialization. All fallible scalar
// checks and A2 rollback remain; counters count entered chunks/pixel visits,
// including failed calls (not completed frames or successful pixel writes).
inline bool batch5_raster_enabled=false;
inline bool batch5_chunk_fast_enabled=true;
inline bool neon_raster_enabled=true;
inline uint64_t chunk_groups=0,chunk_visits=0;
inline uint64_t chunk_fast_groups=0,chunk_fast_visits=0,chunk_fast_zrejects=0,neon_chunks=0;
inline int run_half(int g,int cid,int tri,const HalfIn& hin,const BatchParams* bp,bool dry=false); }
#if defined(__GNUC__)
[[gnu::noinline]]
#endif
static bool draw_half(int g,int cid,int tri,const HalfIn& hin) {
#ifndef M3G_P1B_BASELINE
    // First local, last destructor: covers prepare/prescan/allocation, a fused
    // refusal plus old fallback, commit, legacy tails and all scratch frees.
    m3g_half_timing::Invocation complete_half_call(stats.half_call,VMS_RS(g_m3g_row240_enabled),stats.p1b.half.successes,paint_clock_us);
#endif
#ifndef M3G_P1B_BASELINE
    // Opt-in fused route: every failable check runs before the p1b probe opens
    // and touches no observable state; a pre-probe fallback (0) re-runs the
    // untouched body below, which produces the identical decline. Attempts are
    // counted exactly once by whichever route completes the half.
    if(VMS_RS(g_m3g_half_fused_enabled)){
        const int fused_route=m3g_half_fused::run_half(g,cid,tri,hin,nullptr);
        if(fused_route!=0)return fused_route>0;
        if(VMS_RS(g_m3g_row240_enabled))++m3g_half_fused::fallbacks;
    }
#endif
    diag_probe::HalfScope diag_half_scope;
    bool diag_half_ok=false;
    struct DiagHalfOutcome {
        bool& ok;
        ~DiagHalfOutcome(){ diag_probe::half_outcome(ok); }
    } diag_half_outcome{diag_half_ok};
    m3g_p1b::Invocation probe(stats.p1b,m3g_p1b::Kind::Half,VMS_RS(g_m3g_row240_enabled),paint_clock_us);
    auto& compact_state=stats.compact;
    const bool compact_diagnostics=compact_state.control.diagnostics;
    bool compact_selected=false;
    if(compact_diagnostics)++compact_state.counters.half_attempts;
    if(!VMS_RS(g_m3g_row240_enabled)){
        if(compact_diagnostics)++compact_state.counters.native_disabled;
        return false;
    }
    const bool timed=(++stats.attempts&63u)==1u;
    int64_t start=timed?paint_clock_us():0,prepared=0,rendered=0;
    const bool prep_timed=timed&&stats.p1b.enabled;
    int64_t field_mark=0,texture_mark=0;
    int reason=Shape;
    auto decline=[&](){++stats.declines[reason];probe.decline(reason);
        if(compact_diagnostics&&compact_selected)++compact_state.counters.compact_declines;
        return false;};
    if(hin.y_start<0||hin.y_end>1024||hin.y_start>hin.y_end||hin.flags<0||(hin.flags&~63))return decline();
    if(!exact_class(g,"javax/microedition/m3g/Graphics3D")){reason=Callback;return decline();}
    int canvas_w=0,ox=0,oy=0,vx=0,vy=0,cl=0,cr=0;
    if(!m3g_int(g,"canvasWidth","I",canvas_w)||!m3g_int(g,"originX","I",ox)||!m3g_int(g,"originY","I",oy)||
       !m3g_int(g,"viewx","I",vx)||!m3g_int(g,"viewy","I",vy)||
       !m3g_int(g,"viewClipL","I",cl)||!m3g_int(g,"viewClipR","I",cr))return decline();
    if(canvas_w<1||canvas_w>MaxPixels||cl<0||cr>canvas_w||cl>=cr)return decline();
    const int64_t row0=int64_t(oy)+int64_t(vy)+int64_t(hin.y_start);
    const int64_t row1=hin.y_end>hin.y_start?(int64_t(oy)+int64_t(vy)+int64_t(hin.y_end)-1):row0;
    const int64_t col0=int64_t(ox)+int64_t(vx)+int64_t(cl);
    const int64_t col1=int64_t(ox)+int64_t(vx)+int64_t(cr);
    const int64_t first_idx=row0*int64_t(canvas_w)+col0;
    const int64_t last_idx=row1*int64_t(canvas_w)+col1;
    if(row0<0||col0<0||first_idx<0||last_idx<0||first_idx>last_idx||last_idx>=int64_t(MaxPixels)*1024)return decline();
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
    if(prep_timed){field_mark=paint_clock_us();stats.prep_fields_us+=uint64_t(field_mark-start);++stats.prep_marks;}
    const int flags=hin.flags;
    float s_row[MaxUnits]={},t_row[MaxUnits]={},s_step[MaxUnits]={},t_step[MaxUnits]={},s_dy[MaxUnits]={},t_dy[MaxUnits]={};
    TextureBatch batch;
    m3g_span239::PrepMarks prep_marks;
    if(flags&Texture){
        auto* active=stat(cid,0,"ACTIVE_TEXTURE_UNITS","B");if(!active)return decline();
        if((tex==2&&active->i!=1)||(tex==3&&(active->i<2||active->i>4))||tex==1){reason=Callback;return decline();}
        if(!prepare_texture(cid,active->i,pixels,batch,reason,prep_timed?&prep_marks:nullptr,prep_timed?paint_clock_us:nullptr))return decline();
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
    if(prep_timed&&(flags&Texture)){texture_mark=paint_clock_us();const uint64_t tex=uint64_t(texture_mark-(field_mark?field_mark:start));const uint64_t split=prep_marks.meta_us+prep_marks.units_us;stats.prep_texture_us+=tex;stats.prep_tex_resolve_us+=prep_marks.meta_us;stats.prep_tex_units_us+=prep_marks.units_us;stats.prep_tex_arrays_us+=tex>split?tex-split:0;}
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
    if(prep_timed){const int64_t m=paint_clock_us();const int64_t base=texture_mark?texture_mark:(field_mark?field_mark:start);stats.prep_shade_us+=uint64_t(m-base);}
    if(timed)prepared=paint_clock_us();
    const int rows=hin.y_end-hin.y_start;
    const int64_t total=int64_t(rows)*canvas_w;
    if(total>524288)return decline(); // Giant half: the per-row path amortizes fine.
    probe.prepared(uint64_t(total)); // legacy: baseline-logical rectangle, also when compact is ON
    using CompactRoute=m3g_half_compact::Route;
    using CompactFailure=m3g_half_compact::AllocationFailure;
    m3g_half_compact::Counters* compact_work=compact_diagnostics?&compact_state.counters:nullptr;
    if(compact_work){++compact_work->admitted;compact_work->logical_rectangle_slots+=uint64_t(total);}
    m3g_half_compact::Scratch compact_scratch;
    size_t compact_slots=0;
    CompactRoute compact_route=compact_state.control.reference?CompactRoute::Reference:CompactRoute::Off;
    if(compact_state.control.effective_enable()){
        compact_route=CompactRoute::SmallBudget;
        if(m3g_half_compact::metadata_budget_possible(size_t(rows),size_t(total))){
            const auto metadata_failure=compact_scratch.allocate_metadata(size_t(rows),compact_work);
            if(metadata_failure!=CompactFailure::None){
                compact_route=m3g_half_compact::allocation_route(metadata_failure);
            }else{
                bool valid=true;float left=hin.xl,right=hin.xr;
                for(int row=0;valid&&row<rows;++row,left+=hin.dxl_dy,right+=hin.dxr_dy){
                    if(compact_work)++compact_work->metadata_rows_visited;
                    int l=java_f2i(add(left,0.999999f)),r=java_f2i(add(right,0.999999f));
                    if(l<cl)l=cl;
                    if(r>cr)r=cr;
                    const int count=l<r?r-l:0;
                    if(count&&(l<cl||r>cr||count>canvas_w)){valid=false;break;}
                    if(size_t(count)>size_t(total)-compact_slots){valid=false;break;}
                    compact_scratch.spans()[size_t(row)]={uint32_t(compact_slots),uint16_t(count?l:cl),uint16_t(count)};
                    compact_slots+=size_t(count);
                }
                compact_route=valid?CompactRoute::Budget:CompactRoute::InvalidSpans;
                if(valid&&m3g_half_compact::compact_budget_passes(size_t(rows),size_t(total),compact_slots)){
                    const auto failure=compact_scratch.allocate_pixels(compact_slots,compact_work);
                    if(failure==CompactFailure::None){compact_selected=true;compact_route=CompactRoute::Compact;}
                    else compact_route=m3g_half_compact::allocation_route(failure);
                }
            }
        }
    }
    // Payload object lifetimes begin without value initialization. The separate
    // zero-initialized plan is still required; every payload read is plan-guarded.
    // Allocation extents/order remain unchanged; no compact candidate survives. New failure routes never decline into Java.
    m3g_scratch_payload::Vector<uint32_t> old_out;
    m3g_scratch_payload::Vector<int32_t> old_zout;
    std::vector<uint8_t> old_plan;
    uint32_t* out=nullptr;int32_t* zout=nullptr;uint8_t* plan=nullptr;
    if(!compact_selected){
        compact_scratch.reset();
        m3g_scratch_payload::Vector<uint32_t>(size_t(total)).swap(old_out);
        m3g_scratch_payload::Vector<int32_t>(size_t(total)).swap(old_zout);
        std::vector<uint8_t>(size_t(total),0u).swap(old_plan);
        if(compact_work)compact_work->old_value_init_bytes+=uint64_t(total)*sizeof(uint8_t);
        out=old_out.data();zout=old_zout.data();plan=old_plan.data();
    }else{out=compact_scratch.out();zout=compact_scratch.depth();plan=compact_scratch.plan();}
    m3g_half_compact::record_route(compact_state,compact_route);
    if(compact_work&&compact_selected){
        compact_work->selected_rectangle_slots+=uint64_t(total);
        compact_work->selected_compact_slots+=uint64_t(compact_slots);
    }
    probe.scratch_ready();
    if(prep_timed&&prepared)stats.prep_alloc_us+=uint64_t(paint_clock_us()-prepared);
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
        const size_t out_base=compact_selected?size_t(compact_scratch.spans()[size_t(y-hin.y_start)].base):size_t((y-hin.y_start)*canvas_w);
        uint32_t p=uint32_t(paint->i);
        int next_perspective=0;
        px+=uint64_t(count);max_count=std::max(max_count,uint64_t(count));
        probe.span(uint64_t(count));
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
            const size_t slot=out_base+size_t(compact_selected?k:ixL+k);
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
    probe.raster_done(uint64_t(rows)*uint64_t(cr-cl));
    // Commit: nothing below can fail; every output was produced with no Java
    // callback, allocation or suspension after validation passed.
    // Default/reference keeps the original rectangular bounds. Only an explicit
    // cold opt-in replays the raster-side float DDA; compact spans are unchanged.
    const bool span_commit=!compact_selected&&stats.commit_span.effective_enable();
    float commit_xL=hin.xl,commit_xR=hin.xr;
    for(int y=hin.y_start;y<hin.y_end;++y){
        const int64_t rowIdx=row_base+int64_t(y)*canvas_w;
        const auto* span=compact_selected?&compact_scratch.spans()[size_t(y-hin.y_start)]:nullptr;
        const int first=span?int(span->left):(span_commit?std::max(cl,java_f2i(add(commit_xL,0.999999f))):cl);
        const int last=span?int(span->left)+int(span->count):(span_commit?std::max(first,std::min(cr,java_f2i(add(commit_xR,0.999999f)))):cr);
        for(int x=first;x<last;++x){
            const size_t slot=span?size_t(span->base)+size_t(x-first):size_t((y-hin.y_start)*canvas_w+x);
            if(!(plan[slot]&3))continue;
            const size_t at=size_t(rowIdx)+size_t(x);
            if(plan[slot]&2){if(raw_depths)raw_depths[at]=int16_t(zout[slot]);else depths->set(at,Value::of_i(zout[slot]));}
            if(plan[slot]&1){if(raw_pixels)raw_pixels[at]=int32_t(out[slot]);else pixels->set(at,Value::of_i(int_bits(out[slot])));}
        }
        if(compact_work){
            compact_work->actual_commit_tests+=uint64_t(last-first);
            if(compact_selected)compact_work->compact_commit_tests+=uint64_t(last-first);
        }
        if(span_commit){commit_xL+=hin.dxl_dy;commit_xR+=hin.dxr_dy;}
    }
    *paint=Value::of_i(int_bits(p_last));
    probe.committed();
    ++stats.calls;stats.pixels+=px;stats.max_pixels=std::max(stats.max_pixels,max_count);
    if(timed){const int64_t end=paint_clock_us();++stats.timed_calls;
        stats.prepare_us+=uint64_t(prepared-start);stats.raster_us+=uint64_t(rendered-prepared);stats.commit_us+=uint64_t(end-rendered);
        stats.max_sample_us=std::max(stats.max_sample_us,uint64_t(end-start));}
    stats.texture_samples+=tsn;stats.mip_samples+=msn;
    stats.depth_rejects+=dr;stats.alpha_rejects+=ar;stats.color_writes+=cwn;stats.depth_writes+=dwn;
    probe.success();
    if(compact_work&&compact_selected)++compact_work->compact_successes;
    diag_half_ok=true;
    return true;
}
// The fused kernel shares this namespace scope so it can reuse HalfIn,
// java_f2i/java_exp/clamp_fog/fast_recip242, stats and the span239 helpers
// without re-declaring them; it defines m3g_half_fused::run_half declared
// above. Included last so draw_half keeps its literal body order.
#include "m3g_half_fused.h"
} // namespace m3g_row240
#endif
