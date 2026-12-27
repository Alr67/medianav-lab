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

from aa_phone import (CONTROL, INPUT, MEDIA_KEYS, MIC, NAVIGATION, PHONE_KEYS, PLAYBACK,
                      SENSOR, SPEECH, VIDEO, Session, fields)
from aausb import finish_projection, prepare_phone
from aoa_peer import Phone, expect_hangup, phone_guest, usb_device
from boot import button, expect_screen, release, rpc, rtc, tap, wait_ticks, wait_uart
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


def colour_description(keyframe, primaries, transfer, matrix):
    """Replace the three eight-bit colour fields in the synthetic x264 SPS."""
    end = next(re.finditer(rb"\x00\x00\x00?\x01\x68", keyframe)).start()
    sps = keyframe[:end]
    # In this fixture the colour fields start one bit into a byte, between flags.
    original = bytes.fromhex("81 01 03 20")  # 2, 2, 6 (SMPTE 170M)
    if sps.count(original) != 1:
        raise ValueError("Unexpected x264 colour description")
    values = (primaries << 23) | (transfer << 15) | (matrix << 7)
    return sps.replace(original, (0x80000020 | values).to_bytes(4, "big")) + keyframe[end:]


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
        session.send(SENSOR, 0x8001, b"\x08\x0a\x10\x64")
        if fields(session.expect(SENSOR, 0x8002)).get(1) != 0:
            raise RuntimeError("The head unit rejected the night sensor")
    if fields(fields(session.expect(SENSOR, 0x8003))[10]).get(1) != enabled:
        raise RuntimeError("Unexpected night mode")


def test_media_keys(vm, directory, session, screens):
    tap(vm, 460, 430)
    expect_screen(vm, directory, "media without bindings", screens["noKeys"])
    tap(vm, 264, 308)
    session.bind_keys((87,))
    expect_screen(vm, directory, "next only", screens["nextOnly"])
    tap(vm, 108, 308)  # No previous button. Any key would break the next reply.
    session.send(INPUT, 0x8002, b"\x0a\x02\x55\x80")  # Truncated second key.
    if fields(session.expect(INPUT, 0x8003)).get(1) != (1 << 64) - 20:
        raise RuntimeError("The invalid binding was not rejected")
    tap(vm, 420, 308)
    session.expect_key(87)
    session.bind_keys(MEDIA_KEYS)
    expect_screen(vm, directory, "all phone media keys", screens["media"])
    for x, key in zip((108, 264, 420), MEDIA_KEYS):
        tap(vm, x, 308)
        session.expect_key(key)
    expect_screen(vm, directory, "media keys without a playback service", screens["media"])
    session.bind_keys(())
    expect_screen(vm, directory, "media after unbinding", screens["noKeys"])
    tap(vm, 300, 430)
    expect_screen(vm, directory, "radio after phone controls", screens["steps"][-1]["sha256"])


def test_playback(vm, directory, session, screens):
    def screen(name):
        expect_screen(vm, directory, f"playback {name}", screens[name])

    tap(vm, 460, 430)
    screen("playingOnly")  # Received while projected, independent of button bindings.
    session.bind_keys(MEDIA_KEYS)
    screen("playing")
    tap(vm, 264, 308)
    session.expect_key(85)
    screen("playing")  # A press is not confirmation from the phone.
    for invalid in (b"", b"\x08\x04", b"\x08\x02\x12\x03X"):
        session.send(PLAYBACK, 0x8001, invalid)
        screen("media")
        session.send(PLAYBACK, 0x8001, b"\x08\x03")
        screen("paused")

    # A 64 KiB artwork field exceeds the message limit once framed.
    session.send(PLAYBACK, 0x8003, b"\x22\x80\x80\x04" + bytes(65536))
    screen("media")
    session.send(PLAYBACK, 0x8001, b"\x08\x01")
    screen("stopped")
    session.send(PLAYBACK, 9, control=True)
    session.send(PLAYBACK, 0x8001, b"\x08\x02")  # Stale report after channel closure.
    session.bind_keys(MEDIA_KEYS)
    screen("media")
    session.open_channel(PLAYBACK)
    session.send(PLAYBACK, 0x8001, b"\x08\x02")
    screen("playing")
    session.send(INPUT, 9, control=True)
    screen("playingOnly")
    session.open_input()
    session.open_channel(PLAYBACK)
    screen("noKeys")
    tap(vm, 300, 430)
    expect_screen(vm, directory, "radio after playback", screens["steps"][-1]["sha256"])


def test_focus(vm, directory, session, frames, screens):
    def resume():
        tap(vm, 536, 46)
        session.expect_focus(True, unsolicited=True)

    def screen(name):
        expect_screen(vm, directory, name, screens[name])

    keyframe, digest = frames[0]
    session.focus(False)
    session.send_video(frames[1][0])  # Already in flight when the phone lost focus.
    screen("ready")
    tap(vm, 328, 306)  # No navigation binding yet.
    session.bind_keys((NAVIGATION,))
    screen("navReady")
    tap(vm, 328, 306)
    session.expect_key(NAVIGATION)
    session.expect_focus(True, unsolicited=True)
    session.send_video(keyframe)
    expect_screen(vm, directory, "projection after navigation shortcut", digest)
    session.focus(False)
    screen("navReady")
    session.bind_keys(())
    screen("ready")
    tap(vm, 328, 306)  # The old hit target must be gone.
    for step in screens["steps"]:
        tap(vm, *step["tap"])
        expect_screen(vm, directory, f"dashboard after {step['tap']}", step["sha256"])
    expect_night(session, False)
    test_media_keys(vm, directory, session, screens)
    session.open_channel(PLAYBACK)
    ping = session.expect(CONTROL, 11)
    if not fields(ping).get(1):
        raise RuntimeError("Missing timestamp in the head unit's keep-alive")
    session.send(CONTROL, 12, ping)
    resume()
    tap(vm, 536, 46)  # A second tap must not request another stream.
    session.send_video(frames[1][0])
    session.send_video(frames[2][0])
    # Send the SPS/PPS as a separate codec configuration before the SEI and IDR.
    split = list(re.finditer(rb"\x00\x00\x00?\x01", keyframe))[2].start()
    session.send(VIDEO, 1, keyframe[:split])
    session.expect_ack(VIDEO)
    screen("waiting")
    session.send_video(keyframe[split:])
    expect_screen(vm, directory, "projection resumed from the dashboard", digest)
    test_touch(vm, session, 400, 200)

    def reject(picture):
        session.send(VIDEO, 0, bytes(8) + picture)
        session.expect_focus(False, unsolicited=True)
        session.expect_focus(True, unsolicited=True)
        session.expect_ack(VIDEO)
        screen("waiting")

    reject(b"\x00\x00\x01")
    session.send_video(colour_description(keyframe, 0, 0, 0))
    expect_screen(vm, directory, "Android 11 zero colour fields after decoder reset", digest)
    for colours in ((2, 0, 0), (0, 2, 0), (0, 0, 1)):
        # A fresh decoder is required because the SPS ID stays the same.
        session.focus(False)
        resume()
        reject(colour_description(keyframe, *colours))
        session.send_video(keyframe)
        expect_screen(vm, directory, f"recovery after unsupported colours {colours}", digest)

    session.send(PLAYBACK, 0x8001, b"\x08\x02")
    session.focus(False)
    test_playback(vm, directory, session, screens)
    # Cancel a pending resume. The late IDR must leave the radio visible.
    resume()
    session.focus(False)
    session.send_video(keyframe)
    expect_screen(vm, directory, "cancelled resume", screens["steps"][-1]["sha256"])
    resume()
    # Withhold video. The unit retries once and then waits for the user.
    session.expect_focus(False, unsolicited=True)
    session.expect_focus(True, unsolicited=True)
    session.expect_focus(False, unsolicited=True)
    session.send_video(keyframe)
    screen("retry")
    session.bind_keys(MEDIA_KEYS)
    tap(vm, 460, 430)
    tap(vm, 264, 308)
    session.expect_key(85)
    tap(vm, 300, 430)
    screen("retry")
    resume()
    session.send_video(keyframe)
    expect_screen(vm, directory, "projection after manual retry", digest)


def first_mic_frame(pcm):
    """Recover the starting 48 kHz frame from the first pair, before the 4.096 s tag wrap."""
    # Each 3072-frame tag covers three DMA chunks. Average a settled tone period in each.
    tags = [round(sum(pcm[i:i + 32]) / (32 * 16)) for i in (32, 384, 736)]
    offset = sum(tag != tags[0] for tag in tags)
    if tags != [(tags[0] + (offset + i) // 3) % 64 for i in range(3)]:
        raise RuntimeError(f"Unexpected microphone tags {tags}")
    if abs(pcm[0]) > 1:
        raise RuntimeError("The first microphone sample retained filter history")
    return (3 * tags[0] + offset) * 1024


def test_audio(session):
    session.start_media(SPEECH)
    session.open_channel(MIC)
    check_audio_link(session, exercise_voice=True)


def check_audio_link(session, *, exercise_voice=False):
    """Send a beep and check the synthetic reply. Leave the microphone open for the caller."""
    session.send_media(SPEECH, struct.pack("<40h", *([4096] * 20 + [-4096] * 20)) * 200)
    session.microphone(True)
    # Each USB write carries two timestamped chunks of 16 kHz, 16-bit mono.
    samples = bytearray()
    start = None
    for pair in range(12):
        if exercise_voice and pair in (4, 8):  # Voice warmup must not interrupt an active stream.
            session.send(CONTROL, 17, bytes((8, 1 if pair == 4 else 2)))
        if exercise_voice and pair == 6:
            session.microphone(True)  # A repeated request must preserve the sample timeline.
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
    if first_mic_frame(pcm) != 0:
        raise RuntimeError("The cold microphone skipped its first input")
    period = pcm[32:64]
    if max(period) - min(period) < 4000:
        raise RuntimeError("Microphone tone missing")
    for i, sample in enumerate(pcm):
        if i % 1024 >= 32 and sample != period[i % 32] + (i // 1024) * 16:
            raise RuntimeError(f"Unexpected microphone sample at {i}")
    print("Matched 12 pairs of microphone packets during playback", flush=True)


def test_voice(vm, session, log):
    """Keep local voice warmup distinct from permission to send microphone packets."""
    closed = b"LAB projection microphone closed\n"
    sound = b"LAB core microphone: first sound"
    closes = log.read_bytes().count(closed)
    starts = log.read_bytes().count(sound)

    def quiet(when):
        wait_ticks(vm, 384)  # More than five microphone pairs if capture were forwarded.
        session.ping()  # Any intervening microphone data fails this reply.
        print(f"Matched no microphone data {when}", flush=True)

    def listen(*, warm=True):
        session.microphone(True)
        ack = rtc(vm)
        first = session.expect(MIC, 0)
        second = session.expect(MIC, 0)
        if len(first) != 1028 or len(second) != 1030 or not any(first[8:]):
            raise RuntimeError("Expected a complete microphone pair")
        frame = first_mic_frame(struct.unpack("<1021h", first[8:] + second[8:]))
        # Capture starts after the voice command. Even that earliest start must put
        # the first sample after the acknowledgement, allowing for RTC quantization.
        if warm and frame / 48000 < (((ack - started) & 0xFFFFFFFF) + 1) / 1024:
            raise RuntimeError(f"Microphone frame {frame} may predate the request")
        if not warm and frame:
            raise RuntimeError(f"Expected fresh cold capture, got frame {frame}")

    started = rtc(vm)
    session.send(CONTROL, 17, b"\x08\x01")  # Voice session starts.
    wait_uart(log, sound, count=starts + 1, vm=vm)
    quiet("during voice warmup")
    session.send(MIC, 0x8005, b"\x08\x01\x08\x00")  # Conflicting open and close.
    session.expect(MIC, 0x8006)
    quiet("after a conflicting microphone request")
    listen()
    session.microphone(False)
    quiet("after microphone close during voice")
    if log.read_bytes().count(closed) != closes:
        raise RuntimeError("Explicit microphone close stopped the voice warmup")
    listen()
    session.send(MIC, 9, control=True)
    session.ping(allow_mic=True)  # Channel close has no reply. Drain packets already in flight.
    quiet("after channel close")
    session.send(MIC, 0x8005, b"\x08\x01")  # A late request on the closed channel.
    quiet("after a stale microphone request")
    session.open_channel(MIC)
    quiet("after channel reopen without a new request")
    listen()
    session.open_channel(MIC, allow_mic=True)
    quiet("after a duplicate channel open")
    if log.read_bytes().count(closed) != closes:
        raise RuntimeError("The voice session lost its local microphone warmup")
    listen()
    session.microphone(False)
    session.send(CONTROL, 17, b"\x08\x02")
    wait_uart(log, closed, count=closes + 1, vm=vm)
    quiet("after voice end")
    listen(warm=False)
    session.send(MIC, 9, control=True)
    session.ping(allow_mic=True)
    wait_uart(log, closed, count=closes + 2, vm=vm)
    quiet("after channel close outside a voice session")


def stall_microphone(vm, log):
    pressure = b"fixture phone backpressure\n"
    wait_uart(log, pressure, count=log.read_bytes().count(pressure) + 1, vm=vm)
    wait_ticks(vm, 256)


def test_stalled_touch(vm, log, session):
    tap(vm, 600, 100)
    tap(vm, 200, 300)
    wait_ticks(vm, 1200)
    # Resume reading. Any stale input among the microphone data must fail.
    for _ in range(24):
        session.expect(MIC, 0)
    button(vm, (400, 180))
    action, x, y = session.read_touch(allow_mic=True)
    if action != 0 or abs(x - 400) > 3 or abs(y - 180) > 3:
        raise RuntimeError(f"Unexpected touch after recovery: {(action, x, y)}")
    # Once DOWN was delivered, its matching UP must survive another stall.
    stall_microphone(vm, log)
    wait_ticks(vm, 1200)
    release(vm)
    for _ in range(32):
        action, x, y = session.read_touch(allow_mic=True)
        if action == 1 and abs(x - 400) <= 3 and abs(y - 180) <= 3:
            print("Matched release without replaying expired taps", flush=True)
            return
        if action != 2:
            break
    raise RuntimeError("The held gesture did not end after recovery")


def test_stalled_media(vm, directory, log, session, screens):
    tap(vm, 460, 430)
    expect_screen(vm, directory, "media during USB stall", screens["media"], timeout=1.5)
    tap(vm, 264, 308)
    tap(vm, 108, 308)
    wait_ticks(vm, 1200)
    # Allow writes again. A late play/pause could restart a paused track.
    for _ in range(24):
        session.expect(MIC, 0)
    tap(vm, 420, 308)
    session.expect_key(87, allow_mic=True)
    session.send(CONTROL, 12, b"\x08\x01")
    stall_microphone(vm, log)
    tap(vm, 264, 308)
    wait_ticks(vm, 1200)
    tap(vm, 108, 308)  # A fresh tap can replace an expired one before USB recovers.
    session.expect_key(88, allow_mic=True)
    session.send(CONTROL, 12, b"\x08\x01")
    stall_microphone(vm, log)
    tap(vm, 100, 430)
    expect_screen(vm, directory, "home during USB stall", screens["navDay"], timeout=1.5)
    tap(vm, 328, 306)
    expect_screen(vm, directory, "navigation waiting", screens["navWaiting"], timeout=1.5)
    wait_ticks(vm, 1200)
    # The generic resume still works, but the expired navigation key must not precede it.
    session.expect_focus(True, unsolicited=True, allow_mic=True)
    session.focus(False, allow_mic=True)
    stall_microphone(vm, log)
    tap(vm, 300, 430)
    print("Matched fresh keys before and after USB recovery without replaying expired ones", flush=True)


def check_idle(vm, log, attempts):
    # Stay attached for over 10 s, beyond both the settle delay and the old detach deadline.
    # Short waits keep the host watchdog useful even below half real time.
    for _ in range(15):
        wait_ticks(vm, 768)
    if log.read_bytes().count(b"LAB projection connecting\n") != attempts:
        raise RuntimeError("The dashboard retried a device that was still plugged in")


def check_rt_streams(vm, directory, log, session, frame, digest):
    # A peer may stop and restart its encoder after the unit requests a keyframe.
    session.send_video(b"\x00\x00\x01")
    session.expect_focus(False, unsolicited=True)
    session.expect_focus(True, unsolicited=True)
    session.send(VIDEO, 0x8002)
    session.send(VIDEO, 0x8001, bytes((8, VIDEO, 16, 0)))
    session.send_video(frame)
    expect_screen(vm, directory, "RT video after encoder restart", digest)
    for request, grant in ((1, 1), (2, 2), (3, 2), (4, 3)):
        session.send(CONTROL, 18, bytes((8, request)))
        if fields(session.expect(CONTROL, 19)).get(1) != grant:
            raise RuntimeError(f"Incorrect audio focus for request {request}")

    session.open_channel(MIC)
    started = rtc(vm)
    session.send(CONTROL, 17, b"\x08\x01")
    wait_uart(log, b"LAB core microphone: first sound", vm=vm)
    wait_ticks(vm, 384)
    session.ping()  # No microphone data may precede the explicit open.
    session.microphone(True)
    ack = rtc(vm)
    stream = fields(session.expect(MIC, 0x8001))[1]
    first = session.expect(MIC, 0)
    session.send(MIC, 0x8004, bytes((8, stream, 16, 1)))
    second = session.expect(MIC, 0)
    captured = first_mic_frame(struct.unpack("<1021h", first[8:] + second[8:]))
    if captured / 48000 < (((ack - started) & 0xFFFFFFFF) + 1) / 1024:
        raise RuntimeError("RT sent microphone samples from voice warmup")
    session.microphone(False)
    wait_ticks(vm, 384)
    session.ping()
    if b"LAB projection microphone closed" in log.read_bytes():
        raise RuntimeError("RT lost microphone warmup before voice end")
    session.send(CONTROL, 17, b"\x08\x02")
    wait_uart(log, b"LAB projection microphone closed", vm=vm)
    print("Matched RT audio focus and local voice warmup", flush=True)


def relaunch(qemu, image, directory, *, rt=False):
    """Keep the same accessory on the bus when the phone service goes offline."""
    context, kernel, disk, stick = prepare_phone(directory, image, rt)
    before = guest_io.sha256(stick)
    screens = json.loads(subprocess.check_output(["node", "tests/compare.mjs", "--projection"]))
    frame, digest = pictures(directory)[0]
    log = directory / "uart.log"
    command = board_command(qemu, kernel, disk, False, mic_tone=rt)
    with phone_guest(command, directory, log) as (vm, path):
        wait_uart(log, b"LAB AAU attach peer\n", timeout=45, vm=vm)
        rpc(vm, "device_add", **usb_device())
        start = b"LAB projection session start\n"
        wait_uart(log, start, timeout=45, vm=vm)
        with Phone(path=path) as phone:
            phone.recv_frame()  # The service drops the connection before replying.
        wait_uart(log, b"LAB RT result -5\n" if rt else b"LAB projection disconnect 1117\n", vm=vm)
        expect_screen(vm, directory, "interrupted connection", screens["lost"])
        check_idle(vm, log, 1)
        tap(vm, 536, 46)
        tap(vm, 536, 46)
        expect_screen(vm, directory, "new USB check after two taps", screens["scanning"])
        wait_uart(log, start, count=2, timeout=45, vm=vm)
        expect_screen(vm, directory, "connecting after manual relaunch", screens["home"])
        with Phone(path=path) as phone:
            session = Session(phone, context, rt=rt)
            session.connect()
            session.open_input()
            session.start_video()
            session.send_video(frame)
            expect_screen(vm, directory, "projection without unplugging", digest)
            test_touch(vm, session, 400, 200)
            if rt:
                check_rt_streams(vm, directory, log, session, frame, digest)
                session.send(VIDEO, 9, control=True)
                expect_screen(vm, directory, "dashboard after video channel close", screens["ready"])
            session.goodbye()
        expect_screen(vm, directory, "session ended", screens["finished"])
        tap(vm, 536, 46)
        expect_screen(vm, directory, "relaunch pending", screens["scanning"])
        # A stick replaces the phone before the five-second detection delay expires.
        rpc(vm, "device_del", id="peer")
        finish_projection(vm, log, stick, 1)
        expect_screen(vm, directory, "USB stick during relaunch", screens["stick"])
        check_idle(vm, log, 2)
        # A quick swap is shorter than the driver's three-second unplug threshold.
        rpc(vm, "device_del", id="lab-usb")
        wait_ticks(vm, 512)
        rpc(vm, "device_add", **usb_device())
        expect_screen(vm, directory, "phone can retry after replacing the stick", screens["lost"])
        tap(vm, 536, 46)
        expect_screen(vm, directory, "detecting the replacement phone", screens["scanning"])
        if rt:
            # Exercise cancel and handback with a live session waiting for the phone.
            wait_uart(log, start, count=3, timeout=45, vm=vm)
            with Phone(path=path) as phone:
                phone.recv_frame()
                tap(vm, 714, 46)
                wait_uart(log, b"LAB projection released\n", vm=vm, timeout=4)
        else:
            tap(vm, 714, 46)
            wait_uart(log, b"LAB projection released\n", vm=vm)
        wait_uart(log, b"LAB projection quit\n", vm=vm)
    if guest_io.sha256(stick) != before:
        raise RuntimeError("The read-only USB image changed during relaunch")
    print("PASS: offline phone, one dashboard relaunch, touch and storage during retry")


def run(qemu, image, directory, loss):
    stalled = loss != "unplug"
    context, kernel, disk, stick = prepare_phone(directory, image, False)
    before = guest_io.sha256(stick)
    wav = directory / "sound.wav"
    command = board_command(qemu, kernel, disk, False, audio="wav,path=" + str(wav).replace(",", ",,"),
                            mic_tone=True)
    screens = json.loads(subprocess.check_output(["node", "tests/compare.mjs", "--projection"]))
    frames = pictures(directory)
    log = directory / "uart.log"
    with (Phone(small_buffer=stalled) as phone, Phone("replug") as replug, Phone("last") as last,
          log.open("wb") as stream, phone.guest(command, directory, stream, replug, last) as vm):
        wait_uart(log, b"LAB AAU attach peer\n", timeout=45)
        expect_screen(vm, directory, "empty port", screens["empty"])
        tap(vm, 536, 46)
        rpc(vm, "device_add", **phone.device())
        expect_screen(vm, directory, "USB detection", screens["scanning"])
        tap(vm, 536, 46)
        session = Session(phone, context)
        session.connect()
        print("Matched version, TLS client identity and eight services", flush=True)
        expect_screen(vm, directory, "dashboard", screens["home"])
        expect_night(session, True, subscribe=True)
        session.open_input()
        if stalled:
            for step in screens["steps"]:
                tap(vm, *step["tap"])
            expect_night(session, False)
            session.start_video()
            # Reach the driver's shorter streaming timeout before the phone stops reading.
            keyframe, digest = frames[0]
            for _ in range(0, 65536, len(keyframe)):
                session.send_video(keyframe)
            expect_screen(vm, directory, "projection before timeout", digest)
            if loss == "read timeout":
                session.bind_keys(PHONE_KEYS)
                session.focus(False)
                expect_screen(vm, directory, "radio before stall", screens["steps"][-1]["sha256"])
            test_audio(session)
            stall_microphone(vm, log)
            if loss == "write timeout":
                test_stalled_touch(vm, log, session)
                stall_microphone(vm, log)
                tap(vm, 600, 100)  # This gesture must never reach the next phone.
                # Complete the driver's pending read while its microphone write is blocked.
                session.send(CONTROL, 12, b"\x08\x01")
                wait_uart(log, b"LAB projection write error 1460\n", timeout=30)
            else:
                # The UI must work before the blocked write or read returns.
                test_stalled_media(vm, directory, log, session, screens)
                tap(vm, 400, 300)
                expect_screen(vm, directory, "radio during USB stall", screens["connectedPreset"], timeout=1.5)
                tap(vm, 110, 300)
                tap(vm, 536, 46)
                expect_screen(vm, directory, "resume during USB stall", screens["waiting"], timeout=1.5)
                if b"LAB projection disconnect" in log.read_bytes():
                    raise RuntimeError("The phone disconnected before the stalled radio check")
            wait_uart(log, b"LAB projection disconnect 1460\n", timeout=30)
        else:
            session.start_video()
            for i, (data, digest) in enumerate(frames):
                if i:
                    test_touch(vm, session, 200 if i == 1 else 600, 400)
                session.send_video(data)
                expect_screen(vm, directory, f"projected frame {i}", digest)
            wait_uart(log, b"LAB projection decoded first picture\n", vm=vm)
            swipe(vm, session)
            test_focus(vm, directory, session, frames, screens)
            test_audio(session)
            # Pull the cable with the mic open and a video ACK still outstanding.
            marker = b"LAB core video: keyframe"
            count = log.read_bytes().count(marker)
            session.send(VIDEO, 0, bytes(8) + frames[0][0])
            wait_uart(log, marker, count=count + 1, interval=0.001)
            rpc(vm, "device_del", id="peer")
            wait_uart(log, b"LAB projection disconnect 1167\n")
        wait_uart(log, b"LAB projection microphone closed\n")
        expect_screen(vm, directory, "restored radio after disconnect", screens["lostRadio" if stalled else "radio"])
        tap(vm, 400, 300)
        expect_screen(vm, directory, "working radio control", screens["lostPreset" if stalled else "preset"])
        if stalled:
            check_idle(vm, log, 1)
            rpc(vm, "device_del", id="peer")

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
        test_audio(session)
        # Close between the two microphone messages carried by one USB transfer.
        session.expect(MIC, 0)
        session.microphone(False)
        wait_uart(log, b"LAB projection microphone closed\n", count=2)
        if not stalled:
            test_voice(vm, session, log)
        session.goodbye()
        wait_uart(log, b"LAB projection session -2\n")
        expect_screen(vm, directory, "end of session with phone still attached", screens["finishedPreset"])
        if not stalled:
            check_idle(vm, log, 2)
        rpc(vm, "device_del", id="peer")
        expect_hangup(replug)
        finish_projection(vm, log, stick, 2)
        expect_screen(vm, directory, "selected preset with USB storage", screens["stickPreset"])
        if not stalled:
            tap(vm, 536, 46)
            expect_screen(vm, directory, "no relaunch on a mounted stick", screens["stickPreset"])
            check_idle(vm, log, 2)
            rpc(vm, "device_del", id="lab-usb")
            wait_uart(log, b"LAB AAU attach peer\n", count=4, vm=vm)
            rpc(vm, "device_add", **last.device())
            session = Session(last, context)
            session.connect()
            session.open_input()
            session.start_video()
            session.send_video(frames[0][0])
            expect_screen(vm, directory, "projection after USB storage", frames[0][1])
            session.focus(False)
            expect_screen(vm, directory, "preset after USB storage", screens["connectedPreset"])
            # Close while the driver is waiting for input from the connected phone.
            tap(vm, 714, 46)
            wait_uart(log, b"LAB projection released\n", vm=vm)
            wait_uart(log, b"LAB projection quit\n", vm=vm)
    guest_io.check_speech(wav, count=2)
    if guest_io.sha256(stick) != before:
        raise RuntimeError("The read-only USB image changed")


def main(qemu, image, loss):
    with tempfile.TemporaryDirectory(prefix="projection-", dir=ROOT / "build") as tmp:
        directory = Path(tmp)
        try:
            run(qemu, image, directory, loss)
        except Exception:
            log = directory / "uart.log"
            if log.exists():
                print(log.read_bytes()[-2000:].decode(errors="replace"), file=sys.stderr)
            raise
    print(f"PASS: CE projection, touch, audio, microphone, {loss}, reconnect, goodbye and USB storage")


if __name__ == "__main__":
    install_exit_handlers()
    with tempfile.TemporaryDirectory(prefix="relaunch-", dir=ROOT / "build") as tmp:
        relaunch(Path(sys.argv[1]), Path(sys.argv[2]), Path(tmp), rt="--rt" in sys.argv)
    if "--rt" in sys.argv:
        sys.exit(0)
    for event in ("unplug", "read timeout", "write timeout"):
        main(Path(sys.argv[1]), Path(sys.argv[2]), event)
