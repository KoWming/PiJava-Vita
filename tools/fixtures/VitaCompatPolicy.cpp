// Host-only compatibility POLICY regression, not a real game or Vita test.
// The runner installs untouched production headers and exact extracted blocks.
// VM-shaped structures below provide storage/services only; no policy is copied.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>
#include "farm_startup.h"
#include "canvas_resolution.h"
#include "raster_primitives.h"
#include "raster_region.h"

static unsigned checks=0;
static void require(bool ok,const char* message,int line) {
    ++checks;if(!ok)throw std::runtime_error(std::string(message)+" (fixture line "+std::to_string(line)+")");
}
#define CHECK(expr) require(bool(expr),#expr,__LINE__)
#define EXPECT(expr,message) require(bool(expr),message,__LINE__)
#define VMS_CL(name) name
#define VMS_HEAP(name) name
#define VMS_RS(name) name
#define VMS_PLAT(name) name
#define VMS_EXEC(name) name
struct Value { int i=0,ref=0; };
struct Method { int class_id=0,flags=0;bool native=false;std::string name,desc;std::vector<uint8_t> code;std::vector<int> handlers; };
struct Field { std::string name,desc;int owner=0,slot=0;bool is_static=false; };
struct Class { std::string name;std::vector<Method> methods;std::vector<Field> fields;std::vector<Value> statics; };
struct Object { int cls=-1,width=0,height=0;std::vector<Value> fields; };
struct Frame { Method* method=nullptr;int op_pc=0;std::vector<Value> locals; };
static std::vector<Class> g_classes;
static std::vector<Object> g_heap;
static std::vector<Frame>* g_active_stack=nullptr;
static std::unordered_map<std::string,std::string> g_props;
static std::unordered_map<std::string,std::vector<uint8_t>> g_jar_files;
static int g_current=0;
static std::unordered_map<int,std::string> mock_canvas_types;
static std::vector<std::pair<int,std::string>> type_queries;
static bool type_compatible(int reference,const char* type) {
    type_queries.emplace_back(reference,type);
    const auto found=mock_canvas_types.find(reference);
    return found!=mock_canvas_types.end()&&found->second==type;
}
static std::unordered_map<int,int> g_gfx_tx,g_gfx_ty;
static int g_screen_w=0,g_screen_h=0;
static std::string g_rms_suite;
static std::vector<std::string> strings(1),logs;
static Value argument;
static int returned=-1;
static Value arg(int index) { CHECK(index==0);return argument; }
static std::string read_string(int ref) { CHECK(ref>=0&&size_t(ref)<strings.size());return strings[size_t(ref)]; }
static int make_string(const std::string& value) { strings.push_back(value);return int(strings.size()-1); }
static void ret_ref(int ref) { returned=ref; }
static void log_line(const std::string& value) { logs.push_back(value); }
static Method* find_method(int owner,const std::string& name,const std::string& desc,bool) {
    for(auto& method:g_classes.at(size_t(owner)).methods)if(method.name==name&&method.desc==desc)return &method;
    return nullptr;
}
static Field* find_field(int owner,const char* name,const char* desc) {
    for(auto& field:g_classes.at(size_t(owner)).fields)if(field.name==name&&field.desc==desc)return &field;
    return nullptr;
}
// Generated ONLY from actual bridge/loader/selector/sound-alias/adapt_key spans.
#include "policy_excerpts.h"
#include "star_map_bounds_compat.h"

namespace fs=std::filesystem;
static fs::path root;
static fs::path inside(const fs::path& path) {
    const auto absolute=fs::absolute(path).lexically_normal(),relative=absolute.lexically_relative(root);
    CHECK(!relative.empty()&&*relative.begin()!="..");return absolute;
}
static void put(const fs::path& path,const std::string& data) {
    const auto safe=inside(path);std::ofstream out(safe,std::ios::binary|std::ios::trunc);
    CHECK(bool(out));out.write(data.data(),std::streamsize(data.size()));out.close();CHECK(!out.fail());
}
static void erase(const fs::path& path) {const auto safe=inside(path);CHECK(fs::is_regular_file(safe));CHECK(fs::remove(safe));}
static void property(const std::string& key,const char* expected,const char* label) {
    const auto before=g_props;argument.ref=make_string(key);returned=-1;
    production_property("getProperty");
    EXPECT(expected?returned>0&&read_string(returned)==expected:returned==0,label);
    CHECK(g_props==before);CHECK(!logs.empty()&&logs.back()=="SYSTEM getProperty key="+key);
}
static void system_tests() {
    g_props.clear();property("microedition.platform","Nokia6270","missing vendor platform fallback");
    for(const auto& entry:std::vector<std::pair<std::string,std::string>>{
        {"Nokia627*","Nokia6270"},{"Nokia6270","Nokia6270"},
        {"Nokia6280*","Nokia6280/1.0"},{"Nokia6280*@Nokia627*","Nokia6270"},
        {"SonyEricssonK800*@Other*","SonyEricssonK8000"},{"CustomPhone","CustomPhone0"},
        {"Nokia6230i*","Nokia6230i0"},{"Other@Second","Other0"},
        {"*","Nokia6270"},{"@Other","Nokia6270"},{"","Nokia6270"}}) {
        g_props["Nokia-Platform"]=entry.first;
        property("microedition.platform",entry.second.c_str(),entry.first=="Nokia6280*"?"Nokia6280 vendor branch":"vendor platform pattern");
    }
    g_props.clear();g_props["microedition.platform"]="must-not-override";
    for(const auto& entry:std::vector<std::pair<std::string,std::string>>{
        {"microedition.platform","Nokia6270"},{"microedition.locale","zh-CN"},
        {"microedition.configuration","CLDC-1.1"},{"microedition.profiles","MIDP-2.0"},
        {"microedition.encoding","UTF-8"},{"microedition.media.version","1.0"},
        {"supports.mixing","true"},{"microedition.m3g.version","1.1"},{"file.separator","/"}}) {
        g_props[entry.first]="must-not-override";property(entry.first,entry.second.c_str(),"fixed MIDP system property");
    }
    g_props["custom.key"]="retain me";property("custom.key","retain me","other props preserved");
    g_props["empty.key"]="";property("empty.key","","empty property is not null");
    property("unknown.key",nullptr,"unknown property is null");property("",nullptr,"empty unknown key is null");
    // Exercise the real loader interception, not Java System.java's fallback body.
    for(int selected=0;selected<3;++selected) {
        g_classes.assign(1,Class{});Method getter,other;
        getter.name="getProperty";getter.code={1,2,3};getter.handlers={4};getter.flags=8;
        other.name="arraycopy";other.code={9};g_classes[0].methods={getter,other};
        production_system_hook(selected==0?"java/lang/System":"other",selected==1?"java/lang/System":"other",0);
        const auto& result=g_classes[0].methods[0];
        if(selected<2)EXPECT(result.native&&(result.flags&0x100)&&result.code.empty()&&result.handlers.empty(),"System getProperty is intercepted");
        else CHECK(!result.native&&result.flags==8&&result.code==getter.code&&result.handlers==getter.handlers);
        CHECK(!g_classes[0].methods[1].native&&g_classes[0].methods[1].code==other.code);
    }
}
static const std::vector<std::pair<std::string,FarmStartup::Profile>> known={
    {"b3700e3a88c48d35ed925788140714a47ea6a10375d7efd51ff71f623e037b0a",FarmStartup::Profile::Farm},
    {"251e9f36de9bac05c4fa63003b107cdbc43f5f4ae3bf6b5815e3c09af26d8e66",FarmStartup::Profile::Farm},
    {"bff8e05c4b2d5fbb4e3d04b12b4e8ef424751be75e28e5b230b6ed8a91c4fc80",FarmStartup::Profile::Farm},
    {"c98ba9b95789844670a6f9f718dc674ee2cfcadfe77d7541a87137b9e5a36ef0",FarmStartup::Profile::GTA},
    {"89268f4e52e3713c11ba6315265ee09e431b030d3b7433da503b5c754e07c693",FarmStartup::Profile::Journey},
    {"a64780fabfaffc3acbf676ca2d27e1419d8338f6b8b20c45212e52b9987aa92b",FarmStartup::Profile::Alps},
    {"a61b8a462ad573870c9e111c3b872b9187358834e8506d88ad4bb6f3cf4e43d0",FarmStartup::Profile::Demon},
};
static void farm_tests() {
    using State=FarmStartup::State;using Profile=FarmStartup::Profile;
    for(const auto& entry:known) {
        EXPECT(FarmStartup::identify(entry.first)==entry.second,"all seven exact SHA profiles");
        FarmStartup s;s.start(entry.first,1000);EXPECT(s.waiting()&&s.deadline==31000&&s.profile==entry.second,"Farm timeout exact30000ms");
        const char* canvas=entry.second==Profile::Farm?"f":entry.second==Profile::GTA?"d":entry.second==Profile::Journey?"o":entry.second==Profile::Alps?"AlpsFarmCanvas":"c";
        CHECK(std::string(s.canvas_class())==canvas);
        std::string miss=entry.first;miss.back()=miss.back()=='0'?'1':'0';
        for(const auto& invalid:std::vector<std::string>{miss,entry.first+"0",entry.first.substr(1),"sha256:"+entry.first}) {
            CHECK(FarmStartup::identify(invalid)==Profile::None);s.start(invalid,0);CHECK(s.state==State::Off&&!s.waiting()&&s.deadline==0);
        }
        s.start(entry.first,1000);CHECK(!s.update(30999,false)&&s.waiting());
        EXPECT(!s.update(31000,false)&&s.state==State::Failed,"Farm timeout exact30000ms");
        CHECK(!s.enqueue(50,false));s.start(entry.first,1000);CHECK(s.update(31000,true)&&s.state==State::Ready);
        CHECK(!s.update(31001,true)&&!s.enqueue(50,false));
        s.start(entry.first,1000);CHECK(s.enqueue(-1,false)&&s.enqueue(-1,true));
        CHECK(s.keys.size()==2&&s.keys[0].code==-1&&!s.keys[0].release&&s.keys[1].release);
        s.pending_show=42;s.pause(5000);CHECK(s.paused()&&s.keys.empty()&&s.pending_show==42);
        s.pause(8000);CHECK(s.paused_at==5000&&!s.enqueue(53,false)&&!s.update(100000,true));
        s.resume(15000);EXPECT(!s.paused()&&s.deadline==41000,"Farm pause extends deadline");
        s.resume(19000);CHECK(s.deadline==41000&&!s.update(40999,false)&&s.waiting());
        CHECK(!s.update(41000,false)&&s.state==State::Failed);
        s.start(entry.first,0);s.pause(10);s.resume(5);CHECK(s.deadline==30000&&!s.paused());
        s.start(entry.first,0);for(int n=0;n<64;++n)CHECK(s.enqueue(n,n%2));
        CHECK(s.keys.size()==64);EXPECT(!s.enqueue(65,false)&&s.state==State::Failed&&s.keys.empty(),"Farm 65th key overflows");
        s.start("unlisted",0);CHECK(s.profile==Profile::None&&s.pending_show==0&&s.keys.empty()&&!s.paused());
    }
    FarmStartup plain;CHECK(plain.state==State::Off&&plain.profile==Profile::None&&std::string(plain.canvas_class()).empty());
    CHECK(FarmStartup::identify("")==Profile::None);std::string upper=known[0].first;
    for(char& c:upper)if(c>='a'&&c<='f')c=char(c-'a'+'A');CHECK(FarmStartup::identify(upper)==Profile::None);
}
static void canvas_tests() {
    const std::string star_sha="e808c5b9878639757edcf67d330536a7b95f553790c2cf23c7d267df06ecb6b8";
    auto choice=canvas_resolution::automatic(star_sha,{});CHECK(choice.w==360&&choice.h==360&&std::string(choice.source)=="verified_jar");
    for(const auto& key:{"Nokia-MIDlet-Original-Display-Size","SEMC-Screen-Size","semc-screen-size"}) {
        choice=canvas_resolution::automatic("unknown",{{key," 320 , 240 "}});CHECK(choice.w==320&&choice.h==240);
    }
    choice=canvas_resolution::automatic("unknown",{{"SEMC-Screen-Size","240,320"},{"Nokia-MIDlet-Original-Display-Size","320,240"}});
    CHECK(choice.w==240&&choice.h==320&&std::string(choice.source)=="default");
    for(const auto& invalid:{"15,320","641,320","240,0","320x240","320,240,1","x,320"}) {
        choice=canvas_resolution::automatic("unknown",{{"SEMC-Screen-Size",invalid}});CHECK(std::string(choice.source)=="default");
    }
    const auto jar=inside(root/"Synthetic.jar");g_props={{"SEMC-Screen-Size","320,240"}};
    select_screen_sidecar(jar.string(),star_sha);
    EXPECT(g_screen_w==240&&g_screen_h==320,"selector keeps automatic detection disabled");
    CHECK(logs.back().find("source=default_fixed_240x320 auto_size=disabled")!=std::string::npos);
    for(int w:{16,17,240,320,639,640})for(int h:{16,17,240,320,639,640}) {
        int actual_w=0,actual_h=0;CHECK(logical_screen::parse(std::to_string(w)+"x"+std::to_string(h),actual_w,actual_h));
        CHECK(actual_w==w&&actual_h==h);put(jar.string()+".screen",std::to_string(w)+"x"+std::to_string(h)+"\r\n");
        select_screen_sidecar(jar.string(),star_sha);CHECK(g_screen_w==w&&g_screen_h==h);
        CHECK(logs.back().find("source=explicit_sidecar auto_size=disabled")!=std::string::npos);
    }
    for(const auto& invalid:{"15x320","641x320","240x0","240x641","240X320","240x320junk","240x320\n\n"," 240x320","240x-320","240x320x16","999999999999999999999999999999999x1",""}) {
        put(jar.string()+".screen",invalid);int w=1,h=1;CHECK(logical_screen::sidecar(jar.string(),w,h)==-1&&w==240&&h==320);
        select_screen_sidecar(jar.string(),star_sha);CHECK(g_screen_w==240&&g_screen_h==320);
        CHECK(logs.back().find("invalid_sidecar_default")!=std::string::npos);
    }
    CHECK(!logical_screen::valid(15,320)&&!logical_screen::valid(641,320)&&!logical_screen::valid(240,641));
    erase(jar.string()+".screen");int w=1,h=1;CHECK(logical_screen::sidecar(jar.string(),w,h)==0&&w==240&&h==320);
    CHECK(logical_screen::sidecar("",w,h)==0&&w==240&&h==320);
    fs::create_directory(inside(jar.string()+".screen"));CHECK(logical_screen::sidecar(jar.string(),w,h)==-1);
}
// Construct SYNTHETIC bytes matching the production's FNV guard, not game code.
static std::vector<uint8_t> synthetic_fingerprint() {
    constexpr uint32_t prime=16777619u,inverse=899433627u,target=0x2397c1c2u;
    CHECK(prime*inverse==1);std::vector<uint8_t> bytes(41);
    for(unsigned seed=0;seed<256;++seed) {
        bytes[36]=uint8_t(seed);uint32_t initial=2166136261u;
        for(int i=0;i<37;++i){initial^=bytes[size_t(i)];initial*=prime;}
        std::unordered_map<uint32_t,uint16_t> forward;forward.reserve(65536);
        for(unsigned a=0;a<256;++a)for(unsigned b=0;b<256;++b)forward.emplace(((initial^a)*prime^b)*prime,uint16_t(a|(b<<8)));
        for(unsigned d=0;d<256;++d)for(unsigned c=0;c<256;++c) {
            const uint32_t prior=((target*inverse)^d)*inverse^c;const auto found=forward.find(prior);
            if(found!=forward.end()) {
                bytes[37]=uint8_t(found->second);bytes[38]=uint8_t(found->second>>8);bytes[39]=uint8_t(c);bytes[40]=uint8_t(d);return bytes;
            }
        }
    }
    throw std::runtime_error("Could not construct synthetic fingerprint");
}
struct StarCase {
    std::vector<Frame> stack;
    explicit StarCase(const std::vector<uint8_t>& bytes,bool slow=false) {
        g_screen_w=g_screen_h=360;g_rms_suite="e808c5b9878639757edcf67d330536a7b95f553790c2cf23c7d267df06ecb6b8";
        g_gfx_tx.clear();g_gfx_ty.clear();g_classes.assign(2,Class{});g_classes[0].name="n";g_classes[1].name="javax/microedition/lcdui/Graphics";
        Method helper;helper.class_id=0;helper.flags=10;helper.name="a";helper.desc="(Ljavax/microedition/lcdui/Graphics;IIIIII)V";helper.code=bytes;
        Method outer;outer.class_id=0;outer.name="a";outer.desc="(Ljavax/microedition/lcdui/Graphics;II)V";
        g_classes[0].methods={helper,outer};g_classes[0].statics={{0,2},{400,0},{400,0}};
        g_classes[0].fields={{"G","Ljavax/microedition/lcdui/Image;",0,0,true},{"E","I",0,1,true},{"F","I",0,2,true},{"f","S",0,0,false},{"g","S",0,1,false}};
        g_heap.assign(3,Object{});g_heap[1].cls=0;g_heap[1].fields={{336,0},{360,0}};g_heap[2].width=g_heap[2].height=400;
        stack={{&g_classes[0].methods[1],0,{{0,1},{0,9},{0,0},{0,0}}},{&g_classes[0].methods[0],25,{{0,9}}}};
        if(slow){Method native;native.class_id=1;native.native=true;native.name="drawImage";native.desc="(Ljavax/microedition/lcdui/Image;III)V";g_classes[1].methods={native};stack.push_back({&g_classes[1].methods[0],0,{}});}
        g_active_stack=&stack;
    }
};
static bool same_clip(const raster_region::Clip& a,const raster_region::Clip& b) {return a.on==b.on&&a.x==b.x&&a.y==b.y&&a.w==b.w&&a.h==b.h;}
static void star_tests() {
    const auto bytes=synthetic_fingerprint();uint32_t hash=2166136261u;for(uint8_t c:bytes){hash^=c;hash*=16777619u;}CHECK(hash==0x2397c1c2u&&bytes.size()==41);
    for(bool slow:{false,true}) {
        StarCase data(bytes,slow);raster_region::Clip clip;
        CHECK(star_map_bounds_compat_clip(9,0,2,0,clip));CHECK(clip.on&&clip.x==0&&clip.y==0&&clip.w==336&&clip.h==360);
        g_gfx_tx[9]=12;g_gfx_ty[9]=7;clip={true,20,15,100,200};
        CHECK(star_map_bounds_compat_clip(9,0,2,0,clip));CHECK(clip.x==20&&clip.y==15&&clip.w==100&&clip.h==200);
        clip={};CHECK(star_map_bounds_compat_clip(9,0,2,0,clip));CHECK(clip.x==12&&clip.y==7&&clip.w==336&&clip.h==353);
    }
    for(int test=0;test<23;++test) {
        StarCase data(bytes);raster_region::Clip clip{true,1,2,3,4};const auto original=clip;int target=0,transform=0,image=2,gfx=9;
        switch(test) {
        case 0:g_rms_suite.back()='0';break;case 1:g_screen_w=359;break;case 2:g_screen_h=359;break;
        case 3:target=1;break;case 4:transform=1;break;case 5:g_active_stack=nullptr;break;
        case 6:data.stack.resize(1);break;case 7:g_classes[0].name="other";break;
        case 8:g_classes[0].methods[0].native=true;break;case 9:g_classes[0].methods[0].flags=8;break;
        case 10:g_classes[0].methods[0].desc="bad";break;case 11:g_classes[0].methods[0].code.pop_back();break;
        case 12:data.stack[1].op_pc=24;break;case 13:data.stack[1].locals.clear();break;case 14:gfx=8;break;
        case 15:g_classes[0].methods[0].code[0]^=1;break;case 16:g_classes[0].methods[1].flags=8;break;
        case 17:data.stack[0].locals.resize(2);break;case 18:g_heap[1].cls=1;break;
        case 19:g_classes[0].statics[0].ref=1;break;case 20:g_classes[0].statics[1].i=399;break;
        case 21:g_heap[1].fields[0].i=0;break;case 22:g_heap[1].fields[0].i=360;break;
        }
        EXPECT(!star_map_bounds_compat_clip(gfx,target,image,transform,clip),test==15?"star changed bytecode rejected":"star unrelated call rejected");CHECK(same_clip(clip,original));
    }
    g_active_stack=nullptr;
}
static void sound_tests() {
    // Synthetic identities/resource bytes exercise only the exact-JAR property rule.
    const std::string exact="0e5e8024cbe7405614aff5d1366f6b9fc6bb1824023ecedbf03dc973c26521fe";
    std::string first=exact,last=exact,upper=exact;first.front()='1';last.back()='0';
    for(char& c:upper)if(c>='a'&&c<='f')c=char(c-'a'+'A');
    std::vector<std::pair<std::string,bool>> identities={{exact,true},{"",false},{"sha256:"+exact,false},
        {exact.substr(1),false},{exact+"0",false},{first,false},{last,false},{upper,false}};
    for(const auto& profile:known)identities.emplace_back(profile.first,false);
    struct Resources { bool mid,mp3,eligible; };
    const std::vector<Resources> resources={{false,false,false},{true,false,true},{false,true,false},{true,true,false}};
    const std::vector<const char*> supplied={nullptr,"","0","1","-1"};
    const std::string message="COMPAT exact_JAR_property sound=0 reason=missing_JAD_only_MIDI_resource";
    for(const auto& identity:identities)for(const auto& files:resources)for(const char* prior:supplied) {
        g_props={{"other.property","unchanged"},{"Nokia-Platform","Nokia627*"}};
        if(prior)g_props["sound"]=prior;
        g_jar_files={{"assets/unchanged.bin",{0,1,0xff,0,2}}};
        if(files.mid)g_jar_files["sound1.mid"]={0x4d,0x54,0x68,0x64,0,0xff};
        if(files.mp3)g_jar_files["sound1.mp3"]={0x49,0x44,0x33,0,0xff};
        auto expected=g_props;const auto before_files=g_jar_files;logs.clear();
        const bool eligible=identity.second&&files.eligible&&!prior;
        if(eligible)expected["sound"]="0";
        const std::vector<std::string> expected_logs=eligible?std::vector<std::string>{message}:std::vector<std::string>{};
        production_sound_alias(identity.first);
        EXPECT(g_props==expected,"sound alias only exact eligible combination");
        CHECK(g_jar_files==before_files);CHECK(logs==expected_logs);
        production_sound_alias(identity.first);
        CHECK(g_props==expected&&g_jar_files==before_files);CHECK(logs==expected_logs);
    }
    g_props={{"other.property","unchanged"}};g_jar_files={{"SOUND1.MID",{1}},{"sound1.MID",{2}}};
    auto before_files=g_jar_files;logs.clear();production_sound_alias(exact);
    CHECK(!g_props.count("sound"));CHECK(g_jar_files==before_files&&logs.empty());
    // Presence, not decoder validity/byte length, is what this narrow rule tests.
    g_jar_files={{"sound1.mid",{}}};before_files=g_jar_files;production_sound_alias(exact);
    CHECK(g_props.at("sound")=="0");CHECK(g_jar_files==before_files&&logs==std::vector<std::string>{message});
}
static void key_tests() {
    // Mock only type_compatible/current. The full adapt_key body is production code.
    const std::string full="com/nokia/mid/ui/FullCanvas";
    mock_canvas_types={{1,"javax/microedition/lcdui/Canvas"},{2,"javax/microedition/lcdui/game/GameCanvas"},
                       {3,full},{4,full}}; // Two distinct compatible FullCanvas object references.
    std::vector<int> codes={1,6,2,5};
    for(int code=-8;code<=64;++code)if(std::find(codes.begin(),codes.end(),code)==codes.end())codes.push_back(code);
    codes.push_back(std::numeric_limits<int>::min());codes.push_back(std::numeric_limits<int>::max());
    const std::unordered_map<int,int> conversions={{1,-1},{6,-2},{2,-3},{5,-4}};
    for(const auto& mode:std::vector<std::pair<int,bool>>{{0,false},{-1,false},{1,false},{2,false},{3,true},{4,true},{5,false}}) {
        g_current=mode.first;const auto before_types=mock_canvas_types;
        for(int code:codes) {
            type_queries.clear();const auto found=conversions.find(code);
            const int expected=mode.second&&found!=conversions.end()?found->second:code;
            EXPECT(adapt_key(code)==expected,mode.second?"FullCanvas key adaptation":"ordinary canvas keeps key code");
            if(g_current>0)CHECK(type_queries.size()==1&&type_queries[0].first==g_current&&type_queries[0].second==full);
            else CHECK(type_queries.empty());
        }
        CHECK(g_current==mode.first&&mock_canvas_types==before_types);
    }
}
int main(int argc,char** argv) {
    try {
        if(argc!=3)throw std::runtime_error("Usage: fixture GROUP OWNED_TEMP_DIR");root=fs::canonical(argv[2]);
        const std::string group=argv[1];
        if(group=="system")system_tests();else if(group=="farm")farm_tests();else if(group=="canvas")canvas_tests();else if(group=="star")star_tests();else if(group=="sound")sound_tests();else if(group=="key")key_tests();else throw std::runtime_error("Unknown group");
        std::cout<<"PASS "<<group<<": "<<checks<<" assertions\n";return 0;
    } catch(const std::exception& e) {std::cerr<<"FAIL: "<<e.what()<<"\n";return 1;}
}
