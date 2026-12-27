#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Project AARE from an explicitly selected, disposable Android instance into CE."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager, suppress
from hashlib import sha256
import os
from pathlib import Path
import re
import socket
import ssl
import subprocess
import tempfile
import threading

from aa_phone import certificate
from aausb import prepare_guest
from aoa_peer import FRAME_MAX, Phone, phone_guest, usb_device
from boot import rpc, wait_uart
from phone_demo import allow_window_close
from run import ROOT, board_command, install_exit_handlers

# CE prints this after each accessory reset, just before it starts the protocol.
SESSION = b"LAB projection session start\n"
REFUSED = re.compile(rb"LAB RT pin rejected ([0-9a-f]{64})\n")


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
            try:
                while data := app.recv(FRAME_MAX):
                    phone.send_frame(data)
                    received = True
            except ConnectionResetError:
                if received:
                    raise  # Without any reply, this is ADB refusing an offline server.
            return received
        finally:
            stopped.set()
            with suppress(OSError):
                app.shutdown(socket.SHUT_WR)  # A stalled writer must not delay exit.
            sender.result()


def project(log, usb, path, start):
    try:
        with Phone(path=usb) as phone, socket.socket(socket.AF_UNIX) as app:
            # CE only sees a hangup after QEMU took its first OUT. Read it before ADB can fail.
            hello = phone.recv_frame(timeout=15)
            app.connect(path)
            with suppress(ConnectionError):  # An offline server may be gone; relay reports it.
                app.sendall(hello)
            received = relay(phone, app)
    except (ConnectionError, EOFError, TimeoutError):
        return "interrupted"
    if not received:
        return "offline"
    with log.open("rb") as uart:
        uart.seek(start)
        trace = uart.read().partition(SESSION)[0]
    if refused := REFUSED.search(trace):
        return "refused " + refused[1].decode()
    if b"LAB RT connected\n" not in trace:
        return "unpaired"
    if b"LAB projection decoded first picture\n" not in trace:
        return "no_picture"
    return "projected"


def sessions(vm, log, usb, path, fingerprint):
    wait_uart(log, b"LAB AAU attach peer\n", timeout=45, vm=vm)
    rpc(vm, "device_add", **usb_device())  # Stays plugged in for every session.
    paired = False
    start = 0
    while True:
        # A tap can retry even if the first USB negotiation never reached the relay.
        start = wait_uart(log, SESSION, start=start, timeout=None, vm=vm)
        result = project(log, usb, path, start)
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
        elif result.startswith("refused "):
            print(f"CE refused the phone certificate {result.split()[1]}. If it belongs to your test "
                  "instance, close CE and run again with this value in AARE_PIN.")
        elif result == "no_picture":
            print("AARE disconnected before CE decoded a picture.")
        else:
            print("AARE disconnected. If you chose Disconnect, reopen AARE first.")
        if result in ("projected", "no_picture"):
            paired = True
        print("Tap Relancer on CE to try again, or close the CE window to finish.", flush=True)


def run(qemu, image, serial, directory, pin):
    cert, key = certificate(directory, "unit")
    fingerprint = sha256(ssl.PEM_cert_to_DER_cert(cert.read_text())).hexdigest()
    phone_pin = directory / "phone.pin"
    phone_pin.write_bytes(pin)
    kernel, disk, _ = prepare_guest(directory, image, "rt/projection.exe", cert, key, phone_pin)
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
    parser.add_argument("pin", nargs="?", default="0" * 64,
                        help="SHA-256 of AARE's certificate, printed by CE when it refuses the phone")
    args = parser.parse_args()
    if not re.fullmatch("[0-9a-f]{64}", args.pin):
        parser.error("Expected 64 lowercase hexadecimal digits in AARE_PIN")
    try:
        with tempfile.TemporaryDirectory(prefix="aare-app-", dir=ROOT / "build") as tmp:
            run(args.qemu, args.image, args.serial, Path(tmp), bytes.fromhex(args.pin))
    except KeyboardInterrupt:
        raise SystemExit(130)
    except subprocess.CalledProcessError as error:
        raise SystemExit((error.stderr or str(error)).strip()) from error
    except (OSError, EOFError, RuntimeError, ValueError, subprocess.TimeoutExpired) as error:
        raise SystemExit(str(error) or "No confirmation received") from error
