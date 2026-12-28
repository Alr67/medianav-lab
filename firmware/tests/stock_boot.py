# SPDX-License-Identifier: MIT
"""Boot the complete private 9.1.3 kit with or without a receiver identity.

Run with PYTHONPATH=tests:rom and arguments SIM KIT INSTALLED_EXE QEMU_BLUE.
Use the UART0 passive QEMU build. No phone or physical device is connected.
"""
from concurrent.futures import ThreadPoolExecutor
import filecmp
import json
import os
from pathlib import Path
import sys
import tempfile
import time

import emmc
from aoa_peer import Phone
from appmain import Peer, READY
from boot import capture, wait_ticks, wait_uart
from run import ROOT, board_command, install_exit_handlers, load_kernel


def verify(stock, kit, installed):
    card = kit / "Storage Card"
    original = emmc.inventory(stock)
    actual = emmc.inventory(card)
    app = Path("System/AppMain.exe")
    backup = Path("System/AppMain.lg")
    extras = {backup, Path("System/aausb.dll"), Path("System/gal-root.pem")}
    credentials = {Path("System/unit.pem"), Path("System/unit.key")}
    identity = bool(credentials.intersection(actual))
    if identity:
        extras.update(credentials)
    if set(actual) != set(original) | extras or not all(actual[name] for name in extras):
        raise ValueError("Unexpected files or incomplete 9.1.3 kit")
    for path, size in original.items():
        target = backup if path == app else path
        if size is not None and not filecmp.cmp(stock / path, card / target, shallow=False):
            raise ValueError(f"Unexpected change to {target}")
    if not filecmp.cmp(installed, card / app, shallow=False):
        raise ValueError("Kit does not contain the installed dashboard build")
    return card, identity


def exercise(vm, peer, directory, identity):
    log = directory / "uart.log"
    if not peer.boot.wait(45):
        raise TimeoutError("Missing MICOM startup request")
    wait_ticks(vm, 2048)
    if READY in log.read_bytes():
        raise RuntimeError("Dashboard started before the simulated MICOM boot response")
    peer.notify(2, 0, bytes.fromhex(peer.profile["boot"]))
    # wait_uart rejects the expected projection failure on a kit without unit credentials.
    deadline = time.monotonic() + 45
    while READY not in log.read_bytes():
        if vm.poll() is not None or time.monotonic() >= deadline:
            raise RuntimeError("Dashboard did not start with the original launcher")
        time.sleep(0.1)
    if identity:
        wait_uart(log, b"LAB AAU attach peer\n", timeout=30, vm=vm)
    peer.watchdog.clear()
    if not peer.watchdog.wait(30):
        raise TimeoutError("Missing manager watchdog after launch")
    wait_ticks(vm, 1024)
    data = log.read_bytes()
    required = (br"lab appmain path=\storage card\system\appmain.exe",
                b"lab appmain manager=1 camera=1", b"lab bluetooth listener=1",
                b"lab rt trust google root" if identity else b"lab projection fail init")
    if not all(event in data.lower() for event in required):
        raise RuntimeError("Missing dashboard, manager, Bluetooth or projection evidence")
    unexpected = (b"LAB projection FAIL",) if identity else (b"LAB RT trust ", b"LAB AAU attach peer")
    if any(event in data for event in (b"Exception '", b"ShowErr is running", b"LAB AppMain FAIL",
                                       b"LAB projection quit", *unexpected)):
        raise RuntimeError("Unexpected guest failure, exit or projection startup")
    frame = capture(vm, directory)
    if not frame.startswith(b"P6\n800 480\n255\n") or len(set(frame.split(b"\n", 3)[3])) < 8:
        raise RuntimeError("Expected a nonblank 800x480 display")


def run(sim, kit, installed, qemu, directory):
    card, identity = verify(sim.parent / "root/upgrade/Storage Card", kit, installed)
    kernel = directory / "nk.raw"
    kernel.write_bytes(load_kernel(card / "NK.bin"))
    disk = emmc.from_folders(directory, kit)
    command = board_command(qemu, kernel, disk, False)
    with Phone("micom") as serial, (directory / "uart.log").open("wb") as stream:
        serial.socket.setblocking(True)
        peer = Peer(serial.socket, json.loads((sim / "appmain.json").read_text()))
        with ThreadPoolExecutor(max_workers=1) as pool:
            with serial.guest(command, directory, stream) as vm:
                reader = pool.submit(peer.serve)
                exercise(vm, peer, directory, identity)
            reader.result(timeout=5)
    print("PASS original launch chain, installed dashboard, MICOM watchdog,",
          "Google root loaded and USB receiver ready" if identity else "projection unavailable")


if __name__ == "__main__":
    install_exit_handlers()
    sim, kit, installed, qemu = (Path(arg).resolve() for arg in sys.argv[1:])
    with tempfile.TemporaryDirectory(prefix="stock-", dir=os.environ.get("TMPDIR", ROOT / "build")) as tmp:
        run(sim, kit, installed, qemu, Path(tmp))
