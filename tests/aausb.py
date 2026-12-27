#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Borrow the emulated port through AAU1: and return it to the CE storage driver."""

from pathlib import Path
from struct import unpack_from
import sys
import tempfile

import emmc
from aa_phone import make_identity
from aoa_peer import Phone, check_bad_frames, expect_hangup
from boot import insert_stick, make_stick, qmp_guest, rpc, wait_uart
from ehci import check_fixture
from guest_io import sha256
from run import ROOT, board_command, install_exit_handlers, load_kernel


def check_exports(dll):
    """Unaligned tables in a locally linked DLL can fault in CE GetProcAddressW."""
    data = dll.read_bytes()
    pe, = unpack_from("<I", data, 60)
    if data[pe:pe + 6] != b"PE\0\0\x66\x01" or data[pe + 24:pe + 26] != b"\x0b\x01":
        raise ValueError(f"{dll.name}: expected a MIPS R4000 PE32 DLL")
    sections, = unpack_from("<H", data, pe + 6)
    size, = unpack_from("<H", data, pe + 20)
    start = pe + 24 + size

    def offset(rva, length, alignment):
        for i in range(sections):
            virtual, base, raw, pos = unpack_from("<4I", data, start + i * 40 + 8)
            delta = rva - base
            if (rva % alignment == 0 and length and 0 <= delta and
                    delta + length <= min(virtual, raw) and pos + delta + length <= len(data)):
                return pos + delta
        raise ValueError(f"{dll.name}: invalid or unaligned export table at {rva:#x}")

    directory, = unpack_from("<I", data, pe + 24 + 96)
    count, named, addresses, names, ordinals = unpack_from("<5I", data, offset(directory, 40, 4) + 20)
    offset(addresses, count * 4, 4)
    offset(names, named * 4, 4)
    offset(ordinals, named * 2, 2)


def main(qemu, image):
    for bridged in (False, True):
        exchange(qemu, image, bridged)
    print("PASS: CE AAU1: negotiation, 513-byte echo (fixture and lab phone), disconnect during read "
          "and native USB handback")


def prepare_guest(directory, image, program, *files, driver="aau.dll"):
    build = ROOT / "build"
    driver = build / driver
    check_exports(driver)
    kernel = directory / "nk.raw"
    kernel.write_bytes(load_kernel(image))
    disk, (partition,) = emmc.format_disk(directory, [256])
    emmc.tool(disk, "mmd", "-i", partition, "::/System")
    emmc.tool(disk, "mcopy", "-i", partition, build / program, "::/System/UpgradeManager.exe")
    emmc.tool(disk, "mcopy", "-i", partition, driver, "::/System/aausb.dll")
    for path in files:
        emmc.tool(disk, "mcopy", "-i", partition, path, "::/System/" + path.name)
    stick = make_stick(directory)
    emmc.tool(stick, "mcopy", "-i", stick.name, "-", "::/HANDOFF.TXT", data=b"LAB-USB\n")
    return kernel, disk, stick


def prepare_phone(directory, image, rt):
    """Build a throwaway CE image paired with the Python test phone."""
    pin = directory / "phone.pin" if rt else None
    context = make_identity(directory, pin=pin)
    files = [directory / "unit.pem", directory / "unit.key"]
    if pin:
        files.append(pin)
    kernel, disk, stick = prepare_guest(directory, image, "rt/projection.exe" if rt else "projection.exe",
                                       *files, driver="rt/rtaausb.dll" if rt else "aau.dll")
    return context, kernel, disk, stick


def finish_projection(vm, log, stick, sessions):
    """The host chooses when to try storage. The dashboard keeps listening."""
    wait_uart(log, b"LAB AAU attach peer\n", count=sessions + 1, vm=vm)
    insert_stick(vm, stick)
    wait_uart(log, b"LAB projection storage OK\n", vm=vm)


def exchange(qemu, image, bridged):
    with tempfile.TemporaryDirectory(prefix="aausb-", dir=ROOT / "build") as temp:
        directory = Path(temp)
        kernel, disk, stick = prepare_guest(directory, image, "aausb-check.exe")
        before = sha256(stick)
        log = directory / "uart.log"
        command = board_command(qemu, kernel, disk, False)
        if bridged:
            check_bad_frames(command, directory)
        with Phone() as phone, log.open("wb") as stream:
            start = phone.guest if bridged else qmp_guest
            with start(command, directory, stream) as vm:
                wait_uart(log, b"LAB AAU attach peer\n", timeout=40)
                rpc(vm, "device_add", **(phone.device() if bridged else {
                    "driver": "usb-lab-aoa", "bus": "usb-bus.0", "port": "1",
                    "id": "peer", "negotiate": True}))
                if bridged:
                    frame = phone.recv_frame(timeout=15)
                    if len(frame) != 513:
                        raise RuntimeError(f"Expected the guest's 513 bytes, got {len(frame)}")
                    phone.send_frame(frame)
                wait_uart(log, b"fixture pending IN\n")
                rpc(vm, "device_del", id="peer")
                if bridged:
                    expect_hangup(phone)
                wait_uart(log, b"LAB AAU attach stick\n")
                insert_stick(vm, stick)
                wait_uart(log, b"LAB AAU OK\n")
        check_fixture(log.read_bytes(), True, (513,))
        if sha256(stick) != before:
            raise RuntimeError("The read-only USB image changed")


if __name__ == "__main__":
    install_exit_handlers()
    main(*map(Path, sys.argv[1:]))
