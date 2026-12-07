// P8.7 (0.2.77-p8.11-r2): async durable log. Main thread only enqueues; a low-priority writer
// thread (not core 0, not gated by p7) writes to the card. No per-line flush; batch/~1s.
// Queue pressure prefers key records, but unavoidable key loss is observable.
#pragma once
#include <atomic>
#ifdef J2ME_HOST_VITA
#include "host_paths.h"
#include "vita/vita_log.h"
#include <sys/stat.h>
#else
#include <condition_variable>
#include <deque>
#include <mutex>
#endif
namespace j2melog {
static std::string g_path;
static std::atomic<uint64_t> g_bytes{0},g_failures{0};
static uint64_t g_shed=0,g_shed_reported=0,g_fault_at=0;
static constexpr uint64_t kSoftBudget=24ull<<20;
static bool key(const std::string& m){
    static const char* const k[]={"BOOT","==== BOOT","LAUNCH","JAR ","SPEED ","P1END","P1STAT","P1FRAME","P1LASTEND","P7COUNT","P7GC_STATS","P7PRESENT",
        "P7AUDIO_STATS","P7WORKER","P8CAUGHT","P8ENABLE","P8FRAME","P86GFX","P86WAKE","VITAPERF","LIFECYCLE","SHEET","EX ","JAVA ","exit","LOG","RENDER","SAVE","LOAD","J2S","CITYEND","P1EVENT schema=1","LOGCOST","LOGRECOVER","LOGASYNC","LOGDROP"};
    for(const char* p:k)if(m.rfind(p,0)==0){
        if(p[0]=='P'&&p[1]=='1'&&p[2]=='E'&&p[3]=='V')return m.find(" launch begin ")!=std::string::npos||m.find(" worker finish ")!=std::string::npos||m.find(" first_live_to_zero")!=std::string::npos;
        return true;}
    return false;
}
// Main-thread time spent inside log_line (format + enqueue, or sync write when J2ME_LOG_SYNC=1).
static std::atomic<uint64_t> g_main_us{0};
static uint64_t main_us_snapshot(){return g_main_us.load(std::memory_order_relaxed);}

#ifdef J2ME_HOST_VITA
static constexpr size_t kQueueCap = j2me_vita_log::Writer::RecordCap;
static std::atomic<uint64_t> g_drops{0};
static uint64_t g_drops_reported=0;
static bool g_started=false,g_sync=false,g_sync_checked=false;
static j2me_vita_log::Writer g_vita_writer;
static void register_atexit();
static bool sync_requested(){
    if(!g_sync_checked){
        g_sync=j2me_paths::root_entry_stat("realtime-reference.enable")==0;
        g_sync_checked=true;
    }
    return g_sync;
}
// VM-only startup/reference I/O. Native worker uses only its captured stream;
// after start, only explicit reference mode is permitted to call this inline.
static bool write_raw(const std::string& line,bool){
    if(g_started&&!g_sync)return false; // Never bypass native stream ownership.
    auto& out=VMS_PLAT(g_log);
    if(!out.is_open()&&g_path.empty())return false;
    if(out)out<<line<<"\n"; // Old Vita reference behavior: no per-line flush.
    if(g_fault_at&&g_bytes>=g_fault_at){g_fault_at=0;out.setstate(std::ios::badbit);}
    if(out){g_bytes+=line.size()+1;return true;}
    const int e=errno;++g_failures;
    // Only pre-start/reference mode reaches here: no worker can be using out.
    out.clear();if(out.is_open())out.close();if(g_path.empty())return false;
    out.open(g_path,std::ios::out|std::ios::app);if(!out)return false;
    out<<"LOGRECOVER failures="<<g_failures<<" errno="<<e<<" bytes="<<g_bytes<<"\n"<<line<<"\n";out.flush();
    if(!out)return false;
    g_bytes+=line.size()+1;return true;
}
static bool flush_raw(){
    auto& out=VMS_PLAT(g_log);if(!out.is_open())return g_path.empty();
    out.flush();if(out)return true;++g_failures;return false;
}
static bool enabled(){return !g_path.empty()||(!g_started&&VMS_PLAT(g_log).is_open());}
static void collect_vita(){
    const auto s=g_vita_writer.snapshot();
    g_drops.store(s.drops,std::memory_order_relaxed);
    // g_bytes is updated directly by the worker through a captured atomic, not
    // a VM/platform accessor; the soft-budget check need not collect a report.
}
static void start_writer(){
    if(g_started)return;
    g_sync=sync_requested();g_started=true;register_atexit();
    if(!g_sync){
        // Capture the stream on the VM before any native thread can run. Failed
        // creation/start is degraded/drop-only, never realtime sync fallback.
        (void)g_vita_writer.start(VMS_PLAT(g_log),&g_bytes);
        collect_vita();
    }
}
static void enqueue(std::string line,bool is_key){
    if(g_sync){write_raw(line,is_key);return;}
    // No pre-start default inline writes: only log_open's explicit header may
    // touch the stream before native ownership has been established.
    (void)g_vita_writer.enqueue(line.data(),line.size(),is_key);collect_vita();
}
static bool request_flush(){return g_sync?true:g_vita_writer.request_flush();}
static bool drain(){
    const bool ok=g_sync?flush_raw():g_vita_writer.drain();
    if(!g_sync)collect_vita();
    return ok;
}
static bool shutdown(){
    if(!g_started){g_sync_checked=false;return true;}
    const bool ok=g_sync?flush_raw():g_vita_writer.shutdown();
    if(!g_sync)collect_vita();
    if(!ok)return false; // Owner MUST NOT close/reopen g_log or mutate g_path.
    g_started=false;g_sync_checked=false;return true;
}
// VM-thread-only, cumulative snapshot. No filesystem calls and no waiting;
// a contended queue reports the most recent published worker counters.
static std::string vita_metrics_line(){
    collect_vita();const auto s=g_vita_writer.snapshot();
    return std::string("LOGNATIVE schema=1 native=")+(s.native_enabled&&!g_sync?"1":"0")+
        " status="+(g_sync?"sync_reference":s.status)+
        " enqueued="+std::to_string(s.enqueued)+" written="+std::to_string(s.written)+
        " drops="+std::to_string(s.drops)+" keydrops="+std::to_string(s.keydrops)+
        " oversized="+std::to_string(s.oversized)+" contention="+std::to_string(s.contention)+
        " bytes="+std::to_string(s.bytes)+" max_bytes="+std::to_string(s.max_bytes)+
        " records="+std::to_string(s.records)+" max_records="+std::to_string(s.max_records)+
        " byte_cap="+std::to_string(j2me_vita_log::Writer::ByteCap)+" record_cap="+std::to_string(kQueueCap)+
        " line_cap="+std::to_string(j2me_vita_log::Writer::LineBytes)+
        " write_us="+std::to_string(s.write_us)+" write_max_us="+std::to_string(s.write_max_us)+
        " flush_us="+std::to_string(s.flush_us)+" flush_max_us="+std::to_string(s.flush_max_us)+
        " writes="+std::to_string(s.writes)+" flushes="+std::to_string(s.flushes)+
        " errors="+std::to_string(s.errors)+" write_errors="+std::to_string(s.write_errors)+
        " flush_errors="+std::to_string(s.flush_errors)+" last_error="+std::to_string(s.last_error)+
        " flush_request="+std::to_string(s.flush_request)+" flush_ack="+std::to_string(s.flush_ack);
}
#else
struct Item{std::string line; bool key;uint64_t seq;};
static constexpr size_t kQueueCap=1024;
static std::mutex g_mu;
static std::condition_variable g_cv,g_drained;
static std::deque<Item> g_q;
static std::atomic<uint64_t> g_drops{0};
static uint64_t g_drops_reported=0;
static bool g_stop=false,g_started=false,g_sync=false;
// Protected by g_mu. A written watermark excludes the writer's in-flight
// batch; a flush acknowledgement is published only after that I/O returns.
static uint64_t g_enqueued=0,g_written=0,g_flush_request=0,g_flush_target=0,g_flush_ack=0;
#ifdef __SWITCH__
static Thread g_thr{};
static bool g_thr_ok=false;
#else
static std::thread g_thr;
#endif

static bool write_raw(const std::string& line,bool flush){
    auto& o=VMS_PLAT(g_log);
    if(!o.is_open()&&g_path.empty())return false;
    if(o){ o<<line<<"\n"; if(flush)o.flush(); }
    if(g_fault_at&&g_bytes>=g_fault_at){g_fault_at=0;o.setstate(std::ios::badbit);}
    if(o){ g_bytes+=line.size()+1; return true; }
    const int e=errno; ++g_failures;
    o.clear(); if(o.is_open())o.close();
    if(g_path.empty())return false;
    o.open(g_path,std::ios::out|std::ios::app);
    if(!o)return false;
    o<<"LOGRECOVER failures="<<g_failures<<" errno="<<e<<" bytes="<<g_bytes<<"\n"<<line<<"\n"; o.flush();
    if(!o)return false;
    g_bytes+=line.size()+1; return true;
}

static void flush_raw(){if(VMS_PLAT(g_log).is_open())VMS_PLAT(g_log).flush();}
static bool enabled(){return !g_path.empty()||((!g_started||g_sync)&&VMS_PLAT(g_log).is_open());}
static bool sync_requested(){
#if defined(J2ME_HOST_SWITCH)
    return false;
#else
    const char* s=std::getenv("J2ME_LOG_SYNC");return s&&std::strcmp(s,"1")==0;
#endif
}
static void writer_body(){
    std::vector<Item> batch; batch.reserve(64);
    auto last_flush=std::chrono::steady_clock::now();
    for(;;){
        bool stopping=false;
        {
            std::unique_lock<std::mutex> lk(g_mu);
            g_cv.wait_for(lk,std::chrono::milliseconds(200),[]{return g_stop||!g_q.empty()||g_flush_request>g_flush_ack;});
            stopping=g_stop;
            while(!g_q.empty()&&batch.size()<64){ batch.push_back(std::move(g_q.front())); g_q.pop_front(); }
        }
        bool has_key=false;
        for(auto& it:batch){ if(it.key)has_key=true; write_raw(it.line,false); }
        uint64_t acknowledge=0;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            if(!batch.empty())g_written=batch.back().seq;
            if(g_written>=g_flush_target)acknowledge=g_flush_request;
        }
        auto now=std::chrono::steady_clock::now();
        bool requested=false;
        {std::lock_guard<std::mutex> lk(g_mu);requested=acknowledge>g_flush_ack;}
        if(has_key||requested||stopping||now-last_flush>=std::chrono::seconds(1)||batch.size()>=32){
            flush_raw(); // Never hold the queue mutex during SD I/O.
            last_flush=now;
            std::lock_guard<std::mutex> lk(g_mu);
            g_flush_ack=std::max(g_flush_ack,acknowledge);g_drained.notify_all();
        }
        batch.clear();
        {
            std::unique_lock<std::mutex> lk(g_mu);
            if(stopping&&g_q.empty()&&g_flush_ack>=g_flush_request)return;
        }
    }
}

#ifdef __SWITCH__
static void writer_entry(void*){ writer_body(); }
#endif

static void register_atexit();
static void start_writer(){
    if(g_started)return;
    g_started=true;register_atexit();g_sync=sync_requested();
    {std::lock_guard<std::mutex> lk(g_mu);g_stop=false;g_enqueued=g_written=g_flush_request=g_flush_target=g_flush_ack=0;}
#if defined(J2ME_HOST_SWITCH)
    g_sync=false; // Switch always async; sync path is a desktop A/B hook only
    // Core 2, priority below the game/p7 workers (0x2C). Not core 0.
    Result rc=threadCreate(&g_thr,&writer_entry,nullptr,nullptr,0x8000,0x30,2);
    if(R_SUCCEEDED(rc)){ rc=threadStart(&g_thr); if(R_SUCCEEDED(rc)) g_thr_ok=true; else threadClose(&g_thr); }
    if(!g_thr_ok){ g_sync=true; g_started=true; } // fall back to sync if threadCreate fails
#else
    if(!g_sync) g_thr=std::thread(&writer_body);
#endif
}

static void enqueue(std::string line,bool is_key){
    if(g_sync||!g_started){ write_raw(line,is_key); return; }
    std::unique_lock<std::mutex> lk(g_mu);
    auto drop_one_hf=[&]()->bool{
        for(auto it=g_q.begin();it!=g_q.end();++it)if(!it->key){ g_q.erase(it); ++g_drops; return true; }
        return false;
    };
    while(g_q.size()>=kQueueCap){
        if(is_key){ if(!drop_one_hf()) break; }
        else { if(!drop_one_hf()){ ++g_drops; return; } }
    }
    if(g_q.size()>=kQueueCap){ // queue is all keys
        if(!is_key){ ++g_drops; return; }
        // still enqueue key by dropping oldest key (last resort) — prefer keeping newest BOOT/SAVE
        g_q.pop_front(); ++g_drops;
    }
    g_q.push_back(Item{std::move(line),is_key,++g_enqueued});
    lk.unlock(); g_cv.notify_one();
}

static bool request_flush(){
    if(g_sync||!g_started)return true;
    std::lock_guard<std::mutex> lk(g_mu);
    ++g_flush_request;g_flush_target=g_enqueued;g_cv.notify_one();return true;
}
static bool drain(){
    if(g_sync||!g_started){flush_raw();return true;}
    std::unique_lock<std::mutex> lk(g_mu);
    const uint64_t request=++g_flush_request;g_flush_target=g_enqueued;g_cv.notify_one();
    return g_drained.wait_for(lk,std::chrono::seconds(2),[&]{return g_flush_ack>=request;});
}

static bool shutdown(){
    if(!g_started)return true;
    if(g_sync){flush_raw();g_started=false;g_stop=false;return true;}
    {
        std::unique_lock<std::mutex> lk(g_mu);
        g_stop=true; g_cv.notify_one();
    }
#ifdef __SWITCH__
    if(g_thr_ok){ threadWaitForExit(&g_thr); threadClose(&g_thr); g_thr_ok=false; }
#else
    if(g_thr.joinable()) g_thr.join();
#endif
    g_started=false; g_stop=false;
    // The writer flushed its final batch before exiting; only now may the
    // lifecycle owner close or reopen the stream.
    return true;
}
#endif // J2ME_HOST_VITA
static void atexit_shutdown(){ (void)shutdown(); }
static void register_atexit(){ static bool reg=false; if(!reg){reg=true; std::atexit(&atexit_shutdown);} }
} // namespace j2melog
