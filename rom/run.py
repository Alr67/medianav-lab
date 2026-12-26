#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Inspect a Windows CE B000FF image, or boot it on the QEMU medianav machine."""

import argparse
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import time
from pathlib import Path

from nkbin import read_image

ROOT = Path(__file__).resolve().parent.parent
BASE, ENTRY = 0x80100000, 0x80100004
PROGRAMS = ("ULC_launcher.exe", "explorer.exe", "UpgradeManager.exe", "MicomManager.exe", "AppMain.exe")


def regular_file(path: Path) -> Path:
    """Return the absolute target of path. Devices, pipes and directories are refused."""
    path = path.resolve(strict=True)
    if not path.is_file():
        raise ValueError(f"not a regular file: {path}")
    return path


def make_demo(directory: Path, program: Path | None = None, *, player: Path | None = None) -> Path:
    """Create a new MBR/FAT32 eMMC image holding program as UpgradeManager.exe.

    The program defaults to build/medianav.exe. Keep optional player code on
    the eMMC so Windows CE can still page it in after USB removal.
    """
    program = regular_file(program or ROOT / "build/medianav.exe")
    if player is not None:
        player = regular_file(player)
    tools = {name: shutil.which(name) for name in ("sfdisk", "mformat", "mmd", "mcopy")}
    missing = [name for name, found in tools.items() if not found]
    if missing:
        raise ValueError(f"--demo needs these tools in PATH: {', '.join(missing)}")
    disk = directory.resolve() / "emmc.img"
    with open(disk, "xb") as stream:  # never reuse an existing image
        stream.truncate(4 << 30)  # sparse

    def tool(name, *arguments, **options):
        subprocess.run(
            [tools[name], *arguments], cwd=disk.parent, check=True,
            stdout=subprocess.DEVNULL, **options,
        )

    partition = f"{disk.name}@@1048576"
    tool("sfdisk", "--no-reread", "--no-tell-kernel", disk.name,
         input=b"label: dos\nstart=2048, size=524288, type=c\n")
    tool("mformat", "-i", partition, "-F", "-H", "2048", "-T", "524288", "-v", "LAB", "::")
    tool("mmd", "-i", partition, "::/System")
    tool("mcopy", "-i", partition, str(program), "::/System/UpgradeManager.exe")
    if player is not None:
        tool("mcopy", "-i", partition, str(player), "::/System/SnurkPlayer.exe")
    return disk


def board_command(qemu: Path, kernel: Path, disk: Path | None, display: bool,
                  *, desktop: bool = False, usb: Path | None = None,
                  audio: str = "none", mic_tone: bool = False) -> list[str]:
    """Build the QEMU argument list. Guest writes to disk are always discarded."""
    clock = "shift=1"
    if audio == "sdl":
        # SDL consumes in host time. Keep CE in step and request 512 frames at 48 kHz.
        clock += ",align=on"
        audio += ",out.buffer-length=10667"
    command = [
        str(qemu.resolve()), "-M", "medianav,mic-tone=on" if mic_tone else "medianav",
        "-no-user-config", "-nodefaults",
        "-display", "sdl" if display else "none", "-monitor", "none", "-serial", "none",
        "-nic", "none", "-no-reboot", "-kernel", str(kernel.resolve()),
        "-icount", clock, "-audio", f"{audio},out.frequency=48000",
    ]
    if desktop:
        # LGE ULC2 boot arguments in guest RAM, bRunExplorer at 0xffc00 + 0x94.
        command += ["-device", "loader,addr=0xffc94,data=1,data-len=2"]
    if disk is not None:
        escaped = str(regular_file(disk)).replace(",", ",,")
        command += ["-drive", f"if=sd,file={escaped},format=raw,snapshot=on"]
    if usb is not None:
        escaped = str(regular_file(usb)).replace(",", ",,")
        command += [
            "-drive", f"if=none,id=stick,file={escaped},format=raw,readonly=on",
            "-device", "usb-storage,id=lab-usb,drive=stick,removable=on,bus=usb-bus.0,port=1",
        ]
    return command


def inspect(args) -> int:
    image = read_image(regular_file(args.image))
    print(f"sha256: {image.sha256}")
    print(f"base: {image.base:#010x}")
    print(f"entry: {image.entry:#010x}")
    print(f"modules: {image.module_count}")
    print(f"files: {image.file_count}")
    names = {name.casefold() for name in image.modules + image.files}
    for program in PROGRAMS:
        print(f"{program}: {'present' if program.casefold() in names else 'absent'}")
    return 0


def load_kernel(path: Path) -> bytes:
    image = read_image(regular_file(path))
    if (image.base, image.entry) != (BASE, ENTRY):
        raise ValueError(
            f"unsupported base/entry {image.base:#010x}/{image.entry:#010x}, "
            f"expected {BASE:#010x}/{ENTRY:#010x}"
        )
    return image.data


def boot(args) -> int:
    if args.player and not args.demo:
        raise ValueError("--player requires --demo")
    data = load_kernel(args.image)
    qemu = regular_file(args.qemu)
    build = ROOT / "build"
    build.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="run-", dir=build) as scratch:
        kernel = Path(scratch) / "nk.raw"
        kernel.write_bytes(data)
        disk = make_demo(Path(scratch), player=args.player) if args.demo else args.disk
        command = board_command(qemu, kernel, disk, args.display, desktop=args.desktop,
                                usb=args.usb, audio="sdl" if args.sound else "none",
                                mic_tone=args.mic_tone)
        started = time.monotonic()
        try:
            status = subprocess.run(
                command, timeout=args.seconds, env={**os.environ, "TMPDIR": scratch},
            ).returncode
        except subprocess.TimeoutExpired:
            print(
                f"Time limit reached after {time.monotonic() - started:.1f} s, QEMU stopped. "
                "This does not show whether the guest booted.",
                file=sys.stderr,
            )
            return 124
    print(
        f"QEMU exited with status {status} after {time.monotonic() - started:.1f} s. "
        "Guest boot success is not checked.",
        file=sys.stderr,
    )
    return status if status >= 0 else 128 - status


def time_limit(text: str) -> float:
    value = float(text)
    if not 0 < value <= 86400:  # also rejects nan
        raise argparse.ArgumentTypeError("must be above 0 and at most 86400")
    return value


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)

    sub = commands.add_parser("inspect", help="print image metadata without running it")
    sub.set_defaults(run=inspect)
    sub.add_argument("image", type=Path, metavar="IMAGE", help="B000FF image (nk.bin)")

    sub = commands.add_parser("boot", help="boot the image in QEMU, Ctrl-C to stop")
    sub.set_defaults(run=boot)
    sub.add_argument("image", type=Path, metavar="IMAGE", help="B000FF image (nk.bin)")
    storage = sub.add_mutually_exclusive_group()
    storage.add_argument("--demo", action="store_true",
                         help="use a temporary eMMC that holds build/medianav.exe")
    storage.add_argument("--disk", type=Path, metavar="PATH",
                         help="raw eMMC image file, guest writes are discarded")
    sub.add_argument("--player", type=Path, metavar="EXE",
                     help="include SnurkPlayer in the temporary --demo eMMC for USB playback")
    sub.add_argument("--usb", type=Path, metavar="PATH",
                     help="attach a read-only raw USB mass storage image")
    sub.add_argument("--desktop", action="store_true",
                     help="ask the CE kernel to start Explorer using its ULC2 boot flag")
    sub.add_argument("--display", action="store_true", help="open an SDL window")
    sub.add_argument("--sound", action="store_true", help="play PSC2 audio through SDL (default muted)")
    sub.add_argument("--mic-tone", action="store_true",
                     help="feed synthetic tones to CE capture (default silence, no host microphone)")
    sub.add_argument("--seconds", type=time_limit, metavar="N",
                     help="stop QEMU after this many seconds (exit status 124)")
    sub.add_argument("--qemu", type=Path, metavar="PATH", default=ROOT / "build/qemu/qemu-system-mipsel",
                     help="QEMU binary (default: %(default)s)")

    args = parser.parse_args(argv)
    try:
        return args.run(args)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 2


def _terminate(number, _frame):
    sys.exit(128 + number)  # unwinds: QEMU is killed and temporary files are removed


def install_exit_handlers():
    signal.signal(signal.SIGTERM, _terminate)
    signal.signal(signal.SIGHUP, _terminate)


if __name__ == "__main__":
    install_exit_handlers()
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        sys.exit(130)
