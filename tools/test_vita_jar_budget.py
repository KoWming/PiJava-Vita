#!/usr/bin/env python3
"""Compile production Vita ZIP/nested-JAR excerpts; use only temporary outputs."""
import io
import os
from pathlib import Path
import re
import shlex
import struct
import subprocess
import sys
import tempfile
import zipfile

# Sharing the brace-aware extractor must not create repository bytecode outputs.
sys.dont_write_bytecode = True
from test_vita_lifecycle import function

ROOT = Path(__file__).resolve().parents[1]
MIB = 1024 * 1024


def build_unit():
    source = (ROOT / "src/j2mevm.cpp").read_text()
    host = (ROOT / "src/vita/vita_host.inc").read_text()
    launch = function(host, "static bool launch_jar(")
    release_match = re.search(r"^\s*(std::vector<uint8_t>\(\)\.swap\(bytes\);)", launch, re.M)
    assert release_match, "Compressed staging buffer must be released before VM startup"
    release = release_match.group(1)
    assert (launch.index("const std::string identity=rms_jar_identity(")
            < release_match.start() < launch.index("if(!unpack_nested_jars(error))")
            < launch.index("std::string main=manifest_midlet();")), (
                "Release compressed bytes after identity and before nested expansion/class parsing")
    endian = "\n".join(re.findall(r"^static uint(?:16|32)_t ru(?:16|32)le\([^\n]+", source, re.M))
    reader = function(source, "static bool unzip(")
    crc = function(source, "static uint32_t crc32(const uint8_t* data, size_t n) {")
    ru32 = function(source, "static uint32_t ru32(const uint8_t* p) {")
    nested = function(host, "static bool unpack_nested_jars(std::string& error) {")
    return r'''
#include <cstdint>
#include <vector>
#include <string>
#include <unordered_map>
#include <fstream>
#include <iterator>
#include <iostream>
#include "archive_crc32.h"
extern "C" int puff(unsigned char*,unsigned long*,const unsigned char*,unsigned long*);
#define J2ME_HOST_VITA 1
#define VMS_CL(name) name
''' + endian + "\n" + ru32 + "\n" + crc + "\n" + reader + r'''
std::unordered_map<std::string,std::vector<uint8_t>> g_jar_files;
void log_line(const std::string&) {}
''' + nested + "\nstatic bool staging_release_test(){std::vector<uint8_t> bytes(4096,1);" + release + r'''
return bytes.empty()&&bytes.capacity()==0;}
int main(int argc,char** argv) {
    if(argc!=4)return 2;
    if(!staging_release_test())return 3;
    const std::string mode=argv[1],expected=argv[3];
    std::ifstream file(argv[2],std::ios::binary);
    std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(file),{}};
    std::unordered_map<std::string,std::vector<uint8_t>> out{{"preserved",{1}}};
    std::string error;
    bool ok=unzip(bytes,out,error);
    if(mode=="unzip") {
        if(expected=="OK")return ok&&out.count("hello.txt")?0:1;
        return !ok&&error.find(expected)!=std::string::npos&&out.count("preserved")?0:1;
    }
    if(!ok){std::cerr<<"Outer unzip: "<<error<<"\n";return 4;}
    g_jar_files=std::move(out);
    const auto before=g_jar_files;
    ok=unpack_nested_jars(error);
    if(expected=="MERGED") {
        if(!ok||!g_jar_files.count("Inner.class"))return 5;
        if(g_jar_files.count("keep.txt") && g_jar_files.at("keep.txt")!=std::vector<uint8_t>{'o','u','t','e','r'})return 6;
        if(g_jar_files.count("META-INF/MANIFEST.MF") && g_jar_files.at("META-INF/MANIFEST.MF")!=std::vector<uint8_t>{'n','e','s','t','e','d'})return 7;
        return 0;
    }
    if(expected=="SKIPPED")return ok&&g_jar_files==before?0:8;
    return !ok&&error.find(expected)!=std::string::npos&&g_jar_files==before?0:9;
}
'''


def zip_bytes(entries):
    stream = io.BytesIO()
    with zipfile.ZipFile(stream, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=1) as archive:
        for name, data in entries:
            archive.writestr(name, data)
    return stream.getvalue()


def outer_at_budget(nested, headroom):
    """Outer resources are <=16 MiB each and total exactly 64 MiB-headroom."""
    entries = [("payload.jar", nested)]
    remaining = 64 * MIB - headroom - len(nested)
    while remaining:
        length = min(16 * MIB, remaining)
        entries.append(("padding-" + str(len(entries)), bytes(length)))
        remaining -= length
    return zip_bytes(entries)


def negative_controls(unit):
    cases = [
        ("staging capacity", "std::vector<uint8_t>().swap(bytes);", "bytes.clear();", "good.jar"),
        ("ZIP entry count", "if(count>8192)", "if(false)", "entry-count.jar"),
        ("ZIP entry bytes", "usize>16u*1024u*1024u || ", "", "oversized-entry.jar"),
        ("ZIP total bytes", "usize>64u*1024u*1024u-expanded_bytes", "false", "expanded-total.jar"),
        ("nested entry count", "entries>8192||", "", "nested-entry-count.jar"),
        ("nested total bytes", "bytes>64u*1024u*1024u", "false", "nested-expanded-total.jar"),
    ]
    for name, old, new, case in cases:
        assert unit.count(old) == 1, "Missing mutation target: " + name
        yield name, unit.replace(old, new, 1), case


def main():
    unit = build_unit()
    mutations = list(negative_controls(unit))
    with tempfile.TemporaryDirectory(prefix="vita-jar-budget-") as temporary:
        directory = Path(temporary)
        source, puff = directory / "test.cpp", directory / "puff.o"
        subprocess.run(shlex.split(os.environ.get("CC", "cc")) + [
            "-O2", "-c", str(ROOT / "src/puff.c"), "-o", str(puff)], check=True)

        def compile_unit(contents, name):
            source.write_text(contents)
            binary = directory / name
            subprocess.run(shlex.split(os.environ.get("CXX", "c++")) + [
                "-std=c++17", "-O2", "-I" + str(ROOT / "src"), str(source), str(puff), "-o", str(binary)], check=True)
            return binary

        binary = compile_unit(unit, "test")
        cases = {}

        def run(name, data, expected, mode="unzip"):
            path = directory / name
            path.write_bytes(data)
            cases[name] = (mode, path, expected)
            subprocess.run([str(binary), mode, str(path), expected], check=True, timeout=20)

        good = zip_bytes([("hello.txt", b"hello Vita")])
        run("good.jar", good, "OK")
        large = bytearray(good)
        central = large.index(b"PK\x01\x02")
        struct.pack_into("<I", large, central + 24, 16 * MIB + 1)
        run("oversized-entry.jar", large, "expanded resource budget")
        count = bytearray(good)
        end = count.rindex(b"PK\x05\x06")
        struct.pack_into("<HH", count, end + 8, 8193, 8193)
        run("entry-count.jar", count, "entry budget")
        resource = bytes(16 * MIB)
        run("expanded-total.jar", zip_bytes([(f"large-{i}", resource) for i in range(5)]),
            "expanded resource budget")

        inner = zip_bytes([("Inner.class", b"\xca\xfe\xba\xbe")])
        merged_inner = zip_bytes([
            ("Inner.class", b"\xca\xfe\xba\xbe"), ("keep.txt", b"inner"),
            ("META-INF/MANIFEST.MF", b"nested")])
        run("nested-merge.jar", zip_bytes([
            ("payload.JAR", merged_inner), ("keep.txt", b"outer"),
            ("META-INF/MANIFEST.MF", b"outer manifest")]), "MERGED", "nested")
        run("class-container.jar", zip_bytes([
            ("Outer.class", b"\xca\xfe\xba\xbe"), ("broken.jar", b"not a ZIP")]), "SKIPPED", "nested")
        run("plain.jar", zip_bytes([("hello.txt", b"plain resource")]), "SKIPPED", "nested")
        run("ambiguous.jar", zip_bytes([("one.jar", inner), ("two.jar", inner)]), "SKIPPED", "nested")
        run("invalid-nested.jar", zip_bytes([("broken.jar", b"not a ZIP")]), "end directory missing", "nested")
        run("nested-entry-count.jar", zip_bytes(
            [("payload.jar", inner)] + [(f"outer-{i}", b"") for i in range(8191)]),
            "nested JAR exceeds Vita aggregate resource budget", "nested")
        run("nested-entry-boundary.jar", zip_bytes(
            [("payload.jar", inner)] + [(f"outer-{i}", b"") for i in range(8190)]), "MERGED", "nested")
        run("nested-expanded-total.jar", outer_at_budget(inner, 0),
            "nested JAR exceeds Vita aggregate resource budget", "nested")
        run("nested-byte-boundary.jar", outer_at_budget(inner, 4), "MERGED", "nested")

        for index, (name, mutated, case) in enumerate(mutations):
            mutant = compile_unit(mutated, "mutation-" + str(index))
            mode, path, expected = cases[case]
            result = subprocess.run([str(mutant), mode, str(path), expected],
                                    capture_output=True, timeout=20)
            assert result.returncode > 0, ("Negative control unexpectedly passed: " + name,
                                           result.returncode, result.stderr.decode(errors="replace"))
    print("Vita JAR budgets PASS: valid ZIP; 16MiB entry / 64MiB expansion / 8192 entry limits; "
          "nested merge/preservation/manifest replacement, nested aggregate boundaries and "
          "transactional rejection; compressed staging released before nested/class parsing; "
          + str(len(mutations)) + " negative controls rejected")


if __name__ == "__main__":
    main()
