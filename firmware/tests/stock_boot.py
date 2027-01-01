# SPDX-License-Identifier: MIT
"""Boot the private 9.1.3 lab tree: the untouched LG system, then the lab dashboard over it.

Run with PYTHONPATH=tests:rom and arguments SIM KIT INSTALLED_EXE QEMU_BLUE.
Update.exe, RestoreLG.exe and rtaausb.dll are read from the folder of INSTALLED_EXE.
Use the UART0 passive QEMU build. No phone or physical device is connected.
"""
import filecmp
import json
import os
import re
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager
from hashlib import sha256
from pathlib import Path

import emmc
from aoa_peer import Phone
from appmain import READY, Peer
from boot import capture, tap, wait_ticks, wait_uart
from run import ROOT, board_command, install_exit_handlers, load_kernel

# Stock LG screens, hashed below the 80-row header because it holds the blinking clock.
LG_SCREENS = {"home": "04a2ead079a7925ea84aa5d18491b370013fd95357fb57df053fadea026d7550",
              "radio": "b1158eedace96f9479bee016c675fb9d7bf62f53aa99c18a788ca0984a7f92f7",
              "settings": "40b87fd62d327bce14cf352517d6a98dc85de96681f3493c9e98339a13f4c66e"}


def verify(stock, kit, installed):
    """Check the exact lab tree and return whether it holds a receiver identity."""
    card = Path("Storage Card")
    original = emmc.inventory(stock)
    actual = emmc.inventory(kit)
    built = {Path("Update.exe"): installed.parent / "Update.exe",
             Path("RestoreLG.exe"): installed.parent / "RestoreLG.exe", Path("Lab/Dashboard.bin"): installed,
             Path("Lab/aausb.dll"): installed.parent / "rtaausb.dll"}
    files = {*built, Path("Lab/gal-root.pem")}
    credentials = {Path("Lab/unit.pem"), Path("Lab/unit.key")}
    identity = bool(credentials.intersection(actual))
    if identity:
        files.update(credentials)
    expected = {Path("Lab"), card, *files, *(card / path for path in original)}
    if set(actual) != expected or not all(actual[name] for name in files):
        raise ValueError("Unexpected files or incomplete 9.1.3 kit")
    for path, size in original.items():
        if size is not None and not filecmp.cmp(stock / path, kit / card / path, shallow=False):
            raise ValueError(f"Unexpected change to {path}")
    for name, source in built.items():
        if not filecmp.cmp(source, kit / name, shallow=False):
            raise ValueError(f"{name} does not match the current build")
    return identity


@contextmanager
def micom_guest(sim, command, directory):
    """Run QEMU with the simulated MICOM. The guest log is directory/uart.log."""
    with Phone("micom") as serial, (directory / "uart.log").open("wb") as stream:
        serial.socket.setblocking(True)
        peer = Peer(serial.socket, json.loads((sim / "appmain.json").read_text()))
        with ThreadPoolExecutor(max_workers=1) as pool:
            with serial.guest(command, directory, stream) as vm:
                reader = pool.submit(peer.serve)
                yield vm, peer
            reader.result(timeout=5)


def boot_reply(vm, peer):
    if not peer.boot.wait(45):
        raise TimeoutError("Missing MICOM startup request")
    wait_ticks(vm, 2048, timeout=20)


def expect_lg(vm, directory, name):
    deadline = time.monotonic() + 45
    while time.monotonic() < deadline:
        pixels = capture(vm, directory).split(b"\n", 3)[3]
        if sha256(pixels[80 * 800 * 3:]).hexdigest() == LG_SCREENS[name]:
            return
        time.sleep(0.1)
    raise TimeoutError(f"Stock LG {name} screen did not appear")


def expect_watchdog(peer):
    peer.watchdog.clear()
    if not peer.watchdog.wait(30):
        raise TimeoutError("Missing manager watchdog after launch")


def exercise_lg(vm, peer, directory):
    """Answer the MICOM boot request, then prove that the stock LG home screen responds to touch."""
    boot_reply(vm, peer)
    peer.notify(2, 0, bytes.fromhex(peer.profile["boot"]))
    expect_lg(vm, directory, "home")
    wait_ticks(vm, 2048, timeout=20)
    tap(vm, 617, 330)  # Settings tile.
    expect_lg(vm, directory, "settings")
    tap(vm, 53, 450)  # Home button.
    expect_lg(vm, directory, "home")
    expect_watchdog(peer)


def exercise_dashboard(vm, peer, directory, identity):
    log = directory / "uart.log"
    boot_reply(vm, peer)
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
    expect_watchdog(peer)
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
    identity = verify(sim.parent / "root/upgrade/Storage Card", kit, installed)
    kernel = directory / "nk.raw"
    kernel.write_bytes(load_kernel(kit / "Storage Card/NK.bin"))
    disk = emmc.from_folders(directory, kit)
    command = board_command(qemu, kernel, disk, False)
    with micom_guest(sim, command, directory) as (vm, peer):
        exercise_lg(vm, peer, directory)
        data = (directory / "uart.log").read_bytes()
        if re.search(rb"(?m)^(LAB|MN) ", data) or b"Exception '" in data or b"ShowErr is running" in data:
            raise RuntimeError("Stock LG boot ran a preview or dashboard, or failed")
    print("PASS stock LG home, Settings and back, MICOM watchdog", flush=True)

    # snapshot=on left the disk untouched. Overlay the lab payload for the dashboard boot only.
    for source in (kit / "Lab").iterdir():
        name = "AppMain.exe" if source.name == "Dashboard.bin" else source.name
        emmc.tool(disk, "mcopy", "-o", "-i", f"{disk.name}@@1M", source, f"::/System/{name}")
    with micom_guest(sim, command, directory) as (vm, peer):
        exercise_dashboard(vm, peer, directory, identity)
    print("PASS lab dashboard over the original launch chain, MICOM watchdog,",
          "Google root loaded and USB receiver ready" if identity else "projection unavailable")


if __name__ == "__main__":
    install_exit_handlers()
    sim, kit, installed, qemu = (Path(arg).resolve() for arg in sys.argv[1:])
    with tempfile.TemporaryDirectory(prefix="stock-", dir=os.environ.get("TMPDIR", ROOT / "build")) as tmp:
        run(sim, kit, installed, qemu, Path(tmp))
