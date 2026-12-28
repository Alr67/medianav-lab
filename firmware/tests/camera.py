# SPDX-License-Identifier: MIT
"""Reverse camera under the original manager, over the dashboard and Android Auto.

Usage: camera.py IMAGE SIM QEMU, with QEMU built by rom/camera/build.sh.
Reverse gear, the camera picture, the video signal and the phone are all simulated.
"""
from functools import partial
from pathlib import Path
import sys
import tempfile
import time
from unittest.mock import patch

import appmain
from boot import button, capture, expect_screen, release, rpc, tap, wait_ticks, wait_uart
from climate import ClimatePeer, banner, display_disk
from dashboard_phone import DashboardPhone, VOICE
from projection import test_touch

ROW = 800 * 3
# (x, colour) on line 150 of the model's 75% colour bars.
BARS = tuple(zip(range(50, 800, 100), (
    (191, 191, 191), (191, 191, 0), (0, 191, 191), (0, 191, 0),
    (191, 0, 191), (191, 0, 0), (0, 0, 191), (0, 0, 0))))


class CameraPeer(ClimatePeer):
    def __init__(self, stream, profile):
        super().__init__(True, stream, profile)
        config = bytearray.fromhex(self.profile["registers"]["13:34"])
        config[0xb] = 4  # Unit configuration with a rear camera.
        config[0x2b] = 8  # Front and rear parking display.
        self.profile["registers"]["13:34"] = config.hex()


def check_parking(vm, directory, peer):
    log = directory / "uart.log"

    def show(levels, visible=None):
        start = log.stat().st_size
        data = b"\0\x88" + levels.to_bytes(3, "big") + bytes((0 if visible is False else 0x60, 0, 0))
        peer.notify(0x12, 0x8b, data)
        if visible is not None:
            wait_uart(log, f"LAB AppMain camera visible={int(visible)}".encode(), start=start, vm=vm)
        wait_ticks(vm, 384)
        pixels = capture(vm, directory).split(b"\n", 3)[3]
        # Six non-overlapping inner regions of the arcs in the 800x480 M0 theme.
        return [b"".join(pixels[y * ROW + 3 * x:y * ROW + 3 * (x + 32)]
                         for y in range(top, top + 84))
                for top in (65, 333) for x in (324, 384, 442)]

    clear = show(0, True)
    for zone, level in enumerate((5, 1, 5, 5, 1, 5)):
        areas = show(level << (20 - 4 * zone))
        if [i for i in range(6) if areas[i] != clear[i]] != [zone]:
            raise RuntimeError(f"Incorrect parking indication for zone {zone}")
    colors = (b"\x8c\xc7\x42", b"\xf7\x8e\x21", b"\xff\0\0")  # Green, orange, red.
    for step, levels in enumerate((0x515515, 0x636636, 0x747747)):
        for area in show(levels):
            pixels = [area[i:i + 3] for i in range(0, len(area), 3)]
            if any((pixels.count(color) >= 40) != (i <= step) for i, color in enumerate(colors)):
                raise RuntimeError(f"Incorrect parking colors for level {levels:06x}")
    if show(0) != clear:
        raise RuntimeError("Parking zones remained lit after clearing")
    show(0, False)
    print("PASS: six parking zones, green, orange, red and clear", flush=True)


def has_pattern(body):
    return all(max(abs(p - q) for p, q in zip(body[150 * ROW + 3 * x:], colour)) <= 8 for x, colour in BARS)


def centre_black(body):
    """Where the manager writes its warning. The test picture is black there."""
    return not any(any(body[y * ROW + 3 * 170:y * ROW + 3 * 630]) for y in range(230, 266))


def picture(body):
    return has_pattern(body) and centre_black(body)


def warning(body):
    return not any(body[:80 * ROW]) and not centre_black(body) and not has_pattern(body)


def moving_block(body):
    return [x for x in range(800) if min(body[420 * ROW + 3 * x:420 * ROW + 3 * x + 3]) > 240]


def exercise(vm, directory, peer, phone, context):
    log = directory / "uart.log"

    def until(label, accept):
        deadline = time.monotonic() + 30
        while True:
            screen = capture(vm, directory)
            body = screen.split(b"\n", 3)[3]
            done = accept(body)
            if done or time.monotonic() >= deadline:
                (appmain.BUILD / f"camera-{label}.ppm").write_bytes(screen)
                if not done:
                    raise TimeoutError(f"Unexpected screen for {label}")
                print("PASS:", label, flush=True)
                return body
            time.sleep(0.1)

    def reverse(on):
        start = log.stat().st_size
        peer.notify(2, 0x31, bytes([on]))  # Simulated reverse gear, towards the guest only.
        wait_uart(log, f"LAB AppMain camera visible={int(on)}".encode(), start=start, timeout=30, vm=vm)

    def signal(on):
        rpc(vm, "qom-set", path="/machine", property="camera-signal", value=on)

    def restored(label, before):
        # The clock in the top bar can advance.
        until(label, lambda body: body[80 * ROW:] == before[80 * ROW:])

    if not peer.boot.wait(45):
        raise TimeoutError("Missing manager startup request")
    peer.notify(2, 0, bytes.fromhex(peer.profile["boot"]))
    wait_uart(log, appmain.READY, timeout=45, vm=vm)
    wait_uart(log, b"LAB AAU attach peer\n", timeout=30, vm=vm)
    wait_ticks(vm, 650)
    peer.notify(2, 4, b"\1")  # Ignition.
    wait_ticks(vm, 480)
    tap(vm, 140, 180)  # Radio tile.
    wait_ticks(vm, 680)
    radio = capture(vm, directory).split(b"\n", 3)[3]

    check_parking(vm, directory, peer)
    restored("dashboard restored after parking", radio)
    button(vm, (100, 430))  # Keep Home pressed across reverse entry and exit.
    wait_ticks(vm, 272)
    reverse(True)
    until("dashboard, no signal", warning)
    reverse(False)
    release(vm)
    wait_ticks(vm, 350)
    restored("native press cancelled after reverse", radio)

    rpc(vm, "device_add", **phone.device())
    wait_uart(log, b"LAB projection session start", timeout=60, vm=vm)
    session = DashboardPhone(phone, context)
    session.connect()
    session.open_input(session.keys)
    session.start_video()
    frames = appmain.pictures(directory)
    session.send_video(frames[0][0])
    expect_screen(vm, directory, "projection before reverse", frames[0][1])
    peer.notify(2, 0x36, b"\x03")
    session.expect_key(VOICE)

    projected = capture(vm, directory).split(b"\n", 3)[3][:80 * ROW]
    peer.temperature(43)
    wait_ticks(vm, 384)
    overlay = capture(vm, directory).split(b"\n", 3)[3][:80 * ROW]
    if overlay == projected:
        raise RuntimeError("Missing climate banner over projection")
    session.send_video(frames[1][0])  # The lower left block changes from black to green.
    until("projection updates under climate banner",
          lambda body: body[:80 * ROW] == overlay and body[400 * ROW:400 * ROW + 1200] == b"\0\xff\0" * 400)
    expect_screen(vm, directory, "projection after climate change", frames[1][1], timeout=15)
    session.send_video(frames[0][0])
    expect_screen(vm, directory, "projection reset before reverse", frames[0][1])

    button(vm, (410, 245))
    action, x, y = session.read_touch()
    if action != 0:
        raise RuntimeError("Missing touch down before reverse")
    reverse(True)
    if session.read_touch() != (1, x, y):
        raise RuntimeError("Reverse did not release a held touch")
    release(vm)
    absent = until("camera over projection, no signal", warning)
    session.send_video(frames[1][0])  # The phone keeps streaming behind the camera.
    start = log.stat().st_size
    peer.notify(2, 0x36, b"\x03")
    wait_uart(log, b"00750300 l=0000000A", start=start, vm=vm)
    tap(vm, 340, 220)
    session.ping()  # Fails if the voice key or touch reached the phone.
    signal(True)
    first = until("signal over projection", picture)
    reverse_top = banner(vm, directory)
    peer.temperature(44)
    wait_ticks(vm, 384)
    if banner(vm, directory) != reverse_top:
        raise RuntimeError("Climate banner obscured the reversing picture")
    print("PASS: climate banner over projection, reverse camera takes priority", flush=True)
    until("picture moves", lambda body: picture(body) and moving_block(body) not in ([], moving_block(first)))
    signal(False)
    until("signal lost", lambda body: body == absent)
    signal(True)
    until("signal returned", picture)
    reverse(False)
    expect_screen(vm, directory, "projection restored with the frame sent during reverse", frames[1][1])
    test_touch(vm, session, 340, 220)
    session.send_video(frames[2][0])
    expect_screen(vm, directory, "projection still updating", frames[2][1])

    rpc(vm, "device_del", id="peer")
    wait_uart(log, session.detached, vm=vm)
    wait_uart(log, b"LAB AAU attach peer", count=2, vm=vm)
    restored("dashboard restored after unplug", radio)
    reverse(True)
    until("camera over dashboard, signal", picture)
    reverse(False)
    restored("dashboard restored after picture", radio)
    peer.watchdog.clear()
    if not peer.watchdog.wait(30):
        raise TimeoutError("Missing manager watchdog after reverse")
    print("PASS: reverse camera, signal loss and return, projection and dashboard recovery", flush=True)


def run(image, sim, qemu, directory):
    command = appmain.board_command
    with patch.object(appmain, "exercise", exercise), patch.object(appmain, "Peer", CameraPeer), \
            patch.object(appmain.emmc, "from_folders", partial(display_disk, sim)), \
            patch.object(appmain, "board_command", lambda _, *args, **kwargs: command(qemu, *args, **kwargs)):
        appmain.run(image, sim, directory)


if __name__ == "__main__":
    appmain.install_exit_handlers()
    appmain.BUILD = appmain.ROOT / "build/firmware"
    image, sim, qemu = (Path(arg).resolve() for arg in sys.argv[1:])
    with tempfile.TemporaryDirectory(prefix="camera-", dir=appmain.BUILD) as tmp:
        try:
            run(image, sim, qemu, Path(tmp))
        finally:
            log = Path(tmp) / "uart.log"
            if log.is_file():
                with log.open("rb") as stream:
                    for line in stream:
                        if line.startswith((b"LAB AppMain camera", b"LAB projection ", b"qemu-")) or b"unmodelled" in line:
                            print(line.decode(errors="replace").rstrip()[:92])
