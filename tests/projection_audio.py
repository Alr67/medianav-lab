#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Verify phone volume, continuous playback across screens and cancellation at disconnect."""
import cmath
import json
import math
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from aa_phone import MEDIA, MIC, SPEECH, SYSTEM, Session, fields, make_identity
from aausb import prepare_guest
from aoa_peer import Phone
from boot import expect_screen, insert_stick, rpc, tap, wait_ticks, wait_uart
from guest_io import pcm
from projection import pictures, stall_microphone
from run import ROOT, board_command, install_exit_handlers


def queue_mix(session, frequencies, *, speech_first=False):
    # 80 ms packets, with one frequency per stereo channel and per mono prompt.
    packets = []
    for channel, tones in zip((MEDIA, SPEECH, SYSTEM), (frequencies[:2], frequencies[2:3], frequencies[3:])):
        session.start_media(channel)
        rate = 48000 if channel == MEDIA else 16000
        samples = [round(6000 * math.sin(math.tau * hz * i / rate))
                   for i in range(rate * 80 // 1000) for hz in tones]
        packets.append((channel, struct.pack(f"<{len(samples)}h", *samples)))
    if speech_first:
        packets[0], packets[1] = packets[1], packets[0]  # Exercise the early media open.
    for _ in range(25):  # Two seconds per channel, below the 32-buffer limit including prefill.
        for channel, packet in packets:
            session.send_media(channel, packet)


def check_mix(frames, frequencies, gain=0.631):
    if len(frames) < 3 * 960:
        raise RuntimeError("Too few frames to measure the mix")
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
            # At full gain, 6000 input units measure 1127..1198 after CE mixing and resampling.
            if not 1090 * gain <= abs(signal) <= 1230 * gain or abs(error) > 20 * gain:
                raise RuntimeError(f"Unexpected {hz} Hz level at frame {start}: {abs(signal):.1f}, "
                                   f"routing error {abs(error):.1f}, expected gain {gain}")


def check_prompts(qemu, image, directory):
    """Keep 48 kHz media running while the two mono channels drain and restart."""
    context = make_identity(directory)
    kernel, disk, _ = prepare_guest(directory, image, "projection.exe",
                                    directory / "unit.pem", directory / "unit.key")
    wav, log = directory / "prompts.wav", directory / "uart.log"
    command = board_command(qemu, kernel, disk, False, audio="wav,path=" + str(wav).replace(",", ",,"))
    levels = (6000, -6000, -3000, 3000)
    with Phone() as phone, log.open("wb") as stream, phone.guest(command, directory, stream) as vm:
        wait_uart(log, b"LAB AAU attach peer\n", timeout=45, vm=vm)
        rpc(vm, "device_add", **phone.device())
        session = Session(phone, context)
        session.connect()
        for ch in (MEDIA, SPEECH, SYSTEM):
            session.start_media(ch)
        for _ in range(25):
            session.send_media(MEDIA, bytes(15360))  # Two seconds of silence.
        for ch, level in zip((SPEECH, SYSTEM) * 2, levels):
            session.send_media(ch, struct.pack("<h", level) * 1280)
            wait_ticks(vm, 428)
        wait_ticks(vm, 640)
        session.goodbye()
        wait_uart(log, b"LAB projection session -2\n", vm=vm)
    samples = pcm(wav)
    # Two seconds of media and the initial 200 ms prefill at 48 kHz.
    if len(samples) < 48 * 2200 - 10 or any(left != right for left, right in samples):
        raise RuntimeError("Missing or unequal prompt output")
    pos = 0
    for level in levels:
        start = next((i for i in range(pos, len(samples)) if samples[i][0]), len(samples))
        end = next((i for i in range(start, len(samples)) if not samples[i][0]), len(samples))
        # Check the whole gap. Two samples from the last prompt used to precede the next one.
        if (start - pos < 4800 or abs(end - start - 3840) > 3 or
                any(abs(left - 0.126 * level) > 3 for left, _ in samples[start + 3:end - 3])):
            raise RuntimeError(f"Unexpected prompt at frame {start}, length {end - start}")
        pos = end
    if any(left for left, _ in samples[pos:]):
        raise RuntimeError("Unexpected output after the last prompt")


def run(qemu, image, directory, *, volume=False):
    context = make_identity(directory)
    kernel, disk, stick = prepare_guest(directory, image, "projection.exe",
                                       directory / "unit.pem", directory / "unit.key")
    wav, log = directory / "mix.wav", directory / "uart.log"
    command = board_command(qemu, kernel, disk, False, audio="wav,path=" + str(wav).replace(",", ",,"),
                            mic_tone=volume)
    screens = json.loads(subprocess.check_output(["node", "tests/compare.mjs", "--projection"]))
    frame, digest = pictures(directory)[0]
    cuts = []

    def position():
        # QEMU writes a 44-byte WAV header and four bytes per stereo frame.
        return (wav.stat().st_size - 44) // 4

    def change_volume(session, frequencies, reconnected):
        session.focus(False)
        if not reconnected:
            expect_screen(vm, directory, "radio", screens["steps"][-1]["sha256"])
            for _ in range(3):
                tap(vm, 588, 300)
            session.open_channel(MIC)
            queue_mix(session, frequencies, speech_first=True)
            session.send(MIC, 0x8005, b"\x08\x01")
            if fields(session.expect(MIC, 0x8006)).get(1) != 0:
                raise RuntimeError("The head unit could not open the microphone")
            stall_microphone(vm, log)
            start = position()
            tap(vm, 702, 195)
            expect_screen(vm, directory, "mute during USB stall", screens["muted"], timeout=1.5)
            wait_ticks(vm, 170)
            if b"LAB projection disconnect" in log.read_bytes():
                raise RuntimeError("The phone disconnected before mute")
        else:
            expect_screen(vm, directory, "still muted after reconnect", screens["muted"])
            queue_mix(session, frequencies)
            wait_ticks(vm, 300)
            start = position()
            tap(vm, 702, 195)
            wait_ticks(vm, 300)
        return start

    with (Phone(small_buffer=volume) as first, Phone("replug") as second, log.open("wb") as stream,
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
            if volume:
                start = change_volume(session, frequencies, i == 1)
            else:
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
            cuts.append((start, position(), frequencies))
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
    if volume:
        (lowering, muted, before), (raising, restored, after) = cuts
        if not (lowering + 14000 <= muted <= first_end < 96000 and
                first_end + 18000 <= raising < restored < first_end + 96000):
            raise RuntimeError("Volume changes must happen during queued playback")
        check_mix(samples[lowering - 4800:lowering], before, 0.178)  # Level 3
        # Allow ten DMA blocks for touch sampling, CE mixing and the buffered WAV writer.
        if any(left or right for left, right in samples[lowering + 10 * 1024:raising]):
            raise RuntimeError("Phone audio leaked during mute or reconnect")
        check_mix(samples[restored - 4800:restored], after, 0.178)  # Level 3
        print("PASS: live volume, mute while USB is stalled, silent reconnect and restored mix")
        return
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
    with tempfile.TemporaryDirectory(prefix="projection-prompts-", dir=ROOT / "build") as tmp:
        check_prompts(Path(sys.argv[1]), Path(sys.argv[2]), Path(tmp))
    print("PASS: separated speech and system prompts with silent gaps")
    with tempfile.TemporaryDirectory(prefix="projection-audio-", dir=ROOT / "build") as tmp:
        run(Path(sys.argv[1]), Path(sys.argv[2]), Path(tmp))
    print("PASS: stereo, speech and system audio across radio, unplug, reconnect and goodbye")
    with tempfile.TemporaryDirectory(prefix="projection-volume-", dir=ROOT / "build") as tmp:
        run(Path(sys.argv[1]), Path(sys.argv[2]), Path(tmp), volume=True)
