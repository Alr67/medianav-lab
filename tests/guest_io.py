#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Boot CE with a synthetic eMMC and check storage or PCM playback."""

import hashlib
import os
from pathlib import Path
import re
import select
import subprocess
import struct
import sys
import tempfile
import time
import wave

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
    if len(samples) != 24000:
        raise RuntimeError(f"Expected 24,000 stereo frames, got {len(samples)}")
    for i, (left, right) in enumerate(samples):
        if (not left or not right or (left > 0) != (i % 48 < 24)
                or (right > 0) != (i % 96 < 48)):
            raise RuntimeError(f"Unexpected stereo waveform at frame {i}")


def main(qemu, image, mode):
    build = ROOT / "build"
    with tempfile.TemporaryDirectory(prefix=mode + "-", dir=build) as tmp:
        directory = Path(tmp)
        kernel = directory / "nk.raw"
        kernel.write_bytes(load_kernel(image))
        disk = make_demo(directory, build / f"{mode}-check.exe")
        sound = directory / "sound.wav"
        audio = "none"
        if mode == "audio":
            audio = "wav,path=" + str(sound).replace(",", ",,")
        else:
            before = sha256(disk)
        with subprocess.Popen(board_command(qemu, kernel, disk, False, audio=audio),
                              stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT,
                              env={**os.environ, "TMPDIR": str(directory)}) as vm:
            try:
                wait_for_pass(vm, "AUDIO" if mode == "audio" else "IO")
                vm.terminate()
                vm.communicate(timeout=5)
                if vm.returncode:
                    raise RuntimeError(f"QEMU exited with status {vm.returncode}")
            finally:
                if vm.poll() is None:
                    vm.kill()
                    vm.wait(timeout=5)
        if mode == "audio":
            check_tones(sound)
            print("PASS: CE waveOut to QEMU WAV, 24,000 stereo frames, 1000 Hz left, 500 Hz right")
        else:
            if sha256(disk) != before:
                raise RuntimeError("The synthetic eMMC image changed despite snapshot=on")
            print("PASS: CE wrote, reopened and verified 4 KiB, input image unchanged")


if __name__ == "__main__":
    install_exit_handlers()
    if len(sys.argv) != 4 or sys.argv[3] not in ("storage", "audio"):
        sys.exit(f"Usage: {sys.argv[0]} path/to/qemu-system-mipsel path/to/nk.bin storage|audio")
    main(Path(sys.argv[1]), Path(sys.argv[2]), sys.argv[3])
