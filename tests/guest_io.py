#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Boot CE with a synthetic eMMC and check storage, serial GPS or audio."""

import hashlib
import os
from pathlib import Path
import re
import select
import shutil
import subprocess
import struct
import sys
import tempfile
import time
import wave

import emmc
from run import ROOT, board_command, install_exit_handlers, load_kernel, make_demo

TIMEOUT = 60


def sha256(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        while chunk := stream.read(1 << 20):
            digest.update(chunk)
    return digest.hexdigest()


def wait_for_pass(vm, label):
    marker = b"LAB " + label.encode("ascii") + b" "
    log = bytearray()
    deadline = time.monotonic() + TIMEOUT
    while (remaining := deadline - time.monotonic()) > 0:
        if not select.select([vm.stdout], [], [], remaining)[0]:
            continue
        data = os.read(vm.stdout.fileno(), 4096)
        if not data:
            break
        log = log[-2000:] + data
        result = re.search(marker + rb"(OK|FAIL[^\n]*)\n", log)
        if result:
            if result[1] == b"OK":
                return
            break
    tail = bytes(log[-2000:]).decode(errors="replace")
    raise RuntimeError(f"Guest did not report LAB {label} OK. Last output:\n{tail}")


def pcm(path):
    with wave.open(str(path), "rb") as wav:
        if (wav.getframerate(), wav.getnchannels(), wav.getsampwidth()) != (48000, 2, 2):
            raise RuntimeError("Expected 48 kHz stereo S16LE output")
        return list(struct.iter_unpack("<hh", wav.readframes(wav.getnframes())))


def check_tones(path):
    samples = pcm(path)
    rates = (48000, 8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100)
    # Each resampler can retain a partial frame at the end of a stream.
    if not 24000 * len(rates) - 60 <= len(samples) <= 24000 * len(rates):
        raise RuntimeError(f"Expected about 216,000 stereo frames, got {len(samples)}")
    for i, (left, right) in enumerate(samples[:24000]):
        if (not left or not right or (left > 0) != (i % 48 < 24)
                or (right > 0) != (i % 96 < 48)):
            raise RuntimeError(f"Unexpected stereo waveform at frame {i}")
    for index, rate in enumerate(rates[1:], 1):
        # Count sign changes over the middle 400 ms, away from rate switches.
        start = index * 24000 + 2400
        left, right = zip(*samples[start:start + 19200])
        if rate <= 16000 and left != right:
            raise RuntimeError(f"Unequal channels from {rate} Hz mono input")
        for channel, expected in ((left, 800), (right, 800 if rate <= 16000 else 400)):
            edges = sum((a > 0) != (b > 0) for a, b in zip(channel, channel[1:]))
            if abs(edges - expected) > 2:
                raise RuntimeError(f"Wrong pitch at {rate} Hz, got {edges} edges, expected {expected}")


def check_speech(path, count=1):
    check_bursts(path, [(400, 500)] * count)


def check_bursts(path, bursts):
    frames = pcm(path)
    if any(left != right for left, right in frames):
        raise RuntimeError("Expected the same signal on both channels")
    # The upstream audio module queues 200 ms of silence before the first buffer.
    expected = sum((200 + ms) * 48 for _, ms in bursts)
    if abs(len(frames) - expected) > 8 * len(bursts):
        raise RuntimeError(f"Expected {expected} frames for {len(bursts)} bursts, got {len(frames)}")
    begin = 0
    for hz, ms in bursts:
        start = next((i for i in range(begin, len(frames)) if frames[i][0]), len(frames))
        if abs(start - begin - 9600) > 8 * len(bursts):
            raise RuntimeError(f"Unexpected burst timing at frame {start} of {len(frames)}")
        tone = frames[start:start + ms * 48]
        edges = sum((a[0] > 0) != (b[0] > 0) for a, b in zip(tone, tone[1:]))
        if abs(edges - 2 * hz * ms / 1000) > 2:
            raise RuntimeError(f"Expected {hz} Hz, got {edges} edges in {ms} ms")
        begin += (200 + ms) * 48


def check_recovery(sound):
    frames = pcm(sound)
    start = next((i for i, frame in enumerate(frames) if any(frame)), len(frames))
    data = frames[start:start + 70 * 960]
    if start < 9600 or len(data) != 70 * 960 or any(l or r for l, r in frames[start + len(data):]):
        raise RuntimeError("Expected 200 ms of silence followed by 70 complete packets")
    # Each 20 ms packet increases the input magnitude by 256 on both channels.
    step = data[-1][0] / 70
    for i, (left, right) in enumerate(data):
        level = step * (i // 960 + 1)
        if step < 25 or abs(left - level) > 2 or abs(right + level) > 2:
            raise RuntimeError(f"Incorrect recovery audio at frame {i}: {left}, {right}")


def check_duplex(sound, playback):
    # Device 0: 24,000 frames whose level steps every 1,024, scaled by one CE gain.
    frames = pcm(sound)
    if len(frames) < 24000 or any(frame != (0, 0) for frame in frames[24000:]):
        raise RuntimeError(f"Expected 24,000 device 0 frames, got {len(frames)}")
    source = []
    for i in range(24000):
        step = i // 1024 * 128
        source.append(((2048 + step) * (1 if i % 48 < 24 else -1),
                       (1024 + step) * (1 if i % 96 < 48 else -1)))
    gain = (sum(abs(left) for left, _ in frames[:24000])
            / sum(abs(left) for left, _ in source))
    if gain < 0.1:
        raise RuntimeError(f"Device 0 output is missing or too quiet, gain {gain:.3f}")
    for i, (frame, want) in enumerate(zip(frames, source)):
        if any(abs(got - gain * level) > 2 for got, level in zip(frame, want)):
            raise RuntimeError(f"Device 0 output differs at frame {i}: {frame}")
    # Device 1: both slots carry the mono sample. 4,000 samples, then 256 of silence.
    # CE cancels its last DMA blocks, so up to 96 frames of that silence may be missing.
    slots = list(struct.iter_unpack("<hh", playback.read_bytes()))
    source = [(i, i) for i in range(1, 4001)] + [(0, 0)] * 256
    if len(slots) < len(source) - 96 or slots != source[:len(slots)]:
        first = next((i for i, (a, b) in enumerate(zip(slots, source)) if a != b), None)
        raise RuntimeError(f"Device 1 output has {len(slots)} frames, first difference {first}")


def main(qemu, image, mode):
    build = ROOT / "build"
    with tempfile.TemporaryDirectory(prefix=mode + "-", dir=build) as tmp:
        directory = Path(tmp)
        kernel = directory / "nk.raw"
        kernel.write_bytes(load_kernel(image))
        program = build / f"{mode}-check.exe"
        sound = directory / "sound.wav"
        playback = directory / "psc0.raw"
        audio = "none"
        if mode == "storage":
            backup = directory / "backup"
            markers = ("slot", "café.txt", "pause voilà.txt", "voilà.txt")
            for slot, (card, marker) in enumerate(zip(emmc.CARDS, markers), 1):
                (backup / card).mkdir(parents=True)
                (backup / card / marker).write_bytes(struct.pack("<I", slot))
            system = backup / "Storage Card/System"
            system.mkdir()
            shutil.copyfile(program, system / "UpgradeManager.exe")
            disk = emmc.from_folders(directory, backup)
            before = sha256(disk)
        else:
            disk = make_demo(directory, program)
            if mode != "gps":
                audio = "wav,path=" + str(sound).replace(",", ",,")
        command = board_command(qemu, kernel, disk, False, audio=audio,
                                mic_tone=mode in ("mic", "duplex"), gps_sim=mode == "gps")
        if mode == "duplex":
            # QEMU discards device 1 playback unless this chardev exists.
            path = str(playback).replace(",", ",,")
            command += ["-chardev", "file,id=psc0-tx,path=" + path]
        with subprocess.Popen(command,
                              stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT,
                              env={**os.environ, "TMPDIR": str(directory)}) as vm:
            try:
                wait_for_pass(vm, "IO" if mode == "storage" else mode.upper())
                vm.terminate()
                vm.communicate(timeout=5)
                if vm.returncode:
                    raise RuntimeError(f"QEMU exited with status {vm.returncode}")
            finally:
                if vm.poll() is None:
                    vm.kill()
                    vm.wait(timeout=5)
        if mode == "gps":
            print("PASS: CE COM4 at 9600 baud, three simulated GPS fixes at 1 Hz before and after reopening")
        elif mode == "audio":
            check_tones(sound)
            print("PASS: CE waveOut at nine rates from 8 to 48 kHz, mono and stereo to 48 kHz WAV")
        elif mode == "mic":
            check_speech(sound)
            print("PASS: Android Auto audio module on CE, 400 Hz playback and 16 kHz mic callbacks")
        elif mode == "recovery":
            check_recovery(sound)
            print("PASS: 70 ordered stereo packets after transient CE wave output failures")
        elif mode == "duplex":
            check_duplex(sound, playback)
            print("PASS: CE wave devices 0 and 1 playing and recording together")
        else:
            if sha256(disk) != before:
                raise RuntimeError("The synthetic eMMC image changed despite snapshot=on")
            print("PASS: CE identified four volumes, verified 4 KiB on each, base disk unchanged")


if __name__ == "__main__":
    install_exit_handlers()
    if len(sys.argv) != 4 or sys.argv[3] not in ("storage", "audio", "mic", "duplex", "gps", "recovery"):
        sys.exit(f"Usage: {sys.argv[0]} path/to/qemu-system-mipsel path/to/nk.bin storage|audio|mic|duplex|gps|recovery")
    main(Path(sys.argv[1]), Path(sys.argv[2]), sys.argv[3])
