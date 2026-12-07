#!/usr/bin/env python3
"""Compile/test the real Vita logger, not a Python reimplementation or VM build.

Host SceKernel stubs use real threads and deterministic I/O barriers. Identity
probes compile the actual log_line() extracted from j2mevm.cpp with production
VITAPERF formatters, checking HF pressure, 24MiB shedding, and all-key loss.
Retention failure cases intentionally leak production State (the safety contract), so LSan
is disabled for these subprocesses; ASan and UBSan remain enabled. The optional
--mutants run proves the tests reject lost reserved/in-flight accounting,
premature durable acknowledgement, key-loss/priority errors, join-failure cleanup,
producer lock waits, publication-epoch/ABA races, and close/owner/no-wrap failures.
The separate atomic model explores bounded admission interleavings first.
"""
from pathlib import Path
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
import textwrap

ROOT = Path(__file__).resolve().parents[1]
SDK = Path(os.environ.get("VITASDK", str(Path.home() / "vitasdk")))

TEST = r'''
#include "vita/vita_log_test_support.h"
static std::function<void(const char*, void*, size_t)> log_hook;
#define J2ME_VITA_LOG_TEST_HOOK(event, argument, index) do { if (log_hook) log_hook(event, argument, index); } while (false)
#include "vita/vita_log.h"
#include <future>
#include <iostream>
#include <sstream>
#include <streambuf>
#include <cstdlib>
using j2me_vita_log::Writer;
namespace k = log_test_kernel;
#define CHECK(x) do { if (!(x)) { std::cerr << "CHECK failed: " #x " line=" << __LINE__ << "\n"; std::abort(); } } while (false)
class Buffer : public std::streambuf {
    std::mutex mutex;
    std::condition_variable cv;
    bool block_write = false, block_flush = false, write_entered = false, flush_entered = false;
    bool write_failed = false, flush_failed = false;
    std::string data;
    unsigned flush_count = 0, write_count = 0;
    std::thread::id owner = std::this_thread::get_id();
public:
    bool worker_only = true;
    void hold_write() { std::lock_guard<std::mutex> lock(mutex); block_write = true; }
    void hold_flush() { std::lock_guard<std::mutex> lock(mutex); block_flush = true; }
    void fail_write() { std::lock_guard<std::mutex> lock(mutex); write_failed = true; }
    void fail_flush() { std::lock_guard<std::mutex> lock(mutex); flush_failed = true; }
    void release_write() { std::lock_guard<std::mutex> lock(mutex); block_write = false; cv.notify_all(); }
    void release_flush() { std::lock_guard<std::mutex> lock(mutex); block_flush = false; cv.notify_all(); }
    void await_write() { std::unique_lock<std::mutex> lock(mutex); CHECK(cv.wait_for(lock, std::chrono::seconds(3), [&]{ return write_entered; })); }
    void await_write_count(unsigned count) { std::unique_lock<std::mutex> lock(mutex); CHECK(cv.wait_for(lock, std::chrono::seconds(3), [&]{ return write_count >= count; })); }
    void await_flush() { std::unique_lock<std::mutex> lock(mutex); CHECK(cv.wait_for(lock, std::chrono::seconds(3), [&]{ return flush_entered; })); }
    std::string output() { std::lock_guard<std::mutex> lock(mutex); return data; }
    unsigned flushes() { std::lock_guard<std::mutex> lock(mutex); return flush_count; }
protected:
    std::streamsize xsputn(const char* p, std::streamsize n) override {
        k::check_io(); std::unique_lock<std::mutex> lock(mutex);
        if (std::this_thread::get_id() == owner) worker_only = false;
        write_entered = true; ++write_count; cv.notify_all(); cv.wait(lock, [&]{return !block_write;});
        if (write_failed) return 0;
        data.append(p, size_t(n)); return n;
    }
    int overflow(int c) override {
        k::check_io(); std::lock_guard<std::mutex> lock(mutex);
        if (std::this_thread::get_id() == owner) worker_only = false;
        if (write_failed) return traits_type::eof();
        if (!traits_type::eq_int_type(c, traits_type::eof())) data.push_back(char(c));
        return traits_type::not_eof(c);
    }
    int sync() override {
        k::check_io(); std::unique_lock<std::mutex> lock(mutex);
        if (std::this_thread::get_id() == owner) worker_only = false;
        flush_entered = true; cv.notify_all(); cv.wait(lock, [&]{return !block_flush;});
        ++flush_count; return flush_failed ? -1 : 0;
    }
};
static void put(Writer& w, const std::string& line, bool key = false) { CHECK(w.enqueue(line.data(), line.size(), key)); }
static void begin(Writer& w, std::ostream& out, const std::string& first) {
    k::pause_launch(true); CHECK(w.start(out)); put(w, first, true); k::pause_launch(false);
}
static void fifo() {
    Writer w; Buffer b; std::ostream out(&b); std::atomic<uint64_t> bytes{17};
    k::pause_launch(true); CHECK(w.start(out, &bytes));
    const std::string maximum(Writer::LineBytes - 1, 'z');
    put(w, "first\nembedded", true); put(w, ""); put(w, "identity key=complete", true); put(w, maximum);
    k::pause_launch(false); CHECK(w.drain());
    CHECK(b.output() == "first\nembedded\n\nidentity key=complete\n" + maximum + "\n");
    auto s = w.snapshot(); CHECK(s.written == 4); CHECK(s.enqueued == 4); CHECK(s.flush_ack == s.flush_request);
    CHECK(bytes == b.output().size() + 17); CHECK(b.flushes() >= 1); CHECK(b.worker_only);
    CHECK(w.shutdown()); CHECK(k::live() == 0); CHECK(w.snapshot().records == 0);
    // Counters are cumulative across a successful join and reopen.
    Buffer next; std::ostream out2(&next); k::pause_launch(true); CHECK(w.start(out2)); put(w, "reopened", true);
    k::pause_launch(false); CHECK(w.shutdown()); CHECK(w.snapshot().written == 5); CHECK(next.output() == "reopened\n");
}
static void records() {
    Writer w; Buffer b; b.hold_write(); std::ostream out(&b); begin(w, out, "held"); b.await_write();
    for (size_t i = 0; i < Writer::RecordCap - 1; ++i) put(w, "hf" + std::to_string(i));
    auto s = w.snapshot(); CHECK(s.records == Writer::RecordCap); CHECK(s.bytes >= 5);
    put(w, "KEY", true); put(w, "KEY2", true); put(w, "hf_new");
    s = w.snapshot(); CHECK(s.records == Writer::RecordCap); CHECK(s.max_records == Writer::RecordCap);
    CHECK(s.drops == 3); CHECK(s.keydrops == 0); CHECK(s.bytes <= Writer::ByteCap);
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < 5000; ++i) (void)w.enqueue("pressure", 8, false);
    CHECK(w.request_flush()); CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(1));
    b.release_write(); CHECK(w.shutdown()); CHECK(b.worker_only); CHECK(w.snapshot().max_records <= Writer::RecordCap);
    CHECK(b.output().rfind("held\n", 0) == 0); CHECK(b.output().find("KEY\n") != std::string::npos);
}
static void bytes() {
    Writer w; Buffer b; b.hold_write(); std::ostream out(&b);
    const std::string large(Writer::LineBytes - 1, 'b'); begin(w, out, large); b.await_write();
    for (size_t i = 1; i < Writer::ByteCap / Writer::LineBytes; ++i) put(w, large);
    auto s = w.snapshot(); CHECK(s.bytes == Writer::ByteCap); CHECK(s.records == Writer::ByteCap / Writer::LineBytes);
    put(w, "new-key", true); s = w.snapshot(); CHECK(s.drops == 1); CHECK(s.keydrops == 0);
    CHECK(s.bytes <= Writer::ByteCap); CHECK(s.max_bytes == Writer::ByteCap);
    b.release_write(); CHECK(w.shutdown()); CHECK(w.snapshot().bytes == 0);
}
static void keys_and_oversized() {
    Writer w; Buffer b; b.hold_write(); std::ostream out(&b); begin(w, out, "first-key"); b.await_write();
    for (size_t i = 0; i < Writer::RecordCap - 1; ++i) put(w, "K" + std::to_string(i), true);
    CHECK(!w.enqueue("HF", 2, false)); put(w, "latest-key", true);
    const std::string huge(Writer::LineBytes, 'X'); CHECK(!w.enqueue(huge.data(), huge.size(), true));
    auto s = w.snapshot(); CHECK(s.drops == 3); CHECK(s.keydrops == 2); CHECK(s.oversized == 1);
    b.release_write(); CHECK(w.shutdown());
    const auto output = b.output(); CHECK(output.find("K0\n") == std::string::npos);
    CHECK(output.find("latest-key\n") != std::string::npos); CHECK(output.find("XXX") == std::string::npos);
}
#include "test_vita_log_atomic_cases.h"
#include "test_vita_log_atomic_stale.h"
static void durability() {
    Writer w; Buffer b; b.hold_write(); b.hold_flush(); std::ostream out(&b); begin(w, out, "durable"); b.await_write();
    CHECK(w.request_flush()); CHECK(w.snapshot().flush_ack == 0); b.release_write(); b.await_flush();
    auto s = w.snapshot(); CHECK(s.written == 1); CHECK(s.flush_ack == 0); CHECK(b.flushes() == 0);
    // Native ownership stays on VM; independent thread only releases fake I/O.
    std::promise<void> waiting; auto ready = waiting.get_future(); bool once = false;
    log_hook = [&](const char* event, void*, size_t) { if (std::strcmp(event, "drain_wait") == 0 && !once) { once = true; waiting.set_value(); } };
    auto releasing = std::async(std::launch::async, [&]{ready.wait(); b.release_flush();});
    CHECK(w.drain()); releasing.get(); s = w.snapshot(); CHECK(s.flush_ack == s.flush_request);
    CHECK(b.output() == "durable\n"); CHECK(w.shutdown()); log_hook = {};
}
static void overlapping_flush() {
    Writer w; Buffer b; b.hold_write(); b.hold_flush(); std::ostream out(&b); begin(w, out, "first"); b.await_write();
    CHECK(w.request_flush()); b.release_write(); b.await_flush(); CHECK(w.snapshot().flush_ack == 0);
    b.hold_write(); put(w, "second", true); CHECK(w.request_flush()); b.release_flush(); b.await_write_count(2);
    auto s = w.snapshot(); CHECK(s.flush_request == 2); CHECK(s.flush_ack == 1); CHECK(s.written == 1);
    CHECK(s.records == 1); CHECK(s.bytes == 7);
    std::promise<void> waiting; auto ready = waiting.get_future(); bool once = false;
    log_hook = [&](const char* event, void*, size_t) { if (std::strcmp(event, "drain_wait") == 0 && !once) { once = true; waiting.set_value(); } };
    auto releasing = std::async(std::launch::async, [&]{ready.wait(); b.release_write();});
    CHECK(w.drain()); releasing.get(); CHECK(w.shutdown()); CHECK(b.output() == "first\nsecond\n"); log_hook = {};
}
static void initialization(const char* operation) {
    Writer w; Buffer b; std::ostream out(&b); k::inject(operation); CHECK(!w.start(out));
    CHECK(!w.enqueue("lost-key", 8, true)); auto s = w.snapshot();
    CHECK(!s.native_enabled); CHECK(std::string(s.status) == "degraded"); CHECK(s.errors >= 1); CHECK(s.keydrops == 1);
    CHECK(b.output().empty()); CHECK(b.flushes() == 0); CHECK(!w.drain()); CHECK(w.shutdown()); CHECK(k::live() == 0);
}
static void io_failure(bool flush, bool shutdown_only = false) {
    Writer w; Buffer b; std::ostream out(&b); if (flush) b.fail_flush(); else b.fail_write();
    k::pause_launch(true); CHECK(w.start(out)); put(w, "never-durably-ack", true); k::pause_launch(false);
    if (!shutdown_only) CHECK(!w.drain());
    CHECK(!w.shutdown()); auto s = w.snapshot();
    CHECK(s.flush_ack == 0); CHECK(s.errors >= 1); CHECK(std::string(s.status) == "failed");
    CHECK(flush ? s.flush_errors == 1 : s.write_errors == 1);
    CHECK(k::live() != 0); CHECK(!w.start(out));
    // The production State is deliberately retained; only the kernel model is
    // torn down after the worker has actually ended for sanitizer cleanliness.
    k::clear_retained();
}
static void join_failure() {
    Writer w; Buffer b; b.hold_write(); std::ostream out(&b); begin(w, out, "join-retains"); b.await_write();
    const int before = k::deletes.load(); k::inject("join"); CHECK(!w.shutdown());
    CHECK(k::deletes == before); CHECK(k::live() == 4); CHECK(!w.start(out));
    auto s = w.snapshot(); CHECK(s.records == 1); CHECK(std::string(s.status) == "join_failed");
    CHECK(!w.enqueue("no-publication-after-stop", 25, true)); CHECK(!w.request_flush());
    b.release_write(); CHECK(w.shutdown()); CHECK(k::live() == 0); CHECK(b.output() == "join-retains\n");
}
static void cleanup_failure(const char* operation) {
    Writer w; Buffer b; std::ostream out(&b); k::pause_launch(true); CHECK(w.start(out)); put(w, "clean"); k::pause_launch(false);
    k::inject(operation); CHECK(!w.shutdown()); CHECK(k::live() > 0); CHECK(!w.start(out));
    CHECK(w.shutdown()); CHECK(k::live() == 0); CHECK(w.snapshot().written == 1);
}
static void primitive_failure(const char* operation) {
    Writer w; Buffer b; b.hold_write(); std::ostream out(&b); begin(w, out, "native-failure"); b.await_write();
    k::inject(operation);
    if (std::string(operation) == "try_lock") { (void)w.snapshot(); CHECK(!w.enqueue("fail", 4, true)); }
    else if (std::string(operation) == "signal") CHECK(!w.request_flush());
    else if (std::string(operation) == "unlock") { (void)w.snapshot(); }
    else if (std::string(operation) == "lock") { b.release_write(); }
    b.release_write(); CHECK(!w.shutdown()); CHECK(w.snapshot().errors > 0); CHECK(k::live() > 0); k::clear_retained();
}
static void lifecycle_timeout() {
    Writer w; Buffer b; b.hold_write(); std::ostream out(&b); begin(w, out, "blocked-disk"); b.await_write();
    auto start = std::chrono::steady_clock::now(); CHECK(!w.drain());
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(3)); CHECK(w.snapshot().flush_ack == 0);
    start = std::chrono::steady_clock::now(); CHECK(!w.shutdown());
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(3)); CHECK(k::live() == 4);
    b.release_write(); CHECK(w.shutdown()); CHECK(k::live() == 0);
}
int main(int argc, char** argv) {
    CHECK(argc == 2); std::string name = argv[1];
    if (name == "fifo") fifo(); else if (name == "records") records(); else if (name == "bytes") bytes();
    else if (name == "keys") keys_and_oversized(); else if (name == "contention") contention();
    else if (name == "transient_contention") transient_contention(); else if (name == "producer_budget") producer_budget();
    else if (name == "producer_failure") producer_failure(); else if (name == "producer_fatal_recheck") producer_fatal_recheck();
    else if (name == "durability") durability(); else if (name == "overlapping_flush") overlapping_flush();
    else if (name == "write_failure") io_failure(false); else if (name == "shutdown_flush_failure") io_failure(true, true);
    else if (name == "flush_failure") io_failure(true); else if (name == "join_failure") join_failure();
    else if (name == "timeout") lifecycle_timeout();
    else if (name == "epoch") epoch(); else if (name == "aba") aba();
    else if (name == "claim_validation") claim_validation(); else if (name == "reserved") reserved();
    else if (name == "done_reuse") done_reuse(); else if (name == "owner_reentry") owner_and_reentry();
    else if (name == "ticket_limit") limits(false); else if (name == "request_limit") limits(true);
    else if (name == "request_ordering") request_ordering(); else if (name == "family_burst") controlled_family_burst();
    else if (name == "stale_report_failure") stale_report_failure();
    else if (name.rfind("init:", 0) == 0) initialization(name.c_str() + 5);
    else if (name.rfind("cleanup:", 0) == 0) cleanup_failure(name.c_str() + 8);
    else if (name.rfind("primitive:", 0) == 0) primitive_failure(name.c_str() + 10);
    else CHECK(false);
    CHECK(k::io_under_lock == 0); CHECK(!k::fail.load()); std::cout << "PASS " << name << "\n";
}
'''

WRAPPER = r'''
#include <iostream>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <atomic>
#include <thread>
#include <cerrno>
#include <algorithm>
static std::ofstream stream;
static unsigned accessor_calls = 0;
static const auto vm_thread = std::this_thread::get_id();
static std::ofstream& access_stream() { assert(std::this_thread::get_id() == vm_thread); ++accessor_calls; return stream; }
#define VMS_PLAT(name) access_stream()
#define J2ME_HOST_VITA 1
#include "async_log.inc"
int main(int argc, char** argv) {
    assert(argc == 3);
    const bool reference = std::string(argv[1]) == "reference";
    const std::string path = argv[2];
    if (reference) { std::ofstream marker(j2me_paths::join("realtime-reference.enable")); marker << "on"; }
    assert(j2melog::shutdown()); j2melog::g_path = path; stream.open(path);
    assert(j2melog::sync_requested() == reference);
    assert(j2melog::write_raw("startup-header", true));
    log_test_kernel::pause_launch(true);
    j2melog::start_writer();
    const unsigned before = accessor_calls;
    j2melog::enqueue("full-identity key=not-truncated", true);
    log_test_kernel::pause_launch(false);
    assert(j2melog::request_flush()); assert(j2melog::drain());
    const std::string metrics = j2melog::vita_metrics_line();
    if (reference) assert(metrics.find("native=0 status=sync_reference") != std::string::npos);
    else { assert(metrics.find("native=1 status=running") != std::string::npos); assert(accessor_calls == before); }
    assert(j2melog::shutdown()); stream.close();
    std::ifstream input(path); const std::string output((std::istreambuf_iterator<char>(input)), {});
    assert(output == "startup-header\nfull-identity key=not-truncated\n");
    if (!reference) assert(j2melog::g_bytes == output.size());
    assert(log_test_kernel::live() == 0); std::cout << metrics << "\n";
}
'''

IDENTITY_WRAPPER = r'''
#include <iostream>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <atomic>
#include <thread>
#include <cerrno>
#include <algorithm>
static std::ofstream stream;
static const auto vm_thread = std::this_thread::get_id();
static std::ofstream& access_g_log() { assert(std::this_thread::get_id() == vm_thread); return stream; }
static int64_t access_g_boot_ms() { assert(std::this_thread::get_id() == vm_thread); return 0; }
static int64_t now_ms() { return 0; }
static int64_t paint_clock_us() { return sceKernelGetSystemTimeWide(); }
#define VMS_PLAT(name) access_##name()
#define J2ME_HOST_VITA 1
#include "async_log.inc"
#include "vita/perf_identity.h"
// This exact production function is extracted from j2mevm.cpp by the test driver;
// compiling it with the production logger does not build/link the full VM.
@PRODUCTION_LOG_LINE@
int main(int argc, char** argv) {
    assert(argc == 3); const std::string mode = argv[1], path = argv[2];
    assert(j2melog::shutdown()); j2melog::g_path = path; stream.open(path);
    assert(!j2melog::sync_requested()); assert(j2melog::write_raw("startup-header", true));
    log_test_kernel::pause_launch(true); j2melog::start_writer();
    vita_perf::LaunchIdentity identity;
    identity.session_id = 123456789; identity.launch_id = 987654321;
    identity.game_sha256 = std::string(64, 'a'); identity.build_fingerprint = std::string(64, 'b');
    identity.logical_width = 240; identity.logical_height = 320; identity.speed_fps = 60; identity.filter_id = 2;
    const std::vector<std::string> lines = {
        vita_perf::session_line(identity.session_id, identity.build_fingerprint, 123),
        vita_perf::launch_line(identity, "first-frame", 456),
        vita_perf::stage_line(identity.session_id, identity.launch_id, "live", 789),
    };
    for (const auto& line : lines) assert(j2melog::key(line));
    assert(!j2melog::key("HF ordinary"));
    std::string newest;
    if (mode == "identity-all-key") {
        for (size_t i = 0; i < j2melog::kQueueCap; ++i)
            log_line(vita_perf::stage_line(identity.session_id, identity.launch_id, ("stage-" + std::to_string(i)).c_str(), i));
        log_line("HF must-not-evict-key");
        assert(j2melog::g_vita_writer.snapshot().keydrops == 0);
        newest = vita_perf::stage_line(identity.session_id, identity.launch_id, "newest", 999);
        log_line(newest);
        const auto s = j2melog::g_vita_writer.snapshot();
        assert(s.keydrops > 0); assert(s.drops > s.keydrops); assert(s.records == j2melog::kQueueCap);
    } else {
        if (mode == "identity-budget") {
            j2melog::g_bytes = j2melog::kSoftBudget;
            log_line("HF budget-before"); assert(j2melog::g_shed == 1);
        }
        for (const auto& line : lines) log_line(line);
        if (mode == "identity-budget") {
            log_line("HF budget-after"); assert(j2melog::g_shed == 2);
            const auto s = j2melog::g_vita_writer.snapshot(); assert(s.enqueued == 4); assert(s.drops == 0);
        } else {
            assert(mode == "identity-pressure");
            for (int i = 0; i < 500; ++i) log_line("HF pressure=" + std::to_string(i));
            const auto s = j2melog::g_vita_writer.snapshot(); assert(s.drops > 0); assert(s.keydrops == 0);
            assert(s.records == j2melog::kQueueCap);
        }
    }
    log_test_kernel::pause_launch(false); assert(j2melog::drain()); assert(j2melog::shutdown()); stream.close();
    std::ifstream input(path); const std::string output((std::istreambuf_iterator<char>(input)), {});
    if (mode == "identity-all-key") {
        assert(output.find("[0] " + newest + "\n") != std::string::npos);
        assert(output.find("HF must-not-evict-key") == std::string::npos);
    } else {
        for (const auto& line : lines) assert(output.find("[0] " + line + "\n") != std::string::npos);
        if (mode == "identity-budget") {
            assert(output.find("HF budget-") == std::string::npos);
            assert(output.find("LOGBUDGET shed_high_frequency=1") != std::string::npos);
        }
    }
    assert(log_test_kernel::live() == 0); std::cout << "PASS actual log_line + VITAPERF " << mode << "\n";
}
'''

OTHER_PLATFORMS = r'''
#include <fstream>
#include <string>
#include <vector>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <atomic>
#include <thread>
#include <cerrno>
#include <algorithm>
#include <iostream>
#ifdef TEST_SWITCH
#define J2ME_HOST_SWITCH 1
#define __SWITCH__ 1
using Result = int;
#define R_SUCCEEDED(rc) ((rc) >= 0)
struct Thread { std::thread native; void(*entry)(void*) = nullptr; void* argument = nullptr; };
static int threadCreate(Thread* thread, void(*entry)(void*), void* argument, void*, size_t, int, int) {
    thread->entry = entry; thread->argument = argument; return 0;
}
static int threadStart(Thread* thread) { thread->native = std::thread(thread->entry, thread->argument); return 0; }
static void threadWaitForExit(Thread* thread) { thread->native.join(); }
static void threadClose(Thread*) {}
#endif
static std::ofstream stream;
#define VMS_PLAT(name) stream
#include "async_log.inc"
int main(int argc, char** argv) {
    assert(argc == 2); j2melog::g_path = argv[1]; stream.open(argv[1]);
    assert(j2melog::write_raw("header", true)); j2melog::start_writer();
    j2melog::enqueue("key", true); j2melog::enqueue("hf", false);
    assert(j2melog::request_flush()); assert(j2melog::drain()); assert(j2melog::shutdown()); stream.close();
    std::ifstream input(argv[1]); const std::string output((std::istreambuf_iterator<char>(input)), {});
    assert(output == "header\nkey\nhf\n"); assert(j2melog::g_bytes == output.size());
    std::cout << "PASS unchanged Desktop/Switch production branch\n";
}
'''

CASES = ["fifo", "records", "bytes", "keys", "contention", "transient_contention", "producer_budget",
         "producer_failure", "producer_fatal_recheck", "durability", "overlapping_flush",
         "write_failure", "flush_failure", "shutdown_flush_failure", "join_failure", "timeout"]
CASES += ["epoch", "aba", "claim_validation", "reserved", "done_reuse", "owner_reentry", "ticket_limit", "request_limit", "request_ordering", "family_burst", "stale_report_failure"]
CASES += ["init:" + op for op in ("create_mutex", "create_sema", "create_done", "create_thread", "start_thread")]
CASES += ["cleanup:" + op for op in ("delete_thread", "delete_sema", "delete_mutex")]
CASES += ["primitive:" + op for op in ("try_lock", "signal", "unlock", "lock")]


def run(command, **kwargs):
    result = subprocess.run([str(x) for x in command], text=True, capture_output=True, **kwargs)
    if result.returncode:
        raise RuntimeError(f"exit={result.returncode}: {' '.join(map(str, command))}\n{result.stdout}{result.stderr}")
    return result.stdout


def compile_host(directory, source, name, extra=(), fast=False):
    cpp = directory / (name + ".cpp")
    cpp.write_text(source)
    binary = directory / name
    run([shutil.which("g++") or "g++", "-std=c++17", "-pthread", "-O0" if fast else "-O1", "-g1" if fast else "-g", "-Wall", "-Wextra",
         "-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-fno-pie", "-no-pie",
         "-include", ROOT / "src/vita/vita_log_test_support.h", "-I", directory, *extra,
         "-I", ROOT / "src", "-I", ROOT / "tools", cpp, "-o", binary], timeout=120)
    return binary


def syntax_sdk(directory):
    compiler = SDK / "bin/arm-vita-eabi-g++"
    if not compiler.exists():
        raise RuntimeError("Vita SDK compiler not found; set VITASDK to validate actual native declarations")
    cpp = directory / "sdk_syntax.cpp"
    cpp.write_text(textwrap.dedent(r'''
        #include <fstream>
        #include <string>
        #include <chrono>
        #include <cstdlib>
        #include <cstring>
        #include <algorithm>
        #define J2ME_HOST_VITA 1
        static std::ofstream stream;
        #define VMS_PLAT(name) stream
        #include "async_log.inc"
        void check_api() {
            j2melog::start_writer(); j2melog::enqueue("key", true);
            (void)j2melog::request_flush(); (void)j2melog::drain();
            (void)j2melog::vita_metrics_line(); (void)j2melog::shutdown();
        }
    '''))
    run([compiler, "-std=c++17", "-fno-exceptions", "-fno-rtti", "-Wall", "-Wextra", "-fsyntax-only",
         "-I", ROOT / "src", cpp], timeout=60)
    print("PASS real Vita SDK production wrapper syntax (-fno-exceptions -fno-rtti)")
    obj = directory / "sdk_native.o"
    run([compiler, "-std=c++17", "-O1", "-fno-exceptions", "-fno-rtti", "-c", "-I", ROOT / "src", cpp, "-o", obj], timeout=60)
    symbols = run([SDK / "bin/arm-vita-eabi-nm", "-u", obj], timeout=15)
    for forbidden in ("pthread_", "condition_variable", "_ZNSt6thread", "_ZNSt5mutex"):
        if forbidden in symbols:
            raise RuntimeError("unexpected std threading dependency: " + forbidden + "\n" + symbols)
    for required in ("sceKernelCreateThread", "sceKernelCreateMutex", "sceKernelCreateSema", "sceKernelWaitThreadEnd"):
        if required not in symbols:
            raise RuntimeError("missing native transport dependency: " + required)
    print("PASS real Vita native object dependencies (SceKernel; no std/pthread threading)")


def mutants(directory, env):
    original = (ROOT / "src/vita/vita_log.h").read_text()
    mutations = [
        ("inflight-record", "const uint64_t begin = now();\n                s.stream->write",
         "--s.producer.records;\n                const uint64_t begin = now();\n                s.stream->write", "records"),
        ("inflight-bytes", "const uint64_t begin = now();\n                s.stream->write",
         "s.producer.bytes -= slot.size + 1;\n                const uint64_t begin = now();\n                s.stream->write", "bytes"),
        ("durable-ack", "const uint64_t begin = now(); s.stream->flush();",
         "s.acknowledged.store(acknowledgement); const uint64_t begin = now(); s.stream->flush();", "durability"),
        ("key-loss", "drop(slot.key); release_credit(s, slot);", "drop(false); release_credit(s, slot);", "keys"),
        ("join-retention", 'if (rc < 0) { error(rc); status_ = "join_failed"; return false; }',
         'if (rc < 0) { error(rc); status_ = "join_failed"; s.started = false; (void)cleanup_unstarted(); return false; }', "join_failure"),
        ("producer-lock", "//64 scans x64 atomic descriptors", "if (!worker_lock(s)) { drop(key); return false; } (void)unlock(s);\n        //64 scans x64 atomic descriptors", "contention"),
        ("post-reservation-fatal", "if (s.fatal.load(std::memory_order_acquire)) { release_credit(s, slot); drop(key); return false; }",
         "// MUTANT accepts publication after worker failure", "producer_fatal_recheck"),
        ("epoch", "phase(control) == Ready && ticket(control) <= ceiling &&", "phase(control) == Ready &&", "epoch"),
        ("aba", 'hook("worker_candidate", &slot.control, candidate.index);',
         'hook("worker_candidate", &slot.control, candidate.index); expected = slot.control.load();', "aba"),
        ("postclaim-validation", "if (slot.control.load(std::memory_order_acquire) != word(ticket(candidate.control), Writing))",
         "if (false)", "claim_validation"),
        ("reserved-credit", "++s.producer.records; s.producer.bytes += size + 1;", "// MUTANT uncharged reservation", "reserved"),
        ("hf-priority", "const Candidate victim = hf.index != RecordCap ? hf : key ? key_candidate : Candidate{};",
         "const Candidate victim = key && key_candidate.index != RecordCap ? key_candidate : hf;", "records"),
        ("close-barrier", "if (!state_ || !state_->started || state_->stop.load(std::memory_order_acquire) || state_->fatal.load(std::memory_order_acquire)) {\n            drop(key);",
         "if (!state_ || !state_->started || state_->fatal.load(std::memory_order_acquire)) {\n            drop(key);", "join_failure"),
        ("request-order", 's.target.store(s.next_ticket, std::memory_order_release);\n        hook("request_target", &s.requested, size_t(s.next_request) + 1);\n        s.requested.store(++s.next_request, std::memory_order_release);',
         's.requested.store(s.next_request + 1, std::memory_order_release);\n        hook("request_target", &s.requested, size_t(s.next_request) + 1);\n        s.target.store(s.next_ticket, std::memory_order_release); ++s.next_request;', "request_ordering"),
        ("owner", "if (owner && owner != actual)", "if (false)", "owner_reentry"),
        ("ticket-wrap", "if (s.next_ticket == TicketLimit)", "if (false)", "ticket_limit"),
        ("request-wrap", "if (s.next_request == UINT32_MAX)", "if (false)", "request_limit"),
        ("fresh-failure", "if (!ok) fatal(s, -1); //Do not hide I/O failure behind the report mutex.",
         "// MUTANT hides I/O failure until report publication", "stale_report_failure"),
    ]
    for name, old, new, case in mutations:
        assert original.count(old) == 1, name
        mutant_root = directory / name
        (mutant_root / "vita").mkdir(parents=True)
        (mutant_root / "vita/vita_log.h").write_text(original.replace(old, new))
        binary = compile_host(directory, TEST, "mutant-" + name, ("-I", mutant_root), fast=True)
        result = subprocess.run([binary, case], text=True, capture_output=True, env=env, timeout=15)
        if result.returncode == 0:
            raise RuntimeError(f"survived mutant: {name}")
        print(f"PASS killed mutant {name} exit={result.returncode}")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--mutants", action="store_true")
    parser.add_argument("--no-sdk", action="store_true", help="host-only validation; parent owns coherent SDK audit")
    parser.add_argument("--repeat", type=int, default=1, help="repeat deterministic native cases to check race stability")
    args = parser.parse_args()
    print(run([sys.executable, ROOT / "tools/test_vita_log_atomic_model.py"], timeout=30).strip())
    env = dict(os.environ, ASAN_OPTIONS="detect_leaks=0:halt_on_error=1", UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1")
    with tempfile.TemporaryDirectory(prefix="pijava-vita-log-") as temporary:
        directory = Path(temporary)
        (directory / "psp2/kernel").mkdir(parents=True)
        for name in ("threadmgr.h", "error.h"):
            (directory / "psp2/kernel" / name).write_text('#include "vita/vita_log_test_support.h"\n')
        binary = compile_host(directory, TEST, "native-log-test")
        if args.repeat < 1:
            raise ValueError("--repeat must be positive")
        for iteration in range(args.repeat):
            for case in CASES:
                if iteration and case == "timeout":
                    continue  # The timeout contract is already tested once.
                output = run([binary, case], env=env, timeout=15).strip()
                if not iteration:
                    print(output)
            if args.repeat > 1:
                print(f"PASS native repetition {iteration + 1}/{args.repeat}")
        wrapper = compile_host(directory, WRAPPER, "wrapper-test")
        for mode in ("async", "reference"):
            work = directory / mode
            (work / "ux0:data/PiJava").mkdir(parents=True)
            print(run([wrapper, mode, work / "output.log"], env=env, cwd=work, timeout=15).strip())
            print("PASS production wrapper " + mode)
        vm_source = (ROOT / "src/j2mevm.cpp").read_text()
        signature = "static void log_line(const std::string& m) {"
        production_log_line = signature + vm_source.split(signature, 1)[1].split("static void log_drain()", 1)[0]
        identity = compile_host(directory, IDENTITY_WRAPPER.replace("@PRODUCTION_LOG_LINE@", production_log_line), "identity-test")
        for mode in ("identity-pressure", "identity-budget", "identity-all-key"):
            work = directory / mode
            work.mkdir()
            print(run([identity, mode, work / "output.log"], env=env, cwd=work, timeout=15).strip())
        desktop = compile_host(directory, OTHER_PLATFORMS, "desktop-test")
        print(run([desktop, directory / "desktop.log"], env=dict(env, J2ME_LOG_SYNC="0"), timeout=15).strip())
        print(run([desktop, directory / "desktop-sync.log"], env=dict(env, J2ME_LOG_SYNC="1"), timeout=15).strip())
        switch = compile_host(directory, OTHER_PLATFORMS, "switch-test", ("-DTEST_SWITCH=1",))
        print(run([switch, directory / "switch.log"], env=env, timeout=15).strip())
        if not args.no_sdk:
            syntax_sdk(directory)
        if args.mutants:
            mutants(directory, env)
    print(f"PASS {len(CASES)} native cases + wrapper/identity/Desktop/Switch" +
          (" (SDK deliberately skipped)" if args.no_sdk else " + SDK syntax/object") +
          (" + 18 killed mutants" if args.mutants else ""))


if __name__ == "__main__":
    main()
