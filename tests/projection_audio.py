#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Verify continuous phone audio across screen changes and cancellation at disconnect."""
import cmath
import json
import math
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from aa_phone import MEDIA, SPEECH, SYSTEM, Session, make_identity
from aausb import prepare_guest
from aoa_peer import Phone
from boot import expect_screen, insert_stick, rpc, tap, wait_ticks, wait_uart
from guest_io import pcm
from projection import pictures
from run import ROOT, board_command, install_exit_handlers


def queue_mix(session, frequencies):
    # 80 ms packets, with one frequency per stereo channel and per mono prompt.
    packets = []
    for channel, tones in zip((MEDIA, SPEECH, SYSTEM), (frequencies[:2], frequencies[2:3], frequencies[3:])):
        session.start_media(channel)
        rate = 48000 if channel == MEDIA else 16000
        samples = [round(6000 * math.sin(math.tau * hz * i / rate))
                   for i in range(rate * 80 // 1000) for hz in tones]
        packets.append((channel, struct.pack(f"<{len(samples)}h", *samples)))
    for _ in range(25):  # Two seconds per channel, below the 32-buffer limit including prefill.
        for channel, packet in packets:
            session.send_media(channel, packet)


def check_mix(frames, frequencies):
    # Each 20 ms window contains an integer number of cycles at every test frequency.
    for index, hz in enumerate(frequencies):
        basis = [cmath.exp(1j * math.tau * hz * i / 48000) for i in range(960)]
        for start in range(0, len(frames) - 959, 960):
            window = frames[start:start + 960]
            left, right = (sum(x * b for x, b in zip(side, basis)) / 480 for side in zip(*window))
            if index < 2:
                signal, error = (left, right) if index == 0 else (right, left)
            else:
                signal, error = left, left - right
            if abs(signal) < 600 or abs(error) > 200:
                raise RuntimeError(f"Missing or misrouted {hz} Hz signal at mix frame {start}")


def run(qemu, image, directory):
    context = make_identity(directory)
    kernel, disk, stick = prepare_guest(directory, image, "projection.exe",
                                       directory / "unit.pem", directory / "unit.key")
    wav, log = directory / "mix.wav", directory / "uart.log"
    command = board_command(qemu, kernel, disk, False, audio="wav,path=" + str(wav).replace(",", ",,"))
    screens = json.loads(subprocess.check_output(["node", "tests/compare.mjs", "--projection"]))
    frame, digest = pictures(directory)[0]
    cuts = []

    def position():
        # QEMU writes a 44-byte WAV header and four bytes per stereo frame.
        return (wav.stat().st_size - 44) // 4

    with (Phone() as first, Phone("replug") as second, log.open("wb") as stream,
          first.guest(command, directory, stream, second) as vm):
        for i, peer in enumerate((first, second)):
            wait_uart(log, b"LAB AAU attach peer\n", count=i + 1, timeout=45, vm=vm)
            rpc(vm, "device_add", **peer.device())
            session = Session(peer, context)
            session.connect()
            session.open_input()
            if not i:
                expect_screen(vm, directory, "dashboard", screens["home"])
                for step in screens["steps"]:
                    tap(vm, *step["tap"])
                expect_screen(vm, directory, "radio before playback", screens["radio"])
            session.start_video()
            session.send_video(frame)
            expect_screen(vm, directory, "projection", digest)
            if i:
                first_end = position()
            frequencies = (700, 1300, 400, 2300) if not i else (600, 1000, 250, 500)
            queue_mix(session, frequencies)
            wait_ticks(vm, 180)
            start = position()
            session.focus(False)
            expect_screen(vm, directory, "radio during playback", screens["steps"][-1]["sha256"])
            tap(vm, 536, 46)
            session.expect_focus(True, unsolicited=True)
            session.send_video(frame)
            expect_screen(vm, directory, "projection during playback", digest)
            wait_ticks(vm, 120)
            cut = position()
            cuts.append((start, cut, frequencies))
            if i:
                session.goodbye()
            rpc(vm, "device_del", id="peer")
            wait_uart(log, b"LAB projection session -2\n" if i else b"LAB projection disconnect 1167\n", vm=vm)
        wait_uart(log, b"LAB AAU attach stick\n", vm=vm)
        insert_stick(vm, stick)
        wait_uart(log, b"LAB projection OK\n", vm=vm)
        wait_ticks(vm, 300)
    samples = pcm(wav)
    if b"audio queue full" in log.read_bytes():
        raise RuntimeError("The guest dropped audio before the disconnect")
    for name, end, (start, cut, frequencies) in zip(("unplug", "goodbye"), (first_end, len(samples)), cuts):
        beginning = 0 if name == "unplug" else first_end
        if cut - start < 48000 // 5 or cut - beginning > 48000 * 18 // 10:
            raise RuntimeError(f"Expected a screen change with audio still queued before {name}")
        check_mix(samples[start:cut], frequencies)
        # Allow six 1024-frame blocks for DMA, WAV buffering and delivery of the request.
        if not 0 <= end - cut <= 6 * 1024:
            raise RuntimeError(f"Queued audio continued for {(end - cut) / 48:.1f} ms after {name}")
        print(f"Matched continuous mix and {(end - cut) / 48:.1f} ms of WAV output after {name}")
    # During the new stream's 200 ms prefill, skip the last unflushed block of the old one.
    if any(left or right for left, right in samples[first_end + 1024:first_end + 8192]):
        raise RuntimeError("Stale audio in the next connection's prefill")


if __name__ == "__main__":
    install_exit_handlers()
    with tempfile.TemporaryDirectory(prefix="projection-audio-", dir=ROOT / "build") as tmp:
        run(Path(sys.argv[1]), Path(sys.argv[2]), Path(tmp))
    print("PASS: stereo, speech and system audio across radio, unplug, reconnect and goodbye")
