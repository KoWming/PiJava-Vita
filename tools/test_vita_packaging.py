#!/usr/bin/env python3
"""Packaging regression tests; stdlib only, no full VM compilation.

python3 -B -m unittest discover -s tools -p 'test_vita_packaging.py' -v
Set VITASDK to additionally compile a tiny C entry point and exercise the real
SDK conversion/SFO/VPK chain twice. This is NOT a hardware/device boot test.
"""
import contextlib
import hashlib
import importlib.util
import io
import os
from pathlib import Path
import stat
import struct
import subprocess
import tempfile
import unittest
from unittest import mock
import warnings
import zipfile
import zlib

import build
import vita_pack as pack
import vita_verify as verify

ROOT = Path(__file__).resolve().parent.parent


def sfo(fields=None):
    fields = fields or {"TITLE_ID": pack.TITLE_ID, "TITLE": pack.APP_NAME,
                        "APP_VER": pack.APP_VERSION, "CATEGORY": "gd", "ATTRIBUTE2": 12}
    keys, values, records = bytearray(), bytearray(), bytearray()
    for key, value in sorted(fields.items()):
        raw = value.encode("utf-8") + b"\0" if isinstance(value, str) else struct.pack("<I", value)
        capacity = (len(raw) + 3) & ~3
        records += struct.pack("<HHIII", len(keys), verify.SFO_STRING if isinstance(value, str) else verify.SFO_INTEGER,
                               len(raw), capacity, len(values))
        keys += key.encode("ascii") + b"\0"
        values += raw + b"\0" * (capacity - len(raw))
    key_start = 20 + len(records)
    data_start = (key_start + len(keys) + 3) & ~3
    return (struct.pack("<5I", 0x46535000, 0x0101, key_start, data_start, len(fields)) + records + keys
            + b"\0" * (data_start - key_start - len(keys)) + values)


def elf_header(typ=0xFE04, phoff=52, phnum=1):
    data = bytearray(52)
    data[:7] = b"\x7fELF\x01\x01\x01"
    struct.pack_into("<HHI", data, 16, typ, 40, 1)
    struct.pack_into("<I", data, 28, phoff)
    struct.pack_into("<HHH", data, 40, 52, 32, phnum)
    return data


def self_file(compressed=True):
    payload = b"PiJava test segment" * 4
    stored = zlib.compress(payload, 9) if compressed else payload
    stored += b"\0" * (-len(stored) % 4)
    data = bytearray(4096) + stored
    struct.pack_into("<IIHHI", data, 0, 0x454353, 3, 0xC0, 1, 0x600)
    struct.pack_into("<3Q", data, 0x10, 4096, 512, len(data))
    struct.pack_into("<Q", data, 0x30, 4)
    struct.pack_into("<8Q", data, 0x38, 0x80, 0xA0, 0xE0, 0, 0x100, 0x120, 0x130, 16)
    struct.pack_into("<QIIQQ", data, 0x80, 0x2F00000000000001, 0, 8, 0x1000000000000, 0)
    data[0xA0:0xD4] = elf_header()
    struct.pack_into("<8I", data, 0xE0, 1, 256, 0, 0, len(payload), len(payload) + 4, 5, 16)
    struct.pack_into("<4Q", data, 0x100, 4096, len(stored), 2 if compressed else 1, 2)
    return bytes(data)


def java_class(name):
    name = name.encode("utf-8")
    base = b"java/lang/Object"
    cp = b"\x01" + struct.pack(">H", len(name)) + name + b"\x07\x00\x01"
    cp += b"\x01" + struct.pack(">H", len(base)) + base + b"\x07\x00\x03"
    return b"\xca\xfe\xba\xbe" + struct.pack(">HHH", 0, 52, 5) + cp + struct.pack(">7H", 0x21, 2, 0 if name == base else 4, 0, 0, 0, 0)


def bitmap_font(record=34, codes=(32, 65)):
    return struct.pack("<I", len(codes)) + b"".join(struct.pack("<H", cp) + b"\0" * (record - 2) for cp in codes)


def fixture_entries():
    entries = {"eboot.bin": self_file(), "sce_sys/param.sfo": sfo()}
    for source, destination in pack.resource_files():
        entries[destination] = source.read_bytes()
    for name in verify.CORE_CLASSES:
        entries["classes/" + name] = java_class(name[:-6])
    for name, record in verify.FONTS.items():
        entries[name] = bitmap_font(record)
    for name in (*verify.UI_FONTS, *verify.SKINS, *verify.SOUNDFONTS):
        entries[name] = (ROOT / "romfs" / name).read_bytes()
    for source, destination in pack.LICENSE_FILES.items():
        entries[destination] = (ROOT / source).read_bytes()
    return entries


def altered(data, offset, fmt, value):
    copy = bytearray(data)
    struct.pack_into(fmt, copy, offset, value)
    return bytes(copy)


class PackagingTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.base = fixture_entries()

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="pijava-vpk-tests-")
        self.addCleanup(self.tmp.cleanup)
        self.path = Path(self.tmp.name) / "test.vpk"

    def archive(self, entries=None, extra=None):
        with warnings.catch_warnings():
            warnings.simplefilter("ignore", UserWarning)
            with zipfile.ZipFile(self.path, "w") as archive:
                for name, data in (entries if entries is not None else self.base).items():
                    archive.writestr(name, data)
                if extra:
                    for name, data in extra:
                        archive.writestr(name, data)
        return self.path

    def reject(self, changes=None, remove=(), message=None):
        entries = {**self.base, **(changes or {})}
        for name in remove:
            entries.pop(name)
        with self.assertRaises(verify.CheckError) as error:
            verify.verify(self.archive(entries))
        if message:
            self.assertIn(message, str(error.exception))

    def test_valid_complete_vpk(self):
        notes = verify.verify(self.archive())
        self.assertIn("APP_VER=" + pack.APP_VERSION, notes[0])
        self.assertIn("classes=4 fonts=2", notes[1])

    def test_valid_uncompressed_self(self):
        verify.check_self(self_file(False))

    def test_invalid_zip(self):
        self.path.write_bytes(b"not a zip")
        with self.assertRaisesRegex(verify.CheckError, "invalid VPK"):
            verify.verify(self.path)

    def test_missing_required_entries(self):
        for name in verify.REQUIRED:
            with self.subTest(name=name):
                self.reject(remove=(name,), message="missing entries")

    def test_duplicate_zip_entry(self):
        with self.assertRaisesRegex(verify.CheckError, "duplicate"):
            verify.verify(self.archive(extra=[("eboot.bin", self.base["eboot.bin"])]))

    def test_case_collision(self):
        self.reject({"EBOOT.BIN": b"x"}, message="case-colliding")

    def test_unsafe_zip_paths(self):
        for name in ("../outside", "/absolute", "classes/../bad", "classes\\bad", "C:/bad", "a//b", "a/./b", "a\x01b"):
            with self.subTest(name=name):
                self.reject({name: b"x"}, message="unsafe ZIP path")

    def test_zip_file_directory_conflict(self):
        self.reject({"font": b"not a directory"}, message="path conflict")
        self.reject({"font/": b"", "FONT": b"file"}, message="case-colliding")

    def test_zip_nul_filename(self):
        self.archive(extra=[("badXname", b"x")])
        data = self.path.read_bytes().replace(b"badXname", b"bad\0name")
        self.path.write_bytes(data)
        with self.assertRaisesRegex(verify.CheckError, "NUL"):
            verify.verify(self.path)

    def test_zip_encrypted_and_unsupported_compression(self):
        for encrypted in (True, False):
            with self.subTest(encrypted=encrypted):
                self.archive()
                data = bytearray(self.path.read_bytes())
                with zipfile.ZipFile(self.path) as archive:
                    central = archive.start_dir
                if encrypted:
                    struct.pack_into("<H", data, 6, 1)
                    struct.pack_into("<H", data, central + 8, 1)
                else:
                    struct.pack_into("<H", data, 8, 99)
                    struct.pack_into("<H", data, central + 10, 99)
                self.path.write_bytes(data)
                with self.assertRaisesRegex(verify.CheckError, "encrypted/unsupported"):
                    verify.verify(self.path)

    def test_zip_symlink(self):
        self.archive()
        info = zipfile.ZipInfo("symlink")
        info.create_system = 3
        info.external_attr = (stat.S_IFLNK | 0o777) << 16
        with zipfile.ZipFile(self.path, "a") as archive:
            archive.writestr(info, "eboot.bin")
        with self.assertRaisesRegex(verify.CheckError, "special/symlink"):
            verify.verify(self.path)

    def test_zip_crc_corruption(self):
        self.archive()
        data = bytearray(self.path.read_bytes())
        with zipfile.ZipFile(self.path) as archive:
            info = archive.getinfo("eboot.bin")
            offset = info.header_offset
        name_size, extra_size = struct.unpack_from("<HH", data, offset + 26)
        data[offset + 30 + name_size + extra_size + 10] ^= 1
        self.path.write_bytes(data)
        with self.assertRaisesRegex(verify.CheckError, "CRC"):
            verify.verify(self.path)

    def test_zip_size_bound(self):
        with mock.patch.object(verify, "MAX_ENTRY", 10):
            with self.assertRaisesRegex(verify.CheckError, "oversized"):
                verify.verify(self.archive())

    def test_zip_total_bound(self):
        with mock.patch.object(verify, "MAX_TOTAL", 10):
            with self.assertRaisesRegex(verify.CheckError, "size/entry"):
                verify.verify(self.archive())

    def test_sfo_header_and_tables(self):
        original = sfo()
        for data in (b"", original[:19], altered(original, 0, "<I", 0),
                     altered(original, 4, "<I", 0x100), altered(original, 16, "<I", 10000),
                     altered(original, 8, "<I", 20), altered(original, 12, "<I", 0xFFFFFFFF)):
            with self.subTest(length=len(data)):
                self.reject({"sce_sys/param.sfo": data})

    def test_sfo_bad_key_offset(self):
        self.reject({"sce_sys/param.sfo": altered(sfo(), 20, "<H", 65535)})

    def test_sfo_duplicate_keys(self):
        self.reject({"sce_sys/param.sfo": altered(sfo(), 36, "<H", 0)}, message="duplicate param.sfo")

    def test_sfo_bad_lengths(self):
        original = sfo()
        for offset, value in ((24, 0), (24, 0xFFFFFFFF), (28, 0), (32, 0xFFFFFFFC), (32, 1)):
            with self.subTest(offset=offset, value=value):
                self.reject({"sce_sys/param.sfo": altered(original, offset, "<I", value)})

    def test_sfo_overlapping_values(self):
        self.reject({"sce_sys/param.sfo": altered(sfo(), 48, "<I", 0)}, message="overlapping")

    def test_sfo_unsupported_format(self):
        self.reject({"sce_sys/param.sfo": altered(sfo(), 22, "<H", 0x0004)}, message="format")

    def test_sfo_bad_utf8(self):
        data = bytearray(sfo())
        value_start = struct.unpack_from("<I", data, 12)[0]
        data[value_start] = 255
        self.reject({"sce_sys/param.sfo": bytes(data)}, message="UTF-8")

    def test_sfo_nonterminated_string(self):
        data = bytearray(sfo())
        value_start = struct.unpack_from("<I", data, 12)[0]
        length = struct.unpack_from("<I", data, 24)[0]
        data[value_start + length - 1] = 65
        self.reject({"sce_sys/param.sfo": bytes(data)}, message="unterminated")

    def test_sfo_wrong_identity(self):
        fields = verify.parse_sfo(sfo())
        for key, value in (("TITLE_ID", "PJAV99999"), ("TITLE_ID", "bad/00001"),
                           ("TITLE", ""), ("TITLE", 12), ("APP_VER", "1.2"),
                           ("APP_VER", 2), ("CATEGORY", "ac"), ("ATTRIBUTE2", "12")):
            with self.subTest(key=key, value=value):
                self.reject({"sce_sys/param.sfo": sfo({**fields, key: value})})

    def test_metadata_arguments(self):
        for title, name, version in (("bad", "App", "00.02"), ("PJAV00001", "\0", "00.02"),
                                     ("PJAV00001", "好" * 43, "00.02"), ("PJAV00001", "App", "bad")):
            with self.subTest(title=title, name=name, version=version):
                with self.assertRaises(verify.CheckError):
                    verify.validate_metadata(title, name, version)

    def test_elf_structure(self):
        original = elf_header(2) + struct.pack("<8I", 1, 84, 0, 0, 0, 4, 5, 4)
        verify.check_elf(original)
        for data in (original[:51], original[:-1], altered(original, 5, "<B", 2),
                     altered(original, 18, "<H", 183), altered(original, 28, "<I", 0),
                     altered(original, 44, "<H", 0), altered(original, 52, "<I", 0),
                     altered(original, 56, "<I", 1000), altered(original, 68, "<I", 20),
                     altered(original, 48, "<H", 10)):
            with self.subTest(length=len(data)):
                with self.assertRaises(verify.CheckError):
                    verify.check_elf(data)

    def test_self_header_corruption(self):
        original = self_file()
        for offset, fmt, value in ((0, "<I", 0), (4, "<I", 1), (8, "<H", 0), (10, "<H", 2),
                                   (16, "<Q", 0xFFFFFFFF), (32, "<Q", len(original) + 1),
                                   (0x40, "<Q", 0xFFFFFFFF), (0x48, "<Q", 0xFFFFFFFF),
                                   (0x58, "<Q", 0xFFFFFFFF), (0x80 + 12, "<I", 7)):
            with self.subTest(offset=offset):
                self.reject({"eboot.bin": altered(original, offset, fmt, value)})

    def test_self_embedded_elf(self):
        for offset, fmt, value in ((0xA0 + 5, "<B", 2), (0xA0 + 18, "<H", 183),
                                   (0xA0 + 16, "<H", 2), (0xA0 + 44, "<H", 0)):
            with self.subTest(offset=offset):
                self.reject({"eboot.bin": altered(self_file(), offset, fmt, value)})

    def test_self_segment_bounds_and_compression(self):
        original = self_file()
        for offset, fmt, value in ((0x100, "<Q", 0), (0x108, "<Q", 0xFFFFFFFF),
                                   (0x110, "<Q", 3), (0x118, "<Q", 1), (0xE0 + 16, "<I", 0xFFFFFFFF)):
            with self.subTest(offset=offset):
                self.reject({"eboot.bin": altered(original, offset, fmt, value)})
        self.reject({"eboot.bin": original[:-1]}, message="SELF sizes")
        data = bytearray(original)
        data[4096] ^= 1
        self.reject({"eboot.bin": bytes(data)}, message="zlib")

    def test_self_wrong_inflated_size(self):
        self.reject({"eboot.bin": altered(self_file(), 0xE0 + 16, "<I", 10)}, message="decompressed size")

    def test_png_missing_truncated_and_crc(self):
        original = self.base["sce_sys/icon0.png"]
        for data in (b"", original[:25], original[:-1], original + b"junk", altered(original, 30, "<B", 7)):
            with self.subTest(length=len(data)):
                self.reject({"sce_sys/icon0.png": data})

    def test_png_dimensions_and_color(self):
        original = self.base["sce_sys/icon0.png"]
        for payload in (struct.pack(">IIBBBBB", 256, 256, 8, 3, 0, 0, 0),
                        struct.pack(">IIBBBBB", 128, 128, 8, 6, 0, 0, 0),
                        struct.pack(">IIBBBBB", 128, 128, 8, 3, 0, 0, 1)):
            with self.subTest(payload=payload):
                data = original[:8] + png_chunk(b"IHDR", payload) + original[33:]
                self.reject({"sce_sys/icon0.png": data})

    def test_png_invalid_filter_and_pixels(self):
        for filter_byte, index in ((5, 0), (0, 1)):
            with self.subTest(filter=filter_byte, index=index):
                data = (b"\x89PNG\r\n\x1a\n" + png_chunk(b"IHDR", struct.pack(">IIBBBBB", 128, 128, 8, 3, 0, 0, 0))
                        + png_chunk(b"PLTE", b"\0\0\0")
                        + png_chunk(b"IDAT", zlib.compress((bytes([filter_byte]) + bytes([index]) * 128) * 128))
                        + png_chunk(b"IEND", b""))
                self.reject({"sce_sys/icon0.png": data})

    def test_livearea_malformed_or_unsafe(self):
        original = self.base[verify.LIVEAREA + "template.xml"]
        for data in (b"<", b"<!DOCTYPE livearea><livearea/>", original.replace(b'a1', b'a2'),
                     original.replace(b'bg.png', b'../bg.png'), original.replace(b'startup.png', b'no.png')):
            with self.subTest(data=data):
                self.reject({verify.LIVEAREA + "template.xml": data})

    def test_livearea_missing_images(self):
        for name in ("bg.png", "startup.png"):
            with self.subTest(name=name):
                self.reject(remove=(verify.LIVEAREA + name,), message="LiveArea resource")

    def test_missing_core_classes(self):
        self.reject(remove=("classes/java/lang/Object.class",), message="core Java classes")

    def test_all_classes_checked_not_first_64(self):
        changes = {"classes/extra/C%d.class" % i: java_class("extra/C%d" % i) for i in range(70)}
        changes["classes/extra/C69.class"] = b"not a class"
        self.reject(changes, message="class")

    def test_truncated_class_and_bad_constant_pool(self):
        name = "classes/java/lang/Object.class"
        original = self.base[name]
        for data in (b"\xca\xfe\xba\xbe", original[:-1], original + b"x", altered(original, 10, "<B", 255),
                     altered(original, 8, ">H", 5000)):
            with self.subTest(length=len(data)):
                self.reject({name: data}, message="class")

    def test_class_path_mismatch(self):
        self.reject({"classes/java/lang/Object.class": java_class("wrong/Name")}, message="class name")

    def test_font_missing_and_malformed(self):
        for name, record in verify.FONTS.items():
            self.reject(remove=(name,), message="bitmap fonts")
            for data in (b"", struct.pack("<I", 0), struct.pack("<I", 65537), bitmap_font(record)[:-1],
                         bitmap_font(record) + b"x", bitmap_font(record, (65, 32)), bitmap_font(record, (65, 65))):
                with self.subTest(name=name, length=len(data)):
                    self.reject({name: data}, message="font")

    def test_original_ui_asset_identities(self):
        self.assertEqual(len(verify.UI_FONTS), 2)
        self.assertEqual(len(verify.SKINS), 6)
        self.assertEqual(len(verify.SOUNDFONTS), 1)
        for name, (size, digest) in {**verify.UI_FONTS, **verify.SKINS, **verify.SOUNDFONTS}.items():
            with self.subTest(name=name):
                data = (ROOT / "romfs" / name).read_bytes()
                self.assertEqual(len(data), size)
                self.assertEqual(hashlib.sha256(data).hexdigest(), digest)
        self.assertEqual(pack.ASSET_DIRECTORIES, ("classes", "font", "skins", "soundfont"))
        self.assertNotIn("ui", pack.ASSET_DIRECTORIES)
        bad_sf2 = bytearray(self.base["soundfont/gm.sf2"])
        bad_sf2[-1] ^= 1
        self.reject({"soundfont/gm.sf2": bytes(bad_sf2)}, message="SoundFont does not match")

    def test_missing_ui_true_type_fonts(self):
        for name in verify.UI_FONTS:
            with self.subTest(name=name):
                self.reject(remove=(name,), message="missing original UI TrueType fonts")

    def test_misnamed_ui_font_cannot_replace_original(self):
        name = "font/DejaVuSans.ttf"
        self.reject({"font/dejavusans.ttf": self.base[name]}, remove=(name,), message="missing original UI")

    def test_true_type_header_corruption(self):
        name = "font/DejaVuSans.ttf"
        original = self.base[name]
        cases = (b"", original[:11], original[:-1], altered(original, 0, ">I", 0x4F54544F),
                 altered(original, 4, ">H", 0), altered(original, 4, ">H", 129),
                 altered(original, 6, ">H", 0), altered(original, 8, ">H", 0),
                 altered(original, 10, ">H", 0), b"\0" * (8 * 1024 * 1024 + 1))
        for data in cases:
            with self.subTest(length=len(data)), self.assertRaises(verify.CheckError):
                verify.check_ttf(data, name)

    def test_true_type_directory_bounds_overlap_and_duplicates(self):
        name = "font/DejaVuSans.ttf"
        original = self.base[name]
        first_offset = struct.unpack_from(">I", original, 20)[0]
        first_tag = struct.unpack_from(">I", original, 12)[0]
        cases = (altered(original, 28, ">I", first_tag), altered(original, 20, ">I", 0),
                 altered(original, 20, ">I", first_offset + 1),
                 altered(original, 20, ">I", len(original) + 4),
                 altered(original, 24, ">I", 0xFFFFFFFF),
                 altered(original, 36, ">I", first_offset))
        for data in cases:
            with self.subTest(header=data[12:44]), self.assertRaises(verify.CheckError):
                verify.check_ttf(data, name)

    def test_true_type_glyph_and_cmap_bounds(self):
        name = "font/DejaVuSans.ttf"
        original = self.base[name]
        records = {original[12 + i * 16:16 + i * 16]: 12 + i * 16
                   for i in range(struct.unpack_from(">H", original, 4)[0])}
        offsets = {tag: struct.unpack_from(">I", original, record + 8)[0] for tag, record in records.items()}
        glyphs = struct.unpack_from(">H", original, offsets[b"maxp"] + 4)[0]
        glyf_size = struct.unpack_from(">I", original, records[b"glyf"] + 12)[0]
        cases = (altered(original, offsets[b"head"] + 12, ">I", 0),
                 altered(original, offsets[b"head"] + 50, ">h", 3),
                 altered(original, offsets[b"maxp"] + 4, ">H", 0),
                 altered(original, offsets[b"hhea"] + 34, ">H", 0),
                 altered(original, records[b"hmtx"] + 12, ">I", 1),
                 altered(original, offsets[b"loca"] + glyphs * 4, ">I", glyf_size + 1),
                 altered(original, offsets[b"loca"] + 4, ">I", 0xFFFFFFFF),
                 altered(original, offsets[b"cmap"] + 2, ">H", 65535),
                 altered(original, offsets[b"cmap"] + 8, ">I", 0xFFFFFFFF),
                 altered(original, records[b"head"], ">I", 0x78787878))
        for data in cases:
            with self.subTest(data_hash=hashlib.sha256(data).hexdigest()), self.assertRaises(verify.CheckError):
                verify.check_ttf(data, name)

    def test_true_type_unchanged_identity_is_enforced(self):
        name = "font/DejaVuSans.ttf"
        original = self.base[name]
        count = struct.unpack_from(">H", original, 4)[0]
        head = next(struct.unpack_from(">I", original, 20 + i * 16)[0] for i in range(count)
                    if original[12 + i * 16:16 + i * 16] == b"head")
        data = altered(original, head + 20, ">I", 1234)  # Structurally valid timestamp change.
        verify.check_ttf(data, "font/custom.ttf")
        with self.assertRaisesRegex(verify.CheckError, "changed/mislabeled"):
            verify.check_ttf(data, name)
        self.reject({name: b"not a TrueType font"}, message="font")

    def test_missing_and_incomplete_ui_font_notices(self):
        for name in verify.UI_FONT_LICENSES:
            with self.subTest(name=name):
                self.reject(remove=(name,), message="missing UI font license")
                self.reject({name: b""}, message="UI font license")
                for data in (b"\xff", b"x" * 65537):
                    with self.assertRaises(verify.CheckError):
                        verify.check_ui_license(data, name)
                if verify.UI_FONT_LICENSES[name] is not None:
                    with self.assertRaisesRegex(verify.CheckError, "incomplete/changed"):
                        verify.check_ui_license(self.base[name][:-1], name)

    def test_missing_original_skins(self):
        for name in verify.SKINS:
            with self.subTest(name=name):
                self.reject(remove=(name,), message="missing original skins")

    def test_skin_header_and_size_bounds(self):
        name = "skins/phone-blue.skin"
        original = self.base[name]
        cases = (b"", original[:19], original[:-1], original + b"x",
                 altered(original, 0, "<I", 0), altered(original, 4, "<H", 960),
                 altered(original, 6, "<H", 544), altered(original, 16, "<I", 1),
                 altered(original, 8, "<I", 0), altered(original, 12, "<I", 0),
                 altered(original, 8, "<I", 512 * 1024 + 1),
                 altered(original, 12, "<I", 512 * 1024 + 1))
        for data in cases:
            with self.subTest(length=len(data)), self.assertRaises(verify.CheckError):
                verify.check_skin(data, name)

    def test_skin_jpeg_markers_dimensions_and_terminal_eoi(self):
        name = "skins/phone-blue.skin"
        original = self.base[name]
        left = struct.unpack_from("<I", original, 8)[0]
        frame = original.index(b"\xff\xc0", 20, 20 + left)
        scan = original.index(b"\xff\xda", 20, 20 + left)
        cases = (altered(original, 20, ">H", 0), altered(original, 20 + left - 1, "B", 0),
                 altered(original, 20 + left, ">H", 0), altered(original, len(original) - 1, "B", 0),
                 altered(original, 24, ">H", 1), altered(original, 24, ">H", 65535),
                 altered(original, frame + 1, "B", 0xC2),
                 altered(original, frame + 4, "B", 12),
                 altered(original, frame + 5, ">H", 719),
                 altered(original, frame + 7, ">H", 641),
                 altered(original, scan + 2, ">H", 2))
        for data in cases:
            with self.subTest(data_hash=hashlib.sha256(data).hexdigest()), self.assertRaises(verify.CheckError):
                verify.check_skin(data, name)

    def test_original_skin_identity_is_enforced(self):
        name = "skins/phone-blue.skin"
        original = self.base[name]
        data = altered(original, 30, "B", original[30] ^ 1)  # Valid, altered JPEG metadata.
        verify.check_skin(data, "skins/custom.skin")
        with self.assertRaisesRegex(verify.CheckError, "changed/mislabeled"):
            verify.check_skin(data, name)
        self.reject({name: b"not a skin"}, message="skin")

    def test_runtime_preflight_rejects_missing_restored_ui_assets(self):
        complete = pack.runtime_files()
        for missing in (*verify.UI_FONTS, *verify.SKINS):
            with self.subTest(missing=missing):
                def collect(source, destination):
                    return [(p, n) for p, n in complete if n.startswith(destination + "/") and n != missing]
                with mock.patch.object(pack, "collect_files", side_effect=collect), \
                        self.assertRaisesRegex(pack.PackError, "missing original"):
                    pack.runtime_files(Path(self.tmp.name))

    def test_explicit_executable_only_verification(self):
        entries = {n: d for n, d in self.base.items() if not n.startswith(("font/", "classes/"))}
        self.archive(entries)
        with self.assertRaisesRegex(verify.CheckError, "core Java"):
            verify.verify(self.path)
        self.assertIn("optional", verify.verify(self.path, require_assets=False)[-1])

    def test_resource_generation_is_byte_reproducible(self):
        spec = importlib.util.spec_from_file_location("vita_art", ROOT / "assets/vita/generate.py")
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        for name, data in module.resources().items():
            self.assertEqual((pack.RESOURCE_ROOT / name).read_bytes(), data, name)

    def load_art(self):
        spec = importlib.util.spec_from_file_location("vita_art", ROOT / "assets/vita/generate.py")
        art = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(art)
        return art

    def opaque_art_pixels(self, data, width, height, label):
        verify.check_png(data, (width, height), label)
        chunks, pos = {}, 8
        while pos < len(data):
            size, kind = struct.unpack_from(">I4s", data, pos)
            chunks[kind] = data[pos + 8:pos + 8 + size]
            pos += size + 12
        self.assertEqual(list(chunks), [b"IHDR", b"PLTE", b"IDAT", b"IEND"])
        palette = chunks[b"PLTE"]
        raw = zlib.decompress(chunks[b"IDAT"])
        pitch = width + 1
        self.assertEqual(raw[::pitch], bytes(height))
        return [tuple(palette[3 * i:3 * i + 3])
                for y in range(height) for i in raw[y * pitch + 1:(y + 1) * pitch]]

    def rgba_art_pixels(self, data, width, height, label):
        verify.check_png(data, (width, height), label)
        chunks, pos = {}, 8
        while pos < len(data):
            size, kind = struct.unpack_from(">I4s", data, pos)
            chunks[kind] = data[pos + 8:pos + 8 + size]
            pos += size + 12
        self.assertEqual(list(chunks), [b"IHDR", b"PLTE", b"tRNS", b"IDAT", b"IEND"])
        palette = chunks[b"PLTE"]
        trns = chunks[b"tRNS"]
        self.assertEqual(len(trns), len(palette) // 3)
        raw = zlib.decompress(chunks[b"IDAT"])
        pitch = width + 1
        self.assertEqual(raw[::pitch], bytes(height))
        return [(palette[3 * i], palette[3 * i + 1], palette[3 * i + 2], trns[i])
                for y in range(height) for i in raw[y * pitch + 1:(y + 1) * pitch]]

    def art_squared_error(self, actual, target):
        self.assertEqual(len(actual), len(target))
        return sum((p[k] - q[k]) ** 2 for p, q in zip(actual, target) for k in range(3))

    def test_bubble_palette_preserves_logo_colors(self):
        art = self.load_art()
        rgba, bg_eval = art.extract_logo_rgba(art.read_logo(art.SOURCE))
        target = [(int(round(r)), int(round(g)), int(round(b)))
                  for r, g, b in art.render_icon0(rgba, bg_eval)]
        actual = self.opaque_art_pixels((pack.RESOURCE_ROOT / "icon0.png").read_bytes(), 128, 128, "bubble")
        rgb332 = self.opaque_art_pixels(art.png(128, 128, target), 128, 128, "legacy bubble")
        self.assertLess(self.art_squared_error(actual, target), self.art_squared_error(rgb332, target) // 25)
        red_radii = [((x - 63.5) ** 2 + (y - 63.5) ** 2) ** 0.5
                     for y in range(128) for x in range(128)
                     if actual[y * 128 + x][0] - max(actual[y * 128 + x][1], actual[y * 128 + x][2]) > 40]
        self.assertGreater(len(red_radii), 1500)
        self.assertLessEqual(max(red_radii), 60.0)

    def test_background_palette_replaces_rgb332_banding(self):
        art = self.load_art()
        target = [(int(round(r)), int(round(g)), int(round(b))) for r, g, b in art.render_background()]
        actual = self.opaque_art_pixels(
            (pack.RESOURCE_ROOT / "livearea/contents/bg.png").read_bytes(), 840, 500, "background")
        rgb332 = self.opaque_art_pixels(art.png(840, 500, target), 840, 500, "legacy background")
        self.assertGreaterEqual(len(set(actual)), 200)
        self.assertLess(self.art_squared_error(actual, target), self.art_squared_error(rgb332, target) // 20)
        bottom_bar_red = sum(
            1 for y in range(495, 500) for x in range(200, 840)
            if actual[y * 840 + x][0] - max(actual[y * 840 + x][1], actual[y * 840 + x][2]) > 80
        )
        self.assertEqual(bottom_bar_red, 0)

    def test_startup_palette_and_fractional_logo_scaling(self):
        art = self.load_art()
        logo = art.read_logo(art.SOURCE)
        # 256:112 = 16:7. Replicate source samples on a 7x grid, then
        # integrate 16x16 cells as a reference independent of logo_at's weights.
        cells = [[(d * 16 + i) // 7 for i in range(16)] for d in range(112)]
        row_sums = [[tuple(sum(logo[sy * 256 + sx][k] for sx in xs) for k in range(3))
                     for xs in cells] for sy in range(256)]
        expected_logo = [tuple(sum(row_sums[sy][x][k] for sy in ys) // 256 for k in range(3))
                         for ys in cells for x in range(112)]
        resized = [(0, 0, 0)] * (112 * 112)
        art.logo_at(resized, 112, 0, 0, 112, logo)
        self.assertEqual(resized, expected_logo)

        width, height = 280, 158
        rgba, bg_eval = art.extract_logo_rgba(logo)
        target = [(int(round(r)), int(round(g)), int(round(b)))
                  for r, g, b in art.render_startup(rgba, bg_eval)]
        data = (pack.RESOURCE_ROOT / "livearea/contents/startup.png").read_bytes()
        actual = self.opaque_art_pixels(data, width, height, "startup")
        rgb332 = self.opaque_art_pixels(art.png(width, height, target), width, height, "legacy startup")
        self.assertLess(self.art_squared_error(actual, target), self.art_squared_error(rgb332, target) // 25)
        # Full-bleed edge-to-edge studio fill: all four corners are bright opaque studio tones (no cutout).
        for corner in ((0, 0), (width - 1, 0), (0, height - 1), (width - 1, height - 1)):
            self.assertGreaterEqual(min(actual[corner[1] * width + corner[0]]), 165, corner)
        red_logo_pixels = sum(1 for r, g, b in actual if r - max(g, b) > 100)
        self.assertGreater(red_logo_pixels, 1500)
        # Keep the logo cleanly above Vita's Start button and ensure no bottom red stripe anywhere.
        bottom_red = sum(
            1 for y in range(104, height) for x in range(width)
            if actual[y * width + x][0] - max(actual[y * width + x][1], actual[y * width + x][2]) > 80
        )
        self.assertEqual(bottom_red, 0)

    def test_reject_non_vita_default_icon(self):
        with self.assertRaisesRegex(verify.CheckError, "dimensions"):
            pack.resource_files(ROOT / "assets/icon.png")

    def test_runtime_assets_are_valid(self):
        self.assertGreater(len(pack.runtime_files()), 200)

    def test_reject_symlinked_runtime_asset(self):
        source = Path(self.tmp.name) / "assets"
        source.mkdir()
        (source / "link").symlink_to(ROOT / "LICENSE")
        with self.assertRaisesRegex(pack.PackError, "symlink"):
            pack.collect_files(source, "assets")

    def test_canonical_zip_is_reproducible(self):
        first = self.archive({"z": b"z", "a": b"a"})
        one, two = first.with_name("one.vpk"), first.with_name("two.vpk")
        pack.canonicalize(first, one)
        self.archive({"a": b"a", "z": b"z"})
        pack.canonicalize(first, two)
        self.assertEqual(one.read_bytes(), two.read_bytes())
        with zipfile.ZipFile(one) as archive:
            self.assertEqual(archive.namelist(), ["a", "z"])
            for info in archive.infolist():
                self.assertEqual(info.date_time, (1980, 1, 1, 0, 0, 0))
                self.assertEqual(info.compress_type, zipfile.ZIP_STORED)
                self.assertEqual(info.external_attr >> 16, 0o100644)

    def test_invalid_elf_rejected_before_tools(self):
        elf = Path(self.tmp.name) / "bad.elf"
        elf.write_bytes(b"bad")
        output = Path(self.tmp.name) / "release.vpk"
        output.write_bytes(b"existing release")
        with self.assertRaises(verify.CheckError):
            pack.package(elf, output, Path(self.tmp.name))
        self.assertEqual(output.read_bytes(), b"existing release")

    def test_pack_failure_preserves_existing_release(self):
        elf = Path(self.tmp.name) / "main.elf"
        elf.write_bytes(elf_header(2) + struct.pack("<8I", 1, 84, 0, 0, 0, 4, 5, 4))
        output = Path(self.tmp.name) / "release.vpk"
        output.write_bytes(b"existing release")
        with mock.patch.object(pack, "tool", side_effect=lambda sdk, name: name), \
                mock.patch.object(pack, "run", side_effect=pack.PackError("fake conversion failure")):
            with self.assertRaisesRegex(pack.PackError, "conversion failure"):
                pack.package(elf, output, Path(self.tmp.name), no_assets=True)
        self.assertEqual(output.read_bytes(), b"existing release")
        self.assertFalse(list(output.parent.glob(".pijava-vpk-*")))

    def test_vita_identity_preserves_switch(self):
        self.assertEqual(build.VERSION, "0.2.114-keyui5-gpuf5-vm3")
        self.assertEqual(build.NACP_VERSION, "0.2.114-k5-sv1")
        self.assertEqual(build.VITA_VERSION, build.VERSION + "-vita10-p1perf7")
        self.assertEqual(build.VITA_APP_VERSION, pack.APP_VERSION)
        self.assertEqual(pack.parse_vita_release_version("v0.85"), ("v0.85", "00.85"))
        self.assertEqual(pack.parse_vita_release_version("0.85"), ("v0.85", "00.85"))
        self.assertEqual(pack.parse_vita_release_version("v1.0.0"), ("v1.0.0", "01.00"))
        self.assertEqual(pack.parse_vita_release_version("V2.14.3"), ("v2.14.3", "02.14"))
        with self.assertRaises(pack.PackError):
            pack.parse_vita_release_version("../bad")
        self.assertIn("SceTouch_stub", build.VITA_LIBRARIES)
        self.assertIn("SceAppMgr_stub", build.VITA_LIBRARIES)
        self.assertNotIn("SceAppUtil_stub", build.VITA_LIBRARIES)
        self.assertIn("SceKernelThreadMgr_stub", build.VITA_LIBRARIES)
        self.assertNotIn("SceAppEvent_stub", build.VITA_LIBRARIES)

    def test_vita_linker_metadata_reserve_and_retained_symbols(self):
        directory = Path(self.tmp.name) / "link files with spaces,commas"
        directory.mkdir()
        flags = build.vita_link_flags(directory)
        self.assertIn("-Wl,--undefined=sceUserMainThreadStackSize", flags)
        self.assertIn("-Wl,--undefined=_newlib_heap_size_user", flags)
        self.assertEqual(flags[-4:], ["-Xlinker", "-T", "-Xlinker", str(directory / "sce-headroom.ld")])
        script = (directory / "sce-headroom.ld").read_text(encoding="ascii")
        self.assertIn("ALIGN(0x10000) + 0x10000", script)
        self.assertIn("INSERT BEFORE .tdata", script)
        self.assertNotIn("__sce_headroom", script)
        self.assertEqual(build.vita_link_flags(directory), flags)

    def layout_elf(self, gap):
        elf = Path(self.tmp.name) / "layout.elf"
        elf.write_bytes(elf_header(2, phnum=2)
                        + struct.pack("<8I", 1, 116, 0x81000000, 0, 0, 4, 5, 4)
                        + struct.pack("<8I", 1, 116, 0x81000004 + gap, 0, 0, 4, 6, 4))
        return elf

    def test_vita_linker_rejects_tight_or_overlapping_segments(self):
        for gap in (-4, 0, 436, 2575, 65535):
            with self.subTest(gap=gap), self.assertRaisesRegex(build.BuildError, "SCE metadata headroom"):
                build.vita_check_headroom(self.layout_elf(gap))

    def test_vita_linker_accepts_reserved_gap(self):
        for gap in (65536, 65972, 131072):
            with self.subTest(gap=gap):
                self.assertEqual(build.vita_check_headroom(self.layout_elf(gap)), gap)

    def test_vita_linker_rejects_invalid_elf(self):
        elf = Path(self.tmp.name) / "invalid.elf"
        elf.write_bytes(b"not an ELF")
        with self.assertRaises(build.BuildError):
            build.vita_check_headroom(elf)

    def test_vita_linker_requires_separate_data_segment(self):
        elf = Path(self.tmp.name) / "single.elf"
        elf.write_bytes(elf_header(2) + struct.pack("<8I", 1, 84, 0, 0, 0, 4, 5, 4))
        with self.assertRaisesRegex(build.BuildError, "separate data LOAD"):
            build.vita_check_headroom(elf)

    def fake_sdk(self):
        sdk = Path(self.tmp.name) / "sdk with spaces"
        for name in ("arm-vita-eabi-gcc", "arm-vita-eabi-g++") + pack.PACK_TOOLS:
            path = sdk / "bin" / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
            path.chmod(0o755)
        for name in ("vita2d.h", "psp2/apputil.h", "psp2/appmgr.h", "psp2/touch.h", "psp2/ctrl.h",
                     "psp2/audioout.h", "psp2/kernel/threadmgr.h", "psp2/display.h", "psp2/gxm.h"):
            path = sdk / "arm-vita-eabi/include" / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.touch()
        for name in build.VITA_LIBRARIES:
            path = sdk / "arm-vita-eabi/lib" / ("lib" + name + ".a")
            path.parent.mkdir(parents=True, exist_ok=True)
            path.touch()
        return sdk

    def test_sdk_override_and_missing_native_dependency(self):
        sdk = self.fake_sdk()
        with mock.patch.dict(os.environ, {"VITASDK": "/nonexistent"}):
            self.assertEqual(build.vita_tools(sdk)[0], sdk)
        (sdk / "arm-vita-eabi/lib/libSceTouch_stub.a").unlink()
        with self.assertRaisesRegex(build.BuildError, "SceTouch_stub"):
            build.vita_tools(sdk)

    def test_no_vpk_does_not_need_packaging_tools(self):
        sdk = self.fake_sdk()
        (sdk / "bin/vita-pack-vpk").unlink()
        build.vita_tools(sdk, no_vpk=True)
        with self.assertRaisesRegex(build.BuildError, "vita-pack-vpk"):
            build.vita_tools(sdk)

    @unittest.skipUnless(os.environ.get("VITASDK"), "set VITASDK for the real tiny-ELF packaging smoke test")
    def test_real_sdk_chain_and_reproducibility(self):
        sdk = Path(os.environ["VITASDK"])
        elf = Path(self.tmp.name) / "tiny.elf"
        flags = build.vita_link_flags(elf.parent)
        def link(padding):
            source = ("const unsigned char pijava_padding[" + str(padding) + "] = {1};\n"
                      "unsigned int sceUserMainThreadStackSize = 1024 * 1024;\n"
                      "unsigned int _newlib_heap_size_user = 16 * 1024 * 1024;\n"
                      "int main(void) { return 0; }\n").encode("ascii")
            subprocess.run([str(sdk / "bin/arm-vita-eabi-gcc"), "-x", "c", "-"] + flags
                           + ["-Wl,--undefined=pijava_padding", "-o", str(elf)], input=source, check=True)
        link(4)
        self.assertGreaterEqual(build.vita_check_headroom(elf), 65536)
        data = elf.read_bytes()
        phoff = struct.unpack_from("<I", data, 28)[0]
        phnum = struct.unpack_from("<H", data, 44)[0]
        loads = [struct.unpack_from("<8I", data, phoff + i * 32) for i in range(phnum)
                 if struct.unpack_from("<I", data, phoff + i * 32)[0] == 1]
        # Regress the full VM failure: RX ends within 256 bytes of a 64KiB
        # boundary, so alignment without the extra reserve cannot fit imports.
        extra = (0xFF00 - ((loads[0][2] + loads[0][5]) & 0xFFFF)) & 0xFFFF
        link(4 + extra)
        gap = build.vita_check_headroom(elf)
        self.assertGreaterEqual(gap, 65536)
        self.assertLess(gap, 65536 + 512)
        one, two = elf.with_name("one.vpk"), elf.with_name("two.vpk")
        with contextlib.redirect_stdout(io.StringIO()):
            pack.package(elf, one, sdk)
            pack.package(elf, two, sdk)
        self.assertEqual(one.read_bytes(), two.read_bytes())
        self.assertTrue(verify.verify(one))
        with zipfile.ZipFile(one) as archive:
            self.assertIn("licenses/Vita-resources.txt", archive.namelist())
            self.assertIn("licenses/Unifont.txt", archive.namelist())
            self.assertIn("licenses/MascotME-MIT.txt", archive.namelist())
            self.assertIn("licenses/MascotME-source.json", archive.namelist())
            self.assertFalse(any(name.startswith(("jar/", "ui/", "shaders/")) for name in archive.namelist()))
            self.assertEqual(set(n for n in archive.namelist() if n.startswith("skins/")), set(verify.SKINS))
            for name in (*verify.UI_FONTS, *verify.SKINS):
                self.assertEqual(archive.read(name), (ROOT / "romfs" / name).read_bytes())
            for source, destination in pack.LICENSE_FILES.items():
                self.assertEqual(archive.read(destination), (ROOT / source).read_bytes())
            for source, destination in pack.resource_files():
                self.assertEqual(archive.read(destination), source.read_bytes())
            fields = verify.parse_sfo(archive.read("sce_sys/param.sfo"))
            self.assertEqual(fields["APP_VER"], pack.APP_VERSION)


def png_chunk(kind, payload):
    return struct.pack(">I", len(payload)) + kind + payload + struct.pack(">I", zlib.crc32(kind + payload) & 0xFFFFFFFF)


if __name__ == "__main__":
    unittest.main()
