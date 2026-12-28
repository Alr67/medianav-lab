#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Exercise the replacement UI in a disposable guest with a private manager and launcher."""
from concurrent.futures import ThreadPoolExecutor
from functools import reduce
from hashlib import sha256
import json
from operator import xor
from pathlib import Path
import shutil
import sys
import tempfile
import threading

import emmc
from aa_phone import Session, make_identity
from aausb import check_exports
from aoa_peer import Phone
from boot import capture, expect_screen, rpc, tap, wait_ticks, wait_uart
from projection import expect_night, pictures
from run import ROOT, board_command, install_exit_handlers, load_kernel

BUILD = ROOT / "build"
READY = b"LAB AppMain window ready\n"


class Peer:
    """Minimal serial fixture on an unnamed local socket. No host serial device."""
    def __init__(self, stream, profile):
        self.stream = stream
        self.profile = profile
        self.lock = threading.Lock()
        self.boot = threading.Event()
        self.watchdog = threading.Event()

    def send(self, data):
        with self.lock:
            self.stream.sendall(data)

    def notify(self, route, code, payload):
        frame = bytes((0xaa, route, code, len(payload))) + payload
        self.send(frame + bytes((reduce(xor, frame),)))

    def serve(self):
        with self.stream.makefile("rb") as wire:
            while header := wire.read(4):
                if len(header) != 4 or header[0] != 0xaa or header[3] > 64:
                    raise ValueError("Invalid MICOM frame")
                _, route, code, size = header
                body = wire.read(size + 1)
                if len(body) != size + 1 or reduce(xor, header + body):
                    raise ValueError("Invalid MICOM length or checksum")
                if route & 15 == 5:
                    if size != 4 or code > 64:
                        raise ValueError("Invalid register read")
                    key = f"{route >> 4}:{int.from_bytes(body[:-1], 'little')}"
                    data = bytes.fromhex(self.profile["registers"].get(key, ""))
                    self.notify(route | 8, code, data[:code].ljust(code, b"\0"))
                else:
                    self.send(b"\xa6")
                    if route == 0x11 and code == 0xff:
                        self.watchdog.set()
                    if route == 0x11 and code == 0:
                        self.boot.set()


def stage(sim, directory):
    system = sim.parent / "root/upgrade/Storage Card/System"
    target = directory / "backup/Storage Card/System"
    target.mkdir(parents=True)
    for name in ("MicomManager.exe", "CmnDll.dll", "RVC.dll", "EchoCanceller.dll",
                 "sse_int.dll", "arkamys_default.dat", "radparam.bin"):
        shutil.copyfile(system / name, target / name)
    manager = sha256((target / "MicomManager.exe").read_bytes()).hexdigest()
    if manager != "91668e64c7d428aad2cb430db558d9f49670178953765e6d09d570a226fcd5e8":
        raise ValueError("Expected the original 9.1.3 manager")
    shutil.copytree(system / "data", target / "data")
    shutil.copyfile(sim / "probe.exe", target / "UpgradeManager.exe")
    shutil.copyfile(BUILD / "rt/AppMain.exe", target / "AppMain.exe")
    check_exports(BUILD / "rt/rtaausb.dll")
    shutil.copyfile(BUILD / "rt/rtaausb.dll", target / "aausb.dll")
    context = make_identity(target, pin=target / "phone.pin")
    return emmc.from_folders(directory, directory / "backup"), context


PANEL_DIGESTS = {
    "temperature": "4d1fc54b4caff22e638aac807743c12bbaf1d1b961c953f2dc0eed52df929024",
    "unavailable": "6ed1d5b5d42e6fbb5dfcef46179f99040da90e9e85c23f89eb3e2e25f8ffdf54",
}


def exercise(vm, directory, peer, phone, context, *, panels=PANEL_DIGESTS):
    log = directory / "uart.log"
    if not peer.boot.wait(45):
        raise TimeoutError("Missing manager startup request")
    wait_ticks(vm, 2048)
    if READY in log.read_bytes():
        raise RuntimeError("Dashboard started before the simulated boot reply")
    peer.notify(2, 0, bytes.fromhex(peer.profile["boot"]))
    wait_uart(log, READY, timeout=45, vm=vm)
    wait_uart(log, b"LAB AAU attach peer\n", timeout=30, vm=vm)
    uart = log.read_bytes().lower()
    if (br"lab appmain path=\storage card\system\appmain.exe" not in uart or
            b"lab appmain manager=1 camera=1" not in uart):
        raise RuntimeError("Unexpected AppMain path or missing manager/camera window")

    def record(label):
        wait_ticks(vm, 320)
        screen = capture(vm, directory)
        (BUILD / f"appmain-{label}.ppm").write_bytes(screen)
        print(label, sha256(screen).hexdigest(), flush=True)
        return screen

    row = 800 * 3

    def check_panel(label):
        # Only the notification strip, from the verified 800 x 480 CE rendering.
        panel = record(label).split(b"\n", 3)[3][324 * row:383 * row]
        if sha256(panel).hexdigest() != panels[label]:
            raise RuntimeError(f"Unexpected MICOM panel for {label}: {sha256(panel).hexdigest()}")

    peer.notify(2, 4, b"\x01")
    wait_uart(log, b"LAB AppMain 0x8064 w=00820300 l=00000001", vm=vm)
    ignition = record("ignition")
    # Group 2 incoming illumination notification. No vehicle command is sent.
    peer.notify(2, 0x33, b"\x01")
    wait_uart(log, b"LAB AppMain lights=1 ignition=1", vm=vm)
    wait_uart(log, b"LAB AppMain 0x8064 w=007F0300", vm=vm)
    night = record("night")
    if ignition[-row:] == night[-row:]:
        raise RuntimeError("Lights did not change the dashboard theme")
    peer.notify(0x12, 0x81, bytes((0, 0, 62)))
    wait_uart(log, b"LAB AppMain 0x8064 w=00C90300 l=00001601", vm=vm)
    check_panel("temperature")
    peer.notify(0x12, 0x81, bytes((0, 0, 255)))
    wait_uart(log, b"LAB AppMain 0x8064 w=00C90300 l=0001A201", vm=vm)
    check_panel("unavailable")

    frame, digest = pictures(directory)[0]
    rpc(vm, "device_add", **phone.device())
    wait_uart(log, b"LAB projection session start", timeout=60, vm=vm)
    session = Session(phone, context)
    session.connect()
    session.open_input()
    expect_night(session, True, subscribe=True)
    session.start_video()
    session.send_video(frame)
    expect_screen(vm, directory, "phone automatically projected", digest)
    peer.notify(2, 0x33, b"\x00")
    wait_uart(log, b"LAB AppMain lights=0 ignition=1", count=2, vm=vm)
    expect_night(session, False)
    expect_screen(vm, directory, "projection stays visible when lights switch", digest)
    rpc(vm, "device_del", id="peer")
    wait_uart(log, session.detached, vm=vm)
    wait_uart(log, b"LAB AAU attach peer", count=2, vm=vm)
    wait_ticks(vm, 620)
    radio = record("radio")
    tap(vm, 100, 430)
    home = record("day")
    if home[-row:] != ignition[-row:]:
        raise RuntimeError("The home screen did not return to day mode")
    tap(vm, 140, 180)
    if radio == home or radio != record("manual"):
        raise RuntimeError("Unplug and the home tile must reach the same radio page")
    peer.watchdog.clear()
    if not peer.watchdog.wait(30):
        raise TimeoutError("Missing manager watchdog after launch")
    print("PASS: AppMain boot, MICOM notifications, lights, projection, radio and watchdog")


def run(image, sim, directory):
    disk, context = stage(sim, directory)
    kernel = directory / "nk.raw"
    kernel.write_bytes(load_kernel(image))
    cmd = board_command(sim / "build/qemu/qemu-system-mipsel", kernel, disk, False)
    log = directory / "uart.log"
    with Phone() as phone, Phone("micom") as serial, log.open("wb") as stream:
        serial.socket.setblocking(True)
        peer = Peer(serial.socket, json.loads((sim / "appmain.json").read_text()))
        with ThreadPoolExecutor(max_workers=1) as pool:
            with phone.guest(cmd, directory, stream, serial) as vm:
                receiver = pool.submit(peer.serve)
                exercise(vm, directory, peer, phone, context)
            receiver.result(timeout=5)


if __name__ == "__main__":
    install_exit_handlers()
    with tempfile.TemporaryDirectory(prefix="appmain-", dir=BUILD) as tmp:
        try:
            run(Path(sys.argv[1]), Path(sys.argv[2]).resolve(), Path(tmp))
        finally:
            log = Path(tmp) / "uart.log"
            if log.exists():
                for line in log.read_bytes().splitlines():
                    if line.startswith((b"LAB AppMain ", b"LAB AAU ", b"LAB RT ", b"LAB projection ")):
                        print(line.decode(errors="replace")[:92])
