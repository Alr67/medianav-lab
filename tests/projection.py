#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Project a synthetic phone through the upstream Android Auto core on CE."""
from hashlib import sha256
import json
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

from aa_phone import Session, fields, make_identity, MIC, SENSOR, SPEECH, VIDEO
from aausb import prepare_guest
from aoa_peer import Phone, expect_hangup
from boot import button, expect_screen, insert_stick, release, rpc, tap, wait_ticks, wait_uart
import guest_io
from run import ROOT, board_command, install_exit_handlers


def pictures(directory):
    """x264 Baseline IDR + two P pictures. Each tap changes one block."""
    colors = ((81, 90, 240), (145, 54, 34), (41, 240, 110),
              (210, 16, 146), (16, 128, 128), (235, 128, 128))
    rgb = ("ff0000", "00ff00", "0000ff", "ffff00", "000000", "ffffff")
    yuv = bytearray()
    expected = []
    for bottom in ((4, 5), (1, 5), (1, 0)):
        blocks = (0, 1, 2, 3, *bottom)
        pairs = list(zip(blocks[::2], blocks[1::2]))
        for plane, scale in enumerate((1, 2, 2)):
            for a, b in pairs:
                line = b"".join(bytes([colors[i][plane]]) * (400 // scale) for i in (a, b))
                yuv.extend(line * (160 // scale))
        pixels = b"".join((bytes.fromhex(rgb[a]) * 400 + bytes.fromhex(rgb[b]) * 400) * 160
                          for a, b in pairs)
        expected.append(sha256(b"P6\n800 480\n255\n" + pixels).hexdigest())
    path = directory / "bars.h264"
    subprocess.run(["x264", "--log-level", "warning", "--no-progress", "--demuxer", "raw", "--input-res", "800x480",
                    "--input-csp", "i420", "--fps", "30", "--frames", "3", "--threads", "1",
                    "--profile", "baseline", "--preset", "ultrafast", "--qp", "1", "--no-scenecut",
                    "--ref", "1", "--colormatrix", "smpte170m", "-o", str(path), "-"],
                   input=yuv, check=True, timeout=30)
    data = path.read_bytes()
    units = list(re.finditer(rb"\x00\x00\x00?\x01", data))
    if [data[u.end()] & 31 for u in units] != [7, 8, 6, 5, 1, 1] or data[units[0].end()+1] != 66:
        raise ValueError("Expected Baseline SPS, PPS, SEI, IDR and two non-IDR slices")
    offsets = [0, units[-2].start(), units[-1].start(), len(data)]
    return [(data[a:b], digest) for a, b, digest in zip(offsets, offsets[1:], expected)]


def gesture(session):
    events = [session.read_touch()]
    for _ in range(32):
        events.append(session.read_touch())
        if events[-1][0] == 1:
            if events[0][0] == 0 and all(e[0] == 2 for e in events[1:-1]):
                return events
            break
    raise RuntimeError(f"Unexpected touch sequence: {events}")


def test_touch(vm, session, x, y):
    tap(vm, x, y)
    events = gesture(session)
    if any(abs(px - x) > 3 or abs(py - y) > 3 for _, px, py in events):
        raise RuntimeError(f"Tap at {(x, y)} produced {events}")


def swipe(vm, session):
    for x in (600, 400, 200):
        button(vm, (x, 240))
        wait_ticks(vm, 120)
    release(vm)
    events = gesture(session)
    if (abs(events[0][1] - 600) > 3 or
            abs(events[-1][1] - 200) > 3 or any(abs(y - 240) > 3 for _, _, y in events) or
            not any(action == 2 and abs(x - 400) < 4 for action, x, _ in events)):
        raise RuntimeError(f"Swipe missing or distorted: {events}")
    print("Matched horizontal swipe", flush=True)


def expect_night(session, enabled, subscribe=False):
    if subscribe:
        session.open_channel(SENSOR)
        session.send(SENSOR, 0x8001, b"\x08\x0a")
        if fields(session.expect(SENSOR, 0x8002)).get(1) != 0:
            raise RuntimeError("The head unit rejected the night sensor")
    if fields(fields(session.expect(SENSOR, 0x8003))[10]).get(1) != enabled:
        raise RuntimeError("Unexpected night mode")


def test_audio(session):
    session.start_media(SPEECH)
    session.open_channel(MIC)
    session.send_media(SPEECH, struct.pack("<40h", *([4096] * 20 + [-4096] * 20)) * 200)
    session.send(MIC, 0x8005, b"\x08\x01")
    if fields(session.expect(MIC, 0x8006)).get(1) != 0:
        raise RuntimeError("The head unit could not open the microphone")
    # Each USB write carries two timestamped chunks of 16 kHz, 16-bit mono.
    samples = bytearray()
    start = None
    for pair in range(12):
        for size in (1020, 1022):
            message = session.expect(MIC, 0)
            timestamp, = struct.unpack_from(">Q", message)
            if start is None:
                start = timestamp
            # The core truncates each 63,812.5 us pair to a whole microsecond.
            elapsed = pair * 63812 + (31875 if size == 1022 else 0)
            if len(message) != 8 + size or timestamp != start + elapsed:
                raise RuntimeError(f"Microphone pair {pair}, expected {size} bytes at {elapsed} us, "
                                   f"got {len(message) - 8} at {timestamp - start} us")
            samples.extend(message[8:])
    pcm = struct.unpack(f"<{len(samples) // 2}h", samples)
    period = pcm[32:64]
    if max(period) - min(period) < 4000:
        raise RuntimeError("Microphone tone missing")
    for i, sample in enumerate(pcm):
        if i % 1024 >= 32 and sample != period[i % 32] + (i // 1024) * 16:
            raise RuntimeError(f"Unexpected microphone sample at {i}")
    print("Matched 12 pairs of microphone packets during playback", flush=True)


def run(qemu, image, directory):
    context = make_identity(directory)
    kernel, disk, stick = prepare_guest(directory, image, "projection.exe",
                                       directory / "unit.pem", directory / "unit.key")
    before = guest_io.sha256(stick)
    wav = directory / "sound.wav"
    command = board_command(qemu, kernel, disk, False, audio="wav,path=" + str(wav).replace(",", ",,"),
                            mic_tone=True)
    home, display, day, radio, preset = json.loads(subprocess.check_output(["node", "tests/compare.mjs", "--projection"]))
    frames = pictures(directory)
    log = directory / "uart.log"
    with (Phone() as phone, Phone("replug") as replug, log.open("wb") as stream,
          phone.guest(command, directory, stream, replug) as vm):
        wait_uart(log, b"LAB AAU attach peer\n", timeout=45)
        rpc(vm, "device_add", **phone.device())
        session = Session(phone, context)
        session.connect()
        print("Matched version, TLS client identity and seven services", flush=True)
        expect_screen(vm, directory, "dashboard", home["sha256"])
        expect_night(session, True, subscribe=True)
        session.open_input()
        session.start_video()
        for i, (data, digest) in enumerate(frames):
            if i:
                test_touch(vm, session, 200 if i == 1 else 600, 400)
            session.send_video(data)
            expect_screen(vm, directory, f"projected frame {i}", digest)
        swipe(vm, session)
        session.focus(False)
        expect_screen(vm, directory, "dashboard on focus change", home["sha256"])
        for step in (display, day, radio):
            tap(vm, *step["tap"])
            expect_screen(vm, directory, f"dashboard after {step['tap']}", step["sha256"])
        expect_night(session, False)
        session.focus(True)
        session.send_video(frames[0][0])
        expect_screen(vm, directory, "projection resumed", frames[0][1])
        test_audio(session)
        # Pull the cable with the mic open and a video ACK still outstanding.
        session.send(VIDEO, 0, bytes(8) + frames[0][0])
        wait_uart(log, b"LAB core video: keyframe", count=3, interval=0.001)
        rpc(vm, "device_del", id="peer")
        wait_uart(log, b"LAB projection disconnect 1167\n")
        wait_uart(log, b"LAB projection microphone closed\n")
        expect_screen(vm, directory, "restored radio after unplug", radio["sha256"])
        tap(vm, *preset["tap"])
        expect_screen(vm, directory, "working radio control", preset["sha256"])

        wait_uart(log, b"LAB AAU attach peer\n", count=2)
        rpc(vm, "device_add", **replug.device())
        session = Session(replug, context)
        session.connect()
        expect_night(session, False, subscribe=True)
        session.open_input()
        session.start_video()
        session.send_video(frames[0][0])
        expect_screen(vm, directory, "fresh projection after reconnect", frames[0][1])
        test_touch(vm, session, 200, 400)
        session.send_video(frames[1][0])
        expect_screen(vm, directory, "working touch after reconnect", frames[1][1])
        session.goodbye()
        rpc(vm, "device_del", id="peer")
        expect_hangup(replug)
        wait_uart(log, b"LAB projection session -2\n")
        wait_uart(log, b"LAB AAU attach stick\n")
        insert_stick(vm, stick)
        wait_uart(log, b"LAB projection OK\n")
        expect_screen(vm, directory, "selected preset after goodbye", preset["sha256"])
    guest_io.check_speech(wav)
    if guest_io.sha256(stick) != before:
        raise RuntimeError("The read-only USB image changed")


def main(qemu, image):
    with tempfile.TemporaryDirectory(prefix="projection-", dir=ROOT / "build") as tmp:
        directory = Path(tmp)
        try:
            run(qemu, image, directory)
        except Exception:
            log = directory / "uart.log"
            if log.exists():
                print(log.read_bytes()[-2000:].decode(errors="replace"), file=sys.stderr)
            raise
    print("PASS: CE projection, touch, audio, microphone, unplug, reconnect, goodbye and USB storage")


if __name__ == "__main__":
    install_exit_handlers()
    main(*map(Path, sys.argv[1:]))
