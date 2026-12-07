// Host-only regression fixture. All policy under test comes from real headers.
// Synthetic JAR bytes below test SHA identities, not ZIP/VM parsing.
#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

// Exercise the existing filesystem-failure injection seam without production edits.
enum class RenameFault { None, FatReplace, FatCommitFailure, FatRollbackFailure };
static RenameFault rename_fault=RenameFault::None;
static int temporary_renames=0;
static bool ends_with(const std::string& s,const std::string& suffix) {
    return s.size()>=suffix.size()&&s.compare(s.size()-suffix.size(),suffix.size(),suffix)==0;
}
static int fixture_rename(const char* from,const char* to) {
    const std::string source(from);
    if(rename_fault!=RenameFault::None&&ends_with(source,".tmp")) {
        if(++temporary_renames==1){errno=EEXIST;return -1;}
        if(rename_fault!=RenameFault::FatReplace){errno=EIO;return -1;}
    }
    if(rename_fault==RenameFault::FatRollbackFailure&&ends_with(source,".previous")) {
        errno=EACCES;return -1;
    }
    return std::rename(from,to);
}
#define HOST_MENU_SETTINGS_RENAME fixture_rename
#include "vita/original_controls.h"
#include "chapter_save_ui.h"
#include "speed_keys.h"

namespace fs=std::filesystem;
static fs::path test_root;
static unsigned checks=0;
static void require(bool ok,const char* message,int line) {
    ++checks;
    if(!ok)throw std::runtime_error(std::string(message)+" (fixture line "+std::to_string(line)+")");
}
#define CHECK(expr) require(bool(expr),#expr,__LINE__)
#define EXPECT(expr,message) require(bool(expr),message,__LINE__)
static fs::path inside(const fs::path& p) {
    const auto absolute=fs::absolute(p).lexically_normal();
    const auto relative=absolute.lexically_relative(test_root);
    CHECK(!relative.empty()&&*relative.begin()!="..");
    return absolute;
}
static std::string file(const std::string& relative) { return inside(test_root/relative).string(); }
static void put(const fs::path& path,const std::string& bytes) {
    const auto safe=inside(path);fs::create_directories(safe.parent_path());
    std::ofstream out(safe,std::ios::binary|std::ios::trunc);
    CHECK(bool(out));out.write(bytes.data(),std::streamsize(bytes.size()));out.close();CHECK(!out.fail());
}
static std::string get(const fs::path& path) {
    std::ifstream in(inside(path),std::ios::binary);CHECK(bool(in));
    std::string result{std::istreambuf_iterator<char>(in),{}};CHECK(!in.bad());return result;
}
static void erase_file(const fs::path& path) {
    const auto safe=inside(path);CHECK(fs::is_regular_file(safe));CHECK(fs::remove(safe));
}
static void move_file(const fs::path& from,const fs::path& to) {
    const auto a=inside(from),b=inside(to);CHECK(fs::exists(a)&&!fs::exists(b));fs::rename(a,b);
}
static bool same(const host_keymap::Config& a,const host_keymap::Config& b) {
    return a.automatic==b.automatic&&a.bindings==b.bindings;
}
static host_keymap::Config custom(int phone,int input) {
    host_keymap::Config c;c.automatic=false;CHECK(host_keymap::assign(c,false,phone,0,input));return c;
}
static void menu_tests() {
    using namespace menu_actions;
    CHECK(host_menu::visible_rows==9);
    for(int count:{10,19}) {
        CHECK(move(0,-1,count)==count-1);CHECK(move(count-1,1,count)==0);
        for(int i=0;i<count;++i)CHECK(move(move(i,1,count),-1,count)==i);
    }
    CHECK(move(18,1,0)==0);CHECK(page(0,1,0,9)==0);CHECK(page(0,1,19,0)==0);
    CHECK(page(0,1,10,9)==9);CHECK(page(8,1,10,9)==9);CHECK(page(9,1,10,9)==0);
    CHECK(page(0,-1,10,9)==9);CHECK(page(17,1,19,9)==18);CHECK(page(18,1,19,9)==0);
    CHECK(page(9,-1,19,9)==0);CHECK(page(5,1,19,9)==14);CHECK(page(14,-1,19,9)==5);
    CHECK(page(18,-1,19,9)==9);CHECK(page(18,1,19,9)==0);
    Repeat repeat;
    CHECK(repeat.update(1,1000)==1&&!repeat.browsing);
    CHECK(repeat.update(1,1299)==0);
    EXPECT(repeat.update(1,1300)==1&&repeat.browsing,"menu initial repeat at300ms");
    CHECK(repeat.update(1,1379)==0);CHECK(repeat.update(1,1380)==1);
    CHECK(repeat.update(-1,1381)==-1&&!repeat.browsing);CHECK(repeat.update(-1,1680)==0);
    CHECK(repeat.update(-1,1681)==-1);CHECK(repeat.update(0,1690)==0&&repeat.direction==0);
    CHECK(repeat.update(1,1691)==1&&!repeat.browsing);
    using F=host_menu::Focus;
    CHECK(host_menu::option_step(F::Games,-1)==F::Bezel);
    CHECK(host_menu::option_step(F::Bezel,-1)==F::Bezel);
    CHECK(host_menu::option_step(F::Bezel,1)==F::Filter);
    CHECK(host_menu::option_step(F::Fps,1)==F::Fps);
    int bezel=4;for(int expected:{5,6,1,2,3,0,4}){bezel=host_menu::next_bezel(bezel);CHECK(bezel==expected);}
    host_menu::Settings settings;CHECK(settings.bezel==4&&settings.show_fps);
    for(int i=1;i<=display_filter::count;++i){CHECK(host_menu::change_filter(settings,1));CHECK(int(settings.filter)==i%display_filter::count);}
    CHECK(!host_menu::change_filter(settings,0));
}
static void editor_tests() {
    using namespace host_keymap;
    const std::string id(64,'a');Store store;Editor e;
    e.begin(store,id,"fixture",false,true);
    CHECK(e.open&&e.was_paused&&e.page==Page::SaveExit&&e.save_selection==0);
    CHECK(act(e,Action::Confirm)==Result::SaveInstant);
    CHECK(act(e,Action::Down)==Result::None&&e.save_selection==1);
    CHECK(act(e,Action::Confirm)==Result::None&&e.pending==Pending::Delete);
    CHECK(act(e,Action::NextPage)==Result::None&&e.page==Page::SaveExit);
    act(e,Action::Down);CHECK(e.save_selection==1);
    CHECK(act(e,Action::Back)==Result::None&&e.pending==Pending::None);
    act(e,Action::Confirm);CHECK(act(e,Action::Confirm)==Result::DeleteInstant&&e.pending==Pending::None);
    act(e,Action::Down);CHECK(e.save_selection==2);
    act(e,Action::Down);CHECK(e.save_selection==2);
    CHECK(act(e,Action::Confirm)==Result::None&&e.pending==Pending::Exit);
    CHECK(act(e,Action::PreviousPage)==Result::None&&e.page==Page::SaveExit);
    CHECK(act(e,Action::Confirm)==Result::ExitGame);
    CHECK(act(e,Action::Back)==Result::Close);
    act(e,Action::NextPage);CHECK(e.page==Page::Keymap);
    act(e,Action::PreviousPage);CHECK(e.page==Page::SaveExit);
    act(e,Action::PreviousPage);CHECK(e.page==Page::Keymap);
    const std::string before=serialize(store);
    CHECK(act(e,Action::Confirm)==Result::None&&e.phase==Phase::Slot&&e.slot==0);
    act(e,Action::Left);CHECK(e.slot==2);act(e,Action::Right);CHECK(e.slot==0);
    act(e,Action::Confirm);CHECK(e.phase==Phase::Choice);
    e.choice=choice_for_input(RRight);act(e,Action::Confirm);
    CHECK(e.phase==Phase::Slot&&!e.draft.automatic&&e.draft.bindings[N5][0]==RRight);
    CHECK(serialize(store)==before);
    act(e,Action::Confirm);CHECK(e.phase==Phase::Choice);
    act(e,Action::Back);CHECK(e.phase==Phase::Slot);
    act(e,Action::Back);CHECK(e.phase==Phase::Phone);
    CHECK(act(e,Action::Back)==Result::Close&&serialize(store)==before);
    CHECK(act(e,Action::Global)==Result::None&&e.global);
    CHECK(act(e,Action::Save)==Result::Save&&serialize(store)==before);
    CHECK(act(e,Action::Reset)==Result::None&&e.draft.automatic&&e.phase==Phase::Phone);
    CHECK(act(e,Action::Close)==Result::Close);
    // Search the actual sparse phone-navigation graph, rather than a second grid implementation.
    std::set<int> reachable={N5};std::vector<int> pending={N5};
    while(!pending.empty()) {
        const int phone=pending.back();pending.pop_back();
        for(Action a:{Action::Up,Action::Down,Action::Left,Action::Right}) {
            Editor next;next.begin(store,id,"fixture",false,false);next.page=Page::Keymap;next.phone=phone;
            act(next,a);if(reachable.insert(next.phone).second)pending.push_back(next.phone);
        }
    }
    EXPECT(reachable.size()==PhoneCount,"all19 editor phone rows reachable");
    ChoiceRepeat repeat;
    CHECK(repeat.update(true,1,true,1000)==1);CHECK(repeat.update(true,1,false,1319)==0);
    CHECK(repeat.update(true,1,false,1320)==1);CHECK(repeat.update(true,1,false,1399)==0);
    CHECK(repeat.update(true,1,false,1400)==1);
    CHECK(repeat.update(true,1,false,1401,true)==0&&repeat.direction==0);
    CHECK(repeat.update(false,1,true,2000)==0);CHECK(repeat.update(true,0,true,2000)==0);
}
static void keymap_tests() {
    using namespace host_keymap;
    const std::string id(64,'a'),other(64,'b');
    CHECK(SlotCount==3&&PhoneCount==19&&InputCount==23);
    Config c;c.automatic=false;
    CHECK(assign(c,false,Fire,0,DUp));CHECK(assign(c,false,Fire,1,SUp));CHECK(assign(c,false,Fire,2,RUp));
    CHECK(valid(c)&&c.bindings[Fire][2]==RUp);
    Store three_slots,roundtrip;three_slots.global=c;
    CHECK(parse(serialize(three_slots),roundtrip)&&same(roundtrip.global,c)&&roundtrip.global.bindings[Fire][2]==RUp);
    CHECK(assign(c,false,Fire,0,RUp));CHECK(c.bindings[Fire][2]==none);
    CHECK(assign(c,false,N1,0,RUp)); // Sharing across phone keys remains intentional.
    CHECK(codes(c,false,uint32_t(1)<<RUp)==std::set<int>({-5,49}));
    CHECK(!assign(c,false,PhoneCount,0,A)&&!assign(c,false,Fire,3,A)&&!assign(c,false,Fire,0,InputCount));
    Config independent;independent.automatic=false;
    CHECK(assign(independent,false,N1,0,DUp));CHECK(assign(independent,false,N2,0,SUp));CHECK(assign(independent,false,N3,0,RUp));
    auto mask=[](int i){return uint32_t(1)<<i;};
    CHECK(codes(independent,false,mask(DUp)|mask(SUp)|mask(RUp))==std::set<int>({49,50,51}));
    CHECK(codes(independent,false,mask(DUp)|mask(RUp))==std::set<int>({49,51}));
    const auto all=codes(Config{},false,(uint32_t(1)<<InputCount)-1);
    CHECK(all.size()==PhoneCount);for(int code:phone_codes)CHECK(all.count(code)==1);
    CHECK(codes(Config{},false,mask(DUp))==std::set<int>({50}));
    CHECK(codes(Config{},true,mask(DUp)|mask(SUp))==std::set<int>({-1}));
    Tracker tracker;std::vector<std::pair<int,bool>> edges;
    const auto emit=[&](int code,bool release){edges.emplace_back(code,release);};
    tracker.update(codes(Config{},true,mask(DUp)|mask(SUp)),emit);
    CHECK((edges==std::vector<std::pair<int,bool>>{{-1,false}}));edges.clear();
    tracker.update(codes(Config{},true,mask(SUp)),emit);CHECK(edges.empty());
    tracker.update({},emit);CHECK((edges==std::vector<std::pair<int,bool>>{{-1,true}}));edges.clear();
    tracker.update({49},emit);edges.clear();tracker.update({50},emit);
    CHECK((edges==std::vector<std::pair<int,bool>>{{49,true},{50,false}}));
    Store store;store.games[id]=custom(N1,A);store.games[other]=custom(N2,B);
    const auto other_before=store.games[other];const auto replacement=custom(Fire,Y);
    const auto path=file("keymap.cfg");
    CHECK(commit(path,store,id,replacement,true));CHECK(!store.games.count(id));
    EXPECT(store.games.count(other)&&same(store.games.at(other),other_before),"other game override survives global commit");
    CHECK(same(lookup(store,id),replacement)&&same(store.global,replacement));
    Store loaded;CHECK(load(path,loaded)&&serialize(loaded)==serialize(store));
    CHECK(commit(path,store,id,c,false)&&same(lookup(store,id),c));
    const auto before=serialize(store);
    CHECK(!commit(file("missing-parent/keymap.cfg"),store,id,replacement,true));
    CHECK(serialize(store)==before);CHECK(!commit(path,store,"BAD",replacement,false));
    Config duplicate=c;duplicate.bindings[Fire]={A,A,none};CHECK(!valid(duplicate));
    Store bad;bad.global=duplicate;CHECK(!save(path,bad));
    std::ostringstream v1;v1<<"J2ME_KEYMAP 1\nglobal custom";
    for(int phone=0;phone<PhoneCount;++phone)v1<<' '<<(phone==N1?int(A):none)<<" -1";
    v1<<'\n';Store legacy;CHECK(parse(v1.str(),legacy)&&!legacy.global.automatic);
    CHECK(legacy.global.bindings[N1][0]==A&&legacy.global.bindings[N1][2]==none);
    CHECK(parse(serialize(legacy),loaded)&&serialize(legacy)==serialize(loaded));
    const std::vector<std::string> invalid={
        "J2ME_KEYMAP 3\nglobal auto\n","J2ME_KEYMAP 2\n","J2ME_KEYMAP 2\nglobal auto\nglobal auto\n",
        "J2ME_KEYMAP 2\nglobal auto extra\n","J2ME_KEYMAP 2\nglobal custom -1\n",
        "J2ME_KEYMAP 2\nglobal auto\n"+std::string(64,'A')+" auto\n",
        "J2ME_KEYMAP 2\nglobal auto\n"+id+" auto\n"+id+" auto\n",
        std::string(4*1024*1024+1,'x'),serialize(bad)
    };
    for(const auto& record:invalid){const auto old=serialize(loaded);CHECK(!parse(record,loaded)&&serialize(loaded)==old);}
    Config range=c;range.bindings[Fire][0]=InputCount;bad.global=range;
    CHECK(!parse(serialize(bad),loaded));
    Store boundary;
    for(unsigned i=0;i<8193;++i){std::ostringstream id_text;id_text<<std::hex<<i;auto text=id_text.str();boundary.games[std::string(64-text.size(),'0')+text]=Config{};}
    CHECK(!parse(serialize(boundary),loaded));boundary.games.erase(boundary.games.begin());
    CHECK(parse(serialize(boundary),loaded)&&loaded.games.size()==8192);
    erase_file(path);put(path+".previous",before);CHECK(load(path,loaded)&&serialize(loaded)==before);
    put(path,"broken");const auto untouched=serialize(loaded);CHECK(!load(path,loaded)&&serialize(loaded)==untouched);
}
static void controls_tests() {
    using namespace vita_original_controls;
    using namespace host_keymap;
    CHECK(analog(128,128,128,128)==0);
    for(unsigned center:{64u,128u,192u})CHECK(analog(center,center,center,center)==0);
    EXPECT(analog(63,128,128,128)==bit(SLeft),"left stick does not alias dpad");
    CHECK(analog(193,128,128,128)==bit(SRight));CHECK(analog(128,63,128,128)==bit(SUp));
    CHECK(analog(128,193,128,128)==bit(SDown));CHECK(analog(128,128,63,128)==bit(RLeft));
    CHECK(analog(128,128,193,128)==bit(RRight));CHECK(analog(128,128,128,63)==bit(RUp));
    CHECK(analog(128,128,128,193)==bit(RDown));
    CHECK(analog(0,255,255,0)==(bit(SLeft)|bit(SDown)|bit(RRight)|bit(RUp)));
    CHECK(rear(0,0)==bit(ZL)&&rear(239,179)==bit(ZL));
    CHECK(rear(720,0)==bit(ZR)&&rear(959,179)==bit(ZR));
    CHECK(rear(0,364)==bit(Plus)&&rear(239,543)==bit(Plus));
    CHECK(rear(720,364)==bit(R3)&&rear(959,543)==bit(R3));
    for(auto point:{std::pair<int,int>{240,0},{719,543},{0,180},{959,363},{480,272},{-1,0},{960,0},{0,-1},{0,544}})
        CHECK(rear(point.first,point.second)==0);
    for(int bezel=1;bezel<=3;++bezel) {
        const int expected[4][3]={{49,50,51},{52,53,54},{55,56,57},{42,48,35}};
        std::set<int> reachable;
        for(int row=0;row<4;++row)for(int col=0;col<3;++col) {
            const auto hit=skin_touch(bezel,990+100*col,210+110*row);
            CHECK(hit.input==-1&&!hit.menu&&hit.code==expected[row][col]);reachable.insert(hit.code);
        }
        for(auto point:{std::pair<int,int>{190,320},{190,200},{190,440},{65,320},{310,320},{110,520},{260,520}}) {
            const auto hit=skin_touch(bezel,point.first,point.second);CHECK(hit.code!=0);reachable.insert(hit.code);
        }
        EXPECT(reachable.size()==PhoneCount,"phone artwork exposes all19 phone codes including star zero hash");
        CHECK(skin_touch(bezel,940,155).code==49&&skin_touch(bezel,1239,594).code==35);
        CHECK(skin_touch(bezel,1240,594).code==0&&skin_touch(bezel,940,595).code==0);
    }
    for(int bezel=4;bezel<=6;++bezel) {
        for(const auto& anchor:host_controller::game_layout(bezel)) {
            const auto hit=skin_touch(bezel,anchor.x+anchor.w/2,anchor.y+anchor.h/2);
            if(anchor.input==host_controller::Menu)CHECK(hit.menu&&hit.input==-1&&hit.code==0);
            else CHECK(!hit.menu&&hit.code==0&&hit.input==(anchor.input==host_controller::Zero?R3:anchor.input));
        }
        const auto no_hit=skin_touch(bezel,640,360);CHECK(no_hit.code==0&&no_hit.input==-1&&!no_hit.menu);
    }
    for(int bezel=0;bezel<=6;++bezel) {
        const auto no_hit=skin_touch(bezel,-1,-1);CHECK(no_hit.code==0&&no_hit.input==-1&&!no_hit.menu);
    }
    int x=-1,y=-1;
    EXPECT(!to_original(0,0,x,y)&&!to_original(0,1,x,y),"top letterbox bars do not generate input");
    CHECK(x==-1&&y==-1);CHECK(!to_original(0,542,x,y)&&!to_original(0,543,x,y));
    CHECK(!to_original(-1,2,x,y)&&!to_original(960,2,x,y));
    CHECK(to_original(0,2,x,y)&&x==0&&y==0);CHECK(to_original(959,541,x,y)&&x==1278&&y==718);
    for(auto size:{std::pair<int,int>{16,16},{240,320},{320,240},{640,640}}) {
        CHECK(to_game(300,32,size.first,size.second,x,y)&&x==0&&y==0);
        CHECK(to_game(659,511,size.first,size.second,x,y)&&x==478*size.first/480&&y==638*size.second/640);
        CHECK(!to_game(299,32,size.first,size.second,x,y));CHECK(!to_game(660,32,size.first,size.second,x,y));
        CHECK(!to_game(300,31,size.first,size.second,x,y));CHECK(!to_game(300,512,size.first,size.second,x,y));
        CHECK(!to_game(300,1,size.first,size.second,x,y));
        for(int sy=32;sy<512;sy+=17)for(int sx=300;sx<660;sx+=13) {
            CHECK(to_game(sx,sy,size.first,size.second,x,y));
            CHECK(x==((sx*4/3-400)*size.first)/480&&y==(((sy-2)*4/3-40)*size.second)/640);
        }
    }
    CHECK(!to_game(400,200,0,320,x,y)&&!to_game(400,200,240,641,x,y));
}
static void settings_tests() {
    const auto path=file("menu.cfg");host_menu::Settings settings;
    put(path,"J2ME_MENU 1\nbezel=6\nshow_fps=0\n");
    CHECK(host_menu::load_settings(path,settings)&&settings.bezel==0&&!settings.show_fps);
    put(path,"J2ME_MENU 2\nbezel=5\nshow_fps=0\nfilter=999\n");
    CHECK(host_menu::load_settings(path,settings)&&settings.bezel==5&&!settings.show_fps&&settings.filter==display_filter::Filter::Original);
    settings.bezel=2;settings.show_fps=true;settings.filter=display_filter::Filter::Crt;
    CHECK(host_menu::save_settings(path,settings));const auto original=get(path);
    host_menu::Settings loaded;CHECK(host_menu::load_settings(path,loaded));
    CHECK(loaded.bezel==2&&loaded.show_fps&&loaded.filter==display_filter::Filter::Crt);
    erase_file(path);put(path+".previous",original);CHECK(host_menu::load_settings(path,loaded)&&loaded.bezel==2);
    put(path,"J2ME_MENU 99\nbezel=0\nshow_fps=0\n");loaded.bezel=6;
    EXPECT(!host_menu::load_settings(path,loaded)&&loaded.bezel==6,"malformed main does not recover previous");
    put(path,std::string(1025,'x'));CHECK(!host_menu::load_settings(path,loaded)&&loaded.bezel==6);
    CHECK(!host_menu::load_settings(std::string("bad\0path",8),loaded));
    CHECK(!host_menu::save_record(std::string("bad\0path",8),"anything"));
    // Every rename is the production transaction; only the storage service is faulted.
    for(auto fault:{RenameFault::FatReplace,RenameFault::FatCommitFailure,RenameFault::FatRollbackFailure}) {
        rename_fault=RenameFault::None;put(path,original);if(fs::exists(path+".previous"))erase_file(path+".previous");
        rename_fault=fault;temporary_renames=0;loaded.bezel=3;
        const bool ok=host_menu::save_settings(path,loaded);rename_fault=RenameFault::None;
        CHECK(temporary_renames==2);
        if(fault==RenameFault::FatReplace){CHECK(ok);CHECK(host_menu::load_settings(path,settings)&&settings.bezel==3);}
        else {CHECK(!ok);CHECK(host_menu::load_settings(path,settings)&&settings.bezel==2);}
        CHECK(!fs::exists(path+".tmp"));
        if(fault==RenameFault::FatRollbackFailure){CHECK(!fs::exists(path)&&fs::exists(path+".previous"));}
    }
}
static void speed_tests() {
    CHECK(host_speed::next(0)==30&&host_speed::next(30)==60&&host_speed::next(60)==0);
    CHECK(host_speed::normalize(59)==0&&host_speed::normalize(-1)==0);
    const auto jar=file("old-name.jar"),renamed=file("new-name.jar");put(jar,"abc");
    const std::string expected="sha256:ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    speed_keys::State state;state.dir=test_root.string();std::map<std::string,int> empty;
    CHECK(speed_keys::lookup(state,empty,jar)==0&&state.hashed==0&&state.memo.empty()&&state.cache.empty());
    const auto key=speed_keys::key_for(state,jar);CHECK(key==expected&&state.hashed==1);
    CHECK(speed_keys::key_for(state,jar)==key&&state.hashed==1);
    move_file(jar,renamed);speed_keys::State next;next.dir=test_root.string();
    CHECK(speed_keys::key_for(next,renamed)==key);std::map<std::string,int> speeds={{key,30}};
    CHECK(speed_keys::lookup(next,speeds,renamed)==30);
    CHECK(speed_keys::save_cache(next)&&!next.cache_dirty);
    speed_keys::State cached;cached.dir=test_root.string();speed_keys::load_cache(cached);
    CHECK(speed_keys::key_for(cached,renamed)==key&&cached.hashed==0&&cached.hits==1);
    const auto missing=file("missing.jar");std::map<std::string,int> old={{renamed,60},{key,30},{missing,60}};
    CHECK(host_speed::save(next.cfg(),old));const auto old_bytes=get(next.cfg());
    auto migrated=speed_keys::migrate(next,old);
    CHECK(migrated.migrated==1&&migrated.kept==1&&migrated.rewritten&&migrated.bak_written&&migrated.save_ok);
    CHECK(old.at(key)==30&&old.at(missing)==60&&!old.count(renamed));CHECK(get(next.bak())==old_bytes);
    old[key]=60;CHECK(speed_keys::rewrite(next,old));CHECK(get(next.bak())==old_bytes);
    std::map<std::string,int> loaded;CHECK(host_speed::load(next.cfg(),loaded)&&loaded==old);
    CHECK(!speed_keys::is_hash_key("sha256:"+std::string(64,'A')));
    CHECK(!speed_keys::is_hash_key("sha256:"+std::string(63,'a')));
}
static std::string word(uint32_t value) {
    std::string out;for(int shift:{24,16,8,0})out.push_back(char(value>>shift));return out;
}
static std::string snapshot(const std::string& payload,bool modern=false) {
    std::string out;
    if(modern)for(uint32_t value:{0xd24d5332u,1u,2u,1u,0u,1u,1u})out+=word(value);
    return out+word(uint32_t(payload.size()))+payload;
}
static std::string encoded_store(const std::string& name) {
    static const char hex[]="0123456789abcdef";std::string out="r";
    for(unsigned char c:name){out+=hex[c>>4];out+=hex[c&15];}return out+".bin";
}
static void chapter_tests() {
    const auto source=file("source.jar"),target=file("target.jar"),same_jar=file("same-source.jar");
    put(source,"source jar");put(target,"target jar");put(same_jar,"source jar");
    const auto source_id=chapter_save::jar_identity(source),target_id=chapter_save::jar_identity(target);
    CHECK(source_id.size()==64&&target_id.size()==64&&source_id!=target_id);
    const auto root=file("rms"),source_dir=root+"/suites/"+source_id,target_dir=root+"/suites/"+target_id;
    const auto src=snapshot("chapter one progress"),journal=snapshot("journal progress",true),old=snapshot("target old progress");
    put(source_dir+"/r61.bin",src);put(source_dir+"/r62.bin.previous",journal);
    put(source_dir+"/ignored.tmp","ignore me");put(target_dir+"/r61.bin",old);put(target_dir+"/r63.bin",snapshot("old extra"));
    const auto state_path=file("state/target.jar.sav");put(state_path,"J2S5 left unchanged");
    CHECK(j2me_rms::valid_snapshot(source_dir+"/r61.bin")&&j2me_rms::valid_snapshot(source_dir+"/r62.bin.previous"));
    const std::vector<chapter_ui::Entry> entries={{"source",source},{"target",target}};
    chapter_ui::State ui;CHECK(ui.begin(entries,1)&&ui.sources.size()==1);
    CHECK(ui.act(chapter_ui::Action::Confirm)==chapter_ui::Event::Prepare);
    std::string error;CHECK(ui.prepare(root,error)&&ui.confirming&&ui.stores==2);
    ui.busy=true;CHECK(ui.act(chapter_ui::Action::Back)==chapter_ui::Event::None&&ui.open&&ui.confirming);ui.busy=false;
    CHECK(ui.act(chapter_ui::Action::Confirm)==chapter_ui::Event::Import);
    const auto result=ui.execute(root);CHECK(result.ok&&result.stores==2&&!ui.open&&!ui.confirming);
    CHECK(get(target_dir+"/r61.bin")==src&&get(target_dir+"/r62.bin")==journal&&!fs::exists(target_dir+"/r63.bin"));
    CHECK(get(source_dir+"/r61.bin")==src&&get(source_dir+"/r62.bin.previous")==journal);
    CHECK(result.backup.find(root+"/chapter-backups/"+target_id+"/old-")==0);
    CHECK(get(result.backup+"/r61.bin")==old&&get(result.backup+"/r63.bin")==snapshot("old extra"));
    CHECK(get(state_path)=="J2S5 left unchanged");CHECK(!fs::exists(target_dir+".chapter-old")&&!fs::exists(target_dir+".chapter-new"));
    chapter_ui::State duplicate;
    CHECK(duplicate.begin(std::vector<chapter_ui::Entry>{{"source",source},{"same",same_jar}},1));
    CHECK(!duplicate.prepare(root,error)&&!duplicate.confirming&&duplicate.source_id==duplicate.target_id);
    for(const auto& changed:{source,target}) {
        chapter_ui::State pending;CHECK(pending.begin(entries,1)&&pending.prepare(root,error));
        const auto before=get(changed);put(changed,changed==source?"SOURCE JAR":"TARGET JAR"); // Same length; no stat cache may hide replacement.
        const auto refused=pending.execute(root);
        EXPECT(!refused.ok&&!refused.error.empty(),"changed JAR cannot import");
        CHECK(get(target_dir+"/r61.bin")==src&&get(source_dir+"/r61.bin")==src);put(changed,before);
    }
    chapter_ui::State back;CHECK(back.begin(entries,1)&&back.prepare(root,error));
    CHECK(back.act(chapter_ui::Action::Back)==chapter_ui::Event::None&&!back.confirming&&back.source_id.empty());
    back.act(chapter_ui::Action::Back);CHECK(!back.open);
    std::vector<chapter_ui::Entry> many;for(int i=0;i<14;++i)many.push_back({std::to_string(i),file("chapter-"+std::to_string(i)+".jar")});
    chapter_ui::State paged;CHECK(paged.begin(many,7)&&paged.sources.size()==13&&chapter_ui::State::rows==6);
    paged.act(chapter_ui::Action::Up);CHECK(paged.selected==12);
    paged.act(chapter_ui::Action::NextPage);CHECK(paged.selected==0);
    paged.act(chapter_ui::Action::NextPage);CHECK(paged.selected==6);
    // Interrupted target rollback and staging preservation use actual recovery directories.
    const std::string interrupted_id(64,'d'),interrupted=root+"/suites/"+interrupted_id;
    put(interrupted+".chapter-old/r61.bin",old);put(interrupted+".chapter-new/r61.bin",src);
    CHECK(chapter_save::recover(root,interrupted_id,error));CHECK(get(interrupted+"/r61.bin")==old);
    CHECK(!fs::exists(interrupted+".chapter-old")&&!fs::exists(interrupted+".chapter-new"));
    CHECK(get(root+"/chapter-backups/"+interrupted_id+"/staging-1/r61.bin")==src);
    CHECK(chapter_save::recover(file("absent-rms"),interrupted_id,error)&&!fs::exists(file("absent-rms")));
    // A damaged primary wins over a valid journal; never silently imports stale data.
    put(source_dir+"/r61.bin.previous",src);put(source_dir+"/r61.bin","bad");
    std::vector<chapter_save::Store> stores;CHECK(!chapter_save::inspect(root,source_id,stores,error));put(source_dir+"/r61.bin",src);
    // A symlink is not a safe RMS file or transaction directory.
    const std::string unsafe_id(64,'e'),unsafe=root+"/suites/"+unsafe_id;
    fs::create_directories(inside(unsafe));fs::create_symlink(inside(source_dir+"/r61.bin"),inside(unsafe+"/r61.bin"));
    CHECK(!chapter_save::inspect(root,unsafe_id,stores,error));
    fs::create_directory_symlink(inside(source_dir),inside(interrupted+".chapter-new"));
    CHECK(!chapter_save::recover(root,interrupted_id,error));CHECK(get(source_dir+"/r61.bin")==src);
    // Count and byte budgets are exercised without copying giant data or using external resources.
    const std::string count_id(64,'f'),count_dir=root+"/suites/"+count_id;
    for(int i=0;i<257;++i)put(count_dir+"/"+encoded_store("store"+std::to_string(i)),"");
    CHECK(!chapter_save::inspect(root,count_id,stores,error));erase_file(count_dir+"/"+encoded_store("store256"));
    CHECK(chapter_save::inspect(root,count_id,stores,error)&&stores.size()==256);
    const std::string size_id(64,'c'),large=root+"/suites/"+size_id+"/r61.bin";
    fs::create_directories(inside(fs::path(large).parent_path()));
    for(uint32_t bytes:{32u*1024*1024,32u*1024*1024+4}) {
        std::ofstream out(inside(large),std::ios::binary|std::ios::trunc);CHECK(bool(out));
        const auto length=word(bytes-4);out.write(length.data(),4);out.seekp(bytes-1);out.put('\0');out.close();CHECK(!out.fail());
        CHECK(j2me_rms::valid_snapshot(large));
        CHECK(chapter_save::inspect(root,size_id,stores,error)==(bytes==32u*1024*1024));
    }
}
static void deletion_tests() {
    using namespace menu_actions;
    Deletion deletion;CHECK(!deletion.begin("","none"));CHECK(deletion.begin("game.jar","Game"));
    CHECK(deletion.act(Action::Confirm)==Result::None&&deletion.confirming);
    deletion.act(Action::Down);CHECK(deletion.selection==0);
    deletion.act(Action::Back);CHECK(deletion.open&&!deletion.confirming);
    deletion.act(Action::Down);CHECK(deletion.selection==1);
    CHECK(deletion.act(Action::Confirm)==Result::None);CHECK(deletion.act(Action::Confirm)==Result::DeleteInstant&&!deletion.open);
    CHECK(deletion.begin("game.jar","Game"));CHECK(deletion.act(Action::Confirm)==Result::None);
    CHECK(deletion.act(Action::Confirm)==Result::DeleteGame&&!deletion.open);
    CHECK(deletion.begin("game.jar","Game"));deletion.act(Action::Back);CHECK(!deletion.open);
    const auto root=file("delete"),jar=root+"/games/game.JAR";
    put(jar,"jar bytes");put(jar+".screen","320x240");put(root+"/state/game.JAR.sav","J2S5");
    put(root+"/rms/progress.bin","progress");put(root+"/keymap.cfg","keymap");put(root+"/speed.cfg","speed");
    CHECK(remove_game(jar,root));CHECK(!fs::exists(jar));
    CHECK(get(jar+".screen")=="320x240"&&get(root+"/state/game.JAR.sav")=="J2S5");
    CHECK(get(root+"/rms/progress.bin")=="progress"&&get(root+"/keymap.cfg")=="keymap"&&get(root+"/speed.cfg")=="speed");
    const auto outside=file("outside.jar");put(outside,"not a selected game");
    CHECK(!remove_game(outside,root)&&!remove_game(root+"/../outside.jar",root));
    fs::create_symlink(inside(outside),inside(root+"/games/symlink.jar"));CHECK(!remove_game(root+"/games/symlink.jar",root));
    CHECK(get(outside)=="not a selected game");put(root+"/games/not-a-jar.bin","keep");CHECK(!remove_game(root+"/games/not-a-jar.bin",root));
    fs::create_directory(inside(root+"/games/directory.jar"));CHECK(!remove_game(root+"/games/directory.jar",root));
}
int main(int argc,char** argv) {
    if(argc!=3){std::cerr<<"usage: fixture GROUP EXISTING_TEMP_DIRECTORY\n";return 2;}
    try {
        test_root=fs::canonical(argv[2]);CHECK(fs::is_directory(test_root));
        const std::string group=argv[1];
        if(group=="menu")menu_tests();else if(group=="editor")editor_tests();else if(group=="keymap")keymap_tests();
        else if(group=="controls")controls_tests();else if(group=="settings")settings_tests();else if(group=="speed")speed_tests();
        else if(group=="chapter")chapter_tests();else if(group=="deletion")deletion_tests();else throw std::runtime_error("unknown group");
        std::cout<<"PASS "<<group<<": "<<checks<<" assertions\n";return 0;
    } catch(const std::exception& e){std::cerr<<"FAIL "<<argv[1]<<": "<<e.what()<<'\n';return 1;}
}
