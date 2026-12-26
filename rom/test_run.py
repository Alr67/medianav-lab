# SPDX-License-Identifier: MIT

import contextlib
import io
import os
import shutil
import signal
import sys
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import run
from test_nkbin import container, records


def bootable(entry=run.ENTRY, **options):
    return container(records(**options) + [(run.ENTRY, bytes(4))], entry=entry)


class RunTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name).resolve()
        patcher = mock.patch.object(run, "ROOT", self.root)
        patcher.start()
        self.addCleanup(patcher.stop)
        self.image = self.write("nk.bin", bootable())
        self.qemu = self.write("qemu", b"#!/bin/sh\nexec sleep 30\n")
        self.qemu.chmod(0o700)

    def write(self, name, data):
        path = self.root / name
        path.write_bytes(data)
        return path

    def main(self, *argv):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            try:
                status = run.main([str(item) for item in argv])
            except SystemExit as stop:
                status = stop.code
        return status, out.getvalue(), err.getvalue()

    def boot(self, *options):
        return self.main("boot", self.image, "--qemu", self.qemu, *options)

    def leftovers(self):
        return list(self.root.glob("build/run-*"))

    def test_inspect(self):
        self.image.write_bytes(bootable(modules=("appmain.EXE",), files=("MicomManager.exe",)))
        status, out, _ = self.main("inspect", self.image)
        self.assertEqual(status, 0)
        for line in ("base: 0x80100000", "entry: 0x80100004", "modules: 1", "files: 1",
                     "AppMain.exe: present", "MicomManager.exe: present",
                     "ULC_launcher.exe: absent", "UpgradeManager.exe: absent"):
            self.assertIn(line + "\n", out)
        self.assertRegex(out, r"sha256: [0-9a-f]{64}\n")

    def test_command(self):
        qemu, kernel = Path("/q"), Path("/k")
        expected = [
            "/q", "-M", "medianav", "-no-user-config", "-nodefaults", "-display", "none",
            "-monitor", "none", "-serial", "none", "-nic", "none", "-no-reboot",
            "-kernel", "/k", "-icount", "shift=1",
            "-audio", "none,out.frequency=48000",
        ]
        self.assertEqual(run.board_command(qemu, kernel, None, False), expected)
        disk = self.write("a,snapshot=off .img", b"x")
        command = run.board_command(qemu, kernel, disk, True)
        self.assertEqual(command[command.index("-display") + 1], "sdl")
        self.assertEqual(command[-2:], [
            "-drive",
            f"if=sd,file={self.root}/a,,snapshot=off .img,format=raw,snapshot=on",
        ])

    def test_usb_is_an_independent_read_only_drive(self):
        usb = self.write("stick,readonly=off.img", b"raw")
        with mock.patch("subprocess.run", return_value=subprocess.CompletedProcess([], 0)) as vm:
            self.assertEqual(self.boot("--usb", usb, "--disk", self.image)[0], 0)
        command = vm.call_args.args[0]
        self.assertIn(f"if=none,id=stick,file={self.root}/stick,,readonly=off.img,format=raw,readonly=on",
                      command)
        self.assertIn(f"if=sd,file={self.image},format=raw,snapshot=on", command)
        self.assertIn("usb-storage,id=lab-usb,drive=stick,removable=on,bus=usb-bus.0,port=1", command)
        self.assertEqual(self.boot("--usb", os.devnull)[0], 2)

    def test_desktop_boot_flag(self):
        with mock.patch("subprocess.run", return_value=subprocess.CompletedProcess([], 0)) as vm:
            self.assertEqual(self.boot("--desktop", "--display", "--sound")[0], 0)
        command = vm.call_args.args[0]
        self.assertEqual(command[command.index("-device") + 1], "loader,addr=0xffc94,data=1,data-len=2")
        self.assertEqual(command[command.index("-display") + 1], "sdl")
        self.assertIn("sdl,out.buffer-length=10667,out.frequency=48000", command)
        self.assertIn("medianav", command)
        self.assertIn("shift=1,align=on", command)
        self.assertNotIn("-drive", command)
        self.assertEqual(self.leftovers(), [])

    def test_synthetic_microphone_does_not_enable_sound(self):
        with mock.patch("subprocess.run", return_value=subprocess.CompletedProcess([], 0)) as vm:
            self.assertEqual(self.boot("--mic-tone")[0], 0)
        command = vm.call_args.args[0]
        self.assertIn("medianav,mic-tone=on", command)
        self.assertIn("none,out.frequency=48000", command)

    def test_storage_must_be_a_regular_file(self):
        link = self.root / "link"
        link.symlink_to(os.devnull)
        for disk in (self.root, Path(os.devnull), link, self.root / "missing"):
            with self.subTest(disk=disk), mock.patch("subprocess.run") as process:
                status, _, err = self.boot("--disk", disk)
                self.assertEqual(status, 2)
                self.assertIn("error:", err)
                process.assert_not_called()
        self.assertEqual(self.leftovers(), [])

    def test_rejects_bad_images_and_options(self):
        with mock.patch("subprocess.run") as process:
            for data in (bootable(entry=0x80100100), b"not an image"):
                self.image.write_bytes(data)
                self.assertEqual(self.boot()[0], 2)
            self.image.write_bytes(bootable())
            for options in (
                ("--seconds", "0"), ("--seconds", "-1"), ("--seconds", "nan"),
                ("--seconds", "inf"), ("--demo", "--disk", self.image), ("-drive", "x"),
                ("--player", self.image), ("--demo", "--player", os.devnull),
            ):
                with self.subTest(options=options):
                    self.assertEqual(self.boot(*options)[0], 2)
            process.assert_not_called()

    def test_boot_uses_an_ephemeral_kernel(self):
        seen = []

        def fake(command, timeout, env):
            kernel = Path(command[command.index("-kernel") + 1])
            self.assertEqual(env["TMPDIR"], str(kernel.parent))
            seen.append((kernel.parent.parent, kernel.read_bytes(), timeout))
            return subprocess.CompletedProcess(command, -9)

        with mock.patch("subprocess.run", fake):
            status, _, err = self.boot()
        self.assertEqual(status, 137)
        self.assertIn("status -9", err)
        self.assertEqual(seen, [(self.root / "build", run.read_image(self.image).data, None)])
        self.assertEqual(self.leftovers(), [])

    def test_interruption_removes_private_kernel(self):
        for sig in (signal.SIGTERM, signal.SIGHUP):
            with self.subTest(signal=sig):
                self.qemu.write_text(
                    '#!/bin/sh\nprintf "%s" "$TMPDIR" > "$0.path"\n'
                    f'kill -{int(sig)} "$PPID"\nexec sleep 30\n'
                )
                result = subprocess.run(
                    [sys.executable, "-B", run.__file__, "boot", self.image, "--qemu", self.qemu],
                    timeout=5,
                )
                self.assertEqual(result.returncode, 128 + sig)
                directory = Path((self.root / "qemu.path").read_text())
                self.assertTrue(directory.name.startswith("run-"))
                self.assertFalse(directory.exists())

    def test_time_limit(self):
        status, _, err = self.boot("--seconds", "0.2")
        self.assertEqual(status, 124)
        self.assertIn("Time limit reached", err)
        self.assertEqual(self.leftovers(), [])

    @unittest.skipUnless(
        all(map(shutil.which, ("sfdisk", "mformat", "mmd", "mcopy", "mtype"))),
        "needs sfdisk and mtools in PATH",
    )
    def test_demo_disk(self):
        (self.root / "build").mkdir()
        self.write("build/medianav.exe", b"MZ synthetic")
        disk = run.make_demo(self.root)
        self.assertTrue(disk.is_absolute())
        self.assertEqual(disk.stat().st_size, 4 << 30)
        content = subprocess.run(
            ["mtype", "-i", f"{disk}@@1048576", "::/System/UpgradeManager.exe"],
            check=True, capture_output=True,
        ).stdout
        self.assertEqual(content, b"MZ synthetic")
        with self.assertRaises(FileExistsError):
            run.make_demo(self.root)
        other = self.root / "other"
        other.mkdir()
        player = self.write("external player.exe", b"MZ player")
        disk = run.make_demo(other, self.write("check.exe", b"MZ other"), player=player)
        content = subprocess.run(
            ["mtype", "-i", f"{disk}@@1048576", "::/System/UpgradeManager.exe"],
            check=True, capture_output=True,
        ).stdout
        self.assertEqual(content, b"MZ other")
        content = subprocess.run(
            ["mtype", "-i", f"{disk}@@1048576", "::/System/SnurkPlayer.exe"],
            check=True, capture_output=True,
        ).stdout
        self.assertEqual(content, b"MZ player")


if __name__ == "__main__":
    unittest.main()
