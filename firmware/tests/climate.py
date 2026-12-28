# SPDX-License-Identifier: MIT
"""Exercise the manager's HVAC overlay and key messages with a synthetic MICOM."""
from functools import partial
from pathlib import Path
import shutil
import sys
import tempfile
from unittest.mock import patch

import appmain
from boot import capture, wait_ticks, wait_uart
from tuner import TunerPeer, audio_disk


def display_disk(sim, directory, root):
    # The original manager loads its overlay artwork from the private M0 theme.
    theme = Path("Storage Card/System/Img/M0")
    for subdir in ("adas", "rvc", "eco/HAVC"):
        shutil.copytree(sim.parent / "root/upgrade" / theme / subdir, root / theme / subdir)
    return audio_disk(directory, root)


class ClimatePeer(TunerPeer):
    def __init__(self, air, stream, profile):
        super().__init__(stream, profile)
        config = bytearray.fromhex(self.profile["registers"]["13:34"])
        if len(config) != 52:
            raise ValueError("Expected the 52-byte synthetic vehicle configuration")
        # Select AIR independently of the other fixture options and use °C.
        config[0x24] = (config[0x24] & ~0x38) | (0x28 if air else 0x08)
        self.profile["registers"]["13:34"] = config.hex()

    def temperature(self, value, display=2):
        # Last function 1 selects the setpoint. ECO stays at its initial unavailable value.
        self.notify(0x12, 0x84, bytes((0x20, value, 0, 0x31, display << 6, 0, 5, 0x80)))


def banner(vm, directory, left=430):
    magic, size, maximum, pixels = capture(vm, directory).split(b"\n", 3)
    if (magic, size, maximum, len(pixels)) != (b"P6", b"800 480", b"255", 800 * 480 * 3):
        raise RuntimeError("Unexpected guest display format")
    # Keep the dashboard's clock outside baseline comparisons.
    return b"".join(pixels[(800 * y + left) * 3:(800 * y + 690) * 3] for y in range(16, 79))


def check_keys(vm, log, peer):
    def key(route, command, value, expected=None):
        start = log.stat().st_size
        peer.notify(route, command, value)
        prefix = b"LAB AppMain 0x8064 w=00750300 l="
        events = [] if expected is None else [prefix + f"{expected:08X}".encode()]
        if events:
            wait_uart(log, events[0], vm=vm, start=start)
        wait_ticks(vm, 256)
        seen = [line for line in log.read_bytes()[start:].splitlines() if line.startswith(prefix)]
        if seen != events:
            raise RuntimeError(f"Unexpected AppMain key notifications for serial command {command:#04x}")

    key(0x12, 0x8a, bytes(7) + b"\x06")
    key(2, 0x36, b"\x03", 10)
    key(2, 0x36, b"\x04", 11)
    key(2, 0x36, b"\x05")
    key(2, 0x36, b"\x06")
    key(2, 0x20, b"\x09", 0)
    print("PASS: AppMain voice 10/11 and generic telephone 0. CAN telephone stays internal.", flush=True)


def exercise(air, vm, directory, peer, _phone, _context):
    log = directory / "uart.log"
    if not peer.boot.wait(45):
        raise TimeoutError("Missing manager startup request")
    peer.notify(2, 0, bytes.fromhex(peer.profile["boot"]))
    wait_uart(log, appmain.READY, timeout=45, vm=vm)
    # The lab marker enables the dashboard's window-ready notification.
    wait_uart(log, b"LAB AppMain request w=00B71500 value=0 status=1", vm=vm)
    wait_ticks(vm, 768)
    baseline = banner(vm, directory)

    def temperature(value, display=2):
        peer.temperature(value, display)
        wait_ticks(vm, 256)

    if air:
        for value, display, label in ((43, 0, "inactive climate display"), (0, 2, "invalid setpoint")):
            temperature(value, display)
            if banner(vm, directory) != baseline:
                raise RuntimeError(f"Unexpected HVAC overlay for {label}")
        temperature(43)
        if banner(vm, directory) == baseline:
            raise RuntimeError("Missing HVAC overlay for the 21.5 °C setpoint")
        first = banner(vm, directory, 108)
        temperature(44)
        if banner(vm, directory) == baseline or banner(vm, directory, 108) == first:
            raise RuntimeError("HVAC overlay did not update for the 22 °C setpoint")
        wait_ticks(vm, 1024)
        if banner(vm, directory) == baseline:
            raise RuntimeError("HVAC overlay disappeared before the timeout")
        wait_ticks(vm, 2304)
        if banner(vm, directory) != baseline:
            raise RuntimeError("HVAC overlay did not clear after the timeout")
        print("PASS: HVAC overlay updates for valid setpoints, rejects invalid inputs and times out.", flush=True)
        check_keys(vm, log, peer)
    else:
        temperature(43)
        if banner(vm, directory) != baseline:
            raise RuntimeError("HVAC overlay appeared with AIR disabled")
        print("PASS: The same valid setpoint leaves the overlay hidden when AIR is off.", flush=True)


if __name__ == "__main__":
    appmain.install_exit_handlers()
    appmain.BUILD = appmain.ROOT / "build/firmware"
    image, sim = Path(sys.argv[1]), Path(sys.argv[2]).resolve()
    for air in (True, False):
        with (tempfile.TemporaryDirectory(prefix="hvac-") as tmp,
              patch.object(appmain, "Peer", partial(ClimatePeer, air)),
              patch.object(appmain.emmc, "from_folders", partial(display_disk, sim)),
              patch.object(appmain, "exercise", partial(exercise, air))):
            appmain.run(image, sim, Path(tmp))
