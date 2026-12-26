# SPDX-License-Identifier: MIT
"""Read a single-region Windows CE 6 MIPS B000FF image."""

import hashlib
import os
import struct
from bisect import bisect_right
from dataclasses import dataclass

_MAGIC = b"B000FF\n"
_IMAGE_HEADER = struct.Struct("<II")
_RECORD_HEADER = struct.Struct("<III")
_MAX_FILE = _MAX_DATA = 64 * 1024 * 1024
_MAX_RECORDS = 4096
_KSEG0_START = 0x80000000
_RAM_LIMIT = 0x90000000
_ROMHDR_SIZE = 84
_MAX_NAMES = 4096
_MAX_NAME = 259  # CE MAX_PATH without the terminator


@dataclass(frozen=True, slots=True)
class Image:
    """Image metadata, zero-filled data, and SHA-256 of the original file."""

    base: int
    entry: int
    ram_end: int
    data: bytes
    record_count: int
    modules: tuple[str, ...]
    files: tuple[str, ...]
    sha256: str

    @property
    def module_count(self):
        return len(self.modules)

    @property
    def file_count(self):
        return len(self.files)


def _read_range(raw, records, start, size):
    """Read metadata from actual record bytes, including adjacent records."""
    data = bytearray()
    if not size:
        return data
    stop = start + size
    for lower, upper, source in records:
        if upper <= start:
            continue
        if lower > start:
            break
        end = min(upper, stop)
        data.extend(raw[source + start - lower : source + end - lower])
        if end == stop:
            return data
        start = end
    raise ValueError("metadata is outside record data")


def _read_name(data, extents, start):
    """Read a basename whose bytes and terminator are all backed by records."""
    index = bisect_right(extents, start, key=lambda extent: extent[0]) - 1
    if index >= 0 and start < extents[index][1]:
        end = data.find(0, start, min(extents[index][1], start + _MAX_NAME + 1))
        if end > start:
            name = data[start:end]
            if all(32 <= char < 127 and char not in b"/\\:" for char in name):
                return name.decode("ascii")
    raise ValueError("invalid ROM file name")


def read_image(path: str | os.PathLike[str]) -> Image:
    """Read a local B000FF image. Raise ValueError for unsupported or invalid data."""
    with open(path, "rb") as stream:
        file_size = os.fstat(stream.fileno()).st_size
        if file_size > _MAX_FILE:
            raise ValueError("input exceeds 64 MiB")
        raw = memoryview(stream.read(file_size + 1))

    offset = len(_MAGIC) + _IMAGE_HEADER.size
    if len(raw) != file_size or len(raw) < offset or raw[:len(_MAGIC)] != _MAGIC:
        raise ValueError("invalid or truncated B000FF header")
    base, length = _IMAGE_HEADER.unpack_from(raw, len(_MAGIC))
    if not (0 < length <= _MAX_DATA and _KSEG0_START <= base < base + length <= _RAM_LIMIT):
        raise ValueError("invalid B000FF image range")

    records = []
    while True:
        if offset + _RECORD_HEADER.size > len(raw):
            raise ValueError("missing or truncated B000FF record header")
        address, size, checksum = _RECORD_HEADER.unpack_from(raw, offset)
        offset += _RECORD_HEADER.size
        if address == 0:
            if checksum or offset != len(raw):
                raise ValueError("invalid B000FF terminator")
            entry = size
            break
        if len(records) == _MAX_RECORDS:
            raise ValueError("too many B000FF records")
        start = address - base
        end = start + size
        if not (0 <= start < end <= length):
            raise ValueError("B000FF record is outside the image range")
        if offset + size > len(raw):
            raise ValueError("truncated B000FF record data")
        if sum(raw[offset : offset + size]) & 0xFFFFFFFF != checksum:
            raise ValueError("B000FF record checksum mismatch")
        records.append((start, end, offset))
        offset += size

    records.sort()
    if any(left[1] > right[0] for left, right in zip(records, records[1:])):
        raise ValueError("overlapping B000FF records")
    if entry % 4:
        raise ValueError("entry address is not aligned")
    _read_range(raw, records, entry - base, 4)

    marker, pointer = struct.unpack("<II", _read_range(raw, records, 0x40, 8))
    if marker != 0x43454345:
        raise ValueError("invalid Windows CE ROM signature")
    romhdr = _read_range(raw, records, pointer - base, _ROMHDR_SIZE)
    physfirst, physlast, modules, ram_start, ram_free, ram_end = struct.unpack_from(
        "<6I", romhdr, 8
    )
    files = struct.unpack_from("<I", romhdr, 48)[0]
    cpu = struct.unpack_from("<H", romhdr, 68)[0]
    if (physfirst, physlast) != (base, base + length):
        raise ValueError("ROMHDR physical range differs from the B000FF header")
    if not physlast <= ram_start <= ram_free <= ram_end <= _RAM_LIMIT:
        raise ValueError("invalid ROMHDR RAM bounds")
    if cpu != 0x166:
        raise ValueError("unsupported ROMHDR CPU")
    if modules + files > _MAX_NAMES:
        raise ValueError("too many ROM modules and files")
    # The 32-byte module entries follow ROMHDR, then the 28-byte file entries.
    tables = _read_range(raw, records, pointer - base + _ROMHDR_SIZE, 32 * modules + 28 * files)
    name_fields = [32 * i + 16 for i in range(modules)]
    name_fields += [32 * modules + 28 * i + 20 for i in range(files)]

    digest = hashlib.sha256(raw).hexdigest()
    data = bytearray(length)
    for start, end, source in records:
        data[start:end] = raw[source : source + end - start]
    raw.release()

    extents = []
    for start, end, _ in records:
        if extents and extents[-1][1] == start:
            extents[-1] = (extents[-1][0], end)
        else:
            extents.append((start, end))
    names = tuple(
        _read_name(data, extents, struct.unpack_from("<I", tables, field)[0] - base)
        for field in name_fields
    )
    return Image(
        base, entry, ram_end, bytes(data), len(records), names[:modules], names[modules:], digest
    )
