#ifndef J2ME_AUDIO_ENGINE_H
#define J2ME_AUDIO_ENGINE_H
#include "p7_worker.h"
// Original implementation. File semantics follow MIDI Association SMF 1.0,
// SoundFont 2.01 (.sf2), and Microsoft RIFF WAV (PCM, IMA-ADPCM, MS-ADPCM,
// A-law, u-law). No third-party synthesizer, soundfont or source is embedded.
// 48 kHz stereo: built-in 128-program GM FM/subtractive synth + filtered drum
// kit, with optional external .sf2 wavetable override.
#include "gm_synth.h"
#include "sf2_synth.h"
#include "nokia_ott236.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <limits>
#include <string>
#include <vector>

namespace j2me_audio {
class Engine {
public:
    static constexpr int SampleRate = 48000;
    static constexpr int Closed = 0, Prefetched = 300, Started = 400;
    using Decoder=bool(*)(const std::vector<uint8_t>&,const std::string&,std::vector<int16_t>&,uint32_t&,int&,std::string&);
    static constexpr size_t MaxHandles = 64, MaxVoices = 96;
private:
    Decoder decoder_=nullptr;
    static constexpr size_t MaxBytes = 8 * 1024 * 1024, MaxTotalBytes = 32 * 1024 * 1024;
    static constexpr size_t MaxEvents = 100000;
    static constexpr uint64_t MaxFrames = uint64_t(SampleRate) * 7200;
    struct Event { uint64_t at = 0; uint32_t order = 0; uint32_t tempo = 0; uint8_t status = 0, a = 0, b = 0; };
    struct Channel {
        int program = 0, volume = 100, expression = 127, pan = 64, bend = 8192;
        int bankMsb = 0, bankLsb = 0, modulation = 0, reverb = 40;
        int rpnMsb = 127, rpnLsb = 127;
        int bendRangeSemisInt = 2, bendRangeCents = 0;
        double bendRangeSemis = 2.0;
        bool sustain = false;
        double bendScale = 1.0, panLeft = 0.70431739445081454, panRight = 0.70988520753289097;
    };
    struct Voice {
        bool active = false, held = false, released = false, choked = false, useSf2 = false;
        uint8_t exclusiveClass = 0;
        int channel = 0, note = 0, velocity = 0, program = 0;
        uint64_t begin = 0, release = 0;
        double phase = 0, envelope = 0;
        uint32_t noise = 1;
        j2me_gm::VoiceState gm{};
        j2me_sf2::VoiceState sf2{};
    };
    struct Player {
        int handle = 0, state = Prefetched, volume = 100, loops = 1, remaining = 1;
        int rate = 100000, rateFraction = 0;
        uint64_t frame = 0, frames = 0; size_t cursor = 0, bytes = 0;
        bool midi = false; uint32_t pcmRate = 0; int pcmChannels = 0;
        std::vector<int16_t> pcm; std::vector<Event> events;
        std::array<Channel,16> channels{}; std::array<Voice,64> voices{};
    };
    std::array<Player,MaxHandles> players_{};
    std::array<double,2048> sine_{}; std::array<double,128> frequencies_{};
    double decayStepDrum_ = 1.0, decayStepProg16_ = 1.0, decayStepOther_ = 1.0;
    double prog16TailStep_ = 1.0, kickFreqStep_ = 1.0;
    std::deque<int> ends_; int nextHandle_ = 1; size_t totalBytes_ = 0; bool paused_ = false;
    // Compact zero-allocation Schroeder stereo reverb bus (~24 KiB) for MIDI CC 91 / SF2 gen 16.
    struct StereoReverb {
        static constexpr size_t kC0 = 1213, kC1 = 1361, kC2 = 1493, kC3 = 1619;
        static constexpr size_t kA0 = 241, kA1 = 563;
        std::array<float, kC0> c0L{}, c0R{};
        std::array<float, kC1> c1L{}, c1R{};
        std::array<float, kC2> c2L{}, c2R{};
        std::array<float, kC3> c3L{}, c3R{};
        std::array<float, kA0> a0L{}, a0R{};
        std::array<float, kA1> a1L{}, a1R{};
        float lp0L = 0, lp0R = 0, lp1L = 0, lp1R = 0, lp2L = 0, lp2R = 0, lp3L = 0, lp3R = 0;
        size_t i0 = 0, i1 = 0, i2 = 0, i3 = 0, ia0 = 0, ia1 = 0;
        bool active = false;
        void clear() noexcept {
            c0L.fill(0); c0R.fill(0); c1L.fill(0); c1R.fill(0);
            c2L.fill(0); c2R.fill(0); c3L.fill(0); c3R.fill(0);
            a0L.fill(0); a0R.fill(0); a1L.fill(0); a1R.fill(0);
            lp0L = lp0R = lp1L = lp1R = lp2L = lp2R = lp3L = lp3R = 0;
            i0 = i1 = i2 = i3 = ia0 = ia1 = 0;
            active = false;
        }
        void process(const double* inL, const double* inR, double* mixL, double* mixR, size_t n, bool hasInput) noexcept {
            if (!hasInput && !active) return;
            constexpr float kFb = 0.74f;
            constexpr float kDamp = 0.35f;
            constexpr float kWet = 0.24f;
            float peak = 0.0f;
            for (size_t i = 0; i < n; ++i) {
                const float xL = hasInput ? float(inL[i]) : 0.0f;
                const float xR = hasInput ? float(inR[i]) : 0.0f;
                // Gentle stereo cross-feed into comb bank
                const float sL = xL * 0.75f + xR * 0.25f;
                const float sR = xR * 0.75f + xL * 0.25f;

                auto comb = [&](float in, float& bufVal, float& lp) -> float {
                    const float out = bufVal;
                    lp = out * (1.0f - kDamp) + lp * kDamp;
                    bufVal = in + lp * kFb;
                    return out;
                };
                float yL = comb(sL, c0L[i0], lp0L) + comb(sL, c1L[i1], lp1L)
                         + comb(sL, c2L[i2], lp2L) + comb(sL, c3L[i3], lp3L);
                float yR = comb(sR, c0R[i0], lp0R) + comb(sR, c1R[i1], lp1R)
                         + comb(sR, c2R[i2], lp2R) + comb(sR, c3R[i3], lp3R);
                if (++i0 == kC0) i0 = 0;
                if (++i1 == kC1) i1 = 0;
                if (++i2 == kC2) i2 = 0;
                if (++i3 == kC3) i3 = 0;

                auto allpass = [](float in, float& bufVal) -> float {
                    const float d = bufVal;
                    const float out = -in + d;
                    bufVal = in + d * 0.5f;
                    return out;
                };
                yL = allpass(allpass(yL * 0.25f, a0L[ia0]), a1L[ia1]);
                yR = allpass(allpass(yR * 0.25f, a0R[ia0]), a1R[ia1]);
                if (++ia0 == kA0) ia0 = 0;
                if (++ia1 == kA1) ia1 = 0;

                const float wL = yL * kWet;
                const float wR = yR * kWet;
                mixL[i] += double(wL);
                mixR[i] += double(wR);
                const float a = std::max(std::fabs(wL), std::fabs(wR));
                if (a > peak) peak = a;
            }
            active = hasInput || (peak > 1.0e-5f);
            if (!active) clear();
        }
    };
    bool fastSynth_ = true;
    bool enhancedSynth_ = true;
    j2me_sf2::SoundFont sf2_{};
    StereoReverb reverb_{};
    bool lastLoadTolerant_ = false; // 0.2.123 P3 diagnostics only
    using LockFn = void(*)(void*);
    LockFn lockFn_ = nullptr, unlockFn_ = nullptr;
    void* lockCtx_ = nullptr;
    std::atomic<bool> pausedAtomic_{false}, hasEndsAtomic_{false};
    std::atomic<uint32_t> loadedAtomic_{0}, activeAtomic_{0};
    struct LockGuard {
        const Engine* e;
        explicit LockGuard(const Engine* eng) noexcept : e(eng) { if (e->lockFn_) e->lockFn_(e->lockCtx_); }
        ~LockGuard() noexcept { if (e->unlockFn_) e->unlockFn_(e->lockCtx_); }
        LockGuard(const LockGuard&) = delete;
        LockGuard& operator=(const LockGuard&) = delete;
    };
    void syncAtomicsLocked() noexcept {
        uint32_t ld = 0, ac = 0;
        for (const auto& p : players_) {
            if (p.handle) {
                ++ld;
                if (p.state == Started) ++ac;
            }
        }
        loadedAtomic_.store(ld, std::memory_order_release);
        activeAtomic_.store(ac, std::memory_order_release);
        pausedAtomic_.store(paused_, std::memory_order_release);
        hasEndsAtomic_.store(!ends_.empty(), std::memory_order_release);
    }
    static uint16_t be16(const uint8_t* p) { return uint16_t(uint16_t(p[0]) << 8 | p[1]); }
    static uint32_t be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
    static uint16_t le16(const uint8_t* p) { return uint16_t(p[0] | uint16_t(p[1]) << 8); }
    static uint32_t le32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
    static bool vlq(const std::vector<uint8_t>& b, size_t& p, size_t end, uint32_t& v) {
        v=0; for(int i=0;i<4;++i) { if(p>=end)return false; uint8_t x=b[p++];v=(v<<7)|(x&127);if(!(x&128))return true; } return false;
    }
    static bool fail(std::string& e,const char* s) { e=s; return false; }
    static bool parseMidiStrict(const std::vector<uint8_t>& b, Player& p, std::string& e) {
        if(b.size()<14)return fail(e,"truncated MIDI header");
        uint32_t h=be32(&b[4]); if(h<6||h>b.size()-8)return fail(e,"invalid MIDI header length");
        unsigned format=be16(&b[8]),tracks=be16(&b[10]),division=be16(&b[12]);
        if(format>1||!tracks||tracks>64||(format==0&&tracks!=1))return fail(e,"unsupported MIDI format or track count");
        if(division&0x8000)return fail(e,"SMPTE MIDI division is unsupported");
        if(!division)return fail(e,"zero MIDI division");
        size_t pos=8+h;uint32_t order=0;uint64_t finalTick=0;
        for(unsigned t=0;t<tracks;++t) {
            if(pos>b.size()||b.size()-pos<8||std::memcmp(&b[pos],"MTrk",4))return fail(e,"missing MIDI track");
            uint32_t len=be32(&b[pos+4]);pos+=8;if(len>b.size()-pos)return fail(e,"truncated MIDI track");
            size_t end=pos+len;uint64_t tick=0;uint8_t running=0;bool ended=false;
            while(pos<end) {
                if(p.events.size()>=MaxEvents||order>=MaxEvents*4)return fail(e,"MIDI event limit exceeded");
                uint32_t delta=0;if(!vlq(b,pos,end,delta))return fail(e,"invalid MIDI delta");
                tick+=delta;if(tick>uint64_t(division)*7200*1000)return fail(e,"MIDI tick limit exceeded");
                if(pos>=end)return fail(e,"truncated MIDI event");
                uint8_t status=b[pos];if(status&128) {++pos;if(status<0xf0)running=status;else running=0;} else {if(!running)return fail(e,"invalid MIDI running status");status=running;}
                Event event;event.at=tick;event.order=order++;
                if(status==0xff) {
                    if(pos>=end)return fail(e,"truncated MIDI meta event");
                    uint8_t kind=b[pos++];uint32_t n;
                    if(!vlq(b,pos,end,n)||n>end-pos)return fail(e,"invalid MIDI meta length");
                    if(kind==0x51) {if(n!=3)return fail(e,"invalid MIDI tempo length");event.tempo=uint32_t(b[pos])<<16|uint32_t(b[pos+1])<<8|b[pos+2];if(!event.tempo)return fail(e,"zero MIDI tempo");p.events.push_back(event);}
                    if(kind==0x2f) {if(n)return fail(e,"invalid MIDI end-of-track");ended=true;pos+=n;if(pos!=end)return fail(e,"bytes after MIDI end-of-track");break;}
                    pos+=n;
                } else if(status==0xf0||status==0xf7) {
                    uint32_t n;if(!vlq(b,pos,end,n)||n>end-pos)return fail(e,"invalid MIDI sysex length");pos+=n;
                } else if(status>=0x80&&status<0xf0) {
                    unsigned kind=status&0xf0;size_t n=(kind==0xc0||kind==0xd0)?1:2;
                    if(n>end-pos)return fail(e,"truncated MIDI channel event");
                    for(size_t i=0;i<n;++i)if(b[pos+i]&128)return fail(e,"invalid MIDI data byte");
                    event.status=status;event.a=b[pos++];if(n==2)event.b=b[pos++];p.events.push_back(event);
                } else return fail(e,"unsupported MIDI system event");
            }
            if(!ended)return fail(e,"MIDI track has no end-of-track");
            finalTick=std::max(finalTick,tick);pos=end;
        }
        if(pos!=b.size())return fail(e,"trailing MIDI chunks are unsupported");
        Event ending;ending.at=finalTick;ending.order=order++;p.events.push_back(ending);
        std::stable_sort(p.events.begin(),p.events.end(),[](const Event& a,const Event& b){return a.at<b.at||(a.at==b.at&&a.order<b.order);});
        uint64_t tick=0;uint32_t tempo=500000;long double elapsed=0;
        for(auto& ev:p.events) {elapsed+=static_cast<long double>(ev.at-tick)*tempo/division;tick=ev.at;long double frames=elapsed*SampleRate/1000000;
            if(frames>MaxFrames)return fail(e,"MIDI duration limit exceeded");
            ev.at=uint64_t(frames+0.5L);if(ev.tempo)tempo=ev.tempo;}
        p.frames=p.events.empty()?0:p.events.back().at;
        if(!p.frames)return fail(e,"empty MIDI duration");
        p.midi=true;return true;
    }
    // 0.2.123 P3: one MTrk chunk's events, under strict SMF event rules.
    static bool parseMidiTrack(const std::vector<uint8_t>& b,size_t pos,size_t end,unsigned division,uint32_t& order,
                               std::vector<Event>& events,uint64_t& lastTick,std::string& e) {
        uint64_t tick=0;uint8_t running=0;bool ended=false;
        while(pos<end) {
            if(events.size()>=MaxEvents||order>=MaxEvents*4)return fail(e,"MIDI event limit exceeded");
            uint32_t delta=0;if(!vlq(b,pos,end,delta))return fail(e,"invalid MIDI delta");
            tick+=delta;if(tick>uint64_t(division)*7200*1000)return fail(e,"MIDI tick limit exceeded");
            if(pos>=end)return fail(e,"truncated MIDI event");
            uint8_t status=b[pos];if(status&128) {++pos;if(status<0xf0)running=status;else running=0;} else {if(!running)return fail(e,"invalid MIDI running status");status=running;}
            Event event;event.at=tick;event.order=order++;
            if(status==0xff) {
                if(pos>=end)return fail(e,"truncated MIDI meta event");
                uint8_t kind=b[pos++];uint32_t n;
                if(!vlq(b,pos,end,n)||n>end-pos)return fail(e,"invalid MIDI meta length");
                if(kind==0x51) {if(n!=3)return fail(e,"invalid MIDI tempo length");event.tempo=uint32_t(b[pos])<<16|uint32_t(b[pos+1])<<8|b[pos+2];if(!event.tempo)return fail(e,"zero MIDI tempo");events.push_back(event);}
                if(kind==0x2f) {if(n)return fail(e,"invalid MIDI end-of-track");ended=true;pos+=n;if(pos!=end)return fail(e,"bytes after MIDI end-of-track");break;}
                pos+=n;
            } else if(status==0xf0||status==0xf7) {
                uint32_t n;if(!vlq(b,pos,end,n)||n>end-pos)return fail(e,"invalid MIDI sysex length");pos+=n;
            } else if(status>=0x80&&status<0xf0) {
                unsigned kind=status&0xf0;size_t n=(kind==0xc0||kind==0xd0)?1:2;
                if(n>end-pos)return fail(e,"truncated MIDI channel event");
                for(size_t i=0;i<n;++i)if(b[pos+i]&128)return fail(e,"invalid MIDI data byte");
                event.status=status;event.a=b[pos++];if(n==2)event.b=b[pos++];events.push_back(event);
            } else return fail(e,"unsupported MIDI system event");
        }
        if(!ended)return fail(e,"MIDI track has no end-of-track");
        lastTick=tick;return true;
    }
    // Tolerant SMF chunk walk, reached ONLY after parseMidiStrict rejected the file:
    // skips alien non-MTrk chunks, merges valid extra MTrk chunks, ignores trailing partial chunk.
    static bool parseMidiTolerant(const std::vector<uint8_t>& b, Player& p, std::string& e) {
        if(b.size()<14)return fail(e,"truncated MIDI header");
        uint32_t h=be32(&b[4]); if(h<6||h>b.size()-8)return fail(e,"invalid MIDI header length");
        unsigned format=be16(&b[8]),tracks=be16(&b[10]),division=be16(&b[12]);
        if(format>1||!tracks||tracks>64||(format==0&&tracks!=1))return fail(e,"unsupported MIDI format or track count");
        if(division&0x8000)return fail(e,"SMPTE MIDI division is unsupported");
        if(!division)return fail(e,"zero MIDI division");
        size_t pos=8+h;uint32_t order=0;uint64_t finalTick=0;unsigned declared=0,merged=0;
        while(pos<b.size()) {
            if(b.size()-pos<8) {if(declared<tracks)return fail(e,"missing MIDI track");break;}
            const bool mtrk=!std::memcmp(&b[pos],"MTrk",4);
            uint32_t len=be32(&b[pos+4]);pos+=8;
            if(len>b.size()-pos) {if(declared<tracks)return fail(e,"truncated MIDI track");break;}
            const size_t end=pos+len;
            if(!mtrk){pos=end;continue;}
            if(declared<tracks) {
                uint64_t last=0;if(!parseMidiTrack(b,pos,end,division,order,p.events,last,e))return false;
                finalTick=std::max(finalTick,last);++declared;
            } else if(declared+merged<64) {
                std::vector<Event> extra;uint32_t extraOrder=order;uint64_t last=0;std::string ignored;
                if(parseMidiTrack(b,pos,end,division,extraOrder,extra,last,ignored)&&p.events.size()+extra.size()<=MaxEvents) {
                    p.events.insert(p.events.end(),extra.begin(),extra.end());order=extraOrder;
                    finalTick=std::max(finalTick,last);++merged;
                }
            }
            pos=end;
        }
        if(declared<tracks)return fail(e,"missing MIDI track");
        Event ending;ending.at=finalTick;ending.order=order++;p.events.push_back(ending);
        std::stable_sort(p.events.begin(),p.events.end(),[](const Event& a,const Event& b){return a.at<b.at||(a.at==b.at&&a.order<b.order);});
        uint64_t tick=0;uint32_t tempo=500000;long double elapsed=0;
        for(auto& ev:p.events) {elapsed+=static_cast<long double>(ev.at-tick)*tempo/division;tick=ev.at;long double frames=elapsed*SampleRate/1000000;
            if(frames>MaxFrames)return fail(e,"MIDI duration limit exceeded");
            ev.at=uint64_t(frames+0.5L);if(ev.tempo)tempo=ev.tempo;}
        p.frames=p.events.empty()?0:p.events.back().at;
        if(!p.frames)return fail(e,"empty MIDI duration");
        p.midi=true;return true;
    }
    static bool parseMidi(const std::vector<uint8_t>& b, Player& p, std::string& e, bool* tolerant=nullptr) {
        if(tolerant)*tolerant=false;
        if(parseMidiStrict(b,p,e))return true;
        Player relaxed;std::string relaxedError;
        if(!parseMidiTolerant(b,relaxed,relaxedError))return false;
        p.events=std::move(relaxed.events);p.frames=relaxed.frames;p.midi=true;
        e.clear();if(tolerant)*tolerant=true;return true;
    }
    static int16_t decodeAlaw(uint8_t v) noexcept {
        v ^= 0x55u;
        int t = int(v & 0x0Fu) << 4;
        const int seg = int((v & 0x70u) >> 4);
        if (seg == 0) t += 8;
        else if (seg == 1) t += 0x108;
        else t = (t + 0x108) << (seg - 1);
        return int16_t((v & 0x80u) ? t : -t);
    }
    static int16_t decodeUlaw(uint8_t v) noexcept {
        v = uint8_t(~v);
        int t = (int(v & 0x0Fu) << 3) + 0x84;
        t <<= int((v & 0x70u) >> 4);
        return int16_t((v & 0x80u) ? (0x84 - t) : (t - 0x84));
    }
    static bool decodeImaAdpcm(const uint8_t* src, size_t len, uint16_t channels, uint16_t align, std::vector<int16_t>& out, std::string& e) {
        static constexpr int kIndexTab[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};
        static constexpr int kStepTab[89] = {
            7,8,9,10,11,12,13,14,16,17,19,21,23,25,28,31,34,37,41,45,50,55,60,66,73,80,88,97,107,118,
            130,143,157,173,190,209,230,253,279,307,337,371,408,449,494,544,598,658,724,796,876,963,
            1060,1166,1282,1411,1552,1707,1878,2066,2272,2499,2749,3024,3327,3660,4026,4428,4871,5358,
            5894,6484,7132,7845,8630,9493,10442,11487,12635,13899,15289,16818,18500,20350,22385,24623,
            27086,29794,32767
        };
        const size_t headerBytes = size_t(channels) * 4u;
        if (align < headerBytes || ((align - headerBytes) % (size_t(channels) * 4u)) != 0)
            return fail(e, "invalid IMA-ADPCM block align");
        const size_t blocks = len / align;
        if (!blocks) return fail(e, "empty IMA-ADPCM WAV data");
        const size_t samplesPerBlock = 1u + ((size_t(align) - headerBytes) / size_t(channels)) * 2u;
        const size_t totalSamples = blocks * samplesPerBlock * size_t(channels);
        if (totalSamples == 0 || totalSamples > MaxTotalBytes / sizeof(int16_t))
            return fail(e, "IMA-ADPCM WAV size limit exceeded");
        out.clear();
        out.reserve(totalSamples);
        auto stepNibble = [&](int& pred, int& idx, int nib) -> int16_t {
            const int step = kStepTab[idx];
            int diff = step >> 3;
            if (nib & 1) diff += step >> 2;
            if (nib & 2) diff += step >> 1;
            if (nib & 4) diff += step;
            pred += (nib & 8) ? -diff : diff;
            pred = std::max(-32768, std::min(32767, pred));
            idx = std::max(0, std::min(88, idx + kIndexTab[nib & 15]));
            return int16_t(pred);
        };
        for (size_t blk = 0; blk < blocks; ++blk) {
            const uint8_t* p = src + blk * align;
            int pred[2]{0, 0}, idx[2]{0, 0};
            for (int c = 0; c < channels; ++c) {
                const uint16_t raw = le16(p + c * 4);
                pred[c] = raw <= 32767u ? int(raw) : int(raw) - 65536;
                idx[c] = std::max(0, std::min(88, int(p[c * 4 + 2])));
                out.push_back(int16_t(pred[c]));
            }
            size_t pos = headerBytes;
            if (channels == 1) {
                while (pos < align) {
                    const uint8_t byte = p[pos++];
                    out.push_back(stepNibble(pred[0], idx[0], byte & 0x0Fu));
                    out.push_back(stepNibble(pred[0], idx[0], byte >> 4));
                }
            } else {
                while (pos + 8u <= align) {
                    int16_t ch0[8], ch1[8];
                    for (int k = 0; k < 4; ++k) {
                        const uint8_t b0 = p[pos + size_t(k)];
                        const uint8_t b1 = p[pos + 4u + size_t(k)];
                        ch0[k * 2] = stepNibble(pred[0], idx[0], b0 & 0x0Fu);
                        ch0[k * 2 + 1] = stepNibble(pred[0], idx[0], b0 >> 4);
                        ch1[k * 2] = stepNibble(pred[1], idx[1], b1 & 0x0Fu);
                        ch1[k * 2 + 1] = stepNibble(pred[1], idx[1], b1 >> 4);
                    }
                    for (int k = 0; k < 8; ++k) { out.push_back(ch0[k]); out.push_back(ch1[k]); }
                    pos += 8u;
                }
            }
        }
        return !out.empty();
    }
    static bool decodeMsAdpcm(const uint8_t* src, size_t len, uint16_t channels, uint16_t align,
                              const std::vector<std::pair<int,int>>& coefs, std::vector<int16_t>& out, std::string& e) {
        static constexpr int kAdapt[16] = {230,230,230,230,307,409,512,614,768,614,512,409,307,230,230,230};
        const size_t headerBytes = size_t(channels) * 7u;
        if (align < headerBytes || coefs.empty()) return fail(e, "invalid MS-ADPCM parameters");
        const size_t blocks = len / align;
        if (!blocks) return fail(e, "empty MS-ADPCM WAV data");
        const size_t nibbleBytes = align - headerBytes;
        const size_t samplesPerBlock = 2u + (nibbleBytes * 2u) / size_t(channels);
        const size_t totalSamples = blocks * samplesPerBlock * size_t(channels);
        if (totalSamples == 0 || totalSamples > MaxTotalBytes / sizeof(int16_t))
            return fail(e, "MS-ADPCM WAV size limit exceeded");
        out.clear();
        out.reserve(totalSamples);
        auto s16 = [](const uint8_t* ptr) -> int {
            const uint16_t v = le16(ptr);
            return v <= 32767u ? int(v) : int(v) - 65536;
        };
        for (size_t blk = 0; blk < blocks; ++blk) {
            const uint8_t* p = src + blk * align;
            int c1[2]{0, 0}, c2[2]{0, 0}, delta[2]{16, 16}, samp1[2]{0, 0}, samp2[2]{0, 0};
            size_t pos = 0;
            for (int c = 0; c < channels; ++c) {
                const size_t pi = std::min<size_t>(p[pos++], coefs.size() - 1u);
                c1[c] = coefs[pi].first; c2[c] = coefs[pi].second;
            }
            for (int c = 0; c < channels; ++c) { delta[c] = std::max(16, s16(p + pos)); pos += 2; }
            for (int c = 0; c < channels; ++c) { samp1[c] = s16(p + pos); pos += 2; }
            for (int c = 0; c < channels; ++c) { samp2[c] = s16(p + pos); pos += 2; }
            for (int c = 0; c < channels; ++c) out.push_back(int16_t(samp2[c]));
            for (int c = 0; c < channels; ++c) out.push_back(int16_t(samp1[c]));
            int ch = 0;
            while (pos < align) {
                const uint8_t byte = p[pos++];
                const int nibs[2] = {int(byte >> 4), int(byte & 0x0Fu)};
                for (int k = 0; k < 2; ++k) {
                    const int nib = nibs[k];
                    const int snib = (nib & 8) ? (nib - 16) : nib;
                    int pred = ((samp1[ch] * c1[ch]) + (samp2[ch] * c2[ch])) / 256;
                    pred += snib * delta[ch];
                    pred = std::max(-32768, std::min(32767, pred));
                    samp2[ch] = samp1[ch];
                    samp1[ch] = pred;
                    delta[ch] = std::max(16, (delta[ch] * kAdapt[nib]) / 256);
                    out.push_back(int16_t(pred));
                    if (channels == 2) ch ^= 1;
                }
            }
        }
        return !out.empty();
    }
    static bool parseWav(const std::vector<uint8_t>& b, Player& p, std::string& e) {
        if(b.size()<12||std::memcmp(&b[8],"WAVE",4))return fail(e,"invalid WAV header");
        uint32_t riff=le32(&b[4]);if(riff<4||uint64_t(riff)+8>b.size())return fail(e,"truncated WAV RIFF");
        size_t end=size_t(riff)+8,pos=12,data=0,length=0;
        uint16_t formatTag=0,channels=0,bits=0,align=0;uint32_t rate=0;
        bool fmt=false,hasData=false;
        std::vector<std::pair<int,int>> msCoefs = {{256,0},{512,-256},{0,0},{192,64},{240,0},{460,-208},{392,-232}};
        while(pos<end) {
            if(end-pos<8)return fail(e,"truncated WAV chunk");
            uint32_t n=le32(&b[pos+4]);size_t payload=pos+8;if(n>end-payload)return fail(e,"truncated WAV chunk payload");
            if(!std::memcmp(&b[pos],"fmt ",4)) {
                if(fmt||n<16)return fail(e,"invalid WAV format chunk");
                formatTag=le16(&b[payload]);
                channels=le16(&b[payload+2]);rate=le32(&b[payload+4]);align=le16(&b[payload+12]);bits=le16(&b[payload+14]);
                // Unwrap WAVE_FORMAT_EXTENSIBLE when SubFormat GUID is PCM / A-law / u-law.
                if(formatTag==0xFFFEu&&n>=40) {
                    static constexpr uint8_t kGuidTail[14]={0x00,0x00,0x10,0x00,0x80,0x00,0x00,0xAA,0x00,0x38,0x9B,0x71};
                    if(!std::memcmp(&b[payload+26],kGuidTail,12)) formatTag=le16(&b[payload+24]);
                }
                if((channels!=1&&channels!=2)||rate<1000||rate>192000)return fail(e,"invalid WAV PCM parameters");
                if(formatTag==1) {
                    if((bits!=8&&bits!=16&&bits!=24)||align!=channels*(bits/8))return fail(e,"invalid WAV PCM parameters");
                } else if(formatTag==6||formatTag==7) {
                    if(bits!=8||align!=channels)return fail(e,"invalid WAV companded parameters");
                } else if(formatTag==0x0011u) {
                    if(bits!=4||align<channels*4)return fail(e,"invalid IMA-ADPCM WAV parameters");
                } else if(formatTag==0x0002u) {
                    if(bits!=4||align<channels*7)return fail(e,"invalid MS-ADPCM WAV parameters");
                    if(n>=22) {
                        const uint16_t numCoef=le16(&b[payload+20]);
                        if(numCoef>=7&&numCoef<=32&&size_t(22)+size_t(numCoef)*4u<=size_t(n)) {
                            msCoefs.clear();msCoefs.reserve(numCoef);
                            for(uint16_t ci=0;ci<numCoef;++ci) {
                                const uint16_t r1=le16(&b[payload+22+ci*4]);
                                const uint16_t r2=le16(&b[payload+24+ci*4]);
                                msCoefs.emplace_back(r1<=32767u?int(r1):int(r1)-65536, r2<=32767u?int(r2):int(r2)-65536);
                            }
                        }
                    }
                } else {
                    return fail(e,"only PCM WAV is supported");
                }
                fmt=true;
            }
            if(!std::memcmp(&b[pos],"data",4)) {if(hasData)return fail(e,"multiple WAV data chunks are unsupported");data=payload;length=n;hasData=true;}
            size_t padded=size_t(n)+(n&1);
            // Some shipped PCM8 assets omit only the final data-chunk pad byte.
            // Accept exactly that bounded RIFF-end case, never a truncated payload
            // or an unpadded intermediate/metadata chunk.
            if(padded>end-payload){
                if((n&1)&&size_t(n)==end-payload&&!std::memcmp(&b[pos],"data",4))padded=n;
                else return fail(e,"missing WAV chunk padding");
            }
            pos=payload+padded;
        }
        if(!fmt||!hasData||!length)return fail(e,"missing or incomplete WAV PCM data");
        if(formatTag==1) {
            if(length%align)return fail(e,"missing or incomplete WAV PCM data");
            const size_t bytesPerSample = bits / 8u;
            const size_t totalSamples = length / bytesPerSample;
            if(totalSamples > MaxTotalBytes / sizeof(int16_t)) return fail(e,"WAV duration limit exceeded");
            p.pcm.resize(totalSamples);
            if(bits==8) {
                for(size_t i=0;i<totalSamples;++i) p.pcm[i]=int16_t((int(b[data+i])-128)*256);
            } else if(bits==16) {
                for(size_t i=0;i<totalSamples;++i) {uint16_t v=le16(&b[data+i*2]);p.pcm[i]=int16_t(v<=32767?int(v):int(v)-65536);}
            } else {
                for(size_t i=0;i<totalSamples;++i) {
                    const uint8_t* q=&b[data+i*3];
                    uint32_t uv=uint32_t(q[0])|(uint32_t(q[1])<<8)|(uint32_t(q[2])<<16);
                    if(uv&0x800000u)uv|=0xFF000000u;
                    p.pcm[i]=int16_t(static_cast<int32_t>(uv)>>8);
                }
            }
        } else if(formatTag==6||formatTag==7) {
            if(length%align)return fail(e,"missing or incomplete WAV PCM data");
            if(length > MaxTotalBytes / sizeof(int16_t)) return fail(e,"WAV duration limit exceeded");
            p.pcm.resize(length);
            if(formatTag==6) for(size_t i=0;i<length;++i) p.pcm[i]=decodeAlaw(b[data+i]);
            else for(size_t i=0;i<length;++i) p.pcm[i]=decodeUlaw(b[data+i]);
        } else if(formatTag==0x0011u) {
            if(!decodeImaAdpcm(&b[data],length,channels,align,p.pcm,e)) return false;
        } else if(formatTag==0x0002u) {
            if(!decodeMsAdpcm(&b[data],length,channels,align,msCoefs,p.pcm,e)) return false;
        }
        p.pcmRate=rate;p.pcmChannels=channels;
        const size_t sampleFrames = p.pcm.size() / size_t(channels);
        p.frames=(uint64_t(sampleFrames)*SampleRate+rate-1)/rate;
        if(!p.frames||p.frames>MaxFrames)return fail(e,"WAV duration limit exceeded");
        return true;
    }
    Player* player(int h) {for(auto& p:players_)if(p.handle==h&&h>0)return &p;return nullptr;}
    const Player* player(int h) const {for(const auto& p:players_)if(p.handle==h&&h>0)return &p;return nullptr;}
    void clearEnd(int h) {ends_.erase(std::remove(ends_.begin(),ends_.end(),h),ends_.end());}
    static void rewind(Player& p) {p.frame=0;p.rateFraction=0;p.cursor=0;p.channels={};p.voices={};}
    static void releaseVoice(Voice& v,uint64_t at) {if(!v.released){v.released=true;v.release=at;}v.held=false;}
    size_t activeVoices() const {size_t n=0;for(const auto& p:players_)for(const auto& v:p.voices)n+=v.active;return n;}
    static void updateBendScale(Channel& ch) noexcept {
        const double semis = (double(ch.bend - 8192) / 8192.0) * ch.bendRangeSemis;
        ch.bendScale = std::pow(2.0, semis / 12.0);
    }
    Voice* allocateVoice(Player& p) noexcept {
        for (auto& v : p.voices) if (!v.active) return &v;
        // Prefer stealing an already-released/choked voice (quietest/oldest first)
        // before stealing an active foreground note.
        Voice* bestRel = nullptr;
        for (auto& v : p.voices) {
            if (v.active && (v.released || v.choked)) {
                if (!bestRel || v.release < bestRel->release) bestRel = &v;
            }
        }
        if (bestRel) return bestRel;
        Voice* oldest = nullptr;
        for (auto& v : p.voices) if (v.active && (!oldest || v.begin < oldest->begin)) oldest = &v;
        return oldest;
    }
    void dispatch(Player& p,const Event& ev) {
        if(!ev.status)return;
        int c=ev.status&15,kind=ev.status&0xf0;auto& ch=p.channels[size_t(c)];
        if(kind==0xc0)ch.program=ev.a;
        else if(kind==0xe0){ch.bend=ev.a|(int(ev.b)<<7);updateBendScale(ch);}
        else if(kind==0xb0) {
            if(ev.a==0)ch.bankMsb=ev.b;
            else if(ev.a==32)ch.bankLsb=ev.b;
            else if(ev.a==1)ch.modulation=ev.b;
            else if(ev.a==91)ch.reverb=ev.b;
            else if(ev.a==7)ch.volume=ev.b;
            else if(ev.a==11)ch.expression=ev.b;
            else if(ev.a==10){ch.pan=ev.b;ch.panLeft=std::sqrt(1-ev.b/127.0);ch.panRight=std::sqrt(ev.b/127.0);}
            else if(ev.a==101)ch.rpnMsb=ev.b;
            else if(ev.a==100)ch.rpnLsb=ev.b;
            else if(ev.a==99||ev.a==98){ch.rpnMsb=127;ch.rpnLsb=127;}
            else if(ev.a==6){
                if(ch.rpnMsb==0&&ch.rpnLsb==0){
                    ch.bendRangeSemisInt=ev.b;
                    ch.bendRangeSemis=std::max(0.0,std::min(48.0,double(ch.bendRangeSemisInt)+double(ch.bendRangeCents)/100.0));
                    updateBendScale(ch);
                }
            } else if(ev.a==38){
                if(ch.rpnMsb==0&&ch.rpnLsb==0){
                    ch.bendRangeCents=ev.b;
                    ch.bendRangeSemis=std::max(0.0,std::min(48.0,double(ch.bendRangeSemisInt)+double(ch.bendRangeCents)/100.0));
                    updateBendScale(ch);
                }
            }
            else if(ev.a==64){bool held=ch.sustain;ch.sustain=ev.b>=64;if(held&&!ch.sustain)for(auto& v:p.voices)if(v.active&&v.channel==c&&v.held)releaseVoice(v,ev.at);}
            else if(ev.a==120){for(auto& v:p.voices)if(v.channel==c)v.active=false;}
            else if(ev.a==123){for(auto& v:p.voices)if(v.active&&v.channel==c){if(ch.sustain)v.held=true;else releaseVoice(v,ev.at);}}
            else if(ev.a==121){
                ch.volume=100;ch.expression=127;ch.pan=64;ch.bend=8192;ch.modulation=0;ch.reverb=40;
                ch.rpnMsb=127;ch.rpnLsb=127;ch.bendRangeSemisInt=2;ch.bendRangeCents=0;ch.bendRangeSemis=2.0;
                ch.bendScale=1;ch.panLeft=0.70431739445081454;ch.panRight=0.70988520753289097;ch.sustain=false;
                for(auto& v:p.voices)if(v.active&&v.channel==c&&v.held)releaseVoice(v,ev.at);
            }
        } else if(kind==0x80||(kind==0x90&&!ev.b)) {
            for(auto& v:p.voices) {
                if(!v.active||v.channel!=c||v.note!=ev.a||v.released||v.held) continue;
                // GM Channel 10 (index 9) percussion is one-shot (except looped SF2 zones).
                if(enhancedSynth_&&c==9&&(!v.useSf2||!v.sf2.zone||v.sf2.zone->sampleMode==0)) continue;
                if(ch.sustain) v.held=true; else releaseVoice(v,ev.at);
                // Release all layered SF2 zones of this note (or single GM voice).
                if(!v.useSf2) break;
            }
        } else if(kind==0x90) {
            // Reap voices that have already finished release / max drum lifetime.
            for(auto& v:p.voices) {
                if(!v.active) continue;
                if(v.useSf2) { if(v.sf2.stage>=6) v.active=false; }
                else if(!enhancedSynth_) {
                    if((v.released&&ev.at>=v.release&&ev.at-v.release>=3840)||(v.channel==9&&ev.at>=v.begin&&ev.at-v.begin>SampleRate)) v.active=false;
                }
            }
            // Gently dampen re-triggered identical (channel, note) to prevent phase stacking/clipping.
            if(enhancedSynth_) {
                for(auto& v:p.voices) {
                    if(v.active&&v.channel==c&&v.note==ev.a&&!v.released) {
                        releaseVoice(v,ev.at);
                        if(c==9) v.choked=true;
                    }
                }
            }
            // SoundFont 2 playback path when a valid .sf2 is loaded and enhancedSynth_ is enabled.
            if(enhancedSynth_&&sf2_.loaded()) {
                const j2me_sf2::ResolvedZone* zones[j2me_sf2::kMaxZonesPerNote]{};
                const int bank=(c==9)?128:ch.bankMsb;
                const size_t nZones=sf2_.matchZones(bank,ch.program,ev.a,ev.b,zones);
                if(nZones>0) {
                    for(size_t zi=0;zi<nZones;++zi) {
                        const j2me_sf2::ResolvedZone& z=*zones[zi];
                        if(z.exclusiveClass!=0) {
                            for(auto& v:p.voices) {
                                if(v.active&&v.channel==c&&v.exclusiveClass==z.exclusiveClass&&!v.choked) {
                                    releaseVoice(v,ev.at); v.choked=true;
                                }
                            }
                        }
                        Voice* chosen=allocateVoice(p);
                        if(!chosen) break;
                        *chosen=Voice{};
                        chosen->active=true;chosen->useSf2=true;chosen->exclusiveClass=z.exclusiveClass;
                        chosen->channel=c;chosen->note=ev.a;
                        chosen->velocity=z.velOverride>=0?int(z.velOverride):int(ev.b);
                        chosen->program=ch.program;chosen->begin=ev.at;
                        sf2_.initVoice(chosen->sf2,z,ev.a,chosen->velocity);
                    }
                    return;
                }
            }
            // Built-in GM FM/subtractive synth (or legacy fallback): apply GM drum choke groups.
            const uint8_t chokeGrp=(enhancedSynth_&&c==9)?j2me_gm::drumChokeGroup(ev.a):0;
            if(chokeGrp!=0) {
                for(auto& v:p.voices) {
                    if(v.active&&v.channel==9&&v.exclusiveClass==chokeGrp&&!v.choked) {
                        releaseVoice(v,ev.at); v.choked=true;
                    }
                }
            }
            Voice* chosen=nullptr;
            if(activeVoices()<MaxVoices) {
                for(auto& v:p.voices)if(!v.active){chosen=&v;break;}
            }
            if(!chosen) chosen=allocateVoice(p);
            if(!chosen) return;
            *chosen=Voice{};
            chosen->active=true;chosen->channel=c;chosen->note=ev.a;chosen->velocity=ev.b;
            chosen->program=ch.program;chosen->begin=ev.at;chosen->exclusiveClass=chokeGrp;
            chosen->noise=uint32_t(ev.at)^uint32_t(ev.a*31337+1);
            chosen->gm.noise=chosen->noise?chosen->noise:1u;
        }
    }
    double sine(double phase) const {return sine_[size_t(phase*2048)&2047];}
    double voiceSample(Player& p,Voice& v) {
        const auto& ch=p.channels[size_t(v.channel)];double age=double(p.frame-v.begin)/SampleRate;
        bool drum=v.channel==9;double attack=std::min(1.0,age*200.0);double sustain=0.65;double decay=std::exp(-age*(drum?15.0:(v.program<16?2.0:0.25)));
        double env=attack*(sustain+(1-sustain)*decay);if(v.program<16)env*=std::exp(-age*0.8);
        if(drum)env=attack*decay;
        if(v.released) {double r=double(p.frame-v.release)/SampleRate;if(r>=0.08){v.active=false;return 0;}env*=1-r/0.08;}
        if(drum&&age>1){v.active=false;return 0;}
        double freq=frequencies_[size_t(v.note)]*ch.bendScale;
        double wave=0;
        if(drum) {v.noise^=v.noise<<13;v.noise^=v.noise>>17;v.noise^=v.noise<<5;double noise=double(int32_t(v.noise))/2147483648.0;
            if(v.note==35||v.note==36){freq=55+80*std::exp(-age*30);wave=sine(v.phase);}
            else if(v.note>=41&&v.note<=50&&v.note!=42&&v.note!=44&&v.note!=46){freq=80+(v.note-41)*12;wave=0.8*sine(v.phase)+0.2*noise;}
            else {wave=(v.note==38||v.note==40)?0.75*noise+0.25*sine(v.phase):noise;}
        } else {
            int family=v.program/8;double fundamental=sine(v.phase),h2=sine(v.phase*2),h3=sine(v.phase*3),h4=sine(v.phase*4);
            switch(family) {case 0:wave=.65*fundamental+.23*h2+.12*h3;break;case 1:wave=.8*fundamental+.2*h4;break;case 2:wave=.55*fundamental+.25*h2+.2*h4;break;
                case 3:case 4:wave=.65*fundamental+.2*h2+.15*h3;break;case 5:case 6:case 7:wave=.6*fundamental+.25*h2+.15*h3;break;
                case 8:wave=.7*fundamental+.3*h3;break;case 9:wave=fundamental;break;case 10:wave=.55*fundamental+.3*h2+.15*h4;break;default:wave=.8*fundamental+.2*h2;break;}
        }
        v.phase+=freq/SampleRate;v.phase-=std::floor(v.phase);v.envelope=env;
        return wave*env*(v.velocity/127.0)*(ch.volume/127.0)*(ch.expression/127.0)*0.18;
    }
    void seekInternal(Player& p,uint64_t at) {
        rewind(p);p.frame=std::min(at,p.frames);
        if(p.midi) {
            while(p.cursor<p.events.size()&&p.events[p.cursor].at<=p.frame)dispatch(p,p.events[p.cursor++]);
            for(auto& v:p.voices) {
                if(!v.active) continue;
                const uint64_t ageFrames = p.frame >= v.begin ? (p.frame - v.begin) : 0;
                const double age = double(ageFrames) / SampleRate;
                if(enhancedSynth_) {
                    if(v.useSf2) {
                        if(v.released || v.choked) v.active = false;
                        else if(ageFrames > 0) {
                            const auto& ch = p.channels[size_t(v.channel)];
                            if(!sf2_.renderVoice(v.sf2, false, false, float(ch.bendScale), float(ch.modulation) / 127.0f, 0.0f, float(ch.pan) / 127.0f, 0.0f, size_t(std::min<uint64_t>(ageFrames, SampleRate * 4u)), nullptr, nullptr))
                                v.active = false;
                        }
                    } else {
                        v.gm.phase = float(std::fmod(age * frequencies_[size_t(v.note)], 1.0));
                        if((v.released && p.frame >= v.release && p.frame - v.release >= SampleRate) || (v.channel == 9 && age > 1.5))
                            v.active = false;
                    }
                } else {
                    v.phase=std::fmod(age*frequencies_[size_t(v.note)],1.0);
                    if((v.released&&p.frame-v.release>=3840)||(v.channel==9&&age>1))v.active=false;
                }
            }
        }
    }
    static int16_t quantize(double x) {x=std::max(-1.0,std::min(1.0,x));return int16_t(std::lrint(x*32767));}
    static int16_t quantizeFast(double x) {
        if (x > 1.0) return 32767;
        if (x < -1.0) return -32767;
        if (!(x >= -1.0)) return 0; // NaN guard
        const double scaled = x * 32767.0;
        return int16_t(scaled >= 0.0 ? int32_t(scaled + 0.5) : int32_t(scaled - 0.5));
    }
    static int16_t quantizeLimited(double x) noexcept {
        if (!(x >= -1e9 && x <= 1e9)) return 0;
        const float lim = j2me_gm::softLimit(float(x));
        const float scaled = lim * 32767.0f;
        return int16_t(scaled >= 0.0f ? int32_t(scaled + 0.5f) : int32_t(scaled - 0.5f));
    }
    void renderVoiceSegment(Player& p, Voice& v, size_t seg, double* mixL, double* mixR, double* revL = nullptr, double* revR = nullptr, bool* revFed = nullptr) {
        if (!v.active || seg == 0) return;
        if (enhancedSynth_) {
            const auto& ch = p.channels[size_t(v.channel)];
            const float pVol = float(p.volume) * 0.01f;
            const float chGain = j2me_gm::gmVelocityCurve(v.velocity)
                               * j2me_gm::gmCurve(ch.volume)
                               * j2me_gm::gmCurve(ch.expression)
                               * pVol;
            const float modWheel = float(ch.modulation) * (1.0f / 127.0f);
            if (v.useSf2 && sf2_.loaded()) {
                const float chRev = float(ch.reverb) * (1.0f / 127.0f);
                if (revFed && revL && pVol > 0.0f && (chRev > 0.005f || (v.sf2.zone && v.sf2.zone->reverbSend > 0.005f)))
                    *revFed = true;
                const bool alive = sf2_.renderVoice(
                    v.sf2, v.released, v.choked,
                    float(ch.bendScale), modWheel,
                    chGain * 0.52f, float(ch.pan) * (1.0f / 127.0f), chRev,
                    seg, mixL, mixR, revL, revR
                );
                v.envelope = double(v.sf2.envVal);
                if (!alive) v.active = false;
                return;
            }
            const uint64_t age0 = p.frame >= v.begin ? (p.frame - v.begin) : 0;
            const uint64_t rel0 = (v.released && p.frame >= v.release) ? (p.frame - v.release) : 0;
            const float baseGain = chGain * 0.36f;
            const bool alive = j2me_gm::renderVoice(
                v.gm, v.program, v.note, v.channel == 9,
                age0, v.released, rel0,
                float(ch.bendScale), modWheel,
                baseGain * float(ch.panLeft), baseGain * float(ch.panRight),
                seg, mixL, mixR
            );
            v.envelope = double(v.gm.lastEnv);
            if (!alive) v.active = false;
            return;
        }
        if (p.frame < v.begin || (v.released && p.frame < v.release)) {
            const uint64_t savedFrame = p.frame;
            const auto& ch = p.channels[size_t(v.channel)];
            const double pVol = p.volume / 100.0;
            for (size_t i = 0; i < seg && v.active; ++i) {
                p.frame = savedFrame + i;
                const double s = voiceSample(p, v) * pVol;
                if (mixL) { mixL[i] += s * ch.panLeft; mixR[i] += s * ch.panRight; }
            }
            p.frame = savedFrame;
            return;
        }
        const bool drum = v.channel == 9;
        const uint64_t age0Frames = p.frame - v.begin;
        size_t live = seg;
        bool endsVoice = false;
        if (v.released) {
            const uint64_t rel0Frames = p.frame - v.release;
            if (rel0Frames >= 3840) { v.active = false; return; }
            const uint64_t relRem = 3840 - rel0Frames;
            if (relRem <= live) { live = size_t(relRem); endsVoice = true; }
        }
        if (drum) {
            if (age0Frames > uint64_t(SampleRate)) { v.active = false; return; }
            const uint64_t drumRem = uint64_t(SampleRate) + 1 - age0Frames;
            if (drumRem <= live) { live = size_t(drumRem); endsVoice = true; }
        }
        constexpr double kInvRate = 1.0 / double(SampleRate);
        constexpr double kAttackStep = 200.0 / double(SampleRate);
        constexpr double kReleaseStep = 1.0 / 3840.0;
        const auto& ch = p.channels[size_t(v.channel)];
        const double baseGain = (v.velocity / 127.0) * (ch.volume / 127.0) * (ch.expression / 127.0) * 0.18 * (p.volume / 100.0);
        const double gainL = baseGain * ch.panLeft;
        const double gainR = baseGain * ch.panRight;
        const double age0 = double(age0Frames) * kInvRate;
        const bool prog16 = !drum && v.program < 16;
        const double decayRate = drum ? 15.0 : (prog16 ? 2.0 : 0.25);
        const double decayStep = drum ? decayStepDrum_ : (prog16 ? decayStepProg16_ : decayStepOther_);
        double decay = std::exp(-age0 * decayRate);
        double progTail = prog16 ? std::exp(-age0 * 0.8) : 1.0;
        const bool released = v.released;
        double relEnv = released ? (1.0 - double(p.frame - v.release) * kReleaseStep) : 1.0;
        double phase = v.phase;
        if (!std::isfinite(phase)) phase = 0.0;
        else if (phase < 0.0 || phase >= 1.0) phase -= std::floor(phase);
        const double* const sinTab = sine_.data();
        double lastEnv = v.envelope;

        if (drum) {
            uint32_t noiseState = v.noise;
            const bool isKick = (v.note == 35 || v.note == 36);
            const bool isTom = (!isKick && v.note >= 41 && v.note <= 50 && v.note != 42 && v.note != 44 && v.note != 46);
            const bool isSnare = (!isKick && !isTom && (v.note == 38 || v.note == 40));
            const double fixedStep = isTom ? double(80 + (v.note - 41) * 12) * kInvRate
                                           : (frequencies_[size_t(v.note)] * ch.bendScale * kInvRate);
            double kickExp = isKick ? std::exp(-age0 * 30.0) : 0.0;
            const size_t atkEnd = age0Frames < 240 ? std::min<size_t>(live, size_t(240 - age0Frames)) : 0;
            double attack = double(age0Frames) * kAttackStep;
            for (size_t i = 0; i < live; ++i) {
                double env = (i < atkEnd ? attack : 1.0) * decay;
                if (i < atkEnd) attack += kAttackStep;
                if (released) { env *= relEnv; relEnv -= kReleaseStep; }
                noiseState ^= noiseState << 13;
                noiseState ^= noiseState >> 17;
                noiseState ^= noiseState << 5;
                double wave;
                if (isKick) {
                    wave = sinTab[uint32_t(phase * 2048.0) & 2047u];
                    phase += (55.0 + 80.0 * kickExp) * kInvRate;
                    kickExp *= kickFreqStep_;
                } else {
                    const double n = double(int32_t(noiseState)) * (1.0 / 2147483648.0);
                    if (isTom) wave = 0.8 * sinTab[uint32_t(phase * 2048.0) & 2047u] + 0.2 * n;
                    else if (isSnare) wave = 0.75 * n + 0.25 * sinTab[uint32_t(phase * 2048.0) & 2047u];
                    else wave = n;
                    phase += fixedStep;
                }
                if (phase >= 1.0) phase -= (phase < 2.0 ? 1.0 : std::floor(phase));
                decay *= decayStep;
                lastEnv = env;
                if (mixL) {
                    const double s = wave * env;
                    mixL[i] += s * gainL;
                    mixR[i] += s * gainR;
                }
            }
            v.noise = noiseState;
        } else {
            const double phaseStep = frequencies_[size_t(v.note)] * ch.bendScale * kInvRate;
            const bool fastWrap = (phaseStep >= 0.0 && phaseStep < 1.0);
            const int family = v.program / 8;
            const size_t atkEnd = age0Frames < 240 ? std::min<size_t>(live, size_t(240 - age0Frames)) : 0;
            double attack = double(age0Frames) * kAttackStep;

            auto emitWave = [&](auto waveFn) {
                if (!mixL) {
                    // Silent advance: phase advances identically; compute final envelope only.
                    phase += phaseStep * double(live);
                    phase -= std::floor(phase);
                    if (live > 0) {
                        const double ageLast = double(age0Frames + live - 1) * kInvRate;
                        double env = std::min(1.0, ageLast * 200.0) * (0.65 + 0.35 * std::exp(-ageLast * decayRate));
                        if (prog16) env *= std::exp(-ageLast * 0.8);
                        if (released) env *= 1.0 - double(p.frame + live - 1 - v.release) * kReleaseStep;
                        lastEnv = env;
                    }
                    return;
                }
                size_t i = 0;
                // Attack sub-segment (first <= 5 ms of a note)
                for (; i < atkEnd; ++i) {
                    double env = attack * (0.65 + 0.35 * decay);
                    attack += kAttackStep;
                    if (prog16) { env *= progTail; progTail *= prog16TailStep_; }
                    if (released) { env *= relEnv; relEnv -= kReleaseStep; }
                    const double s = waveFn(phase) * env;
                    mixL[i] += s * gainL;
                    mixR[i] += s * gainR;
                    phase += phaseStep;
                    if (fastWrap) { if (phase >= 1.0) phase -= 1.0; }
                    else phase -= std::floor(phase);
                    decay *= decayStep;
                    lastEnv = env;
                }
                // Steady post-attack sub-segment (hot path: >99% of note lifetime)
                if (!prog16 && !released && fastWrap) {
                    for (; i < live; ++i) {
                        const double env = 0.65 + 0.35 * decay;
                        const double s = waveFn(phase) * env;
                        mixL[i] += s * gainL;
                        mixR[i] += s * gainR;
                        phase += phaseStep;
                        if (phase >= 1.0) phase -= 1.0;
                        decay *= decayStep;
                        lastEnv = env;
                    }
                } else {
                    for (; i < live; ++i) {
                        double env = 0.65 + 0.35 * decay;
                        if (prog16) { env *= progTail; progTail *= prog16TailStep_; }
                        if (released) { env *= relEnv; relEnv -= kReleaseStep; }
                        const double s = waveFn(phase) * env;
                        mixL[i] += s * gainL;
                        mixR[i] += s * gainR;
                        phase += phaseStep;
                        if (fastWrap) { if (phase >= 1.0) phase -= 1.0; }
                        else phase -= std::floor(phase);
                        decay *= decayStep;
                        lastEnv = env;
                    }
                }
            };

            switch (family) {
                case 0:
                    emitWave([sinTab](double ph) {
                        const double p2 = ph * 2048.0;
                        return 0.65 * sinTab[uint32_t(p2) & 2047u] + 0.23 * sinTab[uint32_t(p2 * 2.0) & 2047u] + 0.12 * sinTab[uint32_t(p2 * 3.0) & 2047u];
                    }); break;
                case 1:
                    emitWave([sinTab](double ph) {
                        const double p2 = ph * 2048.0;
                        return 0.80 * sinTab[uint32_t(p2) & 2047u] + 0.20 * sinTab[uint32_t(p2 * 4.0) & 2047u];
                    }); break;
                case 2:
                    emitWave([sinTab](double ph) {
                        const double p2 = ph * 2048.0;
                        return 0.55 * sinTab[uint32_t(p2) & 2047u] + 0.25 * sinTab[uint32_t(p2 * 2.0) & 2047u] + 0.20 * sinTab[uint32_t(p2 * 4.0) & 2047u];
                    }); break;
                case 3: case 4:
                    emitWave([sinTab](double ph) {
                        const double p2 = ph * 2048.0;
                        return 0.65 * sinTab[uint32_t(p2) & 2047u] + 0.20 * sinTab[uint32_t(p2 * 2.0) & 2047u] + 0.15 * sinTab[uint32_t(p2 * 3.0) & 2047u];
                    }); break;
                case 5: case 6: case 7:
                    emitWave([sinTab](double ph) {
                        const double p2 = ph * 2048.0;
                        return 0.60 * sinTab[uint32_t(p2) & 2047u] + 0.25 * sinTab[uint32_t(p2 * 2.0) & 2047u] + 0.15 * sinTab[uint32_t(p2 * 3.0) & 2047u];
                    }); break;
                case 8:
                    emitWave([sinTab](double ph) {
                        const double p2 = ph * 2048.0;
                        return 0.70 * sinTab[uint32_t(p2) & 2047u] + 0.30 * sinTab[uint32_t(p2 * 3.0) & 2047u];
                    }); break;
                case 9:
                    emitWave([sinTab](double ph) {
                        return sinTab[uint32_t(ph * 2048.0) & 2047u];
                    }); break;
                case 10:
                    emitWave([sinTab](double ph) {
                        const double p2 = ph * 2048.0;
                        return 0.55 * sinTab[uint32_t(p2) & 2047u] + 0.30 * sinTab[uint32_t(p2 * 2.0) & 2047u] + 0.15 * sinTab[uint32_t(p2 * 4.0) & 2047u];
                    }); break;
                default:
                    emitWave([sinTab](double ph) {
                        const double p2 = ph * 2048.0;
                        return 0.80 * sinTab[uint32_t(p2) & 2047u] + 0.20 * sinTab[uint32_t(p2 * 2.0) & 2047u];
                    }); break;
            }
        }
        v.phase = phase;
        v.envelope = lastEnv;
        if (endsVoice && live < seg) v.active = false;
    }
    void renderReference(int16_t* stereo, size_t frames, Player* const* active, size_t activeCount) {
        for(size_t f=0;f<frames;++f) {
            double left=0,right=0;
            for(size_t a=0;a<activeCount;++a) {
                Player& p=*active[a];if(p.state!=Started)continue;
                while(p.frame>=p.frames) {if(p.remaining==-1||p.remaining>1){if(p.remaining>1)--p.remaining;uint64_t extra=p.frame-p.frames;int fraction=p.rateFraction;rewind(p);p.frame=extra;p.rateFraction=fraction;}else {p.frame=p.frames;p.rateFraction=0;p.state=Prefetched;p.voices={};if(ends_.size()<64)ends_.push_back(p.handle);break;}}
                if(p.state!=Started)continue;
                double l=0,r=0;
                if(p.midi) {while(p.cursor<p.events.size()&&p.events[p.cursor].at<=p.frame)dispatch(p,p.events[p.cursor++]);
                    if(enhancedSynth_) {
                        for(auto& v:p.voices)if(v.active) renderVoiceSegment(p,v,1,stereo?&l:nullptr,stereo?&r:nullptr);
                        left+=l;right+=r;
                    } else {
                        for(auto& v:p.voices)if(v.active) {double sample=voiceSample(p,v);const auto& channel=p.channels[size_t(v.channel)];l+=sample*channel.panLeft;r+=sample*channel.panRight;}
                        left+=l*(p.volume/100.0);right+=r*(p.volume/100.0);
                    }
                } else {uint64_t pos=p.frame*p.pcmRate;size_t index=size_t(pos/SampleRate);double fraction=double(pos%SampleRate)/SampleRate;
                    if(p.rateFraction){fraction+=double(p.rateFraction)*p.pcmRate/(100000.0*SampleRate);index+=size_t(fraction);fraction-=size_t(fraction);}
                    size_t count=p.pcm.size()/size_t(p.pcmChannels);size_t next=std::min(index+1,count-1);index=std::min(index,count-1);
                    l=(p.pcm[index*size_t(p.pcmChannels)]*(1-fraction)+p.pcm[next*size_t(p.pcmChannels)]*fraction)/32768.0;
                    if(p.pcmChannels==2)r=(p.pcm[index*2+1]*(1-fraction)+p.pcm[next*2+1]*fraction)/32768.0;else r=l;
                    left+=l*(p.volume/100.0);right+=r*(p.volume/100.0);}
                p.rateFraction+=p.rate;p.frame+=uint64_t(p.rateFraction/100000);p.rateFraction%=100000;
                // A >1x step may consume the last frame of more than one short loop.
                while(p.frame>p.frames && (p.remaining==-1 || p.remaining>1)) {
                    if(p.remaining>1)--p.remaining;
                    uint64_t extra=p.frame-p.frames;int fraction=p.rateFraction;
                    rewind(p);p.frame=extra;p.rateFraction=fraction;
                }
                if(p.frame>=p.frames&&p.remaining==1){p.frame=p.frames;p.rateFraction=0;p.state=Prefetched;p.voices={};if(ends_.size()<64)ends_.push_back(p.handle);}
            }
            if(stereo){stereo[f*2]=enhancedSynth_?quantizeLimited(left):quantize(left);stereo[f*2+1]=enhancedSynth_?quantizeLimited(right):quantize(right);}
        }
    }
    void renderFast(int16_t* stereo, size_t frames, Player* const* active, size_t activeCount) {
        constexpr size_t Chunk = 256;
        double mixL[Chunk];
        double mixR[Chunk];
        double revL[Chunk];
        double revR[Chunk];
        for (size_t base = 0; base < frames; base += Chunk) {
            const size_t chunk = std::min<size_t>(Chunk, frames - base);
            bool revFed = false;
            if (stereo) {
                std::memset(mixL, 0, chunk * sizeof(double));
                std::memset(mixR, 0, chunk * sizeof(double));
                if (enhancedSynth_ && sf2_.loaded()) {
                    std::memset(revL, 0, chunk * sizeof(double));
                    std::memset(revR, 0, chunk * sizeof(double));
                }
            }
            size_t off = 0;
            while (off < chunk) {
                // Step 1: advance loop wraps and dispatch due MIDI events at the current frame.
                size_t seg = chunk - off;
                bool anyStarted = false;
                for (size_t a = 0; a < activeCount; ++a) {
                    Player& p = *active[a];
                    if (p.state != Started) continue;
                    while (p.frame >= p.frames) {
                        if (p.remaining == -1 || p.remaining > 1) {
                            if (p.remaining > 1) --p.remaining;
                            uint64_t extra = p.frame - p.frames;
                            int fraction = p.rateFraction;
                            rewind(p);
                            p.frame = extra;
                            p.rateFraction = fraction;
                        } else {
                            p.frame = p.frames; p.rateFraction = 0; p.state = Prefetched; p.voices = {};
                            if (ends_.size() < 64) ends_.push_back(p.handle);
                            break;
                        }
                    }
                    if (p.state != Started) continue;
                    anyStarted = true;
                    if (p.midi) {
                        while (p.cursor < p.events.size() && p.events[p.cursor].at <= p.frame)
                            dispatch(p, p.events[p.cursor++]);
                        if (p.rate == 100000 && p.rateFraction == 0) {
                            uint64_t stopAt = p.frames;
                            if (p.cursor < p.events.size() && p.events[p.cursor].at < stopAt)
                                stopAt = p.events[p.cursor].at;
                            const uint64_t avail = stopAt > p.frame ? (stopAt - p.frame) : 1;
                            if (avail < seg) seg = size_t(avail);
                        } else {
                            seg = 1;
                        }
                    } else if (p.rate == 100000 && p.rateFraction == 0) {
                        const uint64_t avail = p.frames > p.frame ? (p.frames - p.frame) : 1;
                        if (avail < seg) seg = size_t(avail);
                    } else {
                        seg = 1;
                    }
                }
                if (!anyStarted) break;
                // Step 2: render [off, off + seg) for every started player.
                double* segL = stereo ? (mixL + off) : nullptr;
                double* segR = stereo ? (mixR + off) : nullptr;
                double* segRevL = (stereo && enhancedSynth_ && sf2_.loaded()) ? (revL + off) : nullptr;
                double* segRevR = (stereo && enhancedSynth_ && sf2_.loaded()) ? (revR + off) : nullptr;
                for (size_t a = 0; a < activeCount; ++a) {
                    Player& p = *active[a];
                    if (p.state != Started) continue;
                    if (p.midi && p.rate == 100000 && p.rateFraction == 0) {
                        for (auto& v : p.voices) {
                            if (v.active) renderVoiceSegment(p, v, seg, segL, segR, segRevL, segRevR, &revFed);
                        }
                        p.frame += uint64_t(seg);
                        if (p.frame >= p.frames && p.remaining == 1) {
                            p.frame = p.frames; p.rateFraction = 0; p.state = Prefetched; p.voices = {};
                            if (ends_.size() < 64) ends_.push_back(p.handle);
                        }
                    } else if (p.midi) {
                        // Non-1.0x rate MIDI: seg == 1, preserve exact reference step.
                        if (enhancedSynth_) {
                            for (auto& v : p.voices) if (v.active) renderVoiceSegment(p, v, 1, segL, segR);
                        } else {
                            const double pVol = p.volume / 100.0;
                            double l = 0, r = 0;
                            for (auto& v : p.voices) if (v.active) {
                                double sample = voiceSample(p, v);
                                const auto& channel = p.channels[size_t(v.channel)];
                                l += sample * channel.panLeft; r += sample * channel.panRight;
                            }
                            if (segL) { segL[0] += l * pVol; segR[0] += r * pVol; }
                        }
                        p.rateFraction += p.rate; p.frame += uint64_t(p.rateFraction / 100000); p.rateFraction %= 100000;
                        while (p.frame > p.frames && (p.remaining == -1 || p.remaining > 1)) {
                            if (p.remaining > 1) --p.remaining;
                            uint64_t extra = p.frame - p.frames; int fraction = p.rateFraction;
                            rewind(p); p.frame = extra; p.rateFraction = fraction;
                        }
                        if (p.frame >= p.frames && p.remaining == 1) {
                            p.frame = p.frames; p.rateFraction = 0; p.state = Prefetched; p.voices = {};
                            if (ends_.size() < 64) ends_.push_back(p.handle);
                        }
                    } else {
                        // PCM/WAV player: exact per-sample advance across seg samples.
                        const double pVol = p.volume / 100.0;
                        const size_t count = p.pcm.size() / size_t(p.pcmChannels);
                        for (size_t i = 0; i < seg && p.state == Started; ++i) {
                            while (p.frame >= p.frames) {
                                if (p.remaining == -1 || p.remaining > 1) {
                                    if (p.remaining > 1) --p.remaining;
                                    uint64_t extra = p.frame - p.frames; int fraction = p.rateFraction;
                                    rewind(p); p.frame = extra; p.rateFraction = fraction;
                                } else {
                                    p.frame = p.frames; p.rateFraction = 0; p.state = Prefetched; p.voices = {};
                                    if (ends_.size() < 64) ends_.push_back(p.handle);
                                    break;
                                }
                            }
                            if (p.state != Started) break;
                            if (segL) {
                                uint64_t pos = p.frame * p.pcmRate;
                                size_t index = size_t(pos / SampleRate);
                                double fraction = double(pos % SampleRate) / SampleRate;
                                if (p.rateFraction) {
                                    fraction += double(p.rateFraction) * p.pcmRate / (100000.0 * SampleRate);
                                    index += size_t(fraction);
                                    fraction -= size_t(fraction);
                                }
                                size_t next = std::min(index + 1, count - 1);
                                index = std::min(index, count - 1);
                                double l = (p.pcm[index * size_t(p.pcmChannels)] * (1 - fraction) + p.pcm[next * size_t(p.pcmChannels)] * fraction) / 32768.0;
                                double r = p.pcmChannels == 2
                                    ? (p.pcm[index * 2 + 1] * (1 - fraction) + p.pcm[next * 2 + 1] * fraction) / 32768.0
                                    : l;
                                segL[i] += l * pVol;
                                segR[i] += r * pVol;
                            }
                            p.rateFraction += p.rate; p.frame += uint64_t(p.rateFraction / 100000); p.rateFraction %= 100000;
                            while (p.frame > p.frames && (p.remaining == -1 || p.remaining > 1)) {
                                if (p.remaining > 1) --p.remaining;
                                uint64_t extra = p.frame - p.frames; int fraction = p.rateFraction;
                                rewind(p); p.frame = extra; p.rateFraction = fraction;
                            }
                            if (p.frame >= p.frames && p.remaining == 1) {
                                p.frame = p.frames; p.rateFraction = 0; p.state = Prefetched; p.voices = {};
                                if (ends_.size() < 64) ends_.push_back(p.handle);
                            }
                        }
                    }
                }
                off += seg;
            }
            if (stereo) {
                if (enhancedSynth_ && sf2_.loaded()) {
                    reverb_.process(revL, revR, mixL, mixR, chunk, revFed);
                }
                int16_t* dst = stereo + base * 2;
                if (enhancedSynth_) {
                    for (size_t i = 0; i < chunk; ++i) {
                        dst[i * 2] = quantizeLimited(mixL[i]);
                        dst[i * 2 + 1] = quantizeLimited(mixR[i]);
                    }
                } else {
                    for (size_t i = 0; i < chunk; ++i) {
                        dst[i * 2] = quantizeFast(mixL[i]);
                        dst[i * 2 + 1] = quantizeFast(mixR[i]);
                    }
                }
            }
        }
    }
public:
    Engine() {
        constexpr double pi=3.14159265358979323846;
        for(size_t i=0;i<sine_.size();++i)sine_[i]=std::sin(2*pi*i/sine_.size());
        for(size_t i=0;i<frequencies_.size();++i)frequencies_[i]=440*std::pow(2.0,(double(i)-69)/12);
        decayStepDrum_ = std::exp(-15.0 / double(SampleRate));
        decayStepProg16_ = std::exp(-2.0 / double(SampleRate));
        decayStepOther_ = std::exp(-0.25 / double(SampleRate));
        prog16TailStep_ = std::exp(-0.8 / double(SampleRate));
        kickFreqStep_ = std::exp(-30.0 / double(SampleRate));
    }
    void setFastSynth(bool enabled) { LockGuard lk(this); fastSynth_ = enabled; }
    bool fastSynth() const { LockGuard lk(this); return fastSynth_; }
    void setEnhancedSynth(bool enabled) {
        LockGuard lk(this);
        enhancedSynth_ = enabled;
        for (auto& p : players_) if (p.handle && p.midi) p.voices = {};
    }
    bool enhancedSynth() const { LockGuard lk(this); return enhancedSynth_; }
    bool loadSoundFontFile(const std::string& path, std::string& error) {
        j2me_sf2::SoundFont next;
        if (!next.loadFromFile(path, error)) return false;
        LockGuard lk(this);
        for (auto& p : players_) if (p.handle && p.midi) p.voices = {};
        sf2_ = std::move(next);
        return true;
    }
    bool loadSoundFontMemory(const uint8_t* data, size_t size, std::string& error, const std::string& label = "") {
        j2me_sf2::SoundFont next;
        if (!next.loadFromMemory(data, size, error, label)) return false;
        LockGuard lk(this);
        for (auto& p : players_) if (p.handle && p.midi) p.voices = {};
        sf2_ = std::move(next);
        return true;
    }
    void clearSoundFont() {
        LockGuard lk(this);
        for (auto& p : players_) if (p.handle && p.midi) p.voices = {};
        sf2_.clear();
    }
    bool hasSoundFont() const { LockGuard lk(this); return sf2_.loaded(); }
    size_t soundFontPresets() const { LockGuard lk(this); return sf2_.presetCount(); }
    size_t soundFontSamples() const { LockGuard lk(this); return sf2_.sampleCount(); }
    std::string soundFontPath() const { LockGuard lk(this); return sf2_.sourcePath(); }
    void setDecoder(Decoder decoder){ LockGuard lk(this); decoder_=decoder; }
    void attachLock(LockFn lockFn, LockFn unlockFn, void* ctx) noexcept {
        lockFn_ = lockFn; unlockFn_ = unlockFn; lockCtx_ = ctx;
        syncAtomicsLocked();
    }
    int load(const std::vector<uint8_t>& bytes,const std::string& type,std::string& error) {
        error.clear();if(bytes.size()>MaxBytes){error="audio resource exceeds 8 MiB";return 0;}
        Decoder dec=nullptr;
        { LockGuard lk(this); dec=decoder_;
          bool hasSlot=false; for(const auto& p:players_)if(!p.handle){hasSlot=true;break;}
          if(!hasSlot){error="audio player limit exceeded";return 0;}
        }
        Player parsed;
        bool tolerant=false;
        bool ok=false;if(type=="audio/x-nokia-ota"){
            std::vector<uint8_t> smf;ok=nokia_ott236::convert(bytes,smf,error)&&parseMidi(smf,parsed,error,&tolerant);
        }else if(bytes.size()>=4&&!std::memcmp(bytes.data(),"MThd",4))ok=parseMidi(bytes,parsed,error,&tolerant);
        else if(bytes.size()>=12&&!std::memcmp(bytes.data(),"RIFF",4)&&!std::memcmp(&bytes[8],"WAVE",4))ok=parseWav(bytes,parsed,error);
        else if(dec){ok=dec(bytes,type,parsed.pcm,parsed.pcmRate,parsed.pcmChannels,error);
            if(ok&&(parsed.pcmChannels==1||parsed.pcmChannels==2)&&parsed.pcmRate>=1000&&parsed.pcmRate<=192000&&parsed.pcm.size()%size_t(parsed.pcmChannels)==0)
                parsed.frames=(uint64_t(parsed.pcm.size()/size_t(parsed.pcmChannels))*SampleRate+parsed.pcmRate-1)/parsed.pcmRate;
            else ok=false;
            if(!parsed.frames||parsed.frames>MaxFrames)ok=false;
        } else {error="unsupported audio magic ("+type+")";return 0;}
        if(!ok&&dec&&error=="only PCM WAV is supported"){
            parsed=Player{};ok=dec(bytes,type,parsed.pcm,parsed.pcmRate,parsed.pcmChannels,error);
            if(ok&&(parsed.pcmChannels==1||parsed.pcmChannels==2)&&parsed.pcmRate>=1000&&parsed.pcmRate<=192000&&parsed.pcm.size()%size_t(parsed.pcmChannels)==0)
                parsed.frames=(uint64_t(parsed.pcm.size()/size_t(parsed.pcmChannels))*SampleRate+parsed.pcmRate-1)/parsed.pcmRate;
            else ok=false;
            if(!parsed.frames||parsed.frames>MaxFrames)ok=false;
        }
        if(!ok){LockGuard lk(this);lastLoadTolerant_=false;return 0;}
        parsed.bytes=parsed.pcm.capacity()*sizeof(int16_t)+parsed.events.capacity()*sizeof(Event);
        LockGuard lk(this);
        lastLoadTolerant_=tolerant;
        Player* slot=nullptr;for(auto& p:players_)if(!p.handle){slot=&p;break;}
        if(!slot){error="audio player limit exceeded";return 0;}
        if(parsed.bytes>MaxTotalBytes-totalBytes_){error="audio memory budget exceeded";return 0;}
        if(nextHandle_==std::numeric_limits<int>::max()){error="audio handle space exhausted";return 0;}
        parsed.handle=nextHandle_++;totalBytes_+=parsed.bytes;*slot=std::move(parsed);
        syncAtomicsLocked();
        return slot->handle;
    }
    bool start(int h) {LockGuard lk(this);auto* p=player(h);if(!p)return false;if(p->state==Started)return true;if(p->frame>=p->frames)rewind(*p);p->remaining=p->loops;p->state=Started;clearEnd(h);syncAtomicsLocked();return true;}
    bool stop(int h) {LockGuard lk(this);auto* p=player(h);if(!p)return false;p->state=Prefetched;syncAtomicsLocked();return true;}
    bool close(int h) {LockGuard lk(this);auto* p=player(h);if(!p)return false;totalBytes_-=p->bytes;*p=Player{};clearEnd(h);syncAtomicsLocked();return true;}
    int64_t seek(int h,int64_t us) {LockGuard lk(this);auto* p=player(h);if(!p)return -1;uint64_t f=us<=0?0:uint64_t(us/1000000)*SampleRate+uint64_t(us%1000000)*SampleRate/1000000;seekInternal(*p,std::min(f,p->frames));clearEnd(h);syncAtomicsLocked();return int64_t(p->frame*1000000/SampleRate);}
    int64_t time(int h) const {LockGuard lk(this);auto* p=player(h);return p?int64_t(p->frame*1000000/SampleRate):-1;}
    int64_t duration(int h) const {LockGuard lk(this);auto* p=player(h);return p?int64_t(p->frames*1000000/SampleRate):-1;}
    int volume(int h,int level) {LockGuard lk(this);auto* p=player(h);if(!p)return -1;p->volume=std::max(0,std::min(100,level));return p->volume;}
    int volume(int h) const {LockGuard lk(this);auto* p=player(h);return p?p->volume:-1;}
    int rate(int h,int value) {LockGuard lk(this);auto* p=player(h);if(!p)return -1;p->rate=std::max(50000,std::min(200000,value));return p->rate;}
    int rate(int h) const {LockGuard lk(this);auto* p=player(h);return p?p->rate:-1;}
    bool loop(int h,int count) {LockGuard lk(this);auto* p=player(h);if(!p||count==0||count< -1)return false;p->loops=count;p->remaining=count;return true;}
    int state(int h) const {LockGuard lk(this);auto* p=player(h);return p?p->state:Closed;}
    void pause(bool value) {LockGuard lk(this);paused_=value;syncAtomicsLocked();}
    size_t loadedPlayers() const {return size_t(loadedAtomic_.load(std::memory_order_acquire));}
    size_t activePlayers() const {return size_t(activeAtomic_.load(std::memory_order_acquire));}
    size_t retainedBytes() const {LockGuard lk(this);return totalBytes_;}
    bool paused() const {return pausedAtomic_.load(std::memory_order_acquire);}
    bool lastLoadTolerant() const {LockGuard lk(this);return lastLoadTolerant_;}
    bool pendingEnds() const {return hasEndsAtomic_.load(std::memory_order_acquire);}
    // P7.3 (read-only helper): render(n) can append to ends_ only if n >= this value. Conservative: every started
    // non-infinite player counts from its current frame to its end, ignoring extra loops.
    uint64_t endHeadroom() const {
        LockGuard lk(this);
        if(paused_)return std::numeric_limits<uint64_t>::max();
        uint64_t h=std::numeric_limits<uint64_t>::max();
        for(const auto& p:players_)if(p.handle&&p.state==Started&&p.remaining!=-1) {
            uint64_t left=p.frame<p.frames?(p.frames-p.frame)*100000-uint64_t(p.rateFraction):0;
            h=std::min<uint64_t>(h,(left+uint64_t(p.rate)-1)/uint64_t(p.rate));
        }
        return h;
    }
    // P7.3-r2 (read-only): render() would only zero-fill and change no state.
    bool idle() const {return pausedAtomic_.load(std::memory_order_acquire)||activeAtomic_.load(std::memory_order_acquire)==0;}
    bool pollEnd(int& h) {LockGuard lk(this);if(ends_.empty())return false;h=ends_.front();ends_.pop_front();hasEndsAtomic_.store(!ends_.empty(),std::memory_order_release);return true;}
    void reset() {LockGuard lk(this);for(auto& p:players_)p=Player{};totalBytes_=0;ends_.clear();paused_=false;reverb_.clear();syncAtomicsLocked();}
    int playTone(int note,int durationMs,int level) {
        if(note<0||note>127||durationMs<1||durationMs>60000)return 0;
        LockGuard lk(this);
        Player* slot=nullptr;for(auto& p:players_)if(!p.handle){slot=&p;break;}if(!slot||nextHandle_==std::numeric_limits<int>::max())return 0;
        Player p;p.handle=nextHandle_++;p.midi=true;p.frames=uint64_t(durationMs)*SampleRate/1000;p.volume=std::max(0,std::min(100,level));
        Event on;on.status=0x90;on.a=uint8_t(note);on.b=100;p.events.push_back(on);Event off;off.at=p.frames;off.status=0x80;off.a=uint8_t(note);p.events.push_back(off);p.bytes=p.events.size()*sizeof(Event);if(p.bytes>MaxTotalBytes-totalBytes_)return 0;totalBytes_+=p.bytes;
        p.remaining=p.loops;p.state=Started;
        *slot=std::move(p);
        syncAtomicsLocked();
        return slot->handle;
    }
    // Instant save keeps the decoded player, not the Java byte[] (that is cleared
    // after realize). Handles stay the same so NativePlayer.handle still matches.
    struct SavedEvent { uint64_t at = 0; uint32_t order = 0, tempo = 0; uint8_t status = 0, a = 0, b = 0; };
    struct SavedPlayer {
        int handle = 0, state = Prefetched, volume = 100, loops = 1, remaining = 1;
        uint64_t frame = 0; bool midi = false; uint32_t pcmRate = 0; int pcmChannels = 0;
        std::vector<int16_t> pcm; std::vector<SavedEvent> events;
    };
    std::vector<SavedPlayer> capture() const {
        LockGuard lk(this);
        std::vector<SavedPlayer> out;
        for (const auto& p : players_) {
            if (!p.handle) continue;
            SavedPlayer s;
            s.handle = p.handle; s.state = p.state; s.volume = p.volume; s.loops = p.loops; s.remaining = p.remaining;
            s.frame = p.frame; s.midi = p.midi; s.pcmRate = p.pcmRate; s.pcmChannels = p.pcmChannels; s.pcm = p.pcm;
            s.events.reserve(p.events.size());
            for (const auto& e : p.events) s.events.push_back({e.at, e.order, e.tempo, e.status, e.a, e.b});
            out.push_back(std::move(s));
        }
        return out;
    }
    int restore(const std::vector<SavedPlayer>& saved) {
        LockGuard lk(this);
        int restored = 0;
        for (const auto& s : saved) {
            // Only load() can issue a handle: it is unique and leaves room for
            // nextHandle_ = handle+1. Check budgets before copying a saved PCM.
            if (s.handle <= 0 || s.handle == std::numeric_limits<int>::max() ||
                player(s.handle) || s.events.size() > MaxEvents) continue;
            const size_t room = MaxTotalBytes - totalBytes_;
            const size_t eventBytes = s.events.size() * sizeof(Event);
            if (eventBytes > room || s.pcm.size() > (room - eventBytes) / sizeof(int16_t)) continue;
            if (s.midi) {
                // Saved events bypass the SMF parser. Recheck 7-bit note and
                // controller data and monotonic frames before seek dispatches.
                uint64_t last = 0;
                bool valid = true;
                for (const auto& e : s.events) {
                    if (e.at < last || e.at > MaxFrames || (e.a | e.b) > 127) { valid = false; break; }
                    last = e.at;
                }
                if (!valid || !last) continue;
            }
            Player* slot = nullptr;
            for (auto& p : players_) if (!p.handle) { slot = &p; break; }
            if (!slot) break;
            Player p;
            p.handle = s.handle; p.volume = std::max(0, std::min(100, s.volume));
            p.loops = s.loops == 0 ? 1 : s.loops; p.remaining = s.remaining;
            p.midi = s.midi; p.pcm = s.pcm; p.pcmRate = s.pcmRate; p.pcmChannels = s.pcmChannels;
            p.events.reserve(s.events.size());
            for (const auto& e : s.events) { Event ev; ev.at = e.at; ev.order = e.order; ev.tempo = e.tempo; ev.status = e.status; ev.a = e.a; ev.b = e.b; p.events.push_back(ev); }
            if (p.midi) p.frames = p.events.empty() ? 0 : p.events.back().at;
            else if ((p.pcmChannels == 1 || p.pcmChannels == 2) && p.pcmRate >= 1000 && p.pcmRate <= 192000 && !p.pcm.empty() && p.pcm.size() % size_t(p.pcmChannels) == 0) {
                const size_t count = p.pcm.size() / size_t(p.pcmChannels);
                p.frames = (uint64_t(count) * SampleRate + p.pcmRate - 1) / p.pcmRate;
            }
            if (!p.frames || p.frames > MaxFrames) continue;
            p.bytes = p.pcm.size() * sizeof(int16_t) + eventBytes;
            seekInternal(p, std::min(s.frame, p.frames));
            p.state = s.state == Started ? Started : Prefetched;
            p.volume = std::max(0, std::min(100, s.volume));
            p.loops = s.loops == 0 ? 1 : s.loops; p.remaining = s.remaining;
            totalBytes_ += p.bytes;
            if (p.handle >= nextHandle_) nextHandle_ = p.handle + 1;
            *slot = std::move(p);
            ++restored;
        }
        paused_ = false;
        syncAtomicsLocked();
        return restored;
    }
    // Destination always has 2*frames samples. Null destination advances silently.
    void render(int16_t* stereo,size_t frames) {
        P7_SCOPE(AudioMix);
        if(frames>std::numeric_limits<size_t>::max()/2)return;
        if(stereo)std::fill(stereo,stereo+frames*2,int16_t(0));
        LockGuard lk(this);
        if(paused_)return;
        std::array<Player*,MaxHandles> active{};size_t activeCount=0;
        for(auto& p:players_)if(p.handle&&p.state==Started)active[activeCount++]=&p;
        if(!activeCount)return;
        if(fastSynth_)renderFast(stereo,frames,active.data(),activeCount);
        else renderReference(stereo,frames,active.data(),activeCount);
        syncAtomicsLocked();
    }
    // Worker-thread entry point: routes P7 timing to slot 1 so main thread slot 0 never races.
    void renderAsync(int16_t* stereo, size_t frames) {
        p7::bind_audio_thread();
        render(stereo, frames);
    }
};
} // namespace j2me_audio
#define J2ME_AUDIO_ENGINE_HAS_ASYNC_LOCK 1
#endif
