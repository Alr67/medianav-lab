# SPDX-License-Identifier: MIT
"""Check the AARE developer link without ADB, a phone or a ROM."""
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager
import os
from pathlib import Path
import select
import socket
import subprocess
import tempfile
import unittest
from unittest.mock import Mock, patch

from aare_app import SESSION, forward, project, relay, sessions
from aoa_peer import FRAME_MAX, Phone, usb_device
from boot import wait_uart


ATTACH = b"LAB AAU attach peer\n"
DISCOVERY = b"LAB RT connected\n"
REFUSED = b"LAB RT pin rejected " + b"ab" * 32 + b"\n"
PICTURE = b"LAB projection decoded first picture\n"
HELLO = (5).to_bytes(4, "big") + b"hello"


@contextmanager
def listeners():
    """Stand in for QEMU's chardev server and for the forwarded ADB socket."""
    with tempfile.TemporaryDirectory() as tmp, socket.socket(socket.AF_UNIX) as usb, \
            socket.socket(socket.AF_UNIX) as adb:
        # A build-local TMPDIR can exceed sockaddr_un's path limit.
        tmp = min(tmp, os.path.relpath(tmp), key=len)
        for server, name in ((usb, "usb"), (adb, "adb")):
            server.bind(f"{tmp}/{name}")
            server.listen()
            server.settimeout(4)
        yield Path(tmp) / "uart.log", usb, adb, f"{tmp}/usb", f"{tmp}/adb"


class AppLinkTests(unittest.TestCase):
    def test_offline_adb_hangs_up_only_after_the_first_guest_frame(self):
        for consume in (False, True):  # ADB resets or closes cleanly
            with self.subTest(consume=consume), listeners() as (log, usb, adb, usb_path, adb_path), \
                    ThreadPoolExecutor(max_workers=1) as pool:
                result = pool.submit(project, log, usb_path, adb_path, 1)
                with usb.accept()[0] as qemu:
                    self.assertFalse(select.select([adb], [], [], 0.1)[0])  # Not before CE's OUT.
                    qemu.sendall(HELLO)
                    with adb.accept()[0] as app:
                        app.settimeout(4)
                        if consume:
                            self.assertEqual(app.recv(5), b"hello")
                    self.assertEqual(result.result(timeout=4), "offline")
                    qemu.settimeout(4)
                    self.assertEqual(qemu.recv(1), b"")

    def test_guest_hangup_ends_the_session(self):
        with listeners() as (log, usb, adb, usb_path, adb_path), ThreadPoolExecutor(max_workers=1) as pool:
            result = pool.submit(project, log, usb_path, adb_path, 1)
            usb.accept()[0].close()  # Before the first frame: ADB is never opened.
            self.assertEqual(result.result(timeout=4), "interrupted")
            self.assertFalse(select.select([adb], [], [], 0)[0])

            result = pool.submit(project, log, usb_path, adb_path, 2)
            with usb.accept()[0] as qemu:
                qemu.sendall(HELLO)
                with adb.accept()[0] as app:  # A stuck phone never answers.
                    self.assertEqual(app.recv(5), b"hello")
                    qemu.close()  # A tap on CE resets the accessory.
                    self.assertEqual(result.result(timeout=4), "interrupted")

    def test_evidence_comes_from_the_current_session_only(self):
        with (tempfile.TemporaryDirectory() as tmp, patch("aare_app.Phone"), patch("aare_app.socket"),
              patch("aare_app.relay", return_value=True)):
            log = Path(tmp) / "uart.log"
            log.write_bytes(DISCOVERY + PICTURE + SESSION + DISCOVERY + PICTURE + SESSION +
                            SESSION + DISCOVERY + SESSION + DISCOVERY + PICTURE + SESSION + REFUSED)
            data = log.read_bytes()
            offsets = [i + len(SESSION) for i in range(len(data)) if data.startswith(SESSION, i)]
            self.assertEqual([project(log, "usb", "adb", offset) for offset in offsets],
                             ["projected", "unpaired", "no_picture", "projected", "refused " + "ab" * 32])

    def test_retries_wait_for_ce_without_stdin_or_replug(self):
        results = ["offline", "unpaired", "interrupted", "refused " + "ab" * 32, "projected", "no_picture"]
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / "uart.log"
            log.write_bytes(ATTACH + SESSION)
            vm = Mock()
            vm.poll.return_value = None
            seen = []

            def phone(log, usb, path, start):
                seen.append(start)
                if len(seen) < len(results):
                    with log.open("ab") as uart:
                        uart.write(SESSION)  # The next tap on CE.
                else:
                    vm.poll.side_effect = [None, 0]  # Then the window closes while waiting.
                return results[len(seen) - 1]

            with (patch("sys.stdin", None), patch("aare_app.rpc") as rpc, patch("aare_app.wait_uart", wraps=wait_uart) as wait,
                  patch("aare_app.project", side_effect=phone), patch("builtins.print") as output,
                  self.assertRaises(EOFError)):
                sessions(vm, log, "usb", "adb", "fingerprint")
        self.assertEqual(seen, [len(ATTACH) + i * len(SESSION) for i in range(1, 7)])
        rpc.assert_called_once_with(vm, "device_add", **usb_device())
        self.assertEqual([c.kwargs["timeout"] for c in wait.call_args_list],
                         [45] + [None] * 7)
        self.assertEqual(str(output.call_args_list).count("Relancer"), 6)
        self.assertEqual(str(output.call_args_list).count("matching prefix"), 1)

    def test_no_phone_before_ce_starts_a_session(self):
        for trace, running, error in ((ATTACH, 0, EOFError),
                                      (ATTACH + b"LAB projection FAIL init\n", None, RuntimeError)):
            with self.subTest(error=error), tempfile.TemporaryDirectory() as tmp, patch("aare_app.rpc"), \
                    patch("aare_app.project") as phone:
                log = Path(tmp) / "uart.log"
                log.write_bytes(trace)
                vm = Mock()
                vm.poll.return_value = running
                with self.assertRaises(error):
                    sessions(vm, log, "usb", "adb", "fingerprint")
                phone.assert_not_called()

    @patch("aare_app.subprocess.check_output", return_value="device")
    def test_forward_is_removed_when_the_window_closes(self, adb):
        with self.assertRaises(EOFError), forward("test-android", "/lab"):
            raise EOFError
        self.assertIn("--remove", adb.call_args.args[0])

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
