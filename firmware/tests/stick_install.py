# SPDX-License-Identifier: MIT
"""Install and remove the launcher on the stock 9.1.3 disk through LG's own USB hook.

No desktop, helper or provisioned file. UpgradeManager starts Special_tool.exe from
the stick. Every power cut continues from the disk captured at that moment.
Arguments: PERMANENT_BUILD REFERENCE_DISK SIM QEMU
"""
import filecmp
import os
import re
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from hashlib import sha256
from pathlib import Path

import emmc
from boot import capture, insert_stick, tap, wait_ticks
from install import check_lg
from lg_probe import DISK, sha256 as file_sha256
from permanent import heartbeat, journal, partition
from permanent_volume import check_volume
from preferences import checkpoint
from run import board_command, install_exit_handlers, load_kernel
from stock_boot import boot_reply, expect_lg, micom_guest

APP = "::/System/AppMain.exe"
YES = (365, 271)
STARTED = b"MN setup started"
QUESTION = "2134b1b93832"  # Our prompt over LG Home, below the clock.


def read(disk, name):
    """Empty when the file is missing."""
    return subprocess.run(["mtype", "-i", partition(disk, 1), name], cwd=disk.parent, check=False,
                          stdout=subprocess.PIPE, stderr=subprocess.DEVNULL).stdout


def wait(log, vm, marker, position=0):
    """Unlike the launcher tests, a torn AppMain.exe may crash here."""
    deadline = time.monotonic() + 180
    while time.monotonic() < deadline and vm.poll() is None:
        found = log.read_bytes().find(marker, position)
        if found >= 0:
            return found + len(marker)
        time.sleep(0.002)
    raise TimeoutError(f"{log.parent.name}: missing {marker!r}")


def check_files(disk):
    """New files leave a stale free-space hint. A cut can strand clusters. Nothing may be shared or damaged."""
    try:
        check_volume(disk)
    except ValueError as error:
        lines = [line for line in str(error).splitlines()[1:] if line.strip()]
        harmless = (r"fsck\.fat 4|Free cluster summary wrong|  Auto-correcting|Leaving filesystem unchanged"
                    r"|Reclaimed \d+ unused clusters|Reclaiming unconnected|.*: \d+ files, \d+/\d+ clusters")
        if "fsck.fat exit 1" not in str(error) or [line for line in lines if not re.match(harmless, line)]:
            raise


def check_stock(disk, reference, folder):
    """Every stock file on the system volume is byte-identical after removal."""
    trees = []
    for name, image in (("before", reference), ("after", disk)):
        tree = folder / name
        tree.mkdir()
        emmc.tool(image, "mcopy", "-i", partition(image, 1), "-sQ", "::/", tree)
        trees.append(tree)
    files = [path.relative_to(trees[0]) for path in trees[0].rglob("*") if path.is_file()]
    assert len(files) > 6000
    _, changed, missing = filecmp.cmpfiles(*trees, files, shallow=False)
    if changed or missing:
        raise RuntimeError(f"Stock files changed: {changed[:5]} {missing[:5]}")


def clone(disk, target):
    subprocess.run(["cp", "--sparse=always", disk, target], check=True)
    target.chmod(0o600)
    return target


def make_stick(target, files):
    emmc.tool(target, "mformat", "-i", target.name, "-C", "-T", str(256 * 2048), "-F", "::")
    emmc.tool(target, "mcopy", "-s", "-i", target.name, *sorted(files.iterdir()), "::/")
    target.chmod(0o400)
    return target


def boot(root, name, disk, sim, qemu, stick, *markers, answer=False, hot=False, cut=False, then=None, forbidden=()):
    """Cold boot, follow the markers in order, then capture the disk."""
    folder = root / name
    folder.mkdir()
    image, kernel, log, after = (folder / part for part in ("nk.bin", "nk.raw", "uart.log", "after.img"))
    emmc.tool(disk, "mcopy", "-i", partition(disk, 1), "::/NK.bin", image)
    kernel.write_bytes(load_kernel(image))
    with micom_guest(sim, board_command(qemu, kernel, disk, False, usb=None if hot else stick), folder) as (vm, peer):
        boot_reply(vm, peer)
        peer.notify(2, 0, bytes.fromhex(peer.profile["boot"]))
        if hot:
            if markers[0].startswith(b"MN boot"):
                wait(log, vm, markers[0])
            else:
                expect_lg(vm, folder, "home")
            insert_stick(vm, stick)
        if answer:
            wait(log, vm, STARTED)
            for _ in range(60):
                wait_ticks(vm, 512, timeout=30)
                pixels = capture(vm, folder).split(b"\n", 3)[3]
                if sha256(pixels[80 * 800 * 3:]).hexdigest().startswith(QUESTION):
                    break
            else:
                raise TimeoutError("No installation prompt")
            tap(vm, *YES)
        position = 0
        for marker in markers:
            position = wait(log, vm, marker, position)
        if not cut:
            heartbeat(vm, peer)
            if then == "dashboard":
                wait_ticks(vm, 2048, timeout=30)
                before = capture(vm, folder)
                tap(vm, 680, 424)  # Settings
                wait_ticks(vm, 1024, timeout=30)
                if capture(vm, folder) == before or len(set(before[-800 * 400 * 3:])) < 8:
                    raise RuntimeError("The dashboard does not answer a tap")
            elif then == "lg":
                check_lg(vm, peer, folder)
        checkpoint(vm, disk, after)
    data = log.read_bytes()
    for marker in forbidden:
        if marker in data:
            raise RuntimeError(f"{name}: unexpected {marker!r}")
    if not cut:
        check_files(after)
    print("PASS", name, flush=True)
    return after


def run(root, out, reference, sim, qemu):
    if file_sha256(reference) != DISK:
        raise ValueError("Expected the untouched synthetic 9.1.3 disk")
    install, restore = (make_stick(root / f"{name}.stick", out / name) for name in ("install", "restore"))
    lg, launcher = read(reference, APP), (out / "install/MN/Launch.bin").read_bytes()
    assert len(lg) == len(launcher)
    code = (out / "Launch.exe").stat().st_size  # Padding follows.
    new, preparing, replacing, done = b"MN boot confirmed 1", b"MN setup preparing", b"MN setup replacing", b"MN setup installed"

    def test(name, disk, stick, *markers, **options):
        try:
            return boot(root, name, disk, sim, qemu, stick, *markers, **options)
        except Exception as error:
            print("FAIL", name, repr(error), flush=True)
            raise

    def finish(name, disk):
        """The same stick completes the setup, installs the dashboard and is then no longer needed."""
        if read(disk, APP)[:code] != launcher[:code]:
            # LG asks again only while its own program is intact.
            disk = test(name + "-again", disk, install, STARTED, replacing, done, answer=read(disk, APP) == lg)
        assert read(disk, APP)[:code] == launcher[:code] and read(disk, "::/System/LGHome.exe") == lg
        disk = test(name + "-first", disk, install, new, b"MN setup current", then="dashboard")
        journal(disk, 5, 1, 1)
        return test(name + "-alone", disk, None, b"MN boot previous 1", b"MN boot responsive", then="dashboard",
                    forbidden=(STARTED,))

    def back(name, disk):
        """A cold start with the restore stick needs no tap, whatever state AppMain.exe is in."""
        disk = test(name + "-restore", disk, restore, STARTED, replacing, b"MN setup LG restored")
        assert read(disk, APP) == lg
        return test(name + "-lg", disk, None, then="lg", forbidden=(b"MN ",))

    def normal():
        disk = test("install", reference, install, STARTED, preparing, replacing, done, answer=True, hot=True)
        fresh, disk = disk, finish("installed", disk)
        odd = root / "odd"
        subprocess.run(["cp", "-r", out / "install", odd], check=True)
        with (odd / "MN/gal-root.pem").open("ab") as stream:
            stream.write(b"\n")
        same = test("other-kit", disk, make_stick(root / "odd.stick", odd), b"MN boot responsive", b"MN setup needs LG",
                    then="dashboard", forbidden=(preparing,))
        assert all(read(same, "::/System/" + n) == read(disk, "::/System/" + n) for n in ("AppMain.exe", "gal-root.pem"))
        # Another launcher build on the stick, inserted before the installed one has finished its first start.
        code_bytes = bytearray(launcher)
        code_bytes[0x50] ^= 1  # DOS stub text.
        tool = (out / "Special_tool.exe").read_bytes()
        for size in (code, len(launcher)):
            old, changed = (sha256(data[:size]).digest() for data in (launcher, bytes(code_bytes)))
            assert tool.count(old) == 1
            tool = tool.replace(old, changed)
        (odd / "Special_tool.exe").write_bytes(tool)
        (odd / "MN/Launch.bin").write_bytes(code_bytes)
        same = test("other-launcher", fresh, make_stick(root / "odd2.stick", odd), new, b"MN setup needs LG",
                    then="dashboard", forbidden=(preparing,))
        assert read(same, APP) == launcher
        same = test("live", disk, restore, b"MN boot responsive", b"MN setup needs restart", hot=True,
                    forbidden=(replacing,))
        assert read(same, APP) == launcher
        again = test("reinstall", back("reinstall", disk), install, STARTED, replacing, done, answer=True)
        finish("reinstalled", again)
        for part in range(3):  # A cut while LG's file is written back.
            torn = test(f"restore-cut-{part}", disk, restore, *(b"MN boot LG selected", replacing, b"MN boot copying")[:part + 1],
                        cut=True)
            restored = back(f"restore-cut-{part}", torn)
        check_stock(restored, reference, root)

    def refused():
        bad = root / "bad"
        subprocess.run(["cp", "-r", out / "install", bad], check=True)
        (bad / "MN/Launch.bin").write_bytes(launcher[:-1] + b"!")
        disk = test("damaged-stick", reference, make_stick(root / "bad.stick", bad), preparing, b"MN setup refused",
                    answer=True, forbidden=(replacing,))
        assert read(disk, APP) == lg
        other = clone(reference, root / "other.img")
        emmc.tool(other, "mcopy", "-o", "-i", partition(other, 1), "-", "::/System/Version_Info.txt", data=b"9.1.1")
        disk = test("other-version", other, install, STARTED, then="lg", forbidden=(preparing,))
        assert read(disk, APP) == lg

    def cut(name, *markers):
        disk = test("cut-" + name, reference, install, *markers, answer=True, cut=True)
        finish("cut-" + name, disk)
        if read(disk, APP) != lg:
            back("cut-" + name, disk)

    def prefix(sectors):
        """AppMain.exe is overwritten in place, so a cut leaves new sectors followed by old ones."""
        disk = clone(prepared, root / f"torn-{sectors}.img")
        emmc.tool(disk, "mcopy", "-o", "-i", partition(disk, 1), "-", APP,
                  data=launcher[:sectors * 512] + lg[sectors * 512:])
        finish(f"torn-{sectors}", disk)
        back(f"torn-{sectors}", disk)

    def lost(name):
        disk = clone(prepared, root / f"{name}.img")
        emmc.tool(disk, "mdel", "-i", partition(disk, 1), APP)
        if name == "empty":
            emmc.tool(disk, "mcopy", "-i", partition(disk, 1), "-", APP, data=b"")
        finish(name, disk)
        back(name, disk)

    def trial():
        """The first dashboard start is cut. LG opens and the same stick offers the installation again."""
        disk = test("trial-setup", reference, install, done, answer=True, hot=True)
        disk = test("trial-cut", disk, install, b"MN boot trial 1", cut=True, forbidden=(b"MN boot confirmed",))
        disk = test("trial-again", disk, install, b"MN boot LG", STARTED, preparing, done, answer=True,
                    forbidden=(replacing, b"MN boot trial"))
        finish("trial", disk)

    copying = b"MN boot copying"
    prepared = test("prepared", reference, install, replacing, answer=True, cut=True)
    jobs = [normal, trial, refused, lambda: cut("asked", preparing), lambda: cut("lg-copy", preparing, copying),
            lambda: cut("slots", preparing, copying, copying, copying), lambda: cut("replacing", replacing),
            lambda: cut("writing", replacing, copying), lambda: cut("installed", done),
            *(lambda n=n: prefix(n) for n in (1, 8, 25, 50, 1000, 3480)),
            lambda: lost("missing"), lambda: lost("empty")]
    with ThreadPoolExecutor(max_workers=int(os.environ.get("JOBS", 3))) as pool:
        failures = [error for job in [pool.submit(job) for job in jobs] if (error := job.exception())]
    for error in failures:
        print("FAIL", repr(error), flush=True)
    if failures:
        raise SystemExit(1)


if __name__ == "__main__":
    install_exit_handlers()
    os.umask(0o077)
    with tempfile.TemporaryDirectory(prefix="stick-", dir=os.environ.get("TMPDIR")) as tmp:
        run(Path(tmp), *(Path(argument).resolve() for argument in sys.argv[1:]))
