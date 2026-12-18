#!/usr/bin/env python3
"""Package a Vita ELF with VitaSDK, then normalize and verify the VPK atomically.

The SDK performs ELF -> VELF -> compressed SELF and SFO/VPK creation. Python's
stdlib canonicalizes ZIP order/timestamps/permissions (no Pillow dependency).
Runtime assets are packaged at app0:/classes, app0:/font and app0:/skins,
never ux0:/data.
"""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import zipfile

from vita_verify import (CheckError, CORE_CLASSES, FONTS, LIVEAREA, SKINS,
                         SOUNDFONTS, UI_FONTS, UI_FONT_LICENSES, check_class,
                         check_elf, check_font, check_livearea, check_png,
                         check_sf2, check_skin, check_ttf, check_ui_license,
                         safe_path, validate_metadata, verify as verify_vpk)

ROOT = Path(__file__).resolve().parent.parent
TITLE_ID = "PJAV00001"
APP_NAME = "Pi Java Vita"


def parse_vita_release_version(raw=None):
    """Normalize a release version/tag (e.g. 'v0.85', '00.85', 'v1.0.0') into
    (release_tag, sfo_app_version 'NN.NN')."""
    if raw is None or not str(raw).strip():
        ver_file = ROOT / "VERSION"
        raw = ver_file.read_text(encoding="utf-8").strip() if ver_file.is_file() else "v0.85"
    text = str(raw).strip()
    if not text or not re.fullmatch(r"[A-Za-z0-9._-]+", text) or ".." in text:
        raise PackError("invalid Vita release version: " + repr(raw))
    if text[0] in ("v", "V") and len(text) > 1 and text[1].isdigit():
        release_tag = "v" + text[1:]
    elif text[0].isdigit():
        release_tag = "v" + text
    else:
        release_tag = text
    nums = [int(part) for part in re.findall(r"[0-9]+", release_tag)]
    if not nums:
        raise PackError("Vita release version must contain numeric digits: " + repr(raw))
    major = min(99, nums[0])
    minor = min(99, nums[1] if len(nums) > 1 else 0)
    app_ver = f"{major:02d}.{minor:02d}"
    return release_tag, app_ver


RELEASE_VERSION, APP_VERSION = parse_vita_release_version()
RESOURCE_ROOT = ROOT / "assets" / "vita"
PACK_TOOLS = ("vita-elf-create", "vita-make-fself", "vita-mksfoex", "vita-pack-vpk")
ASSET_DIRECTORIES = ("classes", "font", "skins", "soundfont")
LICENSE_FILES = {
    "LICENSE": "licenses/PiJava-GPL-3.0.txt",
    "assets/vita/LICENSE.txt": "licenses/Vita-resources.txt",
    "assets/LOGO.md": "licenses/PiJava-logo.txt",
    "third_party/unifont/LICENSE.txt": "licenses/Unifont.txt",
    "third_party/small12/README.txt": "licenses/small12.txt",
    "third_party/small12/WQY-COPYING.txt": "licenses/WenQuanYi-COPYING.txt",
    "third_party/small12/WQY-AUTHORS.txt": "licenses/WenQuanYi-AUTHORS.txt",
    "third_party/ui-fonts/README.md": "licenses/UI-fonts.txt",
    "third_party/ui-fonts/DejaVu-copyright.txt": "licenses/DejaVu-copyright.txt",
    "third_party/ui-fonts/Droid-copyright.txt": "licenses/Droid-copyright.txt",
    "third_party/ui-fonts/Apache-2.0.txt": "licenses/Apache-2.0.txt",
    "third_party/timgm6mb/copyright.txt": "licenses/TimGM6mb-copyright.txt",
    "licenses/GPL-2.0.txt": "licenses/GPL-2.0.txt",
    "assets/phone-skins/README.md": "licenses/Original-skins.txt",
    "licenses/mascotme.txt": "licenses/MascotME-MIT.txt",
    "licenses/mascotme-source.json": "licenses/MascotME-source.json",
}


class PackError(Exception):
    pass


def run(label, arguments):
    print(label, flush=True)
    print("COMMAND " + json.dumps([str(a) for a in arguments]), flush=True)
    subprocess.run([str(a) for a in arguments], cwd=ROOT, check=True)


def tool(sdk, name):
    path = Path(sdk) / "bin" / name
    if not path.is_file() or not os.access(path, os.X_OK):
        raise PackError("missing VitaSDK tool: " + str(path))
    return path


def collect_files(source, destination):
    """Enumerate individual files deterministically; never follow asset symlinks."""
    source = Path(source)
    if source.is_symlink() or not source.is_dir():
        raise PackError("missing or symlinked asset directory: " + str(source))
    result = []
    for path in sorted(source.rglob("*")):
        if path.is_symlink():
            raise PackError("symlinked runtime asset: " + str(path))
        if path.is_file():
            name = destination.rstrip("/") + "/" + path.relative_to(source).as_posix()
            safe_path(name)
            result.append((path, name))
        elif not path.is_dir():
            raise PackError("non-regular runtime asset: " + str(path))
    return result


def resource_files(icon=None, resources=RESOURCE_ROOT):
    resources = Path(resources)
    icon = Path(icon) if icon else resources / "icon0.png"
    template = resources / "livearea/contents/template.xml"
    if not icon.is_file() or not template.is_file():
        raise PackError("missing Vita resources; run python3 -B assets/vita/generate.py")
    entries = [(icon, "sce_sys/icon0.png"), (template, LIVEAREA + "template.xml")]
    contents = resources / "livearea/contents"
    candidates = {LIVEAREA + p.name for p in contents.iterdir() if p.is_file() and not p.is_symlink()}
    check_png(icon.read_bytes(), (128, 128), "icon0.png")
    for name, dimensions in check_livearea(template.read_bytes(), candidates):
        path = contents / name.rsplit("/", 1)[1]
        check_png(path.read_bytes(), dimensions, name)
        entries.append((path, name))
    return entries


def runtime_files(root=ROOT):
    entries = []
    for name in ASSET_DIRECTORIES:
        entries.extend(collect_files(Path(root) / "romfs" / name, name))
    names = {name for _, name in entries}
    if not all("classes/" + name in names for name in CORE_CLASSES):
        raise PackError("runtime assets are missing core Java classes")
    if not all(name in names for name in FONTS):
        raise PackError("runtime assets are missing bitmap fonts")
    if not all(name in names for name in UI_FONTS):
        raise PackError("runtime assets are missing original UI TrueType fonts")
    if not all(name in names for name in SKINS):
        raise PackError("runtime assets are missing original skins")
    if not all(name in names for name in SOUNDFONTS):
        raise PackError("runtime assets are missing bundled GM SoundFont")
    for path, name in entries:
        if name.endswith(".class"):
            check_class(path.read_bytes(), name)
        if name in FONTS:
            check_font(path.read_bytes(), FONTS[name], name)
        if name.startswith("font/") and name.endswith(".ttf"):
            check_ttf(path.read_bytes(), name)
        if name.startswith("skins/"):
            check_skin(path.read_bytes(), name)
        if name.startswith("soundfont/") and name.endswith(".sf2"):
            check_sf2(path.read_bytes(), name)
    return entries


def canonicalize(source, destination):
    """ZIP_STORED avoids zlib-version variance; SDK SELF compression is retained."""
    with zipfile.ZipFile(source) as original, zipfile.ZipFile(destination, "w", compression=zipfile.ZIP_STORED) as archive:
        entries = original.infolist()
        if len({entry.filename for entry in entries}) != len(entries):
            raise PackError("VitaSDK produced duplicate ZIP entries")
        for entry in sorted(entries, key=lambda e: e.filename):
            safe_path(entry.filename)
            if entry.is_dir():
                continue  # Empty directories are not runtime assets.
            info = zipfile.ZipInfo(entry.filename, date_time=(1980, 1, 1, 0, 0, 0))
            info.create_system = 3
            info.external_attr = 0o100644 << 16
            archive.writestr(info, original.read(entry))


def package(elf, output, sdk, title_id=TITLE_ID, name=APP_NAME, version=APP_VERSION,
            icon=None, no_assets=False):
    elf, output, sdk = Path(elf).resolve(), Path(output).resolve(), Path(sdk).expanduser().resolve()
    validate_metadata(title_id, name, version)
    if not elf.is_file():
        raise PackError("missing ELF: " + str(elf))
    if elf == output:
        raise PackError("output must not overwrite the input ELF")
    check_elf(elf.read_bytes())
    tools = {name: tool(sdk, name) for name in PACK_TOOLS}
    adds = resource_files(icon)
    if not no_assets:
        adds.extend(runtime_files())
    for source, destination in LICENSE_FILES.items():
        path = ROOT / source
        if not path.is_file() or path.is_symlink():
            raise PackError("missing or symlinked license notice: " + str(path))
        if destination in UI_FONT_LICENSES:
            check_ui_license(path.read_bytes(), destination)
        adds.append((path, destination))
    output.parent.mkdir(parents=True, exist_ok=True)
    # Never delete an existing release or a predictable sibling *.stage tree.
    # Replacement happens only after the complete temporary VPK passes checks.
    with tempfile.TemporaryDirectory(prefix=".pijava-vpk-", dir=output.parent) as temporary:
        stage = Path(temporary)
        velf, eboot, sfo = stage / "j2mevm.velf", stage / "eboot.bin", stage / "param.sfo"
        packed, normalized = stage / "sdk.vpk", stage / "release.vpk"
        run("Converting ELF to VELF", [tools["vita-elf-create"], elf, velf])
        run("Creating compressed SELF", [tools["vita-make-fself"], "-c", velf, eboot])
        run("Creating param.sfo", [tools["vita-mksfoex"], "-s", "TITLE_ID=" + title_id,
            "-d", "ATTRIBUTE2=12", "-s", "APP_VER=" + version, name, sfo])
        arguments = [tools["vita-pack-vpk"], "-s", sfo, "-b", eboot]
        for source, destination in sorted(adds, key=lambda item: item[1]):
            if "=" in str(source):
                raise PackError("VitaSDK cannot encode '=' in source paths: " + str(source))
            arguments += ["-a", str(source) + "=" + destination]
        run("Packing VPK", arguments + [packed])
        canonicalize(packed, normalized)
        for line in verify_vpk(normalized, title_id, not no_assets):
            print(line, flush=True)
        normalized.replace(output)
    return output


def verify(vpk):
    """Compatibility entry point; production packages require all runtime assets."""
    return verify_vpk(vpk, TITLE_ID)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--elf", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--sdk", type=Path, default=os.environ.get("VITASDK"))
    parser.add_argument("--title-id", default=TITLE_ID)
    parser.add_argument("--name", default=APP_NAME)
    parser.add_argument("--version", default=APP_VERSION)
    parser.add_argument("--icon", type=Path, help="preconverted noninterlaced 128x128 indexed PNG")
    parser.add_argument("--no-assets", action="store_true", help="diagnostic executable-only VPK; not a playable release")
    args = parser.parse_args()
    try:
        if args.sdk is None:
            raise PackError("--sdk or VITASDK is required")
        output = package(args.elf, args.output, args.sdk, args.title_id, args.name, args.version, args.icon, args.no_assets)
        print("Built " + str(output), flush=True)
    except (PackError, CheckError, subprocess.CalledProcessError, zipfile.BadZipFile, OSError) as error:
        print("Vita packaging failed: " + str(error), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
