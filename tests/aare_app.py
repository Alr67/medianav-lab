#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Project AARE from an explicitly selected, disposable Android instance into CE."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager, suppress
from hashlib import sha256
from itertools import count
import os
from pathlib import Path
import select
import socket
import ssl
import subprocess
import sys
import tempfile
import threading

from aa_phone import certificate
from aausb import prepare_guest
from aoa_peer import FRAME_MAX, Phone, phone_guest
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


def project(vm, log, usb, path, attempt):
    with Phone(path=usb) as phone, socket.socket(socket.AF_UNIX) as app:
        start = log.stat().st_size
        rpc(vm, "device_add", **phone.device())
        # A stopped server closes the ADB socket immediately. Let CE see the plug first.
        wait_uart(log, b"LAB projection connecting\n", count=attempt, timeout=30, vm=vm)
        try:
            app.connect(path)
            received = relay(phone, app)
        except (ConnectionError, EOFError, TimeoutError):
            return "interrupted"
        finally:
            if vm.poll() is None:
                rpc(vm, "device_del", id="peer")
    if not received:
        return "offline"
    with log.open("rb") as uart:
        uart.seek(start)
        trace = uart.read()
    if b"LAB core service discovery" not in trace:
        return "unpaired"
    if b"LAB projection decoded first picture\n" not in trace:
        return "no_picture"
    return "projected"


def reconnect(vm):
    print("Press Enter to reconnect or close the CE window to finish.", flush=True)
    while vm.poll() is None:
        if select.select([sys.stdin], [], [], 0.2)[0]:
            return bool(sys.stdin.readline())
    return False


def sessions(vm, log, usb, path, fingerprint):
    paired = False
    for attempt in count(1):
        wait_uart(log, b"LAB AAU attach peer\n", count=attempt, timeout=45, vm=vm)
        result = project(vm, log, usb, path, attempt)
        if vm.poll() is not None:
            break
        if result == "offline":
            print("No reply. Reopen AARE and check that Head unit server is on.")
        elif result == "interrupted":
            print("AARE link interrupted. Check the head unit server.")
        elif result == "unpaired":
            print("AARE disconnected before service discovery.")
            if not paired:
                print(f"Only trust this test unit if AARE shows the matching prefix {fingerprint[:16]}.")
        elif result == "no_picture":
            print("AARE disconnected before CE decoded a picture.")
        else:
            print("AARE disconnected. If you chose Disconnect, reopen AARE first.")
        if result in ("projected", "no_picture"):
            paired = True
        if not reconnect(vm):
            break


def run(qemu, image, serial, directory):
    cert, key = certificate(directory, "unit")
    fingerprint = sha256(ssl.PEM_cert_to_DER_cert(cert.read_text())).hexdigest()
    kernel, disk, _ = prepare_guest(directory, image, "projection.exe", cert, key)
    command = board_command(qemu, kernel, disk, True, audio="sdl")
    print(f"Disposable CE head unit SHA-256 {fingerprint}", flush=True)
    log = directory / "uart.log"
    with (tempfile.TemporaryDirectory(prefix="aare-") as tmp, forward(serial, tmp) as path,
          phone_guest(command, directory, log) as (vm, usb), allow_window_close(vm, log, False)):
        sessions(vm, log, usb, path, fingerprint)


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
