# SPDX-License-Identifier: MIT
"""Use the dashboard during a slow CE directory search and unplug mid-search."""
from pathlib import Path
import sys
import tempfile
from unittest.mock import patch

import appmain
from boot import capture, insert_stick, make_stick, rpc, rtc, tap, wait_ticks, wait_uart
from tuner import TunerPeer, audio_disk


def prepare(directory):
    stick = make_stick(directory)
    # Reverse directory order exercises the bounded, sorted track list.
    for stop in range(8192, 0, -128):
        names = [directory / f"S{i:07}.wav" for i in range(stop - 1, stop - 129, -1)]
        for path in names:
            path.touch()
        appmain.emmc.tool(stick, "mcopy", "-i", stick.name, *names, "::/")
        for path in names:
            path.unlink()
    replacement = directory / "replacement"
    replacement.mkdir()
    other = make_stick(replacement)
    appmain.emmc.tool(other, "mcopy", "-i", other.name, "-", "::/New.wav", data=b"listing only")
    return stick, other


def run(image, sim, directory):
    stick, other = prepare(directory)

    def exercise(vm, folder, peer, _phone, _context):
        log = folder / "uart.log"
        if not peer.boot.wait(60):
            raise TimeoutError("Missing manager startup")
        peer.notify(2, 0, bytes.fromhex(peer.profile["boot"]))
        wait_uart(log, appmain.READY, timeout=60, vm=vm)
        wait_uart(log, b"LAB AAU attach peer", vm=vm)
        wait_ticks(vm, 640)
        tap(vm, 490, 424)
        insert_stick(vm, stick)
        start = wait_uart(log, b"scanning=1", timeout=60, vm=vm)
        peer.notify(2, 0x36, b"\x03")
        pressed = wait_uart(log, b"00750300 l=0000000A", start=start, vm=vm)
        done = wait_uart(log, b"scanning=0 partial=1", timeout=90, start=start, vm=vm)
        if pressed >= done or b"USB tracks=128 " not in log.read_bytes()[start:done]:
            raise RuntimeError("The initial scan blocked the key or published an invalid track count")
        tap(vm, 365, 112)
        wait_ticks(vm, 320)
        (appmain.BUILD / "feature-usb-partial.ppm").write_bytes(capture(vm, folder))
        tap(vm, 88, 111)
        wait_ticks(vm, 256)

        before = rtc(vm)
        tap(vm, 565, 112)
        start = wait_uart(log, b"scanning=1", start=done, vm=vm)
        peer.notify(2, 0x36, b"\x04")
        pressed = wait_uart(log, b"00750300 l=0000000B", start=start, vm=vm)
        ticks = (rtc(vm) - before) & 0xffffffff

        def swap(replacement, after):
            rpc(vm, "device_del", id="lab-usb")
            removed = wait_uart(log, b"USB tracks=0 track=-1 state=0 error=1", start=after, vm=vm)
            wait_uart(log, b"LAB AAU attach peer", start=after, vm=vm)
            rpc(vm, "blockdev-del", **{"node-name": "reinserted"})
            insert_stick(vm, replacement)
            return removed

        removed = swap(other, pressed)
        if b"USB tracks=128 " in log.read_bytes()[start:removed]:
            raise RuntimeError("The rescan finished before the unplug test")
        loaded = wait_uart(log, b"USB tracks=1 track=-1 state=0 error=0", start=removed, timeout=60, vm=vm)
        wait_ticks(vm, 1024)
        if b"USB tracks=128 " in log.read_bytes()[removed:]:
            raise RuntimeError("A stale scan replaced the new stick's track list")
        print(f"PASS: steering during USB scan, eject and replacement. Tap to key in {ticks} guest RTC ticks")

        tap(vm, 680, 424)
        tap(vm, 686, 309)  # System page.
        removed = swap(stick, loaded)
        scanning = wait_uart(log, b"scanning=1", start=removed, timeout=60, vm=vm)
        tap(vm, 676, 112)  # Quit while CE is listing the large folder.
        end = wait_uart(log, b"LAB projection quit\n", start=scanning, timeout=60, vm=vm)
        if b"scanning=0" in log.read_bytes()[scanning:end]:
            raise RuntimeError("The scan ended before the dashboard was closed")
        print("PASS: dashboard shutdown during an active USB scan")

    with (patch.object(appmain, "exercise", exercise), patch.object(appmain, "Peer", TunerPeer),
          patch.object(appmain.emmc, "from_folders", audio_disk)):
        appmain.run(image, sim, directory)


if __name__ == "__main__":
    appmain.install_exit_handlers()
    appmain.BUILD = appmain.ROOT / "build/firmware"
    with tempfile.TemporaryDirectory(prefix="usb-scan-", dir=appmain.BUILD) as tmp:
        run(Path(sys.argv[1]), Path(sys.argv[2]).resolve(), Path(tmp))
