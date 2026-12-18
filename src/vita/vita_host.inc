// Vita hardware shell around the ORIGINAL shared PiJava frontend and VM.
#include <psp2/ctrl.h>
#include <psp2/touch.h>
#include <psp2/appmgr.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/power.h>
#include <vita2d.h>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <deque>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include "../host_menu_settings.h"
#include "../host_speed.h"
VMS_PLAT_ACCESSOR(g_menu_settings, host_menu::Settings)
#include "../host_paths.h"
#include "../n1_paths.h"
#include "../host_font.h"
#include "../host_skin.h"
#include "../host_keymap_ui.h"
#include "../menu_catalog.h"
#include "../game_favorites.h"
#include "../launcher_library.h"
#include "../speed_keys.h"
#include "../chapter_save_ui.h"
#include "../self_exit_hint.h"
#include "original_controls.h"
#include "original_ui.h"
#include "perf_identity.h"
#include "scanlinesdx.h"
#include "present_pipeline.h"
#include "filter_benchmark.h"
#include "game_scan.h"
#include "ui_fps.h"
#include "ui_menu_partial.h"
#include "../game_data_editor.h"
#include "../host_midlet_choices.h"
#include "data_editor_ui.h"

extern "C" {
__attribute__((used)) unsigned int _newlib_heap_size_user=192u*1024u*1024u;
__attribute__((used)) unsigned int sceUserMainThreadStackSize=2u*1024u*1024u;
}
static std::string instant_state_path(const std::string& jar) {
    const auto slash=jar.find_last_of('/');
    return j2me_paths::join("state/")+jar.substr(slash==std::string::npos?0:slash+1)+".sav";
}
#include "../instant_state.inc"

namespace vitahost {
using vita_frontend::Rect;
struct Entry {std::string label,path;};
enum class Scene {Library,Game,Editor,LegacyImport};
struct IconJob { std::string path, identity; };
struct IconDecoded {
    std::string path, identity, error, manifest;
    uint64_t jar_size = uint64_t(-1);
    bool has_manifest = false;
    game_icons::Ptr icon;
};
struct IconAsyncWorker {
    struct SaveResult {
        bool ready = false, ok = false;
        uint64_t seq = 0;
        size_t bytes = 0;
        int64_t us = 0;
    };
    SceUID mutex = -1, wake_sema = -1, idle_sema = -1, thread = -1;
    game_icons::Store::Decoder decode_fn = nullptr;
    game_icons::Inflater inflate_fn = nullptr;
    bool started = false, paused = false, busy = false;
    std::atomic<bool> stop_requested{false};
    std::deque<IconJob> queue;
    std::string in_flight_id;
    std::unordered_set<std::string> known;
    std::deque<IconDecoded> completed;
    std::string pending_save_path;
    std::vector<uint8_t> pending_save_buf;
    uint64_t pending_save_seq = 0;
    bool has_pending_save = false;
    SaveResult save_done{};

    bool lock() const { return mutex >= 0 && sceKernelLockMutex(mutex, 1, nullptr) >= 0; }
    void unlock() const { if (mutex >= 0) (void)sceKernelUnlockMutex(mutex, 1); }
    void wake() const { if (wake_sema >= 0) (void)sceKernelSignalSema(wake_sema, 1); }
    void destroy_handles() {
        if (thread >= 0) { (void)sceKernelDeleteThread(thread); thread = -1; }
        if (wake_sema >= 0) { (void)sceKernelDeleteSema(wake_sema); wake_sema = -1; }
        if (idle_sema >= 0) { (void)sceKernelDeleteSema(idle_sema); idle_sema = -1; }
        if (mutex >= 0) { (void)sceKernelDeleteMutex(mutex); mutex = -1; }
    }
    static int worker_entry(SceSize arg_size, void* arg) {
        if (arg_size != sizeof(IconAsyncWorker*) || !arg) return -1;
        IconAsyncWorker* self = nullptr;
        std::memcpy(&self, arg, sizeof(self));
        if (!self) return -1;
        game_icons::Store local_builder;
        local_builder.decode = self->decode_fn;
        local_builder.inflate_raw = self->inflate_fn;
        while (!self->stop_requested.load(std::memory_order_acquire)) {
            IconJob job;
            bool has_job = false;
            std::string save_path;
            std::vector<uint8_t> save_buf;
            uint64_t save_seq = 0;
            bool do_save = false;
            if (!self->lock()) break;
            if (!self->paused && !self->stop_requested.load(std::memory_order_relaxed)) {
                if (self->has_pending_save) {
                    save_path = std::move(self->pending_save_path);
                    save_buf = std::move(self->pending_save_buf);
                    save_seq = self->pending_save_seq;
                    self->has_pending_save = false;
                    self->busy = true;
                    do_save = true;
                } else if (!self->queue.empty()) {
                    job = std::move(self->queue.front());
                    self->queue.pop_front();
                    self->in_flight_id = job.identity;
                    self->busy = true;
                    has_job = true;
                }
            }
            self->unlock();
            if (do_save) {
                const int64_t t0 = paint_clock_us();
                const bool ok = game_icons::Store::write_cache_bytes(save_path, save_buf);
                const int64_t elapsed_us = vita_pipeline::elapsed(t0, paint_clock_us());
                if (!self->lock()) break;
                self->busy = false;
                self->save_done = SaveResult{true, ok, save_seq, save_buf.size(), elapsed_us};
                const bool notify_idle = self->paused || (self->queue.empty() && !self->has_pending_save);
                self->unlock();
                if (notify_idle && self->idle_sema >= 0) (void)sceKernelSignalSema(self->idle_sema, 1);
                continue;
            }
            if (!has_job) {
                if (self->stop_requested.load(std::memory_order_acquire)) break;
                SceUInt timeout = 50000;
                (void)sceKernelWaitSema(self->wake_sema, 1, &timeout);
                continue;
            }
            IconDecoded out;
            out.path = std::move(job.path);
            out.identity = std::move(job.identity);
            out.icon = local_builder.build(out.path, out.identity, &out.manifest, &out.jar_size);
            out.error = local_builder.last_error;
            out.has_manifest = !out.manifest.empty() || out.error != "manifest";
            if (!self->lock()) break;
            self->busy = false;
            self->in_flight_id.clear();
            if (!out.identity.empty()) self->known.insert(out.identity);
            self->completed.push_back(std::move(out));
            const bool notify_idle = self->paused || (self->queue.empty() && !self->has_pending_save);
            self->unlock();
            if (notify_idle && self->idle_sema >= 0) (void)sceKernelSignalSema(self->idle_sema, 1);
        }
        if (self->lock()) {
            self->busy = false;
            self->in_flight_id.clear();
            self->unlock();
        }
        if (self->idle_sema >= 0) (void)sceKernelSignalSema(self->idle_sema, 1);
        return 0;
    }

    bool start(game_icons::Store::Decoder dec, game_icons::Inflater inf) {
        if (started) return true;
        decode_fn = dec;
        inflate_fn = inf;
        stop_requested.store(false, std::memory_order_relaxed);
        paused = false;
        busy = false;
        in_flight_id.clear();
        has_pending_save = false;
        save_done = {};
        mutex = sceKernelCreateMutex("PiJavaIconMu", 0, 0, nullptr);
        wake_sema = mutex >= 0 ? sceKernelCreateSema("PiJavaIconWake", 0, 0, 64, nullptr) : -1;
        idle_sema = wake_sema >= 0 ? sceKernelCreateSema("PiJavaIconIdle", 0, 0, 64, nullptr) : -1;
        thread = idle_sema >= 0 ? sceKernelCreateThread("PiJavaIconWorker", worker_entry,
            0x10000108, 256 * 1024, 0, SCE_KERNEL_THREAD_CPU_AFFINITY_MASK_DEFAULT, nullptr) : -1;
        if (thread < 0) {
            destroy_handles();
            return false;
        }
        IconAsyncWorker* self = this;
        if (sceKernelStartThread(thread, sizeof(self), &self) < 0) {
            destroy_handles();
            return false;
        }
        started = true;
        return true;
    }
    void pause_and_wait() {
        if (!started) return;
        for (;;) {
            if (!lock()) return;
            paused = true;
            has_pending_save = false;
            pending_save_buf.clear();
            const bool done = !busy;
            unlock();
            if (done) return;
            SceUInt timeout = 10000;
            (void)sceKernelWaitSema(idle_sema, 1, &timeout);
        }
    }
    void resume() {
        if (!started) return;
        bool need_wake = false;
        if (lock()) {
            if (paused) {
                paused = false;
                need_wake = !queue.empty() || has_pending_save;
            }
            unlock();
        }
        if (need_wake) wake();
    }
    void shutdown() {
        if (!started) return;
        stop_requested.store(true, std::memory_order_release);
        if (lock()) {
            paused = false;
            queue.clear();
            has_pending_save = false;
            pending_save_buf.clear();
            unlock();
        }
        wake();
        if (thread >= 0 && sceKernelWaitThreadEnd(thread, nullptr, nullptr) < 0) return;
        started = false;
        destroy_handles();
        busy = false;
        in_flight_id.clear();
        queue.clear();
        completed.clear();
        known.clear();
    }
    bool is_idle() {
        if (!started || !lock()) return true;
        const bool idle = !busy && queue.empty() && completed.empty() && !has_pending_save;
        unlock();
        return idle;
    }
    bool enqueue_save(std::string path, std::vector<uint8_t> buf, uint64_t seq) {
        if (!started || !lock()) return false;
        pending_save_path = std::move(path);
        pending_save_buf = std::move(buf);
        pending_save_seq = seq;
        has_pending_save = true;
        const bool need_wake = !paused;
        unlock();
        if (need_wake) wake();
        return true;
    }
    bool take_save_result(SaveResult& out) {
        out = {};
        if (!lock()) return false;
        if (save_done.ready) {
            out = save_done;
            save_done = {};
        }
        unlock();
        return out.ready;
    }
    void seed_known(const game_icons::Store& store) {
        if (started && lock()) {
            for (const auto& kv : store.icons) known.insert(kv.first);
            for (const auto& kv : store.negative) if (kv.second) known.insert(kv.first);
            unlock();
            return;
        }
        for (const auto& kv : store.icons) known.insert(kv.first);
        for (const auto& kv : store.negative) if (kv.second) known.insert(kv.first);
    }
    void replace_schedule(std::vector<IconJob> prioritized) {
        if (!started || !lock()) return;
        queue.clear();
        for (auto& j : prioritized) {
            if (j.identity.empty() || known.count(j.identity) || j.identity == in_flight_id) continue;
            queue.push_back(std::move(j));
        }
        const bool need_wake = !paused && (!queue.empty() || has_pending_save);
        unlock();
        if (need_wake) wake();
    }
    void drain(std::vector<IconDecoded>& out) {
        if (!started || !lock()) return;
        while (!completed.empty()) {
            known.insert(completed.front().identity);
            out.push_back(std::move(completed.front()));
            completed.pop_front();
        }
        unlock();
    }
};

struct State {
    Scene scene=Scene::Library;
    std::vector<Entry> all_items,items;
    std::vector<std::string> labels,paths;
    std::vector<uint8_t> saved,favorite_marks;
    menu_catalog::State catalog;
    game_favorites::Store favorites;
    bool favorites_loaded=false;
    launcher_library::View library_view;
    host_menu::InitialIndexState initial_index;
    int favorite_count=0,total_count=0;
    int selected=0;
    host_menu::Focus focus=host_menu::Focus::Games,option=host_menu::Focus::Bezel;
    menu_actions::Repeat repeat;
    menu_actions::Deletion deletion;
    chapter_ui::State chapter;
    host_keymap::Store keymaps;
    host_keymap::Config mapping;
    host_keymap::Editor editor;
    std::string mapping_id,mapping_name;
    host_controller::Legends legends;
    host_skin::Cache skin;
    host_font::Font font;
    std::array<std::vector<uint8_t>,2> font_data;
    std::vector<uint32_t> chrome,filtered,bezel_cache;
    std::vector<uint8_t> cropped_fb;
    int target_screen_w=0,target_screen_h=0,active_view_w=240,active_view_h=320;
    bool bezel_cache_valid=false,bezel_cache_auto=true,bezel_cache_std_keys=false;
    int bezel_cache_bezel=-1;
    host_keymap::Bindings bezel_cache_bindings=host_keymap::empty_bindings();
    vita_scanlinesdx::Plan scanlinesdx;
    vita_pipeline::Window pipeline;
    bool scanlinesdx_enabled=true,library_scan_enabled=true;
    bool ui_fps_enabled=true,fps_dirty=false,ui_fps_diagnostics=false;
    bool ui_menu_partial_enabled=true;
    vita_ui_fps::Observer ui_fps_observer;
    vita_ui_fps::Cache fps_cache; // static State: never a 320 KiB stack local
    vita_ui_menu::Cache lib_cache;
    std::map<std::string,int> speeds;
    speed_keys::State speed_keys;
    bool running=true,in_game=false,ui_dirty=true,gate=false,system_overlay=false;
    bool standard_keys_cached=false;
    bool rear_touch_opt_in=false,rear_touch_enabled=false;
    uint64_t rear_grip_ids[2]{};
    bool status_error=false,status_neutral=false,scrolling=false;
    uint32_t last_buttons=0,last_ui_dirs=0,last_rstick_dirs=0;
    vita_frontend::Keys keys;
    std::string status;
    int touch_id=-1,pointer_target=0,px=0,py=0,menu_touch=-1;
    int tap_x=0,tap_y=0,drag_y=0;bool touch_scrolled=false;
    int64_t fps_started=0,scroll_started=0,last_scroll=0;
    uint64_t fps_frames=0,perf_session_id=0,perf_launch_id=0;
    std::string fps="--";
    SceTouchPanelInfo panel{},rear_panel{};
    SceUID power_cb=-1;
    std::atomic<bool> power_suspending{false},power_resumed{false};
    bool power_was_suspended=false;
    int64_t last_power_tick_ms=0;
    // Launcher list extras: bounded icon cache, play history and the
    // "more settings" sheet. UI-only state, never serialized with a game save.
    game_icons::Store icons;
    IconAsyncWorker icon_worker;
    std::unordered_map<std::string,IconDecoded> staged_icons;
    std::unordered_map<std::string,std::string> path_identities;
    std::unordered_set<std::string> state_files;
    bool state_files_valid=false;
    bool icon_cache_enabled=true;
    int icon_scheduled_page=-1;
    int64_t icon_page_since_ms=0,last_icon_cache_save_ms=0;
    uint64_t icon_dirty_gen=0,icon_saved_gen=0,icon_inflight_gen=0;
    size_t icon_unsaved_count=0,icon_no_icon_count=0;
    menu_stats::Store stats;
    std::vector<int64_t> play_ms,play_last;
    std::vector<std::string> row_paths,row_ids;
    host_menu::MoreSettingsState more;
    host_menu::AboutState about;
    game_data::Session data_session;
    vita_data_ui::State data_ui;
    struct MidletPicker {
        bool open=false,import_legacy=false;
        int selected=0;
        std::string path;
        std::vector<host_midlet::Choice> choices;
        void close(){open=false;choices.clear();path.clear();selected=0;import_legacy=false;}
    } midlet_picker;
    std::string play_key;
    int64_t play_started_ms=0;
};
// Recovery-relevant objects have static storage, never indeterminate setjmp locals.
static State s;

static std::string path_basename(const std::string& path) {
    const size_t slash=path.find_last_of("/\\");
    return slash==std::string::npos?path:path.substr(slash+1);
}
// Cache identity: a replaced JAR (size/mtime change) re-extracts its icon.
static std::string icon_identity(const std::string& path) {
    struct stat info{};
    if(stat(path.c_str(),&info)!=0)return path+"|0|0";
    return path+"|"+std::to_string(int64_t(info.st_size))+"|"+std::to_string(int64_t(info.st_mtime));
}
// The icon cache is keyed by (path,size,mtime). Resolving that for all 479 rows
// at scan time meant 479 cold `stat()` calls on ux0 (~23 ms each measured on
// hardware, 11.4 s of the first launch). Resolve lazily: only rows that are
// actually drawn (and therefore may want an icon) pay for their own stat.
static const std::string& row_identity(size_t index) {
    static const std::string empty;
    if(index>=s.row_ids.size())return empty;
    std::string& id=s.row_ids[index];
    if(id.empty()&&index<s.row_paths.size()) {
        const auto it=s.path_identities.find(s.row_paths[index]);
        if(it!=s.path_identities.end())id=it->second;
        else {id=icon_identity(s.row_paths[index]);s.path_identities[s.row_paths[index]]=id;}
    }
    return id;
}
static bool inflate_icon_raw(const uint8_t* src,size_t src_len,uint8_t* dst,size_t dst_len) {
#if J2ME_OPT_FAST_PNG
    if(src_len<=size_t(INT_MAX)&&dst_len<=size_t(INT_MAX)) {
        const int got=stbi_zlib_decode_noheader_buffer(
            reinterpret_cast<char*>(dst),int(dst_len),
            reinterpret_cast<const char*>(src),int(src_len));
        if(got>=0&&size_t(got)==dst_len)return true;
    }
#endif
    return false;
}
// PNG -> straight RGBA through the VM's existing decoder (no second codec).
static bool decode_icon_png(const std::vector<uint8_t>& png,std::vector<uint8_t>& rgba,int& w,int& h) {
    std::vector<uint8_t> rgb,alpha;std::string error;
    if(!decode_png(png,rgb,alpha,w,h,error))return false;
    if(w<=0||h<=0||rgb.size()!=size_t(w)*size_t(h)*3u||alpha.size()!=size_t(w)*size_t(h))return false;
    rgba.resize(size_t(w)*size_t(h)*4u);
    for(size_t i=0;i<size_t(w)*size_t(h);++i) {
        rgba[i*4u]=rgb[i*3u];rgba[i*4u+1]=rgb[i*3u+1];rgba[i*4u+2]=rgb[i*3u+2];rgba[i*4u+3]=alpha[i];
    }
    return true;
}
static void note(const std::string& text,bool error=false,bool neutral=false) {
    s.status=text;s.status_error=error;s.status_neutral=neutral;s.ui_dirty=true;
}
static bool ensure_dir(const std::string& path) {
    if(mkdir(path.c_str(),0777)==0)return true;
    struct stat st{};return errno==EEXIST&&stat(path.c_str(),&st)==0&&S_ISDIR(st.st_mode);
}
static bool prepare_directories() {
    bool ok=ensure_dir(j2me_paths::root);
    for(const char* path:{"games","rms","state","logs"})ok=ensure_dir(j2me_paths::join(path))&&ok;
    return ok;
}
static bool instant_exists(const std::string& path) {
    struct stat st{};const std::string file=instant_state_path(path);
    if(stat(file.c_str(),&st)==0)return S_ISREG(st.st_mode);
    return errno==ENOENT&&stat((file+".previous").c_str(),&st)==0&&S_ISREG(st.st_mode);
}
static void refresh_state_files_cache() {
    if(s.library_scan_enabled)
        s.state_files_valid=vita_game_scan::scan_regular_basenames(j2me_paths::join("state"),s.state_files);
    else s.state_files_valid=false;
}
static bool instant_exists_fast(const std::string& path) {
    if(s.state_files_valid) {
        const std::string base=path_basename(path)+".sav";
        return s.state_files.count(base)!=0||s.state_files.count(base+".previous")!=0;
    }
    return instant_exists(path);
}
static std::string icon_cache_file() { return j2me_paths::join("icons.cache"); }
static void commit_resolved_icon(const std::string& id,const std::string& path,const game_icons::Ptr& icon,const std::string& error) {
    if(id.empty()||s.icons.is_resolved(id))return;
    if(!icon) {
        if(error=="member(:,icon.png:no-entry)")++s.icon_no_icon_count;
        else log_line("ICON fail file="+path_basename(path)+" reason="+error);
    }
    s.icons.insert_resolved(id,icon,true);
    ++s.icon_dirty_gen;
    ++s.icon_unsaved_count;
}
static void poll_async_icon_cache_save() {
    IconAsyncWorker::SaveResult res;
    if(!s.icon_worker.take_save_result(res))return;
    s.icon_inflight_gen=0;
    if(res.ok) {
        s.icon_saved_gen=std::max(s.icon_saved_gen,res.seq);
        if(s.icon_dirty_gen<=s.icon_saved_gen)s.icons.dirty=false;
    }
    log_line("ICONCACHE save mode=async ok="+std::to_string(res.ok?1:0)+" pos="+std::to_string(s.icons.icons.size())+
        " neg="+std::to_string(s.icons.negative.size())+" no_icon="+std::to_string(s.icon_no_icon_count)+
        " bytes="+std::to_string(res.bytes)+" us="+std::to_string(res.us));
}
static void request_async_icon_cache_save() {
    if(!s.icon_cache_enabled||!s.icons.dirty||s.icon_dirty_gen<=s.icon_saved_gen||s.icon_inflight_gen!=0)return;
    std::vector<uint8_t> buf;
    s.icons.serialize_cache(buf);
    const uint64_t seq=s.icon_dirty_gen;
    if(s.icon_worker.enqueue_save(icon_cache_file(),std::move(buf),seq)) {
        s.icon_inflight_gen=seq;
        s.icon_unsaved_count=0;
        s.last_icon_cache_save_ms=monotonic_ms();
    }
}
static void save_icon_cache_if_dirty() {
    if(!s.icon_cache_enabled||!s.icons.dirty)return;
    const int64_t t0=paint_clock_us();
    const bool ok=s.icons.save_cache(icon_cache_file());
    s.last_icon_cache_save_ms=monotonic_ms();
    if(ok){s.icon_saved_gen=s.icon_dirty_gen;s.icon_unsaved_count=0;}
    log_line("ICONCACHE save mode=sync ok="+std::to_string(ok?1:0)+" pos="+std::to_string(s.icons.icons.size())+
        " neg="+std::to_string(s.icons.negative.size())+" no_icon="+std::to_string(s.icon_no_icon_count)+
        " us="+std::to_string(vita_pipeline::elapsed(t0,paint_clock_us())));
}
static void resume_icon_worker() {
    if(s.icon_cache_enabled)s.icon_worker.resume();
}
static void quiesce_icon_worker_for_launch() {
    if(!s.icon_cache_enabled)return;
    s.icon_worker.pause_and_wait();
    poll_async_icon_cache_save();
    if(s.icon_inflight_gen!=0)s.icon_inflight_gen=0;
    std::vector<IconDecoded> tail;
    s.icon_worker.drain(tail);
    for(auto& d:tail)s.staged_icons[d.identity]=std::move(d);
    for(auto& kv:s.staged_icons)commit_resolved_icon(kv.first,kv.second.path,kv.second.icon,kv.second.error);
    s.staged_icons.clear();
}
static void cache_manifest_into_catalog(const std::string& path,const std::string& manifest,uint64_t bytes) {
    if(s.catalog.names.names.count(path))return;
    ++s.catalog.names.reads;
    std::string name,version;
    if(!manifest.empty()) {
        const auto props=game_names::parse_manifest(manifest);
        name=game_names::choose_name(props);
        const auto found=props.find("MIDlet-Version");
        if(found!=props.end()&&game_names::utf8_codepoints(found->second,nullptr))version=found->second;
    }
    if(name.empty()){name=game_names::strip_jar(path);++s.catalog.names.misses;}
    s.catalog.names.names[path]=name;
    s.catalog.names.details[path]=name+" · "+(version.empty()?"版本未知":"版本 "+version)+" · "+
        (bytes==uint64_t(-1)?"大小未知":std::to_string(bytes/1024+(bytes%1024!=0))+" KB");
}
static void schedule_icon_worker_for_page(int page_first) {
    if(!s.icon_cache_enabled||!s.icons.decode)return;
    s.icon_scheduled_page=page_first;
    s.icon_page_since_ms=monotonic_ms();
    std::vector<IconJob> jobs;
    jobs.reserve(s.row_paths.size()+16);
    std::unordered_set<std::string> seen;
    auto push_idx=[&](int idx) {
        if(idx<0||size_t(idx)>=s.row_paths.size())return;
        const std::string& id=row_identity(size_t(idx));
        if(id.empty()||s.icons.is_resolved(id)||s.staged_icons.count(id)||!seen.insert(id).second)return;
        jobs.push_back({s.row_paths[size_t(idx)],id});
    };
    // 1. Visible 9-row page first so all 9 icons finish together in milliseconds.
    for(int i=0;i<9;++i)push_idx(page_first+i);
    // 2. Immediate neighbor pages (+9 / -9) for zero-latency L/R paging.
    for(int i=0;i<9;++i)push_idx(page_first+9+i);
    for(int i=0;i<9;++i)push_idx(page_first-9+i);
    // 3. Remaining rows in current view + full library background pre-warm.
    for(size_t i=0;i<s.row_paths.size();++i)push_idx(int(i));
    for(const auto& entry:s.all_items) {
        const auto it=s.path_identities.find(entry.path);
        if(it==s.path_identities.end())continue;
        const std::string& id=it->second;
        if(id.empty()||s.icons.is_resolved(id)||s.staged_icons.count(id)||!seen.insert(id).second)continue;
        jobs.push_back({entry.path,id});
    }
    s.icon_worker.replace_schedule(std::move(jobs));
}
static void rebuild_library(bool keep_names=false) {
    const std::string keep =
        (s.selected >= 0 && size_t(s.selected) < s.items.size()) ? s.items[size_t(s.selected)].path : std::string();
    s.library_view.rebuild(
        s.all_items,
        [](const std::string& path){return s.favorites.contains(path);},
        s.items,
        s.selected);
    const int order = (VMS_PLAT(g_menu_settings).order >= 0 && VMS_PLAT(g_menu_settings).order < host_menu::order_count)
        ? VMS_PLAT(g_menu_settings).order : 0;
    if (order > 0) {
        launcher_library::sort_items(s.items, order, [](const Entry& entry) {
            const menu_stats::Entry info = s.stats.get(path_basename(entry.path));
            return launcher_library::SortInfo{info.last_utc, info.elapsed_ms};
        });
        if (!keep.empty()) {
            for (size_t i = 0; i < s.items.size(); ++i) {
                if (s.items[i].path == keep) { s.selected = int(i); break; }
            }
        }
    }
    s.total_count=int(s.all_items.size());
    s.favorite_count=0;
    for(const auto& entry:s.all_items)if(s.favorites.contains(entry.path))++s.favorite_count;
    s.catalog.rebuild(s.items,s.labels,s.paths,s.saved,keep_names);
    s.favorite_marks.assign(s.items.size(),0);
    if(!s.library_view.favorites_only) {
        for(size_t i=0;i<s.items.size();++i)
            s.favorite_marks[i]=s.favorites.contains(s.items[i].path)?1:0;
    }
    // Row extras stay index-aligned with s.items for the renderer.
    s.row_paths.clear();s.row_ids.clear();s.play_ms.clear();s.play_last.clear();
    s.row_paths.reserve(s.items.size());s.row_ids.reserve(s.items.size());
    s.play_ms.reserve(s.items.size());s.play_last.reserve(s.items.size());
    for(const auto& entry:s.items) {
        s.row_paths.push_back(entry.path);
        const auto pit=s.path_identities.find(entry.path);
        s.row_ids.push_back(pit!=s.path_identities.end()?pit->second:std::string());
        const menu_stats::Entry info=s.stats.get(path_basename(entry.path));
        s.play_ms.push_back(info.elapsed_ms);s.play_last.push_back(info.last_utc);
    }
    s.icon_scheduled_page=-1;
    schedule_icon_worker_for_page((s.selected/9)*9);
    s.repeat.reset();s.scroll_started=monotonic_ms();s.ui_dirty=true;
}
static void icons_pump() {
    if(!s.icons.decode)return;
    const int first=(s.selected/9)*9;
    if(!s.icon_cache_enabled) {
        const int64_t start=paint_clock_us();
        int done=0;
        for(int i=0;i<9&&first+i<int(s.row_ids.size());++i) {
            const size_t index=size_t(first+i);
            const std::string& identity=row_identity(index);
            if(s.icons.icons.count(identity)||s.icons.negative.count(identity))continue;
            const game_icons::Ptr got=s.icons.get(s.row_paths[index],identity);
            if(!got)log_line("ICON fail file="+path_basename(s.row_paths[index])+" reason="+s.icons.last_error);
            s.ui_dirty=true;
            if(++done>=2)break;
            if(vita_pipeline::elapsed(start,paint_clock_us())>=4000)break;
        }
        return;
    }
    poll_async_icon_cache_save();
    if(first!=s.icon_scheduled_page)schedule_icon_worker_for_page(first);
    std::vector<IconDecoded> drained;
    s.icon_worker.drain(drained);
    for(auto& d:drained) {
        if(d.has_manifest) {
            cache_manifest_into_catalog(d.path,d.manifest,d.jar_size);
            if(s.catalog.name_pending&&s.selected>=0&&size_t(s.selected)<s.paths.size()&&
               s.paths[size_t(s.selected)]==d.path) {
                const auto fit=s.catalog.names.details.find(d.path);
                if(fit!=s.catalog.names.details.end()) {
                    s.catalog.details[size_t(s.selected)]=fit->second;
                    s.catalog.name_pending=false;
                    s.ui_dirty=true;
                }
            }
        }
        s.staged_icons[d.identity]=std::move(d);
    }
    int unresolved_visible=0;
    for(int i=0;i<9&&first+i<int(s.row_ids.size());++i) {
        const std::string& id=row_identity(size_t(first+i));
        if(!id.empty()&&!s.icons.is_resolved(id)&&!s.staged_icons.count(id))++unresolved_visible;
    }
    const int64_t now_m=monotonic_ms();
    if(!s.staged_icons.empty()) {
        // Coalesce visible-page icon updates so all 9 rows appear together at once
        // instead of dripping down row 0 -> row 8 one frame at a time!
        if(unresolved_visible==0||now_m-s.icon_page_since_ms>=140) {
            bool visible_touched=false;
            for(int i=0;i<9&&first+i<int(s.row_ids.size());++i) {
                const std::string& id=row_identity(size_t(first+i));
                if(s.staged_icons.count(id)){visible_touched=true;break;}
            }
            for(auto& kv:s.staged_icons) {
                commit_resolved_icon(kv.first,kv.second.path,kv.second.icon,kv.second.error);
            }
            s.staged_icons.clear();
            s.icon_page_since_ms=now_m;
            if(visible_touched)s.ui_dirty=true;
        }
    }
    if(unresolved_visible==0&&s.icons.dirty&&s.icon_inflight_gen==0&&
       (s.icon_unsaved_count>=48||(s.icon_worker.is_idle()&&now_m-s.last_icon_cache_save_ms>=2000))) {
        request_async_icon_cache_save();
    }
}
static void scan_games() {
    if(!s.favorites_loaded) {
        const bool fav_ok=s.favorites.load(j2me_paths::join("favorites.cfg"));
        s.favorites_loaded=true;
        log_line("LIBRARY favorites_load ok="+std::to_string(fav_ok?1:0)+" writable="+std::to_string(s.favorites.writable?1:0)+" count="+std::to_string(s.favorites.paths.size()));
    }
    const int64_t start=paint_clock_us();vita_game_scan::Result native;
    if(s.library_scan_enabled)native=vita_game_scan::scan_games(j2me_paths::root);
    refresh_state_files_cache();
    const auto games=native.success?std::move(native.items):n1paths::scan_games(j2me_paths::root);
    s.all_items.clear();s.all_items.reserve(games.size());
    s.path_identities.clear();s.path_identities.reserve(games.size());
    for(const auto& g:games) {
        s.all_items.push_back({g.label,g.path});
        if(g.has_stat) {
            s.path_identities[g.path]=g.path+"|"+std::to_string(g.size)+"|"+std::to_string(g.mtime);
        }
    }
    const int64_t enumerated=paint_clock_us();
    rebuild_library(false);
    const int64_t end=paint_clock_us();
    log_line("VITALIBSCAN schema=1 backend="+std::string(native.success?"sceIoDread":s.library_scan_enabled?"posix_fallback":"posix_reference")+
        " count="+std::to_string(s.all_items.size())+" native_rows="+std::to_string(native.rows)+
        " native_stat_fallbacks="+std::to_string(native.metadata_stat_fallbacks)+
        " enumerate_us="+std::to_string(vita_pipeline::elapsed(start,enumerated))+
        " catalog_us="+std::to_string(vita_pipeline::elapsed(enumerated,end))+
        " total_us="+std::to_string(vita_pipeline::elapsed(start,end))+" scope=scan_wall not_CPU_time=1 posix_stats_not_counted=1");
    log_line("GAMES dir="+j2me_paths::join("games")+" count="+std::to_string(s.all_items.size()));
}
static bool begin_chapter_import() {
    if(s.items.empty()||s.selected<0||size_t(s.selected)>=s.items.size())return false;
    const std::string& target=s.items[size_t(s.selected)].path;
    int full_index=-1;
    for(size_t i=0;i<s.all_items.size();++i) {
        if(s.all_items[i].path==target){full_index=int(i);break;}
    }
    return full_index>=0&&s.chapter.begin(s.all_items,full_index);
}
static void switch_library_tab(bool favorites_only) {
    s.library_view.favorites_only=favorites_only;
    s.focus=host_menu::Focus::Games;
    rebuild_library(true);
    note("");
    log_line("LIBRARY tab="+std::string(favorites_only?"favorites":"all")+" visible="+std::to_string(s.items.size())+
        " fav_count="+std::to_string(s.favorite_count)+" total="+std::to_string(s.total_count));
}
static void clear_initial() {
    const bool had=s.library_view.active();
    const bool was_open=s.initial_index.open;
    s.initial_index.close();
    if(!had&&!was_open)return;
    s.library_view.clear_initial();
    s.focus=host_menu::Focus::Games;
    rebuild_library(true);
    note("");
    log_line("LIBRARY index cleared=1 visible="+std::to_string(s.items.size()));
}
static void toggle_favorite() {
    if(s.items.empty()||s.selected<0||size_t(s.selected)>=s.items.size())return;
    const std::string path=s.items[size_t(s.selected)].path;
    const bool want=!s.favorites.contains(path);
    const bool ok=s.favorites.set(j2me_paths::join("favorites.cfg"),path,want);
    if(ok)rebuild_library(true);
    note(ok?(want?"已收藏游戏":"已取消收藏"):"收藏保存失败，请检查存储空间",!ok,false);
    log_line("LIBRARY favorite set="+std::to_string(want?1:0)+" ok="+std::to_string(ok?1:0)+
        " fav_count="+std::to_string(s.favorite_count)+" visible="+std::to_string(s.items.size()));
}
static void open_initial_index() {
    if(s.scene!=Scene::Library||s.initial_index.open||s.deletion.open||s.chapter.open)return;
    const auto counts=s.library_view.bucket_counts(
        s.all_items,[](const std::string& path){return s.favorites.contains(path);});
    const int tab_total=s.library_view.favorites_only?s.favorite_count:s.total_count;
    s.initial_index.open_with(s.library_view.favorites_only,s.library_view.initial,tab_total,counts);
    s.repeat.reset();s.ui_dirty=true;
    log_line("LIBRARY index open=1 tab="+std::string(s.library_view.favorites_only?"favorites":"all")+
        " total="+std::to_string(tab_total)+" active="+
        (s.library_view.active()?launcher_library::bucket_label(s.library_view.initial):std::string("ALL")));
}
static void apply_initial_cursor() {
    if(!s.initial_index.open)return;
    if(s.initial_index.cursor<0){clear_initial();return;}
    const int tile=s.initial_index.cursor;
    if(tile>=launcher_library::bucket_count)return;
    const std::string sym=launcher_library::bucket_label(tile);
    if(s.initial_index.counts[size_t(tile)]<=0) {
        s.initial_index.feedback="首字母「"+sym+"」下暂无游戏";
        s.ui_dirty=true;
        log_line("LIBRARY index empty="+sym);
        return;
    }
    s.initial_index.close();
    s.library_view.set_initial(tile);
    s.focus=host_menu::Focus::Games;
    rebuild_library(true);
    note("");
    log_line("LIBRARY index applied="+sym+" visible="+std::to_string(s.items.size()));
}
static void apply_settings() {
    VMS_PLAT(g_presenter).filtering(VMS_PLAT(g_menu_settings).filter==display_filter::Filter::Original);
    if(s.in_game) {
        s.skin.select(VMS_PLAT(g_menu_settings).bezel,[](const std::string& message){log_line(message);},
            [](const char* skin_path,host_skin::Pixels& pixels,std::string& skin_err) {
                const std::string asset=skin_path;return host_skin::load_file(j2me_paths::asset(asset.substr(7)).c_str(),pixels,skin_err);
            });
    }
    s.ui_dirty=true;VMS_RS(g_fb_dirty)=true;
}
static void save_settings() {
    if(!host_menu::save_settings(j2me_paths::join("menu.cfg"),VMS_PLAT(g_menu_settings)))note("设置本次已生效，但写入失败，请检查空间",true);
    apply_settings();
}
static Rect game_rect(){return {300,32,360,480};}
static Rect active_game_rect() {
    const int w=s.active_view_w>0?s.active_view_w:VMS_RS(g_screen_w);
    const int h=s.active_view_h>0?s.active_view_h:VMS_RS(g_screen_h);
    const auto vp=logical_screen::fit_viewport_rotated(300,32,360,480,w,h,
        VMS_PLAT(g_menu_settings).scale,VMS_PLAT(g_menu_settings).rotation);
    return {float(vp.x),float(vp.y),float(vp.w),float(vp.h)};
}
static void pointer_event(const char* name,int target,int x,int y) {
    if(target<=0||target!=VMS_RS(g_current)||target!=VMS_RS(g_shown)||VMS_PLAT(g_host_paused)||
       VMS_EXEC(g_midlet_state)!=MidletState::Active||!type_compatible(target,"javax/microedition/lcdui/Canvas"))return;
    if(Method* m=find_method(VMS_HEAP(g_heap)[target].cls,name,"(II)V",true)) {
        run(m,{Value::of_ref(target),Value::of_i(x),Value::of_i(y)});
        if(!VMS_EXEC(g_thread_live))VMS_RS(g_repaint)=true;
    }
}
static void release_input() {
    s.keys.clear([](int code,bool release){dispatch_key(code,release);});
    if(s.pointer_target)pointer_event("pointerReleased",s.pointer_target,s.px,s.py);
    s.touch_id=-1;s.pointer_target=0;s.menu_touch=-1;
}
static void freeze() {release_input();host_freeze236(true);j2me_rms_fast_cache::flush_all();s.gate=true;}
static bool standard_game_keys() {
    return s.standard_keys_cached;
}
static void pause_game(const std::string& reason="START 存档与按键菜单") {
    if(!s.in_game)return;
    diag_probe::phase_begin("menu_open");diag_probe::set_phase(diag_probe::PhasePaused);
    const bool paused=VMS_PLAT(g_host_paused);
    freeze();s.editor.begin(s.keymaps,s.mapping_id,s.mapping_name,standard_game_keys(),paused);
    s.editor.has_data_tab=true;
    s.data_ui.pad.close();
    s.data_session.valid();
    s.scene=Scene::Editor;s.editor.save_note=reason;s.ui_dirty=true;
    log_line(vita_perf::stage_line(s.perf_session_id,s.perf_launch_id,"pause",paint_clock_us()));
    log_line("VITA pause reason="+reason);log_line("L3MENU open page=save_exit Vita_START_reserved=1");
}
static void resume_game() {
    diag_probe::phase_begin("resume_first_frame");diag_probe::set_phase(diag_probe::PhaseVm);
    const bool paused=s.editor.was_paused;
    s.editor.open=false;
    if(!paused&&!s.system_overlay)host_freeze236(false);
    s.scene=Scene::Game;s.gate=true;s.ui_dirty=true;VMS_RS(g_fb_dirty)=true;
    s.fps_started=paint_clock_us();s.fps_frames=0;
    log_line(vita_perf::stage_line(s.perf_session_id,s.perf_launch_id,"resume",paint_clock_us()));
    log_line("KEYMAP close blocked_until_release=1");
}
static void library() {
    j2me_rms_fast_cache::flush_all();
    s.initial_index.close();
    s.more.open=false;
    // Commit the finished session before the list is rebuilt so the new
    // duration/date show up immediately. Never blocks the game path.
    if(!s.play_key.empty()&&s.play_started_ms>0) {
        const int64_t elapsed=std::max<int64_t>(0,monotonic_ms()-s.play_started_ms);
        s.stats.add(s.play_key,elapsed,menu_stats::now_utc());
        const bool saved=s.stats.save(j2me_paths::join("playtime.cfg"));
        log_line("PLAYTIME commit ms="+std::to_string(elapsed)+" saved="+std::to_string(saved?1:0)+
            " entries="+std::to_string(s.stats.entries.size()));
        s.play_key.clear();s.play_started_ms=0;
    }
    diag_probe::phase_begin("library_ready");diag_probe::set_phase(diag_probe::PhaseIdle);
    // stop_thread retains references for other hosts. Never re-show a dead Canvas.
    VMS_RS(g_current)=VMS_RS(g_shown)=0;VMS_EXEC(g_midlet)=0;VMS_RS(g_display)=0;
    // Release prior game's JAR/class/heap allocations before returning to the
    // launcher so launching the next title never overlaps two games on Vita's
    // fixed 192 MiB heap.
    if(!VMS_CL(g_jar_files).empty()||!VMS_CL(g_classes).empty()||VMS_HEAP(g_heap).size()>1) {
        std::unordered_map<std::string,std::vector<uint8_t>>().swap(VMS_CL(g_jar_files));
        VMS_CL(g_props).clear();
        VMS_CL(g_classes).clear();VMS_CL(g_class_index).clear();
        m3g_field_cache::clear();m3g_span239::clear_unit_cache();
        VMS_HEAP(g_heap).assign(1,Obj{});VMS_HEAP(g_free).clear();
        VMS_HEAP(g_frame_buffer_pool).clear();
        std::vector<char>().swap(VMS_HEAP(g_gc_mark_scratch));
        std::vector<int>().swap(VMS_HEAP(g_gc_work_scratch));
        VMS_DIAG(g_exception_traces).clear();
        VMS_RS(g_gfx_color).clear();VMS_RS(g_gfx_target).clear();VMS_RS(g_gfx_tx).clear();VMS_RS(g_gfx_ty).clear();VMS_RS(g_clip).clear();
    }
    s.keys.forget();s.pointer_target=0;s.touch_id=-1;s.in_game=false;s.gate=true;
    s.editor.open=false;s.scene=Scene::Library;apply_settings();scan_games();resume_icon_worker();
}
static bool unpack_nested_jars(std::string& error) {
    for(const auto& kv:VMS_CL(g_jar_files))if(kv.second.size()>=4&&ru32(kv.second.data())==0xCAFEBABE)return true;
    std::string inner;int candidates=0;
    for(const auto& kv:VMS_CL(g_jar_files)) {
        std::string lower=kv.first;for(char& c:lower)if(c>='A'&&c<='Z')c=char(c-'A'+'a');
        if((kv.second.size()>=4&&kv.second[0]=='P'&&kv.second[1]=='K')||
           (lower.size()>4&&lower.substr(lower.size()-4)==".jar")){inner=kv.first;++candidates;}
    }
    if(candidates!=1)return true;
    std::unordered_map<std::string,std::vector<uint8_t>> nested;
    if(!unzip(VMS_CL(g_jar_files).at(inner),nested,error))return false;
    uint64_t bytes=0;size_t entries=VMS_CL(g_jar_files).size();
    for(const auto& kv:VMS_CL(g_jar_files))bytes+=kv.second.size();
    for(const auto& kv:nested) {
        const auto old=VMS_CL(g_jar_files).find(kv.first);
        if(old!=VMS_CL(g_jar_files).end()&&kv.first.find("MANIFEST.MF")==std::string::npos)continue;
        if(old==VMS_CL(g_jar_files).end())++entries;else bytes-=old->second.size();
        bytes+=kv.second.size();
    }
    if(entries>8192||bytes>64u*1024u*1024u){error="nested JAR exceeds Vita aggregate resource budget";return false;}
    for(auto& kv:nested)if(!VMS_CL(g_jar_files).count(kv.first)||kv.first.find("MANIFEST.MF")!=std::string::npos)
        VMS_CL(g_jar_files)[kv.first]=std::move(kv.second);
    log_line("JAR nested "+inner+" files="+std::to_string(nested.size()));return true;
}
static bool has_custom_rear_binding(const host_keymap::Config& cfg) {
    if(cfg.automatic)return false;
    for(const auto& slots:cfg.bindings)for(int input:slots)
        if(input==host_keymap::ZL||input==host_keymap::ZR||input==host_keymap::Plus||input==host_keymap::R3)return true;
    return false;
}
static void refresh_rear_touch_mode() {
    s.rear_touch_enabled=s.rear_touch_opt_in||has_custom_rear_binding(s.mapping);
}
static void select_game(const std::string& path,const std::string& identity) {
    s.mapping_id=identity;
    s.standard_keys_cached=VMS_CL(g_jar_files).count("BioMain.class")&&VMS_CL(g_jar_files).count("BioCanvas.class")&&VMS_CL(g_jar_files).count("BioCtrl.class");
    const std::map<std::string,std::string> properties(VMS_CL(g_props).begin(),VMS_CL(g_props).end());
    s.mapping_name=game_names::choose_name(properties);
    if(s.mapping_name.empty())s.mapping_name=game_names::strip_jar(path);
    s.mapping=host_keymap::lookup(s.keymaps,identity);refresh_rear_touch_mode();s.legends.invalidate();s.keys.forget();
    s.target_screen_w=0;s.target_screen_h=0;s.active_view_w=0;s.active_view_h=0;
    {
        int sw=240,sh=320;const int sc=logical_screen::sidecar(path,sw,sh);
        if(sc==1){s.target_screen_w=sw;s.target_screen_h=sh;}
        else if(sc==0&&logical_screen::filename_hint(path,sw,sh)){s.target_screen_w=sw;s.target_screen_h=sh;}
    }
    VMS_EXEC(g_speed_cap)=speed_keys::lookup(s.speed_keys,s.speeds,path);speed_keys::save_cache(s.speed_keys);
    VMS_EXEC(g_speed_last_paint_us)=VMS_EXEC(g_speed_next_us)=VMS_EXEC(g_speed_slept_us)=0;
    VMS_EXEC(g_speed_frame_open)=false;
    log_line("KEYMAP game="+s.mapping_name+" id="+identity+" auto="+std::to_string(s.mapping.automatic)+
        " rear_touch="+std::to_string(s.rear_touch_enabled?1:0));
}
static bool launch_jar(const std::string& path,bool load_saved,bool import_legacy=false) {
    // Continue must never run a MIDlet constructor/startApp before validation.
    VMS_CL(g_jar_files).clear();VMS_CL(g_props).clear();
    struct stat info{};
    if(stat(path.c_str(),&info)!=0||!S_ISREG(info.st_mode)){note("无法读取 JAR",true);return false;}
    if(info.st_size<0||uint64_t(info.st_size)>64u*1024u*1024u){note("JAR 超过 64 MiB 上限",true);return false;}
    quiesce_icon_worker_for_launch();
    struct IconLaunchGuard {
        bool active=true;
        ~IconLaunchGuard(){if(active)resume_icon_worker();}
    } icon_guard;
    std::vector<uint8_t> bytes;
    if(!read_whole(path,bytes)){note("无法读取 JAR",true);return false;}
    std::string error;
    if(!unzip(bytes,VMS_CL(g_jar_files),error)){note("JAR 无效："+error,true);return false;}
    const std::string identity=rms_jar_identity(bytes.data(),bytes.size());
    std::vector<uint8_t>().swap(bytes);
    if(!unpack_nested_jars(error)){note("嵌套 JAR 无效："+error,true);return false;}
    load_props();load_sidecar_jad(path);
    if(!chapter_save::recover(j2me_paths::join("rms"),identity,error)){note("存档恢复失败："+error,true);return false;}
    diag_probe::phase_begin(load_saved?"restore_first_frame":"launch_first_frame");
    VMS_CL(g_classpath)={j2me_paths::asset("classes")};select_game(path,identity);
    if(load_saved) {
        if(!restore_instant_state(path,identity)) {
            icon_guard.active=false;
            library();note("没有兼容的即时存档（未冷启动游戏）",true);return false;
        }
        log_line("VITA continue direct_restore=1 cold_start=0");
    } else {
        std::string main=manifest_midlet();if(main.empty())main=find_midlet_class();
        if(main.empty()){note("JAR 中没有 MIDlet",true);return false;}
        for(char& c:main)if(c=='.')c='/';
        select_screen_sidecar(path,identity);
        VMS_RS(g_fb).assign(size_t(VMS_RS(g_screen_w))*VMS_RS(g_screen_h)*3u,0);
        VMS_RS(g_fb_dirty)=true;
        log_line("LAUNCH vita class="+main+" jar="+path);
        launch_class(main,identity,import_legacy);
    }
    icon_guard.active=false;
    VMS_PLAT(g_launched_path)=path;s.in_game=true;s.scene=Scene::Game;s.gate=true;s.ui_dirty=true;
    s.play_key=path_basename(path);s.play_started_ms=monotonic_ms();
    s.stats.begin(s.play_key,menu_stats::now_utc());
    s.fps_started=paint_clock_us();s.fps_frames=VMS_RS(g_present_frames);apply_settings();
    vita_perf::LaunchIdentity perf_identity;
    perf_identity.session_id=s.perf_session_id;perf_identity.launch_id=++s.perf_launch_id;
    perf_identity.game_sha256=identity;perf_identity.logical_width=VMS_RS(g_screen_w);perf_identity.logical_height=VMS_RS(g_screen_h);
    perf_identity.speed_fps=host_speed::normalize(VMS_EXEC(g_speed_cap));
    perf_identity.filter_id=int(display_filter::normalized(VMS_PLAT(g_menu_settings).filter));
    perf_identity.build_fingerprint=J2ME_VITA_BUILD_FINGERPRINT;
    log_line(vita_perf::launch_line(perf_identity,load_saved?"continue":"cold_start",paint_clock_us()));
    return true;
}
static bool launch_jar_entry(const std::string& path,bool import_legacy,const std::string& chosen_class="") {
    VMS_CL(g_jar_files).clear();VMS_CL(g_props).clear();
    struct stat info{};
    if(stat(path.c_str(),&info)!=0||!S_ISREG(info.st_mode)){note("无法读取 JAR",true);return false;}
    if(info.st_size<0||uint64_t(info.st_size)>64u*1024u*1024u){note("JAR 超过 64 MiB 上限",true);return false;}
    quiesce_icon_worker_for_launch();
    struct IconLaunchGuard {
        bool active=true;
        ~IconLaunchGuard(){if(active)resume_icon_worker();}
    } icon_guard;
    std::vector<uint8_t> bytes;
    if(!read_whole(path,bytes)){note("无法读取 JAR",true);return false;}
    std::string error;
    if(!unzip(bytes,VMS_CL(g_jar_files),error)){note("JAR 无效："+error,true);return false;}
    const std::string identity=rms_jar_identity(bytes.data(),bytes.size());
    std::vector<uint8_t>().swap(bytes);
    if(!unpack_nested_jars(error)){note("嵌套 JAR 无效："+error,true);return false;}
    load_props();load_sidecar_jad(path);
    std::string main=chosen_class;
    if(main.empty()) {
        auto picks=host_midlet::choices(VMS_CL(g_props),[](const std::string& cls){
            return VMS_CL(g_jar_files).count(cls+".class")!=0;
        });
        if(picks.size()>1) {
            s.midlet_picker.open=true;
            s.midlet_picker.import_legacy=import_legacy;
            s.midlet_picker.selected=0;
            s.midlet_picker.path=path;
            s.midlet_picker.choices=std::move(picks);
            s.ui_dirty=true;
            log_line("LAUNCH midlet_picker count="+std::to_string(s.midlet_picker.choices.size())+" jar="+path);
            return false;
        }
        if(picks.size()==1)main=picks[0].class_name;
    }
    if(!chapter_save::recover(j2me_paths::join("rms"),identity,error)){note("存档恢复失败："+error,true);return false;}
    diag_probe::phase_begin("launch_first_frame");
    VMS_CL(g_classpath)={j2me_paths::asset("classes")};select_game(path,identity);
    if(main.empty())main=manifest_midlet();
    if(main.empty())main=find_midlet_class();
    if(main.empty()){note("JAR 中没有 MIDlet",true);return false;}
    for(char& c:main)if(c=='.')c='/';
    select_screen_sidecar(path,identity);
    VMS_RS(g_fb).assign(size_t(VMS_RS(g_screen_w))*VMS_RS(g_screen_h)*3u,0);
    VMS_RS(g_fb_dirty)=true;
    log_line("LAUNCH vita class="+main+" jar="+path);
    launch_class(main,identity,import_legacy);
    icon_guard.active=false;
    s.data_session.reset();s.data_ui.reset_ui();
    VMS_PLAT(g_launched_path)=path;s.in_game=true;s.scene=Scene::Game;s.gate=true;s.ui_dirty=true;
    s.play_key=path_basename(path);s.play_started_ms=monotonic_ms();
    s.stats.begin(s.play_key,menu_stats::now_utc());
    s.fps_started=paint_clock_us();s.fps_frames=VMS_RS(g_present_frames);apply_settings();
    vita_perf::LaunchIdentity perf_identity;
    perf_identity.session_id=s.perf_session_id;perf_identity.launch_id=++s.perf_launch_id;
    perf_identity.game_sha256=identity;perf_identity.logical_width=VMS_RS(g_screen_w);perf_identity.logical_height=VMS_RS(g_screen_h);
    perf_identity.speed_fps=host_speed::normalize(VMS_EXEC(g_speed_cap));
    perf_identity.filter_id=int(display_filter::normalized(VMS_PLAT(g_menu_settings).filter));
    perf_identity.build_fingerprint=J2ME_VITA_BUILD_FINGERPRINT;
    log_line(vita_perf::launch_line(perf_identity,"cold_start",paint_clock_us()));
    return true;
}
static void apply_vita_clocks() {
    (void)scePowerSetArmClockFrequency(444);
    (void)scePowerSetBusClockFrequency(222);
    (void)scePowerSetGpuClockFrequency(222);
    (void)scePowerSetGpuXbarClockFrequency(166);
}
static int power_callback(int /*notifyId*/,int /*notifyCount*/,int powerInfo,void* /*common*/) {
    // Do NOT match SCE_POWER_CB_AFTER_SYSTEM_RESUME (0x80): on real PS Vita
    // firmware 0x80 is carried on routine battery-status callbacks (PSP
    // BATTERY_EXIST), not sleep wakeups, and caused spurious gameplay pauses.
    if(powerInfo&(SCE_POWER_CB_SYSTEM_SUSPEND|SCE_POWER_CB_APP_SUSPEND))s.power_suspending.store(true,std::memory_order_release);
    if(powerInfo&(SCE_POWER_CB_SYSTEM_RESUME|SCE_POWER_CB_APP_RESUME))s.power_resumed.store(true,std::memory_order_release);
    return 0;
}
static void stop_game() {diag_probe::phase_begin("exit_to_library");s.data_session.reset();s.data_ui.reset_ui();release_input();lifecycle_destroy();stop_thread();library();}
static void poll_system() {
    (void)sceKernelCheckCallback();
    if(s.power_suspending.exchange(false,std::memory_order_acq_rel)) {
        s.power_was_suspended=true;
        if(s.scene==Scene::Game)pause_game("系统休眠：按 START 继续");
        log_drain();
    }
    if(s.power_resumed.exchange(false,std::memory_order_acq_rel)) {
        apply_vita_clocks();
        const bool was_suspended=s.power_was_suspended;
        s.power_was_suspended=false;
        if(was_suspended&&s.scene==Scene::Game)pause_game("已从休眠恢复：按 START 继续");
    }
    SceAppMgrAppState app{};uint32_t pending=0;
    if(_sceAppMgrGetAppState(&app,sizeof(app),1)>=0) {
        pending=std::min<uint32_t>(app.systemEventNum,8);
        const bool overlay=app.isSystemUiOverlaid!=0;
        if(overlay&&!s.system_overlay&&s.scene==Scene::Game)pause_game("System overlay: press START to resume");
        s.system_overlay=overlay;
    }
    SceAppMgrSystemEvent event{};
    for(uint32_t count=0;count<pending&&sceAppMgrReceiveSystemEvent(&event)>=0;++count)
        if(event.systemEvent==SCE_APPMGR_SYSTEMEVENT_ON_RESUME) {
            apply_vita_clocks();
            if(s.scene==Scene::Game)pause_game("Resumed: press START to continue");
        }
}
static uint32_t mapped_buttons(const SceCtrlData& pad) {
    using namespace host_keymap;using vita_original_controls::bit;
    static const uint32_t buttons[]={SCE_CTRL_CROSS,SCE_CTRL_CIRCLE,SCE_CTRL_SQUARE,SCE_CTRL_LTRIGGER,SCE_CTRL_RTRIGGER,
        SCE_CTRL_SELECT,SCE_CTRL_UP,SCE_CTRL_DOWN,SCE_CTRL_LEFT,SCE_CTRL_RIGHT,SCE_CTRL_TRIANGLE};
    static const int inputs[]={A,B,X,L,R,Minus,DUp,DDown,DLeft,DRight,Y};
    uint32_t result=vita_original_controls::analog(pad.lx,pad.ly,pad.rx,pad.ry);
    for(size_t i=0;i<sizeof(inputs)/sizeof(inputs[0]);++i)if(pad.buttons&buttons[i])result|=bit(inputs[i]);
    return result;
}
static void update_rear_grip(const SceTouchData& rear,bool latch_new) {
    uint64_t live[2]{};
    for(unsigned i=0;i<rear.reportNum;++i) {
        const unsigned id=rear.report[i].id;
        if(id<128u)live[id>>6]|=uint64_t(1)<<(id&63u);
    }
    s.rear_grip_ids[0]&=live[0];
    s.rear_grip_ids[1]&=live[1];
    if(latch_new) {
        s.rear_grip_ids[0]|=live[0];
        s.rear_grip_ids[1]|=live[1];
    }
}
static uint32_t rear_buttons(const SceTouchData& rear) {
    if(!s.rear_touch_enabled)return 0;
    uint32_t inputs=0;
    for(unsigned i=0;i<rear.reportNum;++i) {
        const auto& r=rear.report[i];
        if(r.id<128u&&((s.rear_grip_ids[r.id>>6]>>(r.id&63u))&1u))continue;
        inputs|=vita_original_controls::rear(vita_frontend::panel_axis(r.x,s.rear_panel.minAaX,s.rear_panel.maxAaX,960),
            vita_frontend::panel_axis(r.y,s.rear_panel.minAaY,s.rear_panel.maxAaY,544));
    }
    return inputs;
}
static bool input_released(const SceCtrlData& pad,const SceTouchData& touch,const SceTouchData& rear) {
    return pad.buttons==0&&mapped_buttons(pad)==0&&touch.reportNum==0&&rear_buttons(rear)==0;
}
static void deliver_codes(std::vector<int> codes) {
    int actions=0;
    for(int code:codes){const int action=game_key_action(code);if(action)actions|=1<<action;}
    s.keys.update(std::move(codes),[](int code,bool release){dispatch_key(code,release);});
    // Distinct phone keys may share an action: releasing Up must not clear
    // GameCanvas UP while numeric 2 (or a touch source) remains held.
    VMS_PLAT(g_key_states)=(VMS_PLAT(g_host_paused)||VMS_EXEC(g_midlet_state)!=MidletState::Active)?0:actions;
    if(Value* held=game_canvas_state(VMS_RS(g_current),"keyHeld"))held->i=VMS_PLAT(g_key_states);
}
static void game_input(const SceCtrlData& pad,const SceTouchData& touch,const SceTouchData& rear) {
    uint32_t inputs=mapped_buttons(pad)|rear_buttons(rear);std::vector<int> direct;
    const SceTouchReport* tracked=nullptr;
    for(unsigned i=0;i<touch.reportNum;++i) {
        const auto& r=touch.report[i];
        const int x=vita_frontend::panel_axis(r.x,s.panel.minAaX,s.panel.maxAaX,960);
        const int y=vita_frontend::panel_axis(r.y,s.panel.minAaY,s.panel.maxAaY,544);
        int ox=0,oy=0;
        if(vita_original_controls::to_original(x,y,ox,oy)) {
            const auto target=vita_original_controls::skin_touch(VMS_PLAT(g_menu_settings).bezel,ox,oy);
            if(target.menu){pause_game("触摸原版菜单热点");return;}
            if(target.input>=0)inputs|=vita_original_controls::bit(target.input);
            if(target.code)direct.push_back(target.code);
        }
        if(r.id==s.touch_id)tracked=&r;
        if(s.touch_id<0) {
            int gx=0,gy=0;
            const int vw=s.active_view_w>0?s.active_view_w:VMS_RS(g_screen_w);
            const int vh=s.active_view_h>0?s.active_view_h:VMS_RS(g_screen_h);
            if(vita_original_controls::to_game_rotated(x,y,vw,vh,VMS_PLAT(g_menu_settings).scale,VMS_PLAT(g_menu_settings).rotation,gx,gy)) {
                s.touch_id=r.id;s.pointer_target=VMS_RS(g_current);s.px=gx;s.py=gy;tracked=&r;
                pointer_event("pointerPressed",s.pointer_target,gx,gy);
            }
        }
    }
    if(s.touch_id>=0) {
        if(s.pointer_target!=VMS_RS(g_current))s.pointer_target=0;
        if(!tracked) {
            if(s.pointer_target)pointer_event("pointerReleased",s.pointer_target,s.px,s.py);
            s.touch_id=-1;s.pointer_target=0;
        } else if(s.pointer_target) {
            const int x=vita_frontend::panel_axis(tracked->x,s.panel.minAaX,s.panel.maxAaX,960);
            const int y=vita_frontend::panel_axis(tracked->y,s.panel.minAaY,s.panel.maxAaY,544);
            int gx=0,gy=0;
            const int vw=s.active_view_w>0?s.active_view_w:VMS_RS(g_screen_w);
            const int vh=s.active_view_h>0?s.active_view_h:VMS_RS(g_screen_h);
            if(vita_original_controls::to_game_rotated(x,y,vw,vh,VMS_PLAT(g_menu_settings).scale,VMS_PLAT(g_menu_settings).rotation,gx,gy)&&(gx!=s.px||gy!=s.py)) {
                s.px=gx;s.py=gy;pointer_event("pointerDragged",s.pointer_target,gx,gy);
            }
        }
    }
    const auto wanted=host_keymap::codes(s.mapping,standard_game_keys(),inputs);
    direct.insert(direct.end(),wanted.begin(),wanted.end());
    int physical_actions=0;
    for(int code:direct){const int action=game_key_action(code);if(action)physical_actions|=1<<action;}
    bool suppress_key_events=false;
    if(Value* suppress=game_canvas_state(VMS_RS(g_current),"suppressKeyEvents","Z"))suppress_key_events=suppress->i!=0;
    const bool latch_taps=VMS_EXEC(g_thread_live)&&!VMS_PLAT(g_host_paused)&&
        VMS_EXEC(g_midlet_state)==MidletState::Active&&!suppress_key_events;
    s.keys.poll_latched(std::move(direct),latch_taps,paint_clock_us(),uint64_t(VMS_RS(g_game_frames)),
        [](std::vector<int> codes){deliver_codes(std::move(codes));});
    // GameCanvas.getKeyStates() already latches single-frame taps via keyLatched,
    // so keep keyHeld tied strictly to currently held physical inputs.
    VMS_PLAT(g_key_states)=(VMS_PLAT(g_host_paused)||VMS_EXEC(g_midlet_state)!=MidletState::Active)?0:physical_actions;
    if(Value* held=game_canvas_state(VMS_RS(g_current),"keyHeld"))held->i=VMS_PLAT(g_key_states);
}
static void data_pad_submit() {
    const auto mode=s.data_ui.pad.mode;
    const std::string raw=s.data_ui.pad.text.empty()?std::string("0"):s.data_ui.pad.text;
    s.data_ui.pad.close();
    int64_t val=0;
    if(!game_data::parse_decimal(raw,val)) {
        s.data_ui.note="数值格式无效或超出 64 位整数范围";
        s.data_ui.note_error=true;
        return;
    }
    if(mode==vita_data_ui::PadMode::Search) {
        const bool ok=s.data_session.begin(val,false);
        s.data_ui.selection=0;
        s.data_ui.note=s.data_session.note;
        s.data_ui.note_error=!ok;
        log_line("DATA search val="+std::to_string(val)+" type="+std::string(1,s.data_session.type())+" ok="+std::to_string(ok));
    } else if(mode==vita_data_ui::PadMode::Refine) {
        const bool ok=s.data_session.begin(val,true);
        s.data_ui.selection=0;
        s.data_ui.note=s.data_session.note;
        s.data_ui.note_error=!ok;
        log_line("DATA refine val="+std::to_string(val)+" ok="+std::to_string(ok));
    } else if(mode==vita_data_ui::PadMode::Edit) {
        const bool ok=s.data_session.write(s.data_ui.selection,val);
        s.data_ui.note=s.data_session.note;
        s.data_ui.note_error=!ok;
        log_line("DATA write idx="+std::to_string(s.data_ui.selection)+" val="+std::to_string(val)+" ok="+std::to_string(ok));
    }
}
static vita_data_ui::View build_data_view() {
    vita_data_ui::View v;
    s.data_session.valid();
    v.count=s.data_session.count();
    v.busy=s.data_session.busy();
    v.ready=s.data_session.ready();
    v.type=s.data_session.type();
    v.note=s.data_session.note;
    s.data_ui.clamp(v.count);
    if(v.ready&&v.count) {
        const size_t first=s.data_ui.first();
        const size_t end=std::min(v.count,first+vita_data_ui::visible_rows);
        v.rows.reserve(end-first);
        for(size_t i=first;i<end;++i) {
            int64_t val=0;
            const bool ok=s.data_session.read(i,val);
            v.rows.push_back({s.data_session.label(i),ok?std::to_string(val):std::string("已失效")});
        }
    }
    return v;
}
static void editor_result(host_keymap::Result result) {
    using host_keymap::Result;
    if(result==Result::Close){s.data_ui.pad.close();if(s.data_session.busy())s.data_session.cancel();resume_game();}
    else if(result==Result::ExitGame){log_line("L3MENU exit confirmed=1");stop_game();}
    else if(result==Result::Save) {
        const bool ok=host_keymap::commit(j2me_paths::join("keymap.cfg"),s.keymaps,s.mapping_id,s.editor.draft,s.editor.global);
        if(ok){s.mapping=host_keymap::lookup(s.keymaps,s.mapping_id);refresh_rear_touch_mode();s.legends.invalidate();}
        s.editor.note=ok?"映射保存成功":"保存失败，请重试";s.editor.note_error=!ok;
        log_line("KEYMAP save ok="+std::to_string(ok)+" global="+std::to_string(s.editor.global)+" id="+s.mapping_id);
    } else if(result==Result::SaveInstant||result==Result::DeleteInstant) {
        const bool existed=instant_exists(VMS_PLAT(g_launched_path));
        const bool ok=result==Result::SaveInstant?sheet_save_instant_state(VMS_PLAT(g_launched_path)):
            existed&&delete_instant_state(VMS_PLAT(g_launched_path));
        refresh_state_files_cache();
        s.catalog.invalidate_saved();s.editor.save_note_error=!ok;s.editor.save_note_neutral=false;
        if(result==Result::SaveInstant)s.editor.save_note=ok?"已保存即时存档":"即时存档失败";
        else {s.editor.save_note=!existed?"没有即时存档":ok?"已删除即时存档":"删除即时存档失败";
            s.editor.save_note_error=existed&&!ok;s.editor.save_note_neutral=!existed;}
        log_line(std::string("L3MENU ")+(result==Result::SaveInstant?"save_instant":"delete_instant")+" ok="+std::to_string(ok));
    }
    s.ui_dirty=true;
}
static void editor_action(host_keymap::Action action) {editor_result(host_keymap::act(s.editor,action));}
static void editor_input(uint32_t down,uint32_t held) {
    using host_keymap::Action;
    const auto page=s.editor.page;
    if(page==host_keymap::Page::Data) {
        s.data_session.valid();
        if(s.data_ui.pad.open()) {
            if(down&SCE_CTRL_START){s.data_ui.pad.close();s.ui_dirty=true;return;}
            if(down&SCE_CTRL_SELECT){data_pad_submit();s.ui_dirty=true;return;}
            if(down&SCE_CTRL_CIRCLE){
                if(!s.data_ui.pad.text.empty())s.data_ui.pad.backspace();
                else s.data_ui.pad.close();
                s.ui_dirty=true;return;
            }
            if(down&SCE_CTRL_UP)s.data_ui.pad.move(0,-1);
            else if(down&SCE_CTRL_DOWN)s.data_ui.pad.move(0,1);
            else if(down&SCE_CTRL_LEFT)s.data_ui.pad.move(-1,0);
            else if(down&SCE_CTRL_RIGHT)s.data_ui.pad.move(1,0);
            else if(down&SCE_CTRL_CROSS) {
                const auto act=s.data_ui.pad.press(s.data_ui.pad.cursor);
                if(act==vita_data_ui::NumPad::KeyAction::Confirm)data_pad_submit();
                else if(act==vita_data_ui::NumPad::KeyAction::Cancel)s.data_ui.pad.close();
            }
            if(down)s.ui_dirty=true;
            return;
        }
        if(down&SCE_CTRL_START){editor_action(Action::Close);return;}
        if(down&SCE_CTRL_LTRIGGER){if(s.data_session.busy())s.data_session.cancel();editor_action(Action::PreviousPage);}
        else if(down&SCE_CTRL_RTRIGGER){if(s.data_session.busy())s.data_session.cancel();editor_action(Action::NextPage);}
        else if(down&SCE_CTRL_CIRCLE) {
            if(s.data_session.busy()){s.data_session.cancel();s.data_ui.note=s.data_session.note;s.data_ui.note_error=false;}
            else editor_action(Action::Close);
        } else if(down&SCE_CTRL_SELECT) {
            if(!s.data_session.busy()){s.data_ui.note.clear();s.data_ui.pad.begin(vita_data_ui::PadMode::Search);}
        } else if(down&SCE_CTRL_SQUARE) {
            if(!s.data_session.busy()) {
                s.data_ui.note.clear();
                s.data_ui.pad.begin(s.data_session.ready()&&s.data_session.count()?vita_data_ui::PadMode::Refine:vita_data_ui::PadMode::Search);
            }
        } else if(down&SCE_CTRL_TRIANGLE) {
            if(!s.data_session.busy()) {
                s.data_session.set_type(vita_data_ui::next_type(s.data_session.type()));
                s.data_ui.selection=0;
                s.data_ui.note=std::string("已切换数据类型：")+vita_data_ui::type_name(s.data_session.type());
                s.data_ui.note_error=false;
            }
        } else if(down&SCE_CTRL_CROSS) {
            int64_t cur=0;
            if(s.data_session.read(s.data_ui.selection,cur)) {
                s.data_ui.note.clear();
                s.data_ui.pad.begin(vita_data_ui::PadMode::Edit,std::to_string(cur));
            } else if(!s.data_session.busy()) {
                s.data_ui.note="请先按 SELECT 搜索并选中有效结果";
                s.data_ui.note_error=true;
            }
        } else if(down&SCE_CTRL_UP)s.data_ui.move(-1,s.data_session.count());
        else if(down&SCE_CTRL_DOWN)s.data_ui.move(1,s.data_session.count());
        else if(down&SCE_CTRL_LEFT)s.data_ui.move(-int(vita_data_ui::visible_rows),s.data_session.count());
        else if(down&SCE_CTRL_RIGHT)s.data_ui.move(int(vita_data_ui::visible_rows),s.data_session.count());
        if(page!=s.editor.page)log_line(std::string("L3MENU page=")+(s.editor.page==host_keymap::Page::SaveExit?"save_exit":s.editor.page==host_keymap::Page::Keymap?"keymap":"data"));
        if(down)s.ui_dirty=true;
        return;
    }
    const uint32_t arrows=SCE_CTRL_UP|SCE_CTRL_DOWN|SCE_CTRL_LEFT|SCE_CTRL_RIGHT;
    const uint32_t commands=SCE_CTRL_START|SCE_CTRL_SELECT|SCE_CTRL_LTRIGGER|SCE_CTRL_RTRIGGER|
        SCE_CTRL_CIRCLE|SCE_CTRL_SQUARE|SCE_CTRL_TRIANGLE|SCE_CTRL_CROSS;
    const bool choosing=s.editor.page==host_keymap::Page::Keymap&&s.editor.phase==host_keymap::Phase::Choice;
    const bool forward=held&(SCE_CTRL_DOWN|SCE_CTRL_RIGHT),backward=held&(SCE_CTRL_UP|SCE_CTRL_LEFT);
    const int direction=forward!=backward?(forward?1:-1):0;
    const int repeated=s.editor.choice_repeat.update(choosing,direction,bool(down&arrows),monotonic_ms(),bool(down&commands));
    if(down&SCE_CTRL_START)editor_action(Action::Close);
    else if(down&SCE_CTRL_LTRIGGER)editor_action(Action::PreviousPage);
    else if(down&SCE_CTRL_RTRIGGER)editor_action(Action::NextPage);
    else if(down&SCE_CTRL_SELECT)editor_action(Action::Save);
    else if(down&SCE_CTRL_CIRCLE)editor_action(Action::Back);
    else if(down&SCE_CTRL_SQUARE)editor_action(Action::Reset);
    else if(down&SCE_CTRL_TRIANGLE)editor_action(Action::Global);
    else if(down&SCE_CTRL_CROSS)editor_action(Action::Confirm);
    else if(choosing){if(repeated)editor_action(repeated>0?Action::Down:Action::Up);}
    else if(down&SCE_CTRL_UP)editor_action(Action::Up);
    else if(down&SCE_CTRL_DOWN)editor_action(Action::Down);
    else if(down&SCE_CTRL_LEFT)editor_action(Action::Left);
    else if(down&SCE_CTRL_RIGHT)editor_action(Action::Right);
    if(page!=s.editor.page)log_line(std::string("L3MENU page=")+(s.editor.page==host_keymap::Page::SaveExit?"save_exit":s.editor.page==host_keymap::Page::Keymap?"keymap":"data"));
    if(down||repeated)s.ui_dirty=true;
}
static void delete_action(menu_actions::Action action) {
    const auto path=s.deletion.path;
    const auto result=s.deletion.act(action);
    if(result==menu_actions::Result::DeleteGame) {
        const bool ok=menu_actions::remove_game(path,j2me_paths::root);
        if(ok)scan_games();note(ok?"已删除游戏（保留存档与设置）":"删除失败，请重试",!ok);
    } else if(result==menu_actions::Result::DeleteInstant) {
        const bool existed=instant_exists(path),ok=existed&&delete_instant_state(path);
        refresh_state_files_cache();
        s.catalog.invalidate_saved();note(!existed?"没有即时存档":ok?"已删除即时存档":"删除失败，请重试",existed&&!ok,!existed);
    }
    s.ui_dirty=true;
}
static void chapter_action(chapter_ui::Action action) {
    const auto event=s.chapter.act(action);
    if(event==chapter_ui::Event::Prepare) {
        std::string error;if(!s.chapter.prepare(j2me_paths::join("rms"),error))s.chapter.note=error;
    } else if(event==chapter_ui::Event::Import) {
        s.chapter.busy=true;
        const auto result=s.chapter.execute(j2me_paths::join("rms"));
        if(result.ok)note("已继承游戏内存档。请按 × 正常开始，勿用 □ 继续旧即时存档。");
    }
    s.ui_dirty=true;
}
static void change_option() {
    using host_menu::Focus;
    if(s.focus==Focus::Bezel){VMS_PLAT(g_menu_settings).bezel=host_menu::next_bezel(VMS_PLAT(g_menu_settings).bezel);save_settings();}
    else if(s.focus==Focus::Filter) {
        auto& filter=VMS_PLAT(g_menu_settings).filter;filter=static_cast<display_filter::Filter>((int(filter)+1)%display_filter::count);save_settings();
    } else if(s.focus==Focus::Fps){VMS_PLAT(g_menu_settings).show_fps=!VMS_PLAT(g_menu_settings).show_fps;save_settings();}
    else if(s.focus==Focus::Order){
        VMS_PLAT(g_menu_settings).order=host_menu::next_order(VMS_PLAT(g_menu_settings).order);
        save_settings();rebuild_library(true);
        note(std::string("列表顺序：")+host_menu::order_name(VMS_PLAT(g_menu_settings).order),false,true);
    }
    else if(s.focus==Focus::Speed&&!s.items.empty()) {
        const auto& path=s.items[size_t(s.selected)].path;
        const auto key=speed_keys::key_for(s.speed_keys,path);
        if(key.empty()){note("无法读取游戏，未保存速度设置",true);return;}
        s.speeds[key]=host_speed::next(speed_keys::lookup(s.speed_keys,s.speeds,path));
        const bool ok=speed_keys::rewrite(s.speed_keys,s.speeds);speed_keys::save_cache(s.speed_keys);
        if(!ok)note("速度本次已生效，但写入失败",true);
    }
    s.ui_dirty=true;
}
static std::string screen_preset_label() {
    if(s.items.empty()||s.selected<0||size_t(s.selected)>=s.items.size())return "画布尺寸：无选中游戏";
    const std::string& path=s.items[size_t(s.selected)].path;
    int sw=240,sh=320;const int sc=logical_screen::sidecar(path,sw,sh);
    if(sc==1)return "画布尺寸："+std::to_string(sw)+"x"+std::to_string(sh);
    if(sc==0&&logical_screen::filename_hint(path,sw,sh))
        return "画布尺寸：自动 ("+std::to_string(sw)+"x"+std::to_string(sh)+")";
    return "画布尺寸：默认 (240x320)";
}
static void cycle_screen_preset(int dir) {
    if(s.items.empty()||s.selected<0||size_t(s.selected)>=s.items.size())return;
    static constexpr const char* kPresets[]={
        "", "240x320", "208x208", "176x208", "176x220", "128x160", "128x128", "320x240", "360x360"
    };
    constexpr int kCount=int(sizeof(kPresets)/sizeof(kPresets[0]));
    const std::string& path=s.items[size_t(s.selected)].path;
    const std::string sidecar_path=path+".screen";
    int sw=240,sh=320;const int sc=logical_screen::sidecar(path,sw,sh);
    int cur=0;
    if(sc==1) {
        const std::string cur_spec=std::to_string(sw)+"x"+std::to_string(sh);
        cur=-1;
        for(int i=1;i<kCount;++i)if(cur_spec==kPresets[i]){cur=i;break;}
        if(cur<0)cur=0;
    }
    const int next=((cur+(dir>=0?1:-1))%kCount+kCount)%kCount;
    if(next==0) {
        std::remove(sidecar_path.c_str());
        std::remove((sidecar_path+".previous").c_str());
        log_line("LIBRARY screen_preset jar="+path_basename(path)+" mode=auto");
    } else {
        const std::string spec=kPresets[next];
        if(!host_menu::save_record(sidecar_path,spec+"\n")) {
            note("画布尺寸写入失败，请检查存储空间",true);
            return;
        }
        log_line("LIBRARY screen_preset jar="+path_basename(path)+" size="+spec);
    }
}
static void refresh_more_settings_items() {
    s.more.items={
        "搜索游戏",
        std::string("显示缩放：")+host_menu::scale_name(VMS_PLAT(g_menu_settings).scale),
        std::string("画面旋转：")+host_menu::rotation_name(VMS_PLAT(g_menu_settings).rotation),
        screen_preset_label(),
        "重命名",
        "继承存档",
        "删除游戏",
        "删除即时存档",
        "关于"
    };
}
static void open_more_settings() {
    s.more.open=true;s.more.selected=0;
    refresh_more_settings_items();
    s.ui_dirty=true;log_line("LIBRARY more open=1 items="+std::to_string(s.more.items.size()));
}
static void more_settings_action(int index,int dir=1) {
    s.ui_dirty=true;
    if(index==1) {
        auto& sc=VMS_PLAT(g_menu_settings).scale;
        sc=dir>=0?host_menu::next_scale(sc):host_menu::prev_scale(sc);
        save_settings();
        refresh_more_settings_items();
        log_line("LIBRARY display_scale="+std::to_string(sc)+" name="+host_menu::scale_name(sc));
        return;
    }
    if(index==2) {
        auto& rot=VMS_PLAT(g_menu_settings).rotation;
        rot=dir>=0?host_menu::next_rotation(rot):host_menu::prev_rotation(rot);
        save_settings();
        refresh_more_settings_items();
        log_line("LIBRARY rotation="+std::to_string(rot)+" name="+host_menu::rotation_name(rot));
        return;
    }
    if(index==3) {
        cycle_screen_preset(dir);
        refresh_more_settings_items();
        return;
    }
    s.more.open=false;
    log_line("LIBRARY more action="+std::to_string(index));
    switch(index) {
        case 0: open_initial_index();break;
        case 4: note("重命名暂不支持：请在电脑上修改 JAR 文件名后再拷入",true);break;
        case 5: if(!begin_chapter_import())note("没有其他游戏可供继承存档",false,true);break;
        case 6:
            if(!s.items.empty())s.deletion.begin(s.items[size_t(s.selected)].path,s.items[size_t(s.selected)].label);
            break;
        case 7:
            if(!s.items.empty()){
                s.deletion.begin(s.items[size_t(s.selected)].path,s.items[size_t(s.selected)].label);
                s.deletion.selection=1;  // preselect 删除即时存档
            }
            break;
        case 8:
            s.about.open=true;
            log_line("LIBRARY about open=1");
            break;
        default:break;
    }
}
static void menu_input(uint32_t pressed,int tx,int ty,bool touch_down) {
    using host_menu::Focus;
    if(s.scene==Scene::LegacyImport) {
        if(pressed&(SCE_CTRL_CIRCLE|SCE_CTRL_TRIANGLE)){s.scene=Scene::Library;s.gate=true;}
        else if((pressed&SCE_CTRL_SQUARE)&&!s.items.empty()) {
            s.scene=Scene::Library;launch_jar_entry(s.items[size_t(s.selected)].path,true);return;
        }
        s.ui_dirty=true;return;
    }
    if(s.scene!=Scene::Library)return;
    if(s.midlet_picker.open) {
        const int total=std::max<int>(1,int(s.midlet_picker.choices.size()));
        if(pressed&SCE_CTRL_UP){s.midlet_picker.selected=(s.midlet_picker.selected+total-1)%total;s.ui_dirty=true;}
        else if(pressed&SCE_CTRL_DOWN){s.midlet_picker.selected=(s.midlet_picker.selected+1)%total;s.ui_dirty=true;}
        else if(pressed&SCE_CTRL_CROSS) {
            const std::string path=s.midlet_picker.path;
            const bool legacy=s.midlet_picker.import_legacy;
            const std::string cls=s.midlet_picker.choices[size_t(s.midlet_picker.selected)].class_name;
            s.midlet_picker.close();
            launch_jar_entry(path,legacy,cls);
            s.ui_dirty=true;
        } else if(pressed&(SCE_CTRL_CIRCLE|SCE_CTRL_TRIANGLE)){s.midlet_picker.close();s.ui_dirty=true;}
        return;
    }
    if(s.about.open) {
        if(pressed&(SCE_CTRL_CIRCLE|SCE_CTRL_TRIANGLE|SCE_CTRL_CROSS)){s.about.open=false;s.ui_dirty=true;log_line("LIBRARY about close=1");}
        return;
    }
    if(s.more.open) {
        const int total=std::max<int>(1,int(s.more.items.size()));
        if(pressed&SCE_CTRL_UP){s.more.selected=(s.more.selected+total-1)%total;s.ui_dirty=true;}
        else if(pressed&SCE_CTRL_DOWN){s.more.selected=(s.more.selected+1)%total;s.ui_dirty=true;}
        else if((pressed&SCE_CTRL_LEFT)&&(s.more.selected>=1&&s.more.selected<=3)){more_settings_action(s.more.selected,-1);}
        else if((pressed&SCE_CTRL_RIGHT)&&(s.more.selected>=1&&s.more.selected<=3)){more_settings_action(s.more.selected,1);}
        else if(pressed&SCE_CTRL_CROSS){more_settings_action(s.more.selected,1);}
        else if(pressed&(SCE_CTRL_CIRCLE|SCE_CTRL_TRIANGLE)){s.more.open=false;s.ui_dirty=true;log_line("LIBRARY more close=1");}
        return;
    }
    if(s.initial_index.open) {
        if(pressed&SCE_CTRL_CIRCLE){s.initial_index.close();s.ui_dirty=true;log_line("LIBRARY index close=1");}
        else if(pressed&SCE_CTRL_SQUARE){clear_initial();}
        else if(pressed&SCE_CTRL_CROSS){apply_initial_cursor();}
        else if(pressed&SCE_CTRL_UP){s.initial_index.move(0,-1);s.ui_dirty=true;}
        else if(pressed&SCE_CTRL_DOWN){s.initial_index.move(0,1);s.ui_dirty=true;}
        else if(pressed&SCE_CTRL_LEFT){s.initial_index.move(-1,0);s.ui_dirty=true;}
        else if(pressed&SCE_CTRL_RIGHT){s.initial_index.move(1,0);s.ui_dirty=true;}
        return;
    }
    if(s.chapter.open) {
        using chapter_ui::Action;
        if(pressed&SCE_CTRL_CIRCLE)chapter_action(Action::Back);
        else if(pressed&SCE_CTRL_CROSS)chapter_action(Action::Confirm);
        else if(pressed&SCE_CTRL_UP)chapter_action(Action::Up);
        else if(pressed&SCE_CTRL_DOWN)chapter_action(Action::Down);
        else if(pressed&SCE_CTRL_LTRIGGER)chapter_action(Action::PreviousPage);
        else if(pressed&SCE_CTRL_RTRIGGER)chapter_action(Action::NextPage);
        return;
    }
    if(s.deletion.open) {
        using menu_actions::Action;
        if(pressed&SCE_CTRL_CIRCLE)delete_action(Action::Back);
        else if(pressed&SCE_CTRL_CROSS)delete_action(Action::Confirm);
        else if(pressed&SCE_CTRL_UP)delete_action(Action::Up);
        else if(pressed&SCE_CTRL_DOWN)delete_action(Action::Down);
        return;
    }
    if(pressed)note("");
    if(touch_down) {
        int x=0,y=0;
        if(vita_original_controls::to_original(tx,ty,x,y)) {
            if(x>=48&&x<860&&y>=124&&y<574) {
                const int row=s.selected/9*9+(y-124)/50;
                if(row<int(s.items.size())) {
                    if(s.focus==Focus::Games&&s.selected==row)pressed|=SCE_CTRL_CROSS;
                    else {s.selected=row;s.focus=Focus::Games;}
                }
            }
        }
    }
    // Original horizontal focus transitions consume the turn before confirmation.
    // When already on the games list, Circle clears an active initial filter (or
    // returns from Favorites to All Games) without affecting Options back behavior.
    if((pressed&SCE_CTRL_CIRCLE)&&s.focus==Focus::Games) {
        if(s.library_view.active()){clear_initial();return;}
        if(s.library_view.favorites_only){switch_library_tab(false);return;}
    }
    if(pressed&(SCE_CTRL_LEFT|SCE_CTRL_CIRCLE)){s.focus=Focus::Games;s.ui_dirty=true;return;}
    if(pressed&SCE_CTRL_RIGHT){s.focus=s.option;s.ui_dirty=true;return;}
    if(pressed&SCE_CTRL_SQUARE) {
        if(!s.items.empty())launch_jar(s.items[size_t(s.selected)].path,true);
        s.ui_dirty=true;return;
    }
    if(pressed&SCE_CTRL_TRIANGLE) {
        if(!begin_chapter_import())note("没有其他游戏可供继承存档",false,true);
        s.ui_dirty=true;return;
    }
    if(pressed&SCE_CTRL_START) {
        // START opens 更多设置 now; game and instant-state deletion live there, so
        // the main page no longer exposes a bare delete shortcut.
        open_more_settings();
        s.ui_dirty=true;return;
    }
    if((pressed&SCE_CTRL_SELECT)&&!s.items.empty()){s.scene=Scene::LegacyImport;s.ui_dirty=true;return;}
    if(s.focus!=Focus::Games) {
        if(pressed&SCE_CTRL_UP)s.option=s.focus=static_cast<Focus>(std::max(int(Focus::Bezel),int(s.focus)-1));
        else if(pressed&SCE_CTRL_DOWN)s.option=s.focus=static_cast<Focus>(std::min(int(Focus::Order),int(s.focus)+1));
        else if(pressed&SCE_CTRL_CROSS)change_option();
    } else {
        if(pressed&SCE_CTRL_UP)s.selected=menu_actions::move(s.selected,-1,int(s.items.size()));
        else if(pressed&SCE_CTRL_DOWN)s.selected=menu_actions::move(s.selected,1,int(s.items.size()));
        else if(pressed&SCE_CTRL_LTRIGGER)s.selected=menu_actions::page(s.selected,-1,int(s.items.size()),9);
        else if(pressed&SCE_CTRL_RTRIGGER)s.selected=menu_actions::page(s.selected,1,int(s.items.size()),9);
        else if((pressed&SCE_CTRL_CROSS)&&!s.items.empty()) {
            launch_jar_entry(s.items[size_t(s.selected)].path,false);s.ui_dirty=true;return;
        }
    }
    if(pressed||touch_down){s.ui_dirty=true;s.scroll_started=monotonic_ms();}
}
// Touch activates the existing original widgets. No second touch-only menu.
static bool menu_touch_action(int sx,int sy,uint32_t& pressed) {
    int x=0,y=0;if(!vita_original_controls::to_original(sx,sy,x,y))return false;
    if(s.scene==Scene::Library&&s.midlet_picker.open) {
        const int items=std::min<int>(8,std::max<int>(1,int(s.midlet_picker.choices.size())));
        const int step=host_menu::more_row_step(items);
        const int box_off=items>6?6:8,box_h=items>6?44:50;
        const int card_h=96+items*step+56,card_y=(720-card_h)/2;
        const int first=s.midlet_picker.selected/8*8;
        for(int i=0;i<items&&first+i<int(s.midlet_picker.choices.size());++i) {
            const int row_y=card_y+86+i*step;
            if(x>=320&&x<960&&y>=row_y-box_off&&y<row_y-box_off+box_h) {
                const std::string path=s.midlet_picker.path;
                const bool legacy=s.midlet_picker.import_legacy;
                const std::string cls=s.midlet_picker.choices[size_t(first+i)].class_name;
                s.midlet_picker.close();
                launch_jar_entry(path,legacy,cls);
                s.ui_dirty=true;return true;
            }
        }
        s.midlet_picker.close();s.ui_dirty=true;
        return true;
    }
    if(s.scene==Scene::Library&&s.about.open) {
        s.about.open=false;s.ui_dirty=true;log_line("LIBRARY about close=1");
        return true;
    }
    if(s.scene==Scene::Library&&s.more.open) {
        const int items=std::max<int>(1,int(s.more.items.size()));
        const int step=host_menu::more_row_step(items);
        const int box_off=items>6?6:8,box_h=items>6?44:50;
        const int card_h=96+items*step+56,card_y=(720-card_h)/2;
        for(int i=0;i<int(s.more.items.size());++i) {
            const int row_y=card_y+86+i*step;
            if(x>=320&&x<960&&y>=row_y-box_off&&y<row_y-box_off+box_h){s.more.selected=i;more_settings_action(i);return true;}
        }
        s.more.open=false;s.ui_dirty=true;log_line("LIBRARY more close=1");
        return true;
    }
    const auto hit=[&](int xx,int yy,int w,int h){return x>=xx&&y>=yy&&x<xx+w&&y<yy+h;};
    if(s.scene==Scene::Editor) {
        using namespace host_keymap;
        if(s.editor.page==Page::Data&&s.data_ui.pad.open()) {
            const int k=vita_data_ui::NumPad::hit_key(x,y);
            if(k>=0) {
                const auto act=s.data_ui.pad.press(k);
                if(act==vita_data_ui::NumPad::KeyAction::Confirm)data_pad_submit();
                else if(act==vita_data_ui::NumPad::KeyAction::Cancel)s.data_ui.pad.close();
            } else if(x<380||x>=900||y<114||y>=602) {
                s.data_ui.pad.close();
            }
            s.ui_dirty=true;return true;
        }
        if(y<82) {
            if(x<250&&s.editor.page!=Page::SaveExit){if(s.data_session.busy())s.data_session.cancel();s.editor.page=Page::SaveExit;}
            else if(x>=250&&x<490&&s.editor.page!=Page::Keymap){if(s.data_session.busy())s.data_session.cancel();s.editor.page=Page::Keymap;}
            else if(x>=490&&x<720&&s.editor.has_data_tab&&s.editor.page!=Page::Data){s.editor.page=Page::Data;}
            else if(x>=1040&&x<1150){if(s.data_session.busy())s.data_session.cancel();editor_action(Action::NextPage);}
        } else if(s.editor.page==Page::Data) {
            if(y>=627) {
                if(x<175) {
                    int64_t cur=0;
                    if(s.data_session.read(s.data_ui.selection,cur))s.data_ui.pad.begin(vita_data_ui::PadMode::Edit,std::to_string(cur));
                } else if(x<330) {
                    if(s.data_session.busy())s.data_session.cancel();
                    else editor_action(Action::Close);
                } else if(x<520&&!s.data_session.busy()) {
                    s.data_ui.pad.begin(s.data_session.ready()&&s.data_session.count()?vita_data_ui::PadMode::Refine:vita_data_ui::PadMode::Search);
                } else if(x<710&&!s.data_session.busy()) {
                    s.data_session.set_type(vita_data_ui::next_type(s.data_session.type()));
                    s.data_ui.selection=0;
                    s.data_ui.note=std::string("已切换数据类型：")+vita_data_ui::type_name(s.data_session.type());
                    s.data_ui.note_error=false;
                } else if(!s.data_session.busy()) {
                    s.data_ui.pad.begin(vita_data_ui::PadMode::Search);
                }
            } else if(x>=48&&x<1232&&y>=160&&y<160+int(vita_data_ui::visible_rows)*44) {
                const size_t row=size_t((y-160)/44);
                const size_t idx=s.data_ui.first()+row;
                if(idx<s.data_session.count()) {
                    if(s.data_ui.selection==idx) {
                        int64_t cur=0;
                        if(s.data_session.read(idx,cur))s.data_ui.pad.begin(vita_data_ui::PadMode::Edit,std::to_string(cur));
                    } else s.data_ui.selection=idx;
                }
            }
        } else if(s.editor.page==Page::SaveExit) {
            if(y>=627)editor_action(x<155?Action::Confirm:Action::Back);
            else if(s.editor.pending==Pending::None&&x>=260&&x<1020&&y>=191&&y<487) {
                const int row=(y-191)/106;
                if(row<3&&(y-191)%106<84){s.editor.save_selection=row;editor_action(Action::Confirm);}
            }
        } else if(y>=627) {
            // Same compact footer as the shared original renderer, measured
            // from real text ink rather than assuming English token widths.
            const auto right=[&](const std::string& label){const auto m=s.font.measure(label,18);return m.ok?m.x+m.w:host_menu::text_advance(label,18);};
            const char* labels[]={"确认","返回","恢复默认",s.editor.global?"改为游戏映射":"改为全局映射","保存当前映射"};
            const Action actions[]={Action::Confirm,Action::Back,Action::Reset,Action::Global,Action::Save};
            int left=34;
            for(int i=0;i<5;++i){const int end=left+39+right(labels[i])+32;if(x>=left&&x<end){editor_action(actions[i]);break;}left=end;}
        } else if(s.editor.phase==Phase::Choice) {
            const int box=572+std::max(0,std::min(SlotCount-1,s.editor.slot))*178;
            if(hit(box,310,164,288)) {
                const int first=std::max(0,std::min(s.editor.choice-2,InputCount-5));
                s.editor.choice=first+(y-310)/48;editor_action(Action::Confirm);
            } else if(x<544)editor_action(Action::Back);
        } else {
            for(int phone=0;phone<PhoneCount;++phone) {
                const auto p=position(phone);
                if(hit(188+p.first*111,155+p.second*62,102,55)) {
                    s.editor.phone=phone;s.editor.phase=Phase::Phone;editor_action(Action::Confirm);break;
                }
            }
            for(int slot=0;slot<SlotCount;++slot)if(hit(572+slot*178,490,164,66)) {
                s.editor.slot=slot;s.editor.phase=Phase::Slot;editor_action(Action::Confirm);break;
            }
        }
        s.ui_dirty=true;return true;
    }
    if(s.scene==Scene::LegacyImport) {
        if(y>=570)pressed|=x<550?SCE_CTRL_SQUARE:SCE_CTRL_CIRCLE;
        return true;
    }
    if(s.initial_index.open) {
        const auto hit_idx=host_menu::initial_index_hit(x,y);
        if(hit_idx.kind==host_menu::InitialIndexHit::Kind::Outside) {
            s.initial_index.close();s.ui_dirty=true;log_line("LIBRARY index close=1");
        } else if(hit_idx.kind==host_menu::InitialIndexHit::Kind::AllButton) {
            clear_initial();
        } else if(hit_idx.kind==host_menu::InitialIndexHit::Kind::Tile) {
            s.initial_index.cursor=hit_idx.tile;
            apply_initial_cursor();
        }
        return true;
    }
    if(s.chapter.open) {
        if(y>=552&&y<625) {
            if(x<400)pressed|=SCE_CTRL_CROSS;
            else if(x>920)pressed|=SCE_CTRL_CIRCLE;
            else if(x<600)pressed|=SCE_CTRL_LTRIGGER;
            else if(x<800)pressed|=SCE_CTRL_RTRIGGER;
            else pressed|=SCE_CTRL_CROSS;
        } else if(!s.chapter.confirming&&hit(200,208,880,270)) {
            const int index=s.chapter.selected/chapter_ui::State::rows*chapter_ui::State::rows+(y-208)/45;
            if(index<int(s.chapter.sources.size()))s.chapter.selected=index;
        }
        s.ui_dirty=true;return true;
    }
    if(s.deletion.open) {
        if(hit(326,293,628,124)&&!s.deletion.confirming)s.deletion.selection=(y-293)/62;
        else if(hit(322,463,155,55))pressed|=SCE_CTRL_CROSS;
        else if(hit(500,463,155,55))pressed|=SCE_CTRL_CIRCLE;
        s.ui_dirty=true;return true;
    }
    const auto header=host_menu::library_header_hit(x,y,s.library_view.active());
    if(header==host_menu::LibraryHeaderAction::TabFavorites){switch_library_tab(true);return true;}
    if(header==host_menu::LibraryHeaderAction::TabAll){switch_library_tab(false);return true;}
    if(header==host_menu::LibraryHeaderAction::InitialIndex){open_initial_index();return true;}
    if(header==host_menu::LibraryHeaderAction::ClearInitial){clear_initial();return true;}
    if(header==host_menu::LibraryHeaderAction::ToggleFavorite){toggle_favorite();return true;}
    if(header==host_menu::LibraryHeaderAction::MoreSettings){open_more_settings();return true;}
    if(hit(1090,28,150,65))pressed|=SCE_CTRL_START;
    else if(hit(936,638,140,55))pressed|=SCE_CTRL_SQUARE;
    else if(hit(1092,638,140,55))pressed|=SCE_CTRL_CROSS;
    else if(hit(490,638,190,55))pressed|=SCE_CTRL_TRIANGLE;
    else if(hit(320,638,80,55))pressed|=SCE_CTRL_LTRIGGER;
    else if(hit(400,638,80,55))pressed|=SCE_CTRL_RTRIGGER;
    else if(hit(908,128,332,460)) {
        const int row=std::min(4,(y-128)/92);
        const auto option=static_cast<host_menu::Focus>(int(host_menu::Focus::Bezel)+row);
        if(s.focus==option)pressed|=SCE_CTRL_CROSS;else s.focus=s.option=option;
        s.ui_dirty=true;
    } else return false;
    return true;
}
static int advance(const std::string& text,int size) {
    const auto m=s.font.measure(text,size);return m.ok?m.advance:host_menu::text_advance(text,size);
}
static host_menu::Text text_callback(bool centered=false) {
    return [centered](int x,int y,const std::string& text,uint32_t ink,int height,int maxwidth) {
        if(centered)s.font.draw_centered(s.chrome.data(),1280,x,y,text,ink,height,maxwidth);
        else s.font.draw(s.chrome.data(),1280,x,y,text,ink,height,maxwidth);
    };
}
static host_menu::LibraryState make_library_state(const std::function<game_icons::Ptr(size_t)>& icon_fn) {
    host_menu::LibraryState lib;
    lib.favorites_only=s.library_view.favorites_only;
    lib.favorite_count=s.favorite_count;
    lib.total_count=s.total_count;
    lib.initial=s.library_view.initial;
    lib.favorites=&s.favorite_marks;
    lib.selected_favorite=!s.items.empty()&&s.selected>=0&&size_t(s.selected)<s.items.size()&&
        s.favorites.contains(s.items[size_t(s.selected)].path);
    lib.show_numbers=true;lib.show_icons=true;lib.show_playtime=true;
    lib.icons=&s.icons;lib.paths=&s.row_paths;lib.identities=&s.row_ids;
    lib.icon_at=icon_fn;
    lib.play_ms=&s.play_ms;lib.play_last=&s.play_last;lib.more=&s.more;lib.about=&s.about;
    return lib;
}
static vita_ui_menu::Snapshot build_library_snapshot(int64_t scroll_ms) {
    vita_ui_menu::Snapshot snap;
    snap.eligible=s.scene==Scene::Library&&
        !(s.deletion.open||s.chapter.open||s.initial_index.open||s.more.open||s.about.open);
    snap.page_first=s.items.empty()?0:size_t((s.selected/host_menu::visible_rows)*host_menu::visible_rows);
    const size_t total=s.labels.size();
    snap.total_items=total;
    snap.visible_count=total>snap.page_first?std::min<size_t>(size_t(host_menu::visible_rows),total-snap.page_first):0;
    snap.selected=s.selected;
    snap.focus=s.focus;
    snap.bezel=VMS_PLAT(g_menu_settings).bezel;
    snap.filter=int(VMS_PLAT(g_menu_settings).filter);
    snap.show_fps=VMS_PLAT(g_menu_settings).show_fps;
    snap.order=VMS_PLAT(g_menu_settings).order;
    snap.favorites_only=s.library_view.favorites_only;
    snap.favorite_count=s.favorite_count;
    snap.total_count=s.total_count;
    snap.initial=s.library_view.initial;
    snap.selected_favorite=!s.items.empty()&&s.selected>=0&&size_t(s.selected)<s.items.size()&&
        s.favorites.contains(s.items[size_t(s.selected)].path);
    snap.speed=s.items.empty()?std::string("原生"):host_speed::label(speed_keys::lookup(s.speed_keys,s.speeds,s.items[size_t(s.selected)].path));
    snap.status=s.status;
    snap.status_error=s.status_error;
    snap.status_neutral=s.status_neutral;
    if(s.selected>=0&&size_t(s.selected)<s.catalog.details.size())snap.detail=s.catalog.details[size_t(s.selected)];
    snap.scroll_ms=scroll_ms;
    snap.scrolling=s.scrolling;
    for(size_t r=0;r<snap.visible_count;++r) {
        const size_t idx=snap.page_first+r;
        snap.labels[r]=s.labels[idx];
        snap.saved[r]=idx<s.saved.size()?s.saved[idx]:0;
        snap.favorites[r]=idx<s.favorite_marks.size()?s.favorite_marks[idx]:0;
        snap.play_ms[r]=idx<s.play_ms.size()?s.play_ms[idx]:0;
        snap.play_last[r]=idx<s.play_last.size()?s.play_last[idx]:0;
        if(idx<s.row_paths.size())snap.icon_ptrs[r]=s.icons.lookup(row_identity(idx)).get();
    }
    return snap;
}
static void draw_library_partial(const host_menu::LibraryPartial& partial,int64_t scroll_ms,bool update_scrolling) {
    const auto text=text_callback(),center=text_callback(true);
    const auto speed=s.items.empty()?std::string("原生"):host_speed::label(speed_keys::lookup(s.speed_keys,s.speeds,s.items[size_t(s.selected)].path));
    const auto icon_fn=[](size_t index){if(index>=s.row_paths.size())return game_icons::Ptr();
        return s.icons.lookup(row_identity(index));};
    const auto lib=make_library_state(icon_fn);
    vita_original_ui::render_menu(s.chrome.data(),1280,s.labels,s.selected,s.focus,VMS_PLAT(g_menu_settings),s.status,text,center,
        speed,s.saved,advance,s.catalog.details,scroll_ms,update_scrolling?&s.scrolling:nullptr,s.status_error,s.status_neutral,nullptr,&lib,&partial);
}
static void draw_ui(int64_t lib_scroll_ms=-1) {
    s.fps_cache.invalidate();
    s.chrome.resize(size_t(1280)*720);
    const auto text=text_callback(),center=text_callback(true);
    if(s.scene==Scene::Editor) {
        if(s.editor.page==host_keymap::Page::Data) {
            const auto view=build_data_view();
            vita_data_ui::render(s.chrome.data(),1280,s.data_ui,view,text,center,advance,vita_original_ui::keymap_platform());
        } else {
            vita_original_ui::render_editor(s.chrome.data(),1280,s.editor,text,center,advance);
        }
    } else if(s.scene==Scene::Library) {
        const auto speed=s.items.empty()?std::string("原生"):host_speed::label(speed_keys::lookup(s.speed_keys,s.speeds,s.items[size_t(s.selected)].path));
        const auto icon_fn=[](size_t index){if(index>=s.row_paths.size())return game_icons::Ptr();
            return s.icons.lookup(row_identity(index));};
        const auto lib=make_library_state(icon_fn);
        const int64_t scroll_ms=lib_scroll_ms>=0?lib_scroll_ms:(monotonic_ms()-s.scroll_started);
        vita_original_ui::render_menu(s.chrome.data(),1280,s.labels,s.selected,s.focus,VMS_PLAT(g_menu_settings),s.status,text,center,
            speed,s.saved,advance,s.catalog.details,scroll_ms,&s.scrolling,s.status_error,s.status_neutral,nullptr,&lib);
        vita_original_ui::render_delete(s.chrome.data(),1280,s.deletion,text,center);
        vita_original_ui::render_chapter(s.chrome.data(),1280,s.chapter,text,true);
        vita_original_ui::render_initial_index(s.chrome.data(),1280,s.initial_index,text,center);
        if(s.midlet_picker.open) {
            using host_menu::color;using host_menu::rect;
            const int total=int(s.midlet_picker.choices.size());
            const int first=s.midlet_picker.selected/8*8;
            const int visible=std::min(8,std::max(1,total-first));
            const int step=host_menu::more_row_step(visible);
            const int box_h=visible>6?44:50,box_off=visible>6?6:8;
            const int card_h=96+visible*step+56,card_y=(720-card_h)/2;
            for(int yy=0;yy<720;++yy)for(int xx=0;xx<1280;++xx)host_keymap::blend(s.chrome[size_t(yy)*1280+xx],color(0x15202b),112);
            rect(s.chrome.data(),1280,300,card_y+8,680,card_h,color(0xdfe5e4));
            rect(s.chrome.data(),1280,300,card_y,680,card_h,color(0xffffff));
            rect(s.chrome.data(),1280,300,card_y,680,4,color(0xc81e41));
            text(332,card_y+28,"选择游戏入口 (共 "+std::to_string(total)+" 个)",color(0x26313e),28,616);
            rect(s.chrome.data(),1280,332,card_y+72,616,1,color(0xd8e0e6));
            for(int i=0;i<visible&&first+i<total;++i) {
                const int y=card_y+86+i*step;
                const bool sel=(first+i)==s.midlet_picker.selected;
                if(sel)host_keymap::rounded(s.chrome.data(),1280,320,y-box_off,640,box_h,10,color(0xffe7ed));
                const auto& ch=s.midlet_picker.choices[size_t(first+i)];
                text(348,y+2,std::to_string(ch.number)+". "+ch.label,sel?color(0xc81e41):color(0x26313e),24,592);
            }
            text(332,card_y+card_h-40,"↑ ↓ 选择 · × 启动 · ○ 取消",color(0x718094),18,616);
        }
    } else if(s.scene==Scene::LegacyImport) {
        host_menu::rect(s.chrome.data(),1280,0,0,1280,720,host_menu::color(0x1c201f));
        const auto white=host_menu::color(0xe4e9e5),muted=host_menu::color(0xa3afa7);
        text(64,60,"导入旧存档",white,32,1152);
        text(64,140,s.items.empty()?"":s.items[size_t(s.selected)].label,white,24,1152);
        text(64,232,"旧存档没有游戏标识，请确认属于当前游戏。",white,24,1152);
        text(64,304,"仅复制游戏实际请求的存档；保留当前已有存档。",muted,24,1152);
        text(64,360,"旧文件不移动、不删除、不改写。",muted,24,1152);
        vita_button_icons::draw(s.chrome.data(),1280,78,608,28,vita_button_icons::Icon::Square);
        text(102,596,"导入并启动",white,24,300);
        vita_button_icons::draw(s.chrome.data(),1280,294,608,28,vita_button_icons::Icon::Circle);
        text(318,596,"取消",white,24,200);
    } else {
        const int bezel=VMS_PLAT(g_menu_settings).bezel;
        const bool std_keys=standard_game_keys();
        const auto eff_bindings=host_keymap::effective(s.mapping,std_keys);
        if(s.bezel_cache_valid&&s.bezel_cache.size()==size_t(1280)*720&&
           s.bezel_cache_bezel==bezel&&s.bezel_cache_auto==s.mapping.automatic&&
           s.bezel_cache_std_keys==std_keys&&s.bezel_cache_bindings==eff_bindings) {
            std::memcpy(s.chrome.data(),s.bezel_cache.data(),size_t(1280)*720*sizeof(uint32_t));
        } else {
            s.skin.select(bezel,[](const std::string& message){log_line(message);},
                [](const char* path,host_skin::Pixels& pixels,std::string& error) {
                    const std::string asset=path;return host_skin::load_file(j2me_paths::asset(asset.substr(7)).c_str(),pixels,error);
                });
            vita_original_ui::render_bezel(s.chrome.data(),1280,bezel,text,s.skin.data(),s.skin.size());
            s.legends.update(s.mapping,std_keys,bezel,advance);
            if(s.skin.data())s.legends.render(s.chrome.data(),1280,bezel,text,host_controller::Context::Game,center);
            // Transparent game hole permits independent GPU uploads without drawing
            // 921600 host pixels again for each Java frame. FPS stays above the game.
            for(int y=40;y<680;++y)std::fill_n(s.chrome.data()+size_t(y)*1280+400,480,0u);
            s.bezel_cache=s.chrome;
            s.bezel_cache_bezel=bezel;
            s.bezel_cache_auto=s.mapping.automatic;
            s.bezel_cache_std_keys=std_keys;
            s.bezel_cache_bindings=eff_bindings;
            s.bezel_cache_valid=true;
        }
        if(VMS_PLAT(g_menu_settings).show_fps) {
            if(s.ui_fps_enabled)s.fps_cache.capture(s.chrome);
            const auto prefix=s.font.measure("FPS ",host_menu::fps_font),tens=s.font.measure("8",host_menu::fps_font);
            const auto slot=s.font.measure("FPS 88",host_menu::fps_font),num=s.font.measure(s.fps,host_menu::fps_font);
            host_menu::render_fps(s.chrome.data(),1280,bezel,s.fps,text,num.ok?num.x:0,
                prefix.ok?prefix.advance:0,tens.ok?tens.advance:0,slot.ok?slot.w:0,slot.ok?slot.h:0,slot.ok?slot.x:0,slot.ok?slot.y:0);
        }
    }
}
static void present_frame() {
    audio_refill_boundary();
    auto& presenter=VMS_PLAT(g_presenter);const int64_t start=paint_clock_us();bool uploaded=false,upload_attempted=false;
    vita_pipeline::Sample pipe;vita_pipeline::UploadTiming game_timing,ui_timing;
    if(s.in_game&&(VMS_RS(g_fb_dirty)||!presenter.uploaded())) {
        upload_attempted=true;
        const int fb_w=VMS_RS(g_screen_w),fb_h=VMS_RS(g_screen_h);
        const std::vector<uint8_t>* src_fb=&VMS_RS(g_fb);
        int src_w=fb_w,src_h=fb_h;
        // If continuing a legacy 240x320 snapshot on a smaller sub-canvas game
        // (e.g. 208x208), losslessly crop the unpainted black right/bottom margin
        // so display scaling centers/fills the actual 208x208 game without losing
        // any non-black pixel or invalidating the saved J2S5 Canvas geometry.
        if(fb_w>0&&fb_h>0&&VMS_RS(g_fb).size()==size_t(fb_w)*size_t(fb_h)*3u&&
           s.target_screen_w>=16&&s.target_screen_h>=16&&
           s.target_screen_w<=fb_w&&s.target_screen_h<=fb_h&&
           (s.target_screen_w<fb_w||s.target_screen_h<fb_h)) {
            const int cw=s.target_screen_w,ch=s.target_screen_h;
            const uint8_t* raw=VMS_RS(g_fb).data();
            bool margin_blank=true;
            if(cw<fb_w) {
                const size_t row_bytes=size_t(fb_w)*3u,left_bytes=size_t(cw)*3u;
                for(int y=0;y<ch&&margin_blank;++y) {
                    const uint8_t* p=raw+size_t(y)*row_bytes+left_bytes;
                    const uint8_t* end=raw+size_t(y+1)*row_bytes;
                    while(p<end){if(*p++!=0){margin_blank=false;break;}}
                }
            }
            if(margin_blank&&ch<fb_h) {
                const uint8_t* p=raw+size_t(ch)*size_t(fb_w)*3u;
                const uint8_t* end=raw+size_t(fb_h)*size_t(fb_w)*3u;
                while(p<end){if(*p++!=0){margin_blank=false;break;}}
            }
            if(margin_blank) {
                s.cropped_fb.resize(size_t(cw)*size_t(ch)*3u);
                const size_t src_stride=size_t(fb_w)*3u,dst_stride=size_t(cw)*3u;
                for(int y=0;y<ch;++y)
                    std::memcpy(s.cropped_fb.data()+size_t(y)*dst_stride,raw+size_t(y)*src_stride,dst_stride);
                src_fb=&s.cropped_fb;src_w=cw;src_h=ch;
            }
        }
        s.active_view_w=src_w;s.active_view_h=src_h;
        const auto filter=VMS_PLAT(g_menu_settings).filter;
        if(filter==display_filter::Filter::Original||filter==display_filter::Filter::Bilinear) {
            const int64_t begin=paint_clock_us();
            uploaded=presenter.upload(*src_fb,src_w,src_h,&game_timing,paint_clock_us);
            pipe.game_upload_us=vita_pipeline::elapsed(begin,paint_clock_us());
        } else {
            const int64_t begin=paint_clock_us();s.filtered.resize(size_t(480)*640);
            const bool scanlines=filter==display_filter::Filter::ScanlinesDX;
            const bool safe_rgb=src_w>0&&src_h>0&&
                src_fb->size()==size_t(src_w)*size_t(src_h)*3u;
            pipe.fast=scanlines&&s.scanlinesdx_enabled&&safe_rgb&&
                s.scanlinesdx.render(s.filtered.data(),480,src_fb->data(),src_w,src_h);
            pipe.reference=scanlines&&!pipe.fast;pipe.declined=pipe.reference&&s.scanlinesdx_enabled;
            if(!pipe.fast)display_filter::render(s.filtered.data(),480,src_fb->data(),src_w,src_h,filter);
            const int64_t filtered=paint_clock_us();pipe.filter_us=vita_pipeline::elapsed(begin,filtered);
            uploaded=presenter.upload_rgba(s.filtered,480,640,&game_timing,paint_clock_us);
            pipe.game_upload_us=vita_pipeline::elapsed(filtered,paint_clock_us());
        }
    }
    pipe.game_wait_us=game_timing.wait_us;pipe.game_copy_us=game_timing.copy_us;
    audio_refill_boundary();
    if(s.ui_dirty||s.fps_dirty) {
        const int64_t begin=paint_clock_us();vita_ui_fps::Rect damage;
        const bool eligible=!s.ui_dirty&&s.fps_dirty&&s.scene==Scene::Game&&VMS_PLAT(g_menu_settings).show_fps;
        const bool partial=eligible&&s.ui_fps_enabled&&
            s.fps_cache.prepare(s.chrome,s.font,VMS_PLAT(g_menu_settings).bezel,s.fps,presenter.ui_generation(),text_callback(),damage);
        if(s.ui_fps_diagnostics)s.ui_fps_observer.attempt(eligible,eligible&&s.ui_fps_enabled&&!partial);
        bool lib_partial=false;
        int64_t lib_scroll_ms=-1;
        vita_ui_menu::Snapshot lib_snap;
        vita_ui_menu::Plan lib_plan;
        if(!partial) {
            if(s.scene==Scene::Library) {
                lib_scroll_ms=monotonic_ms()-s.scroll_started;
                lib_snap=build_library_snapshot(lib_scroll_ms);
                if(s.ui_menu_partial_enabled&&s.chrome.size()==size_t(1280)*720&&s.lib_cache.prepare(lib_snap,presenter.ui_generation(),lib_plan)) {
                    lib_partial=true;
                    draw_library_partial(lib_plan.partial,lib_scroll_ms,lib_plan.update_scrolling);
                } else {
                    draw_ui(lib_scroll_ms);
                }
            } else {
                s.lib_cache.invalidate();
                draw_ui();
            }
        }
        const int64_t composed=paint_clock_us();pipe.chrome_us=vita_pipeline::elapsed(begin,composed);
        bool ui_ok=false;
        if(partial) {
            ui_ok=presenter.upload_ui_region(s.chrome,damage.x,damage.y,damage.w,damage.h,&ui_timing,paint_clock_us);
        } else if(lib_partial) {
            std::array<j2me_present_vita::Presenter::UiRect,host_menu::visible_rows+1> urects{};
            for(size_t ri=0;ri<lib_plan.rect_count;++ri) {
                urects[ri]={lib_plan.rects[ri].x,lib_plan.rects[ri].y,lib_plan.rects[ri].w,lib_plan.rects[ri].h};
            }
            ui_ok=presenter.upload_ui_regions(s.chrome,urects.data(),lib_plan.rect_count,&ui_timing,paint_clock_us);
        } else {
            ui_ok=presenter.upload_ui(s.chrome,&ui_timing,paint_clock_us);
        }
        pipe.ui_upload_us=vita_pipeline::elapsed(composed,paint_clock_us());
        const bool partial_uploaded=partial&&ui_ok;
        if(!ui_ok&&(partial||lib_partial)) {
            if(partial&&s.ui_fps_diagnostics)vita_ui_fps::Observer::add(s.ui_fps_observer.gpu_declines);
            // A declined GPU patch is not a committed cache update. Rebuild the
            // reference, including underlay, before trying the complete upload.
            const int64_t retry=paint_clock_us();draw_ui(lib_scroll_ms);const int64_t rebuilt=paint_clock_us();
            pipe.chrome_us+=vita_pipeline::elapsed(retry,rebuilt);
            ui_ok=presenter.upload_ui(s.chrome,&ui_timing,paint_clock_us);
            pipe.ui_upload_us+=vita_pipeline::elapsed(rebuilt,paint_clock_us());
        }
        if(!ui_ok) {
            log_line("ERROR Vita original UI texture upload failed");
            s.lib_cache.invalidate();
            s.fps_cache.invalidate();
            s.ui_dirty=false;s.fps_dirty=false;
            if(!presenter.ui_generation())s.running=false;
            return;
        }
        if(s.scene==Scene::Library) {
            lib_snap.scrolling=s.scrolling;
            s.lib_cache.commit(lib_snap,presenter.ui_generation(),lib_partial);
        } else {
            s.lib_cache.invalidate();
        }
        if(s.ui_fps_enabled&&s.scene==Scene::Game&&VMS_PLAT(g_menu_settings).show_fps)
            s.fps_cache.commit(s.font,VMS_PLAT(g_menu_settings).bezel,s.fps,presenter.ui_generation());
        if(s.ui_fps_diagnostics)s.ui_fps_observer.uploaded(partial_uploaded,damage);
        pipe.ui_wait_us=ui_timing.wait_us;pipe.ui_copy_us=ui_timing.copy_us;
    }
    audio_refill_boundary();
    const int64_t prepared=paint_clock_us();
    vita2d_start_drawing();vita2d_clear_screen();
    if(s.scene==Scene::Game)presenter.draw_view(active_game_rect(),VMS_PLAT(g_menu_settings).rotation);
    presenter.draw_ui();vita2d_end_drawing();const int64_t drawn=paint_clock_us();
    vita2d_swap_buffers();presenter.on_swap_buffers();const int64_t end=paint_clock_us();
    VMS_PLAT(g_present_stats).add(end-start,0,prepared-start,drawn-prepared,end-drawn);
    pipe.total_us=vita_pipeline::elapsed(start,end);s.pipeline.add(pipe);
    if(s.in_game) {
        g_vita_delivery.submitted(VMS_RS(g_fb_dirty),
            VitaFrameDelivery::upload_status(upload_attempted,uploaded));
    }
    s.ui_dirty=false;s.fps_dirty=false;
    { std::string vphase; diag_probe::phase_end(vphase); if(!vphase.empty()) log_line(vphase+" scope=action_to_first_presented_frame"); }
    audio_refill_boundary();
}
static void flush_log_periodically(int64_t now,bool force=false) {
    static int64_t last_flush=0;
    if(!force&&now-last_flush<1000000)return;
    const auto uploads=g_vita_delivery.take_uploads();
    if(uploads.attempted||uploads.skipped||uploads.failed)
        log_line("VITAUPLOAD schema=1 attempted="+std::to_string(uploads.attempted)+
            " skipped="+std::to_string(uploads.skipped)+" failed="+std::to_string(uploads.failed)+
            " scope=window attempted_includes_failures=1");
    const auto pipeline=s.pipeline.take();if(pipeline.calls)log_line(pipeline.line());
    if(s.ui_fps_diagnostics)log_line(s.ui_fps_observer.line());
    if(force||g_vita_realtime.reference)log_drain();
    else j2melog::request_flush(); // No wait for SD I/O on the regular game loop.
    last_flush=now;
}
static void acquire_frame(){}
static void host_sleep(int64_t ms){if(ms>0)sceKernelDelayThread(uint32_t(std::min<int64_t>(ms,20))*1000u);}
static void update_fps() {
    const int64_t now=paint_clock_us();if(now-s.fps_started<1000000)return;
    const uint64_t frames=VMS_RS(g_present_frames);
    const std::string next=std::to_string((frames-s.fps_frames)*1000000u/uint64_t(now-s.fps_started));
    const bool changed=next!=s.fps;s.fps=next;
    // Keep the measurement cadence even when the displayed pixels are identical.
    // Other settings/keymap/scene dirty causes remain sticky until presentation.
    s.fps_frames=frames;s.fps_started=now;
    if(changed&&VMS_PLAT(g_menu_settings).show_fps&&s.scene==Scene::Game)s.fps_dirty=true;
}
} // namespace vitahost

int main(int,char**) {
    using namespace vitahost;
    sceClibPrintf("PiJava: Vita original frontend startup\n");VMS_PLAT(g_boot_ms)=now_ms();
    const bool dirs_ok=prepare_directories();j2me_paths::refresh_root_entries();log_open(j2me_paths::join("logs/j2me-vm.log").c_str(),true);
    diag_probe::init(paint_clock_us);
    log_line(std::string("VMDIAG_CONFIG schema=1 enabled=")+std::to_string(diag_probe::enabled()?1:0)+" source=ux0:data/PiJava/vita-diag.enable log=logs/diag.log");
    log_line(std::string("==== BOOT ")+kVer+" vita ====");configure_runtime_diagnostics();
    const int64_t session_tick=paint_clock_us();
    s.perf_session_id=session_tick>0?uint64_t(session_tick):uint64_t(monotonic_ms())+1;
    log_line(vita_perf::session_line(s.perf_session_id,J2ME_VITA_BUILD_FINGERPRINT,session_tick));
    log_line("VITA original_shared_UI=1280x720 presentation=960x540+0+2 interpreter=ARMv7 heap=192MiB stack=2MiB");
    s.ui_fps_enabled=j2me_paths::root_entry_stat("ui-fps-reference.enable")!=0;
    s.ui_fps_diagnostics=j2me_paths::root_entry_stat("ui-fps-diagnostics.enable")==0;
    log_line("VITAUIFPSCONFIG schema=1 enabled="+std::to_string(s.ui_fps_enabled?1:0)+
        " reference="+std::to_string(s.ui_fps_enabled?0:1)+" diagnostics="+std::to_string(s.ui_fps_diagnostics?1:0)+
        " cache_pixel_bytes=327680 exact_pixels=1 scope=process_configuration");
    s.ui_menu_partial_enabled=j2me_paths::root_entry_stat("ui-menu-partial.reference.enable")!=0;
    log_line("VITAMENUPARTIALCONFIG schema=1 enabled="+std::to_string(s.ui_menu_partial_enabled?1:0)+
        " reference="+std::to_string(s.ui_menu_partial_enabled?0:1)+
        " exact_pixels=1 scope=process_configuration marker=ux0:data/PiJava/ui-menu-partial.reference.enable");
    s.scanlinesdx_enabled=j2me_paths::root_entry_stat("scanlinesdx-reference.enable")!=0;
    s.library_scan_enabled=j2me_paths::root_entry_stat("library-scan-reference.enable")!=0;
    log_line("VITALIBCONFIG schema=1 enabled="+std::to_string(s.library_scan_enabled?1:0)+
        " reference="+std::to_string(s.library_scan_enabled?0:1)+" scope=process_configuration");
    log_line("VITAFILTERCONFIG schema=1 enabled="+std::to_string(s.scanlinesdx_enabled?1:0)+
        " reference="+std::to_string(s.scanlinesdx_enabled?0:1)+" filter_id=5 exact_pixels=1 scope=process_configuration");
    apply_vita_clocks();
    s.power_cb=sceKernelCreateCallback("PiJavaPowerCb",0,power_callback,nullptr);
    if(s.power_cb>=0&&scePowerRegisterCallback(s.power_cb)<0){(void)sceKernelDeleteCallback(s.power_cb);s.power_cb=-1;}
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
    for(int port:{SCE_TOUCH_PORT_FRONT,SCE_TOUCH_PORT_BACK})sceTouchSetSamplingState(port,SCE_TOUCH_SAMPLING_STATE_START);
    s.panel.minAaX=s.panel.minAaY=0;s.panel.maxAaX=1919;s.panel.maxAaY=1087;s.rear_panel=s.panel;
    (void)sceTouchGetPanelInfo(SCE_TOUCH_PORT_FRONT,&s.panel);(void)sceTouchGetPanelInfo(SCE_TOUCH_PORT_BACK,&s.rear_panel);
    if(vita2d_init()<0){log_line("FATAL vita2d_init");log_shutdown();return 1;}
    vita2d_set_clear_color(0xff000000);vita2d_set_vblank_wait(1);
    bool fonts_ok=true;
    const char* font_names[]={"font/DejaVuSans.ttf","font/DroidSansFallbackFull.ttf"};
    for(size_t i=0;i<2;++i) {
        const bool ok=read_whole(j2me_paths::asset(font_names[i]),s.font_data[i])&&s.font.add_font(s.font_data[i].data(),s.font_data[i].size());
        fonts_ok=ok&&fonts_ok;
    }
    const bool ring_ref=j2me_paths::root_entry_stat("present-ring.reference.enable")==0;
    const bool presenter_ok=ring_ref?VMS_PLAT(g_presenter).init():VMS_PLAT(g_presenter).init_ring(3);
    if(!presenter_ok||!fonts_ok) {
        log_line("FATAL Vita textures or original UI fonts");VMS_PLAT(g_presenter).shutdown();vita2d_fini();log_shutdown();return 1;
    }
    log_line("VITAPRESENTRING schema=1 slots="+std::to_string(VMS_PLAT(g_presenter).ring_slots())+
        " reference="+std::to_string(ring_ref?1:0)+" marker=ux0:data/PiJava/present-ring.reference.enable");
    const bool audio_thread_ref=j2me_paths::root_entry_stat("vita-audio-thread.reference.enable")==0;
    const int audio=VMS_PLAT(g_audio_sink).init(audio_thread_ref?nullptr:&VMS_PLAT(g_audio));
    log_line("AUDIO init="+std::to_string(audio)+" bounded native output thread async_render="+
        std::to_string(VMS_PLAT(g_audio_sink).asyncRenderActive()?1:0)+
        " reference="+std::to_string(audio_thread_ref?1:0));
    const bool midi_legacy=j2me_paths::root_entry_stat("midi-synth-legacy.enable")==0;
    const bool sf2_disabled=j2me_paths::root_entry_stat("soundfont.reference.enable")==0;
    VMS_PLAT(g_audio).setEnhancedSynth(!midi_legacy);
    if(!midi_legacy&&!sf2_disabled) {
        const std::string candidates[]={
            j2me_paths::join("soundfont.sf2"),
            j2me_paths::join("gm.sf2"),
            j2me_paths::join("soundfonts/gm.sf2"),
            j2me_paths::asset("soundfont/gm.sf2")
        };
        bool sf2_loaded=false;
        for(const std::string& full:candidates) {
            struct stat st{};
            if(stat(full.c_str(),&st)!=0||!S_ISREG(st.st_mode)||st.st_size<64) continue;
            std::string sf2_err;
            if(VMS_PLAT(g_audio).loadSoundFontFile(full,sf2_err)) {
                sf2_loaded=true;
                log_line("AUDIO synth=sf2 path="+full+" presets="+std::to_string(VMS_PLAT(g_audio).soundFontPresets())+
                    " samples="+std::to_string(VMS_PLAT(g_audio).soundFontSamples()));
                break;
            }
            log_line("AUDIO sf2_rejected path="+full+" reason="+sf2_err);
        }
        if(!sf2_loaded) log_line("AUDIO synth=builtin_gm_fm soundfont=none optional_path=ux0:data/PiJava/soundfont.sf2");
    } else if(midi_legacy) {
        log_line("AUDIO synth=legacy_sine marker=ux0:data/PiJava/midi-synth-legacy.enable");
    } else {
        log_line("AUDIO synth=builtin_gm_fm marker=ux0:data/PiJava/soundfont.reference.enable");
    }
    host_menu::load_settings(j2me_paths::join("menu.cfg"),VMS_PLAT(g_menu_settings));
    s.stats.load(j2me_paths::join("playtime.cfg"));
    s.icons.decode=decode_icon_png;
    s.icons.inflate_raw=inflate_icon_raw;
    s.icon_cache_enabled=j2me_paths::root_entry_stat("icon-cache.reference.enable")!=0;
    if(s.icon_cache_enabled) {
        const int64_t ic0=paint_clock_us();
        const bool loaded=s.icons.load_cache(icon_cache_file());
        s.icon_worker.seed_known(s.icons);
        const bool worker_ok=s.icon_worker.start(decode_icon_png,inflate_icon_raw);
        if(!worker_ok)s.icon_cache_enabled=false;
        log_line("ICONCACHE_CONFIG schema=1 enabled="+std::to_string(worker_ok?1:0)+" loaded="+std::to_string(loaded?1:0)+
            " pos="+std::to_string(s.icons.icons.size())+" neg="+std::to_string(s.icons.negative.size())+
            " load_us="+std::to_string(vita_pipeline::elapsed(ic0,paint_clock_us()))+
            " worker="+std::string(worker_ok?"PiJavaIconWorker":"fallback_sync")+" marker=ux0:data/PiJava/icon-cache.reference.enable");
    } else {
        log_line("ICONCACHE_CONFIG schema=1 enabled=0 loaded=0 pos=0 neg=0 load_us=0 worker=reference marker=ux0:data/PiJava/icon-cache.reference.enable");
    }
    s.rear_touch_opt_in=j2me_paths::root_entry_stat("rear-touch.enable")==0;
    host_keymap::load(j2me_paths::join("keymap.cfg"),s.keymaps);
    refresh_rear_touch_mode();
    log_line("REARTOUCH schema=1 opt_in="+std::to_string(s.rear_touch_opt_in?1:0)+
        " default_active="+std::to_string(s.rear_touch_enabled?1:0)+" policy=opt_in_or_custom_binding_with_grip_latch");
    s.speed_keys.dir=j2me_paths::root;speed_keys::load_cache(s.speed_keys);host_speed::load(s.speed_keys.cfg(),s.speeds);
    speed_keys::migrate(s.speed_keys,s.speeds);speed_keys::save_cache(s.speed_keys);apply_settings();
    VMS_RS(g_screen_w)=240;VMS_RS(g_screen_h)=320;VMS_RS(g_fb).assign(240u*320u*3u,0);
    VMS_CL(g_classpath)={j2me_paths::asset("classes")};scan_games();
    if(j2me_paths::root_entry_stat("scanlinesdx-bench.enable")==0) {
        const auto result=vita_scanlinesdx::benchmark(s.scanlinesdx_enabled,paint_clock_us);
        std::ofstream output(j2me_paths::join("logs/scanlinesdx-benchmark.json"),std::ios::binary|std::ios::trunc);
        output<<result;output.close();
        log_line(std::string("VITAFILTERBENCH schema=1 written=")+(output.fail()?"0":"1")+" scope=opt_in_pre_game_CPU_only");
    }
    if(!dirs_ok)note("无法创建数据目录，请检查可用空间",true);
    g_die_catch=true;s.fps_started=paint_clock_us();
    while(s.running) {
        diag_probe::host_beat();
        if(setjmp(g_die_jmp)!=0) {
            stop_thread();library();
            note("游戏错误："+VMS_EXEC(g_error),true);log_line("VITA recovered to library after VM error");continue;
        }
        flush_log_periodically(paint_clock_us());poll_system();
        SceCtrlData pad{};pad.lx=pad.ly=pad.rx=pad.ry=128;
        if(sceCtrlPeekBufferPositive(0,&pad,1)<0){pad={};pad.lx=pad.ly=pad.rx=pad.ry=128;}
        SceTouchData touch{},rear{};
        if(sceTouchPeek(SCE_TOUCH_PORT_FRONT,&touch,1)<0)touch.reportNum=0;
        if(s.scene!=Scene::Game||s.rear_touch_enabled) {
            if(sceTouchPeek(SCE_TOUCH_PORT_BACK,&rear,1)<0)rear.reportNum=0;
            update_rear_grip(rear,s.scene!=Scene::Game);
        }
        uint32_t pressed=pad.buttons&~s.last_buttons;s.last_buttons=pad.buttons;
        if(s.system_overlay){host_sleep(16);continue;}
        if(s.gate) {
            if(input_released(pad,touch,rear)){s.gate=false;s.repeat.reset();s.last_rstick_dirs=0;}
            else if(s.scene!=Scene::Game){host_sleep(16);continue;}
        }
        if(s.scene==Scene::Game) {
            if(!s.gate) {
                if(pressed&SCE_CTRL_START)pause_game();else game_input(pad,touch,rear);
            }
        } else {
            // Analog navigation is a UI convenience only, NEVER merged with
            // the independent D/S/R mappings delivered to a running MIDlet.
            uint32_t held=pad.buttons;
            if(pad.lx<64)held|=SCE_CTRL_LEFT;else if(pad.lx>192)held|=SCE_CTRL_RIGHT;
            if(pad.ly<64)held|=SCE_CTRL_UP;else if(pad.ly>192)held|=SCE_CTRL_DOWN;
            const uint32_t ui_arrows=held&(SCE_CTRL_UP|SCE_CTRL_DOWN|SCE_CTRL_LEFT|SCE_CTRL_RIGHT);
            pressed|=ui_arrows&~s.last_ui_dirs;s.last_ui_dirs=ui_arrows;
            uint32_t rdirs=0;
            if(pad.rx<64)rdirs|=1u;else if(pad.rx>192)rdirs|=2u;
            if(pad.ry<64)rdirs|=4u;else if(pad.ry>192)rdirs|=8u;
            const uint32_t rpressed=rdirs&~s.last_rstick_dirs;s.last_rstick_dirs=rdirs;
            if(s.scene==Scene::Library&&!s.chapter.open&&!s.deletion.open&&!s.initial_index.open) {
                if(rpressed&1u)switch_library_tab(true);
                else if(rpressed&2u)switch_library_tab(false);
                else if(rpressed&4u)open_initial_index();
                else if(rpressed&8u)toggle_favorite();
                const bool up=held&SCE_CTRL_UP,down=held&SCE_CTRL_DOWN;
                const bool back=held&SCE_CTRL_LTRIGGER,next=held&SCE_CTRL_RTRIGGER;
                const int direction=s.focus!=host_menu::Focus::Games?0:
                    up!=down?(down?1:-1):!up&&!down&&back!=next?(next?9:-9):0;
                const int repeated=s.repeat.update(direction,monotonic_ms());
                if(s.focus==host_menu::Focus::Games) {
                    pressed&=~(SCE_CTRL_UP|SCE_CTRL_DOWN|SCE_CTRL_LTRIGGER|SCE_CTRL_RTRIGGER);
                    if(repeated==9)pressed|=SCE_CTRL_RTRIGGER;
                    else if(repeated==-9)pressed|=SCE_CTRL_LTRIGGER;
                    else if(repeated)pressed|=repeated<0?SCE_CTRL_UP:SCE_CTRL_DOWN;
                }
            }
            if((s.scene==Scene::Library||s.scene==Scene::LegacyImport)&&
               (pad.buttons&(SCE_CTRL_START|SCE_CTRL_SELECT))==(SCE_CTRL_START|SCE_CTRL_SELECT)) {
                s.running=false;continue;
            }
            bool tap=false;int tx=s.tap_x,ty=s.tap_y;
            if(touch.reportNum) {
                const int x=vita_frontend::panel_axis(touch.report[0].x,s.panel.minAaX,s.panel.maxAaX,960);
                const int y=vita_frontend::panel_axis(touch.report[0].y,s.panel.minAaY,s.panel.maxAaY,544);
                if(s.menu_touch<0) {
                    s.menu_touch=touch.report[0].id;s.tap_x=x;s.tap_y=s.drag_y=y;s.touch_scrolled=false;
                } else if(std::abs(y-s.drag_y)>=24) {
                    const bool next=y<s.drag_y;s.touch_scrolled=true;s.drag_y=y;
                    if(s.scene==Scene::Editor&&s.editor.phase==host_keymap::Phase::Choice)
                        editor_action(next?host_keymap::Action::Down:host_keymap::Action::Up);
                    else if(s.scene==Scene::Library&&!s.initial_index.open&&!s.chapter.open&&!s.deletion.open)
                        pressed|=next?SCE_CTRL_DOWN:SCE_CTRL_UP;
                }
            } else if(s.menu_touch>=0) {
                tap=!s.touch_scrolled;s.menu_touch=-1;tx=s.tap_x;ty=s.tap_y;
            }
            bool touch_consumed=false;
            if(tap)touch_consumed=menu_touch_action(tx,ty,pressed);
            if(s.scene==Scene::Editor)editor_input(pressed,held);
            else menu_input(pressed,tx,ty,tap&&!touch_consumed);
        }
        if(s.in_game&&VMS_EXEC(g_midlet_state)==MidletState::Destroyed) {
            const std::string message=VMS_EXEC(g_last_console_line);stop_thread();library();
            note(self_exit_hint::status(message,[](const std::string& text){return advance(text,24);},1120),false,true);
        }
        if(s.scene==Scene::Game) {
            const int64_t now_tick=monotonic_ms();
            if(now_tick-s.last_power_tick_ms>=1000) {
                s.last_power_tick_ms=now_tick;
                (void)sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DISABLE_AUTO_SUSPEND);
            }
            const int64_t turn_begin=paint_clock_us();
            sched_game_work(false,acquire_frame,host_sleep);
            // A turn that never yields leaves no report at all (the light report is
            // emitted here), so record the wall time of abnormal turns to tell a
            // blocked guest/native call apart from a blocked present.
            {const int64_t turn_ms=vita_pipeline::elapsed(turn_begin,paint_clock_us())/1000;
             if(turn_ms>=2000)log_line("SLOWTURN kind=vm ms="+std::to_string(turn_ms));}
            maybe_emit_runtime_stats();update_fps();
            if(s.ui_dirty&&!VMS_RS(g_fb_dirty)){present_frame();VMS_PLAT(g_last_present_us)=paint_clock_us();}
            else sched_present_turn(true,false,false,3,present_frame);
        } else {
            if(s.scene==Scene::Editor&&s.editor.page==host_keymap::Page::Data&&s.data_session.busy()) {
                s.data_session.step_budget_us(6000);
                s.ui_dirty=true;
            }
            if(s.scene==Scene::Library&&!s.chapter.open&&!s.deletion.open&&!s.initial_index.open) {
                s.catalog.prepare_page(s.paths,s.saved,s.selected,9,instant_exists_fast);s.catalog.select(s.paths,s.selected,monotonic_ms());
                if(s.catalog.poll_name(s.paths,monotonic_ms(),s.repeat.browsing))s.ui_dirty=true;
                icons_pump();
                if(s.scrolling&&monotonic_ms()-s.last_scroll>=33){s.ui_dirty=true;s.last_scroll=monotonic_ms();}
            }
            if(s.ui_dirty){const int64_t present_begin=paint_clock_us();present_frame();
                const int64_t present_ms=vita_pipeline::elapsed(present_begin,paint_clock_us())/1000;
                if(present_ms>=2000)log_line("SLOWTURN kind=present ms="+std::to_string(present_ms));}
            else host_sleep(16);
        }
        host_lifecycle_poll242();
    }
    if(s.in_game)stop_game();g_die_catch=false;
    j2me_rms_fast_cache::shutdown();
    if(s.icon_cache_enabled) {
        s.icon_worker.shutdown();
        poll_async_icon_cache_save();
        s.icon_inflight_gen=0;
        for(auto& kv:s.staged_icons)commit_resolved_icon(kv.first,kv.second.path,kv.second.icon,kv.second.error);
        s.staged_icons.clear();
        save_icon_cache_if_dirty();
    }
#ifdef J2ME_P7_WORKER_H
    p7::pool().shutdown();
#endif
    if(s.power_cb>=0){(void)scePowerUnregisterCallback(s.power_cb);(void)sceKernelDeleteCallback(s.power_cb);s.power_cb=-1;}
    VMS_PLAT(g_audio_sink).shutdown();VMS_PLAT(g_presenter).shutdown();
    for(int port:{SCE_TOUCH_PORT_FRONT,SCE_TOUCH_PORT_BACK})sceTouchSetSamplingState(port,SCE_TOUCH_SAMPLING_STATE_STOP);
    flush_log_periodically(paint_clock_us(),true);
    vita2d_fini();
    log_line(vita_perf::stage_line(s.perf_session_id,s.perf_launch_id,"exit",paint_clock_us()));
    log_line("exit: user requested");log_shutdown();sceKernelExitProcess(0);return 0;
}
