"""Shared threaded VitaSDK stub for audio-only native-host behavior tests."""
from pathlib import Path

SDK_HEADERS = {
    "psp2/audioout.h": r"""
#pragma once
#define SCE_AUDIO_VOLUME_0DB 32768
#define SCE_AUDIO_VOLUME_FLAG_L_CH 1
#define SCE_AUDIO_VOLUME_FLAG_R_CH 2
enum SceAudioOutPortType { SCE_AUDIO_OUT_PORT_TYPE_MAIN = 0 };
enum SceAudioOutMode { SCE_AUDIO_OUT_MODE_STEREO = 1 };
enum SceAudioOutChannelFlag { FakeChannels = 3 };
int sceAudioOutOpenPort(SceAudioOutPortType, int, int, SceAudioOutMode);
int sceAudioOutSetVolume(int, SceAudioOutChannelFlag, int*);
int sceAudioOutOutput(int, const void*);
int sceAudioOutReleasePort(int);
""",
    "psp2/kernel/error.h": r"""
#pragma once
enum { SCE_KERNEL_ERROR_WAIT_TIMEOUT = int(0x80028005u) };
""",
    "psp2/kernel/threadmgr.h": r"""
#pragma once
using SceUID = int;
using SceSize = unsigned int;
using SceUInt = unsigned int;
using SceKernelThreadEntry = int (*)(SceSize, void*);
#define SCE_KERNEL_THREAD_CPU_AFFINITY_MASK_DEFAULT 0
SceUID sceKernelCreateMutex(const char*, SceUInt, int, void*);
int sceKernelDeleteMutex(SceUID);
int sceKernelLockMutex(SceUID, int, unsigned int*);
int sceKernelUnlockMutex(SceUID, int);
SceUID sceKernelCreateSema(const char*, SceUInt, int, int, void*);
int sceKernelDeleteSema(SceUID);
int sceKernelSignalSema(SceUID, int);
int sceKernelWaitSema(SceUID, int, SceUInt*);
SceUID sceKernelCreateThread(const char*, SceKernelThreadEntry, int, SceSize, SceUInt, int, const void*);
int sceKernelStartThread(SceUID, SceSize, void*);
int sceKernelWaitThreadEnd(SceUID, int*, SceUInt*);
int sceKernelDeleteThread(SceUID);
""",
}

SUPPORT = r"""
#pragma once
#include <psp2/audioout.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/error.h>
#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
namespace fake {
const std::thread::id main_thread = std::this_thread::get_id();
std::mutex registry_mutex, audio_mutex;
std::condition_variable audio_cv;
struct Semaphore { std::mutex mutex; std::condition_variable cv; int count = 0, max = 0; };
struct Thread { SceKernelThreadEntry entry = nullptr; std::thread thread; bool started = false, joined = false; };
std::map<int, std::unique_ptr<std::mutex>> mutexes;
std::map<int, std::unique_ptr<Semaphore>> semaphores;
std::map<int, std::unique_ptr<Thread>> threads;
int next_id = 1;
std::string fail_stage;
int fail_code = -101;
std::atomic<int> output_rc{0}, drain_rc{0}, join_failures{0}, signal_failures{0};
size_t opens = 0, releases = 0, entered = 0, completed = 0, drains = 0, joins = 0;
bool automatic = false, active_output = false, worker_waiting = false;
size_t permits = 0;
const int16_t* retained = nullptr;
std::vector<int16_t> retained_copy, last_pcm;
std::vector<int16_t> first_samples;
int maybe_fail(const char* stage) { return fail_stage == stage ? fail_code : 0; }
void mainOnly() { assert(std::this_thread::get_id() == main_thread); }
void checkRetained() {
    if (retained) assert(std::equal(retained_copy.begin(), retained_copy.end(), retained));
}
template<class Predicate> void waitFor(Predicate predicate) {
    std::unique_lock<std::mutex> lock(audio_mutex);
    assert(audio_cv.wait_for(lock, std::chrono::seconds(5), predicate));
}
void waitEntered(size_t n) { waitFor([=] { return entered >= n; }); }
void waitCompleted(size_t n) { waitFor([=] { return completed >= n; }); }
void waitDrained(size_t n) { waitFor([=] { return drains >= n; }); }
void waitIdle(size_t n) { waitFor([=] { return drains >= n && worker_waiting; }); }
void allow(size_t n = 1) {
    std::lock_guard<std::mutex> lock(audio_mutex); permits += n; audio_cv.notify_all();
}
void autoOutput(bool value) {
    std::lock_guard<std::mutex> lock(audio_mutex); automatic = value; audio_cv.notify_all();
}
size_t outputs() { std::lock_guard<std::mutex> lock(audio_mutex); return entered; }
size_t drainCount() { std::lock_guard<std::mutex> lock(audio_mutex); return drains; }
std::vector<int16_t> samples() { std::lock_guard<std::mutex> lock(audio_mutex); return last_pcm; }
void emptyResources() {
    std::lock_guard<std::mutex> lock(registry_mutex);
    assert(mutexes.empty() && semaphores.empty() && threads.empty());
}
void reset() {
    emptyResources();
    std::lock_guard<std::mutex> lock(audio_mutex);
    assert(!active_output && !retained);
    opens = releases = entered = completed = drains = joins = permits = 0;
    automatic = worker_waiting = false; fail_stage.clear(); output_rc = drain_rc = join_failures = signal_failures = 0;
    last_pcm.clear(); first_samples.clear();
}
// Release the blocked SDK call only after lifecycle has begun to join. This
// proves suspend/reset/shutdown fence the worker without making timing guesses.
std::thread releaseOnJoin() {
    size_t target;
    { std::lock_guard<std::mutex> lock(audio_mutex); target = joins + 1; }
    return std::thread([target] {
        waitFor([=] { return joins >= target; });
        allow();
    });
}
}
SceUID sceKernelCreateMutex(const char*, SceUInt, int initial, void*) {
    fake::mainOnly(); assert(initial == 0);
    if (int rc = fake::maybe_fail("mutex")) return rc;
    std::lock_guard<std::mutex> lock(fake::registry_mutex);
    int id = fake::next_id++; fake::mutexes[id].reset(new std::mutex); return id;
}
int sceKernelDeleteMutex(SceUID id) {
    fake::mainOnly();
    std::lock_guard<std::mutex> lock(fake::registry_mutex);
    assert(fake::threads.empty()); assert(fake::mutexes.erase(id) == 1); return 0;
}
int sceKernelLockMutex(SceUID id, int count, unsigned int*) {
    assert(count == 1); std::mutex* mutex;
    { std::lock_guard<std::mutex> lock(fake::registry_mutex); mutex = fake::mutexes.at(id).get(); }
    mutex->lock(); return 0;
}
int sceKernelUnlockMutex(SceUID id, int count) {
    assert(count == 1); std::mutex* mutex;
    { std::lock_guard<std::mutex> lock(fake::registry_mutex); mutex = fake::mutexes.at(id).get(); }
    mutex->unlock(); return 0;
}
SceUID sceKernelCreateSema(const char*, SceUInt, int initial, int maximum, void*) {
    fake::mainOnly();
    if (int rc = fake::maybe_fail("sema")) return rc;
    std::lock_guard<std::mutex> lock(fake::registry_mutex);
    int id = fake::next_id++; auto& p = fake::semaphores[id]; p.reset(new fake::Semaphore);
    p->count = initial; p->max = maximum; return id;
}
int sceKernelDeleteSema(SceUID id) {
    fake::mainOnly();
    std::lock_guard<std::mutex> lock(fake::registry_mutex);
    assert(fake::threads.empty()); assert(fake::semaphores.erase(id) == 1); return 0;
}
int sceKernelSignalSema(SceUID id, int count) {
    if (fake::signal_failures.load() > 0) { --fake::signal_failures; return -145; }
    fake::Semaphore* sema;
    { std::lock_guard<std::mutex> lock(fake::registry_mutex); sema = fake::semaphores.at(id).get(); }
    std::lock_guard<std::mutex> lock(sema->mutex);
    assert(sema->count + count <= sema->max); sema->count += count; sema->cv.notify_all(); return 0;
}
int sceKernelWaitSema(SceUID id, int count, SceUInt* timeout) {
    assert(std::this_thread::get_id() != fake::main_thread);
    fake::Semaphore* sema;
    { std::lock_guard<std::mutex> lock(fake::registry_mutex); sema = fake::semaphores.at(id).get(); }
    std::unique_lock<std::mutex> lock(sema->mutex);
    { std::lock_guard<std::mutex> audio(fake::audio_mutex); fake::worker_waiting = true; fake::audio_cv.notify_all(); }
    const bool ready = sema->cv.wait_for(lock, std::chrono::microseconds(*timeout), [&] { return sema->count >= count; });
    { std::lock_guard<std::mutex> audio(fake::audio_mutex); fake::worker_waiting = false; }
    if (!ready) return SCE_KERNEL_ERROR_WAIT_TIMEOUT;
    sema->count -= count; return 0;
}
SceUID sceKernelCreateThread(const char*, SceKernelThreadEntry entry, int priority, SceSize stack,
                            SceUInt, int affinity, const void*) {
    fake::mainOnly(); assert(priority == 0x10000100 && stack >= 16384 && affinity == 0);
    if (int rc = fake::maybe_fail("thread")) return rc;
    std::lock_guard<std::mutex> lock(fake::registry_mutex);
    int id = fake::next_id++; fake::threads[id].reset(new fake::Thread); fake::threads[id]->entry = entry; return id;
}
int sceKernelStartThread(SceUID id, SceSize size, void* arg) {
    fake::mainOnly();
    if (int rc = fake::maybe_fail("start")) return rc;
    std::lock_guard<std::mutex> lock(fake::registry_mutex);
    auto& t = *fake::threads.at(id); t.started = true;
    // Vita copies the argument bytes onto the worker stack: do not accidentally
    // pass a pointer to the startWorker() stack frame after it has returned.
    std::vector<unsigned char> args(size); std::memcpy(args.data(), arg, size);
    const auto entry = t.entry;
    t.thread = std::thread([entry, args]() mutable { (void)entry(SceSize(args.size()), args.data()); }); return 0;
}
int sceKernelWaitThreadEnd(SceUID id, int*, SceUInt*) {
    fake::mainOnly();
    { std::lock_guard<std::mutex> lock(fake::audio_mutex); ++fake::joins; fake::audio_cv.notify_all(); }
    if (fake::join_failures.load() > 0) { --fake::join_failures; return -155; }
    fake::Thread* t;
    { std::lock_guard<std::mutex> lock(fake::registry_mutex); t = fake::threads.at(id).get(); }
    assert(t->started && !t->joined); t->thread.join(); t->joined = true; return 0;
}
int sceKernelDeleteThread(SceUID id) {
    fake::mainOnly(); std::lock_guard<std::mutex> lock(fake::registry_mutex);
    auto& t = *fake::threads.at(id); assert(!t.started || t.joined);
    assert(fake::threads.erase(id) == 1); return 0;
}
int sceAudioOutOpenPort(SceAudioOutPortType kind, int frames, int rate, SceAudioOutMode mode) {
    fake::mainOnly(); assert(kind == SCE_AUDIO_OUT_PORT_TYPE_MAIN && frames == 1024 && rate == 48000);
    assert(mode == SCE_AUDIO_OUT_MODE_STEREO);
    if (int rc = fake::maybe_fail("open")) return rc;
    ++fake::opens; return 7;
}
int sceAudioOutSetVolume(int port, SceAudioOutChannelFlag flags, int* volume) {
    fake::mainOnly(); assert(port == 7 && int(flags) == 3);
    assert(volume[0] == 32768 && volume[1] == 32768); return fake::maybe_fail("volume");
}
int sceAudioOutOutput(int port, const void* data) {
    assert(std::this_thread::get_id() != fake::main_thread && port == 7);
    std::unique_lock<std::mutex> lock(fake::audio_mutex);
    fake::checkRetained();
    if (!data) {
        ++fake::drains;
        const int rc = fake::drain_rc.load();
        if (rc >= 0) { fake::retained = nullptr; fake::retained_copy.clear(); }
        fake::audio_cv.notify_all(); return rc;
    }
    assert(reinterpret_cast<uintptr_t>(data) % 64 == 0);
    const auto* samples = static_cast<const int16_t*>(data);
    const std::vector<int16_t> snapshot(samples, samples + 2048);
    ++fake::entered; fake::active_output = true; fake::audio_cv.notify_all();
    assert(fake::audio_cv.wait_for(lock, std::chrono::seconds(5), [] { return fake::automatic || fake::permits; }));
    if (!fake::automatic) --fake::permits;
    fake::checkRetained(); assert(std::equal(snapshot.begin(), snapshot.end(), samples));
    fake::last_pcm = snapshot; fake::first_samples.push_back(snapshot[0]);
    fake::retained = samples; fake::retained_copy = snapshot;
    fake::active_output = false; ++fake::completed; fake::audio_cv.notify_all();
    return fake::output_rc.load();
}
int sceAudioOutReleasePort(int port) {
    fake::mainOnly(); assert(port == 7);
    std::lock_guard<std::mutex> lock(fake::audio_mutex);
    assert(!fake::active_output);
    { std::lock_guard<std::mutex> registry(fake::registry_mutex); assert(fake::threads.empty()); }
    if (int rc = fake::maybe_fail("release")) return rc;
    ++fake::releases; fake::retained = nullptr; fake::retained_copy.clear(); return 0;
}
"""


def write_sdk(directory: Path):
    for name, text in SDK_HEADERS.items():
        path = directory / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
    (directory / "sdk_support.h").write_text(SUPPORT, encoding="utf-8")
