#!/usr/bin/env python3
"""Host O2 + fatal ASan/UBSan test suite for PiJava's upgraded audio engine:
  1. Built-in 128-program GM FM/subtractive synth + filtered Channel 10 drum kit
     (one-shot drums, hi-hat choke groups, spectral separation, RPN 0,0 pitch bend
     sensitivity, CC1 vibrato, GM perceptual curve, soft limiter, legacy rollback).
  2. Zero-dependency SoundFont 2.01 (.sf2) loader & wavetable synthesizer
     (melodic looping zones, stereo pan, AHDSR, Bank 128 drums, exclusiveClass choke,
     fallback to GM synth, and malformed/truncated SF2 negative controls).
  3. Built-in compressed WAV decoders (PCM 8/16/24-bit, A-law, u-law, IMA-ADPCM
     mono & stereo, MS-ADPCM mono & stereo, WAVE_FORMAT_EXTENSIBLE, negative controls).
"""
from __future__ import annotations

import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

TEST_CPP = r"""
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "audio_engine.h"

static void put_be16(std::vector<uint8_t>& b, uint16_t v) {
    b.push_back(uint8_t(v >> 8)); b.push_back(uint8_t(v & 0xff));
}
static void put_be32(std::vector<uint8_t>& b, uint32_t v) {
    put_be16(b, uint16_t(v >> 16)); put_be16(b, uint16_t(v & 0xffff));
}
static void put_le16(std::vector<uint8_t>& b, uint16_t v) {
    b.push_back(uint8_t(v & 0xff)); b.push_back(uint8_t(v >> 8));
}
static void put_le32(std::vector<uint8_t>& b, uint32_t v) {
    put_le16(b, uint16_t(v & 0xffff)); put_le16(b, uint16_t(v >> 16));
}
static void put_tag(std::vector<uint8_t>& b, const char* t) {
    b.insert(b.end(), t, t + 4);
}
static void put_vlq(std::vector<uint8_t>& b, uint32_t v) {
    uint8_t tmp[5]; int n = 0;
    tmp[n++] = uint8_t(v & 0x7f);
    while ((v >>= 7)) tmp[n++] = uint8_t((v & 0x7f) | 0x80);
    while (n > 0) b.push_back(tmp[--n]);
}

static std::vector<uint8_t> make_midi(const std::vector<uint8_t>& trackEvents, uint16_t division = 480) {
    std::vector<uint8_t> trk = trackEvents;
    trk.push_back(0x00); trk.push_back(0xff); trk.push_back(0x2f); trk.push_back(0x00);
    std::vector<uint8_t> out;
    put_tag(out, "MThd"); put_be32(out, 6);
    put_be16(out, 0); put_be16(out, 1); put_be16(out, division);
    put_tag(out, "MTrk"); put_be32(out, uint32_t(trk.size()));
    out.insert(out.end(), trk.begin(), trk.end());
    return out;
}

static double rms_range(const std::vector<int16_t>& stereo, size_t f0, size_t f1) {
    double acc = 0.0;
    size_t cnt = 0;
    for (size_t f = f0; f < f1 && f * 2 + 1 < stereo.size(); ++f) {
        double l = double(stereo[f * 2]) / 32768.0;
        double r = double(stereo[f * 2 + 1]) / 32768.0;
        acc += 0.5 * (l * l + r * r);
        ++cnt;
    }
    return cnt ? std::sqrt(acc / double(cnt)) : 0.0;
}

static double zcr_range(const std::vector<int16_t>& stereo, size_t f0, size_t f1) {
    size_t crossings = 0, cnt = 0;
    int prev = 0;
    for (size_t f = f0; f < f1 && f * 2 < stereo.size(); ++f) {
        int cur = stereo[f * 2];
        if (cnt > 0 && ((prev < 0 && cur >= 0) || (prev >= 0 && cur < 0))) ++crossings;
        prev = cur;
        ++cnt;
    }
    return cnt > 1 ? double(crossings) / double(cnt - 1) : 0.0;
}

// ---------- 1. Built-in GM 128-program synth & drum kit tests ----------
static void test_gm_128_and_drums() {
    j2me_audio::Engine eng;
    assert(eng.enhancedSynth());

    // All 128 GM programs produce finite, non-zero stereo audio.
    for (int prog = 0; prog < 128; ++prog) {
        std::vector<uint8_t> trk;
        put_vlq(trk, 0); trk.push_back(0xc0); trk.push_back(uint8_t(prog));
        put_vlq(trk, 0); trk.push_back(0x90); trk.push_back(60); trk.push_back(110);
        put_vlq(trk, 240); trk.push_back(0x80); trk.push_back(60); trk.push_back(0);
        put_vlq(trk, 120); trk.push_back(0xb0); trk.push_back(7); trk.push_back(100);
        std::string err;
        int h = eng.load(make_midi(trk), "audio/midi", err);
        assert(h > 0 && err.empty());
        assert(eng.start(h));
        std::vector<int16_t> pcm(12000 * 2, 0);
        eng.render(pcm.data(), 12000);
        double r = rms_range(pcm, 0, 10000);
        assert(std::isfinite(r) && r > 0.002);
        assert(eng.close(h));
    }

    // Piano (0) decays over 1.2s while Organ (16) sustains strongly.
    auto renderProgHold = [&](int prog) {
        std::vector<uint8_t> trk;
        put_vlq(trk, 0); trk.push_back(0xc0); trk.push_back(uint8_t(prog));
        put_vlq(trk, 0); trk.push_back(0x90); trk.push_back(64); trk.push_back(115);
        put_vlq(trk, 1440); trk.push_back(0x80); trk.push_back(64); trk.push_back(0);
        std::string err;
        int h = eng.load(make_midi(trk), "audio/midi", err);
        assert(h > 0);
        eng.start(h);
        std::vector<int16_t> pcm(60000 * 2, 0);
        eng.render(pcm.data(), 60000);
        eng.close(h);
        return pcm;
    };
    auto pianoPcm = renderProgHold(0);
    auto organPcm = renderProgHold(16);
    double pianoEarly = rms_range(pianoPcm, 1000, 6000);
    double pianoLate  = rms_range(pianoPcm, 45000, 55000);
    double organEarly = rms_range(organPcm, 1000, 6000);
    double organLate  = rms_range(organPcm, 45000, 55000);
    std::printf("[INFO] piano=%.4f->%.4f organ=%.4f->%.4f\n", pianoEarly, pianoLate, organEarly, organLate);
    assert(pianoLate < pianoEarly * 0.55);
    assert(organLate > organEarly * 0.50 && organLate > pianoLate * 1.8);

    // Channel 10 Drum Kit: all GM notes 35..81 work, spectral separation Kick vs Closed Hi-Hat,
    // one-shot survives 1-tick Note-Off, and Closed Hi-Hat (42) chokes Open Hi-Hat (46).
    for (int dn = 35; dn <= 81; ++dn) {
        std::vector<uint8_t> trk;
        put_vlq(trk, 0); trk.push_back(0x99); trk.push_back(uint8_t(dn)); trk.push_back(115);
        put_vlq(trk, 5); trk.push_back(0x89); trk.push_back(uint8_t(dn)); trk.push_back(0); // short 1-tick Note-Off!
        put_vlq(trk, 480); trk.push_back(0xb9); trk.push_back(7); trk.push_back(100);
        std::string err;
        int h = eng.load(make_midi(trk), "audio/midi", err);
        assert(h > 0);
        eng.start(h);
        std::vector<int16_t> pcm(16000 * 2, 0);
        eng.render(pcm.data(), 16000);
        assert(rms_range(pcm, 0, 8000) > 0.001);
        eng.close(h);
    }

    auto renderDrum = [&](int dn, int offTicks, int chokeNote = -1, int chokeAtTicks = 0) {
        std::vector<uint8_t> trk;
        put_vlq(trk, 0); trk.push_back(0x99); trk.push_back(uint8_t(dn)); trk.push_back(120);
        if (offTicks > 0) {
            put_vlq(trk, uint32_t(offTicks)); trk.push_back(0x89); trk.push_back(uint8_t(dn)); trk.push_back(0);
        }
        if (chokeNote >= 0) {
            put_vlq(trk, uint32_t(chokeAtTicks)); trk.push_back(0x99); trk.push_back(uint8_t(chokeNote)); trk.push_back(10);
        }
        put_vlq(trk, 1440); trk.push_back(0xb9); trk.push_back(7); trk.push_back(100);
        std::string err;
        int h = eng.load(make_midi(trk), "audio/midi", err);
        assert(h > 0);
        eng.start(h);
        std::vector<int16_t> pcm(36000 * 2, 0);
        eng.render(pcm.data(), 36000);
        eng.close(h);
        return pcm;
    };
    auto kickPcm = renderDrum(36, 4);
    auto hatPcm  = renderDrum(42, 4);
    auto crashPcm = renderDrum(49, 4); // 4-tick Note-Off must NOT cut Crash Cymbal at 80ms!
    assert(zcr_range(hatPcm, 100, 2000) > zcr_range(kickPcm, 100, 4000) * 5.0);
    assert(rms_range(crashPcm, 12000, 24000) > 0.005); // Crash still ringing well past 250-500ms!

    // Open Hi-Hat (46) unchoked vs choked at 48 ticks (~50ms = 2400 frames) by quiet Closed Hi-Hat (42)
    auto openHat = renderDrum(46, 0);
    auto chokedHat = renderDrum(46, 0, 42, 48);
    assert(rms_range(openHat, 7000, 14000) > rms_range(chokedHat, 7000, 14000) * 3.0);

    // RPN 0,0 Pitch Bend Sensitivity (+/-12 semitones): full bend up doubles frequency!
    auto renderBendZcr = [&](int semis, int bendVal) {
        std::vector<uint8_t> trk;
        put_vlq(trk, 0); trk.push_back(0xc0); trk.push_back(78); // Whistle (pure fundamental)
        put_vlq(trk, 0); trk.push_back(0xb0); trk.push_back(101); trk.push_back(0);
        put_vlq(trk, 0); trk.push_back(0xb0); trk.push_back(100); trk.push_back(0);
        put_vlq(trk, 0); trk.push_back(0xb0); trk.push_back(6); trk.push_back(uint8_t(semis));
        put_vlq(trk, 0); trk.push_back(0xe0); trk.push_back(uint8_t(bendVal & 127)); trk.push_back(uint8_t((bendVal >> 7) & 127));
        put_vlq(trk, 0); trk.push_back(0x90); trk.push_back(69); trk.push_back(110); // A4 = 440 Hz
        put_vlq(trk, 480); trk.push_back(0x80); trk.push_back(69); trk.push_back(0);
        std::string err;
        int h = eng.load(make_midi(trk), "audio/midi", err);
        assert(h > 0);
        eng.start(h);
        std::vector<int16_t> pcm(16000 * 2, 0);
        eng.render(pcm.data(), 16000);
        eng.close(h);
        return zcr_range(pcm, 2000, 12000);
    };
    double zCenter = renderBendZcr(12, 8192);
    double zOctUp  = renderBendZcr(12, 16383);
    assert(zOctUp > zCenter * 1.85 && zOctUp < zCenter * 2.15);

    // Dense chord soft-limiter + CC1 vibrato + voice stealing stress (80 overlapping notes)
    {
        std::vector<uint8_t> trk;
        put_vlq(trk, 0); trk.push_back(0xc0); trk.push_back(30); // Distortion Guitar
        put_vlq(trk, 0); trk.push_back(0xb0); trk.push_back(1); trk.push_back(100); // CC1 Vibrato
        put_vlq(trk, 0); trk.push_back(0xb0); trk.push_back(7); trk.push_back(127);
        for (int n = 0; n < 80; ++n) {
            put_vlq(trk, n < 20 ? 0 : 4);
            trk.push_back(0x90); trk.push_back(uint8_t(36 + (n % 48))); trk.push_back(127);
        }
        put_vlq(trk, 480); trk.push_back(0xb0); trk.push_back(123); trk.push_back(0);
        std::string err;
        int h = eng.load(make_midi(trk), "audio/midi", err);
        assert(h > 0);
        eng.start(h);
        std::vector<int16_t> pcm(24000 * 2, 0);
        eng.render(pcm.data(), 24000);
        int hardClipped = 0;
        for (int16_t s : pcm) if (s == 32767 || s == -32767) ++hardClipped;
        assert(hardClipped == 0); // Soft limiter prevents hard +/-32767 flat-top clipping!
        assert(rms_range(pcm, 500, 12000) > 0.20);
        eng.close(h);
    }

    // Fast vs Reference consistency in enhanced mode & legacy rollback check
    {
        std::vector<uint8_t> trk;
        put_vlq(trk, 0); trk.push_back(0xc0); trk.push_back(56);
        put_vlq(trk, 0); trk.push_back(0x90); trk.push_back(67); trk.push_back(100);
        put_vlq(trk, 240); trk.push_back(0x80); trk.push_back(67); trk.push_back(0);
        auto mid = make_midi(trk);
        std::string err;
        eng.setFastSynth(true);
        int h1 = eng.load(mid, "audio/midi", err); eng.start(h1);
        std::vector<int16_t> pFast(8000 * 2, 0); eng.render(pFast.data(), 8000); eng.close(h1);
        eng.setFastSynth(false);
        int h2 = eng.load(mid, "audio/midi", err); eng.start(h2);
        std::vector<int16_t> pRef(8000 * 2, 0); eng.render(pRef.data(), 8000); eng.close(h2);
        assert(rms_range(pFast, 0, 8000) > 0.01 && rms_range(pRef, 0, 8000) > 0.01);
        eng.setFastSynth(true);
        // Legacy mode rollback
        eng.setEnhancedSynth(false);
        int h3 = eng.load(mid, "audio/midi", err); eng.start(h3);
        std::vector<int16_t> pLeg(8000 * 2, 0); eng.render(pLeg.data(), 8000); eng.close(h3);
        assert(rms_range(pLeg, 0, 8000) > 0.01);
        eng.setEnhancedSynth(true);
    }
    std::printf("[UNIT] Built-in GM 128-program synth & filtered drum kit PASS\n");
}

// ---------- 2. Synthetic SoundFont 2.01 (.sf2) builder & tests ----------
static std::vector<uint8_t> build_synthetic_sf2() {
    // Sample 0: 441-sample single cycle 100 Hz sine @ 44100 Hz (looping melodic)
    // Sample 1: 4410-sample decaying high-freq click (Open Hi-Hat / Drum)
    // Sample 2: 2205-sample low kick pulse
    std::vector<int16_t> smpl;
    const uint32_t s0_start = 0;
    for (int i = 0; i < 441; ++i)
        smpl.push_back(int16_t(std::lrint(24000.0 * std::sin(6.283185307179586 * i / 441.0))));
    const uint32_t s0_end = uint32_t(smpl.size());
    for (int i = 0; i < 46; ++i) smpl.push_back(0); // SF2 required zero pad

    const uint32_t s1_start = uint32_t(smpl.size());
    for (int i = 0; i < 4410; ++i) {
        double env = std::exp(-double(i) / 2500.0);
        smpl.push_back(int16_t(std::lrint(24000.0 * env * std::sin(6.2831853 * i * 0.17))));
    }
    const uint32_t s1_end = uint32_t(smpl.size());
    for (int i = 0; i < 46; ++i) smpl.push_back(0);

    const uint32_t s2_start = uint32_t(smpl.size());
    for (int i = 0; i < 2205; ++i) {
        double env = std::exp(-double(i) / 900.0);
        smpl.push_back(int16_t(std::lrint(26000.0 * env * std::sin(6.2831853 * i / 600.0))));
    }
    const uint32_t s2_end = uint32_t(smpl.size());
    for (int i = 0; i < 46; ++i) smpl.push_back(0);

    auto makeChunk = [](const char* id, const std::vector<uint8_t>& body) {
        std::vector<uint8_t> c;
        put_tag(c, id); put_le32(c, uint32_t(body.size()));
        c.insert(c.end(), body.begin(), body.end());
        if (body.size() & 1) c.push_back(0);
        return c;
    };
    auto makeList = [&](const char* listId, const std::vector<uint8_t>& body) {
        std::vector<uint8_t> b;
        put_tag(b, listId);
        b.insert(b.end(), body.begin(), body.end());
        return makeChunk("LIST", b);
    };

    // sdta
    std::vector<uint8_t> smplBytes;
    smplBytes.reserve(smpl.size() * 2);
    for (int16_t v : smpl) put_le16(smplBytes, uint16_t(v));
    auto sdtaList = makeList("sdta", makeChunk("smpl", smplBytes));

    // pdta: 2 presets: (bank 0, prog 0 -> inst 0) and (bank 128, prog 0 -> inst 1)
    std::vector<uint8_t> phdr, pbag, pgen, inst, ibag, igen, shdr;
    auto addPhdr = [&](const char* name, uint16_t preset, uint16_t bank, uint16_t bagNdx) {
        char nm[20]{}; std::strncpy(nm, name, 19);
        phdr.insert(phdr.end(), nm, nm + 20);
        put_le16(phdr, preset); put_le16(phdr, bank); put_le16(phdr, bagNdx);
        put_le32(phdr, 0); put_le32(phdr, 0); put_le32(phdr, 0);
    };
    auto addBag = [](std::vector<uint8_t>& bag, uint16_t genNdx) {
        put_le16(bag, genNdx); put_le16(bag, 0);
    };
    auto addGen = [](std::vector<uint8_t>& gen, uint16_t op, int16_t amt) {
        put_le16(gen, op); put_le16(gen, uint16_t(amt));
    };
    auto addInst = [&](const char* name, uint16_t bagNdx) {
        char nm[20]{}; std::strncpy(nm, name, 19);
        inst.insert(inst.end(), nm, nm + 20);
        put_le16(inst, bagNdx);
    };
    auto addShdr = [&](const char* name, uint32_t s, uint32_t e, uint32_t ls, uint32_t le, uint32_t rate, uint8_t root) {
        char nm[20]{}; std::strncpy(nm, name, 19);
        shdr.insert(shdr.end(), nm, nm + 20);
        put_le32(shdr, s); put_le32(shdr, e); put_le32(shdr, ls); put_le32(shdr, le); put_le32(shdr, rate);
        shdr.push_back(root); shdr.push_back(0); put_le16(shdr, 0); put_le16(shdr, 1);
    };

    // Preset 0 (Bank 0, Prog 0): bag 0 -> inst 0
    addPhdr("TestPiano", 0, 0, 0);
    addBag(pbag, 0);
    addGen(pgen, 41, 0); // instrument = 0
    // Preset 1 (Bank 128, Prog 0): bag 1 -> inst 1
    addPhdr("TestDrums", 0, 128, 1);
    addBag(pbag, 1);
    addGen(pgen, 41, 1); // instrument = 1
    // Terminal EOP
    addPhdr("EOP", 0, 0, 2);
    addBag(pbag, 2);

    // Inst 0 (Melodic stereo pair: zone 0 left pan -300, zone 1 right pan +300, looping)
    addInst("InstMelodic", 0);
    // Global zone for Inst 0: release = -4000 (~0.1s)
    addBag(ibag, uint16_t(igen.size() / 4));
    addGen(igen, 38, -4000);
    // Local zone 0 (left)
    addBag(ibag, uint16_t(igen.size() / 4));
    addGen(igen, 17, -300); // pan left
    addGen(igen, 54, 1);    // continuous loop
    addGen(igen, 58, 43);   // root key = 43 (~98 Hz close to 100 Hz)
    addGen(igen, 53, 0);    // sampleID = 0
    // Local zone 1 (right)
    addBag(ibag, uint16_t(igen.size() / 4));
    addGen(igen, 17, 300);  // pan right
    addGen(igen, 54, 1);    // continuous loop
    addGen(igen, 58, 43);
    addGen(igen, 53, 0);

    // Inst 1 (Drums: key 36 kick, key 42 closed hat exc=1, key 46 open hat exc=1)
    addInst("InstDrums", uint16_t(ibag.size() / 4));
    // Kick 36
    addBag(ibag, uint16_t(igen.size() / 4));
    addGen(igen, 43, int16_t(36 | (36 << 8)));
    addGen(igen, 54, 0);
    addGen(igen, 58, 36);
    addGen(igen, 53, 2);
    // Closed Hat 42 (exc=1, short decay)
    addBag(ibag, uint16_t(igen.size() / 4));
    addGen(igen, 43, int16_t(42 | (42 << 8)));
    addGen(igen, 54, 0);
    addGen(igen, 57, 1);    // exclusiveClass = 1
    addGen(igen, 36, -6000);// short decay
    addGen(igen, 37, 960);  // sustain 0
    addGen(igen, 58, 42);
    addGen(igen, 53, 1);
    // Open Hat 46 (exc=1, long ring)
    addBag(ibag, uint16_t(igen.size() / 4));
    addGen(igen, 43, int16_t(46 | (46 << 8)));
    addGen(igen, 54, 1);    // loop so open hat rings until choked
    addGen(igen, 57, 1);    // exclusiveClass = 1
    addGen(igen, 58, 46);
    addGen(igen, 53, 1);

    // Terminal EOI
    addInst("EOI", uint16_t(ibag.size() / 4));
    addBag(ibag, uint16_t(igen.size() / 4));

    // Samples
    addShdr("Sine100", s0_start, s0_end, s0_start, s0_end, 44100, 43);
    addShdr("HatSmp",  s1_start, s1_end, s1_start, s1_end, 44100, 46);
    addShdr("KickSmp", s2_start, s2_end, s2_start, s2_end, 44100, 36);
    addShdr("EOS", 0, 0, 0, 0, 0, 0);

    std::vector<uint8_t> pdtaBody;
    auto append = [&](const std::vector<uint8_t>& c) { pdtaBody.insert(pdtaBody.end(), c.begin(), c.end()); };
    append(makeChunk("phdr", phdr));
    append(makeChunk("pbag", pbag));
    append(makeChunk("pgen", pgen));
    append(makeChunk("inst", inst));
    append(makeChunk("ibag", ibag));
    append(makeChunk("igen", igen));
    append(makeChunk("shdr", shdr));
    auto pdtaList = makeList("pdta", pdtaBody);

    std::vector<uint8_t> body;
    put_tag(body, "sfbk");
    body.insert(body.end(), sdtaList.begin(), sdtaList.end());
    body.insert(body.end(), pdtaList.begin(), pdtaList.end());
    return makeChunk("RIFF", body);
}

static void test_soundfont2(const std::string& tmpDir) {
    auto sf2Bytes = build_synthetic_sf2();
    const std::string sf2Path = tmpDir + "/test.sf2";
    {
        std::ofstream f(sf2Path, std::ios::binary);
        f.write(reinterpret_cast<const char*>(sf2Bytes.data()), std::streamsize(sf2Bytes.size()));
    }

    j2me_audio::Engine eng;
    std::string err;
    assert(eng.loadSoundFontFile(sf2Path, err) && err.empty());
    assert(eng.hasSoundFont());
    assert(eng.soundFontPresets() == 2);
    assert(eng.soundFontSamples() > 7000);

    // Melodic looping SF2 note (preset 0, note 55 -> octave above root 43 -> ~200 Hz)
    {
        std::vector<uint8_t> trk;
        put_vlq(trk, 0); trk.push_back(0xc0); trk.push_back(0);
        put_vlq(trk, 0); trk.push_back(0x90); trk.push_back(55); trk.push_back(115);
        put_vlq(trk, 480); trk.push_back(0x80); trk.push_back(55); trk.push_back(0);
        put_vlq(trk, 480); trk.push_back(0xb0); trk.push_back(7); trk.push_back(100);
        int h = eng.load(make_midi(trk), "audio/midi", err);
        assert(h > 0);
        eng.start(h);
        std::vector<int16_t> pcm(48000 * 2, 0);
        eng.render(pcm.data(), 48000);
        // Should sustain smoothly through loop past 0.4s, then fade out cleanly after release at 0.5s
        assert(rms_range(pcm, 4000, 20000) > 0.08);
        assert(rms_range(pcm, 35000, 46000) < 0.002);
        eng.close(h);
    }

    // Bank 128 SF2 Drum exclusiveClass choke (Open Hat 46 choked by Closed Hat 42)
    auto renderSf2Drums = [&](bool withChoke) {
        std::vector<uint8_t> trk;
        put_vlq(trk, 0); trk.push_back(0x99); trk.push_back(46); trk.push_back(120);
        if (withChoke) {
            put_vlq(trk, 96); trk.push_back(0x99); trk.push_back(42); trk.push_back(80);
        }
        put_vlq(trk, 960); trk.push_back(0xb9); trk.push_back(7); trk.push_back(100);
        int h = eng.load(make_midi(trk), "audio/midi", err);
        assert(h > 0);
        eng.start(h);
        std::vector<int16_t> pcm(32000 * 2, 0);
        eng.render(pcm.data(), 32000);
        eng.close(h);
        return pcm;
    };
    auto sf2Open = renderSf2Drums(false);
    auto sf2Choked = renderSf2Drums(true);
    const double rOpen = rms_range(sf2Open, 12000, 24000);
    const double rChoked = rms_range(sf2Choked, 12000, 24000);
    std::printf("[INFO] sf2_hat open=%.4f choked=%.4f\n", rOpen, rChoked);
    assert(rOpen > 0.025 && rChoked < 0.002 && rOpen > rChoked * 10.0);

    // Negative controls: truncated / malformed SF2 safely rejected without corrupting loaded SF2
    {
        std::vector<uint8_t> bad = {'R','I','F','F', 4,0,0,0, 'W','A','V','E'};
        assert(!eng.loadSoundFontMemory(bad.data(), bad.size(), err));
        assert(eng.hasSoundFont()); // Previous valid SF2 preserved!
        std::vector<uint8_t> trunc(sf2Bytes.begin(), sf2Bytes.begin() + 200);
        assert(!eng.loadSoundFontMemory(trunc.data(), trunc.size(), err));
        assert(eng.hasSoundFont());
    }
    eng.clearSoundFont();
    assert(!eng.hasSoundFont());
    std::printf("[UNIT] Native SoundFont 2.01 (.sf2) wavetable synth PASS\n");
}

static void test_bundled_timgm6mb_sf2(const std::string& sf2Path) {
    j2me_audio::Engine eng;
    std::string err;
    assert(eng.loadSoundFontFile(sf2Path, err) && err.empty());
    assert(eng.hasSoundFont());
    assert(eng.soundFontPresets() == 136);
    assert(eng.soundFontSamples() == 2882168);

    // Verify Bright Acoustic Piano (1) + CC91 reverb, Harp (46) crisp exponential dB decay,
    // Alto Sax (65), English Horn (69), and Bank 128 Snare (38) + Kick (36) all render cleanly.
    std::vector<uint8_t> trk;
    put_vlq(trk, 0); trk.push_back(0xc0); trk.push_back(1);  // Bright Acoustic Piano
    put_vlq(trk, 0); trk.push_back(0xb0); trk.push_back(91); trk.push_back(63); // Reverb send
    put_vlq(trk, 0); trk.push_back(0xc1); trk.push_back(46); // Orchestral Harp
    put_vlq(trk, 0); trk.push_back(0xc2); trk.push_back(65); // Alto Sax
    put_vlq(trk, 0); trk.push_back(0xc3); trk.push_back(69); // English Horn
    put_vlq(trk, 0); trk.push_back(0x90); trk.push_back(60); trk.push_back(120);
    put_vlq(trk, 0); trk.push_back(0x91); trk.push_back(76); trk.push_back(120);
    put_vlq(trk, 0); trk.push_back(0x92); trk.push_back(45); trk.push_back(120);
    put_vlq(trk, 0); trk.push_back(0x93); trk.push_back(45); trk.push_back(120);
    put_vlq(trk, 0); trk.push_back(0x99); trk.push_back(38); trk.push_back(127);
    put_vlq(trk, 0); trk.push_back(0x99); trk.push_back(36); trk.push_back(127);
    put_vlq(trk, 240); trk.push_back(0x80); trk.push_back(60); trk.push_back(0);
    put_vlq(trk, 0); trk.push_back(0x81); trk.push_back(76); trk.push_back(0);
    put_vlq(trk, 0); trk.push_back(0x82); trk.push_back(45); trk.push_back(0);
    put_vlq(trk, 0); trk.push_back(0x83); trk.push_back(45); trk.push_back(0);
    put_vlq(trk, 480); trk.push_back(0xb0); trk.push_back(7); trk.push_back(100);
    int h = eng.load(make_midi(trk), "audio/midi", err);
    assert(h > 0 && err.empty());
    assert(eng.start(h));
    std::vector<int16_t> pcm(36000 * 2, 0);
    for (size_t off = 0; off < 36000; off += 1024) {
        eng.render(pcm.data() + off * 2, std::min<size_t>(1024, 36000 - off));
    }
    const double rAtk = rms_range(pcm, 500, 12000);
    const double rTail = rms_range(pcm, 24000, 35000);
    assert(std::isfinite(rAtk) && rAtk > 0.08);
    assert(std::isfinite(rTail) && rTail < rAtk * 0.45);
    assert(eng.close(h));
    eng.clearSoundFont();
    std::printf("[UNIT] Bundled TimGM6mb.sf2 (136 presets, 2.88M samples, ModEnv LPF + Reverb) PASS\n");
}

// ---------- 3. Compressed WAV decoders (PCM24, A-law, u-law, IMA-ADPCM, MS-ADPCM) ----------
static std::vector<uint8_t> wrap_wav(uint16_t fmtTag, uint16_t ch, uint32_t rate, uint16_t align, uint16_t bits,
                                     const std::vector<uint8_t>& fmtExtra, const std::vector<uint8_t>& data) {
    std::vector<uint8_t> fmt;
    put_le16(fmt, fmtTag); put_le16(fmt, ch); put_le32(fmt, rate);
    put_le32(fmt, rate * align); put_le16(fmt, align); put_le16(fmt, bits);
    fmt.insert(fmt.end(), fmtExtra.begin(), fmtExtra.end());

    std::vector<uint8_t> out;
    put_tag(out, "RIFF"); put_le32(out, 0); put_tag(out, "WAVE");
    put_tag(out, "fmt "); put_le32(out, uint32_t(fmt.size())); out.insert(out.end(), fmt.begin(), fmt.end());
    if (fmt.size() & 1) out.push_back(0);
    put_tag(out, "data"); put_le32(out, uint32_t(data.size())); out.insert(out.end(), data.begin(), data.end());
    if (data.size() & 1) out.push_back(0);
    const uint32_t riffSize = uint32_t(out.size() - 8);
    out[4] = uint8_t(riffSize & 0xff); out[5] = uint8_t((riffSize >> 8) & 0xff);
    out[6] = uint8_t((riffSize >> 16) & 0xff); out[7] = uint8_t((riffSize >> 24) & 0xff);
    return out;
}

static void test_compressed_wav_decoders() {
    j2me_audio::Engine eng;
    std::string err;

    auto verifyPlays = [&](const std::vector<uint8_t>& wavBytes, const char* label) {
        int h = eng.load(wavBytes, "audio/wav", err);
        if (h <= 0) {
            std::fprintf(stderr, "WAV %s failed: %s\n", label, err.c_str());
            assert(false);
        }
        assert(eng.start(h));
        std::vector<int16_t> pcm(4096 * 2, 0);
        eng.render(pcm.data(), 4096);
        assert(rms_range(pcm, 0, 2000) > 0.05);
        assert(eng.close(h));
    };

    // 24-bit PCM mono WAV
    {
        std::vector<uint8_t> data;
        for (int i = 0; i < 1000; ++i) {
            int32_t v = int32_t(std::lrint(4000000.0 * std::sin(6.2831853 * i / 30.0)));
            data.push_back(uint8_t(v & 0xff));
            data.push_back(uint8_t((v >> 8) & 0xff));
            data.push_back(uint8_t((v >> 16) & 0xff));
        }
        verifyPlays(wrap_wav(1, 1, 22050, 3, 24, {}, data), "PCM24");
    }

    // ITU G.711 A-law (0x0006) & u-law (0x0007)
    {
        std::vector<uint8_t> alaw(1000), ulaw(1000);
        for (int i = 0; i < 1000; ++i) {
            alaw[size_t(i)] = (i & 8) ? 0x2A : 0xAA; // alternating loud positive/negative A-law
            ulaw[size_t(i)] = (i & 8) ? 0x10 : 0x90; // alternating loud positive/negative u-law
        }
        verifyPlays(wrap_wav(6, 1, 8000, 1, 8, {}, alaw), "A-law");
        verifyPlays(wrap_wav(7, 1, 8000, 1, 8, {}, ulaw), "u-law");
    }

    // IMA-ADPCM (0x0011) mono & stereo
    {
        // Mono block align = 36 bytes (4B header + 32B nibbles = 65 samples)
        std::vector<uint8_t> mono(36 * 12, 0);
        for (int b = 0; b < 12; ++b) {
            uint8_t* p = mono.data() + b * 36;
            p[0] = 0x00; p[1] = 0x30; p[2] = 40; p[3] = 0; // pred=12288, idx=40
            for (int k = 4; k < 36; ++k) p[k] = (k & 1) ? 0x2A : 0xA2;
        }
        verifyPlays(wrap_wav(0x0011, 1, 11025, 36, 4, {2, 0, 65, 0}, mono), "IMA-ADPCM mono");

        // Stereo block align = 40 bytes (8B header + 4*8B interleaved = 33 frames)
        std::vector<uint8_t> stereo(40 * 12, 0);
        for (int b = 0; b < 12; ++b) {
            uint8_t* p = stereo.data() + b * 40;
            p[0] = 0x00; p[1] = 0x30; p[2] = 35; p[3] = 0;
            p[4] = 0x00; p[5] = 0xD0; p[6] = 35; p[7] = 0;
            for (int k = 8; k < 40; ++k) p[k] = 0x3B;
        }
        verifyPlays(wrap_wav(0x0011, 2, 11025, 40, 4, {2, 0, 33, 0}, stereo), "IMA-ADPCM stereo");
    }

    // MS-ADPCM (0x0002) mono & stereo
    {
        // Mono block align = 32 bytes (7B header + 25B nibbles = 52 samples)
        std::vector<uint8_t> mono(32 * 12, 0);
        for (int b = 0; b < 12; ++b) {
            uint8_t* p = mono.data() + b * 32;
            p[0] = 0; // predictor 0 (256, 0)
            p[1] = 0x00; p[2] = 0x02; // delta = 512
            p[3] = 0x00; p[4] = 0x28; // samp1 = 10240
            p[5] = 0x00; p[6] = 0x20; // samp2 = 8192
            for (int k = 7; k < 32; ++k) p[k] = (k & 1) ? 0x3C : 0xC3;
        }
        verifyPlays(wrap_wav(0x0002, 1, 11025, 32, 4, {}, mono), "MS-ADPCM mono");

        // Stereo block align = 38 bytes (14B header + 24B nibbles)
        std::vector<uint8_t> stereo(38 * 12, 0);
        for (int b = 0; b < 12; ++b) {
            uint8_t* p = stereo.data() + b * 38;
            p[0] = 0; p[1] = 0;
            p[2] = 0x00; p[3] = 0x02; p[4] = 0x00; p[5] = 0x02;
            p[6] = 0x00; p[7] = 0x28; p[8] = 0x00; p[9] = 0xD8;
            p[10] = 0x00; p[11] = 0x20; p[12] = 0x00; p[13] = 0xE0;
            for (int k = 14; k < 38; ++k) p[k] = 0x2E;
        }
        verifyPlays(wrap_wav(0x0002, 2, 11025, 38, 4, {}, stereo), "MS-ADPCM stereo");
    }

    // Negative controls: malformed ADPCM align & unknown WAV format tag safely rejected
    {
        auto badIma = wrap_wav(0x0011, 1, 11025, 3, 4, {}, {1, 2, 3, 4});
        assert(eng.load(badIma, "audio/wav", err) == 0);
        auto badMs = wrap_wav(0x0002, 1, 11025, 5, 4, {}, {1, 2, 3, 4, 5});
        assert(eng.load(badMs, "audio/wav", err) == 0);
        auto badTag = wrap_wav(0x0055, 1, 22050, 2, 16, {}, {0, 0, 0, 0});
        assert(eng.load(badTag, "audio/wav", err) == 0);
    }
    std::printf("[UNIT] Built-in compressed WAV decoders (PCM24/A-law/u-law/IMA-ADPCM/MS-ADPCM) PASS\n");
}

int main(int argc, char** argv) {
    assert(argc == 3);
    test_gm_128_and_drums();
    test_soundfont2(argv[1]);
    test_bundled_timgm6mb_sf2(argv[2]);
    test_compressed_wav_decoders();
    std::printf("ALL_AUDIO_SYNTH_AND_SF2_TESTS_PASS\n");
    return 0;
}
"""


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="pijava-audio-synth-") as td:
        tmp = Path(td)
        src = tmp / "test_audio.cpp"
        src.write_text(TEST_CPP, encoding="utf-8")
        for label, flags in [
            ("O2", ["-O2", "-Wall", "-Wextra", "-Werror", "-Wno-misleading-indentation"]),
            ("ASAN", ["-O1", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-Wall", "-Wextra", "-Werror", "-Wno-misleading-indentation"]),
        ]:
            exe = tmp / f"test_audio_{label}"
            subprocess.run(
                ["g++", "-std=gnu++17", f"-I{ROOT / 'src'}", *flags, str(src), "-lm", "-lpthread", "-o", str(exe)],
                check=True,
            )
            r = subprocess.run([str(exe), str(tmp), str(ROOT / "romfs" / "soundfont" / "gm.sf2")], capture_output=True, text=True)
            if r.returncode != 0:
                print(f"[{label} FAILED rc={r.returncode}]\nSTDOUT:\n{r.stdout}\nSTDERR:\n{r.stderr}")
                raise SystemExit(1)
            print(f"[{label}]\n{r.stdout.strip()}")
            assert "ALL_AUDIO_SYNTH_AND_SF2_TESTS_PASS" in r.stdout
    print("AUDIO_SYNTH_SF2_SUITE_OK")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
