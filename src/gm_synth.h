#ifndef J2ME_GM_SYNTH_H
#define J2ME_GM_SYNTH_H
// Original zero-dependency General MIDI 128-program 2-op FM + subtractive
// synthesizer and filtered GM Channel 10 drum kit for 48 kHz stereo output.
// Designed for PS Vita Cortex-A9 (float DSP, interpolated LUT, zero heap allocs).
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace j2me_gm {

static constexpr int kSampleRate = 48000;
static constexpr float kInvSampleRate = 1.0f / float(kSampleRate);
static constexpr int kSinTableSize = 2048;
static constexpr int kSinTableMask = kSinTableSize - 1;

enum WaveKind : uint8_t {
    WAVE_FM = 0,        // 2-op phase modulation: sin(p + modIndex*modEnv*sin(modRatio*p))
    WAVE_SAW_FM = 1,    // Soft-saturated FM + 2nd/3rd harmonic richness (strings/brass/saw lead)
    WAVE_SQUARE = 2,    // Band-limited odd-harmonic square/reed/clarinet
    WAVE_ORGAN = 3,     // Drawbar additive harmonics (1 + 2 + 3 + 4 + 6)
    WAVE_OVERDRIVE = 4, // Driven FM guitar with soft asymmetric saturation
    WAVE_FIFTHS = 5,    // Lead + detuned perfect fifth (GM 86)
    WAVE_NOISE_MIX = 6, // Breath / ethnic / FX noise + pitched FM
};

struct Patch {
    WaveKind wave;
    float modRatio;      // Modulator frequency multiplier
    float modIndex;      // Peak FM modulation depth (radians / 2*pi -> cycles!)
    float modDecay;      // Exponential decay rate (1/sec) of FM index (negative = swell-in for brass!)
    float modFloor;      // Sustained FM index floor ratio (0..1)
    float attackSec;     // Linear attack time (seconds)
    float decayRate;     // Primary decay rate (1/sec) toward sustainLevel
    float sustainLevel;  // Sustain plateau (0..1)
    float tailDecay;     // Extra slow decay while held (1/sec; >0 for pianos/guitars/plucks, 0 for organs/strings)
    float releaseSec;    // Release time after Note-Off (seconds)
    float vibDepth;      // Default subtle vibrato depth (semitones)
    float detune;        // Secondary chorus oscillator detune ratio (0 = off)
    float gain;          // Per-patch loudness balance
    float pitchDropHz;   // Optional initial pitch drop (timpani / synth drum)
};

// Interpolated sine LUT in float: inputs in [0, 1) cycles (or any finite float).
struct Tables {
    std::array<float, kSinTableSize + 1> sinTab{};
    std::array<float, 128> noteFreq{};

    Tables() {
        constexpr double kTwoPi = 6.28318530717958647692;
        for (int i = 0; i <= kSinTableSize; ++i) {
            sinTab[size_t(i)] = float(std::sin(kTwoPi * double(i) / double(kSinTableSize)));
        }
        for (int n = 0; n < 128; ++n) {
            noteFreq[size_t(n)] = float(440.0 * std::pow(2.0, (double(n) - 69.0) / 12.0));
        }
    }

    inline float sinFast(float cycles) const noexcept {
        float x = cycles * float(kSinTableSize);
        int32_t idx = int32_t(std::floor(x));
        float frac = x - float(idx);
        int32_t i0 = idx & kSinTableMask;
        return sinTab[size_t(i0)] + (sinTab[size_t(i0 + 1)] - sinTab[size_t(i0)]) * frac;
    }
};

inline const Tables& tables() noexcept {
    static const Tables t;
    return t;
}

// Smooth rational soft-clipper: linear up to +/-0.82, gently approaches +/-1.0.
// Prevents harsh digital clipping/crackling in dense GM chords & drums.
inline float softLimit(float x) noexcept {
    const float ax = std::fabs(x);
    if (ax <= 0.82f) return x;
    const float excess = ax - 0.82f;
    const float compressed = 0.82f + 0.18f * (excess / (excess + 0.18f));
    return x < 0.0f ? -compressed : compressed;
}

// GM Level 1 perceptual curve: volume/expression/velocity follow ~x^2 (40 dB)
// so accompaniment & ghost percussion sit naturally beneath foreground melodies.
inline float gmCurve(int val7bit) noexcept {
    const float x = float(std::max(0, std::min(127, val7bit))) * (1.0f / 127.0f);
    return x * x;
}

inline float gmVelocityCurve(int vel7bit) noexcept {
    const float x = float(std::max(0, std::min(127, vel7bit))) * (1.0f / 127.0f);
    // Gentle blend of x^2 and x so soft notes (vel=20..40) remain audible without overpowering.
    return x * (0.20f + 0.80f * x);
}

// Complete 128-program GM patch definition (indexed by program 0..127).
inline const Patch& patchForProgram(int program) noexcept {
    static const std::array<Patch, 128> kPatches = []() {
        std::array<Patch, 128> p{};
        auto fillRange = [&](int lo, int hi, const Patch& base) {
            for (int i = lo; i <= hi; ++i) p[size_t(i)] = base;
        };

        // 0..7 Piano family
        // Acoustic Grand / Bright / Electric Grand / Honky-Tonk
        fillRange(0, 3, {WAVE_FM, 2.0f, 0.34f, 6.5f, 0.12f, 0.004f, 2.6f, 0.28f, 0.70f, 0.18f, 0.0f, 0.0012f, 1.05f, 0.0f});
        p[1].modIndex = 0.48f; p[1].modRatio = 3.0f; // Bright Acoustic Piano
        p[2].modIndex = 0.42f; p[2].detune = 0.0022f; // Electric Grand
        p[3].detune = 0.0055f; p[3].modIndex = 0.45f; // Honky-Tonk
        // Electric Piano 1 (Rhodes/DX7) & 2 (Chorused)
        p[4] = {WAVE_FM, 7.0f, 0.24f, 14.0f, 0.05f, 0.004f, 2.2f, 0.35f, 0.55f, 0.22f, 0.03f, 0.0018f, 1.00f, 0.0f};
        p[5] = {WAVE_FM, 14.0f, 0.22f, 18.0f, 0.04f, 0.003f, 2.0f, 0.32f, 0.50f, 0.24f, 0.04f, 0.0030f, 0.98f, 0.0f};
        // Harpsichord & Clavi
        p[6] = {WAVE_SAW_FM, 3.0f, 0.55f, 9.0f, 0.25f, 0.002f, 4.5f, 0.18f, 1.20f, 0.09f, 0.0f, 0.0f, 0.95f, 0.0f};
        p[7] = {WAVE_SQUARE, 2.0f, 0.48f, 12.0f, 0.18f, 0.002f, 5.5f, 0.15f, 1.40f, 0.08f, 0.0f, 0.0f, 0.95f, 0.0f};

        // 8..15 Chromatic Percussion (Celesta, Glocken, Music Box, Vibra, Marimba, Xylo, Tubular Bells, Dulcimer)
        fillRange(8, 15, {WAVE_FM, 3.5f, 0.36f, 10.0f, 0.08f, 0.002f, 4.0f, 0.10f, 1.40f, 0.25f, 0.0f, 0.0f, 0.95f, 0.0f});
        p[8].modRatio = 4.0f; p[8].modIndex = 0.22f; p[8].tailDecay = 1.1f; // Celesta
        p[9].modRatio = 3.5f; p[9].modIndex = 0.40f; p[9].tailDecay = 1.3f; // Glockenspiel
        p[10].modRatio = 4.0f; p[10].modIndex = 0.30f; p[10].tailDecay = 1.6f; // Music Box
        p[11].modRatio = 4.0f; p[11].modIndex = 0.16f; p[11].vibDepth = 0.08f; p[11].tailDecay = 0.9f; // Vibraphone
        p[12].modRatio = 4.0f; p[12].modIndex = 0.26f; p[12].decayRate = 9.0f; p[12].sustainLevel = 0.04f; // Marimba
        p[13].modRatio = 3.0f; p[13].modIndex = 0.38f; p[13].decayRate = 12.0f; p[13].sustainLevel = 0.03f; // Xylophone
        p[14].modRatio = 2.76f; p[14].modIndex = 0.55f; p[14].decayRate = 1.6f; p[14].tailDecay = 0.6f; p[14].releaseSec = 0.45f; // Tubular Bells
        p[15].modRatio = 2.0f; p[15].modIndex = 0.42f; p[15].decayRate = 3.5f; p[15].tailDecay = 0.9f; // Dulcimer

        // 16..23 Organ family
        fillRange(16, 23, {WAVE_ORGAN, 2.0f, 0.18f, 12.0f, 0.15f, 0.006f, 1.5f, 0.85f, 0.0f, 0.10f, 0.02f, 0.0018f, 0.92f, 0.0f});
        p[17].modIndex = 0.32f; p[17].modDecay = 22.0f; // Percussive Organ
        p[18] = {WAVE_OVERDRIVE, 2.0f, 0.28f, 4.0f, 0.55f, 0.005f, 1.0f, 0.88f, 0.0f, 0.10f, 0.04f, 0.0025f, 0.92f, 0.0f}; // Rock Organ
        p[19].attackSec = 0.025f; p[19].releaseSec = 0.22f; p[19].detune = 0.0022f; // Church Organ
        p[21].attackSec = 0.018f; p[21].detune = 0.0038f; // Accordion
        p[22] = {WAVE_SQUARE, 1.0f, 0.35f, -8.0f, 0.70f, 0.015f, 1.0f, 0.82f, 0.0f, 0.10f, 0.07f, 0.0f, 0.92f, 0.0f}; // Harmonica

        // 24..31 Guitar family (Acoustic Nylon/Steel, Jazz, Clean, Muted, Overdrive, Distortion, Harmonics)
        fillRange(24, 28, {WAVE_FM, 2.0f, 0.42f, 8.5f, 0.14f, 0.003f, 3.2f, 0.22f, 0.85f, 0.14f, 0.0f, 0.0f, 1.02f, 0.0f});
        p[24].modIndex = 0.34f; p[24].modRatio = 2.0f; // Nylon
        p[25].modIndex = 0.50f; p[25].modRatio = 3.0f; p[25].detune = 0.0012f; // Steel
        p[26].modIndex = 0.24f; p[26].modRatio = 2.0f; // Jazz
        p[27].modIndex = 0.38f; p[27].modRatio = 2.0f; p[27].detune = 0.0016f; // Clean
        p[28].modIndex = 0.36f; p[28].decayRate = 14.0f; p[28].sustainLevel = 0.05f; p[28].tailDecay = 3.5f; p[28].releaseSec = 0.06f; // Muted
        // Overdrive Guitar (29) & Distortion Guitar (30) — crucial for arcade/rock J2ME BGM!
        p[29] = {WAVE_OVERDRIVE, 2.0f, 0.52f, 3.5f, 0.45f, 0.003f, 1.4f, 0.55f, 0.35f, 0.14f, 0.04f, 0.0020f, 0.96f, 0.0f};
        p[30] = {WAVE_OVERDRIVE, 1.0f, 0.72f, 2.5f, 0.62f, 0.003f, 1.1f, 0.62f, 0.28f, 0.16f, 0.05f, 0.0028f, 0.96f, 0.0f};
        p[31] = {WAVE_FM, 4.0f, 0.30f, 7.0f, 0.10f, 0.003f, 3.5f, 0.15f, 1.10f, 0.20f, 0.0f, 0.0f, 0.90f, 0.0f}; // Harmonics

        // 32..39 Bass family (Acoustic, Finger, Pick, Fretless, Slap 1/2, Synth Bass 1/2)
        fillRange(32, 37, {WAVE_FM, 1.0f, 0.45f, 10.0f, 0.14f, 0.003f, 3.6f, 0.26f, 0.75f, 0.11f, 0.0f, 0.0f, 1.18f, 0.0f});
        p[32].modIndex = 0.32f; p[32].decayRate = 4.2f; // Acoustic Bass
        p[33].modIndex = 0.42f; p[33].modRatio = 2.0f; // Finger Bass
        p[34].modIndex = 0.58f; p[34].modRatio = 2.0f; p[34].modDecay = 12.0f; // Pick Bass
        p[35].modIndex = 0.30f; p[35].vibDepth = 0.05f; p[35].sustainLevel = 0.40f; // Fretless
        p[36].modIndex = 0.78f; p[36].modRatio = 3.0f; p[36].modDecay = 16.0f; p[36].decayRate = 5.0f; // Slap 1
        p[37].modIndex = 0.85f; p[37].modRatio = 2.0f; p[37].modDecay = 14.0f; p[37].decayRate = 4.8f; // Slap 2
        // Synth Bass 1 & 2 (punchy sawtooth/FM filter sweep)
        p[38] = {WAVE_SAW_FM, 1.0f, 0.72f, 11.0f, 0.22f, 0.002f, 3.2f, 0.38f, 0.45f, 0.09f, 0.0f, 0.0015f, 1.15f, 0.0f};
        p[39] = {WAVE_SAW_FM, 2.0f, 0.65f, 9.0f, 0.25f, 0.002f, 2.8f, 0.42f, 0.40f, 0.09f, 0.0f, 0.0020f, 1.15f, 0.0f};

        // 40..47 Strings (Violin, Viola, Cello, Contrabass, Tremolo, Pizzicato, Harp, Timpani)
        fillRange(40, 44, {WAVE_SAW_FM, 1.0f, 0.38f, 2.0f, 0.65f, 0.045f, 1.0f, 0.80f, 0.0f, 0.18f, 0.08f, 0.0024f, 0.94f, 0.0f});
        p[44].vibDepth = 0.16f; p[44].detune = 0.0035f; // Tremolo Strings
        p[45] = {WAVE_FM, 2.0f, 0.38f, 14.0f, 0.08f, 0.002f, 8.5f, 0.06f, 2.2f, 0.09f, 0.0f, 0.0f, 1.02f, 0.0f}; // Pizzicato
        p[46] = {WAVE_FM, 2.0f, 0.36f, 7.5f, 0.10f, 0.003f, 2.8f, 0.16f, 0.90f, 0.30f, 0.0f, 0.0010f, 0.98f, 0.0f}; // Harp
        p[47] = {WAVE_FM, 1.42f, 0.42f, 9.0f, 0.06f, 0.002f, 3.2f, 0.08f, 1.20f, 0.25f, 0.0f, 0.0f, 1.15f, 32.0f}; // Timpani

        // 48..55 Ensemble (String Ensemble 1/2, Synth Strings 1/2, Choir Aahs, Voice Oohs, Synth Voice, Orchestra Hit)
        fillRange(48, 51, {WAVE_SAW_FM, 1.0f, 0.36f, 1.5f, 0.70f, 0.075f, 0.8f, 0.82f, 0.0f, 0.28f, 0.06f, 0.0038f, 0.88f, 0.0f});
        p[49].attackSec = 0.12f; // Slow String Ensemble 2
        fillRange(52, 54, {WAVE_FM, 2.0f, 0.20f, 2.0f, 0.55f, 0.065f, 1.0f, 0.80f, 0.0f, 0.24f, 0.08f, 0.0034f, 0.88f, 0.0f}); // Choir / Voice
        p[55] = {WAVE_OVERDRIVE, 1.5f, 0.62f, 7.0f, 0.20f, 0.003f, 4.5f, 0.12f, 1.60f, 0.18f, 0.0f, 0.0050f, 1.05f, 0.0f}; // Orchestra Hit

        // 56..63 Brass family (Trumpet, Trombone, Tuba, Muted Trumpet, French Horn, Brass Section, Synth Brass 1/2)
        // Negative modDecay triggers brass brightness bloom during attack!
        fillRange(56, 63, {WAVE_SAW_FM, 1.0f, 0.56f, -24.0f, 0.72f, 0.024f, 1.8f, 0.78f, 0.0f, 0.11f, 0.05f, 0.0018f, 0.96f, 0.0f});
        p[56].attackSec = 0.018f; p[56].modIndex = 0.60f; p[56].detune = 0.0f; // Trumpet
        p[57].attackSec = 0.026f; p[57].modIndex = 0.52f; // Trombone
        p[58].attackSec = 0.030f; p[58].modIndex = 0.42f; p[58].gain = 1.08f; // Tuba
        p[59].modRatio = 2.0f; p[59].modIndex = 0.50f; // Muted Trumpet
        p[60].attackSec = 0.036f; p[60].modIndex = 0.44f; // French Horn
        p[61].detune = 0.0032f; p[61].modIndex = 0.60f; // Brass Section
        p[62].attackSec = 0.014f; p[62].detune = 0.0030f; p[62].modIndex = 0.68f; // Synth Brass 1
        p[63].attackSec = 0.028f; p[63].detune = 0.0036f; p[63].modIndex = 0.60f; // Synth Brass 2

        // 64..71 Reed family (Soprano/Alto/Tenor/Baritone Sax, Oboe, English Horn, Bassoon, Clarinet)
        fillRange(64, 71, {WAVE_SQUARE, 1.0f, 0.40f, -18.0f, 0.68f, 0.018f, 1.6f, 0.78f, 0.0f, 0.11f, 0.09f, 0.0f, 0.94f, 0.0f});
        p[68].modRatio = 2.0f; p[68].modIndex = 0.48f; // Oboe
        p[71].modRatio = 3.0f; p[71].modIndex = 0.28f; p[71].vibDepth = 0.05f; // Clarinet

        // 72..79 Pipe family (Piccolo, Flute, Recorder, Pan Flute, Blown Bottle, Shakuhachi, Whistle, Ocarina)
        fillRange(72, 79, {WAVE_NOISE_MIX, 2.0f, 0.14f, 10.0f, 0.15f, 0.022f, 1.2f, 0.80f, 0.0f, 0.12f, 0.08f, 0.0f, 0.94f, 0.0f});
        p[72].modIndex = 0.10f; p[72].gain = 0.84f; // Piccolo
        p[78].modIndex = 0.05f; p[78].wave = WAVE_FM; // Whistle
        p[79].modIndex = 0.08f; p[79].wave = WAVE_FM; // Ocarina

        // 80..87 Synth Lead family (Square, Sawtooth, Calliope, Chiff, Charang, Voice, Fifths, Bass+Lead)
        p[80] = {WAVE_SQUARE, 1.0f, 0.30f, 6.0f, 0.35f, 0.004f, 1.5f, 0.78f, 0.0f, 0.10f, 0.05f, 0.0018f, 0.96f, 0.0f}; // Square Lead
        p[81] = {WAVE_SAW_FM, 1.0f, 0.62f, 4.0f, 0.60f, 0.004f, 1.5f, 0.80f, 0.0f, 0.10f, 0.06f, 0.0028f, 0.96f, 0.0f}; // Sawtooth Lead
        p[82] = {WAVE_NOISE_MIX, 2.0f, 0.20f, 8.0f, 0.25f, 0.012f, 1.4f, 0.78f, 0.0f, 0.12f, 0.07f, 0.0020f, 0.94f, 0.0f}; // Calliope
        p[83] = {WAVE_FM, 3.0f, 0.45f, 16.0f, 0.18f, 0.003f, 2.0f, 0.70f, 0.0f, 0.12f, 0.05f, 0.0020f, 0.94f, 0.0f}; // Chiff
        p[84] = {WAVE_OVERDRIVE, 1.0f, 0.50f, 4.0f, 0.55f, 0.005f, 1.5f, 0.76f, 0.0f, 0.12f, 0.06f, 0.0028f, 0.92f, 0.0f}; // Charang
        p[85] = {WAVE_FM, 2.0f, 0.26f, 3.0f, 0.50f, 0.018f, 1.4f, 0.78f, 0.0f, 0.14f, 0.07f, 0.0026f, 0.92f, 0.0f}; // Voice Lead
        p[86] = {WAVE_FIFTHS, 1.0f, 0.46f, 4.0f, 0.50f, 0.005f, 1.5f, 0.78f, 0.0f, 0.12f, 0.05f, 0.0020f, 0.94f, 0.0f}; // Fifths Lead
        p[87] = {WAVE_SAW_FM, 2.0f, 0.54f, 7.0f, 0.35f, 0.003f, 2.2f, 0.65f, 0.15f, 0.10f, 0.04f, 0.0022f, 1.00f, 0.0f}; // Bass+Lead

        // 88..95 Synth Pad family
        fillRange(88, 95, {WAVE_FM, 2.0f, 0.26f, 1.8f, 0.45f, 0.11f, 0.8f, 0.80f, 0.0f, 0.35f, 0.05f, 0.0042f, 0.84f, 0.0f});
        p[88].modRatio = 3.0f; p[88].modIndex = 0.35f; // New Age
        p[90].wave = WAVE_SAW_FM; p[90].modIndex = 0.44f; p[90].attackSec = 0.04f; // Polysynth
        p[93].modRatio = 3.5f; p[93].modIndex = 0.38f; // Metallic Pad

        // 96..103 Synth Effects
        fillRange(96, 103, {WAVE_FM, 3.5f, 0.42f, 6.0f, 0.22f, 0.015f, 2.2f, 0.45f, 0.35f, 0.28f, 0.06f, 0.0035f, 0.88f, 0.0f});
        p[98].modRatio = 4.0f; p[98].modIndex = 0.46f; p[98].decayRate = 4.5f; p[98].sustainLevel = 0.18f; // Crystal
        p[103].wave = WAVE_SAW_FM; p[103].modRatio = 1.5f; p[103].pitchDropHz = 24.0f; // Sci-Fi

        // 104..111 Ethnic (Sitar, Banjo, Shamisen, Koto, Kalimba, Bagpipe, Fiddle, Shanai)
        fillRange(104, 108, {WAVE_FM, 3.0f, 0.56f, 9.5f, 0.18f, 0.002f, 4.2f, 0.16f, 1.10f, 0.14f, 0.0f, 0.0014f, 0.96f, 0.0f});
        p[104].wave = WAVE_OVERDRIVE; p[104].modRatio = 3.0f; p[104].modIndex = 0.62f; // Sitar buzz
        p[108].modRatio = 3.5f; p[108].decayRate = 7.0f; // Kalimba
        p[109] = {WAVE_SQUARE, 1.5f, 0.45f, 2.0f, 0.60f, 0.015f, 1.0f, 0.82f, 0.0f, 0.10f, 0.04f, 0.0030f, 0.90f, 0.0f}; // Bagpipe
        p[110] = p[40]; // Fiddle
        p[111] = p[68]; // Shanai

        // 112..119 Percussive (Tinkle Bell, Agogo, Steel Drums, Woodblock, Taiko, Melodic Tom, Synth Drum, Reverse Cymbal)
        p[112] = {WAVE_FM, 4.5f, 0.46f, 12.0f, 0.06f, 0.001f, 6.5f, 0.04f, 2.0f, 0.18f, 0.0f, 0.0f, 0.90f, 0.0f}; // Tinkle Bell
        p[113] = {WAVE_FM, 2.76f, 0.42f, 10.0f, 0.08f, 0.001f, 8.0f, 0.04f, 2.5f, 0.12f, 0.0f, 0.0f, 0.92f, 0.0f}; // Agogo
        p[114] = {WAVE_FM, 2.0f, 0.48f, 11.0f, 0.10f, 0.002f, 5.0f, 0.10f, 1.6f, 0.16f, 0.0f, 0.0020f, 0.96f, 0.0f}; // Steel Drums
        p[115] = {WAVE_FM, 3.0f, 0.35f, 25.0f, 0.04f, 0.001f, 22.0f, 0.01f, 5.0f, 0.05f, 0.0f, 0.0f, 1.00f, 18.0f}; // Woodblock
        p[116] = {WAVE_FM, 1.4f, 0.44f, 12.0f, 0.05f, 0.002f, 5.5f, 0.04f, 1.8f, 0.16f, 0.0f, 0.0f, 1.15f, 55.0f}; // Taiko
        p[117] = {WAVE_FM, 1.5f, 0.32f, 14.0f, 0.04f, 0.002f, 6.5f, 0.04f, 2.0f, 0.14f, 0.0f, 0.0f, 1.08f, 45.0f}; // Melodic Tom
        p[118] = {WAVE_FM, 1.0f, 0.40f, 16.0f, 0.04f, 0.001f, 7.5f, 0.03f, 2.2f, 0.12f, 0.0f, 0.0f, 1.08f, 75.0f}; // Synth Drum
        p[119] = {WAVE_NOISE_MIX, 3.7f, 0.65f, -4.0f, 0.80f, 0.45f, 3.0f, 0.20f, 1.5f, 0.25f, 0.0f, 0.0f, 0.85f, 0.0f}; // Reverse Cymbal

        // 120..127 Sound Effects
        fillRange(120, 127, {WAVE_NOISE_MIX, 2.3f, 0.55f, 8.0f, 0.20f, 0.005f, 4.0f, 0.15f, 1.2f, 0.20f, 0.0f, 0.0f, 0.90f, 0.0f});
        p[124] = {WAVE_FM, 1.0f, 0.38f, 2.0f, 0.40f, 0.004f, 2.0f, 0.70f, 0.0f, 0.08f, 0.55f, 0.0f, 0.90f, 0.0f}; // Telephone Ring
        p[127] = {WAVE_NOISE_MIX, 1.2f, 0.80f, 18.0f, 0.05f, 0.001f, 9.0f, 0.03f, 2.5f, 0.15f, 0.0f, 0.0f, 1.15f, 90.0f}; // Gunshot

        return p;
    }();
    return kPatches[size_t(program & 127)];
}

// Exclusive choke group ID for GM Channel 10 percussion (0 = no choke).
inline uint8_t drumChokeGroup(int note) noexcept {
    if (note == 42 || note == 44 || note == 46) return 1; // Hi-Hat group (Closed / Pedal / Open)
    if (note == 71 || note == 72) return 2;               // Whistle group
    if (note == 73 || note == 74) return 3;               // Guiro group
    if (note == 78 || note == 79) return 4;               // Cuica group
    if (note == 80 || note == 81) return 5;               // Triangle group
    return 0;
}

enum DrumType : uint8_t {
    DRUM_KICK = 0,
    DRUM_SNARE = 1,
    DRUM_RIM = 2,
    DRUM_CLAP = 3,
    DRUM_HIHAT = 4,
    DRUM_TOM = 5,
    DRUM_CYMBAL = 6,
    DRUM_COWBELL = 7,
    DRUM_SHAKER = 8,
    DRUM_WOOD = 9,
    DRUM_TRIANGLE = 10,
};

struct DrumSpec {
    DrumType type;
    float baseHz;
    float pitchDropHz;
    float pitchDecay;
    float bodyDecay;
    float noiseDecay;
    float hpCoeff;    // 1-pole high-pass alpha (closer to 1 = darker, closer to 0 = brighter/sharper)
    float maxSec;
    float gain;
};

inline DrumSpec drumSpecForNote(int note) noexcept {
    switch (note) {
        case 35: return {DRUM_KICK, 46.0f, 105.0f, 34.0f, 8.5f, 35.0f, 0.50f, 0.45f, 1.35f};  // Acoustic Bass Drum
        case 36: return {DRUM_KICK, 52.0f, 125.0f, 40.0f, 9.5f, 45.0f, 0.45f, 0.40f, 1.40f};  // Bass Drum 1
        case 37: return {DRUM_RIM, 1180.0f, 220.0f, 80.0f, 65.0f, 75.0f, 0.35f, 0.08f, 1.00f}; // Side Stick
        case 38: return {DRUM_SNARE, 178.0f, 80.0f, 45.0f, 14.0f, 16.5f, 0.62f, 0.36f, 1.18f}; // Acoustic Snare
        case 39: return {DRUM_CLAP, 1100.0f, 0.0f, 0.0f, 16.0f, 16.0f, 0.65f, 0.32f, 1.05f};  // Hand Clap
        case 40: return {DRUM_SNARE, 205.0f, 95.0f, 50.0f, 15.0f, 14.5f, 0.56f, 0.38f, 1.22f}; // Electric Snare
        case 41: return {DRUM_TOM, 74.0f, 45.0f, 18.0f, 7.0f, 30.0f, 0.50f, 0.50f, 1.15f};    // Low Floor Tom
        case 42: return {DRUM_HIHAT, 3200.0f, 0.0f, 0.0f, 52.0f, 46.0f, 0.28f, 0.11f, 0.72f}; // Closed Hi-Hat
        case 43: return {DRUM_TOM, 88.0f, 50.0f, 20.0f, 7.5f, 30.0f, 0.50f, 0.46f, 1.12f};    // High Floor Tom
        case 44: return {DRUM_HIHAT, 2900.0f, 0.0f, 0.0f, 36.0f, 30.0f, 0.32f, 0.16f, 0.74f}; // Pedal Hi-Hat
        case 45: return {DRUM_TOM, 108.0f, 55.0f, 22.0f, 8.2f, 30.0f, 0.50f, 0.42f, 1.10f};   // Low Tom
        case 46: return {DRUM_HIHAT, 3100.0f, 0.0f, 0.0f, 9.5f, 7.2f, 0.30f, 0.58f, 0.78f};   // Open Hi-Hat
        case 47: return {DRUM_TOM, 132.0f, 60.0f, 24.0f, 8.8f, 30.0f, 0.50f, 0.38f, 1.08f};   // Low-Mid Tom
        case 48: return {DRUM_TOM, 160.0f, 68.0f, 26.0f, 9.5f, 30.0f, 0.50f, 0.35f, 1.06f};   // Hi-Mid Tom
        case 49: return {DRUM_CYMBAL, 2400.0f, 0.0f, 0.0f, 3.2f, 2.8f, 0.38f, 1.35f, 0.82f};  // Crash Cymbal 1
        case 50: return {DRUM_TOM, 195.0f, 75.0f, 28.0f, 10.5f, 30.0f, 0.50f, 0.32f, 1.04f};  // High Tom
        case 51: return {DRUM_CYMBAL, 3100.0f, 0.0f, 0.0f, 4.2f, 3.8f, 0.28f, 1.15f, 0.72f};  // Ride Cymbal 1
        case 52: return {DRUM_CYMBAL, 2000.0f, 0.0f, 0.0f, 3.8f, 3.2f, 0.44f, 1.15f, 0.82f};  // Chinese Cymbal
        case 53: return {DRUM_COWBELL, 1520.0f, 0.0f, 0.0f, 5.5f, 6.0f, 0.26f, 0.85f, 0.78f}; // Ride Bell
        case 54: return {DRUM_SHAKER, 4200.0f, 0.0f, 0.0f, 18.0f, 16.0f, 0.24f, 0.24f, 0.68f};// Tambourine
        case 55: return {DRUM_CYMBAL, 2900.0f, 0.0f, 0.0f, 6.2f, 5.5f, 0.30f, 0.72f, 0.76f};  // Splash Cymbal
        case 56: return {DRUM_COWBELL, 540.0f, 0.0f, 0.0f, 14.0f, 20.0f, 0.40f, 0.28f, 0.90f};// Cowbell
        case 57: return {DRUM_CYMBAL, 2650.0f, 0.0f, 0.0f, 3.0f, 2.6f, 0.35f, 1.40f, 0.82f};  // Crash Cymbal 2
        case 59: return {DRUM_CYMBAL, 3300.0f, 0.0f, 0.0f, 4.0f, 3.5f, 0.26f, 1.15f, 0.72f};  // Ride Cymbal 2
        case 60: return {DRUM_TOM, 340.0f, 65.0f, 35.0f, 16.0f, 40.0f, 0.45f, 0.22f, 0.96f};  // Hi Bongo
        case 61: return {DRUM_TOM, 240.0f, 55.0f, 32.0f, 14.0f, 40.0f, 0.45f, 0.25f, 0.96f};  // Low Bongo
        case 62: return {DRUM_TOM, 300.0f, 50.0f, 45.0f, 26.0f, 45.0f, 0.45f, 0.14f, 0.94f};  // Mute Hi Conga
        case 63: return {DRUM_TOM, 270.0f, 55.0f, 30.0f, 13.0f, 40.0f, 0.45f, 0.28f, 0.96f};  // Open Hi Conga
        case 64: return {DRUM_TOM, 185.0f, 45.0f, 26.0f, 11.0f, 40.0f, 0.45f, 0.32f, 0.98f};  // Low Conga
        case 65: return {DRUM_TOM, 380.0f, 80.0f, 32.0f, 13.0f, 35.0f, 0.42f, 0.28f, 0.94f};  // High Timbale
        case 66: return {DRUM_TOM, 260.0f, 65.0f, 28.0f, 12.0f, 35.0f, 0.42f, 0.30f, 0.96f};  // Low Timbale
        case 67: return {DRUM_COWBELL, 980.0f, 0.0f, 0.0f, 12.0f, 20.0f, 0.35f, 0.30f, 0.84f};// High Agogo
        case 68: return {DRUM_COWBELL, 720.0f, 0.0f, 0.0f, 11.0f, 20.0f, 0.35f, 0.32f, 0.84f};// Low Agogo
        case 69: return {DRUM_SHAKER, 5000.0f, 0.0f, 0.0f, 26.0f, 24.0f, 0.22f, 0.16f, 0.65f};// Cabasa
        case 70: return {DRUM_SHAKER, 5500.0f, 0.0f, 0.0f, 32.0f, 28.0f, 0.20f, 0.13f, 0.65f};// Maracas
        case 75: return {DRUM_WOOD, 2500.0f, 0.0f, 0.0f, 45.0f, 60.0f, 0.30f, 0.09f, 0.92f};  // Claves
        case 76: return {DRUM_WOOD, 1150.0f, 0.0f, 0.0f, 38.0f, 50.0f, 0.35f, 0.11f, 0.94f}; // Hi Wood Block
        case 77: return {DRUM_WOOD, 820.0f, 0.0f, 0.0f, 35.0f, 50.0f, 0.35f, 0.12f, 0.94f};   // Low Wood Block
        case 80: return {DRUM_TRIANGLE, 3600.0f, 0.0f, 0.0f, 28.0f, 35.0f, 0.20f, 0.15f, 0.72f}; // Mute Triangle
        case 81: return {DRUM_TRIANGLE, 3600.0f, 0.0f, 0.0f, 4.5f, 12.0f, 0.20f, 0.95f, 0.72f};  // Open Triangle
        default: {
            // Reasonable pitched/filtered fallback for remaining GM percussion (whistles, guiro, cuica, surdo)
            if (note == 71 || note == 72)
                return {DRUM_TRIANGLE, note == 71 ? 2400.0f : 2100.0f, 0.0f, 0.0f, note == 71 ? 14.0f : 4.0f, 20.0f, 0.25f, note == 71 ? 0.25f : 0.70f, 0.72f};
            if (note >= 85 && note <= 87)
                return {DRUM_TOM, note == 86 ? 92.0f : 84.0f, 30.0f, 18.0f, note == 86 ? 18.0f : 6.0f, 30.0f, 0.50f, 0.45f, 1.05f};
            return {DRUM_SHAKER, 3600.0f, 0.0f, 0.0f, 22.0f, 20.0f, 0.28f, 0.20f, 0.68f};
        }
    }
}

struct VoiceState {
    float phase = 0.0f;
    float phase2 = 0.0f;   // Chorus / fifth / metallic secondary oscillator
    float modPhase = 0.0f; // Modulator phase (tracks continuously for smooth bends/vibrato)
    float vibPhase = 0.0f;
    float fltPrevIn = 0.0f;
    float fltHp = 0.0f;    // 1st-stage high-pass state
    float fltHp2 = 0.0f;   // 2nd-stage high-pass / band-pass state
    float fltLp = 0.0f;    // Low-pass smoothing state
    uint32_t noise = 1u;
    float lastEnv = 0.0f;
};

// Render `seg` samples of one built-in GM voice into `mixL`/`mixR` (or advance silently if nullptr).
// Returns false if the voice naturally ended during this segment.
inline bool renderVoice(
    VoiceState& vs,
    int program,
    int note,
    bool isDrum,
    uint64_t age0Frames,
    bool released,
    uint64_t rel0Frames,
    float bendScale,
    float modWheel,   // 0..1 (CC1 / 127)
    float gainL,
    float gainR,
    size_t seg,
    double* mixL,
    double* mixR
) noexcept {
    if (seg == 0) return true;
    const Tables& tab = tables();

    if (isDrum) {
        const DrumSpec ds = drumSpecForNote(note);
        const uint64_t maxFrames = uint64_t(ds.maxSec * float(kSampleRate));
        if (age0Frames >= maxFrames) return false;
        size_t live = seg;
        bool ended = false;
        if (maxFrames - age0Frames <= live) {
            live = size_t(maxFrames - age0Frames);
            ended = true;
        }
        // Choke release (only used when hi-hat/whistle/triangle choke fires: fast 16 ms fade).
        constexpr uint64_t kChokeFrames = 768;
        if (released) {
            if (rel0Frames >= kChokeFrames) return false;
            if (kChokeFrames - rel0Frames <= live) {
                live = size_t(kChokeFrames - rel0Frames);
                ended = true;
            }
        }
        const float age0 = float(age0Frames) * kInvSampleRate;
        float bodyEnv = std::exp(-age0 * ds.bodyDecay);
        float noiseEnv = std::exp(-age0 * ds.noiseDecay);
        float pitchEnv = ds.pitchDropHz > 0.0f ? std::exp(-age0 * ds.pitchDecay) : 0.0f;
        const float bodyStep = std::exp(-ds.bodyDecay * kInvSampleRate);
        const float noiseStep = std::exp(-ds.noiseDecay * kInvSampleRate);
        const float pitchStep = ds.pitchDropHz > 0.0f ? std::exp(-ds.pitchDecay * kInvSampleRate) : 1.0f;
        float chokeEnv = released ? (1.0f - float(rel0Frames) * (1.0f / float(kChokeFrames))) : 1.0f;
        constexpr float kChokeStep = 1.0f / float(kChokeFrames);

        float ph = vs.phase;
        float ph2 = vs.phase2;
        float prevIn = vs.fltPrevIn;
        float hp = vs.fltHp;
        float hp2 = vs.fltHp2;
        float lp = vs.fltLp;
        uint32_t rng = vs.noise ? vs.noise : 1u;
        const float hpA = ds.hpCoeff;
        const float scaleL = gainL * ds.gain;
        const float scaleR = gainR * ds.gain;

        // Fast 1 ms attack to prevent clicks on sharp transients.
        constexpr uint64_t kAtkFrames = 32;
        for (size_t i = 0; i < live; ++i) {
            const uint64_t curAge = age0Frames + i;
            const float atk = curAge < kAtkFrames ? (float(curAge + 1) * (1.0f / float(kAtkFrames))) : 1.0f;
            rng ^= rng << 13;
            rng ^= rng >> 17;
            rng ^= rng << 5;
            const float rawN = float(int32_t(rng)) * (1.0f / 2147483648.0f);
            // 1st-order high-pass filter: removes muddy low rumble from hats/cymbals/snare wire
            const float nextHp = hpA * (hp + rawN - prevIn);
            prevIn = rawN;
            // 2nd-stage high-pass for crisp metallic shimmer
            const float nextHp2 = hpA * (hp2 + nextHp - hp);
            hp = nextHp;
            hp2 = nextHp2;

            float s = 0.0f;
            switch (ds.type) {
                case DRUM_KICK: {
                    const float f = ds.baseHz + ds.pitchDropHz * pitchEnv;
                    const float body = tab.sinFast(ph);
                    // Subtle warm 2nd harmonic punch + transient click
                    const float click = nextHp * noiseEnv * 0.22f;
                    s = (body + 0.16f * body * body * body) * bodyEnv + click;
                    ph += f * kInvSampleRate;
                    if (ph >= 1.0f) ph -= 1.0f;
                    pitchEnv *= pitchStep;
                    break;
                }
                case DRUM_SNARE: {
                    const float f = ds.baseHz + ds.pitchDropHz * pitchEnv;
                    const float body = tab.sinFast(ph) * bodyEnv * 0.52f;
                    // Snare wire: high-pass noise smoothed slightly at extreme top end
                    lp += 0.55f * (nextHp - lp);
                    const float wire = lp * noiseEnv * 0.82f;
                    s = body + wire;
                    ph += f * kInvSampleRate;
                    if (ph >= 1.0f) ph -= 1.0f;
                    pitchEnv *= pitchStep;
                    break;
                }
                case DRUM_RIM: {
                    const float f = ds.baseHz + ds.pitchDropHz * pitchEnv;
                    s = (0.65f * tab.sinFast(ph) + 0.35f * nextHp2) * bodyEnv;
                    ph += f * kInvSampleRate;
                    if (ph >= 1.0f) ph -= 1.0f;
                    pitchEnv *= pitchStep;
                    break;
                }
                case DRUM_CLAP: {
                    // Iconic triple micro-burst at 0ms, 10ms (480), 21ms (1008) + reverb tail
                    float burst = 0.0f;
                    if (curAge < 480) burst = 1.0f - float(curAge) * (1.0f / 480.0f);
                    else if (curAge < 1008) burst = 1.0f - float(curAge - 480) * (1.0f / 528.0f);
                    else if (curAge < 1536) burst = 1.0f - float(curAge - 1008) * (1.0f / 528.0f);
                    lp += 0.30f * (nextHp - lp);
                    s = lp * (0.75f * burst + 0.55f * noiseEnv);
                    break;
                }
                case DRUM_HIHAT: {
                    // Metallic ring (2 inharmonic partials) + crisp 2-stage high-passed noise
                    const float m1 = tab.sinFast(ph);
                    const float m2 = tab.sinFast(ph2);
                    const float metal = (m1 * m2) * 0.30f;
                    s = (0.78f * nextHp2 + metal) * noiseEnv;
                    ph += ds.baseHz * kInvSampleRate;
                    ph2 += (ds.baseHz * 1.447f) * kInvSampleRate;
                    if (ph >= 1.0f) ph -= 1.0f;
                    if (ph2 >= 1.0f) ph2 -= 1.0f;
                    break;
                }
                case DRUM_CYMBAL: {
                    const float m1 = tab.sinFast(ph);
                    const float m2 = tab.sinFast(ph2);
                    const float shimmer = (m1 * m2) * 0.38f;
                    s = (0.68f * nextHp2 + shimmer) * noiseEnv;
                    ph += ds.baseHz * kInvSampleRate;
                    ph2 += (ds.baseHz * 1.371f) * kInvSampleRate;
                    if (ph >= 1.0f) ph -= 1.0f;
                    if (ph2 >= 1.0f) ph2 -= 1.0f;
                    break;
                }
                case DRUM_TOM: {
                    const float f = ds.baseHz + ds.pitchDropHz * pitchEnv;
                    const float body = tab.sinFast(ph) + 0.14f * tab.sinFast(ph * 1.58f);
                    s = body * bodyEnv + nextHp * noiseEnv * 0.10f;
                    ph += f * kInvSampleRate;
                    if (ph >= 1.0f) ph -= 1.0f;
                    pitchEnv *= pitchStep;
                    break;
                }
                case DRUM_COWBELL: {
                    // Classic dual-tone metallic bell (f & 1.48*f)
                    const float a = tab.sinFast(ph);
                    const float b = tab.sinFast(ph2);
                    const float sqA = a >= 0.0f ? 0.6f : -0.6f;
                    const float sqB = b >= 0.0f ? 0.6f : -0.6f;
                    s = (0.55f * (a + b) + 0.25f * (sqA + sqB)) * 0.55f * bodyEnv;
                    ph += ds.baseHz * kInvSampleRate;
                    ph2 += (ds.baseHz * 1.4815f) * kInvSampleRate;
                    if (ph >= 1.0f) ph -= 1.0f;
                    if (ph2 >= 1.0f) ph2 -= 1.0f;
                    break;
                }
                case DRUM_SHAKER: {
                    s = nextHp2 * noiseEnv;
                    break;
                }
                case DRUM_WOOD: {
                    s = (tab.sinFast(ph) + 0.22f * tab.sinFast(ph * 2.75f)) * bodyEnv;
                    ph += ds.baseHz * kInvSampleRate;
                    if (ph >= 1.0f) ph -= 1.0f;
                    break;
                }
                case DRUM_TRIANGLE: {
                    s = (0.65f * tab.sinFast(ph) + 0.35f * tab.sinFast(ph2)) * bodyEnv;
                    ph += ds.baseHz * kInvSampleRate;
                    ph2 += (ds.baseHz * 2.61f) * kInvSampleRate;
                    if (ph >= 1.0f) ph -= 1.0f;
                    if (ph2 >= 1.0f) ph2 -= 1.0f;
                    break;
                }
            }
            float totalEnv = atk * (released ? chokeEnv : 1.0f);
            if (released) chokeEnv -= kChokeStep;
            bodyEnv *= bodyStep;
            noiseEnv *= noiseStep;
            vs.lastEnv = bodyEnv * totalEnv;
            if (mixL) {
                const float out = s * totalEnv;
                mixL[i] += double(out * scaleL);
                mixR[i] += double(out * scaleR);
            }
        }
        vs.phase = ph;
        vs.phase2 = ph2;
        vs.fltPrevIn = prevIn;
        vs.fltHp = hp;
        vs.fltHp2 = hp2;
        vs.fltLp = lp;
        vs.noise = rng;
        return !(ended && live < seg);
    }

    // ---- Melodic GM instrument voice (programs 0..127) ----
    const Patch& pt = patchForProgram(program);
    const uint64_t relTotalFrames = std::max<uint64_t>(128, uint64_t(pt.releaseSec * float(kSampleRate)));
    size_t live = seg;
    bool ended = false;
    if (released) {
        if (rel0Frames >= relTotalFrames) return false;
        if (relTotalFrames - rel0Frames <= live) {
            live = size_t(relTotalFrames - rel0Frames);
            ended = true;
        }
    }
    const float age0 = float(age0Frames) * kInvSampleRate;
    // Early-terminate plucked/percussive notes once tail decays below -66 dB
    if (pt.tailDecay > 0.0f && age0 * pt.tailDecay > 7.6f) return false;

    const float baseFreq = tab.noteFreq[size_t(note & 127)] * bendScale;
    const float atkFrames = std::max(16.0f, pt.attackSec * float(kSampleRate));
    const float atkStep = 1.0f / atkFrames;
    float atkEnv = std::min(1.0f, float(age0Frames) * atkStep);

    float decEnv = std::exp(-age0 * pt.decayRate);
    const float decStep = std::exp(-pt.decayRate * kInvSampleRate);
    float tailEnv = pt.tailDecay > 0.0f ? std::exp(-age0 * pt.tailDecay) : 1.0f;
    const float tailStep = pt.tailDecay > 0.0f ? std::exp(-pt.tailDecay * kInvSampleRate) : 1.0f;

    const bool brassBloom = pt.modDecay < 0.0f;
    const float modRate = brassBloom ? -pt.modDecay : pt.modDecay;
    float modDec = std::exp(-age0 * modRate);
    const float modStep = std::exp(-modRate * kInvSampleRate);

    float relEnv = released ? (1.0f - float(rel0Frames) / float(relTotalFrames)) : 1.0f;
    const float relStep = 1.0f / float(relTotalFrames);

    // Subtle natural vibrato + MIDI CC1 modulation wheel vibrato (5.5 Hz).
    const float vibSemis = pt.vibDepth + modWheel * 0.45f;
    const float vibAmp = vibSemis > 0.001f ? (vibSemis * 0.057762265f) : 0.0f; // ln(2)/12 * semitones
    constexpr float kVibStep = 5.5f * kInvSampleRate;

    // Gentle high-note FM damping above C6 (avoids digital aliasing on high piano/lead notes).
    const float nyqDamp = baseFreq > 1200.0f ? std::max(0.18f, 1200.0f / baseFreq) : 1.0f;
    const float peakMod = pt.modIndex * nyqDamp;
    const float modFloor = pt.modFloor;
    const float sust = pt.sustainLevel;
    const float invSust = 1.0f - sust;

    if (!mixL) {
        // Silent advance: update phase & envelope cheaply without trig.
        const float dt = float(live) * kInvSampleRate;
        vs.phase += baseFreq * dt;
        vs.phase -= std::floor(vs.phase);
        vs.modPhase += baseFreq * pt.modRatio * dt;
        vs.modPhase -= std::floor(vs.modPhase);
        vs.vibPhase += kVibStep * float(live);
        vs.vibPhase -= std::floor(vs.vibPhase);
        const float ageEnd = float(age0Frames + live) * kInvSampleRate;
        vs.lastEnv = std::min(1.0f, float(age0Frames + live) * atkStep)
                   * (sust + invSust * std::exp(-ageEnd * pt.decayRate))
                   * (pt.tailDecay > 0.0f ? std::exp(-ageEnd * pt.tailDecay) : 1.0f)
                   * (released ? std::max(0.0f, 1.0f - float(rel0Frames + live) * relStep) : 1.0f);
        return !(ended && live < seg);
    }

    float ph = vs.phase;
    float ph2 = vs.phase2;
    float mph = vs.modPhase;
    float vph = vs.vibPhase;
    float pDrop = pt.pitchDropHz > 0.0f ? std::exp(-age0 * 24.0f) : 0.0f;
    const float pDropStep = pt.pitchDropHz > 0.0f ? std::exp(-24.0f * kInvSampleRate) : 1.0f;
    uint32_t rng = vs.noise ? vs.noise : 1u;
    float hp = vs.fltHp;
    float prevIn = vs.fltPrevIn;

    const float scaleL = gainL * pt.gain;
    const float scaleR = gainR * pt.gain;
    const float detuneRatio = pt.wave == WAVE_FIFTHS ? 1.4983071f : (1.0f + pt.detune);
    const bool useSecond = (pt.detune > 0.0f || pt.wave == WAVE_FIFTHS);
    const float baseStep = baseFreq * kInvSampleRate;
    const float modRatio = pt.modRatio;

    for (size_t i = 0; i < live; ++i) {
        float env = atkEnv * (sust + invSust * decEnv) * tailEnv;
        if (atkEnv < 1.0f) { atkEnv += atkStep; if (atkEnv > 1.0f) atkEnv = 1.0f; }
        decEnv *= decStep;
        tailEnv *= tailStep;
        if (released) { env *= relEnv; relEnv -= relStep; if (relEnv < 0.0f) relEnv = 0.0f; }

        const float modAmt = brassBloom
            ? peakMod * (1.0f - modDec) * (modFloor + (1.0f - modFloor) * decEnv)
            : peakMod * (modFloor + (1.0f - modFloor) * modDec);
        modDec *= modStep;

        float step = baseStep;
        if (pt.pitchDropHz > 0.0f) {
            step += (pt.pitchDropHz * pDrop) * kInvSampleRate;
            pDrop *= pDropStep;
        }
        if (vibAmp > 0.0f) {
            step *= (1.0f + vibAmp * tab.sinFast(vph));
            vph += kVibStep;
            if (vph >= 1.0f) vph -= 1.0f;
        }

        float w = 0.0f;
        const float modSig = tab.sinFast(mph) * modAmt;
        switch (pt.wave) {
            case WAVE_FM: {
                w = tab.sinFast(ph + modSig);
                if (useSecond) w = 0.62f * w + 0.38f * tab.sinFast(ph2 + modSig * 0.8f);
                break;
            }
            case WAVE_SAW_FM: {
                // Bright sawtooth-like FM spectrum (strings, brass, synth bass, saw lead)
                const float c1 = tab.sinFast(ph + modSig);
                const float c2 = tab.sinFast(ph * 2.0f + modSig * 0.6f);
                w = 0.72f * c1 + 0.28f * c2;
                if (useSecond) w = 0.60f * w + 0.40f * tab.sinFast(ph2 + modSig * 0.85f);
                break;
            }
            case WAVE_SQUARE: {
                // Warm band-limited square / reed spectrum (odd harmonics 1, 3, 5)
                const float c1 = tab.sinFast(ph + modSig * 0.45f);
                const float c3 = tab.sinFast(ph * 3.0f);
                const float c5 = nyqDamp > 0.45f ? tab.sinFast(ph * 5.0f) : 0.0f;
                w = 0.66f * c1 + 0.24f * c3 + 0.10f * c5;
                if (useSecond) w = 0.62f * w + 0.38f * tab.sinFast(ph2 + modSig * 0.45f);
                break;
            }
            case WAVE_ORGAN: {
                // Hammond drawbar additive blend (16', 8', 5-1/3', 4', 2-2/3')
                const float f1 = tab.sinFast(ph);
                const float f2 = tab.sinFast(ph * 2.0f);
                const float f3 = tab.sinFast(ph * 3.0f);
                const float f4 = tab.sinFast(ph * 4.0f);
                const float f6 = nyqDamp > 0.45f ? tab.sinFast(ph * 6.0f) : 0.0f;
                w = 0.44f * f1 + 0.26f * f2 + 0.14f * f3 + 0.10f * f4 + 0.06f * f6;
                if (useSecond) w = 0.78f * w + 0.22f * tab.sinFast(ph2);
                break;
            }
            case WAVE_OVERDRIVE: {
                // Warm overdrive / distortion guitar via soft rational saturation
                float drv = tab.sinFast(ph + modSig) + 0.30f * tab.sinFast(ph * 2.0f);
                if (useSecond) drv = 0.65f * drv + 0.35f * tab.sinFast(ph2 + modSig);
                drv *= 2.4f;
                w = drv / (1.0f + std::fabs(drv) * 0.85f);
                break;
            }
            case WAVE_FIFTHS: {
                w = 0.56f * tab.sinFast(ph + modSig) + 0.44f * tab.sinFast(ph2 + modSig * 0.7f);
                break;
            }
            case WAVE_NOISE_MIX: {
                rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
                const float n = float(int32_t(rng)) * (1.0f / 2147483648.0f);
                const float nextHp = 0.55f * (hp + n - prevIn);
                prevIn = n; hp = nextHp;
                const float breath = nextHp * (0.08f + 0.28f * decEnv);
                w = 0.84f * tab.sinFast(ph + modSig) + breath;
                break;
            }
        }

        ph += step;
        if (ph >= 1.0f) ph -= (ph < 2.0f ? 1.0f : std::floor(ph));
        mph += step * modRatio;
        if (mph >= 1.0f) mph -= (mph < 2.0f ? 1.0f : std::floor(mph));
        if (useSecond) {
            ph2 += step * detuneRatio;
            if (ph2 >= 1.0f) ph2 -= (ph2 < 2.0f ? 1.0f : std::floor(ph2));
        }

        const float out = w * env;
        mixL[i] += double(out * scaleL);
        mixR[i] += double(out * scaleR);
        vs.lastEnv = env;
    }

    vs.phase = ph;
    vs.phase2 = ph2;
    vs.modPhase = mph;
    vs.vibPhase = vph;
    vs.noise = rng;
    vs.fltHp = hp;
    vs.fltPrevIn = prevIn;
    return !(ended && live < seg);
}

} // namespace j2me_gm
#endif
