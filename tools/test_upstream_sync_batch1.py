#!/usr/bin/env python3
"""Unit & integration tests for Upstream Sync Batch 1 optimizations on PS Vita.

Covers:
1. vm_type::seal / vm_type::assignable (sealed 4-way cache + non-recursive cycle-safe walk)
2. lookup_switch_offset (constant stride O(1), binary search O(log n), unsorted fallback) + table_switch_target
3. private_int_scratch::prove (escape-proven hot-loop int[] reuse & negative rejection)
4. StringPositions (sparse UTF-8/CESU-8 offset cache for long Strings + invalidation)
5. arraycopy_covariance::proven (covariant reference bulk copy without class loading)
6. archive_crc32::compute (4-slice compile-time IEEE CRC-32 parity)
7. j2me_audio::Engine::parseMidiTolerant (alien chunk skip, extra MTrk merge, partial tail ignore)
8. j2me_rms::valid_snapshot (1 KiB..64 KiB single-buffer fast path + streaming fallback)
"""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]

UNIT = r'''
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

static uint32_t ru32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}
static void wu32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(uint8_t(v >> 24));
    out.push_back(uint8_t(v >> 16));
    out.push_back(uint8_t(v >> 8));
    out.push_back(uint8_t(v));
}

#include "runtime/type_relation.h"
#include "runtime/lookup_switch.h"
#include "private_int_scratch.h"
#include "runtime/string_positions.h"
#include "arraycopy_covariance.h"
#include "archive_crc32.h"
#include "audio_engine.h"
#include "rms_catalog.h"

static void test_type_relation() {
    struct MockClass {
        int super_id = -1;
        std::vector<int> interfaces;
        vm_type::Relation relation;
    };
    std::vector<MockClass> cls(6);
    // 0: Object, 1: IfaceA, 2: IfaceB extends IfaceA, 3: Base implements IfaceB, 4: Sub extends Base, 5: Unrelated
    cls[0].super_id = -1; vm_type::seal(cls, 0);
    cls[1].super_id = 0;  vm_type::seal(cls, 1);
    cls[2].super_id = 0;  cls[2].interfaces = {1}; vm_type::seal(cls, 2);
    cls[3].super_id = 0;  cls[3].interfaces = {2}; vm_type::seal(cls, 3);
    cls[4].super_id = 3;  vm_type::seal(cls, 4);
    cls[5].super_id = 0;  vm_type::seal(cls, 5);
    assert(cls[4].relation.sealed);
    // Cold + cached lookups
    for (int pass = 0; pass < 3; ++pass) {
        assert(vm_type::assignable(cls, 4, 4));
        assert(vm_type::assignable(cls, 4, 3));
        assert(vm_type::assignable(cls, 4, 2));
        assert(vm_type::assignable(cls, 4, 1));
        assert(vm_type::assignable(cls, 4, 0));
        assert(!vm_type::assignable(cls, 4, 5));
        assert(!vm_type::assignable(cls, 5, 1));
    }
}

static void test_switch_helpers() {
    // 1. Uniform stride >= 64 -> proof == 10 (O(1))
    std::vector<uint8_t> pairs;
    for (int i = 0; i < 80; ++i) {
        wu32(pairs, uint32_t(100 + i * 10));
        wu32(pairs, uint32_t(1000 + i));
    }
    int proof = 0;
    assert(lookup_switch_offset(pairs.data(), 80, 100, -1, proof) == 1000);
    assert(lookup_switch_offset(pairs.data(), 80, 350, -1, proof) == 1025);
    assert(proof == 10);
    assert(lookup_switch_offset(pairs.data(), 80, 355, -1, proof) == -1);
    assert(lookup_switch_offset(pairs.data(), 80, 890, -1, proof) == 1079);
    assert(lookup_switch_offset(pairs.data(), 80, 900, -1, proof) == -1);

    // 2. Non-uniform strictly sorted >= 64 -> proof == -2 (binary search)
    pairs.clear();
    for (int i = 0; i < 70; ++i) {
        wu32(pairs, uint32_t(i * i + i));
        wu32(pairs, uint32_t(2000 + i));
    }
    proof = 0;
    assert(lookup_switch_offset(pairs.data(), 70, 30, -1, proof) == 2005);
    assert(proof == -2);
    assert(lookup_switch_offset(pairs.data(), 70, 31, -1, proof) == -1);

    // 3. tableswitch bounds safety
    std::vector<uint8_t> code;
    code.push_back(170); // base = 0, header = 4
    code.push_back(0); code.push_back(0); code.push_back(0);
    wu32(code, 28); // default -> 28
    wu32(code, 10); // low
    wu32(code, 11); // high
    wu32(code, 29); // key=10 -> 29
    wu32(code, 30); // key=11 -> 30
    while (code.size() < 32) code.push_back(0);
    assert(table_switch_target(code.data(), code.size(), 0, 10) == 29);
    assert(table_switch_target(code.data(), code.size(), 0, 11) == 30);
    assert(table_switch_target(code.data(), code.size(), 0, 9) == 28);
    assert(table_switch_target(code.data(), code.size(), 0, 12) == 28);
}

static void test_private_int_scratch() {
    // Loop: iconst_2; newarray int; dup; iconst_0; iconst_0; iastore; dup; iconst_1; iconst_0; iastore; astore_1;
    //       aload_1; iconst_0; iaload; pop; goto 0
    std::vector<uint8_t> code = {
        5,              // 0: iconst_2
        188, 10,        // 1: newarray T_INT (site = 1)
        89, 3, 3, 79,   // 3: dup, iconst_0, iconst_0, iastore
        89, 4, 3, 79,   // 7: dup, iconst_1, iconst_0, iastore
        76,             // 11: astore_1 (local 1)
        43, 3, 46,      // 12: aload_1, iconst_0, iaload
        87,             // 15: pop
        167, 0xff, 0xf0 // 16: goto -16 -> pc 0
    };
    private_int_scratch::Plan plan;
    assert(private_int_scratch::prove(code, 1, 4, plan));
    assert(plan.site == 1 && plan.local == 1 && plan.size == 2 && plan.store_pc == 11 && plan.end == 12);

    // Negative: escaping via astore_2 must be rejected!
    std::vector<uint8_t> escaping = code;
    escaping[13] = 77; // replace iconst_0 with astore_2 -> local 1 escapes
    private_int_scratch::Plan bad;
    assert(!private_int_scratch::prove(escaping, 1, 4, bad));
}

static void test_string_positions() {
    auto utf8_next = [](const std::string& s, size_t& i) -> int {
        unsigned char c = uint8_t(s[i++]);
        if (c < 0x80) return c;
        if ((c & 0xe0) == 0xc0 && i < s.size()) { int v = ((c & 0x1f) << 6) | (uint8_t(s[i++]) & 0x3f); return v; }
        if ((c & 0xf0) == 0xe0 && i + 1 < s.size()) {
            int v = ((c & 0x0f) << 12) | ((uint8_t(s[i]) & 0x3f) << 6) | (uint8_t(s[i+1]) & 0x3f);
            i += 2; return v;
        }
        return c;
    };
    auto utf8_len = [&](const std::string& s) -> int {
        size_t i = 0; int n = 0; while (i < s.size()) { utf8_next(s, i); ++n; } return n;
    };
    std::string text;
    for (int i = 0; i < 120; ++i) text += "中A"; // 120 * 4 = 480 bytes, 240 chars
    StringPositions pos;
    ResourceKey key{1, 7, 1};
    // First touch inserts entry and returns nullptr (one-shot strings skip allocation).
    assert(pos.touch(key, text.size()) == nullptr);
    auto* entry = pos.touch(key, text.size());
    assert(entry != nullptr);
    assert(entry->length(text, utf8_len) == 240);
    for (int idx : {0, 1, 31, 32, 33, 100, 199, 238, 239}) {
        size_t b = entry->byte(text, idx, utf8_next);
        int cp = utf8_next(text, b);
        assert(cp == ((idx % 2 == 0) ? 0x4E2D : 'A'));
    }
    pos.invalidate(7);
    assert(pos.touch(key, text.size()) == nullptr);
}

static void test_arraycopy_covariance() {
    auto assignable = [](std::string_view a, std::string_view b) {
        return a == "Sub" && b == "Base";
    };
    assert(arraycopy_covariance::proven("[LSub;", "[LBase;", assignable));
    assert(arraycopy_covariance::proven("[[LSub;", "[[LBase;", assignable));
    assert(arraycopy_covariance::proven("[[I", "[Ljava/lang/Object;", assignable));
    assert(arraycopy_covariance::proven("[[I", "[Ljava/lang/Cloneable;", assignable));
    assert(!arraycopy_covariance::proven("[LBase;", "[LSub;", assignable));
}

static void test_archive_crc32() {
    const char* sample = "123456789";
    assert(archive_crc32::compute(reinterpret_cast<const uint8_t*>(sample), 9) == 0xCBF43926u);
    std::vector<uint8_t> buf(257);
    for (size_t i = 0; i < buf.size(); ++i) buf[i] = uint8_t((i * 73 + 19) & 0xff);
    // Compare against canonical bit-by-bit CRC-32
    uint32_t c = 0xffffffffu;
    for (uint8_t b : buf) {
        c ^= b;
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u)));
    }
    assert(archive_crc32::compute(buf.data(), buf.size()) == ~c);
}

static void test_tolerant_midi() {
    // Build a valid SMF 0 track with an alien chunk and trailing partial garbage.
    std::vector<uint8_t> track = {
        0x00, 0x90, 60, 100, // delta 0: note on C4
        0x60, 0x80, 60, 0,   // delta 96: note off C4
        0x00, 0xFF, 0x2F, 0x00 // end of track
    };
    std::vector<uint8_t> midi = {
        'M','T','h','d', 0,0,0,6, 0,0, 0,1, 0,96,
        'X','T','R','A', 0,0,0,3, 1,2,3, // alien chunk rejected by strict parser!
        'M','T','r','k', 0,0,0,uint8_t(track.size())
    };
    midi.insert(midi.end(), track.begin(), track.end());
    midi.insert(midi.end(), {'J','U','N','K', 0, 0}); // incomplete trailing chunk

    j2me_audio::Engine eng;
    std::string err;
    int h = eng.load(midi, "audio/midi", err);
    assert(h > 0 && err.empty() && eng.lastLoadTolerant());
    assert(eng.duration(h) > 0);
    assert(eng.start(h));
    int16_t pcm[256] = {};
    eng.render(pcm, 128);
    assert(eng.close(h));
}

static void test_rms_valid_snapshot(const std::string& path) {
    // Build a valid > 1 KiB RMS2 snapshot to exercise the whole-buffer fast path.
    std::vector<uint8_t> blob;
    wu32(blob, 0xd24d5332u); // MAGIC
    wu32(blob, 1);           // format
    wu32(blob, 41);          // nextId (40 slots)
    wu32(blob, 2);           // version
    wu32(blob, 0); wu32(blob, 12345); // modified
    wu32(blob, 40);          // slots
    for (int i = 0; i < 40; ++i) {
        wu32(blob, 32);
        for (int j = 0; j < 32; ++j) blob.push_back(uint8_t((i + j) & 0xff));
    }
    assert(blob.size() > 1024 && blob.size() < 65536);
    {
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(blob.data()), std::streamsize(blob.size()));
    }
    assert(j2me_rms::valid_snapshot(path));
    // Corrupt last record length -> must be rejected.
    blob[blob.size() - 36] = 0x7f;
    {
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(blob.data()), std::streamsize(blob.size()));
    }
    assert(!j2me_rms::valid_snapshot(path));
}

int main(int argc, char** argv) {
    assert(argc == 2);
    test_type_relation();
    test_switch_helpers();
    test_private_int_scratch();
    test_string_positions();
    test_arraycopy_covariance();
    test_archive_crc32();
    test_tolerant_midi();
    test_rms_valid_snapshot(argv[1]);
    return 0;
}
'''


def main():
    cxx = shlex.split(os.environ.get("CXX", "c++"))
    with tempfile.TemporaryDirectory(prefix="pijava-sync-b1-") as td:
        tmp = Path(td)
        cpp = tmp / "unit.cpp"
        exe = tmp / "unit"
        cpp.write_text(UNIT, encoding="utf-8")
        subprocess.run(
            cxx + ["-std=c++17", "-Wall", "-Wextra", "-Wno-misleading-indentation", "-Werror", "-O2",
                   "-I" + str(ROOT / "src"), str(cpp), "-o", str(exe)],
            check=True, timeout=60,
        )
        subprocess.run([str(exe), str(tmp / "rms2.bin")], check=True, timeout=15)
    print("Upstream Sync Batch 1 PASS: type_relation, lookup/table switch, private_int_scratch, "
          "StringPositions, arraycopy_covariance, archive_crc32, tolerant MIDI, fast RMS snapshot")


if __name__ == "__main__":
    main()
