#ifndef J2ME_SF2_SYNTH_H
#define J2ME_SF2_SYNTH_H
// Original zero-dependency SoundFont 2.01 (.sf2) loader and real-time wavetable
// synthesizer for 48 kHz stereo output. Strictly bounds-checked against
// malformed/truncated files and capped at 32 MiB for PS Vita RAM safety.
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
    float delaySec = 0.0f;
    float attackSec = 0.002f;
    float holdSec = 0.0f;
    float decaySec = 0.002f;
    float sustainLevel = 1.0f;   // 0..1 linear sustain plateau
    float releaseSec = 0.02f;
    float filterAlpha = 1.0f;    // 1-pole LPF alpha in (0..1], 1.0 = bypass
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
    float relStartEnv = 0.0f;
    float lpfState = 0.0f;
    float vibPhase = 0.0f;
    uint8_t stage = 0;       // 0=delay, 1=attack, 2=hold, 3=decay, 4=sustain, 5=release, 6=done
    uint32_t stageFrames = 0;
    uint32_t delayFrames = 0;
    uint32_t attackFrames = 1;
    uint32_t holdFrames = 0;
    uint32_t decayFrames = 1;
    uint32_t releaseFrames = 1;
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

    struct GenSet {
        int32_t startOff = 0, endOff = 0, loopStartOff = 0, loopEndOff = 0;
        int32_t filterFc = 13500;
        int32_t pan = 0;
        int32_t delayTc = -12000;
        int32_t attackTc = -12000;
        int32_t holdTc = -12000;
        int32_t decayTc = -12000;
        int32_t sustainCb = 0;
        int32_t releaseTc = -12000;
        int32_t attenuationCb = 0;
        int32_t coarseTune = 0;
        int32_t fineTune = 0;
        int32_t scaleTuning = 100;
        int32_t sampleModes = 0;
        int32_t exclusiveClass = 0;
        int32_t overridingRootKey = -1;
        int32_t keyOverride = -1;
        int32_t velOverride = -1;
        int32_t instrument = -1;
        int32_t sampleId = -1;
        uint8_t keyLo = 0, keyHi = 127;
        uint8_t velLo = 0, velHi = 127;
        bool hasKeyRange = false, hasVelRange = false;
    };

    static void applyGen(GenSet& g, uint16_t op, int16_t amt, bool additive) noexcept {
        const uint16_t uamt = uint16_t(amt);
        auto setOrAdd = [&](int32_t& dst, int32_t val) {
            if (additive) dst += val; else dst = val;
        };
        switch (op) {
            case 0:  setOrAdd(g.startOff, amt); break;
            case 1:  setOrAdd(g.endOff, amt); break;
            case 2:  setOrAdd(g.loopStartOff, amt); break;
            case 3:  setOrAdd(g.loopEndOff, amt); break;
            case 4:  setOrAdd(g.startOff, int32_t(amt) * 32768); break;
            case 8:  setOrAdd(g.filterFc, amt); break;
            case 12: setOrAdd(g.endOff, int32_t(amt) * 32768); break;
            case 17: setOrAdd(g.pan, amt); break;
            case 33: setOrAdd(g.delayTc, amt); break;
            case 34: setOrAdd(g.attackTc, amt); break;
            case 35: setOrAdd(g.holdTc, amt); break;
            case 36: setOrAdd(g.decayTc, amt); break;
            case 37: setOrAdd(g.sustainCb, amt); break;
            case 38: setOrAdd(g.releaseTc, amt); break;
            case 41: if (!additive) g.instrument = int32_t(uamt); break;
            case 43: {
                const uint8_t lo = uint8_t(uamt & 0xffu);
                const uint8_t hi = uint8_t((uamt >> 8) & 0xffu);
                if (!additive || !g.hasKeyRange) { g.keyLo = lo; g.keyHi = hi; g.hasKeyRange = true; }
                else { g.keyLo = std::max(g.keyLo, lo); g.keyHi = std::min(g.keyHi, hi); }
                break;
            }
            case 44: {
                const uint8_t lo = uint8_t(uamt & 0xffu);
                const uint8_t hi = uint8_t((uamt >> 8) & 0xffu);
                if (!additive || !g.hasVelRange) { g.velLo = lo; g.velHi = hi; g.hasVelRange = true; }
                else { g.velLo = std::max(g.velLo, lo); g.velHi = std::min(g.velHi, hi); }
                break;
            }
            case 45: setOrAdd(g.loopStartOff, int32_t(amt) * 32768); break;
            case 46: if (!additive) g.keyOverride = amt; break;
            case 47: if (!additive) g.velOverride = amt; break;
            case 48: setOrAdd(g.attenuationCb, amt); break;
            case 50: setOrAdd(g.loopEndOff, int32_t(amt) * 32768); break;
            case 51: setOrAdd(g.coarseTune, amt); break;
            case 52: setOrAdd(g.fineTune, amt); break;
            case 53: if (!additive) g.sampleId = int32_t(uamt); break;
            case 54: if (!additive) g.sampleModes = int32_t(uamt); break;
            case 56: setOrAdd(g.scaleTuning, amt); break;
            case 57: if (!additive) g.exclusiveClass = int32_t(uamt); break;
            case 58: if (!additive) g.overridingRootKey = amt; break;
            default: break;
        }
    }

    static GenSet mergePresetIntoInst(const GenSet& inst, const GenSet& preset) noexcept {
        GenSet out = inst;
        // Preset generators are relative offsets (except key/vel ranges which intersect).
        out.filterFc += (preset.filterFc - 13500);
        out.pan += preset.pan;
        if (preset.delayTc != -12000) out.delayTc += preset.delayTc;
        if (preset.attackTc != -12000) out.attackTc += preset.attackTc;
        if (preset.holdTc != -12000) out.holdTc += preset.holdTc;
        if (preset.decayTc != -12000) out.decayTc += preset.decayTc;
        out.sustainCb += preset.sustainCb;
        if (preset.releaseTc != -12000) out.releaseTc += preset.releaseTc;
        out.attenuationCb += preset.attenuationCb;
        out.coarseTune += preset.coarseTune;
        out.fineTune += preset.fineTune;
        out.scaleTuning += (preset.scaleTuning - 100);
        if (preset.hasKeyRange) {
            out.keyLo = std::max(out.keyLo, preset.keyLo);
            out.keyHi = std::min(out.keyHi, preset.keyHi);
        }
        if (preset.hasVelRange) {
            out.velLo = std::max(out.velLo, preset.velLo);
            out.velHi = std::min(out.velHi, preset.velHi);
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
        samples_.clear();
        samples_.shrink_to_fit();
        presets_.clear();
        presets_.shrink_to_fit();
        zones_.clear();
        zones_.shrink_to_fit();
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

        // Pre-resolve instrument zones once per instrument for fast preset flattening.
        std::vector<std::vector<GenSet>> instZones(nInst > 0 ? nInst - 1 : 0);
        for (size_t ii = 0; ii + 1 < nInst; ++ii) {
            const size_t b0 = insts[ii].bagNdx;
            const size_t b1 = insts[ii + 1].bagNdx;
            if (b0 > b1 || b1 >= nIbag) continue;
            GenSet globalInst{};
            bool hasGlobal = false;
            for (size_t bi = b0; bi < b1; ++bi) {
                const size_t g0 = ibags[bi].genNdx;
                const size_t g1 = ibags[bi + 1].genNdx;
                if (g0 > g1 || g1 > nIgen) continue;
                GenSet z = hasGlobal ? globalInst : GenSet{};
                for (size_t gi = g0; gi < g1; ++gi) {
                    applyGen(z, igens[gi].op, igens[gi].amt, false);
                }
                if (bi == b0 && z.sampleId < 0) {
                    globalInst = z;
                    hasGlobal = true;
                } else if (z.sampleId >= 0 && size_t(z.sampleId) + 1 < nShdr) {
                    instZones[ii].push_back(z);
                }
            }
        }

        // Copy 16-bit LE samples into memory (portable little-endian load).
        samples_.resize(nSamples);
        for (size_t i = 0; i < nSamples; ++i) {
            samples_[i] = sle16(smplPtr + i * 2u);
        }

        // Resolve all presets into flat ResolvedZone ranges.
        presets_.reserve(nPhdr > 0 ? nPhdr - 1 : 0);
        for (size_t pi = 0; pi + 1 < nPhdr; ++pi) {
            const size_t b0 = phdrs[pi].bagNdx;
            const size_t b1 = phdrs[pi + 1].bagNdx;
            if (b0 > b1 || b1 >= nPbag) continue;
            Preset pr{};
            pr.bank = phdrs[pi].bank;
            pr.program = phdrs[pi].preset;
            pr.zoneOffset = uint32_t(zones_.size());

            GenSet globalPreset{};
            bool hasGlobal = false;
            for (size_t bi = b0; bi < b1; ++bi) {
                const size_t g0 = pbags[bi].genNdx;
                const size_t g1 = pbags[bi + 1].genNdx;
                if (g0 > g1 || g1 > nPgen) continue;
                GenSet pz = hasGlobal ? globalPreset : GenSet{};
                for (size_t gi = g0; gi < g1; ++gi) {
                    applyGen(pz, pgens[gi].op, pgens[gi].amt, false);
                }
                if (bi == b0 && pz.instrument < 0) {
                    globalPreset = pz;
                    hasGlobal = true;
                    continue;
                }
                if (pz.instrument < 0 || size_t(pz.instrument) >= instZones.size()) continue;
                for (const GenSet& iz : instZones[size_t(pz.instrument)]) {
                    const GenSet mg = mergePresetIntoInst(iz, pz);
                    if (mg.keyLo > mg.keyHi || mg.velLo > mg.velHi) continue;
                    if (mg.sampleId < 0 || size_t(mg.sampleId) + 1 >= nShdr) continue;
                    const RawShdr& sh = shdrs[size_t(mg.sampleId)];
                    // Skip ROM samples (bit 15 set) or empty sample descriptors.
                    if ((sh.sampleType & 0x8000u) != 0) continue;
                    const int64_t sStart = int64_t(sh.start) + mg.startOff;
                    const int64_t sEnd = int64_t(sh.end) + mg.endOff;
                    if (sStart < 0 || sEnd <= sStart || uint64_t(sEnd) > nSamples) continue;
                    int64_t lStart = int64_t(sh.startLoop) + mg.loopStartOff;
                    int64_t lEnd = int64_t(sh.endLoop) + mg.loopEndOff;
                    uint8_t mode = uint8_t(mg.sampleModes & 3);
                    if (mode == 2) mode = 0; // SF2 spec: 2 is unused -> no loop
                    if (mode != 0) {
                        if (lStart < sStart || lEnd <= lStart || lEnd > sEnd) mode = 0;
                    }
                    if (zones_.size() >= 65536u) break;

                    ResolvedZone rz{};
                    rz.sampleStart = uint32_t(sStart);
                    rz.sampleEnd = uint32_t(sEnd);
                    rz.loopStart = mode ? uint32_t(lStart - sStart) : 0u;
                    rz.loopEnd = mode ? uint32_t(lEnd - sStart) : 0u;
                    rz.sampleRate = (sh.sampleRate >= 1000u && sh.sampleRate <= 192000u) ? sh.sampleRate : 44100u;
                    rz.sampleMode = mode;
                    rz.exclusiveClass = uint8_t(std::max<int32_t>(0, std::min<int32_t>(127, mg.exclusiveClass)));
                    rz.keyLo = mg.keyLo;
                    rz.keyHi = mg.keyHi;
                    rz.velLo = mg.velLo;
                    rz.velHi = mg.velHi;
                    int root = (mg.overridingRootKey >= 0 && mg.overridingRootKey <= 127)
                        ? mg.overridingRootKey
                        : (sh.originalPitch <= 127 ? int(sh.originalPitch) : 60);
                    rz.rootKey = int8_t(root);
                    rz.keyOverride = (mg.keyOverride >= 0 && mg.keyOverride <= 127) ? int8_t(mg.keyOverride) : int8_t(-1);
                    rz.velOverride = (mg.velOverride >= 0 && mg.velOverride <= 127) ? int8_t(mg.velOverride) : int8_t(-1);
                    rz.coarseTune = int16_t(std::max<int32_t>(-120, std::min<int32_t>(120, mg.coarseTune)));
                    rz.fineTune = int16_t(std::max<int32_t>(-1200, std::min<int32_t>(1200, mg.fineTune + int32_t(sh.pitchCorrection))));
                    rz.scaleTuning = int16_t(std::max<int32_t>(0, std::min<int32_t>(1200, mg.scaleTuning)));
                    // FluidSynth / SoundBlaster 0.4x centibel attenuation scaling (prevents overly quiet SF2s).
                    const int32_t attCb = std::max<int32_t>(0, std::min<int32_t>(1440, mg.attenuationCb));
                    rz.attenuation = std::pow(10.0f, -float(attCb) * (0.4f / 200.0f));
                    rz.panOffset = std::max(-1.0f, std::min(1.0f, float(mg.pan) * (1.0f / 500.0f)));
                    rz.delaySec = timecentsToSec(mg.delayTc, 0.0f, 5.0f);
                    rz.attackSec = timecentsToSec(mg.attackTc, 0.0015f, 10.0f);
                    rz.holdSec = timecentsToSec(mg.holdTc, 0.0f, 10.0f);
                    rz.decaySec = timecentsToSec(mg.decayTc, 0.002f, 20.0f);
                    const int32_t sustCb = std::max<int32_t>(0, std::min<int32_t>(1000, mg.sustainCb));
                    rz.sustainLevel = sustCb >= 960 ? 0.0f : std::pow(10.0f, -float(sustCb) * (1.0f / 200.0f));
                    rz.releaseSec = timecentsToSec(mg.releaseTc, 0.006f, 12.0f);
                    // 1-pole low-pass filter from initialFilterFc (in absolute cents).
                    if (mg.filterFc >= 13000) {
                        rz.filterAlpha = 1.0f;
                    } else {
                        const float fcHz = std::max(20.0f, std::min(20000.0f, 8.1757989f * std::pow(2.0f, float(mg.filterFc) * (1.0f / 1200.0f))));
                        const float rc = 1.0f / (6.2831853f * fcHz);
                        const float dt = kInvSampleRate;
                        rz.filterAlpha = std::max(0.01f, std::min(1.0f, dt / (rc + dt)));
                    }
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

    // Collect up to kMaxZonesPerNote matching zones for (bank, program, note, velocity).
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

    void initVoice(VoiceState& vs, const ResolvedZone& z, int note) const noexcept {
        vs = VoiceState{};
        vs.zone = &z;
        const int effNote = z.keyOverride >= 0 ? int(z.keyOverride) : note;
        const double semitones = double(effNote - int(z.rootKey)) * (double(z.scaleTuning) * 0.01)
                               + double(z.coarseTune) + double(z.fineTune) * 0.01;
        const double pitchRatio = std::pow(2.0, semitones / 12.0);
        vs.stepBase = float(pitchRatio * (double(z.sampleRate) / double(kSampleRate)));
        vs.delayFrames = uint32_t(z.delaySec * float(kSampleRate));
        vs.attackFrames = std::max<uint32_t>(16u, uint32_t(z.attackSec * float(kSampleRate)));
        vs.holdFrames = uint32_t(z.holdSec * float(kSampleRate));
        vs.decayFrames = std::max<uint32_t>(32u, uint32_t(z.decaySec * float(kSampleRate)));
        vs.releaseFrames = std::max<uint32_t>(128u, uint32_t(z.releaseSec * float(kSampleRate)));
        vs.stage = vs.delayFrames > 0 ? 0 : 1;
    }

    // Render `seg` samples of one SoundFont voice into mixL/mixR. Returns false when voice finishes.
    bool renderVoice(
        VoiceState& vs,
        bool released,
        bool choked,
        float bendScale,
        float modWheel,
        float baseGain,
        float chPan, // 0..1 (pan/127)
        size_t seg,
        double* mixL,
        double* mixR
    ) const noexcept {
        if (!vs.zone || vs.stage >= 6 || seg == 0) return false;
        const ResolvedZone& z = *vs.zone;
        const int16_t* const smpl = samples_.data() + z.sampleStart;
        const uint32_t len = z.sampleEnd - z.sampleStart;
        if (len == 0) return false;

        // Combine channel pan (0..1 -> -1..+1) with SF2 zone pan (-1..+1), equal-power pan law.
        const float combinedPan = std::max(-1.0f, std::min(1.0f, (chPan * 2.0f - 1.0f) + z.panOffset));
        const float panNorm = 0.5f * (combinedPan + 1.0f);
        const float panL = std::sqrt(std::max(0.0f, 1.0f - panNorm));
        const float panR = std::sqrt(std::max(0.0f, panNorm));
        const float gain = baseGain * z.attenuation * (1.0f / 32768.0f);
        const float gainL = gain * panL;
        const float gainR = gain * panR;

        if ((released || choked) && vs.stage < 5) {
            vs.stage = 5;
            vs.stageFrames = 0;
            vs.relStartEnv = vs.envVal;
            if (choked) vs.releaseFrames = std::min<uint32_t>(vs.releaseFrames, 512u); // ~10.6 ms choke fade
        }

        const bool looping = (z.sampleMode == 1) || (z.sampleMode == 3 && vs.stage < 5);
        const double loopStartD = double(z.loopStart);
        const double loopEndD = double(z.loopEnd);
        const double loopLenD = loopEndD - loopStartD;
        const double lenD = double(len);
        const float vibAmp = modWheel > 0.005f ? (modWheel * 0.025f) : 0.0f; // ~0.43 semitone max vibrato
        constexpr float kVibStep = 5.5f * kInvSampleRate;
        const float lpfA = z.filterAlpha;
        const bool useLpf = lpfA < 0.995f;

        double pos = vs.pos;
        float lpf = vs.lpfState;
        float vph = vs.vibPhase;
        const float sust = z.sustainLevel;

        for (size_t i = 0; i < seg; ++i) {
            // Advance AHDSR volume envelope.
            switch (vs.stage) {
                case 0: // Delay
                    vs.envVal = 0.0f;
                    if (++vs.stageFrames >= vs.delayFrames) { vs.stage = 1; vs.stageFrames = 0; }
                    break;
                case 1: // Attack
                    ++vs.stageFrames;
                    vs.envVal = float(vs.stageFrames) / float(vs.attackFrames);
                    if (vs.stageFrames >= vs.attackFrames) {
                        vs.envVal = 1.0f;
                        vs.stage = vs.holdFrames > 0 ? 2 : 3;
                        vs.stageFrames = 0;
                    }
                    break;
                case 2: // Hold
                    vs.envVal = 1.0f;
                    if (++vs.stageFrames >= vs.holdFrames) { vs.stage = 3; vs.stageFrames = 0; }
                    break;
                case 3: { // Decay (exponential-like curve toward sustain)
                    ++vs.stageFrames;
                    const float t = float(vs.stageFrames) / float(vs.decayFrames);
                    const float curve = (1.0f - t) * (1.0f - t);
                    vs.envVal = sust + (1.0f - sust) * curve;
                    if (vs.stageFrames >= vs.decayFrames) {
                        vs.envVal = sust;
                        vs.stage = (sust <= 0.0005f) ? 6 : 4;
                        vs.stageFrames = 0;
                    }
                    break;
                }
                case 4: // Sustain
                    vs.envVal = sust;
                    break;
                case 5: { // Release
                    ++vs.stageFrames;
                    if (vs.stageFrames >= vs.releaseFrames || vs.relStartEnv <= 0.0002f) {
                        vs.envVal = 0.0f;
                        vs.stage = 6;
                    } else {
                        const float rem = 1.0f - float(vs.stageFrames) / float(vs.releaseFrames);
                        vs.envVal = vs.relStartEnv * rem * rem;
                    }
                    break;
                }
                default:
                    vs.pos = pos; vs.lpfState = lpf; vs.vibPhase = vph;
                    return false;
            }
            if (vs.stage >= 6) {
                vs.pos = pos; vs.lpfState = lpf; vs.vibPhase = vph;
                return false;
            }

            if (vs.stage > 0) {
                if (looping && loopLenD > 0.0 && pos >= loopEndD) {
                    pos -= loopLenD * std::floor((pos - loopStartD) / loopLenD + 1.0);
                    if (pos < loopStartD) pos = loopStartD;
                }
                if (pos >= lenD) {
                    vs.stage = 6;
                    vs.pos = pos; vs.lpfState = lpf; vs.vibPhase = vph;
                    return false;
                }

                if (mixL) {
                    const uint32_t idx0 = uint32_t(pos);
                    uint32_t idx1 = idx0 + 1u;
                    if (looping && idx1 >= z.loopEnd) idx1 = z.loopStart;
                    else if (idx1 >= len) idx1 = len - 1u;
                    const float frac = float(pos - double(idx0));
                    float s = float(smpl[idx0]) + (float(smpl[idx1]) - float(smpl[idx0])) * frac;
                    if (useLpf) {
                        lpf += lpfA * (s - lpf);
                        s = lpf;
                    }
                    const float out = s * vs.envVal;
                    mixL[i] += double(out * gainL);
                    mixR[i] += double(out * gainR);
                }

                float step = vs.stepBase * bendScale;
                if (vibAmp > 0.0f) {
                    step *= (1.0f + vibAmp * std::sin(vph * 6.2831853f));
                    vph += kVibStep;
                    if (vph >= 1.0f) vph -= 1.0f;
                }
                pos += double(step);
            }
        }

        vs.pos = pos;
        vs.lpfState = lpf;
        vs.vibPhase = vph;
        return vs.stage < 6;
    }
};

} // namespace j2me_sf2
#endif
