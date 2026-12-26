# SPDX-License-Identifier: MIT

import hashlib
import struct
import tempfile
import unittest
from dataclasses import FrozenInstanceError
from pathlib import Path

from nkbin import read_image

BASE = 0x80100000
LENGTH = 0x300
ENTRY = BASE + 0x100
ROMHDR = BASE + 0x180
RAM_END = 0x90000000
TABLES = ROMHDR + 84
NAMES = BASE + 0x280
MODULE_NAMES = ("Alpha.exe", "beta.dll")
FILE_NAMES = ("one.txt", "two.bin", "three.dat")


def records(
    length=LENGTH,
    *,
    marker=b"ECEC",
    pointer=ROMHDR,
    overrides=(),
    modules=MODULE_NAMES,
    files=FILE_NAMES,
    name_pointer=None,
):
    header = bytearray(84)
    end = BASE + length
    struct.pack_into("<6I", header, 8, BASE, end, len(modules), end, end + 4, RAM_END)
    struct.pack_into("<I", header, 48, len(files))
    struct.pack_into("<H", header, 68, 0x166)
    for spec, offset, value in overrides:
        struct.pack_into(spec, header, offset, value)

    tables = bytearray()
    names = bytearray()
    for index, name in enumerate(modules + files):
        entry = bytearray(32 if index < len(modules) else 28)
        address = NAMES + len(names) if name_pointer is None else name_pointer
        struct.pack_into("<I", entry, 16 if index < len(modules) else 20, address)
        tables += entry
        names += name.encode("latin-1") + b"\0"

    signature = marker + struct.pack("<I", pointer)
    items = [
        (ENTRY, b"\x01\x02\x03\x04"),
        (ROMHDR + 32, header[32:]),
        (BASE + 0x44, signature[4:]),
        (BASE + 0x40, signature[:4]),
        (ROMHDR, header[:32]),
        (TABLES, tables),
        (NAMES, names),
    ]
    return [item for item in items if item[1]]


def replace(items, address, *replacements):
    return [item for item in items if item[0] != address] + list(replacements)


def container(items, *, base=BASE, length=LENGTH, entry=ENTRY, end_checksum=0):
    header = struct.pack("<7sII", b"B000FF\n", base, length)
    body = b"".join(
        struct.pack("<III", address, len(payload), sum(payload) & 0xFFFFFFFF) + payload
        for address, payload in items
    )
    return header + body + struct.pack("<III", 0, entry, end_checksum)


class ReadImageTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.path = Path(directory.name) / "fixture.bin"

    def read(self, raw):
        self.path.write_bytes(raw)
        return read_image(self.path)

    def test_reads_out_of_order_records_and_fills_gaps(self):
        items = records()
        raw = container(items)
        image = self.read(raw)
        expected = bytearray(LENGTH)
        for address, payload in items:
            offset = address - BASE
            expected[offset : offset + len(payload)] = payload

        self.assertEqual((image.base, image.entry, image.ram_end), (BASE, ENTRY, RAM_END))
        self.assertIsInstance(image.data, bytes)
        self.assertEqual(image.data, expected)
        self.assertEqual((image.record_count, image.module_count, image.file_count), (7, 2, 3))
        self.assertEqual((image.modules, image.files), (MODULE_NAMES, FILE_NAMES))
        self.assertEqual(image.sha256, hashlib.sha256(raw).hexdigest())
        with self.assertRaises(FrozenInstanceError):
            image.entry = 0

    def test_rejects_bad_headers_and_record_boundaries(self):
        items = records()
        raw = container(items)
        bad_checksum = bytearray(raw)
        bad_checksum[23] ^= 1
        cases = {
            "bad magic": b"x" + raw[1:],
            "short header": raw[:14],
            "short record header": raw[:21],
            "short record payload": raw[:29],
            "missing terminator": raw[:-12],
            "short terminator": raw[:-1],
            "trailing bytes": raw + b"x",
            "terminator checksum": container(items, end_checksum=1),
            "record checksum": bad_checksum,
            "below base": container(items + [(BASE - 1, b"x")]),
            "above end": container(items + [(BASE + LENGTH - 1, b"xy")]),
            "empty record": container(items + [(BASE, b"")]),
            "overlap": container(items + [(ENTRY + 1, b"x")]),
            "entry hole": container(items, entry=BASE),
            "entry outside image": container(items, entry=BASE + LENGTH),
            "non-KSEG0 base": container(items, base=0x7FFFFFFF),
            "empty image range": container(items, length=0),
        }
        for name, invalid in cases.items():
            with self.subTest(name=name), self.assertRaises(ValueError):
                self.read(invalid)

    def test_rejects_missing_or_invalid_rom_metadata(self):
        cases = {
            "missing marker": [item for item in records() if item[0] != BASE + 0x40],
            "bad marker": records(marker=b"CECE"),
            "pointer outside image": records(pointer=BASE - 4),
            "pointer in hole": records(pointer=BASE + 0x140),
            "truncated ROMHDR": replace(records(), ROMHDR, (ROMHDR, b"x" * 31)),
            "physical start": records(overrides=[("<I", 8, BASE + 4)]),
            "physical end": records(overrides=[("<I", 12, BASE + LENGTH - 4)]),
            "RAM before ROM end": records(overrides=[("<I", 20, BASE + LENGTH - 4)]),
            "RAM free before start": records(overrides=[("<I", 24, BASE + LENGTH - 4)]),
            "RAM end before free": records(overrides=[("<I", 28, BASE + LENGTH)]),
            "RAM end above limit": records(overrides=[("<I", 28, RAM_END + 4)]),
            "CPU": records(overrides=[("<H", 68, 0x14C)]),
            "excessive count": records(overrides=[("<I", 48, 0xFFFFFFFF)]),
        }
        for name, items in cases.items():
            with self.subTest(name=name), self.assertRaises(ValueError):
                self.read(container(items))

    def test_reads_names_at_record_boundaries(self):
        items = records(modules=("a.exe",), files=())
        split = replace(items, NAMES, (NAMES, b"a.e"), (NAMES + 3, b"xe\0"))
        self.assertEqual(self.read(container(split)).modules, ("a.exe",))
        longest = "x" * 259
        image = self.read(container(records(0x500, modules=(), files=(longest,)), length=0x500))
        self.assertEqual(image.files, (longest,))
        empty = self.read(container(records(modules=(), files=())))
        self.assertEqual((empty.modules, empty.files), ((), ()))

    def test_rejects_bad_names_tables_and_entry(self):
        for name in ("", "caf\xe9", "a\\b", "a/b", "a:b", "a\x01", "x" * 260):
            with self.subTest(name=name), self.assertRaisesRegex(ValueError, "file name"):
                self.read(container(records(0x500, modules=(name,), files=()), length=0x500))
        for pointer in (0, BASE - 1, NAMES - 4, BASE + LENGTH):
            with self.subTest(pointer=pointer), self.assertRaisesRegex(ValueError, "file name"):
                self.read(container(records(name_pointer=pointer)))
        unterminated = replace(records(modules=("a",), files=()), NAMES, (NAMES, b"a"))
        with self.assertRaisesRegex(ValueError, "file name"):
            self.read(container(unterminated))
        with self.assertRaisesRegex(ValueError, "outside record data"):
            self.read(container(replace(records(), TABLES)))
        with self.assertRaisesRegex(ValueError, "not aligned"):
            self.read(container(records(), entry=ENTRY + 2))
        short = replace(records(), ENTRY, (ENTRY, b"abc"))
        with self.assertRaisesRegex(ValueError, "outside record data"):
            self.read(container(short))

    def test_image_and_file_size_limits(self):
        limit = 64 * 1024 * 1024
        with self.assertRaisesRegex(ValueError, "image range"):
            self.read(container([], length=limit + 1))
        with self.path.open("wb") as stream:
            stream.truncate(limit + 1)
        with self.assertRaisesRegex(ValueError, "64 MiB"):
            read_image(self.path)

    def test_record_limit(self):
        length = 0x2000
        items = records(length)
        items.extend((BASE + 0x300 + i, b"x") for i in range(4096 - len(items)))
        self.assertEqual(self.read(container(items, length=length)).record_count, 4096)
        items.append((BASE + 0x1FFF, b"x"))
        with self.assertRaisesRegex(ValueError, "too many"):
            self.read(container(items, length=length))


if __name__ == "__main__":
    unittest.main()
