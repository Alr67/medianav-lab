#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Project AARE from an explicitly selected, disposable Android instance into CE."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager, suppress
from hashlib import sha256
import os
from pathlib import Path
import socket
import ssl
import subprocess
import tempfile
import threading

from aa_phone import certificate
from aausb import prepare_guest
from aoa_peer import FRAME_MAX, Phone
from boot import rpc, wait_uart
from phone_demo import allow_window_close
from run import ROOT, board_command, install_exit_handlers


@contextmanager
def forward(serial, directory):
    def adb(*args):
        return subprocess.check_output(["adb", "-s", serial, *args], timeout=15,
                                       text=True, stderr=subprocess.PIPE).strip()

    if not serial or adb("get-state") != "device":
        raise RuntimeError("Select a connected Android test instance with AARE_DEVICE")
    path = str(Path(directory).resolve() / "phone")
    if len(os.fsencode(path)) >= 108:
        raise ValueError("Use a shorter TMPDIR for the ADB socket")
    local = "localfilesystem:" + path
    adb("forward", "--no-rebind", local, "localabstract:aare_hu")
    try:
        yield path
    finally:
        try:
            adb("forward", "--remove", local)
        except subprocess.CalledProcessError:
            # ADB removes the forward itself if the Android instance disappears.
            if f" {local} " in adb("forward", "--list"):
                raise


def relay(phone, app):
    """Translate just the USB fixture's length prefixes. AAP is a byte stream."""
    stopped = threading.Event()
    app.settimeout(20)

    def to_app():
        try:
            while not stopped.is_set():
                try:
                    frame = phone.recv_frame(timeout=0.2)
                except TimeoutError:
                    continue
                app.sendall(frame)
        except ConnectionError:
            if not stopped.is_set():
                raise
        finally:
            with suppress(OSError):
                app.shutdown(socket.SHUT_RD)  # Wake the reader if the CE window closes.

    with ThreadPoolExecutor(max_workers=1) as pool:
        sender = pool.submit(to_app)
        try:
            received = False
            while data := app.recv(FRAME_MAX):
                phone.send_frame(data)
                received = True
            return received
        finally:
            stopped.set()
            with suppress(OSError):
                app.shutdown(socket.SHUT_WR)  # A stalled writer must not delay exit.
            sender.result()


def needs_pairing(command, directory, path):
    log = directory / "uart.log"
    with (Phone() as phone, log.open("wb") as stream,
          phone.guest(command, directory, stream) as vm, allow_window_close(vm, log, False)):
        wait_uart(log, b"LAB AAU attach peer\n", timeout=45, vm=vm)
        with socket.socket(socket.AF_UNIX) as app:
            app.connect(path)
            rpc(vm, "device_add", **phone.device())
            if not relay(phone, app):
                raise RuntimeError("No reply. Start AARE's head unit server and disconnect other receivers.")
        rpc(vm, "device_del", id="peer")
        trace = log.read_bytes()
        if b"LAB core service discovery" not in trace:
            return True
        if b"LAB projection decoded first picture\n" not in trace:
            raise RuntimeError("AARE disconnected before CE decoded a picture")
        print("AARE disconnected.")
    return False


def run(qemu, image, serial, directory):
    cert, key = certificate(directory, "unit")
    fingerprint = sha256(ssl.PEM_cert_to_DER_cert(cert.read_text())).hexdigest()
    kernel, disk, _ = prepare_guest(directory, image, "projection.exe", cert, key)
    command = board_command(qemu, kernel, disk, True, audio="sdl")
    print(f"Disposable CE head unit SHA-256 {fingerprint}", flush=True)
    with tempfile.TemporaryDirectory(prefix="aare-") as tmp, forward(serial, tmp) as path:
        if needs_pairing(command, directory, path):
            print("AARE disconnected before service discovery.")
            print(f"Only trust this test unit if AARE shows the matching prefix {fingerprint[:16]}.")
            input("After confirming in AARE, press Enter to reconnect. Ctrl+C cancels. ")
            if needs_pairing(command, directory, path):
                raise RuntimeError("AARE disconnected again before service discovery")


if __name__ == "__main__":
    install_exit_handlers()
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("qemu", type=Path)
    parser.add_argument("image", type=Path)
    parser.add_argument("serial", help="explicit ADB serial of a disposable Android instance")
    args = parser.parse_args()
    try:
        with tempfile.TemporaryDirectory(prefix="aare-app-", dir=ROOT / "build") as tmp:
            run(args.qemu, args.image, args.serial, Path(tmp))
    except KeyboardInterrupt:
        raise SystemExit(130)
    except subprocess.CalledProcessError as error:
        raise SystemExit((error.stderr or str(error)).strip()) from error
    except (OSError, EOFError, RuntimeError, ValueError, subprocess.TimeoutExpired) as error:
        raise SystemExit(str(error) or "No confirmation received") from error
