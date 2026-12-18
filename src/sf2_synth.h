#ifndef J2ME_SF2_SYNTH_H
#define J2ME_SF2_SYNTH_H
// Original zero-dependency SoundFont 2.01 (.sf2) loader and real-time wavetable
// synthesizer for 48 kHz stereo output. Implements:
//  - Preset/Instrument global+local zone resolution (relative preset deltas)
//  - True SF2 exponential decibel Volume AHDSR (-100 dB/time) + key-scaled hold/decay
//  - Modulation Envelope (AHDSR) -> Filter Cutoff (modEnvToFilterFc) + velocity brightness
//  - Vibrato LFO (vibLfoToPitch + MIDI CC1), Pitch Bend, Equal-Power Pan, Reverb Send
//  - Exclusive-class choke groups (hi-hats), looping modes 0/1/3, strict 32 MiB bounds
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace j2me_sf2 {

static constexpr int kSampleRate = 48000;
static constexpr float kInvSampleRate = 1.0f / float(kSampleRate);
static constexpr size_t kMaxFileBytes = 32u * 1024u * 1024u;
static constexpr size_t kMaxSamples = 16u * 1024u * 1024u; // 32 MiB int16_t
static constexpr size_t kMaxZonesPerNote = 4;
// ln(10^5) = 11.512925465 -> exact -100 dB fall over SF2 decay/release duration
static constexpr float kLn100dB = 11.512925465f;
static constexpr float kSilenceFloor = 1.5849e-5f; // -96 dB

struct ResolvedZone {
    uint32_t sampleStart = 0;
    uint32_t sampleEnd = 0;
    uint32_t loopStart = 0;
    uint32_t loopEnd = 0;
    uint32_t sampleRate = 44100;
    uint8_t sampleMode = 0;      // 0=one-shot, 1=loop, 3=loop-until-release
    uint8_t exclusiveClass = 0;  // Choke group (e.g. hi-hats)
    uint8_t keyLo = 0, keyHi = 127;
    uint8_t velLo = 0, velHi = 127;
    int8_t rootKey = 60;
    int8_t keyOverride = -1;
    int8_t velOverride = -1;
    int16_t coarseTune = 0;      // semitones
    int16_t fineTune = 0;        // cents (including sample pitchCorrection)
    int16_t scaleTuning = 100;   // cents per MIDI key
    float attenuation = 1.0f;    // linear gain from initialAttenuation
    float panOffset = 0.0f;      // -1.0 (hard L) .. +1.0 (hard R)
    float reverbSend = 0.0f;     // 0..1 from gen 16 (0.1% units)
    // Volume envelope (stored as SF2 timecents so keynum scaling applies accurately per note)
    int16_t delayVolTc = -12000;
    int16_t attackVolTc = -12000;
    int16_t holdVolTc = -12000;
    int16_t decayVolTc = -12000;
    int16_t releaseVolTc = -12000;
    int16_t keyToVolHold = 0;    // gen 39 (timecents per key below 60)
    int16_t keyToVolDecay = 0;   // gen 40 (timecents per key below 60)
    float sustainLevel = 1.0f;   // 0..1 linear sustain plateau
    // Filter & Modulation Envelope (gen 8, 11, 25..30)
    float filterFcCents = 13500.0f;
    float modEnvToFilterFc = 0.0f;
    float modDelaySec = 0.0f;
    float modAttackSec = 0.002f;
    float modHoldSec = 0.0f;
    float modDecaySec = 0.002f;
    float modSustain = 1.0f;
    float modReleaseSec = 0.02f;
    // Vibrato LFO (gen 6, 23, 24)
    float vibDelaySec = 0.0f;
    float vibFreqHz = 5.0f;
    float vibPitchSemis = 0.0f;
};

struct Preset {
    uint16_t bank = 0;
    uint16_t program = 0;
    uint32_t zoneOffset = 0;
    uint32_t zoneCount = 0;
};

struct VoiceState {
    const ResolvedZone* zone = nullptr;
    double pos = 0.0;        // Fractional offset from sampleStart
    float stepBase = 1.0f;   // Sample frames per output frame at bend=1.0
    float envVal = 0.0f;
    float lpfState = 0.0f;
    float lpfAlpha = 1.0f;
    float velFilterOffset = 0.0f;
    // Volume envelope state (exponential dB decay & release!)
    uint8_t stage = 0;       // 0=delay, 1=attack, 2=hold, 3=decay, 4=sustain, 5=release, 6=done
    uint32_t stageFrames = 0;
    uint32_t delayFrames = 0;
    uint32_t attackFrames = 1;
    uint32_t holdFrames = 0;
    float decayMult = 0.999f;
    float releaseMult = 0.999f;
    // Modulation envelope state (drives filter cutoff brightness on Piano/Brass/Drums)
    uint8_t modStage = 0;
    uint32_t modStageFrames = 0;
    uint32_t modDelayFrames = 0;
    uint32_t modAttackFrames = 1;
    uint32_t modHoldFrames = 0;
    uint32_t modDecayFrames = 1;
    uint32_t modReleaseFrames = 1;
    float modVal = 0.0f;
    float modRelStart = 0.0f;
    // Vibrato LFO
    uint32_t ageFrames = 0;
    uint32_t vibDelayFrames = 0;
    float vibPhase = 0.0f;
};

class SoundFont {
    std::vector<int16_t> samples_;
    std::vector<Preset> presets_;
    std::vector<ResolvedZone> zones_;
    std::string sourcePath_;

    static uint16_t le16(const uint8_t* p) noexcept {
        return uint16_t(p[0] | (uint16_t(p[1]) << 8));
    }
    static int16_t sle16(const uint8_t* p) noexcept {
        return int16_t(le16(p));
    }
    static uint32_t le32(const uint8_t* p) noexcept {
        return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
    }
    static float timecentsToSec(int32_t tc, float minSec, float maxSec) noexcept {
        if (tc <= -11900) return minSec;
        const float sec = std::pow(2.0f, float(tc) * (1.0f / 1200.0f));
        return std::max(minSec, std::min(maxSec, sec));
    }
    static float filterCentsToAlpha(float fcCents) noexcept {
        if (fcCents >= 13000.0f) return 1.0f;
        const float clamped = std::max(1500.0f, std::min(13500.0f, fcCents));
        const float fcHz = 8.1757989f * std::pow(2.0f, clamped * (1.0f / 1200.0f));
        // Bilinear-matched 1-pole LPF alpha: 1 - exp(-2*pi*fc/fs)
        return std::max(0.008f, std::min(1.0f, 1.0f - std::exp(-6.2831853f * fcHz * kInvSampleRate)));
    }

    // Instrument generators have SF2 2.01 absolute defaults; Preset generators are pure
    // relative deltas (default 0) except keyRange/velRange (intersection) and instrument.
    struct InstGenSet {
        int32_t startOff = 0, endOff = 0, loopStartOff = 0, loopEndOff = 0;
        int32_t vibLfoToPitch = 0;
        int32_t filterFc = 13500;
        int32_t modEnvToFilterFc = 0;
        int32_t reverbSend = 0;
        int32_t pan = 0;
        int32_t delayVibTc = -12000;
        int32_t freqVibTc = 0;
        int32_t delayModTc = -12000;
        int32_t attackModTc = -12000;
        int32_t holdModTc = -12000;
        int32_t decayModTc = -12000;
        int32_t sustainMod = 0;
        int32_t releaseModTc = -12000;
        int32_t delayVolTc = -12000;
        int32_t attackVolTc = -12000;
        int32_t holdVolTc = -12000;
        int32_t decayVolTc = -12000;
        int32_t sustainVolCb = 0;
        int32_t releaseVolTc = -12000;
        int32_t keyToVolHold = 0;
        int32_t keyToVolDecay = 0;
        int32_t attenuationCb = 0;
        int32_t coarseTune = 0;
        int32_t fineTune = 0;
        int32_t scaleTuning = 100;
        int32_t sampleModes = 0;
        int32_t exclusiveClass = 0;
        int32_t overridingRootKey = -1;
        int32_t keyOverride = -1;
        int32_t velOverride = -1;
        int32_t sampleId = -1;
        uint8_t keyLo = 0, keyHi = 127;
        uint8_t velLo = 0, velHi = 127;
    };

    struct PresetGenDelta {
        int32_t vibLfoToPitch = 0;
        int32_t filterFc = 0;
        int32_t modEnvToFilterFc = 0;
        int32_t reverbSend = 0;
        int32_t pan = 0;
        int32_t delayVibTc = 0;
        int32_t freqVibTc = 0;
        int32_t delayModTc = 0;
        int32_t attackModTc = 0;
        int32_t holdModTc = 0;
        int32_t decayModTc = 0;
        int32_t sustainMod = 0;
        int32_t releaseModTc = 0;
        int32_t delayVolTc = 0;
        int32_t attackVolTc = 0;
        int32_t holdVolTc = 0;
        int32_t decayVolTc = 0;
        int32_t sustainVolCb = 0;
        int32_t releaseVolTc = 0;
        int32_t keyToVolHold = 0;
        int32_t keyToVolDecay = 0;
        int32_t attenuationCb = 0;
        int32_t coarseTune = 0;
        int32_t fineTune = 0;
        int32_t scaleTuning = 0;
        int32_t instrument = -1;
        uint8_t keyLo = 0, keyHi = 127;
        uint8_t velLo = 0, velHi = 127;
        bool hasKeyRange = false, hasVelRange = false;
    };

    static void applyInstGen(InstGenSet& g, uint16_t op, int16_t amt) noexcept {
        const uint16_t uamt = uint16_t(amt);
        switch (op) {
            case 0:  g.startOff += amt; break;
            case 1:  g.endOff += amt; break;
            case 2:  g.loopStartOff += amt; break;
            case 3:  g.loopEndOff += amt; break;
            case 4:  g.startOff += int32_t(amt) * 32768; break;
            case 6:  g.vibLfoToPitch = amt; break;
            case 8:  g.filterFc = amt; break;
            case 11: g.modEnvToFilterFc = amt; break;
            case 12: g.endOff += int32_t(amt) * 32768; break;
            case 16: g.reverbSend = amt; break;
            case 17: g.pan = amt; break;
            case 23: g.delayVibTc = amt; break;
            case 24: g.freqVibTc = amt; break;
            case 25: g.delayModTc = amt; break;
            case 26: g.attackModTc = amt; break;
            case 27: g.holdModTc = amt; break;
            case 28: g.decayModTc = amt; break;
            case 29: g.sustainMod = amt; break;
            case 30: g.releaseModTc = amt; break;
            case 33: g.delayVolTc = amt; break;
            case 34: g.attackVolTc = amt; break;
            case 35: g.holdVolTc = amt; break;
            case 36: g.decayVolTc = amt; break;
            case 37: g.sustainVolCb = amt; break;
            case 38: g.releaseVolTc = amt; break;
            case 39: g.keyToVolHold = amt; break;
            case 40: g.keyToVolDecay = amt; break;
            case 43: g.keyLo = uint8_t(uamt & 0xffu); g.keyHi = uint8_t((uamt >> 8) & 0xffu); break;
            case 44: g.velLo = uint8_t(uamt & 0xffu); g.velHi = uint8_t((uamt >> 8) & 0xffu); break;
            case 45: g.loopStartOff += int32_t(amt) * 32768; break;
            case 46: g.keyOverride = amt; break;
            case 47: g.velOverride = amt; break;
            case 48: g.attenuationCb = amt; break;
            case 50: g.loopEndOff += int32_t(amt) * 32768; break;
            case 51: g.coarseTune = amt; break;
            case 52: g.fineTune = amt; break;
            case 53: g.sampleId = int32_t(uamt); break;
            case 54: g.sampleModes = int32_t(uamt); break;
            case 56: g.scaleTuning = amt; break;
            case 57: g.exclusiveClass = int32_t(uamt); break;
            case 58: g.overridingRootKey = amt; break;
            default: break;
        }
    }

    static void applyPresetGen(PresetGenDelta& g, uint16_t op, int16_t amt) noexcept {
        const uint16_t uamt = uint16_t(amt);
        switch (op) {
            case 6:  g.vibLfoToPitch = amt; break;
            case 8:  g.filterFc = amt; break;
            case 11: g.modEnvToFilterFc = amt; break;
            case 16: g.reverbSend = amt; break;
            case 17: g.pan = amt; break;
            case 23: g.delayVibTc = amt; break;
            case 24: g.freqVibTc = amt; break;
            case 25: g.delayModTc = amt; break;
            case 26: g.attackModTc = amt; break;
            case 27: g.holdModTc = amt; break;
            case 28: g.decayModTc = amt; break;
            case 29: g.sustainMod = amt; break;
            case 30: g.releaseModTc = amt; break;
            case 33: g.delayVolTc = amt; break;
            case 34: g.attackVolTc = amt; break;
            case 35: g.holdVolTc = amt; break;
            case 36: g.decayVolTc = amt; break;
            case 37: g.sustainVolCb = amt; break;
            case 38: g.releaseVolTc = amt; break;
            case 39: g.keyToVolHold = amt; break;
            case 40: g.keyToVolDecay = amt; break;
            case 41: g.instrument = int32_t(uamt); break;
            case 43: g.keyLo = uint8_t(uamt & 0xffu); g.keyHi = uint8_t((uamt >> 8) & 0xffu); g.hasKeyRange = true; break;
            case 44: g.velLo = uint8_t(uamt & 0xffu); g.velHi = uint8_t((uamt >> 8) & 0xffu); g.hasVelRange = true; break;
            case 48: g.attenuationCb = amt; break;
            case 51: g.coarseTune = amt; break;
            case 52: g.fineTune = amt; break;
            case 56: g.scaleTuning = amt; break;
            default: break;
        }
    }

    static InstGenSet mergePresetIntoInst(const InstGenSet& inst, const PresetGenDelta& p) noexcept {
        InstGenSet out = inst;
        out.vibLfoToPitch += p.vibLfoToPitch;
        out.filterFc += p.filterFc;
        out.modEnvToFilterFc += p.modEnvToFilterFc;
        out.reverbSend += p.reverbSend;
        out.pan += p.pan;
        out.delayVibTc += p.delayVibTc;
        out.freqVibTc += p.freqVibTc;
        out.delayModTc += p.delayModTc;
        out.attackModTc += p.attackModTc;
        out.holdModTc += p.holdModTc;
        out.decayModTc += p.decayModTc;
        out.sustainMod += p.sustainMod;
        out.releaseModTc += p.releaseModTc;
        out.delayVolTc += p.delayVolTc;
        out.attackVolTc += p.attackVolTc;
        out.holdVolTc += p.holdVolTc;
        out.decayVolTc += p.decayVolTc;
        out.sustainVolCb += p.sustainVolCb;
        out.releaseVolTc += p.releaseVolTc;
        out.keyToVolHold += p.keyToVolHold;
        out.keyToVolDecay += p.keyToVolDecay;
        out.attenuationCb += p.attenuationCb;
        out.coarseTune += p.coarseTune;
        out.fineTune += p.fineTune;
        out.scaleTuning += p.scaleTuning;
        if (p.hasKeyRange) {
            out.keyLo = std::max(out.keyLo, p.keyLo);
            out.keyHi = std::min(out.keyHi, p.keyHi);
        }
        if (p.hasVelRange) {
            out.velLo = std::max(out.velLo, p.velLo);
            out.velHi = std::min(out.velHi, p.velHi);
        }
        return out;
    }

    struct RawPhdr { uint16_t preset, bank, bagNdx; };
    struct RawBag { uint16_t genNdx; };
    struct RawGen { uint16_t op; int16_t amt; };
    struct RawInst { uint16_t bagNdx; };
    struct RawShdr {
        uint32_t start, end, startLoop, endLoop, sampleRate;
        uint8_t originalPitch;
        int8_t pitchCorrection;
        uint16_t sampleType;
    };

public:
    bool loaded() const noexcept { return !samples_.empty() && !presets_.empty(); }
    size_t presetCount() const noexcept { return presets_.size(); }
    size_t sampleCount() const noexcept { return samples_.size(); }
    size_t zoneCount() const noexcept { return zones_.size(); }
    const std::string& sourcePath() const noexcept { return sourcePath_; }
    const int16_t* sampleData() const noexcept { return samples_.data(); }

    void clear() {
        samples_.clear(); samples_.shrink_to_fit();
        presets_.clear(); presets_.shrink_to_fit();
        zones_.clear(); zones_.shrink_to_fit();
        sourcePath_.clear();
    }

    bool loadFromMemory(const uint8_t* data, size_t size, std::string& error, const std::string& pathLabel = "") {
        error.clear();
        clear();
        auto fail = [&](const char* msg) { error = msg; clear(); return false; };
        if (!data || size < 64 || size > kMaxFileBytes) return fail("SF2 size out of bounds");
        if (std::memcmp(data, "RIFF", 4) != 0 || std::memcmp(data + 8, "sfbk", 4) != 0)
            return fail("not a RIFF/sfbk SoundFont");
        const uint32_t riffLen = le32(data + 4);
        const size_t riffEnd = std::min<size_t>(size, size_t(riffLen) + 8u);
        if (riffEnd < 24) return fail("truncated SF2 RIFF");

        const uint8_t* smplPtr = nullptr; size_t smplLen = 0;
        const uint8_t* phdrPtr = nullptr; size_t phdrLen = 0;
        const uint8_t* pbagPtr = nullptr; size_t pbagLen = 0;
        const uint8_t* pgenPtr = nullptr; size_t pgenLen = 0;
        const uint8_t* instPtr = nullptr; size_t instLen = 0;
        const uint8_t* ibagPtr = nullptr; size_t ibagLen = 0;
        const uint8_t* igenPtr = nullptr; size_t igenLen = 0;
        const uint8_t* shdrPtr = nullptr; size_t shdrLen = 0;

        size_t pos = 12;
        while (pos + 8 <= riffEnd) {
            const uint8_t* id = data + pos;
            const uint32_t ckLen = le32(data + pos + 4);
            const size_t payload = pos + 8;
            if (ckLen > riffEnd - payload) break;
            if (std::memcmp(id, "LIST", 4) == 0 && ckLen >= 4) {
                const uint8_t* listId = data + payload;
                const bool isSdta = (std::memcmp(listId, "sdta", 4) == 0);
                const bool isPdta = (std::memcmp(listId, "pdta", 4) == 0);
                if (isSdta || isPdta) {
                    size_t sub = payload + 4;
                    const size_t listEnd = payload + ckLen;
                    while (sub + 8 <= listEnd) {
                        const uint8_t* sid = data + sub;
                        const uint32_t slen = le32(data + sub + 4);
                        const size_t spay = sub + 8;
                        if (slen > listEnd - spay) break;
                        if (isSdta && std::memcmp(sid, "smpl", 4) == 0) { smplPtr = data + spay; smplLen = slen; }
                        else if (isPdta) {
                            if (std::memcmp(sid, "phdr", 4) == 0) { phdrPtr = data + spay; phdrLen = slen; }
                            else if (std::memcmp(sid, "pbag", 4) == 0) { pbagPtr = data + spay; pbagLen = slen; }
                            else if (std::memcmp(sid, "pgen", 4) == 0) { pgenPtr = data + spay; pgenLen = slen; }
                            else if (std::memcmp(sid, "inst", 4) == 0) { instPtr = data + spay; instLen = slen; }
                            else if (std::memcmp(sid, "ibag", 4) == 0) { ibagPtr = data + spay; ibagLen = slen; }
                            else if (std::memcmp(sid, "igen", 4) == 0) { igenPtr = data + spay; igenLen = slen; }
                            else if (std::memcmp(sid, "shdr", 4) == 0) { shdrPtr = data + spay; shdrLen = slen; }
                        }
                        sub = spay + size_t(slen) + (slen & 1u);
                    }
                }
            }
            pos = payload + size_t(ckLen) + (ckLen & 1u);
        }

        if (!smplPtr || smplLen < 4 || (smplLen & 1u) != 0) return fail("missing or invalid SF2 smpl chunk");
        const size_t nSamples = smplLen / 2u;
        if (nSamples > kMaxSamples) return fail("SF2 sample data exceeds 32 MiB limit");
        if (!phdrPtr || !pbagPtr || !pgenPtr || !instPtr || !ibagPtr || !igenPtr || !shdrPtr)
            return fail("missing required SF2 pdta sub-chunks");
        if (phdrLen < 76 || phdrLen % 38 != 0 || pbagLen < 4 || pbagLen % 4 != 0 || pgenLen % 4 != 0 ||
            instLen < 44 || instLen % 22 != 0 || ibagLen < 4 || ibagLen % 4 != 0 || igenLen % 4 != 0 ||
            shdrLen < 92 || shdrLen % 46 != 0)
            return fail("malformed SF2 pdta chunk alignment");

        const size_t nPhdr = phdrLen / 38u;
        const size_t nPbag = pbagLen / 4u;
        const size_t nPgen = pgenLen / 4u;
        const size_t nInst = instLen / 22u;
        const size_t nIbag = ibagLen / 4u;
        const size_t nIgen = igenLen / 4u;
        const size_t nShdr = shdrLen / 46u;

        std::vector<RawPhdr> phdrs(nPhdr);
        for (size_t i = 0; i < nPhdr; ++i) {
            const uint8_t* r = phdrPtr + i * 38u;
            phdrs[i] = {le16(r + 20), le16(r + 22), le16(r + 24)};
        }
        std::vector<RawBag> pbags(nPbag);
        for (size_t i = 0; i < nPbag; ++i) pbags[i] = {le16(pbagPtr + i * 4u)};
        std::vector<RawGen> pgens(nPgen);
        for (size_t i = 0; i < nPgen; ++i) pgens[i] = {le16(pgenPtr + i * 4u), sle16(pgenPtr + i * 4u + 2u)};

        std::vector<RawInst> insts(nInst);
        for (size_t i = 0; i < nInst; ++i) insts[i] = {le16(instPtr + i * 22u + 20u)};
        std::vector<RawBag> ibags(nIbag);
        for (size_t i = 0; i < nIbag; ++i) ibags[i] = {le16(ibagPtr + i * 4u)};
        std::vector<RawGen> igens(nIgen);
        for (size_t i = 0; i < nIgen; ++i) igens[i] = {le16(igenPtr + i * 4u), sle16(igenPtr + i * 4u + 2u)};

        std::vector<RawShdr> shdrs(nShdr);
        for (size_t i = 0; i < nShdr; ++i) {
            const uint8_t* r = shdrPtr + i * 46u;
            shdrs[i] = {
                le32(r + 20), le32(r + 24), le32(r + 28), le32(r + 32), le32(r + 36),
                r[40], int8_t(r[41]), le16(r + 44)
            };
        }

        std::vector<std::vector<InstGenSet>> instZones(nInst > 0 ? nInst - 1 : 0);
        for (size_t ii = 0; ii + 1 < nInst; ++ii) {
            const size_t b0 = insts[ii].bagNdx;
            const size_t b1 = insts[ii + 1].bagNdx;
            if (b0 > b1 || b1 >= nIbag) continue;
            InstGenSet globalInst{};
            bool hasGlobal = false;
            for (size_t bi = b0; bi < b1; ++bi) {
                const size_t g0 = ibags[bi].genNdx;
                const size_t g1 = ibags[bi + 1].genNdx;
                if (g0 > g1 || g1 > nIgen) continue;
                InstGenSet z = hasGlobal ? globalInst : InstGenSet{};
                for (size_t gi = g0; gi < g1; ++gi) applyInstGen(z, igens[gi].op, igens[gi].amt);
                if (bi == b0 && z.sampleId < 0) {
                    globalInst = z;
                    hasGlobal = true;
                } else if (z.sampleId >= 0 && size_t(z.sampleId) + 1 < nShdr) {
                    instZones[ii].push_back(z);
                }
            }
        }

        samples_.resize(nSamples);
        for (size_t i = 0; i < nSamples; ++i) samples_[i] = sle16(smplPtr + i * 2u);

        presets_.reserve(nPhdr > 0 ? nPhdr - 1 : 0);
        for (size_t pi = 0; pi + 1 < nPhdr; ++pi) {
            const size_t b0 = phdrs[pi].bagNdx;
            const size_t b1 = phdrs[pi + 1].bagNdx;
            if (b0 > b1 || b1 >= nPbag) continue;
            Preset pr{};
            pr.bank = phdrs[pi].bank;
            pr.program = phdrs[pi].preset;
            pr.zoneOffset = uint32_t(zones_.size());

            PresetGenDelta globalPreset{};
            bool hasGlobal = false;
            for (size_t bi = b0; bi < b1; ++bi) {
                const size_t g0 = pbags[bi].genNdx;
                const size_t g1 = pbags[bi + 1].genNdx;
                if (g0 > g1 || g1 > nPgen) continue;
                PresetGenDelta pz = hasGlobal ? globalPreset : PresetGenDelta{};
                for (size_t gi = g0; gi < g1; ++gi) applyPresetGen(pz, pgens[gi].op, pgens[gi].amt);
                if (bi == b0 && pz.instrument < 0) {
                    globalPreset = pz;
                    hasGlobal = true;
                    continue;
                }
                if (pz.instrument < 0 || size_t(pz.instrument) >= instZones.size()) continue;
                for (const InstGenSet& iz : instZones[size_t(pz.instrument)]) {
                    const InstGenSet mg = mergePresetIntoInst(iz, pz);
                    if (mg.keyLo > mg.keyHi || mg.velLo > mg.velHi) continue;
                    if (mg.sampleId < 0 || size_t(mg.sampleId) + 1 >= nShdr) continue;
                    const RawShdr& sh = shdrs[size_t(mg.sampleId)];
                    if ((sh.sampleType & 0x8000u) != 0) continue;
                    const int64_t sStart = int64_t(sh.start) + mg.startOff;
                    const int64_t sEnd = int64_t(sh.end) + mg.endOff;
                    if (sStart < 0 || sEnd <= sStart || uint64_t(sEnd) > nSamples) continue;
                    int64_t lStart = int64_t(sh.startLoop) + mg.loopStartOff;
                    int64_t lEnd = int64_t(sh.endLoop) + mg.loopEndOff;
                    uint8_t mode = uint8_t(mg.sampleModes & 3);
                    if (mode == 2) mode = 0;
                    if (mode != 0 && (lStart < sStart || lEnd <= lStart || lEnd > sEnd)) mode = 0;
                    if (zones_.size() >= 65536u) break;

                    ResolvedZone rz{};
                    rz.sampleStart = uint32_t(sStart);
                    rz.sampleEnd = uint32_t(sEnd);
                    rz.loopStart = mode ? uint32_t(lStart - sStart) : 0u;
                    rz.loopEnd = mode ? uint32_t(lEnd - sStart) : 0u;
                    rz.sampleRate = (sh.sampleRate >= 1000u && sh.sampleRate <= 192000u) ? sh.sampleRate : 44100u;
                    rz.sampleMode = mode;
                    rz.exclusiveClass = uint8_t(std::max<int32_t>(0, std::min<int32_t>(127, mg.exclusiveClass)));
                    rz.keyLo = mg.keyLo; rz.keyHi = mg.keyHi;
                    rz.velLo = mg.velLo; rz.velHi = mg.velHi;
                    int root = (mg.overridingRootKey >= 0 && mg.overridingRootKey <= 127)
                        ? mg.overridingRootKey
                        : (sh.originalPitch <= 127 ? int(sh.originalPitch) : 60);
                    rz.rootKey = int8_t(root);
                    rz.keyOverride = (mg.keyOverride >= 0 && mg.keyOverride <= 127) ? int8_t(mg.keyOverride) : int8_t(-1);
                    rz.velOverride = (mg.velOverride >= 0 && mg.velOverride <= 127) ? int8_t(mg.velOverride) : int8_t(-1);
                    rz.coarseTune = int16_t(std::max<int32_t>(-120, std::min<int32_t>(120, mg.coarseTune)));
                    rz.fineTune = int16_t(std::max<int32_t>(-1200, std::min<int32_t>(1200, mg.fineTune + int32_t(sh.pitchCorrection))));
                    rz.scaleTuning = int16_t(std::max<int32_t>(0, std::min<int32_t>(1200, mg.scaleTuning)));
                    const int32_t attCb = std::max<int32_t>(0, std::min<int32_t>(1440, mg.attenuationCb));
                    rz.attenuation = std::pow(10.0f, -float(attCb) * (0.4f / 200.0f));
                    rz.panOffset = std::max(-1.0f, std::min(1.0f, float(mg.pan) * (1.0f / 500.0f)));
                    rz.reverbSend = std::max(0.0f, std::min(1.0f, float(mg.reverbSend) * 0.001f));

                    auto clampTc = [](int32_t v) -> int16_t {
                        return int16_t(std::max<int32_t>(-12000, std::min<int32_t>(8000, v)));
                    };
                    rz.delayVolTc = clampTc(mg.delayVolTc);
                    rz.attackVolTc = clampTc(mg.attackVolTc);
                    rz.holdVolTc = clampTc(mg.holdVolTc);
                    rz.decayVolTc = clampTc(mg.decayVolTc);
                    rz.releaseVolTc = clampTc(mg.releaseVolTc);
                    rz.keyToVolHold = int16_t(std::max<int32_t>(-1200, std::min<int32_t>(1200, mg.keyToVolHold)));
                    rz.keyToVolDecay = int16_t(std::max<int32_t>(-1200, std::min<int32_t>(1200, mg.keyToVolDecay)));
                    const int32_t sustCb = std::max<int32_t>(0, std::min<int32_t>(1000, mg.sustainVolCb));
                    rz.sustainLevel = sustCb >= 960 ? 0.0f : std::pow(10.0f, -float(sustCb) * (1.0f / 200.0f));

                    rz.filterFcCents = float(std::max<int32_t>(1500, std::min<int32_t>(13500, mg.filterFc)));
                    rz.modEnvToFilterFc = float(std::max<int32_t>(-12000, std::min<int32_t>(12000, mg.modEnvToFilterFc)));
                    rz.modDelaySec = timecentsToSec(mg.delayModTc, 0.0f, 5.0f);
                    rz.modAttackSec = timecentsToSec(mg.attackModTc, 0.001f, 10.0f);
                    rz.modHoldSec = timecentsToSec(mg.holdModTc, 0.0f, 10.0f);
                    rz.modDecaySec = timecentsToSec(mg.decayModTc, 0.002f, 20.0f);
                    const int32_t modSust = std::max<int32_t>(0, std::min<int32_t>(1000, mg.sustainMod));
                    rz.modSustain = 1.0f - float(modSust) * 0.001f;
                    rz.modReleaseSec = timecentsToSec(mg.releaseModTc, 0.004f, 12.0f);

                    rz.vibDelaySec = timecentsToSec(mg.delayVibTc, 0.0f, 5.0f);
                    rz.vibFreqHz = std::max(0.1f, std::min(20.0f, 8.1757989f * std::pow(2.0f, float(mg.freqVibTc) * (1.0f / 1200.0f))));
                    rz.vibPitchSemis = float(std::max<int32_t>(-1200, std::min<int32_t>(1200, mg.vibLfoToPitch))) * 0.01f;
                    zones_.push_back(rz);
                }
            }
            pr.zoneCount = uint32_t(zones_.size()) - pr.zoneOffset;
            if (pr.zoneCount > 0) presets_.push_back(pr);
        }

        if (presets_.empty() || zones_.empty()) return fail("SF2 contains no playable presets");
        std::sort(presets_.begin(), presets_.end(), [](const Preset& a, const Preset& b) {
            return a.bank < b.bank || (a.bank == b.bank && a.program < b.program);
        });
        sourcePath_ = pathLabel;
        return true;
    }

    bool loadFromFile(const std::string& path, std::string& error) {
        error.clear();
        FILE* f = std::fopen(path.c_str(), "rb");
        if (!f) { error = "cannot open SF2 file"; return false; }
        if (std::fseek(f, 0, SEEK_END) != 0) { std::fclose(f); error = "seek failed"; return false; }
        const long sz = std::ftell(f);
        if (sz < 64 || size_t(sz) > kMaxFileBytes) {
            std::fclose(f);
            error = "SF2 file size out of range (64 B .. 32 MiB)";
            return false;
        }
        std::rewind(f);
        std::vector<uint8_t> buf(static_cast<size_t>(sz));
        const size_t got = std::fread(buf.data(), 1, buf.size(), f);
        std::fclose(f);
        if (got != buf.size()) { error = "short SF2 read"; return false; }
        return loadFromMemory(buf.data(), buf.size(), error, path);
    }

    const Preset* findPreset(int bank, int program) const noexcept {
        auto lookup = [&](uint16_t b, uint16_t p) -> const Preset* {
            const Preset key{b, p, 0, 0};
            auto it = std::lower_bound(presets_.begin(), presets_.end(), key, [](const Preset& a, const Preset& c) {
                return a.bank < c.bank || (a.bank == c.bank && a.program < c.program);
            });
            if (it != presets_.end() && it->bank == b && it->program == p) return &(*it);
            return nullptr;
        };
        if (const Preset* exact = lookup(uint16_t(bank), uint16_t(program))) return exact;
        if (bank == 128) return lookup(128, 0);
        if (bank != 0) {
            if (const Preset* bank0 = lookup(0, uint16_t(program))) return bank0;
        }
        return lookup(0, 0);
    }

    size_t matchZones(int bank, int program, int note, int velocity, const ResolvedZone* out[kMaxZonesPerNote]) const noexcept {
        const Preset* pr = findPreset(bank, program);
        if (!pr) return 0;
        size_t count = 0;
        const uint32_t end = pr->zoneOffset + pr->zoneCount;
        for (uint32_t i = pr->zoneOffset; i < end && count < kMaxZonesPerNote; ++i) {
            const ResolvedZone& z = zones_[i];
            if (note >= z.keyLo && note <= z.keyHi && velocity >= z.velLo && velocity <= z.velHi) {
                out[count++] = &z;
            }
        }
        return count;
    }

    void initVoice(VoiceState& vs, const ResolvedZone& z, int note, int velocity = 100) const noexcept {
        vs = VoiceState{};
        vs.zone = &z;
        const int effNote = z.keyOverride >= 0 ? int(z.keyOverride) : note;
        const int effVel = z.velOverride >= 0 ? int(z.velOverride) : velocity;
        const double semitones = double(effNote - int(z.rootKey)) * (double(z.scaleTuning) * 0.01)
                               + double(z.coarseTune) + double(z.fineTune) * 0.01;
        const double pitchRatio = std::pow(2.0, semitones / 12.0);
        vs.stepBase = float(pitchRatio * (double(z.sampleRate) / double(kSampleRate)));

        // Key-scaled SF2 volume envelope hold & decay times.
        const int32_t holdTc = int32_t(z.holdVolTc) + (60 - effNote) * int32_t(z.keyToVolHold);
        const int32_t decayTc = int32_t(z.decayVolTc) + (60 - effNote) * int32_t(z.keyToVolDecay);
        const float delaySec = timecentsToSec(z.delayVolTc, 0.0f, 5.0f);
        const float attackSec = timecentsToSec(z.attackVolTc, 0.0015f, 10.0f);
        const float holdSec = timecentsToSec(holdTc, 0.0f, 10.0f);
        const float decaySec = timecentsToSec(decayTc, 0.002f, 30.0f);
        const float releaseSec = timecentsToSec(z.releaseVolTc, 0.006f, 20.0f);

        vs.delayFrames = uint32_t(delaySec * float(kSampleRate));
        vs.attackFrames = std::max<uint32_t>(16u, uint32_t(attackSec * float(kSampleRate)));
        vs.holdFrames = uint32_t(holdSec * float(kSampleRate));
        const float decFrames = std::max(32.0f, decaySec * float(kSampleRate));
        const float relFrames = std::max(128.0f, releaseSec * float(kSampleRate));
        vs.decayMult = std::exp(-kLn100dB / decFrames);
        vs.releaseMult = std::exp(-kLn100dB / relFrames);
        vs.stage = vs.delayFrames > 0 ? 0 : 1;

        // Modulation envelope (opens filter brightness on attack for Piano/Brass/Drums)
        vs.modDelayFrames = uint32_t(z.modDelaySec * float(kSampleRate));
        vs.modAttackFrames = std::max<uint32_t>(16u, uint32_t(z.modAttackSec * float(kSampleRate)));
        vs.modHoldFrames = uint32_t(z.modHoldSec * float(kSampleRate));
        vs.modDecayFrames = std::max<uint32_t>(32u, uint32_t(z.modDecaySec * float(kSampleRate)));
        vs.modReleaseFrames = std::max<uint32_t>(128u, uint32_t(z.modReleaseSec * float(kSampleRate)));
        vs.modStage = vs.modDelayFrames > 0 ? 0 : 1;
        vs.modVal = 0.0f;

        // SF2 2.01 default modulator: Note-On Velocity to Filter Cutoff (-2400 cents at vel=0 -> 0 at vel=127)
        vs.velFilterOffset = -2000.0f * (1.0f - float(std::max(0, std::min(127, effVel))) * (1.0f / 127.0f));
        vs.lpfAlpha = filterCentsToAlpha(z.filterFcCents + z.modEnvToFilterFc + vs.velFilterOffset);
        vs.vibDelayFrames = uint32_t(z.vibDelaySec * float(kSampleRate));
    }

    // Render `seg` samples of one SoundFont voice into mixL/mixR (+ optional reverb bus revL/revR).
    bool renderVoice(
        VoiceState& vs,
        bool released,
        bool choked,
        float bendScale,
        float modWheel,
        float baseGain,
        float chPan,       // 0..1 (pan/127)
        float chReverb,    // 0..1 (CC91/127)
        size_t seg,
        double* mixL,
        double* mixR,
        double* revL = nullptr,
        double* revR = nullptr
    ) const noexcept {
        if (!vs.zone || vs.stage >= 6 || seg == 0) return false;
        const ResolvedZone& z = *vs.zone;
        const int16_t* const smpl = samples_.data() + z.sampleStart;
        const uint32_t len = z.sampleEnd - z.sampleStart;
        if (len == 0) return false;

        const float combinedPan = std::max(-1.0f, std::min(1.0f, (chPan * 2.0f - 1.0f) + z.panOffset));
        const float panNorm = 0.5f * (combinedPan + 1.0f);
        const float panL = std::sqrt(std::max(0.0f, 1.0f - panNorm));
        const float panR = std::sqrt(std::max(0.0f, panNorm));
        const float gain = baseGain * z.attenuation * (1.0f / 32768.0f);
        const float gainL = gain * panL;
        const float gainR = gain * panR;
        const float revSend = std::min(1.0f, chReverb + z.reverbSend);
        const bool doRev = (revL != nullptr && revR != nullptr && revSend > 0.005f);
        const float rGainL = gainL * revSend;
        const float rGainR = gainR * revSend;

        if ((released || choked) && vs.stage < 5) {
            vs.stage = 5;
            vs.stageFrames = 0;
            if (choked) {
                // Fast ~10 ms exponential choke fade
                vs.releaseMult = std::min(vs.releaseMult, std::exp(-kLn100dB / 480.0f));
            }
            if (vs.modStage < 5) {
                vs.modStage = 5;
                vs.modStageFrames = 0;
                vs.modRelStart = vs.modVal;
            }
        }

        const bool looping = (z.sampleMode == 1) || (z.sampleMode == 3 && vs.stage < 5);
        const double loopStartD = double(z.loopStart);
        const double loopEndD = double(z.loopEnd);
        const double loopLenD = loopEndD - loopStartD;
        const double lenD = double(len);
        const float vibSemis = z.vibPitchSemis + modWheel * 0.45f;
        const float vibAmp = std::fabs(vibSemis) > 0.002f ? (vibSemis * 0.057762265f) : 0.0f;
        const float vibStep = z.vibFreqHz * kInvSampleRate;
        const bool hasFilter = (z.filterFcCents < 13000.0f) || (z.modEnvToFilterFc != 0.0f);
        const float sust = z.sustainLevel;

        double pos = vs.pos;
        float lpf = vs.lpfState;
        float lpfA = vs.lpfAlpha;
        float vph = vs.vibPhase;
        const float atkStep = 1.0f / float(vs.attackFrames);

        auto advanceModEnv = [&](uint32_t nSteps) {
            switch (vs.modStage) {
                case 0:
                    vs.modVal = 0.0f;
                    vs.modStageFrames += nSteps;
                    if (vs.modStageFrames >= vs.modDelayFrames) { vs.modStage = 1; vs.modStageFrames = 0; }
                    break;
                case 1:
                    vs.modStageFrames += nSteps;
                    if (vs.modStageFrames >= vs.modAttackFrames) {
                        vs.modVal = 1.0f;
                        vs.modStage = vs.modHoldFrames > 0 ? 2 : 3;
                        vs.modStageFrames = 0;
                    } else {
                        vs.modVal = float(vs.modStageFrames) / float(vs.modAttackFrames);
                    }
                    break;
                case 2:
                    vs.modVal = 1.0f;
                    vs.modStageFrames += nSteps;
                    if (vs.modStageFrames >= vs.modHoldFrames) { vs.modStage = 3; vs.modStageFrames = 0; }
                    break;
                case 3:
                    vs.modStageFrames += nSteps;
                    if (vs.modStageFrames >= vs.modDecayFrames) {
                        vs.modVal = z.modSustain;
                        vs.modStage = 4;
                        vs.modStageFrames = 0;
                    } else {
                        const float t = float(vs.modStageFrames) / float(vs.modDecayFrames);
                        vs.modVal = z.modSustain + (1.0f - z.modSustain) * (1.0f - t);
                    }
                    break;
                case 4:
                    vs.modVal = z.modSustain;
                    break;
                case 5:
                    vs.modStageFrames += nSteps;
                    if (vs.modStageFrames >= vs.modReleaseFrames) { vs.modVal = 0.0f; vs.modStage = 6; }
                    else vs.modVal = vs.modRelStart * (1.0f - float(vs.modStageFrames) / float(vs.modReleaseFrames));
                    break;
                default:
                    vs.modVal = 0.0f;
                    break;
            }
        };

        for (size_t i = 0; i < seg; ++i) {
            // Update ModEnv & dynamic LPF cutoff every 16 frames (~0.33 ms, zero overhead).
            if (hasFilter && (i & 15u) == 0u) {
                advanceModEnv(i == 0 ? 1u : 16u);
                const float fc = z.filterFcCents + vs.modVal * z.modEnvToFilterFc + vs.velFilterOffset;
                lpfA = filterCentsToAlpha(fc);
            }

            // Advance Volume AHDSR envelope (exponential dB decay & release).
            switch (vs.stage) {
                case 0: // Delay
                    vs.envVal = 0.0f;
                    if (++vs.stageFrames >= vs.delayFrames) { vs.stage = 1; vs.stageFrames = 0; }
                    break;
                case 1: // Attack (convex/linear ramp)
                    vs.envVal += atkStep;
                    if (++vs.stageFrames >= vs.attackFrames || vs.envVal >= 1.0f) {
                        vs.envVal = 1.0f;
                        vs.stage = vs.holdFrames > 0 ? 2 : 3;
                        vs.stageFrames = 0;
                    }
                    break;
                case 2: // Hold
                    vs.envVal = 1.0f;
                    if (++vs.stageFrames >= vs.holdFrames) { vs.stage = 3; vs.stageFrames = 0; }
                    break;
                case 3: // Exponential dB Decay (-100 dB over decaySec)
                    vs.envVal *= vs.decayMult;
                    if (vs.envVal <= sust || vs.envVal <= kSilenceFloor) {
                        vs.envVal = sust;
                        vs.stage = (sust <= kSilenceFloor) ? 6 : 4;
                    }
                    break;
                case 4: // Sustain
                    vs.envVal = sust;
                    break;
                case 5: // Exponential dB Release (-100 dB over releaseSec)
                    vs.envVal *= vs.releaseMult;
                    if (vs.envVal <= kSilenceFloor) {
                        vs.envVal = 0.0f;
                        vs.stage = 6;
                    }
                    break;
                default:
                    vs.pos = pos; vs.lpfState = lpf; vs.lpfAlpha = lpfA; vs.vibPhase = vph;
                    return false;
            }
            if (vs.stage >= 6) {
                vs.pos = pos; vs.lpfState = lpf; vs.lpfAlpha = lpfA; vs.vibPhase = vph;
                return false;
            }

            if (vs.stage > 0) {
                if (looping && loopLenD > 0.0 && pos >= loopEndD) {
                    pos -= loopLenD * std::floor((pos - loopStartD) / loopLenD + 1.0);
                    if (pos < loopStartD) pos = loopStartD;
                }
                if (pos >= lenD) {
                    vs.stage = 6;
                    vs.pos = pos; vs.lpfState = lpf; vs.lpfAlpha = lpfA; vs.vibPhase = vph;
                    return false;
                }

                if (mixL) {
                    const uint32_t idx0 = uint32_t(pos);
                    uint32_t idx1 = idx0 + 1u;
                    if (looping && idx1 >= z.loopEnd) idx1 = z.loopStart;
                    else if (idx1 >= len) idx1 = len - 1u;
                    const float frac = float(pos - double(idx0));
                    float s = float(smpl[idx0]) + (float(smpl[idx1]) - float(smpl[idx0])) * frac;
                    if (lpfA < 0.995f) {
                        lpf += lpfA * (s - lpf);
                        s = lpf;
                    }
                    const float out = s * vs.envVal;
                    mixL[i] += double(out * gainL);
                    mixR[i] += double(out * gainR);
                    if (doRev) {
                        revL[i] += double(out * rGainL);
                        revR[i] += double(out * rGainR);
                    }
                }

                float step = vs.stepBase * bendScale;
                if (vibAmp != 0.0f) {
                    if (vs.ageFrames >= vs.vibDelayFrames) {
                        step *= (1.0f + vibAmp * std::sin(vph * 6.2831853f));
                        vph += vibStep;
                        if (vph >= 1.0f) vph -= 1.0f;
                    }
                }
                ++vs.ageFrames;
                pos += double(step);
            }
        }

        vs.pos = pos;
        vs.lpfState = lpf;
        vs.lpfAlpha = lpfA;
        vs.vibPhase = vph;
        return vs.stage < 6;
    }
};

} // namespace j2me_sf2
#endif
