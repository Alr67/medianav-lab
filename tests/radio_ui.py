# SPDX-License-Identifier: MIT
"""Observe the unmodified read-only dashboard while a CE process publishes RDS."""

from pathlib import Path
import sys
import tempfile

import emmc
from boot import capture, qmp_guest, tap, wait_ticks, wait_uart
from run import ROOT, board_command, install_exit_handlers, load_kernel


def check(vm, directory, log):
    frames = {}
    for step in ("waiting", "first", "weather", "fallback", "long", "missing"):
        wait_uart(log, f"LAB RADIO {step}\n".encode(), timeout=30, vm=vm)
        wait_ticks(vm, 1100)  # Two opportunities for the 500 ms UI timer.
        if step == "waiting":
            tap(vm, 300, 430)
            wait_ticks(vm, 300)
        frames[step] = capture(vm, directory)
    if frames["waiting"] != frames["missing"] or len(set(frames.values())) != 5:
        raise RuntimeError("Missing station update or stale data after the producer closed")
    # Only the programme changes between the first two broadcasts.
    top = len(b"P6\n800 480\n255\n") + 800 * 3 * 195
    if frames["first"][:top] != frames["weather"][:top] or frames["first"][:top] == frames["fallback"][:top]:
        raise RuntimeError("Station header changed on RadioText update or persisted with RDS off")
    tap(vm, 714, 46)
    wait_uart(log, b"LAB RADIO OK\n", vm=vm)


def main(qemu, image):
    build = ROOT / "build"
    with tempfile.TemporaryDirectory(prefix="radio-", dir=build) as tmp:
        directory = Path(tmp)
        kernel = directory / "nk.raw"
        kernel.write_bytes(load_kernel(image))
        disk, (partition,) = emmc.format_disk(directory, [256])
        emmc.tool(disk, "mmd", "-i", partition, "::/System")
        for exe, name in (("radio-check", "UpgradeManager"), ("medianav-radio", "ReadFM")):
            emmc.tool(disk, "mcopy", "-i", partition, build / f"{exe}.exe", f"::/System/{name}.exe")
        log = directory / "uart.log"
        command = board_command(qemu, kernel, disk, False)
        with log.open("wb") as stream, qmp_guest(command, directory, stream) as vm:
            check(vm, directory, log)
    print("PASS: CE radio mapping absence, read-only FM/RDS updates and producer exit")


if __name__ == "__main__":
    install_exit_handlers()
    main(Path(sys.argv[1]), Path(sys.argv[2]))
