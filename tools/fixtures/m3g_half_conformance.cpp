// HOST ONLY. Real production raster/sampler/composite headers; fake VM storage only.
// GPL-3.0-or-later. No alternate sampling/LOD/blending/raster implementation here.
#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>
struct Value {union{int32_t i;int ref;};static Value of_i(int32_t x){Value v;v.i=x;return v;}};
static int32_t int_bits(uint32_t x){int32_t v;std::memcpy(&v,&x,4);return v;}
static int32_t f_bits(float f){int32_t v;std::memcpy(&v,&f,4);return v;}
static float bits_f(int32_t i){float v;std::memcpy(&v,&i,4);return v;}
struct ArrayStorage {
    std::string type;size_t length=0;
    std::vector<int32_t> ints;std::vector<int16_t> shorts;
    ArrayStorage()=default;
    ArrayStorage(std::string t,size_t n):type(t),length(n){if(t=="[S")shorts.assign(n+8,0x5a6b);else ints.assign(n+8,int_bits(0x5a6bc7d8u));}
    size_t size()const{return length;}
    Value get(size_t n)const {if(n>=length)throw std::out_of_range("array get");return Value::of_i(type=="[S"?shorts.at(n+4):ints.at(n+4));}
    void set(size_t n,Value v){if(n>=length)throw std::out_of_range("array set");if(type=="[S")shorts.at(n+4)=int16_t(v.i);else ints.at(n+4)=v.i;}
    int32_t* int_data(){return type=="[I"?ints.data()+4:nullptr;}
    const int32_t* int_data()const{return type=="[I"?ints.data()+4:nullptr;}
    int16_t* short_data(){return type=="[S"?shorts.data()+4:nullptr;}
    const int16_t* short_data()const{return type=="[S"?shorts.data()+4:nullptr;}
    bool read_floats(size_t n, float* out, size_t count) const {
        if (type != "[F" || n > length || count > length - n) return false;
        for (size_t k = 0; k < count; ++k) {
            int32_t bits = ints.at(n + 4 + k);
            std::memcpy(out + k, &bits, sizeof bits);
        }
        return true;
    }
    bool write_floats(size_t n, const float* in, size_t count) {
        if (type != "[F" || n > length || count > length - n) return false;
        for (size_t k = 0; k < count; ++k) {
            int32_t bits; std::memcpy(&bits, in + k, sizeof bits);
            ints.at(n + 4 + k) = bits;
        }
        return true;
    }
    bool canaries()const {for(size_t k=0;k<4;k++)if(type=="[S"){if(shorts[k]!=0x5a6b||shorts[length+4+k]!=0x5a6b)return false;}else if(uint32_t(ints[k])!=0x5a6bc7d8u||uint32_t(ints[length+4+k])!=0x5a6bc7d8u)return false;return true;}
};
struct Field {bool is_static=false;int owner=-1,slot=-1;};
struct Class {std::string name;std::vector<std::pair<int,int>> m3g_slots238;std::vector<Value> statics;};
struct Object {int cls=-1;};
static std::vector<Class> g_classes;
static std::map<std::string,int> g_class_index;
static std::vector<Object> g_heap;
static std::map<std::pair<int,std::string>,Value> fields;
static std::map<std::tuple<int,std::string,std::string>,Field> static_fields;
static std::map<int,ArrayStorage> arrays;
#define VMS_CL(n) n
#define VMS_HEAP(n) n
static Field* find_field(int cid,const char* n,const char* d){auto it=static_fields.find({cid,n,d});return it==static_fields.end()?nullptr:&it->second;}
static Value* m3g_field(int obj,const char* n,const char*){auto it=fields.find({obj,n});return it==fields.end()?nullptr:&it->second;}
static bool m3g_int(int obj,const char* n,const char* d,int& out){auto* v=m3g_field(obj,n,d);if(!v)return false;out=v->i;return true;}
static int m3g_ref(int obj,const char* n,const char* d){auto* v=m3g_field(obj,n,d);return v?v->ref:0;}
static ArrayStorage* m3g_array(int ref,const char* type,size_t min){auto it=arrays.find(ref);return it==arrays.end()||it->second.type!=type||it->second.size()<min?nullptr:&it->second;}
static int64_t paint_clock_us(){static int64_t n=0;return ++n;}
static bool g_m3g_texture238_enabled=true,g_m3g_span239_enabled=true,g_m3g_row240_enabled=true;
static bool g_m3g_half_fused_enabled = getenv("J2ME_M3G_HALF_FUSED") != nullptr;
static uint64_t g_m3g_texture238_calls=0,g_m3g_texture238_units=0,g_m3g_texture238_mips=0,g_m3g_texture238_declined=0;
#include "m3g_texture238.h"
#include "m3g_span239.h"
#include "m3g_row240.h"
static std::string root="javax/microedition/m3g/";
static int newclass(const std::string& name){auto it=g_class_index.find(name);if(it!=g_class_index.end())return it->second;int id=int(g_classes.size());g_class_index[name]=id;Class c;c.name=name;g_classes.push_back(c);return id;}
static int newobject(const std::string& cls){int cid=newclass(cls);g_heap.push_back({cid});return int(g_heap.size()-1);}
static int newarray(const std::string& type,size_t n){g_heap.push_back({-1});int ref=int(g_heap.size()-1);arrays.emplace(ref,ArrayStorage(type,n));return ref;}
static void put(int obj,const std::string& n,int32_t v){fields[{obj,n}]=Value::of_i(v);}
static void bind(int cid,const std::string& n,const std::string& d,int32_t v){auto key=std::make_tuple(cid,n,d);auto it=static_fields.find(key);if(it==static_fields.end()){int slot=int(g_classes[cid].statics.size());g_classes[cid].statics.push_back(Value::of_i(v));static_fields[key]={true,cid,slot};}else g_classes[cid].statics[it->second.slot]=Value::of_i(v);}
static std::map<std::string,std::vector<int>> singletons;
static void category(const std::string& owner,const std::string& iface,std::initializer_list<const char*> names){int cid=newclass(root+owner);std::vector<int> refs{0};for(auto n:names){int ref=newobject(root+owner+"$FixtureSingleton");bind(cid,n,"L"+root+iface+";",ref);refs.push_back(ref);}singletons[owner]=refs;}
static int singleton(const std::string& owner,int kind){return singletons.at(owner).at(size_t(kind));}
struct Reader {
    std::ifstream in;explicit Reader(const std::string& path):in(path,std::ios::binary){if(!in)throw std::runtime_error("open input");}
    uint32_t u(){unsigned char b[4];in.read(reinterpret_cast<char*>(b),4);if(!in)throw std::runtime_error("truncated input");return uint32_t(b[0])<<24|uint32_t(b[1])<<16|uint32_t(b[2])<<8|b[3];}
    int32_t i(){return int_bits(u());}float f(){return bits_f(i());}
    int16_t s(){unsigned char b[2];in.read(reinterpret_cast<char*>(b),2);if(!in)throw std::runtime_error("short input");return int16_t((unsigned(b[0])<<8)|b[1]);}
    std::string str(){int len=uint16_t(s());std::string s(size_t(len),'\0');in.read(&s[0],len);if(!in)throw std::runtime_error("name input");return s;}
};
struct Writer {
    std::ofstream out;explicit Writer(const std::string& p):out(p,std::ios::binary){}
    void u(uint32_t v){for(int s=24;s>=0;s-=8)out.put(char((v>>s)&255));}
    void s(int16_t v){out.put(char((uint16_t(v)>>8)&255));out.put(char(uint16_t(v)&255));}
};
static int gfx=0,tri=0,cid=0,pixels=0,depths=0;
static void reset(){g_classes.clear();g_class_index.clear();g_heap.assign(1,{-1});fields.clear();static_fields.clear();arrays.clear();singletons.clear();gfx=newobject(root+"Graphics3D");tri=newobject(root+"Triangle");cid=g_heap[gfx].cls;
 category("Graphics3DPipelines$CompositingBlenders","Graphics3DPipelines$CompositingBlender",{"ALPHA","ALPHA_ADD","MODULATE","MODULATE_X2","PASSTHROUGH"});
 category("Graphics3D$TexturingModes","Graphics3D$TexturingMode",{"NO_UNIT","SINGLE_UNIT","MULTI_UNIT"});
 category("Graphics3DPipelines$TextureWrappers","Graphics3DPipelines$TextureWrapper",{"POT_REPEAT","CLAMP","NPOT_REPEAT"});
 category("Graphics3D$TextureFilters","Graphics3D$TextureFilter",{"NEAREST","BILINEAR"});
 category("Graphics3DPipelines$MipmapModes","Graphics3DPipelines$MipmapMode",{"NEAREST","LINEAR"});
 category("Graphics3DPipelines$TextureBlenders","Graphics3DPipelines$TextureBlender",{"PASSTHROUGH","REPLACE_ALPHA","ADD_RGB","ADD_RGBA","ALPHA_MUL","BLEND_RGBA","BLEND_RGB","DECAL_RGBA","MODULATE_RGBA","MODULATE_RGB"});
 m3g_row240::stats={};m3g_span239::stats={};}
static void initial(Reader& r){int n=r.i();pixels=newarray("[I",size_t(n));depths=newarray("[S",size_t(n));put(gfx,"rasterData",pixels);put(gfx,"depthBuffer",depths);for(int j=0;j<n;j++)arrays.at(pixels).set(j,Value::of_i(r.i()));for(int j=0;j<n;j++)arrays.at(depths).set(j,Value::of_i(r.s()));bind(cid,"paintPixel","I",r.i());for(int j=0;j<4+16;j++)r.i();}
static m3g_row240::HalfIn capture(Reader& r,bool first){m3g_row240::HalfIn h;
 int* is[]={&h.y_start,&h.y_end,&h.def_color,&h.flags,&h.alpha_threshold,&h.uses_depth,&h.perspective,&h.has_colors,&h.has_texture,&h.fog_rb,&h.fog_g,&h.fog_mode};for(auto* p:is)*p=r.i();
 float* fs[]={&h.z_step,&h.pw_step,&h.depth_offset,&h.dxl_dy,&h.dxr_dy,&h.dzl_dy,&h.dpwl_dy,&h.xl,&h.xr,&h.zl,&h.pwl,&h.fog_far_norm,&h.inv_fog_div,&h.fog_density};for(auto* p:fs)*p=r.f();
 const char* ns[]={"canvasWidth","originX","originY","viewx","viewy","viewClipL","viewClipR","currAlphaFactor"};for(auto n:ns)put(gfx,n,r.i());
 put(gfx,"compBlender",singleton("Graphics3DPipelines$CompositingBlenders",r.i()));int active=r.i();bind(cid,"ACTIVE_TEXTURE_UNITS","B",active);int paint=r.i();if(first)bind(cid,"paintPixel","I",paint);
 put(gfx,"texMode",singleton("Graphics3D$TexturingModes",active==0?1:active==1?2:3));
 const char* cs[]={"aStepX","rStepX","gStepX","bStepX","aStepY","rStepY","gStepY","bStepY"};for(auto n:cs)put(gfx,n,r.i());int anchor=newarray("[F",2);arrays.at(anchor).set(0,Value::of_i(r.i()));arrays.at(anchor).set(1,Value::of_i(r.i()));put(tri,"v",anchor);bind(cid,"dwdx","F",r.i());bind(cid,"dwdy","F",r.i());int color=newarray("[I",1);arrays.at(color).set(0,Value::of_i(r.i()));put(tri,"colors",color);
 const char* an[]={"curS","curT","stepS","stepT","sStepX","tStepX","sStepY","tStepY","sL","tL","dsL_dy","dtL_dy","INV_SPAN_TABLE"};
 for(auto n:an){int len=r.i();const bool keep=!first&&(std::strcmp(n,"curS")==0||std::strcmp(n,"curT")==0);int ref=keep?m3g_ref(gfx,n,"[F"):newarray("[F",size_t(len));for(int j=0;j<len;j++){int value=r.i();if(!keep)arrays.at(ref).set(j,Value::of_i(value));}bind(cid,n,"[F",ref);put(gfx,n,ref);}
 const char* rn[]={"textures","texWrappers","texFilter","mipModes","texBlenders","texRepeatS","texRepeatT"};
 const char* rd[]={"[Ljavax/microedition/m3g/Texture2D;","[Ljavax/microedition/m3g/Graphics3DPipelines$TextureWrapper;","[Ljavax/microedition/m3g/Graphics3D$TextureFilter;","[Ljavax/microedition/m3g/Graphics3DPipelines$MipmapMode;","[Ljavax/microedition/m3g/Graphics3DPipelines$TextureBlender;","[Z","[Z"};
 int refs[7];for(int j=0;j<7;j++){refs[j]=newarray(rd[j],size_t(active));bind(cid,rn[j],rd[j],refs[j]);}
 for(int u=0;u<active;u++){
  int kinds[4];for(int& k:kinds)k=r.i();int rs=r.i(),rt=r.i(),blendColor=r.i(),levels=r.i();int tex=newobject(root+"Texture2D");put(tex,"blendColor",blendColor);int mips=newarray("[Ljavax/microedition/m3g/Image2D;",size_t(levels));put(tex,"mipmaps",mips);
  for(int l=0;l<levels;l++){int w=r.i(),height=r.i(),shift=r.i(),pot=r.i();int img=newobject(root+"Image2D");put(img,"width",w);put(img,"height",height);put(img,"widthShift",shift);put(img,"isPOT",pot);int data=newarray("[I",size_t(w)*height);for(int j=0;j<w*height;j++)arrays.at(data).set(j,Value::of_i(r.i()));put(img,"image",data);arrays.at(mips).set(l,Value::of_i(img));if(l==0)put(tex,"texImage",img);}
  int values[]={tex,singleton("Graphics3DPipelines$TextureWrappers",kinds[0]),singleton("Graphics3D$TextureFilters",kinds[1]),singleton("Graphics3DPipelines$MipmapModes",kinds[2]),singleton("Graphics3DPipelines$TextureBlenders",kinds[3]),rs,rt};for(int j=0;j<7;j++)arrays.at(refs[j]).set(u,Value::of_i(values[j]));
 }
 return h;
}
static std::vector<uint32_t> state_words(){std::vector<uint32_t> words;for(const auto& a:arrays){words.push_back(uint32_t(a.first));words.push_back(uint32_t(a.second.size()));for(size_t j=0;j<a.second.size();j++)words.push_back(uint32_t(a.second.get(j).i));}for(const auto& f:fields)words.push_back(uint32_t(f.second.i));for(const auto& c:g_classes)for(const auto& s:c.statics)words.push_back(uint32_t(s.i));return words;}
static void snapshot(Writer& w){auto& p=arrays.at(pixels);auto& d=arrays.at(depths);w.u(uint32_t(p.size()));for(size_t j=0;j<p.size();j++)w.u(uint32_t(p.get(j).i));for(size_t j=0;j<d.size();j++)w.s(int16_t(d.get(j).i));w.u(uint32_t(m3g_texture238::stat(cid,1,"paintPixel","I")->i));const char* dn[]={"deltaA","deltaR","deltaG","deltaB"};for(auto n:dn){auto* v=m3g_field(gfx,n,"I");w.u(v?uint32_t(v->i):0);}const char* fn[]={"curS","curT","sL","tL"};for(auto n:fn){auto& a=arrays.at(m3g_ref(gfx,n,"[F"));for(size_t j=0;j<4;j++)w.u(uint32_t(a.get(j).i));}}
int main(int argc,char** argv){try{if(argc!=3)throw std::runtime_error("usage: host inputs.bin native.bin");Reader r(argv[1]);Writer w(argv[2]);if(r.u()!=0x4d334743u)throw std::runtime_error("magic");int cases=r.i();for(int k=0;k<cases;k++){reset();std::string name=r.str();initial(r);for(int pass=0;pass<2;pass++){auto h=capture(r,pass==0);auto before=state_words();bool ok=m3g_row240::draw_half(gfx,cid,tri,h);bool unchanged=before==state_words(),guards=true;for(const auto& a:arrays)guards&=a.second.canaries();snapshot(w);std::cout<<name<<" pass="<<pass<<" accepted="<<ok<<" no_write="<<unchanged<<" guards="<<guards<<" pixels="<<m3g_row240::stats.pixels<<" mip_samples="<<m3g_row240::stats.mip_samples<<" depth_rejects="<<m3g_row240::stats.depth_rejects<<" alpha_rejects="<<m3g_row240::stats.alpha_rejects<<" declines="<<m3g_row240::stats.declines[0]<<","<<m3g_row240::stats.declines[1]<<","<<m3g_row240::stats.declines[2]<<","<<m3g_row240::stats.declines[3]<<"\n";if(!guards||(!ok&&!unchanged))throw std::runtime_error("transaction/canary failure");}}
 std::cerr<<"FUSED enabled="<<g_m3g_half_fused_enabled<<" halves="<<m3g_row240::m3g_half_fused::halves<<" fallbacks="<<m3g_row240::m3g_half_fused::fallbacks<<" declines="<<m3g_row240::m3g_half_fused::declines<<" span_slots="<<m3g_row240::m3g_half_fused::span_slots<<" commit_slots="<<m3g_row240::m3g_half_fused::commit_slots<<"\n";if(r.in.peek()!=EOF)throw std::runtime_error("trailing input");return 0;}catch(const std::exception& ex){std::cerr<<ex.what()<<"\n";return 1;}}
