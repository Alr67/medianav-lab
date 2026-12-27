#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Project tappable phone screens through the emulated USB connection."""
import argparse
from contextlib import contextmanager
from pathlib import Path
import re
import select
import struct
import subprocess
import tempfile
import threading
import time

from aa_phone import (INPUT, MEDIA, MIC, NAVIGATION, PHONE_KEYS, PLAYBACK, SPEECH, Session,
                      decode_key, decode_touch, fields)
from aausb import finish_projection, prepare_phone
from aoa_peer import Phone, phone_guest, usb_device
from boot import capture, rpc, tap, wait_ticks, wait_uart
from guest_io import check_bursts
from projection import check_audio_link
from run import ROOT, board_command, install_exit_handlers

BUILD = ROOT / "build"
FEEDBACK = {88: 300, 85: 500, 87: 750}


@contextmanager
def allow_window_close(vm, log, check):
    if check:
        yield
        return
    stop = threading.Event()

    def watch_quit():
        # A dashboard exit leaves CE running while the phone waits on USB.
        marker = b"LAB projection quit\n"
        with log.open("rb") as uart:
            tail = b""
            while not stop.wait(0.1):
                tail = tail[-len(marker):] + uart.read()
                if marker in tail:
                    vm.terminate()
                    return

    watcher = threading.Thread(target=watch_quit)
    watcher.start()
    try:
        yield
    except (ConnectionError, EOFError):
        # SDL can close the socket just before QEMU finishes exiting.
        try:
            if vm.wait(timeout=2) == 0:
                return
        except subprocess.TimeoutExpired:
            pass
        raise
    finally:
        stop.set()
        watcher.join()


def buttons(x, y, navigating):
    if 30 <= x < 245 and 19 <= y < 73:
        return "dashboard"
    if not navigating and 262 <= x < 498 and 19 <= y < 73:
        return "unplug"
    if 360 <= y < 448:
        if navigating:
            return "back" if 30 <= x < 770 else None
        if 30 <= x < 382:
            return "sound"
        if 410 <= x < 770:
            return "end"
    return None


class DemoPhone(Session):
    pressed = choice = held_key = None
    pending_tones = 0
    playing = False
    navigating = False
    mic_session = None

    def microphone(self, opened):
        if not opened:
            self.mic_session = None
        super().microphone(opened)
        if self.rt and opened:
            self.mic_session = fields(self.expect(MIC, 0x8001))[1]

    def phone_key(self, report):
        code, down = decode_key(report)
        if down and self.held_key is None:
            self.held_key = code
            return
        if down or self.held_key != code:
            raise RuntimeError("Unpaired phone key")
        self.held_key = None
        if code == NAVIGATION:
            self.navigating = True
            print("Phone received the navigation key", flush=True)
            return
        self.playing = not self.playing if code == 85 else True
        self.send(PLAYBACK, 0x8001, b"\x08\x02" if self.playing else b"\x08\x03")
        # Return a short stereo test signal from the phone for each completed command.
        half = 24000 // FEEDBACK[code]
        cycle = struct.pack(f"<{4 * half}h", *([2048] * (2 * half) + [-2048] * (2 * half)))
        pcm = cycle * (3840 // (2 * half))
        self.send(MEDIA, 0, struct.pack(">Q", time.monotonic_ns() // 1000) + pcm)
        self.pending_tones += 1
        print(f"Phone received key {code}, returning {FEEDBACK[code]} Hz", flush=True)

    def recv(self):
        # A tap can arrive while we wait for the guest to acknowledge a frame.
        while True:
            message = super().recv()
            # A focus change can arrive before feedback is acknowledged.
            if self.pending_tones and message[:3] == (MEDIA, False, 0x8004):
                self.check_ack(MEDIA, message[3])
                self.pending_tones -= 1
                continue
            if self.rt and message[:3] == (MIC, False, 0) and self.mic_session:
                self.send(MIC, 0x8004, bytes((8, self.mic_session, 16, 1)))
            if message[:3] != (INPUT, False, 0x8001):
                return message
            if 4 in fields(message[3]):
                self.phone_key(message[3])
                continue
            action, x, y = decode_touch(message[3])
            if action == 0:
                self.pressed = buttons(x, y, self.navigating)
            elif action == 1:
                if self.pressed is not None and buttons(x, y, self.navigating) == self.pressed:
                    self.choice = self.pressed
                self.pressed = None

    def wait_button(self, check):
        deadline = time.monotonic() + 8
        while self.choice is None:
            if check and time.monotonic() > deadline:
                raise TimeoutError("The simulated phone did not receive the tap")
            select.select([self.peer.socket], [], [], 0.4)
            self.ping()
        choice, self.choice = self.choice, None
        return choice


def check_screen(vm, directory, index):
    if index == 4:
        samples = [(580, 213, (99, 233, 195)), (611, 233, (11, 20, 32)), (50, 405, (44, 64, 86))]
    elif index == "home":
        # The Android Auto shortcut, Navigation button and arrow on the native Home tab.
        samples = [(445, 46, (111, 240, 204)), (245, 292, (32, 52, 65)), (397, 307, (245, 249, 250))]
    elif index == "radio":
        # The Android Auto shortcut and the selected FM 103.2 button.
        samples = [(445, 46, (111, 240, 204)), (344, 307, (111, 240, 204))]
    elif index == "ended":
        # The inactive link, relaunch button, selected preset and speaker instead of mute.
        samples = [(211, 62, (172, 194, 203)), (445, 46, (111, 240, 204)),
                   (344, 307, (111, 240, 204)), (744, 190, (37, 70, 72))]
    elif index in ("stopped", "playing", "paused"):
        # A distinct letter in each status and the enabled play/pause button.
        x, y = {"stopped": (216, 224), "playing": (263, 223), "paused": (260, 224)}[index]
        samples = [(x, y, (111, 240, 204)), (190, 307, (111, 240, 204)), (418, 410, (37, 70, 72))]
    else:
        # The button and the taller waveform bar distinguish the four audio screens.
        accent = (99, 233, 195) if index >= 2 else (145, 193, 255)
        bar = (99, 233, 195) if index % 2 else (11, 20, 32)
        samples = [(50, 405, accent), (643, 180, bar)]
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        ppm = capture(vm, directory)
        pixels = ppm.removeprefix(b"P6\n800 480\n255\n")

        def near(x, y, color):
            start = (800 * y + x) * 3
            return all(abs(pixels[start + i] - c) <= 16 for i, c in enumerate(color))

        if len(pixels) == 800 * 480 * 3 and all(near(*sample) for sample in samples):
            path = BUILD / "screenshots" / f"phone-{index}.ppm"
            path.parent.mkdir(exist_ok=True)
            path.write_bytes(ppm)
            print(f"Matched screen {index}", flush=True)
            return
        time.sleep(0.1)
    raise RuntimeError(f"Missing phone screen {index}")


def run(qemu, image, directory, display, check, rt=False):
    data = (BUILD / "phone.h264").read_bytes()
    offsets = [m.start() for m in re.finditer(rb"\x00\x00\x00?\x01\x09", data)] + [len(data)]
    frames = [data[i:j] for i, j in zip(offsets, offsets[1:])]
    if len(frames) != 5 or any(not 16384 < len(frame) < 512 * 1024 - 10 for frame in frames):
        raise ValueError("Expected five multi-frame H.264 pictures")
    context, kernel, disk, stick = prepare_phone(directory, image, rt)
    log = directory / "uart.log"
    wav = directory / "sound.wav"
    audio = "sdl" if display else "wav,path=" + str(wav).replace(",", ",,")
    command = board_command(qemu, kernel, disk, display, audio=audio, mic_tone=True)
    sessions = plugs = start = 0
    attach = True
    with phone_guest(command, directory, log) as (vm, sock), allow_window_close(vm, log, check):
        while True:
            if attach:
                plugs += 1
                wait_uart(log, b"LAB AAU attach peer\n", count=plugs, timeout=45, vm=vm)
                rpc(vm, "device_add", **usb_device())
            start = wait_uart(log, b"LAB projection session start\n", start=start,
                              timeout=45 if check else None, vm=vm)
            picture = 2 if sessions else 0
            with Phone(path=sock) as phone:
                session = DemoPhone(phone, context, rt=rt)
                session.connect()
                session.open_input(PHONE_KEYS)
                session.open_channel(PLAYBACK)
                session.send(PLAYBACK, 0x8001, b"\x08\x01")  # Start stopped on each connection.
                session.start_media(SPEECH)
                session.start_media(MEDIA)
                session.open_channel(MIC)
                session.start_video()
                session.send_video(frames[picture])
                if check:
                    check_screen(vm, directory, picture)
                    tap(vm, 200, 400)
                completed = 0
                resumed = False
                while (choice := session.wait_button(check)) not in ("end", "unplug"):
                    if choice == "dashboard":
                        if check and (completed != 2 or resumed):
                            raise RuntimeError("Unexpected dashboard request")
                        session.focus(False)
                        if check:
                            wait_ticks(vm, 200)
                            tap(vm, 136, 46)  # A repeated tap must leave the dashboard open.
                            tap(vm, 300, 430)
                            tap(vm, 400, 300)
                            check_screen(vm, directory, "radio")
                            tap(vm, 460, 430)
                            check_screen(vm, directory, "stopped")
                            for x, state in ((108, "playing"), (264, "paused"), (420, "playing")):
                                tap(vm, x, 308)
                                session.ping()
                                wait_ticks(vm, 440)
                                check_screen(vm, directory, state)
                            tap(vm, 300, 430)
                            check_screen(vm, directory, "radio")
                            if sessions:
                                tap(vm, 536, 46)
                            else:
                                tap(vm, 100, 430)
                                check_screen(vm, directory, "home")
                                tap(vm, 328, 306)
                        session.expect_focus(True, unsolicited=True, interactive=not check)
                        if check and session.navigating != (sessions == 0):
                            raise RuntimeError("Unexpected navigation key state on resume")
                        resumed = True
                    elif choice == "back":
                        session.navigating = False
                    else:
                        if check and completed >= 2:
                            raise RuntimeError("Unexpected sound request")
                        if completed:
                            session.send_video(frames[picture])  # Clear the previous result on a repeat.
                            if check:
                                check_screen(vm, directory, picture)
                        closed = b"LAB projection microphone closed\n"
                        count = log.read_bytes().count(closed)
                        check_audio_link(session)
                        session.microphone(False)
                        wait_uart(log, closed, count=count + 1, vm=vm)
                        session.ping()  # No microphone packets after close.
                        completed += 1
                    index = 4 if session.navigating else picture + (completed > 0)
                    session.send_video(frames[index])
                    if check:
                        check_screen(vm, directory, index)
                        if session.navigating:
                            tap(vm, 400, 400)
                        elif resumed:
                            tap(vm, *((380, 46) if sessions < 2 else (600, 400)))
                        elif completed == 1:
                            tap(vm, 200, 400)  # Reopen the microphone on the same connection.
                        else:
                            tap(vm, 136, 46)
                if check and not resumed:
                    raise RuntimeError("The phone exited before the return from the dashboard")
                attach = choice == "unplug"
                if check and attach != (sessions < 2):
                    raise RuntimeError(f"Unexpected end of session {sessions + 1}: {choice}")
                sessions += 1
                if attach:
                    rpc(vm, "device_del", id="peer")
                    wait_uart(log, session.detached, count=plugs, vm=vm)
                else:
                    session.goodbye()
                    wait_uart(log, session.closed, count=sessions - plugs + 1, vm=vm)
            if check and not attach:
                check_screen(vm, directory, "ended")
                if sessions == 4:
                    break
                tap(vm, 536, 46)
                tap(vm, 536, 46)  # Only the first tap can arm the retry.
        rpc(vm, "device_del", id="peer")
        finish_projection(vm, log, stick, plugs)
        tap(vm, 714, 46)
        wait_uart(log, b"LAB projection released\n", vm=vm)
        wait_uart(log, b"LAB projection quit\n", vm=vm)
    if not display:
        check_bursts(wav, [(400, 500), (400, 500), (300, 80), (500, 80), (750, 80)] * sessions)
    if check:
        print("PASS: five projected screens, synthetic microphone, navigation, radio, media keys, "
              f"{plugs - 1} cable reconnects, {sessions - plugs} dashboard relaunch and USB handback")


if __name__ == "__main__":
    install_exit_handlers()
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("qemu", type=Path)
    parser.add_argument("image", type=Path)
    parser.add_argument("--display", action="store_true", help="use SDL for the screen and sound")
    parser.add_argument("--check", action="store_true", help="tap controls and verify the resulting screens")
    parser.add_argument("--rt", action="store_true", help="use the RT receiver and Windows CE transport")
    args = parser.parse_args()
    if not (args.display or args.check):
        parser.error("Use --display to interact or --check for automated taps")
    with tempfile.TemporaryDirectory(prefix="phone-demo-", dir=BUILD) as tmp:
        run(args.qemu, args.image, Path(tmp), args.display, args.check, args.rt)
