# SPDX-License-Identifier: MIT
"""Run a setup kit's Install.exe and Restore.exe on disposable copies of a CE eMMC.

Each program replaces UpgradeManager.exe on a copy of the card, and QEMU keeps snapshot=on.
No MICOM, network or host device is attached.
"""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

import emmc
from boot import qmp_guest, tap, wait_ticks, wait_uart
from preferences import checkpoint
from run import ROOT, board_command, install_exit_handlers, load_kernel

ORIGINALS = ("Version_Info.txt", "MicomManager.exe", "Blue.exe", "AppMain.exe", "RVC.dll")
# Yes and No of the CE message box for each program, read from its 800 x 480 rendering.
BUTTONS = {"install": {"yes": (365, 270), "no": (430, 270)},
           "restore": {"yes": (365, 270), "no": (430, 270)}}


def volume(disk):
    return f"{disk.name}@@1M"  # The only partition made by emmc.from_folders.


def clone(disk, directory):
    directory.mkdir()
    target = directory / "emmc.img"
    subprocess.run(["cp", "--sparse=always", disk, target], check=True, timeout=60)
    return target


def put(disk, name, *, source="-", data=None):
    emmc.tool(disk, "mcopy", "-o", "-i", volume(disk), source, f"::/System/{name}", data=data)


def read_tree(disk):
    """Every file and directory on the card, keyed by its case-folded path."""
    with tempfile.TemporaryDirectory(dir=disk.parent) as copy:
        emmc.tool(disk, "mcopy", "-i", volume(disk), "-sQ", "::/", copy)
        return {path.relative_to(copy).as_posix().lower(): path.read_bytes() if path.is_file() else None
                for path in Path(copy).rglob("*")}


def check_tree(label, actual, expected):
    wrong = sorted(name for name in actual.keys() | expected.keys()
                   if (name in actual, actual.get(name)) != (name in expected, expected.get(name)))
    if wrong:
        raise RuntimeError(f"{label}: unexpected, missing or changed files: {', '.join(wrong)}")


def message(vm, log, start=0):
    """Return the next installer message and the offset where its text begins."""
    offset = wait_uart(log, b"MN setup ", vm=vm, timeout=90, start=start)
    wait_uart(log, b"\n", vm=vm, start=offset)
    return log.read_bytes()[offset:].split(b"\n", 1)[0].strip().decode(errors="replace"), offset


def guest(sim, kernel, source, directory, program, answer, result):
    """Boot program once. answer=None means it must refuse without asking."""
    disk = clone(source, directory)
    put(disk, "UpgradeManager.exe", source=program)
    action = program.stem.lower()
    log, after = directory / "uart.log", directory / "after.img"
    command = board_command(sim / "build/qemu/qemu-system-mipsel", kernel, disk, False)
    with log.open("wb") as stream, qmp_guest(command, directory, stream) as vm:
        text, offset = message(vm, log)
        if answer:
            if text != f"confirm {action}":
                raise RuntimeError(f"{directory.name}: expected a confirmation, got {text!r}")
            wait_ticks(vm, 1024)  # The message is logged before the box is painted.
            tap(vm, *BUTTONS[action][answer])
            text, _ = message(vm, log, offset)
        if text != result:
            raise RuntimeError(f"{directory.name}: expected {result!r}, got {text!r}")
        wait_ticks(vm, 1024)  # Catch writes made after the last message.
        checkpoint(vm, disk, after)
    return after


def run(image, sim, kit, directory):
    card = sim.parent / "root/upgrade/Storage Card"
    backup = directory / "backup/Storage Card"
    (backup / "System").mkdir(parents=True)
    shutil.copyfile(card / "NK.bin", backup / "NK.bin")
    for name in ORIGINALS:
        shutil.copyfile(card / "System" / name, backup / "System" / name)
    install, restore = kit / "Install.exe", kit / "Restore.exe"
    # The kit holds a whole card. Only the files Install writes are references.
    final = kit / "Storage Card/System"
    names = ["AppMain.exe", "aausb.dll", "gal-root.pem"]
    if (final / "unit.pem").exists() or (final / "unit.key").exists():
        names.extend(("unit.pem", "unit.key"))
    reference = {f"system/{name.lower()}": (final / name).read_bytes() for name in names}

    pristine = emmc.from_folders(directory, directory / "backup")
    kernel = directory / "nk.raw"
    kernel.write_bytes(load_kernel(image))
    original = read_tree(pristine)
    original["system/upgrademanager.exe"] = install.read_bytes()
    stock_app = original["system/appmain.exe"]
    if reference["system/appmain.exe"] == stock_app:
        raise ValueError("The kit's AppMain.exe is the original one")
    if (final / "AppMain.lg").read_bytes() != stock_app:
        raise ValueError("The kit's AppMain.lg is not the original AppMain.exe")
    installed_tree = {**original, **reference, "system/appmain.lg": stock_app,
                      "system/upgrademanager.exe": install.read_bytes()}

    def case(name, source, program, answer, result, expected):
        after = guest(sim, kernel, source, directory / name, program, answer, result)
        check_tree(name, read_tree(after), expected)
        print(f"PASS: {name}", flush=True)
        return after

    wrong = clone(pristine, directory / "wrong-source")
    put(wrong, "Version_Info.txt", data=b"9.1.2")
    case("wrong-version", wrong, install, None, "refused",
         {**original, "system/version_info.txt": b"9.1.2"})
    existing = clone(pristine, directory / "existing-source")
    put(existing, "unit.key", data=b"existing receiver")
    case("existing-key", existing, install, None, "refused",
         {**original, "system/unit.key": b"existing receiver"})
    case("declined", pristine, install, "no", "refused", original)
    installed = case("install", pristine, install, "yes", "installed", installed_tree)
    case("second-install", installed, install, None, "refused", installed_tree)

    restored_tree = {**original, "system/upgrademanager.exe": restore.read_bytes()}
    case("restore", installed, restore, "yes", "restored", restored_tree)

    # Power lost between renaming the original and writing the new AppMain.exe.
    interrupted = clone(pristine, directory / "interrupted-source")
    emmc.tool(interrupted, "mren", "-i", volume(interrupted), "::/System/AppMain.exe", "AppMain.lg")
    case("recovery", interrupted, restore, "yes", "restored", restored_tree)

    # Power lost after Restore moved the original back, before it removed the payload.
    unfinished = clone(installed, directory / "unfinished-source")
    for old, new in (("AppMain.exe", "AppMain.mnnew"), ("AppMain.lg", "AppMain.exe")):
        emmc.tool(unfinished, "mren", "-i", volume(unfinished), f"::/System/{old}", new)
    case("cleanup-recovery", unfinished, restore, "yes", "restored", restored_tree)


if __name__ == "__main__":
    install_exit_handlers()
    image, sim, kit = (Path(argument).resolve() for argument in sys.argv[1:4])
    scratch = os.environ.get("TMPDIR", ROOT / "build/firmware")
    with tempfile.TemporaryDirectory(prefix="install-", dir=scratch) as tmp:
        try:
            run(image, sim, kit, Path(tmp))
        finally:
            # Only the installer's own messages leave the private guest logs.
            for log in sorted(Path(tmp).glob("*/uart.log")):
                for line in log.read_bytes().splitlines():
                    if line.startswith(b"MN setup "):
                        print(f"{log.parent.name}: {line.decode(errors='replace').rstrip()[:80]}")
