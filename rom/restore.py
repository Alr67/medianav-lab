# SPDX-License-Identifier: MIT
"""Copy a verified backup image to a new lab image file. Host files only.

The new name appears only after a full SHA-256 readback and never replaces
anything. A failed or killed run can leave a *.partial file to remove by hand.
Exit status: 0 restored, 2 nothing published by this run, 3 published but
durability unconfirmed, 130 interrupted.
"""

import argparse
import hashlib
import os
import re
import secrets
import stat
import sys
from contextlib import ExitStack
from pathlib import Path


class Unconfirmed(Exception):
    """The image was published, then a later step failed."""


def restore(backup: Path, lab: Path, name: str, size: int, sha256: str) -> Path:
    if name != Path(name).name or name in ("", ".."):
        raise ValueError(f"--name must be a plain file name: {name!r}")
    if size <= 0 or not re.fullmatch("[0-9a-f]{64}", sha256):
        raise ValueError("--size must be positive and --sha256 must be 64 hex digits")
    target = lab / name
    if not stat.S_ISREG(backup.lstat().st_mode):
        raise ValueError(f"backup is not a regular file: {backup}")
    published = False
    try:
        with ExitStack() as stack:
            fd = os.open(backup, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
            source = stack.enter_context(open(fd, "rb"))
            info = os.fstat(source.fileno())
            if not stat.S_ISREG(info.st_mode):
                raise ValueError(f"backup is not a regular file: {backup}")
            if info.st_size != size:
                raise ValueError(f"backup has {info.st_size} bytes, expected {size}")
            directory = os.open(lab, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
            stack.callback(os.close, directory)
            # Fail before a long copy. os.link below is what prevents replacement.
            if os.path.lexists(target):
                raise ValueError(f"output already exists: {target}")
            partial = f"{name}.{secrets.token_hex(8)}.partial"
            flags = os.O_RDWR | os.O_CREAT | os.O_EXCL
            with open(os.open(partial, flags, 0o600, dir_fd=directory), "w+b") as output:
                digest, total = hashlib.sha256(), 0
                while total <= size and (chunk := source.read(1 << 20)):
                    digest.update(chunk)
                    if output.write(chunk) != len(chunk):
                        raise OSError("short write to the new image")
                    total += len(chunk)
                if total != size or digest.hexdigest() != sha256:
                    raise ValueError("backup does not match the expected size and SHA-256")
                output.flush()
                os.fsync(output.fileno())
                # Ask Linux to drop cached pages before the readback. This is only a hint.
                os.posix_fadvise(output.fileno(), 0, 0, os.POSIX_FADV_DONTNEED)
                output.seek(0)
                readback = hashlib.sha256()
                while chunk := output.read(1 << 20):
                    readback.update(chunk)
                if readback.hexdigest() != sha256:
                    raise ValueError("readback of the new image does not match")
            os.link(partial, name, src_dir_fd=directory, dst_dir_fd=directory)
            published = True
            os.unlink(partial, dir_fd=directory)
            os.fsync(directory)
    except OSError as error:
        if published:
            raise Unconfirmed(f"{target} passed readback, then: {error}") from error
        raise
    return target


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("backup", type=Path, metavar="BACKUP", help="regular image file, only read")
    parser.add_argument("--lab", type=Path, required=True, metavar="DIR",
                        help="existing directory for the new image")
    parser.add_argument("--name", required=True, help="file name of the new image in DIR")
    parser.add_argument("--size", type=int, required=True, metavar="BYTES",
                        help="trusted length of the whole backup")
    parser.add_argument("--sha256", type=str.lower, required=True, metavar="HEX",
                        help="trusted SHA-256 of the whole backup")
    args = parser.parse_args(argv)
    try:
        target = restore(args.backup, args.lab, args.name, args.size, args.sha256)
    except Unconfirmed as error:
        print(f"error: published but durability unconfirmed: {error}", file=sys.stderr)
        return 3
    except (OSError, ValueError) as error:
        print(f"error: {error}\nNothing was published by this run. "
              "Any *.partial file is not a usable image.", file=sys.stderr)
        return 2
    except KeyboardInterrupt:
        print("interrupted: if this run created the output name, it passed readback but "
              "durability is unconfirmed. Any *.partial file is not a usable image.",
              file=sys.stderr)
        return 130
    print(f"restored: {target}\nbytes: {args.size}\nsha256: {args.sha256}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
