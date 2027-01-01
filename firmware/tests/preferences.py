# SPDX-License-Identifier: MIT
"""Cold boots on the same freshly generated test eMMC, including a torn record."""
import struct
import subprocess
import sys
import tempfile
import time
import zlib
from pathlib import Path
from unittest.mock import patch

import appmain
import tuner
from boot import capture, rpc, tap, wait_ticks, wait_uart


def checkpoint(vm, disk, target):
    """Keep snapshot=on. Copy only the guest's changed clusters to a disposable clone."""
    rpc(vm, "stop")
    # A power cut can leave the read-only USB stick attached. Snapshot only
    # the system disk, including all of LG's writes on the other volumes.
    (drive,) = (d for d in rpc(vm, "query-block") if d["device"] == "sd0")
    subprocess.run(["cp", "--sparse=always", disk, target], check=True, timeout=60)
    target.chmod(0o600)
    rpc(vm, "blockdev-add", driver="raw", file={"driver": "file", "filename": str(target)},
        **{"node-name": "restart"})
    rpc(vm, "blockdev-backup", device=drive["device"], target="restart", sync="top",
        **{"job-id": "checkpoint", "auto-dismiss": False})
    deadline = time.monotonic() + 60
    while time.monotonic() < deadline:
        (job,) = rpc(vm, "query-jobs")
        if "error" in job:
            raise RuntimeError(job["error"])
        if job["status"] == "concluded":
            return
        time.sleep(0.05)
    raise TimeoutError("Guest checkpoint did not finish")


def run(image, sim, directory):
    def prepare(folder, root):
        (root / "Storage Card/System/qemu-preferences.lab").touch()
        return tuner.make_disk(folder, root)

    with patch.object(appmain.emmc, "from_folders", prepare):
        disk, context = appmain.stage(sim, directory)
    restart = directory.resolve() / "restart.img"
    screens = {}
    log = directory / "uart.log"

    def boot(expected):
        def exercise(vm, folder, peer, phone, context):
            if not peer.boot.wait(60):
                raise TimeoutError("Missing manager startup")
            peer.notify(2, 0, bytes.fromhex(peer.profile["boot"]))
            wait_uart(log, appmain.READY, timeout=60, vm=vm)
            wait_uart(log, b"LAB AAU attach peer\n", timeout=30, vm=vm)
            gain = 7 if expected == 1 else 6
            if (f"LAB preferences loaded={expected}\n".encode() not in log.read_bytes() or
                    f"LAB projection mix=0 volume={gain}\n".encode() not in log.read_bytes()):
                raise RuntimeError("Unexpected saved version or initial phone gain")

            def compare(name, y1, y2):
                wait_ticks(vm, 250)
                frame = capture(vm, folder)
                crop = frame.split(b"\n", 3)[3][y1 * 2400:y2 * 2400]
                if expected == -1:
                    screens[name] = crop
                    (appmain.BUILD / f"preferences-{name}.ppm").write_bytes(frame)
                elif screens[name] != crop:
                    raise RuntimeError(f"Changed {name} after reboot")

            tap(vm, 680, 424)
            if expected == -1:
                tap(vm, 719, 114)  # Deutsch
            tap(vm, 686, 159)
            if expected == -1:
                tap(vm, 400, 203)  # Day, even with no light input.
                wait_uart(log, b"LAB preferences saved=0\n", vm=vm)
            compare("appearance", 148, 280)
            if expected == -1:
                tap(vm, 490, 424)
                tap(vm, 700, 310)
                wait_uart(log, b"LAB projection mix=0 volume=7", vm=vm)
            tap(vm, 680, 424)
            compare("language", 88, 383)
            tap(vm, 113, 309)
            if expected == -1:
                for y in (178, 260, 342):  # 12 hours and a 61-minute display offset.
                    tap(vm, 700, y)
                wait_uart(log, b"LAB preferences saved=1\n", vm=vm)
            if expected != 0:
                compare("format", 140, 182)
                compare("offset", 275, 313)
            else:
                # Returning to the saved value during the debounce should leave both slots alone.
                tap(vm, 700, 342)
                tap(vm, 590, 342)
            wait_ticks(vm, 1850)
            if log.read_bytes().count(b"LAB preferences saved=") != (2 if expected == -1 else 0):
                raise RuntimeError("Unexpected writes during idle or boot")
            if expected == -1:
                checkpoint(vm, disk, restart)
            elif expected == 0:
                # A normal close saves immediately, reusing the short slot.
                tap(vm, 700, 178)
                tap(vm, 680, 424)
                tap(vm, 686, 309)
                tap(vm, 676, 112)
                wait_uart(log, b"LAB preferences saved=1\n", vm=vm)
                wait_uart(log, b"LAB projection quit\n", vm=vm)

        with (patch.object(appmain, "stage", return_value=(disk, context)),
              patch.object(appmain, "Peer", tuner.TunerPeer),
              patch.object(appmain, "exercise", exercise)):
            try:
                appmain.run(image, sim, directory)
            finally:
                if log.exists():
                    for line in log.read_bytes().splitlines():
                        if line.startswith((b"LAB preferences ", b"LAB projection mix=")):
                            print(line.decode(errors="replace")[:92], flush=True)

    boot(-1)
    disk = restart
    with disk.open("rb") as stream:
        stream.seek(446 + 16 + 8)  # Start sector of the second MBR partition.
        partition = f"{disk.name}@@{int.from_bytes(stream.read(4), 'little') * 512}"
    for sequence, slot in enumerate(("a", "b")):
        path = f"::/MediaNavFirmware/prefs.{slot}"
        dest = directory / slot
        appmain.emmc.tool(disk, "mcopy", "-i", partition, path, dest)
        body = struct.pack("<3sBHBBHBB", b"MNP", 1, sequence, 1, 0x40 | sequence, sequence * 61,
                           6 + sequence, 6 + sequence)
        if dest.read_bytes() != body + struct.pack("<I", zlib.crc32(body)):
            raise RuntimeError(f"Unexpected preference bytes in slot {slot}")
    boot(1)
    appmain.emmc.tool(disk, "mcopy", "-o", "-i", partition, "-", "::/MediaNavFirmware/prefs.b",
                      data=b"MNP\x01\x01")
    boot(0)
    print("PASS: cold restart, phone gain, language, theme, clock, coalesced writes and torn-record recovery")


if __name__ == "__main__":
    appmain.install_exit_handlers()
    appmain.BUILD = appmain.ROOT / "build/firmware"
    with tempfile.TemporaryDirectory(prefix="preferences-", dir=appmain.BUILD) as tmp:
        run(Path(sys.argv[1]), Path(sys.argv[2]).resolve(), Path(tmp))
