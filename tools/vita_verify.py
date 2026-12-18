#!/usr/bin/env python3
"""Bounded structural verification of PiJava VPKs (not a device boot test)."""
import argparse
import hashlib
import re
import stat
import struct
import sys
import xml.etree.ElementTree as ET
import zipfile
import zlib
from pathlib import Path

TITLE_ID = "PJAV00001"
LIVEAREA = "sce_sys/livearea/contents/"
REQUIRED = {"eboot.bin", "sce_sys/param.sfo", "sce_sys/icon0.png", LIVEAREA + "template.xml"}
CORE_CLASSES = ("java/lang/Object.class", "java/lang/String.class",
                "javax/microedition/midlet/MIDlet.class", "javax/microedition/lcdui/Canvas.class")
FONTS = {"font/cjk16.bin": 34, "font/small12.bin": 26}
# The restored host uses these original, unmodified resources. Pins make a
# renamed substitute or an apparently valid but changed asset fail loudly.
UI_FONTS = {
    "font/DejaVuSans.ttf": (759720, "abdc775b21b1bc470d50c97e790d276f2054b7504e56e5bd3e64f48d68582322"),
    "font/DroidSansFallbackFull.ttf": (4033420, "acb6440a713d880a13a21b468ba7cd43f5a2b2934972e51be791c880730777b8"),
}
SKINS = {
    "skins/controller-black.skin": (82009, "4f4ec8c3ee483f9b1d85f91bc2855c7a732d6234f63e9fd4bbe73c1ff5e054d8"),
    "skins/controller-blue.skin": (112296, "2b78e526df1445b74cbdc8e5ebc7e6ebd322c3f6808ea95bd5aa009efda7e9fb"),
    "skins/controller-ivory.skin": (86909, "7137101d9656a9ec95e962504f5d7d04e2fd8a88fdabcb3ba174f95579869f20"),
    "skins/phone-black.skin": (75647, "f91a9e7af74ad232f7137e63dca1ceb3f547cbfbfec938846cd2ace221891613"),
    "skins/phone-blue.skin": (121985, "3f655a57b449e2fe41f266c05c204092ba8c046ca10b0d1c5a7df9a01bca708c"),
    "skins/phone-ivory.skin": (86165, "ef8c2eb0ab248d30a49801d17f9b2df8c57a971344fd7056a4be9e910c563487"),
}
SOUNDFONTS = {
    "soundfont/gm.sf2": (5969788, "c5378b62028c920cb11e4803327983fee2f2cdff5dc89c708e39da417e51c854"),
}
UI_FONT_LICENSES = {
    "licenses/UI-fonts.txt": None,  # Project-authored provenance; bounded UTF-8.
    "licenses/DejaVu-copyright.txt": "63d3ba759d12804c5b31a9d5940d855c1820d1f5999e6b0872eb1c7ff045fbc9",
    "licenses/Droid-copyright.txt": "f44dda1cd553ac22e7020b016dcce8a521b56de0995dc63c9eff746d9121f64f",
    "licenses/Apache-2.0.txt": "cfc7749b96f63bd31c3c42b5c471bf756814053e847c10f3eb003417bc523d30",
}
SFO_STRING = 0x0204
SFO_INTEGER = 0x0404
MAX_ENTRY = 128 * 1024 * 1024
MAX_TOTAL = 256 * 1024 * 1024


class CheckError(Exception):
    pass


def check(condition, message):
    if not condition:
        raise CheckError(message)


def span(data, offset, length, label):
    check(0 <= offset <= len(data) and 0 <= length <= len(data) - offset,
          label + " is truncated or out of bounds")
    return data[offset:offset + length]


def inflate(data, expected, label, padding=False):
    try:
        decoder = zlib.decompressobj()
        raw = decoder.decompress(data, expected + 1)
        check(len(raw) == expected and decoder.eof and not decoder.unconsumed_tail,
              label + " has invalid decompressed size")
        check(not decoder.unused_data or (padding and len(decoder.unused_data) <= 3
                                         and not any(decoder.unused_data)),
              label + " has trailing compressed data")
        return raw
    except zlib.error as error:
        raise CheckError(label + " has invalid zlib data") from error


def parse_sfo(data):
    span(data, 0, 20, "param.sfo header")
    magic, version, key_start, data_start, count = struct.unpack_from("<5I", data)
    check(magic == 0x46535000, "param.sfo has no PSF magic")
    check(version == 0x0101, "unexpected param.sfo version")
    check(0 < count <= 4096, "invalid param.sfo entry count")
    check(20 + count * 16 <= key_start < data_start <= len(data), "invalid param.sfo tables")
    check(data_start % 4 == 0, "unaligned param.sfo data table")
    fields, ranges = {}, []
    for index in range(count):
        key_offset, fmt, length, capacity, data_offset = struct.unpack_from("<HHIII", data, 20 + index * 16)
        start = key_start + key_offset
        check(key_start <= start < data_start, "param.sfo key offset is out of bounds")
        end = data.find(b"\0", start, data_start)
        check(end > start, "param.sfo key is empty or unterminated")
        try:
            key = data[start:end].decode("ascii")
        except UnicodeDecodeError as error:
            raise CheckError("param.sfo key is not ASCII") from error
        check(re.fullmatch(r"[A-Z0-9_]+", key) is not None, "invalid param.sfo key")
        check(key not in fields, "duplicate param.sfo key: " + key)
        check(0 < length <= capacity and data_offset % 4 == 0, "invalid param.sfo length/alignment: " + key)
        start = data_start + data_offset
        raw = span(data, start, capacity, "param.sfo value " + key)[:length]
        check(all(start + capacity <= lo or start >= hi for lo, hi in ranges),
              "overlapping param.sfo values")
        ranges.append((start, start + capacity))
        if fmt == SFO_STRING:
            check(raw[-1:] == b"\0" and b"\0" not in raw[:-1], "unterminated/embedded-NUL SFO string: " + key)
            try:
                fields[key] = raw[:-1].decode("utf-8")
            except UnicodeDecodeError as error:
                raise CheckError("invalid UTF-8 SFO string: " + key) from error
        else:
            check(fmt == SFO_INTEGER and length == capacity == 4, "unsupported SFO format/size: " + key)
            fields[key] = int.from_bytes(raw, "little")
    return fields


def validate_metadata(title_id, name, version):
    check(isinstance(title_id, str) and re.fullmatch(r"[A-Z]{4}[0-9]{5}", title_id) is not None,
          "title id must match four uppercase letters and five digits")
    check(isinstance(name, str) and bool(name.strip()) and "\0" not in name
          and len(name.encode("utf-8")) <= 127, "title must contain 1..127 UTF-8 bytes")
    check(isinstance(version, str) and re.fullmatch(r"[0-9]{2}\.[0-9]{2}", version) is not None,
          "APP_VER must be NN.NN")


def check_elf(data, label="ELF", self_header=False):
    span(data, 0, 52, label + " header")
    check(data[:7] == b"\x7fELF\x01\x01\x01", label + " is not a 32-bit little-endian ELF")
    typ, machine, version = struct.unpack_from("<HHI", data, 16)
    check(machine == 40 and version == 1, label + " is not ARM ELF version 1")
    check(typ in ((0xFE00, 0xFE04) if self_header else (2, 3, 0xFE00, 0xFE04)),
          label + " has an unsupported ELF type")
    phoff = struct.unpack_from("<I", data, 28)[0]
    ehsize, phentsize, phnum = struct.unpack_from("<HHH", data, 40)
    check(ehsize == 52 and phentsize == 32 and 0 < phnum <= 128,
          label + " has invalid ELF/program header sizes")
    if not self_header:
        check(phoff >= 52, label + " has overlapping program headers")
        span(data, phoff, phentsize * phnum, label + " program headers")
        loads = 0
        for index in range(phnum):
            ptype, offset, _, _, filesz, memsz, _, _ = struct.unpack_from("<8I", data, phoff + index * 32)
            span(data, offset, filesz, label + " segment")
            if ptype == 1:
                loads += 1
                check(filesz <= memsz, label + " load segment exceeds memory size")
        check(loads > 0, label + " has no loadable segments")
        shoff = struct.unpack_from("<I", data, 32)[0]
        shentsize, shnum, shstr = struct.unpack_from("<HHH", data, 46)
        if shnum:
            check(shoff >= 52 and shentsize == 40 and shstr < shnum, label + " has invalid section headers")
            span(data, shoff, shnum * shentsize, label + " section headers")
            for index in range(shnum):
                kind, offset, size = (struct.unpack_from("<I", data, shoff + index * 40 + p)[0] for p in (4, 16, 20))
                if kind != 8:  # SHT_NOBITS has no file-backed bytes.
                    span(data, offset, size, label + " section")
    return phnum


def check_self(data):
    span(data, 0, 0x80, "SELF header")
    magic, version, sdk_type, header_type, metadata = struct.unpack_from("<IIHHI", data)
    check(magic == 0x454353 and version == 3 and header_type == 1, "eboot.bin is not a version-3 SELF")
    check(sdk_type == 0xC0, "eboot.bin is not a Vita homebrew SELF")
    header_len, elf_size, self_size = struct.unpack_from("<QQQ", data, 0x10)
    check(0x80 <= metadata < header_len <= len(data) and self_size == len(data), "invalid SELF sizes")
    check(52 <= elf_size <= MAX_ENTRY, "invalid SELF ELF size")
    appinfo, elf, phdr, shdr, sections, sceversion, control, control_size = struct.unpack_from("<8Q", data, 0x38)
    for offset, size, label in ((appinfo, 32, "appinfo"), (elf, 52, "ELF"),
                                (sceversion, 16, "version"), (control, control_size, "control info")):
        check(0x80 <= offset and size > 0 and offset + size <= header_len, "invalid SELF " + label + " offset")
    check(struct.unpack_from("<I", data, appinfo + 12)[0] == 8, "SELF must be an application")
    phnum = check_elf(span(data, elf, 52, "SELF ELF"), "SELF ELF", self_header=True)
    check(phdr >= elf + 52 and phdr + phnum * 32 <= header_len, "invalid SELF program header table")
    check(sections >= phdr + phnum * 32 and sections + phnum * 32 <= header_len,
          "invalid SELF segment table")
    intervals, loads = [], 0
    for i in range(phnum):
        ptype, poffset, _, _, filesz, memsz, _, _ = struct.unpack_from("<8I", data, phdr + i * 32)
        check(filesz <= MAX_ENTRY and poffset + filesz <= elf_size, "SELF ELF segment is out of bounds")
        if ptype == 1:
            loads += 1
            check(filesz <= memsz, "SELF load segment exceeds memory size")
        offset, length, compression, encryption = struct.unpack_from("<4Q", data, sections + i * 32)
        check(compression in (1, 2) and encryption == 2, "unsupported SELF compression/encryption")
        check(offset >= header_len and offset + length <= len(data), "SELF segment is out of bounds")
        check(all(offset + length <= lo or offset >= hi for lo, hi in intervals), "overlapping SELF segments")
        intervals.append((offset, offset + length))
        payload = data[offset:offset + length]
        if compression == 2:
            inflate(payload, filesz, "SELF segment", padding=True)
        else:
            check(filesz <= length <= filesz + 3 and not any(payload[filesz:]), "invalid SELF segment size/padding")
    check(loads > 0, "SELF has no loadable segments")


def check_png(data, dimensions, label):
    check(data[:8] == b"\x89PNG\r\n\x1a\n", label + " is not a PNG")
    at, chunks, idat, palette = 8, [], bytearray(), None
    while at < len(data):
        span(data, at, 12, label + " chunk")
        size, kind = struct.unpack_from(">I4s", data, at)
        payload = span(data, at + 8, size, label + " chunk payload")
        crc = struct.unpack(">I", span(data, at + 8 + size, 4, label + " chunk CRC"))[0]
        check(zlib.crc32(kind + payload) & 0xFFFFFFFF == crc, label + " PNG CRC failure")
        check(bool(chunks) or kind == b"IHDR", label + " must start with IHDR")
        check(not chunks or kind != b"IHDR", label + " has duplicate IHDR")
        chunks.append(kind)
        if kind == b"IHDR":
            check(size == 13, label + " has invalid IHDR")
            width, height, depth, color, comp, filt, interlace = struct.unpack(">IIBBBBB", payload)
            check((width, height) == dimensions, label + " has incorrect dimensions")
            check((depth, color, comp, filt, interlace) == (8, 3, 0, 0, 0),
                  label + " must be noninterlaced 8-bit indexed PNG")
        elif kind == b"PLTE":
            check(palette is None and not idat and 0 < size <= 768 and size % 3 == 0, label + " has invalid palette")
            palette = size // 3
        elif kind == b"IDAT":
            check(palette is not None and (not idat or chunks[-2] == b"IDAT"), label + " has invalid IDAT order")
            idat.extend(payload)
        elif kind == b"IEND":
            check(size == 0 and at + 12 == len(data), label + " has invalid IEND/trailing bytes")
        elif kind == b"tRNS":
            check(palette is not None and not idat and size <= palette, label + " has invalid transparency")
        else:
            check(kind[:1].islower(), label + " has unknown critical PNG chunk")
        at += size + 12
    check(chunks and chunks[0] == b"IHDR" and chunks[-1] == b"IEND" and bool(idat), label + " has missing PNG chunks")
    width, height = dimensions
    raw = inflate(bytes(idat), height * (width + 1), label)
    previous = bytearray(width)
    for y in range(height):
        mode = raw[y * (width + 1)]
        check(mode <= 4, label + " has invalid PNG filter")
        row = bytearray(raw[y * (width + 1) + 1:(y + 1) * (width + 1)])
        if mode:
            for x in range(width):
                a, b, c = row[x - 1] if x else 0, previous[x], previous[x - 1] if x else 0
                if mode == 4:
                    p = a + b - c
                    predictor = min(((abs(p - a), a), (abs(p - b), b), (abs(p - c), c)), key=lambda t: t[0])[1]
                else:
                    predictor = (0, a, b, (a + b) // 2)[mode]
                row[x] = (row[x] + predictor) & 255
        check(max(row) < palette, label + " has out-of-palette pixels")
        previous = row


def safe_path(name):
    check(bool(name) and not name.startswith("/") and "\\" not in name and ":" not in name
          and not any(ord(c) < 32 or ord(c) == 127 for c in name), "unsafe ZIP path: " + name)
    parts = name.rstrip("/").split("/")
    check(all(p not in ("", ".", "..") for p in parts), "unsafe ZIP path: " + name)


def check_livearea(data, names):
    check(len(data) <= 65536 and b"<!" not in data, "unsafe/oversized LiveArea XML")
    try:
        root = ET.fromstring(data)
    except ET.ParseError as error:
        raise CheckError("malformed LiveArea XML") from error
    check(root.tag == "livearea" and root.get("style") == "a1" and root.get("format-ver") == "01.00",
          "invalid LiveArea root/style/version")
    check(root.get("content-rev", "").isdigit(), "invalid LiveArea content-rev")
    images = []
    for query, dimensions in (("./livearea-background/image", (840, 500)), ("./gate/startup-image", (280, 158))):
        nodes = root.findall(query)
        check(len(nodes) == 1 and bool(nodes[0].text), "missing/duplicate LiveArea image: " + query)
        name = nodes[0].text.strip()
        safe_path(name)
        check("/" not in name and LIVEAREA + name in names, "missing or unsafe LiveArea resource: " + name)
        images.append((LIVEAREA + name, dimensions))
    return images


def check_sf2(data, name):
    """Bounded RIFF/sfbk SoundFont 2 structural & identity check."""
    check(len(data) >= 64 and data[:4] == b"RIFF" and data[8:12] == b"sfbk",
          "invalid SoundFont 2 header: " + name)
    riff_size = struct.unpack_from("<I", data, 4)[0]
    check(12 <= riff_size + 8 <= len(data) + 1, "truncated SoundFont 2 RIFF: " + name)
    if name in SOUNDFONTS:
        expected_size, expected_sha = SOUNDFONTS[name]
        check(len(data) == expected_size and hashlib.sha256(data).hexdigest() == expected_sha,
              "bundled SoundFont does not match expected identity: " + name)


def check_font(data, record_size, name):
    span(data, 0, 4, name + " font header")
    count = struct.unpack_from("<I", data)[0]
    check(0 < count <= 65536 and len(data) == 4 + count * record_size, "invalid bitmap font count/size: " + name)
    previous = -1
    for offset in range(4, len(data), record_size):
        code = struct.unpack_from("<H", data, offset)[0]
        check(code > previous, "unsorted/duplicate bitmap font codepoint: " + name)
        previous = code
    return count


def check_original(data, name, originals):
    if name in originals:
        size, digest = originals[name]
        check(len(data) == size and hashlib.sha256(data).hexdigest() == digest,
              "changed/mislabeled original resource: " + name)


def check_ui_license(data, name):
    check(0 < len(data) <= 65536, "empty/oversized UI font license: " + name)
    try:
        data.decode("utf-8")
    except UnicodeDecodeError as error:
        raise CheckError("invalid UTF-8 UI font license: " + name) from error
    digest = UI_FONT_LICENSES[name]
    check(digest is None or hashlib.sha256(data).hexdigest() == digest,
          "incomplete/changed UI font license: " + name)


def check_ttf(data, name):
    """Bounded SFNT/table/glyph-index checks, plus original-font identity.

    This is not a TrueType bytecode verifier. Required fonts are hash-pinned to
    the unmodified licensed binaries, including glyphs and hinting programs.
    """
    label = "TrueType font " + name
    check(len(data) <= 8 * 1024 * 1024, "oversized " + label)
    span(data, 0, 12, label + " header")
    version, count, search, selector, shift = struct.unpack_from(">I4H", data)
    check(version == 0x10000 and 0 < count <= 128, "invalid " + label + " header")
    power = 1 << (count.bit_length() - 1)
    check((search, selector, shift) == (16 * power, power.bit_length() - 1, 16 * (count - power)),
          "invalid " + label + " search fields")
    directory = 12 + count * 16
    span(data, 12, count * 16, label + " directory")
    tables, ranges = {}, []
    for i in range(count):
        tag, _, offset, size = struct.unpack_from(">4sIII", data, 12 + i * 16)
        check(tag not in tables and all(32 <= c <= 126 for c in tag), "duplicate/invalid " + label + " table")
        check(offset >= directory and offset % 4 == 0, "invalid " + label + " table offset")
        table = span(data, offset, size, label + " table " + repr(tag))
        check(all(offset + size <= lo or offset >= hi for lo, hi in ranges), "overlapping " + label + " tables")
        ranges.append((offset, offset + size))
        tables[tag] = table
    needed = {b"head", b"maxp", b"hhea", b"hmtx", b"cmap", b"name", b"loca", b"glyf"}
    check(needed.issubset(tables), "missing " + label + " tables")
    head, maxp, hhea = tables[b"head"], tables[b"maxp"], tables[b"hhea"]
    span(head, 0, 54, label + " head")
    span(maxp, 0, 6, label + " maxp")
    span(hhea, 0, 36, label + " hhea")
    check(struct.unpack_from(">I", head, 12)[0] == 0x5F0F3CF5, "invalid " + label + " head magic")
    check(16 <= struct.unpack_from(">H", head, 18)[0] <= 16384, "invalid " + label + " units per em")
    glyphs = struct.unpack_from(">H", maxp, 4)[0]
    metrics = struct.unpack_from(">H", hhea, 34)[0]
    check(0 < metrics <= glyphs, "invalid " + label + " glyph/metric count")
    span(tables[b"hmtx"], 0, metrics * 4 + (glyphs - metrics) * 2, label + " metrics")
    locfmt = struct.unpack_from(">h", head, 50)[0]
    check(locfmt in (0, 1), "invalid " + label + " glyph index format")
    stride = 2 if locfmt == 0 else 4
    loca = tables[b"loca"]
    check(len(loca) == (glyphs + 1) * stride, "invalid " + label + " glyph index size")
    previous = 0
    for (offset,) in struct.iter_unpack(">H" if locfmt == 0 else ">I", loca):
        offset *= 2 if locfmt == 0 else 1
        check(previous <= offset <= len(tables[b"glyf"]), "invalid " + label + " glyph bounds")
        previous = offset
    cmap = tables[b"cmap"]
    span(cmap, 0, 4, label + " cmap")
    cmap_version, encodings = struct.unpack_from(">HH", cmap)
    check(cmap_version == 0 and 0 < encodings <= 256, "invalid " + label + " cmap header")
    span(cmap, 4, encodings * 8, label + " cmap encodings")
    for i in range(encodings):
        offset = struct.unpack_from(">I", cmap, 8 + i * 8)[0]
        check(offset >= 4 + encodings * 8, "invalid " + label + " cmap offset")
        fmt = struct.unpack(">H", span(cmap, offset, 2, label + " cmap format"))[0]
        check(fmt in (0, 2, 4, 6, 8, 10, 12, 13, 14), "unsupported " + label + " cmap format")
        pos, width = (2, 4) if fmt == 14 else (4, 4) if fmt in (8, 10, 12, 13) else (2, 2)
        length = int.from_bytes(span(cmap, offset + pos, width, label + " cmap size"), "big")
        check(length >= pos + width, "invalid " + label + " cmap size")
        span(cmap, offset, length, label + " cmap subtable")
    check_original(data, name, UI_FONTS)
    return glyphs


def check_skin(data, name):
    """Validate the bounded original J2SJ container and baseline JPEG framing.

    JPEG entropy is not decoded here; original resources are also hash-pinned.
    No Pillow/native image library is needed by packaging or verification.
    """
    label = "skin " + name
    span(data, 0, 20, label + " header")
    magic, width, height, left, right, reserved = struct.unpack_from("<4sHHIII", data)
    check((magic, width, height, reserved) == (b"J2SJ", 1280, 720, 0), "invalid " + label + " header")
    check(0 < left <= 512 * 1024 and 0 < right <= 512 * 1024 and len(data) == 20 + left + right,
          "invalid " + label + " payload sizes")
    for jpeg in (data[20:20 + left], data[20 + left:]):
        check(jpeg[:2] == b"\xff\xd8" and jpeg[-2:] == b"\xff\xd9", "invalid " + label + " JPEG endpoints")
        at, frame, scan, ended = 2, False, False, False
        while at < len(jpeg):
            if scan:
                at = jpeg.find(b"\xff", at)
                check(at >= 0, "unterminated " + label + " JPEG scan")
            check(jpeg[at] == 255, "invalid " + label + " JPEG marker")
            while at < len(jpeg) and jpeg[at] == 255:
                at += 1
            marker = span(jpeg, at, 1, label + " JPEG marker")[0]
            at += 1
            if scan and (marker == 0 or 0xD0 <= marker <= 0xD7):
                continue  # Stuffed entropy byte or restart marker.
            if marker == 0xD9:
                check(scan and at == len(jpeg), "invalid " + label + " JPEG EOI")
                ended = True
                break
            check(not scan and marker not in (0, 0xD8) and not 0xD0 <= marker <= 0xD7,
                  "invalid " + label + " JPEG scan/marker")
            length = int.from_bytes(span(jpeg, at, 2, label + " JPEG segment size"), "big")
            check(length >= 2, "invalid " + label + " JPEG segment size")
            payload = span(jpeg, at + 2, length - 2, label + " JPEG segment")
            at += length
            if marker == 0xC0:
                check(not frame and len(payload) >= 6, "duplicate/short " + label + " JPEG frame")
                precision, h, w, components = struct.unpack_from(">BHHB", payload)
                check((precision, w, h, components) == (8, 640, 720, 3) and len(payload) == 6 + 3 * components,
                      "invalid " + label + " JPEG dimensions/components")
                frame = True
            elif 0xC0 <= marker <= 0xCF and marker not in (0xC4, 0xC8, 0xCC):
                raise CheckError("non-baseline " + label + " JPEG")
            elif marker == 0xDA:
                check(frame and len(payload) == 10 and payload[0] == 3 and payload[-3:] == b"\x00\x3f\x00",
                      "invalid " + label + " JPEG scan header")
                scan = True
        check(ended, "missing " + label + " JPEG EOI")
    check_original(data, name, SKINS)


def check_class(data, name):
    """Validate all constant-pool/member/attribute bounds; not bytecode semantics."""
    at = 0

    def take(size):
        nonlocal at
        raw = span(data, at, size, "class " + name)
        at += size
        return raw

    def u2():
        return int.from_bytes(take(2), "big")

    check(take(4) == b"\xca\xfe\xba\xbe", "bad class magic: " + name)
    minor, major, count = u2(), u2(), u2()
    check(45 <= major <= 52 and count > 0, "unsupported class version/constant pool: " + name)
    tags, values, i = [0] * count, {}, 1
    sizes = {3: 4, 4: 4, 5: 8, 6: 8, 7: 2, 8: 2, 9: 4, 10: 4, 11: 4, 12: 4, 15: 3, 16: 2, 18: 4}
    while i < count:
        tag = take(1)[0]
        tags[i] = tag
        if tag == 1:
            values[i] = take(u2())
        else:
            check(tag in sizes, "unknown class constant-pool tag: " + name)
            value = take(sizes[tag])
            if tag == 7:
                values[i] = int.from_bytes(value, "big")
        if tag in (5, 6):
            check(i + 1 < count, "truncated wide class constant: " + name)
            i += 1
        i += 1
    u2()  # access flags
    this, super_class = u2(), u2()
    check(0 < this < count and tags[this] == 7, "invalid this_class: " + name)
    check(super_class == 0 or (super_class < count and tags[super_class] == 7), "invalid super_class: " + name)
    class_name = values.get(values[this])
    check(class_name == name.removeprefix("classes/").removesuffix(".class").encode("utf-8"),
          "class name does not match package path: " + name)
    for _ in range(u2()):
        index = u2()
        check(0 < index < count and tags[index] == 7, "invalid class interface: " + name)

    def attributes():
        for _ in range(u2()):
            index = u2()
            check(0 < index < count and tags[index] == 1, "invalid class attribute name: " + name)
            take(int.from_bytes(take(4), "big"))

    for _ in range(2):  # fields, methods
        for _ in range(u2()):
            u2()
            for _ in range(2):
                index = u2()
                check(0 < index < count and tags[index] == 1, "invalid class member name/descriptor: " + name)
            attributes()
    attributes()
    check(at == len(data), "trailing class data: " + name)


def verify(path, expect_title_id=TITLE_ID, require_assets=True):
    path = Path(path)
    check(path.is_file(), "missing VPK: " + str(path))
    note = []
    try:
        with zipfile.ZipFile(path) as archive:
            entries = archive.infolist()
            names = [entry.filename for entry in entries]
            check(len(names) == len(set(names)), "duplicate ZIP entries")
            check(len(names) == len({n.casefold().rstrip('/') for n in names}), "case-colliding ZIP entries")
            check(len(names) <= 10000 and sum(e.file_size for e in entries) <= MAX_TOTAL, "VPK exceeds size/entry limits")
            files = {e.filename.casefold() for e in entries if not e.is_dir()}
            for entry in entries:
                check(entry.orig_filename == entry.filename, "NUL in ZIP path")
                safe_path(entry.filename)
                parts = entry.filename.casefold().rstrip('/').split('/')
                check(all('/'.join(parts[:i]) not in files for i in range(1, len(parts))),
                      "file/directory ZIP path conflict: " + entry.filename)
                mode = entry.external_attr >> 16
                check(stat.S_IFMT(mode) in (0, stat.S_IFREG, stat.S_IFDIR), "special/symlink ZIP entry: " + entry.filename)
                check(not entry.flag_bits & 1 and entry.compress_type in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED),
                      "encrypted/unsupported ZIP entry")
                check(entry.file_size <= MAX_ENTRY, "oversized ZIP entry: " + entry.filename)
            check(REQUIRED.issubset(names), "missing entries: " + str(REQUIRED - set(names)))
            check(archive.testzip() is None, "ZIP CRC failure")
            check_self(archive.read("eboot.bin"))
            fields = parse_sfo(archive.read("sce_sys/param.sfo"))
            validate_metadata(fields.get("TITLE_ID"), fields.get("TITLE"), fields.get("APP_VER"))
            check(fields.get("TITLE_ID") == expect_title_id, "unexpected TITLE_ID: " + str(fields.get("TITLE_ID")))
            check(fields.get("CATEGORY") == "gd", "CATEGORY must be gd")
            # ATTRIBUTE2=12 is the SDK's default decimal value, NOT bit 12.
            check(isinstance(fields.get("ATTRIBUTE2"), int), "ATTRIBUTE2 must be an integer")
            note.append("SFO TITLE_ID=%s APP_VER=%s CATEGORY=gd" % (fields["TITLE_ID"], fields["APP_VER"]))
            check_png(archive.read("sce_sys/icon0.png"), (128, 128), "icon0.png")
            for name, dimensions in check_livearea(archive.read(LIVEAREA + "template.xml"), names):
                check_png(archive.read(name), dimensions, name)
            classes = [n for n in names if n.startswith("classes/") and n.endswith(".class")]
            if require_assets:
                check(all("classes/" + n in names for n in CORE_CLASSES), "missing core Java classes")
                check(all(n in names for n in FONTS), "missing bitmap fonts")
                check(all(n in names for n in UI_FONTS), "missing original UI TrueType fonts")
                check(all(n in names for n in SKINS), "missing original skins")
                check(all(n in names for n in UI_FONT_LICENSES), "missing UI font license notices")
            for name in classes:
                check_class(archive.read(name), name)
            font_count = 0
            for name, record_size in FONTS.items():
                if name in names:
                    check_font(archive.read(name), record_size, name)
                    font_count += 1
            ui_fonts = [n for n in names if n.startswith("font/") and n.endswith(".ttf")]
            skins = [n for n in names if n.startswith("skins/") and not n.endswith("/")]
            soundfonts = [n for n in names if n.startswith("soundfont/") and n.endswith(".sf2")]
            for name in ui_fonts:
                check_ttf(archive.read(name), name)
            for name in skins:
                check_skin(archive.read(name), name)
            for name in soundfonts:
                check_sf2(archive.read(name), name)
            for name in UI_FONT_LICENSES:
                if name in names:
                    check_ui_license(archive.read(name), name)
            note.append("classes=%d fonts=%d ui_fonts=%d skins=%d soundfonts=%d entries=%d" %
                        (len(classes), font_count, len(ui_fonts), len(skins), len(soundfonts), len(names)))
            if not require_assets:
                note.append("Runtime assets are optional for this explicit executable-only check")
    except (zipfile.BadZipFile, RuntimeError, NotImplementedError, EOFError, struct.error) as error:
        raise CheckError("invalid VPK structure: " + str(error)) from error
    return note


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("vpk", type=Path)
    parser.add_argument("--title-id", default=TITLE_ID)
    parser.add_argument("--no-assets", action="store_true", help="explicitly allow an executable-only diagnostic VPK")
    args = parser.parse_args()
    try:
        for line in verify(args.vpk, args.title_id, not args.no_assets):
            print(line)
    except (CheckError, OSError) as error:
        print("VPK verification failed: " + str(error), file=sys.stderr)
        return 1
    print("VPK structure OK (not a device boot test): " + str(args.vpk))
    return 0


if __name__ == "__main__":
    sys.exit(main())
