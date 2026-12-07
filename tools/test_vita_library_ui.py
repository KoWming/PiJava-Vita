#!/usr/bin/env python3
"""HOST verification for the upstream-aligned launcher list (APP 00.70).

Covers, without a Vita and without touching the VM:
  * persisted list order (J2ME_MENU v3) with v1/v2 compatibility and corruption
    rejection;
  * play-history file round trip, labels and corruption rejection;
  * recent/playtime/name sort orders;
  * bounded JAR icon extraction (stored + deflated members, CRC, declaration),
    40x40 aspect fit, negative caching;
  * rendered geometry with the library pane (numbers at x<=108, icon at 116,
    title at 164, two playtime columns right-aligned at 836) and the guarantee
    that the legacy pane keeps its old 82 px title and four options;
  * the 更多设置 sheet.
"""
from __future__ import annotations

import hashlib
import os
import shutil
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "src"
HOST = ROOT / "tools" / "testsupport" / "vita_library_ui_host.cpp"


def png_4x4() -> bytes:
    """Minimal valid 4x4 RGBA PNG (stored IDAT, correct CRCs)."""
    import struct
    import zlib

    def chunk(tag: bytes, payload: bytes) -> bytes:
        return (
            struct.pack(">I", len(payload))
            + tag
            + payload
            + struct.pack(">I", zlib.crc32(tag + payload) & 0xFFFFFFFF)
        )

    ihdr = struct.pack(">IIBBBBB", 4, 4, 8, 6, 0, 0, 0)
    raw = b""
    for _y in range(4):
        raw += b"\x00" + bytes([255, 0, 0, 255]) * 4
    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", ihdr)
        + chunk(b"IDAT", zlib.compress(raw, 9))
        + chunk(b"IEND", b"")
    )


def build_fixture(path: Path) -> dict[str, str]:
    manifest = (
        "Manifest-Version: 1.0\r\n"
        "MIDlet-Name: Fixture\r\n"
        "MIDlet-Version: 1.0\r\n"
        "MIDlet-Icon: /icon.png\r\n"
        "MIDlet-1: Fixture, /icon.png, FixtureMidlet\r\n"
        "\r\n"
    ).encode()
    icon = png_4x4()
    payload = b"HELLO-ICON-PAYLOAD"
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as jar:
        jar.writestr("META-INF/MANIFEST.MF", manifest, compress_type=zipfile.ZIP_STORED)
        jar.writestr("icon.png", icon, compress_type=zipfile.ZIP_STORED)
        jar.writestr("data.bin", payload, compress_type=zipfile.ZIP_DEFLATED)
    data = path.read_bytes()
    return {
        "jar": str(path),
        "jar_sha256": hashlib.sha256(data).hexdigest(),
        "icon_sha256": hashlib.sha256(icon).hexdigest(),
        "payload_sha256": hashlib.sha256(payload).hexdigest(),
        "bytes": str(len(data)),
    }


def compile_and_run(stage: Path, fixture: Path, label: str, extra: list[str]) -> tuple[bool, str]:
    puff = stage / f"puff-{label}.o"
    subprocess.run(
        ["cc", "-O2", "-std=c11", "-c", str(SRC / "puff.c"), "-o", str(puff)],
        check=True,
        capture_output=True,
    )
    exe = stage / f"library-{label}"
    subprocess.run(
        [
            "c++",
            "-std=c++17",
            "-O2" if label == "o2" else "-O1",
            "-g",
            "-Wall",
            "-Wextra",
            "-Wno-misleading-indentation",
            "-fno-omit-frame-pointer",
            f"-I{SRC}",
            *extra,
            str(HOST),
            str(puff),
            "-o",
            str(exe),
        ],
        check=True,
        capture_output=True,
        text=True,
    )
    env = dict(os.environ)
    env["PJ_TEST_DIR"] = str(stage)
    proc = subprocess.run([str(exe), str(fixture)], capture_output=True, text=True, env=env)
    out = proc.stdout + proc.stderr
    ok = proc.returncode == 0 and "failures=0" in out
    if "runtime error" in out or "AddressSanitizer" in out:
        ok = False
    return ok, out.strip()


def main() -> int:
    stage = Path(tempfile.mkdtemp(prefix="pijava-library-ui-"))
    summary: dict[str, object] = {"stage": str(stage), "runs": {}, "passed": False}
    try:
        fixture = stage / "fixture.jar"
        meta = build_fixture(fixture)
        summary["fixture"] = meta

        ok_o2, out_o2 = compile_and_run(stage, fixture, "o2", [])
        ok_san, out_san = compile_and_run(
            stage,
            fixture,
            "san",
            ["-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie"],
        )
        summary["runs"]["o2"] = {"passed": ok_o2, "output": out_o2}
        summary["runs"]["asan"] = {"passed": ok_san, "output": out_san}
        summary["passed"] = bool(ok_o2 and ok_san)

        for key, value in summary["runs"].items():
            print(f"[{key}] {'PASS' if value['passed'] else 'FAIL'}: {value['output'].splitlines()[-1] if value['output'] else 'no output'}")
        checks = 0
        for value in summary["runs"].values():
            for line in value["output"].splitlines():
                if line.startswith("VITA_LIBRARY_UI checks="):
                    checks = int(line.split("checks=")[1].split()[0])
        print(f"VITA_LIBRARY_UI {'PASS' if summary['passed'] else 'FAIL'} "
              f"(checks={checks} x2 configs, fixture {meta['bytes']} B sha256 {meta['jar_sha256'][:16]})")
        return 0 if summary["passed"] else 1
    finally:
        shutil.rmtree(stage, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
