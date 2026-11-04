#!/usr/bin/env python3
"""Package a built PiJava Vita ELF into an installable VPK.

Steps are exactly the VitaSDK chain: vita-elf-create -> vita-make-fself ->
vita-mksfoex -> vita-pack-vpk. The runtime assets are the same class library and
bitmap fonts the desktop and Switch builds use; nothing host-specific is bundled.
"""
import argparse
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TITLE_ID = "PJAV00001"      # 9 characters, required by the Vita SFO
APP_NAME = "Pi Java Vita"
APP_VERSION = "00.01"

# Directories copied from romfs/ into the VPK root. shaders/ and skins/ are
# Switch presentation assets and are deliberately not packaged for the Vita.
ASSET_DIRECTORIES = ("classes", "font")


class PackError(Exception):
    pass


def run(label, arguments):
    print(label, flush=True)
    print("COMMAND " + " ".join(str(a) for a in arguments), flush=True)
    subprocess.run([str(a) for a in arguments], check=True)


def tool(sdk, name):
    path = sdk / "bin" / name
    if not path.is_file() or not os.access(path, os.X_OK):
        raise PackError("missing VitaSDK tool: " + str(path))
    return path


def make_icon(sdk, source, destination):
    """icon0.png must be 128x128. Without Pillow keep the source as-is and warn."""
    if not source.is_file():
        raise PackError("missing icon source: " + str(source))
    try:
        from PIL import Image
    except ImportError:
        print("WARNING: Pillow is unavailable; icon0.png is packaged unscaled", file=sys.stderr)
        shutil.copyfile(source, destination)
        return
    with Image.open(source) as image:
        image.convert("RGBA").resize((128, 128), Image.LANCZOS).save(destination, "PNG")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--elf", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--sdk", type=Path, default=os.environ.get("VITASDK"))
    parser.add_argument("--title-id", default=TITLE_ID)
    parser.add_argument("--name", default=APP_NAME)
    parser.add_argument("--version", default=APP_VERSION)
    parser.add_argument("--icon", type=Path, default=ROOT / "assets" / "icon.png")
    parser.add_argument("--no-assets", action="store_true", help="package the executable only")
    args = parser.parse_args()

    try:
        if args.sdk is None:
            raise PackError("--sdk or VITASDK is required")
        sdk = args.sdk.expanduser().resolve()
        if not args.elf.is_file():
            raise PackError("missing ELF: " + str(args.elf))
        if len(args.title_id) != 9:
            raise PackError("title id must be exactly 9 characters: " + args.title_id)

        elf_create = tool(sdk, "vita-elf-create")
        make_fself = tool(sdk, "vita-make-fself")
        mksfoex = tool(sdk, "vita-mksfoex")
        pack_vpk = tool(sdk, "vita-pack-vpk")

        stage = args.output.parent / (args.output.stem + ".stage")
        if stage.exists():
            shutil.rmtree(stage)
        stage.mkdir(parents=True)

        velf = stage / "j2mevm.velf"
        eboot = stage / "eboot.bin"
        sfo = stage / "param.sfo"
        icon = stage / "icon0.png"

        run("Converting ELF to VELF", [elf_create, args.elf, velf])
        run("Creating compressed SELF", [make_fself, "-c", velf, eboot])
        sfo_args = ["-s", "TITLE_ID=" + args.title_id, "-d", "ATTRIBUTE2=12",
                    "-s", "APP_VER=" + args.version, args.name, sfo]
        run("Creating param.sfo", [mksfoex] + sfo_args)
        make_icon(sdk, args.icon, icon)

        args.output.unlink(missing_ok=True)
        adds = [icon, "sce_sys/icon0.png"]
        if not args.no_assets:
            for name in ASSET_DIRECTORIES:
                source = ROOT / "romfs" / name
                if not source.is_dir():
                    raise PackError("missing runtime assets: " + str(source))
                adds += [source, name]
        run("Packing VPK", [pack_vpk, "-s", sfo, "-b", eboot,
                            "-a", adds[0].as_posix() + "=" + adds[1]] +
            sum((["-a", adds[i].as_posix() + "=" + adds[i + 1]]
                 for i in range(2, len(adds), 2)), []) + [args.output])
        verify(args.output)
        print("Built " + str(args.output), flush=True)
    except (PackError, subprocess.CalledProcessError, OSError) as error:
        print("Vita packaging failed: " + str(error), file=sys.stderr)
        return 1
    return 0


def verify(vpk):
    """Minimum integrity check: a ZIP archive with the three mandatory entries."""
    import zipfile
    if not vpk.is_file() or vpk.stat().st_size == 0:
        raise PackError("VPK was not created: " + str(vpk))
    with zipfile.ZipFile(vpk) as archive:
        names = set(archive.namelist())
        for required in ("eboot.bin", "sce_sys/param.sfo", "sce_sys/icon0.png"):
            if required not in names:
                raise PackError("VPK is missing " + required)
        if archive.testzip() is not None:
            raise PackError("VPK contains a corrupt entry")
        print("VPK entries: " + str(len(names)), flush=True)


if __name__ == "__main__":
    sys.exit(main())
