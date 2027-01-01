#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Report what the simulated LG 9.1.3 software does with a package on a USB stick.

Run with PYTHONPATH=tests:rom:firmware/tests and mtools on PATH. Each FILE is copied
unchanged, under its own name, to the root of a new read-only virtual stick. LG looks
for upgrade.lgu. The stick is inserted at LG Home or attached from startup.
No touch input is sent.
Guest disk writes are discarded. This never shows that LG would install a package.

Verdicts:
  same_version_refused  LG found the package and logged that both versions are equal.
  confirmation_visible  Package found and a screen listed in confirmation_screens appeared.
  detected_only         Package found, neither of the above. Review the saved screens.
  not_detected          LG saw the USB directory and reported no upgrade.lgu in this scan.
  unknown               Incomplete scan, a guest fault, no heartbeat or conflicting evidence.

No LG confirmation screen has been observed yet, so the default list is empty.
"""

import argparse
import hashlib
import json
import os
import shutil
import tempfile
from pathlib import Path

import emmc
from boot import capture, insert_stick, wait_ticks
from run import board_command, install_exit_handlers, load_kernel, regular_file
from stock_boot import LG_SCREENS, boot_reply, expect_lg, expect_watchdog, micom_guest

# Synthetic 9.1.3 eMMC from the private qemu-reference-only.tar.gz.
DISK = "23b6268466386138040270a1b0e6e6703d2ccff78576be3a7a08a9cfda5a2548"
DETECTED = b"[Upd Manager] [INFO] upgrade file exists."
SAME = b"[Upd Manager] CUR and NEW versions are same"
MOUNTED = b"[Upd Manager] MD directory exists."
ABSENT = b"[Upd Manager] No upgrade.lgu file in the MD"
FAULTS = (b"Exception '", b"ShowErr is running")


def classify(log, screens=(), confirmation_screens=()):
    """Judge the UART output and screen hashes seen after the stick was inserted."""
    # LG also prints "No upgrade.lgu file" after refusing a package: that line proves nothing.
    detected = log.rfind(DETECTED)
    if any(fault in log for fault in FAULTS):
        return "unknown"
    confirmation = not set(screens).isdisjoint(confirmation_screens)
    if detected < 0:
        if not confirmation and SAME not in log and 0 <= log.rfind(MOUNTED) < log.rfind(ABSENT):
            return "not_detected"
        return "unknown"
    if SAME in log:
        refused = SAME in log[detected:] and not confirmation
        return "same_version_refused" if refused else "unknown"
    return "confirmation_visible" if confirmation else "detected_only"


def sha256(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def probe(files, *, qemu, sim, disk, work, seconds=30, at_boot=False, confirmation_screens=()):
    """Boot LG, insert the files on a stick and return the report, also saved under work.

    Screen hashes cover the 800x480 RGB rows below the 80-row clock header.
    """
    files = [regular_file(Path(path)) for path in files]
    if len({path.name.casefold() for path in files}) != len(files):
        raise ValueError("USB file names must differ")
    qemu, disk = regular_file(Path(qemu)), regular_file(Path(disk))
    if sha256(disk) != DISK:
        raise ValueError("Expected the synthetic 9.1.3 reference disk")
    work = Path(work).resolve()
    work.mkdir(mode=0o700, parents=True, exist_ok=True)
    output = Path(tempfile.mkdtemp(prefix="lg-", dir=work))
    screens = {}
    # The kernel, stick and package copy are removed on exit. Log and screens remain.
    with tempfile.TemporaryDirectory(dir=output) as scratch:
        directory = Path(scratch)
        image, kernel = directory / "nk.bin", directory / "nk.raw"
        emmc.tool(disk, "mcopy", "-i", f"{disk}@@1M", "::/NK.bin", image)
        kernel.write_bytes(load_kernel(image))
        stick = directory / "usb.img"
        size = (sum(path.stat().st_size for path in files) >> 20) + 512  # MiB, sparse
        emmc.tool(stick, "mformat", "-i", stick.name, "-C", "-T", str(size * 2048), "-F", "::")
        for path in files:
            emmc.tool(stick, "mcopy", "-i", stick.name, path, "::/" + path.name)
        stick.chmod(0o400)
        command = board_command(qemu, kernel, disk, False, usb=stick if at_boot else None)
        uart = directory / "uart.log"
        try:
            with micom_guest(Path(sim).resolve(), command, directory) as (vm, peer):
                boot_reply(vm, peer)
                peer.notify(2, 0, bytes.fromhex(peer.profile["boot"]))
                start = 0
                if not at_boot:
                    expect_lg(vm, directory, "home")
                    start = uart.stat().st_size
                    insert_stick(vm, stick)
                for second in range(1, seconds + 1):
                    wait_ticks(vm, 1024, timeout=30)
                    frame = capture(vm, directory)
                    pixels = frame.split(b"\n", 3)[3]
                    digest = hashlib.sha256(pixels[80 * 800 * 3:]).hexdigest()
                    if digest not in screens:
                        screens[digest] = second
                        (output / f"screen-{second:03}.ppm").write_bytes(frame)
                try:
                    expect_watchdog(peer)
                    heartbeat = True
                except TimeoutError:
                    heartbeat = False
                data = uart.read_bytes()
                boot_log, log = data[:start], data[start:]
        finally:
            if uart.exists():
                shutil.copyfile(uart, output / "uart.log")
    healthy = heartbeat and not any(fault in boot_log for fault in FAULTS)
    report = {
        "verdict": classify(log, screens, confirmation_screens) if healthy else "unknown",
        "files": {path.name: sha256(path) for path in files},
        "qemu": sha256(qemu),
        "guest_seconds": seconds,
        "at_boot": at_boot,
        "heartbeat": heartbeat,
        "screens": [
            {"first_second": second, "sha256": digest, "lg_home": digest == LG_SCREENS["home"]}
            for digest, second in screens.items()
        ],
        "update_manager": [
            line.decode(errors="replace").strip()
            for line in log.splitlines()
            if b"[Upd Manager]" in line
        ],
        "output": str(output),
    }
    (output / "report.json").write_text(json.dumps(report, indent=2) + "\n")
    return report


def main():
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("files", nargs="+", type=Path, metavar="FILE")
    parser.add_argument("--qemu", required=True, type=Path, help="instrumented MediaNav QEMU")
    parser.add_argument("--sim", required=True, type=Path, help="MICOM simulator directory")
    parser.add_argument("--disk", required=True, type=Path, help="reference emmc.img")
    parser.add_argument("--work", required=True, type=Path, help="private output directory")
    parser.add_argument("--at-boot", action="store_true", help="attach the stick before power-on")
    parser.add_argument("--seconds", type=int, default=30, help="guest seconds to observe")
    print(json.dumps(probe(**vars(parser.parse_args())), indent=2))


if __name__ == "__main__":
    install_exit_handlers()
    os.umask(0o077)
    main()
