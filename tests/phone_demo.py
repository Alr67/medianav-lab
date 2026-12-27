#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Project four large, tappable phone screens through the emulated USB connection."""
import argparse
from contextlib import contextmanager
from pathlib import Path
import re
import select
import struct
import subprocess
import tempfile
import time

from aa_phone import CONTROL, INPUT, SPEECH, Session, decode_touch, make_identity
from aausb import prepare_guest
from aoa_peer import Phone
from boot import capture, insert_stick, rpc, tap, wait_ticks, wait_uart
from guest_io import check_speech
from run import ROOT, board_command, install_exit_handlers

BUILD = ROOT / "build"


@contextmanager
def allow_window_close(vm, check):
    try:
        yield
    except (ConnectionError, EOFError):
        # SDL can close the socket just before QEMU finishes exiting.
        if not check:
            try:
                if vm.wait(timeout=2) == 0:
                    return
            except subprocess.TimeoutExpired:
                pass
        raise


def buttons(x, y):
    if 360 <= y < 448:
        if 30 <= x < 382:
            return "sound"
        if 410 <= x < 770:
            return "exit"
    return None


class DemoPhone(Session):
    pressed = choice = None

    def recv(self):
        # A tap can arrive while we wait for the guest to acknowledge a frame.
        while True:
            message = super().recv()
            if message[:3] != (INPUT, False, 0x8001):
                return message
            action, x, y = decode_touch(message[3])
            if action == 0:
                self.pressed = buttons(x, y)
            elif action == 1:
                if self.pressed is not None and buttons(x, y) == self.pressed:
                    self.choice = self.pressed
                self.pressed = None

    def wait_button(self, check):
        deadline = time.monotonic() + 8
        while self.choice is None:
            if check and time.monotonic() > deadline:
                raise TimeoutError("The simulated phone did not receive the tap")
            select.select([self.peer.socket], [], [], 0.4)
            self.send(CONTROL, 11, b"\x08\x01")
            self.expect(CONTROL, 12)
        choice, self.choice = self.choice, None
        return choice


def check_screen(vm, directory, index):
    # The button and the taller waveform bar distinguish all four screens.
    accent = (99, 233, 195) if index >= 2 else (145, 193, 255)
    bar = (99, 233, 195) if index % 2 else (11, 20, 32)
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        ppm = capture(vm, directory)
        pixels = ppm.removeprefix(b"P6\n800 480\n255\n")

        def near(x, y, color):
            start = (800 * y + x) * 3
            return all(abs(pixels[start + i] - c) <= 16 for i, c in enumerate(color))

        if len(pixels) == 800 * 480 * 3 and near(50, 405, accent) and near(643, 180, bar):
            path = BUILD / "screenshots" / f"phone-{index}.ppm"
            path.parent.mkdir(exist_ok=True)
            path.write_bytes(ppm)
            print(f"Matched projected screen {index}", flush=True)
            return
        time.sleep(0.1)
    raise RuntimeError(f"Missing phone screen {index}")


def run(qemu, image, directory, display, check):
    data = (BUILD / "phone.h264").read_bytes()
    offsets = [m.start() for m in re.finditer(rb"\x00\x00\x00?\x01\x09", data)] + [len(data)]
    frames = [data[i:j] for i, j in zip(offsets, offsets[1:])]
    if len(frames) != 4 or any(not 16384 < len(frame) < 512 * 1024 - 10 for frame in frames):
        raise ValueError("Expected four multi-frame H.264 pictures")
    context = make_identity(directory)
    kernel, disk, stick = prepare_guest(directory, image, "projection.exe",
                                       directory / "unit.pem", directory / "unit.key")
    log = directory / "uart.log"
    wav = directory / "sound.wav"
    audio = "sdl" if display else "wav,path=" + str(wav).replace(",", ",,")
    command = board_command(qemu, kernel, disk, display, audio=audio)
    with (Phone() as first, Phone("replug") as second, log.open("wb") as stream,
          first.guest(command, directory, stream, second) as vm, allow_window_close(vm, check)):
        for i, phone in enumerate((first, second)):
            wait_uart(log, b"LAB AAU attach peer\n", count=i + 1, timeout=45, vm=vm)
            rpc(vm, "device_add", **phone.device())
            session = DemoPhone(phone, context)
            session.connect()
            session.open_input()
            session.start_media(SPEECH)
            session.start_video()
            session.send_video(frames[2 * i])
            if check:
                check_screen(vm, directory, 2 * i)
                tap(vm, 200, 400)
            played = False
            while session.wait_button(check) == "sound":
                session.send_media(SPEECH, struct.pack("<40h", *([4096] * 20 + [-4096] * 20)) * 200)
                session.send_video(frames[2 * i + 1])
                if check:
                    if played:
                        raise RuntimeError("The exit button replayed the sound")
                    check_screen(vm, directory, 2 * i + 1)
                    wait_ticks(vm, 900)
                    tap(vm, 600, 400)
                    played = True
            if check and not played:
                raise RuntimeError("The sound button exited the projection")
            if i:
                session.goodbye()
            rpc(vm, "device_del", id="peer")
            wait_uart(log, b"LAB projection session -2\n" if i else b"LAB projection disconnect 1167\n", vm=vm)
        wait_uart(log, b"LAB AAU attach stick\n", vm=vm)
        insert_stick(vm, stick)
        wait_uart(log, b"LAB projection OK\n", vm=vm)
        if not check:
            print("Close the QEMU window to finish.", flush=True)
            vm.wait()
    if not display:
        check_speech(wav, count=2)
    if check:
        print("PASS: four projected screens, both buttons, reconnect and USB handback")


if __name__ == "__main__":
    install_exit_handlers()
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("qemu", type=Path)
    parser.add_argument("image", type=Path)
    parser.add_argument("--display", action="store_true", help="use SDL for the screen and sound")
    parser.add_argument("--check", action="store_true", help="tap controls and verify the resulting screens")
    args = parser.parse_args()
    if not (args.display or args.check):
        parser.error("Use --display to interact or --check for automated taps")
    with tempfile.TemporaryDirectory(prefix="phone-demo-", dir=BUILD) as tmp:
        run(args.qemu, args.image, Path(tmp), args.display, args.check)
