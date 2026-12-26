#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Run the upstream EHCI host on a synthetic MIPS guest without CE or a phone."""

from pathlib import Path
import sys
import tempfile

from board import run_guest
from run import board_command, install_exit_handlers


def check_fixture(trace, negotiated, sizes):
    events = [line for line in trace.splitlines() if line.startswith(b"fixture ")]
    expected = []
    if negotiated:
        expected = [b"fixture AOA request 51",
                    *(f"fixture AOA request 52 index {i}".encode() for i in range(6)),
                    b"fixture AOA request 53", b"fixture detached", b"fixture reattached as AOA"]
    for size in sizes:
        for direction in ("OUT", "IN"):
            expected.append(f"fixture {direction} {size}".encode())
            if size and size % 512 == 0:
                expected.append(f"fixture {direction} 0".encode())
    expected.append(b"fixture pending IN")
    if events != expected:
        raise RuntimeError(f"Unexpected synthetic USB events: {events!r}")


def main(qemu, kernel):
    with tempfile.TemporaryDirectory(prefix="ehci-", dir="build") as tmp:
        directory = Path(tmp).resolve()
        command = board_command(qemu, kernel, None, False)
        run_guest(command, directory, b"PASS EHCI_NODEV idle\n")
        stick = directory / "stick.img"
        with stick.open("wb") as disk:
            disk.truncate(1 << 20)
        storage = board_command(qemu, kernel, None, False, usb=stick)
        run_guest(storage, directory, b"PASS EHCI_NOAOA idle\n")
        for mode in ("off", "on"):
            device = "usb-lab-aoa,id=peer,bus=usb-bus.0,port=1,negotiate=" + mode
            trace = run_guest(command + ["-device", device], directory, b"PASS AOA echo idle\n",
                              on_uart=(b"fixture pending IN\n", b"device_del peer\n"))
            check_fixture(trace, mode == "on", (13, 512, 513, 1024, 16384, 0))
    print("PASS: EHCI empty port, storage, ready and negotiated AOA echo, timeout, unplug and idle handback")


if __name__ == "__main__":
    install_exit_handlers()
    main(*map(Path, sys.argv[1:]))
