# SPDX-License-Identifier: MIT
"""Check the AARE developer link without ADB, a phone or a ROM."""
from concurrent.futures import ThreadPoolExecutor
import select
import socket
import subprocess
import unittest
from unittest.mock import patch

from aare_app import forward, relay
from aoa_peer import FRAME_MAX, Phone


class AppLinkTests(unittest.TestCase):
    def test_stream_and_detach(self):
        source = bytes(range(256)) * 137
        bridge, app = socket.socketpair()
        with (ThreadPoolExecutor(max_workers=1) as pool, Phone() as phone, bridge, app,
              app.makefile("rb") as screen, phone._qemu.makefile("rb") as usb):
            app.settimeout(4)
            phone._qemu.settimeout(4)
            result = pool.submit(relay, phone, bridge)
            app.sendall(source)
            for start in range(0, len(source), FRAME_MAX):
                data = source[start:start + FRAME_MAX]
                phone._qemu.sendall(len(data).to_bytes(4, "big") + data)
            self.assertEqual(screen.read(len(source)), source)
            received = bytearray()
            while len(received) < len(source):
                size = int.from_bytes(usb.read(4), "big")
                self.assertTrue(0 < size <= FRAME_MAX)
                received.extend(usb.read(size))
            self.assertEqual(received, source)
            app.shutdown(socket.SHUT_WR)
            self.assertTrue(result.result(timeout=2))

    def test_ce_closes_while_android_is_idle(self):
        bridge, app = socket.socketpair()
        with ThreadPoolExecutor(max_workers=1) as pool, Phone() as phone, bridge, app:
            result = pool.submit(relay, phone, bridge)
            phone._qemu.close()
            with self.assertRaises(EOFError):
                result.result(timeout=2)

    def test_android_stops_reading_then_disconnects(self):
        bridge, app = socket.socketpair()
        with ThreadPoolExecutor(max_workers=1) as pool, Phone() as phone, bridge, app:
            bridge.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 4096)
            result = pool.submit(relay, phone, bridge)
            phone._qemu.sendall(FRAME_MAX.to_bytes(4, "big") + bytes(FRAME_MAX))
            self.assertTrue(select.select([app], [], [], 2)[0])
            app.shutdown(socket.SHUT_WR)
            try:
                self.assertFalse(result.result(timeout=2))
            finally:
                app.close()

    @patch("aare_app.subprocess.check_output")
    def test_drop_removes_only_our_forward(self, adb):
        gone = subprocess.CalledProcessError(1, ["adb"])
        adb.side_effect = ["device", "", gone, "another tcp:1234 localabstract:other"]
        with forward("test-android", "/lab") as path:
            self.assertEqual(path, "/lab/phone")
        local = "localfilesystem:" + path
        self.assertEqual([call.args[0] for call in adb.call_args_list], [
            ["adb", "-s", "test-android", *args] for args in (
                ["get-state"], ["forward", "--no-rebind", local, "localabstract:aare_hu"],
                ["forward", "--remove", local], ["forward", "--list"])])

    @patch("aare_app.subprocess.check_output")
    def test_failed_cleanup_is_reported_if_forward_remains(self, adb):
        def commands(args, **kwargs):
            if "get-state" in args:
                return "device"
            if "--remove" in args:
                raise subprocess.CalledProcessError(1, args)
            if "--list" in args:
                return f"test-android localfilesystem:{path} localabstract:aare_hu"
            return ""

        adb.side_effect = commands
        with self.assertRaises(subprocess.CalledProcessError), forward("test-android", "/lab space") as path:
            pass

    @patch("aare_app.subprocess.check_output", return_value="device")
    def test_long_path_never_installs_a_forward(self, adb):
        with self.assertRaisesRegex(ValueError, "TMPDIR"), forward("test-android", "/" + "x" * 101):
            self.fail("A Unix socket path needs room for its terminating null")
        adb.assert_called_once()

    @patch("aare_app.subprocess.check_output")
    def test_no_implicit_device(self, adb):
        with self.assertRaises(RuntimeError), forward("", "/lab"):
            self.fail("An empty serial must stop before forwarding")
        adb.assert_not_called()


if __name__ == "__main__":
    unittest.main()
