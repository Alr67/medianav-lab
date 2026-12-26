# SPDX-License-Identifier: MIT
"""Open both video formats from the dashboard, remove USB and plug it back in."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

from boot import capture, expect_screen, guest, rpc, tap
from guest_io import sha256
from player import bars, check_audio, exercise_player, expect_motion, noise
from run import install_exit_handlers, regular_file

ATTACHED = b"[ULC_Launcher] USER_MSG wParam 4, lParam 1"
EXITED = b"LAB PLAYER EXIT 0\n"


def wait_uart(path, event, count):
    deadline = time.monotonic() + 15
    while time.monotonic() < deadline:
        log = path.read_bytes()
        if b"Exception '" in log or b"ShowErr is running" in log:
            raise RuntimeError("Guest exception while playing media")
        if log.count(event) >= count:
            return
        time.sleep(0.1)
    raise TimeoutError(f"Missing guest event {event!r} #{count}")


def watch_to_end(vm, directory, menu):
    # A running audio clock can still leave the video stuck after resume.
    changed = time.monotonic()
    deadline = changed + 45
    seen = set()
    while time.monotonic() < deadline:
        time.sleep(0.1)
        frame = capture(vm, directory)
        if bars(frame):
            patch = noise(frame)
            if patch not in seen:
                changed = time.monotonic()
                seen.add(patch)
        elif hashlib.sha256(frame).hexdigest() == menu:
            if len(seen) < 10:
                raise RuntimeError("Too few distinct video frames before automatic return")
            print(f"Matched automatic return after {len(seen)} distinct video frames", flush=True)
            return
        if time.monotonic() - changed > 3:
            raise TimeoutError("AVI video stopped advancing after resume")
    raise TimeoutError("AVI did not finish")


def exercise(vm, directory, stick, log):
    screens = json.loads(subprocess.check_output(["node", "tests/compare.mjs", "--media"]))
    expect_screen(vm, directory, "dashboard with player", screens["home"], timeout=30)
    wait_uart(log, ATTACHED, 1)
    tap(vm, 450, 430)
    expect_screen(vm, directory, "media tab", screens["avi"])
    for number, (kind, unplug) in enumerate(
            [("avi", False), ("mkv", False), ("avi", True), ("mkv", True)], 1):
        tap(vm, 580 if kind == "avi" else 700, 300)
        expect_screen(vm, directory, kind, screens[kind])
        tap(vm, 115, 300)
        if unplug:
            expect_motion(vm, directory)
            rpc(vm, "device_del", id="lab-usb")
        else:
            exercise_player(vm, directory, close=kind != "avi")
            if kind == "avi":
                watch_to_end(vm, directory, screens[kind])
        wait_uart(log, EXITED, number)
        expect_screen(vm, directory, "return to media", screens[kind])
        if unplug:
            tap(vm, 115, 300)
            expect_screen(vm, directory, "missing video", screens[kind + "-missing"])
            if kind == "avi":
                rpc(vm, "blockdev-add", **{
                    "driver": "raw", "node-name": "reinserted", "read-only": True,
                    "file": {"driver": "file", "filename": str(stick)},
                })
                rpc(vm, "device_add", driver="usb-storage", drive="reinserted",
                    removable=True, bus="usb-bus.0", port="1", id="lab-usb")
                wait_uart(log, ATTACHED, 2)
    tap(vm, 100, 430)
    expect_screen(vm, directory, "home after USB removal", screens["home"])


def main(args):
    stick = regular_file(args.stick)
    before = sha256(stick)
    with tempfile.TemporaryDirectory(dir="build") as root:
        directory = Path(root).resolve()
        log = directory / "uart.log"
        sound = directory / "sound.wav"
        audio = "wav,path=" + str(sound).replace(",", ",,")
        if args.sdl:
            os.environ["SDL_AUDIODRIVER"] = "dummy"
            audio = "sdl"
        with log.open("wb") as stream:
            try:
                with guest(args.qemu, args.image, directory, desktop=False, stick=stick,
                           player=args.player, audio=audio, log=stream) as vm:
                    exercise(vm, directory, stick, log)
                if not args.sdl:
                    check_audio(sound)
            except Exception:
                print(log.read_bytes()[-2000:].decode(errors="replace"), file=sys.stderr)
                raise
        if sha256(stick) != before:
            raise RuntimeError("The read-only USB image changed")
        print("PASS: dashboard playback, four clean exits, USB removal and reinsertion")


if __name__ == "__main__":
    install_exit_handlers()
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("qemu", "image", "player", "stick"):
        parser.add_argument(name, type=Path)
    parser.add_argument("--sdl", action="store_true", help="use SDL dummy audio instead of WAV")
    main(parser.parse_args())
