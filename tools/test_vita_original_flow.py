#!/usr/bin/env python3
"""Compile real original-UI headers and exercise host-only persistence/controls.

No VitaSDK, JPEG/puff, ROM/game, emulator, or application build is required.
All fixtures and mutations live in a private TemporaryDirectory. The immutable
header snapshot is copied from the checkout at invocation, not a rewritten model.
Run --negative-controls to prove selected production regressions are detected.
This does not test the native host wiring, rendered UI, or real Vita hardware.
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
FIXTURE = ROOT / "tools/fixtures/VitaOriginalFlow.cpp"
GROUPS = ("menu", "editor", "keymap", "controls", "settings", "speed", "chapter", "deletion")

# Each mutation must compile and fail the intended real behavioral assertion.
# A compiler failure or unrelated runtime failure is NOT a passing control.
MUTATIONS = (
    ("menu-repeat-deadline", "menu_actions.h", "next=now+300", "next=now+301",
     "menu", "menu initial repeat at300ms"),
    ("global-clears-other-games", "host_keymap.h", "next.games.erase(id)", "next.games.clear()",
     "keymap", "other game override survives global commit"),
    ("analog-aliases-dpad", "vita/original_controls.h",
     "if(lx<64)result|=bit(host_keymap::SLeft)", "if(lx<64)result|=bit(host_keymap::DLeft)",
     "controls", "left stick does not alias dpad"),
    ("touch-accepts-top-bars", "vita/original_controls.h",
     "if(x<0||x>=960||y<2||y>=542)", "if(x<0||x>=960||y<0||y>=542)",
     "controls", "top letterbox bars do not generate input"),
    ("malformed-main-falls-back", "host_menu_settings.h", "if (!missing) return false;",
     "if (false) return false;", "settings", "malformed main does not recover previous"),
    ("chapter-ignores-jar-replacement", "chapter_save_ui.h",
     "if(chapter_save::jar_identity(sources[selected].path)!=source_id || chapter_save::jar_identity(target_path)!=target_id)",
     "if(false)", "chapter", "changed JAR cannot import"),
)


def snapshot_headers(fixture):
    """Read the exact local quoted-include graph; no broad checkout copies."""
    headers = {}

    def visit(path):
        path = path.resolve()
        relative = path.relative_to(SOURCE)
        if relative in headers:
            return
        source = path.read_text(encoding="utf-8")
        headers[relative] = source
        for include in re.findall(r'^\s*#\s*include\s+"([^"\n]+)"', source, re.M):
            visit(path.parent / include)

    for include in re.findall(r'^\s*#\s*include\s+"([^"\n]+)"', fixture, re.M):
        visit(SOURCE / include)
    return headers


def write_headers(directory, headers):
    for relative, source in headers.items():
        path = directory / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(source, encoding="utf-8")


def compile_fixture(directory, headers, fixture, sanitize=False):
    directory.mkdir()
    include_dir = directory / "src"
    write_headers(include_dir, headers)
    cpp = directory / "fixture.cpp"
    cpp.write_text(fixture, encoding="utf-8")
    binary = directory / "original-flow"
    flags = ["-std=c++17", "-O1", "-g0", "-Wall", "-Wextra", "-Wno-misleading-indentation"]
    if sanitize:
        flags += ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
    command = shlex.split(os.environ.get("CXX", "c++")) + flags + [
        "-I", str(include_dir), str(cpp), "-o", str(binary),
    ]
    result = subprocess.run(command, capture_output=True, text=True, timeout=120, check=False)
    if result.returncode:
        raise RuntimeError("Host fixture compilation failed:\n" + result.stdout + result.stderr)
    return binary


def run_group(binary, group, directory):
    directory.mkdir()
    return subprocess.run([str(binary), group, str(directory)], cwd=directory,
                          capture_output=True, text=True, timeout=60, check=False)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--negative-controls", action="store_true", help="also compile six isolated production mutants")
    parser.add_argument("--sanitize", action="store_true", help="instrument positive fixture with ASan+UBSan")
    parser.add_argument("--group", action="append", choices=GROUPS, help="only run selected positive groups")
    args = parser.parse_args()
    fixture = FIXTURE.read_text(encoding="utf-8")
    headers = snapshot_headers(fixture)
    digest = hashlib.sha256()
    for name, source in sorted(headers.items()):
        digest.update(str(name).encode("utf-8") + b"\0" + source.encode("utf-8"))
    print(f"Production header snapshot: {len(headers)} headers, sha256={digest.hexdigest()}", flush=True)
    selected = tuple(args.group or GROUPS)
    with tempfile.TemporaryDirectory(prefix="vita-original-flow-") as temporary:
        base = Path(temporary).resolve()
        positive = compile_fixture(base / "positive", headers, fixture, args.sanitize)
        for group in selected:
            result = run_group(positive, group, base / f"data-{group}")
            if result.returncode:
                raise RuntimeError(f"Production group {group} failed (exit {result.returncode}):\n" + result.stdout + result.stderr)
            print(result.stdout.strip(), flush=True)
        if args.negative_controls:
            for name, header, before, after, group, expected in MUTATIONS:
                relative = Path(header)
                source = headers[relative]
                if source.count(before) != 1:
                    raise RuntimeError(f"Mutation {name} needs one exact production anchor, got {source.count(before)}")
                mutant = dict(headers)
                mutant[relative] = source.replace(before, after, 1)
                binary = compile_fixture(base / name, mutant, fixture)
                result = run_group(binary, group, base / f"data-{name}")
                if result.returncode != 1 or expected not in result.stderr:
                    raise RuntimeError(f"Negative control {name} did not fail its intended assertion "
                                       f"(exit {result.returncode}):\n" + result.stdout + result.stderr)
                print(f"PASS negative control {name}: detected {expected}", flush=True)
    print(f"PASS: original production flow {len(selected)}/{len(selected)} groups"
          + (", six negative controls" if args.negative_controls else "")
          + (", ASan+UBSan" if args.sanitize else ""), flush=True)


if __name__ == "__main__":
    main()
