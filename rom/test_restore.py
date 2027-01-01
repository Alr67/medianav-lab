# SPDX-License-Identifier: MIT
import contextlib
import errno
import hashlib
import io
import os
import signal
import stat
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import restore

# Larger than one copy block, so an interruption can leave a real prefix.
DATA = bytes(range(251)) * 9000


class Restore(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.root = Path(scratch.name)
        self.lab = self.root / "lab"
        self.lab.mkdir()
        self.backup = self.root / "backup.img"
        self.backup.write_bytes(DATA)
        self.backup.chmod(0o400)
        self.output = self.lab / "work.img"

    def argv(self, **changes):
        values = {"backup": self.backup, "lab": self.lab, "name": "work.img",
                  "size": len(DATA), "sha256": hashlib.sha256(DATA).hexdigest(), **changes}
        return [str(values.pop("backup")),
                *(f"--{key}={value}" for key, value in values.items())]

    def run_restore(self, **changes):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            status = restore.main(self.argv(**changes))
        return status, err.getvalue()

    def names(self):
        return sorted(path.name for path in self.lab.iterdir())

    def rewrite_backup(self, data):
        self.backup.chmod(0o600)
        self.backup.write_bytes(data)

    def test_restores_a_private_complete_copy(self):
        before = self.backup.stat()
        status, err = self.run_restore(sha256=hashlib.sha256(DATA).hexdigest().upper())
        self.assertEqual((status, err), (0, ""))
        self.assertEqual(self.output.read_bytes(), DATA)
        self.assertEqual(self.names(), ["work.img"])
        self.assertEqual(stat.S_IMODE(self.output.stat().st_mode), 0o600)
        self.assertEqual(self.output.stat().st_nlink, 1)
        after = self.backup.stat()
        self.assertEqual((after.st_mtime_ns, after.st_mode, self.backup.read_bytes()),
                         (before.st_mtime_ns, before.st_mode, DATA))

    def test_interrupted_copy_then_fresh_retry(self):
        with mock.patch("os.fsync", side_effect=KeyboardInterrupt):
            self.assertEqual(self.run_restore()[0], 130)
        stale, = self.lab.iterdir()
        self.assertTrue(stale.name.endswith(".partial"))
        os.truncate(stale, 1 << 20)
        self.assertEqual(self.run_restore()[0], 0)
        self.assertEqual(self.output.read_bytes(), DATA)
        self.assertEqual(stale.read_bytes(), DATA[:1 << 20])

    def test_killed_process_publishes_nothing(self):
        code = ("import os, signal, sys, restore\n"
                "os.fsync = lambda fd: os.kill(os.getpid(), signal.SIGKILL)\n"
                "restore.main(sys.argv[1:])\n")
        result = subprocess.run([sys.executable, "-B", "-c", code, *self.argv()],
                                cwd=Path(restore.__file__).parent, timeout=30, check=False)
        self.assertEqual(result.returncode, -signal.SIGKILL)
        self.assertFalse(self.output.exists())
        self.assertEqual(self.run_restore()[0], 0)
        self.assertEqual(len(self.names()), 2)

    def test_killed_after_publication_never_replaces_the_verified_copy(self):
        for step in ("before_unlink", "before_directory_sync"):
            with self.subTest(step=step):
                code = """import os, signal, stat, sys, restore
sync = os.fsync
def interrupt(*args, **kwargs):
    os.kill(os.getpid(), signal.SIGKILL)
if sys.argv[1] == "before_unlink":
    os.unlink = interrupt
else:
    os.fsync = lambda fd: interrupt() if stat.S_ISDIR(os.fstat(fd).st_mode) else sync(fd)
restore.main(sys.argv[2:])
"""
                name = step + ".img"
                result = subprocess.run([sys.executable, "-B", "-c", code, step, *self.argv(name=name)],
                                        cwd=Path(restore.__file__).parent, timeout=30, check=False)
                self.assertEqual(result.returncode, -signal.SIGKILL)
                output = self.lab / name
                self.assertEqual(output.read_bytes(), DATA)
                self.assertEqual(output.stat().st_nlink, 2 if step == "before_unlink" else 1)
                self.assertEqual(self.run_restore(name=name)[0], 2)
                self.assertEqual(self.run_restore(name=name + ".retry")[0], 0)
                self.assertEqual((self.lab / (name + ".retry")).read_bytes(), DATA)
                self.assertEqual(self.backup.read_bytes(), DATA)

    def test_wrong_length_fails_before_writing(self):
        for data in (DATA[:-512], DATA + b"x", b""):
            with self.subTest(length=len(data)):
                self.rewrite_backup(data)
                status, err = self.run_restore()
                self.assertEqual(status, 2)
                self.assertIn("expected", err)
                self.assertEqual(self.names(), [])

    def test_corrupt_last_byte_is_not_published(self):
        self.rewrite_backup(DATA[:-1] + bytes([DATA[-1] ^ 1]))
        self.assertEqual(self.run_restore()[0], 2)
        self.assertFalse(self.output.exists())

    def test_short_write_is_not_published(self):
        @contextlib.contextmanager
        def partial_write(fd, mode):
            with open(fd, mode) as stream:
                if mode == "w+b":
                    write = stream.write
                    stream.write = lambda data: write(data[:-1])
                yield stream

        with mock.patch("restore.open", partial_write, create=True):
            status, err = self.run_restore()
        self.assertEqual(status, 2)
        self.assertIn("short write", err)
        self.assertFalse(self.output.exists())
        partial, = self.lab.iterdir()
        self.assertEqual(partial.read_bytes(), DATA[:(1 << 20) - 1])

    def test_bad_readback_is_not_published(self):
        def damage(fd, *_):
            os.pwrite(fd, bytes([DATA[-1] ^ 1]), len(DATA) - 1)

        with mock.patch("os.posix_fadvise", side_effect=damage):
            status, err = self.run_restore()
        self.assertEqual(status, 2)
        self.assertIn("readback", err)
        self.assertFalse(self.output.exists())

    def test_never_replaces_an_existing_name(self):
        makers = {
            "file": lambda: self.output.write_bytes(b"keep"),
            "symlink": lambda: self.output.symlink_to(self.backup),
            "dangling": lambda: self.output.symlink_to(self.root / "absent"),
            "hardlink": lambda: os.link(self.backup, self.output),
        }
        for kind, make in makers.items():
            with self.subTest(kind=kind):
                make()
                before = self.output.lstat()
                self.assertEqual(self.run_restore()[0], 2)
                self.assertEqual(self.output.lstat().st_ino, before.st_ino)
                self.assertEqual(self.names(), ["work.img"])
                self.assertEqual(self.backup.read_bytes(), DATA)
                self.output.unlink()
        self.assertFalse((self.root / "absent").exists())
        self.assertEqual(self.run_restore(lab=self.root, name="backup.img")[0], 2)
        self.assertEqual(self.backup.read_bytes(), DATA)

    def test_name_taken_during_the_copy(self):
        real = os.fsync

        def intrude(fd):
            self.output.write_bytes(b"keep")
            real(fd)

        with mock.patch("os.fsync", intrude):
            self.assertEqual(self.run_restore()[0], 2)
        self.assertEqual(self.output.read_bytes(), b"keep")

    def test_rejects_unsafe_inputs(self):
        link, pipe, lab_link = self.root / "link", self.root / "pipe", self.root / "lab-link"
        link.symlink_to(self.backup)
        os.mkfifo(pipe)
        lab_link.symlink_to(self.lab)
        cases = [{"backup": path} for path in
                 (link, pipe, self.root, Path(os.devnull), self.root / "missing")]
        cases += [{"name": name} for name in ("", ".", "..", "../x", "a/b", "/dev/null", "x/")]
        cases += [{"lab": lab_link}, {"lab": self.backup}, {"lab": self.root / "missing"},
                  {"size": 0}, {"size": -1}, {"sha256": "0" * 63}, {"sha256": "g" * 64}]
        for case in cases:
            with self.subTest(case=case):
                self.assertEqual(self.run_restore(**case)[0], 2)
                self.assertEqual(self.names(), [])

    def test_flush_failure_before_publishing(self):
        with mock.patch("os.fsync", side_effect=OSError(errno.EIO, "I/O error")):
            status, err = self.run_restore()
        self.assertEqual(status, 2)
        self.assertIn("Nothing was published", err)
        self.assertFalse(self.output.exists())

    def test_unsupported_hard_link_publishes_nothing(self):
        with mock.patch("os.link", side_effect=OSError(errno.EPERM, "not permitted")):
            self.assertEqual(self.run_restore()[0], 2)
        self.assertFalse(self.output.exists())

    def test_failures_after_publishing_are_reported_as_such(self):
        real = os.fsync

        close = os.close

        def close_directory(fd):
            close(fd)
            raise OSError(errno.EIO, "I/O error after close")

        def fail_directory(fd):
            if stat.S_ISDIR(os.fstat(fd).st_mode):
                raise OSError(errno.EIO, "I/O error")
            real(fd)

        for target, fault in (("os.fsync", fail_directory), ("os.close", close_directory),
                              ("os.unlink", OSError(errno.EIO, "I/O error"))):
            with self.subTest(target=target):
                with mock.patch(target, side_effect=fault):
                    status, err = self.run_restore()
                self.assertEqual(status, 3)
                self.assertIn("published but durability unconfirmed", err)
                self.assertEqual(self.output.read_bytes(), DATA)
                self.output.unlink()


if __name__ == "__main__":
    unittest.main()
