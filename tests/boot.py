# SPDX-License-Identifier: MIT
"""Exercise Explorer or the demo through the CE kernel, display and touch drivers."""

import argparse
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import re
import select
import subprocess
import tempfile
import time

from run import install_exit_handlers, board_command, load_kernel, make_demo


def rpc(vm, command, **arguments):
    vm.stdin.write(json.dumps({"execute": command, "arguments": arguments}).encode() + b"\n")
    while select.select([vm.stdout], [], [], 5)[0]:
        line = vm.stdout.readline()
        if not line:
            raise EOFError(f"QEMU exited while handling {command}")
        # With icount alignment QEMU also writes its drift warning to stdout.
        if line.startswith(b"Warning: The guest is now late by "):
            print(line.decode().strip(), flush=True)
            continue
        response = json.loads(line)
        if "error" in response:
            raise RuntimeError(response["error"])
        if "return" in response:
            return response["return"]
    raise TimeoutError(f"No response to {command}")


def wait_uart(path, event, count=1, timeout=15, *, vm=None, interval=0.05, start=0):
    """Return the offset after the latest match. Interactive retries can wait for a tap indefinitely."""
    deadline = time.monotonic() + timeout if timeout is not None else float("inf")
    size = start
    while time.monotonic() < deadline:
        if path.stat().st_size != size:
            with path.open("rb") as stream:
                stream.seek(start)
                log = stream.read()
            size = start + len(log)
            if b"Exception '" in log or b"ShowErr is running" in log:
                raise RuntimeError("Guest exception")
            if re.search(rb"^LAB \w+ FAIL", log, re.M):
                raise RuntimeError("Guest reported a failed check")
            if log.count(event) >= count:
                return start + log.rindex(event) + len(event)
        if vm is not None and vm.poll() is not None:
            raise EOFError("QEMU exited before the guest event")
        time.sleep(interval)
    raise TimeoutError(f"Missing guest event {event!r} #{count}")


def button(vm, point):
    events = [
        {"type": "abs", "data": {"axis": axis, "value": pos * 32767 // last}}
        for axis, pos, last in zip("xy", point, (799, 479))
    ]
    events.append({"type": "btn", "data": {"button": "left", "down": True}})
    rpc(vm, "input-send-event", events=events)


def release(vm):
    rpc(vm, "input-send-event", events=[
        {"type": "btn", "data": {"button": "left", "down": False}}
    ])


def rtc(vm):
    # This CE image runs the Au13xx RTC at 1024 Hz, including guest idle time.
    value = rpc(vm, "human-monitor-command", **{"command-line": "xp /1wx 0x10900058"})
    return int(value.split()[-1], 16)


def wait_ticks(vm, ticks, *, timeout=5):
    start = rtc(vm)
    deadline = time.monotonic() + timeout
    while (rtc(vm) - start) & 0xFFFFFFFF < ticks:
        if time.monotonic() >= deadline:
            raise TimeoutError("Guest RTC did not advance enough")
        time.sleep(0.01)


def tap(vm, x, y):
    button(vm, (x, y))
    wait_ticks(vm, 103)  # The CE driver needs about 50 ticks to accept a press.
    release(vm)
    wait_ticks(vm, 24)  # Let CE sample the release before the next press.


def capture(vm, directory):
    screen = directory / "frame.ppm"
    rpc(vm, "screendump", filename=str(screen))
    return screen.read_bytes()


def expect_screen(vm, directory, label, *expected, timeout=5):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        time.sleep(0.10)
        digest = hashlib.sha256(capture(vm, directory)).hexdigest()
        if digest in expected:
            print(f"Matched {label}", flush=True)
            return digest
    raise TimeoutError(f"{label} did not match. Last screen SHA-256 {digest}")


def double_click(vm, point):
    for _ in range(2):
        tap(vm, *point)


def exercise_desktop(vm, directory, usb_folder=None):
    # Reference hashes for the documented CE build with no eMMC attached.
    desktop = "7eca37cd4920dee087cb7199b9ca0348d285803a711c9bf1a96024a02cf42d41"
    selected = "dc658339244d8aa0d9dab99d199d0fba6521a5014dc583389d46cc02b534fbeb"
    expect_screen(vm, directory, "Windows CE desktop", desktop, timeout=30)
    # Explorer can reset the selection once during USB discovery. Only repeat
    # a single tap on the unchanged desktop, outside the double-click window.
    for attempt in range(2):
        tap(vm, 37, 93)
        if not attempt:
            wait_ticks(vm, 615)
            if hashlib.sha256(capture(vm, directory)).hexdigest() == desktop:
                continue
        expect_screen(vm, directory, "Recycle Bin selection", selected)
        break
    double_click(vm, (37, 19))
    if not usb_folder:
        expect_screen(vm, directory, "My Device folder",
                      "4b6608b215e0a6de2c29b365ad0647115dcc5faf87e596a63fed7e380b988fa2")
        return
    # Explorer appends MD when it mounts after the folder opens. Otherwise it sorts by name.
    layouts = {
        "05ca33bba16730f38718a214d6b37878aeefb9555d9c20d6d779bd94e1f08914": (186, 69),
        "03c4036f7c1cd3dd066da3d05ca67beeee700a630cdc2fc80d2930ab4297d292": (636, 69),
    }
    folder = expect_screen(vm, directory, "My Device with USB", *layouts, timeout=15)
    double_click(vm, layouts[folder])
    expect_screen(vm, directory, "USB folder", usb_folder)
    # Explorer paints the folder before it accepts a double-click on its files.
    wait_ticks(vm, 205)
    double_click(vm, (32, 70))


def exercise_demo(vm, directory):
    frames = json.loads(subprocess.check_output(["node", "tests/compare.mjs", "--reference"]))
    for index, frame in enumerate(frames):
        tap = frame["tap"]
        if tap:
            button(vm, tap)
        expect_screen(vm, directory, f"frame {index} ({tap or 'home'})",
                      frame["sha256"], timeout=5 if tap else 30)
        if tap:
            release(vm)
            wait_ticks(vm, 103)


def exercise_gps(qemu, image, directory):
    screens = json.loads(subprocess.check_output(["node", "tests/compare.mjs", "--gps"]))
    kernel = directory / "nk.raw"
    kernel.write_bytes(load_kernel(image))
    disk = make_demo(directory, Path("build/medianav-gps.exe"))
    command = board_command(qemu, kernel, disk, False)
    fixes = screens["fixes"]
    with qmp_guest(command, directory, None) as vm:
        def signal(enabled):
            rpc(vm, "qom-set", path="/machine", property="gps-sim", value=enabled)

        expect_screen(vm, directory, "GPS dashboard", screens["home"], timeout=30)
        tap(vm, 310, 305)
        wait_ticks(vm, 1600)
        expect_screen(vm, directory, "waiting without a signal", screens["waiting"])
        signal(True)
        first = expect_screen(vm, directory, "simulated position", *fixes[:-3])
        second = fixes.index(first)
        expect_screen(vm, directory, "next UTC second", fixes[second + 1])
        signal(False)
        expect_screen(vm, directory, "position cleared on signal loss", screens["waiting"], timeout=10)
        signal(True)
        resumed = expect_screen(vm, directory, "reacquired position", *fixes[second + 2:-1])
        tap(vm, 112, 305)
        expect_screen(vm, directory, "home after closing COM4", screens["home"])
        wait_ticks(vm, 1600)
        tap(vm, 310, 305)
        expect_screen(vm, directory, "fresh fix after reopening", *fixes[fixes.index(resumed) + 1:])
        tap(vm, 112, 305)
        expect_screen(vm, directory, "home", screens["home"])


def make_stick(directory):
    stick = directory / "stick.img"
    subprocess.run(["mformat", "-i", str(stick), "-C", "-T", "131072", "-F", "::"], check=True)
    return stick


def insert_stick(vm, stick):
    rpc(vm, "blockdev-add", **{
        "driver": "raw", "node-name": "reinserted", "read-only": True,
        "file": {"driver": "file", "filename": str(stick)},
    })
    rpc(vm, "device_add", driver="usb-storage", drive="reinserted",
        removable=True, bus="usb-bus.0", port="1", id="lab-usb")


def guest(qemu, image, directory, *, desktop, stick=None, audio="none", player=None, log=None):
    kernel = directory / "nk.raw"
    kernel.write_bytes(load_kernel(image))
    disk = None if desktop else make_demo(directory, player=player)
    command = board_command(qemu, kernel, disk, False, desktop=desktop, usb=stick, audio=audio)
    return qmp_guest(command, directory, log)


@contextmanager
def qmp_guest(command, directory, log, *, pass_fds=()):
    with subprocess.Popen(command + ["-qmp", "stdio"], stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE, stderr=log, bufsize=0, pass_fds=pass_fds,
                          env={**os.environ, "TMPDIR": str(directory)}) as vm:
        try:
            rpc(vm, "qmp_capabilities")
            yield vm
            if vm.poll() is None:
                rpc(vm, "quit")
            if vm.wait(timeout=5):
                raise RuntimeError(f"QEMU exited with {vm.returncode}")
        finally:
            if vm.poll() is None:
                vm.kill()
                vm.wait(timeout=5)


def main(qemu, image, desktop, usb, gps=False):
    with tempfile.TemporaryDirectory(dir="build") as tmp:
        directory = Path(tmp).resolve()
        if gps:
            exercise_gps(qemu, image, directory)
            return
        stick = None
        if usb:
            stick = make_stick(directory)
            subprocess.run(["mcopy", "-i", str(stick), "build/medianav.exe", "::/Lab.exe"], check=True)
        with guest(qemu, image, directory, desktop=desktop or usb, stick=stick) as vm:
            if desktop:
                exercise_desktop(vm, directory)
                return
            if usb:
                exercise_desktop(vm, directory,
                                 "4d96febb577c86b7acb7367c7af2ba0bccf82628e43d9df633b8fc58230bc7c6")
            exercise_demo(vm, directory)
            if usb:
                tap(vm, 714, 46)
                expect_screen(vm, directory, "return to Explorer",
                              "e997c2b897b7e2e043dd7e2ecb8422135f368ff6e335683785323b2c2c707cd5")


if __name__ == "__main__":
    install_exit_handlers()
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("qemu", type=Path)
    parser.add_argument("image", type=Path)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--desktop", action="store_true")
    mode.add_argument("--usb", action="store_true")
    mode.add_argument("--gps", action="store_true")
    options = parser.parse_args()
    main(options.qemu, options.image, options.desktop, options.usb, options.gps)
