#!/usr/bin/env python3
"""Structural verification of a PiJava Vita VPK.

This proves packaging integrity only. It does not and cannot claim that the
application starts on a device: no SELF is executed here.
"""
import argparse
import struct
import sys
import zipfile
from pathlib import Path

REQUIRED = {"eboot.bin", "sce_sys/param.sfo", "sce_sys/icon0.png"}
SFO_STRING = 0x0204
SFO_INTEGER = 0x0404


class CheckError(Exception):
    pass


def check(condition, message):
    if not condition:
        raise CheckError(message)


def parse_sfo(data):
    check(len(data) >= 20, "param.sfo is truncated")
    magic, version, key_start, data_start, count = struct.unpack_from("<5I", data, 0)
    check(magic == 0x46535000, "param.sfo has no PSF magic")
    check(version == 0x0101, "unexpected param.sfo version")
    fields = {}
    for index in range(count):
        key_offset, fmt, length, capacity, data_offset = struct.unpack_from("<HHIII", data, 20 + index * 16)
        key_end = data.index(b"\0", key_start + key_offset)
        key = data[key_start + key_offset:key_end].decode("ascii")
        raw = data[data_start + data_offset:data_start + data_offset + length]
        fields[key] = raw.rstrip(b"\0").decode("utf-8") if fmt == SFO_STRING else int.from_bytes(raw, "little")
    return fields


def verify(path, expect_title_id):
    note = []
    check(path.is_file(), "missing VPK: " + str(path))
    with zipfile.ZipFile(path) as archive:
        names = archive.namelist()
        check(len(names) == len(set(names)), "duplicate ZIP entries")
        for name in names:
            parts = Path(name).parts
            check(not name.startswith("/") and ".." not in parts, "unsafe ZIP path: " + name)
        check(archive.testzip() is None, "ZIP CRC failure")
        check(REQUIRED.issubset(names), "missing entries: " + str(REQUIRED - set(names)))

        self_bytes = archive.read("eboot.bin")
        check(self_bytes[:4] == b"SCE\0", "eboot.bin is not a SELF")
        check(len(self_bytes) > 0x1000, "eboot.bin is implausibly small")

        fields = parse_sfo(archive.read("sce_sys/param.sfo"))
        check(fields.get("TITLE_ID") == expect_title_id,
              "TITLE_ID is %r, expected %r" % (fields.get("TITLE_ID"), expect_title_id))
        check(len(fields.get("TITLE_ID", "")) == 9, "TITLE_ID must be 9 characters")
        check(bool(fields.get("TITLE")), "TITLE is empty")
        check(bool(fields.get("APP_VER")), "APP_VER is empty")
        check(fields.get("CATEGORY") == "gd", "CATEGORY must be gd, got %r" % fields.get("CATEGORY"))
        # ATTRIBUTE2 bit 12 marks a Vita application that supports the LiveArea.
        check(isinstance(fields.get("ATTRIBUTE2"), int), "ATTRIBUTE2 must be an integer")
        note.append("SFO TITLE_ID=%s APP_VER=%s CATEGORY=%s" %
                    (fields["TITLE_ID"], fields["APP_VER"], fields["CATEGORY"]))

        icon = archive.read("sce_sys/icon0.png")
        check(icon[:8] == b"\x89PNG\r\n\x1a\n", "icon0.png is not a PNG")
        width, height = struct.unpack_from(">II", icon, 16)
        check((width, height) == (128, 128), "icon0.png is %dx%d, the Vita expects 128x128" % (width, height))

        classes = [n for n in names if n.startswith("classes/") and n.endswith(".class")]
        check(len(classes) > 0, "no Java classes packaged")
        for name in classes[:64]:
            check(archive.read(name)[:4] == b"\xca\xfe\xba\xbe", "bad class magic: " + name)
        fonts = [n for n in names if n.startswith("font/")]
        check(len(fonts) >= 1, "no bitmap fonts packaged")
        note.append("classes=%d fonts=%d entries=%d" % (len(classes), len(fonts), len(names)))
    return note


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("vpk", type=Path)
    parser.add_argument("--title-id", default="PJAV00001")
    args = parser.parse_args()
    try:
        for line in verify(args.vpk, args.title_id):
            print(line)
    except (CheckError, zipfile.BadZipFile, OSError, struct.error) as error:
        print("VPK verification failed: " + str(error), file=sys.stderr)
        return 1
    print("VPK structure OK: " + str(args.vpk))
    return 0


if __name__ == "__main__":
    sys.exit(main())
