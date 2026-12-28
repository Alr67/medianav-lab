# SPDX-License-Identifier: MIT
"""Observe the CE mixer using opposite-phase music and a mono speech prompt."""
from statistics import median
import struct
import wave

from aa_phone import CONTROL, MEDIA, SPEECH
from boot import wait_ticks, wait_uart


def exercise(vm, log, session, phone):
    start = begin = log.stat().st_size
    session.start_media(MEDIA)
    session.start_media(SPEECH)

    def mode(value):
        nonlocal start
        start = wait_uart(log, f"LAB projection mix={value} volume=6".encode(), start=start, vm=vm)

    # About 2.2 s of 1200 Hz stereo, 80 ms per transfer, below CE's 32-buffer limit.
    stereo = struct.pack("<hh", 8000, -8000) * 20 + struct.pack("<hh", -8000, 8000) * 20
    for _ in range(27):
        session.send_media(MEDIA, stereo * 96)
    wait_ticks(vm, 460)
    mono = struct.pack("<20h", *([6000] * 10 + [-6000] * 10))
    session.send_media(SPEECH, mono * 320)
    session.send(SPEECH, 0x8002)  # Audio is still queued in CE after this STOP.
    mode(1)
    mode(0)
    wait_ticks(vm, 290)

    # An incoming call outlives voice capture. Only the last release restores music.
    session.send(CONTROL, 17, b"\x08\x01")
    mode(2)
    session.send(phone, 0x8001, b"\x0a\x04\x08\x04\x10\x00")
    session.send(CONTROL, 17, b"\x08\x02")
    session.ping()
    if b"LAB projection mix=0" in log.read_bytes()[start:]:
        raise RuntimeError("Voice release overrode a call")
    session.send(phone, 0x8001)
    mode(0)
    session.send(MEDIA, 0x8002)
    events = log.read_bytes()[begin:]
    if b"LAB AppMain request " in events:
        raise RuntimeError("The mixer changed a manager setting")
    if b"LAB projection FAIL volume" in events:
        raise RuntimeError("CE rejected per-stream volume")
    print("PASS: voice and call overlap, speech drain and volume recovery", flush=True)


def check_output(path):
    # The two components can be separated by addition/subtraction. The USB
    # fixture only plays opposite-phase tracks, with no simultaneous mono prompt.
    before, during, after = [], [], []
    with wave.open(str(path), "rb") as stream:
        while len(data := stream.readframes(960)) == 3840:
            mono = stereo = 0
            for left, right in struct.iter_unpack("<hh", data):
                mono += abs(left + right)
                stereo += abs(left - right)
            mono /= 1920
            stereo /= 1920
            if mono > 500:
                during.append(stereo)
            elif mono < 10 and stereo > 500:
                if during:
                    after.append(stereo)
                    if len(after) >= 5:
                        break
                else:
                    before.append(stereo)
    if min(map(len, (before, during, after))) < 5:
        raise RuntimeError("Missing simultaneous music and speech or normal playback around the prompt")
    normal, ducked, restored = map(median, (before, during, after))
    if not (0.22 < ducked / normal < 0.28 and 0.95 < restored / normal < 1.05):
        raise RuntimeError(f"Unexpected media levels {normal} -> {ducked} -> {restored}")
    print(f"PASS: CE WAV media levels {normal} -> {ducked} during speech -> {restored}")
