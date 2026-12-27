#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Reproduce the session failures in the pinned RT core, separately from acceptance tests."""
from pathlib import Path
import sys
import tempfile

from aa_phone import INPUT, MIC, Session, fields
from aausb import prepare_phone
from aoa_peer import Phone, phone_guest, usb_device
from boot import rpc, tap, wait_ticks, wait_uart
from run import ROOT, board_command, install_exit_handlers


def run(qemu, image, directory):
    context, kernel, disk, _ = prepare_phone(directory, image, True)
    log = directory / "uart.log"
    command = board_command(qemu, kernel, disk, False, mic_tone=True)
    with phone_guest(command, directory, log) as (vm, path):
        wait_uart(log, b"LAB AAU attach peer\n", timeout=45, vm=vm)
        rpc(vm, "device_add", **usb_device())
        for i, (probe, code) in enumerate((("mic-setup", -9), ("rebind", -4), ("late-ack", -3))):
            if i:
                tap(vm, 536, 46)  # Relancer, same connected phone.
            offset = wait_uart(log, b"LAB projection session start\n", count=i + 1, timeout=45, vm=vm)
            with Phone(path=path) as phone:
                session = Session(phone, context, rt=True)
                session.connect()
                if probe == "mic-setup":
                    session.open_channel(MIC)
                    session.send(MIC, 0x8000, b"\x08\x01")  # PCM
                elif probe == "rebind":
                    session.open_input((87,))
                    session.send(INPUT, 0x8002, bytes((10, 3, 88, 85, 87)))
                else:
                    session.open_channel(MIC)
                    session.microphone(True)
                    stream = fields(session.expect(MIC, 0x8001))[1]
                    session.expect(MIC, 0)
                    session.microphone(False)
                    session.send(MIC, 0x8004, bytes((8, stream, 16, 1)))
                wait_uart(log, f"LAB RT result {code}\n".encode(), start=offset, vm=vm, timeout=5)
                print(f"Reproduced {probe}: session ended with {code}", flush=True)
                wait_ticks(vm, 500)


if __name__ == "__main__":
    install_exit_handlers()
    with tempfile.TemporaryDirectory(prefix="rt-limits-", dir=ROOT / "build") as tmp:
        run(Path(sys.argv[1]), Path(sys.argv[2]), Path(tmp))
