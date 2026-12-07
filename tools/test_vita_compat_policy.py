#!/usr/bin/env python3
"""Host compatibility POLICY regressions; never real-game/Vita compatibility proof.

Compiles untouched production headers plus exact native compatibility excerpts.
The C++ fixture supplies minimal VM-shaped storage/services, not policy models.
Every build/run/mutation uses an owned temporary directory. No SDK, JAR, user
storage, emulator, application build, production edit, or third-party dependency.
"""
import argparse
import hashlib
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "src"
FIXTURE = ROOT / "tools/fixtures/VitaCompatPolicy.cpp"
GROUPS = ("system", "farm", "canvas", "star", "sound", "key")
EXCERPTS = (
    ("runtime/midp_bridge.inc", 'if (name == "getProperty") {',
     'static void production_property(const std::string& name) {\n', '\n}\n'),
    ("runtime/class_loader.inc", 'if (this_name == "java/lang/System" || name == "java/lang/System") {',
     'static void production_system_hook(const std::string& this_name,const std::string& name,int id) {\n', '\n}\n'),
    ("j2mevm.cpp", 'static void select_screen_sidecar(const std::string& jar,const std::string& identity="") {', '', '\n'),
    ("j2mevm.cpp", '// This released package selects absent sound1.mp3 by default but supplies',
     'static void production_sound_alias(const std::string& identity) {\n', '\n}\n'),
    ("j2mevm.cpp", 'static int adapt_key(int code) {', '', '\n'),
)
MUTATIONS = (
    ("nokia6280-vendor", "runtime/midp_bridge.inc", 'if (plat.find("Nokia6280") != std::string::npos)',
     'if (false)', "system", "Nokia6280 vendor branch"),
    ("other-property-null", "runtime/midp_bridge.inc",
     'ret_ref(it == VMS_CL(g_props).end() ? 0 : make_string(it->second));', 'ret_ref(0);',
     "system", "other props preserved"),
    ("loader-intercept", "runtime/class_loader.inc", 'm.native = true;', 'm.native = false;',
     "system", "System getProperty is intercepted"),
    ("farm-timeout", "farm_startup.h", 'deadline = now + 30000;', 'deadline = now + 30001;',
     "farm", "Farm timeout exact30000ms"),
    ("farm-key-overflow", "farm_startup.h", 'keys.size() == 64', 'keys.size() == 65',
     "farm", "Farm 65th key overflows"),
    ("farm-pause-deadline", "farm_startup.h", 'if (now > paused_at) deadline += now - paused_at;',
     'if (false) deadline += now - paused_at;', "farm", "Farm pause extends deadline"),
    ("automatic-size-reenabled", "j2mevm.cpp",
     'int w=240,h=320;const int result=logical_screen::sidecar(jar,w,h);',
     'int w=240,h=320;const int result=logical_screen::sidecar(jar,w,h);'
     'if(result==0){auto inferred=canvas_resolution::automatic(identity,VMS_CL(g_props));w=inferred.w;h=inferred.h;}',
     "canvas", "selector keeps automatic detection disabled"),
    ("star-fingerprint-ignored", "star_map_bounds_compat.h", 'if(fingerprint!=0x2397c1c2u)return false;',
     'if(false)return false;', "star", "star changed bytecode rejected"),
    ("sound-sha-guard-removed", "j2mevm.cpp",
     'identity=="0e5e8024cbe7405614aff5d1366f6b9fc6bb1824023ecedbf03dc973c26521fe"',
     'true', "sound", "sound alias only exact eligible combination"),
    ("sound-existing-property-overwritten", "j2mevm.cpp", '!VMS_CL(g_props).count("sound")',
     '(!VMS_CL(g_props).count("sound")||VMS_CL(g_props).at("sound")!="0")',
     "sound", "sound alias only exact eligible combination"),
    ("fullcanvas-type-guard-removed", "j2mevm.cpp",
     'type_compatible(VMS_RS(g_current), "com/nokia/mid/ui/FullCanvas")',
     'true', "key", "ordinary canvas keeps key code"),
    ("fullcanvas-down-conversion-wrong", "j2mevm.cpp", 'if (code == 6) return -2;',
     'if (code == 6) return -3;', "key", "FullCanvas key adaptation"),
)


def extract_block(source, anchor):
    """Keep a full exact C++ block, ignoring braces inside comments/literals."""
    if source.count(anchor) != 1:
        raise RuntimeError(f"Need one exact production anchor: {anchor!r}")
    start = source.index(anchor)
    brace = source.index("{", start)
    depth, state, escaped, index = 0, "code", False, brace
    while index < len(source):
        char = source[index]
        pair = source[index:index + 2]
        if state == "line":
            if char == "\n":
                state = "code"
        elif state == "comment":
            if pair == "*/":
                state = "code"
                index += 1
        elif state in ('"', "'"):
            if escaped:
                escaped = False
            elif char == "\\":
                escaped = True
            elif char == state:
                state = "code"
        elif pair in ("//", "/*"):
            state = "line" if pair == "//" else "comment"
            index += 1
        elif char in ('"', "'"):
            state = char
        elif char == "{":
            depth += 1
        elif char == "}":
            depth -= 1
            if depth == 0:
                return source[start:index + 1], source.count("\n", 0, start) + 1
        index += 1
    raise RuntimeError(f"Unclosed production block: {anchor!r}")


def snapshot(fixture):
    sources = {}

    def visit(path):
        path = path.resolve()
        relative = path.relative_to(SOURCE)
        if relative in sources:
            return
        text = path.read_text(encoding="utf-8")
        sources[relative] = text
        for name in re.findall(r'^\s*#\s*include\s+"([^"\n]+)"', text, re.M):
            visit(path.parent / name)

    for name in re.findall(r'^\s*#\s*include\s+"([^"\n]+)"', fixture, re.M):
        if name != "policy_excerpts.h":
            visit(SOURCE / name)
    for name, _, _, _ in EXCERPTS:
        # Excerpt inputs are recorded whole, but do not drag in the entire VM.
        sources[Path(name)] = (SOURCE / name).read_text(encoding="utf-8")
    return sources


def build(directory, sources, fixture, sanitize=False):
    directory.mkdir()
    include = directory / "src"
    for relative, text in sources.items():
        path = include / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
    generated = []
    for name, anchor, prefix, suffix in EXCERPTS:
        body, line = extract_block(sources[Path(name)], anchor)
        generated += [prefix, f'#line {line} "src/{name}"\n', body, suffix]
    (include / "policy_excerpts.h").write_text("".join(generated), encoding="utf-8")
    cpp, binary = directory / "fixture.cpp", directory / "compat-policy"
    cpp.write_text(fixture, encoding="utf-8")
    flags = ["-std=c++17", "-O1", "-g0", "-Wall", "-Wextra", "-Wno-misleading-indentation"]
    if sanitize:
        flags += ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
    command = shlex.split(os.environ.get("CXX", "c++")) + flags + ["-I", str(include), str(cpp), "-o", str(binary)]
    result = subprocess.run(command, capture_output=True, text=True, timeout=120, check=False)
    if result.returncode:
        raise RuntimeError("Fixture compile failed:\n" + result.stdout + result.stderr)
    return binary


def run(binary, group, directory):
    directory.mkdir()
    return subprocess.run([str(binary), group, str(directory)], cwd=directory,
                          capture_output=True, text=True, timeout=60, check=False)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--negative-controls", action="store_true", help=f"compile {len(MUTATIONS)} isolated production mutants")
    parser.add_argument("--sanitize", action="store_true", help="instrument positive fixture with ASan+UBSan")
    parser.add_argument("--group", choices=GROUPS, action="append", help="only run selected positive groups")
    args = parser.parse_args()
    fixture = FIXTURE.read_text(encoding="utf-8")
    sources = snapshot(fixture)
    digest = hashlib.sha256()
    for name, text in sorted(sources.items()):
        digest.update(str(name).encode() + b"\0" + text.encode())
    print(f"Host rules only; NOT game/Vita proof. Production snapshot: {len(sources)} files sha256={digest.hexdigest()}", flush=True)
    print(f"Fixture sha256={hashlib.sha256(fixture.encode()).hexdigest()}", flush=True)
    selected = tuple(args.group or GROUPS)
    with tempfile.TemporaryDirectory(prefix="vita-compat-policy-") as temporary:
        base = Path(temporary).resolve()
        positive = build(base / "positive", sources, fixture, args.sanitize)
        for group in selected:
            result = run(positive, group, base / f"data-{group}")
            if result.returncode:
                raise RuntimeError(f"Production group {group} failed ({result.returncode}):\n" + result.stdout + result.stderr)
            print(result.stdout.strip(), flush=True)
        if args.negative_controls:
            for name, file, before, after, group, expected in MUTATIONS:
                key = Path(file)
                if sources[key].count(before) != 1:
                    raise RuntimeError(f"Mutation {name} needs one exact source anchor")
                changed = dict(sources)
                changed[key] = sources[key].replace(before, after, 1)
                binary = build(base / name, changed, fixture)
                result = run(binary, group, base / f"data-{name}")
                if result.returncode != 1 or expected not in result.stderr:
                    raise RuntimeError(f"Mutant {name} failed to trigger intended assertion ({result.returncode}):\n" + result.stdout + result.stderr)
                print(f"PASS negative control {name}: detected {expected}", flush=True)
    print(f"PASS compatibility POLICY {len(selected)}/{len(selected)} groups"
          + (f", {len(MUTATIONS)} negative controls" if args.negative_controls else "")
          + (", ASan+UBSan" if args.sanitize else ""), flush=True)


if __name__ == "__main__":
    main()
