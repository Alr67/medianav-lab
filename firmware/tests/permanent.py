# SPDX-License-Identifier: MIT
"""Cold boots of the CE supervisor on a pre-provisioned disposable disk."""
import os
import re
import struct
import subprocess
import sys
import tempfile
import time
from hashlib import sha256
from pathlib import Path

import emmc
from boot import capture, make_stick, rpc, rtc, tap, wait_ticks
from install import check_disk, check_lg, cold_kernel
from permanent_volume import check_volume
from preferences import checkpoint
from run import ROOT, board_command, install_exit_handlers
from stock_boot import boot_reply, expect_lg, micom_guest, verify

CAPACITY = 1 << 20


def build(firmware, folder):
    key = folder / "test.key"
    subprocess.run(["openssl", "genrsa", "-out", key, "2048"], check=True)
    modulus = subprocess.check_output(["openssl", "rsa", "-in", key, "-noout", "-modulus"])
    public = bytes.fromhex(modulus.decode().split("=")[1])
    if len(public) != 256:
        raise ValueError("Unexpected project test key")
    (folder / "issuer.h").write_text("static BYTE issuer[] = {" + ",".join(map(str, public)) + "};\n")
    subprocess.run(["make", "-C", firmware, "-f", "Makefile", "-f", ROOT / "firmware/checks.mk",
                    f"TRIAL_DIR={folder}", "permanent-fixture"], check=True)


def release(folder, kit, revision, exe=None):
    """Sign an internal lab update or a selection of the original LG interface."""
    data = b""
    if exe:
        data = (folder / exe).read_bytes()
        if not data.startswith(b"MZ") or len(data) > CAPACITY - 4:
            raise ValueError("Invalid CE test application")
        # Distinguish two releases of the same dashboard even in the final sector.
        data = data.ljust(CAPACITY - 4, b"\0") + struct.pack("<I", revision)
    header = struct.pack("<8sII", b"MN913v01", revision, 1 if exe else 2) + sha256(data).digest()
    for name in ("aausb.dll", "gal-root.pem"):
        header += sha256((kit / "Lab" / name).read_bytes()).digest()
    signature = subprocess.check_output(["openssl", "dgst", "-sha256", "-sign", folder / "test.key"],
                                        input=header)
    return header + signature + data


def partition(disk, number=4):
    with disk.open("rb") as stream:
        stream.seek(446 + (number - 1) * 16 + 8)
        return f"{disk.name}@@{int.from_bytes(stream.read(4), 'little') * 512}"


def put(disk, path, data):
    emmc.tool(disk, "mcopy", "-o", "-i", partition(disk), "-", "::/MN/" + path, data=data)


def get(disk, path):
    return subprocess.check_output(["mtype", "-i", partition(disk), "::/MN/" + path], cwd=disk.parent)


def provision(folder, kit):
    disk = emmc.from_folders(folder, kit)
    # This is factory state for the test. No updater on the running guest can do this.
    system = partition(disk, 1)
    for path, name in [(kit / "Storage Card/System/AppMain.exe", "LGHome.exe"),
                       (folder / "Launch.exe", "AppMain.exe"),
                       *((p, p.name) for p in (kit / "Lab").iterdir() if p.name != "Dashboard.bin")]:
        emmc.tool(disk, "mcopy", "-o", "-i", system, path, "::/System/" + name)
    emmc.tool(disk, "mmd", "-i", partition(disk), "::/MN", "::/MN/A", "::/MN/B")
    for n, slot in enumerate("AB", 1):
        body = struct.pack("<8sI", b"MNJRNL01", n).ljust(480, b"\0")
        put(disk, slot + "/BOOT.DAT", body + sha256(body).digest())
        put(disk, slot + "/APP.EXE", bytes(CAPACITY))
    check_volume(disk)
    return disk


def wait(log, vm, marker):
    deadline = time.monotonic() + 120
    while time.monotonic() < deadline and vm.poll() is None:
        data = log.read_bytes()
        if marker in data:
            return
        if b"Exception '" in data or b"ShowErr is running" in data:
            raise RuntimeError("CE exception")
        time.sleep(0.002)
    raise TimeoutError(f"Missing {marker!r}: {log.read_bytes()[-800:]!r}")


def heartbeat(vm, peer):
    # Allow two MICOM periods in guest time even when several guests share a host.
    peer.watchdog.clear()
    start, deadline = rtc(vm), time.monotonic() + 90
    while not peer.watchdog.wait(0.1):
        if (rtc(vm) - start) & 0xffffffff >= 16 * 1024 or time.monotonic() > deadline:
            raise TimeoutError("No new manager heartbeat")


def remove_during_read(vm, log):
    def transferred():
        stick, = (d for d in rpc(vm, "query-blockstats") if d["device"] == "stick")
        return stick["stats"]["rd_bytes"]

    wait(log, vm, b"MN boot reading")
    start, deadline = transferred(), time.monotonic() + 30
    while transferred() - start < CAPACITY // 4:
        if time.monotonic() >= deadline or b"MN boot copying" in log.read_bytes():
            raise RuntimeError("Missed the USB read interval")
        time.sleep(0.005)
    rpc(vm, "device_del", id="lab-usb")
    wait(log, vm, b"os_register_usbmass_deattach")


def camera(vm, peer, directory):
    from camera import picture
    rpc(vm, "qom-set", path="/machine", property="camera-signal", value=True)
    peer.notify(2, 4, b"\1")
    wait_ticks(vm, 256, timeout=15)
    peer.notify(2, 0x31, b"\1")
    for _ in range(19):
        wait_ticks(vm, 1024, timeout=15)
        if not picture(capture(vm, directory).split(b"\n", 3)[3]):
            raise RuntimeError("Lost reverse picture under supervision")
    peer.notify(2, 0x31, b"\0")
    wait_ticks(vm, 1024, timeout=15)


def boot(name, disk, kit, sim, qemu, expected, *, update=None, cut=False,
         required=(), forbidden=(), leave=False, reverse=None, unplug=None):
    directory = disk.parent / name
    directory.mkdir()
    log, trace = directory / "uart.log", directory / "trace.log"
    source = directory / "input.img"
    source.hardlink_to(disk)
    kernel = cold_kernel(source, kit)
    source.unlink()
    stick = None
    if update is not None:
        stick = make_stick(directory)
        emmc.tool(stick, "mcopy", "-i", stick.name, "-", "::/MN913.UPD", data=update)
    cmd = board_command(qemu, kernel, disk, False, usb=stick)
    cmd.extend(["-trace", "enable=sdcard_*_block,file=" + str(trace)])
    after = directory / "cold.img"
    with micom_guest(sim, cmd, directory) as (vm, peer):
        if reverse:
            config = bytearray.fromhex(peer.profile["registers"]["13:34"])
            config[0xb] = 4
            peer.profile["registers"]["13:34"] = config.hex()
        boot_reply(vm, peer)
        peer.notify(2, 0, bytes.fromhex(peer.profile["boot"]))
        if unplug == "read":
            remove_during_read(vm, log)
        if unplug == "copy":
            wait(log, vm, b"MN boot copying")
            rpc(vm, "device_del", id="lab-usb")
            required += (b"os_register_usbmass_deattach",)
        if reverse in ("early", "trial"):
            wait(log, vm, b"CMicom::ActivateADAS bRet(0)" if reverse == "early" else b"MN boot trial")
            camera(vm, peer, directory)
        wait(log, vm, b"MN boot " + expected.encode())
        if not cut:
            if expected.startswith("LG"):
                if reverse == "lg":
                    expect_lg(vm, directory, "home")
                    camera(vm, peer, directory)
                check_lg(vm, peer, directory)
            else:
                wait(log, vm, b"MN boot responsive")
                heartbeat(vm, peer)
                wait_ticks(vm, 1024, timeout=15)
                if reverse == "dashboard":
                    camera(vm, peer, directory)
                before = capture(vm, directory).split(b"\n", 3)[3]
                tap(vm, 680, 424)  # Settings
                wait_ticks(vm, 1024, timeout=15)
                frame = capture(vm, directory).split(b"\n", 3)[3]
                if len(set(before)) < 8 or before[800 * 80 * 3:] == frame[800 * 80 * 3:]:
                    raise RuntimeError("No visible dashboard touch response")
                if leave:
                    tap(vm, 686, 309)  # System
                    wait_ticks(vm, 500)
                    tap(vm, 676, 112)  # Quit
                    wait(log, vm, b"MN boot LG")
                    check_lg(vm, peer, directory)
        checkpoint(vm, disk, after)
    data = log.read_bytes()
    if reverse in ("early", "trial"):
        start = b"MN boot trial" if update else b"MN boot previous"
        engaged = data.index(b"Rear gear detection 1(")
        if reverse == "early" and engaged >= data.index(start):
            raise RuntimeError("Reverse was not engaged before dashboard launch")
        if data.index(b"Rear gear detection 0(") >= data.index(b"MN boot responsive"):
            raise RuntimeError("Dashboard accepted while covered by the camera")
    identity = (kit / "Lab/unit.pem").exists()
    errors = data if identity else data.replace(b"LAB projection FAIL init", b"")
    if b"Exception '" in data or b"ShowErr is running" in data or re.search(rb"^LAB \w+ FAIL", errors, re.M):
        raise RuntimeError("Unexpected guest fault")
    if not cut and not expected.startswith("LG"):
        slot = "AB"[int(expected[-1]) - 1]
        required += (fr"LAB AppMain path=\Storage Card4\MN\{slot}\APP.EXE".encode(),
                     b"LAB AppMain manager=1 camera=1", b"LAB Bluetooth listener=1")
        if identity and update is None:
            required += (b"LAB RT trust Google root", b"LAB AAU attach peer")
        if not leave:
            forbidden += (b"MN boot LG", b"MN boot stopped=0")
    for event in required:
        if event not in data:
            raise RuntimeError(f"{name} missing {event!r}")
    for event in forbidden:
        if event in data:
            raise RuntimeError(f"{name} unexpectedly saw {event!r}")
    events = trace.read_bytes()
    if b"sdcard_read_block " not in events:
        raise RuntimeError("Missing SD trace")
    if b"sdcard_write_block " in events:
        check_disk(disk, after, trace)
    else:
        subprocess.run(["cmp", "-s", disk, after], check=True, timeout=120)
    check_volume(after)
    # A cut during copying must leave writes to the inactive slot, before any trial.
    if expected != "LG selected" and (update is None or (not cut and b"MN boot trial" in forbidden)):
        start = int(partition(disk).split("@@")[1])
        writes = re.findall(rb"sdcard_write_block addr (0x[0-9a-f]+)", events)
        if any(int(addr, 16) >= start for addr in writes):
            raise RuntimeError(f"{name} wrote to the application volume")
    print(f"PASS {name}: {expected}", flush=True)
    return after


def journal(disk, seq, slot, revision):
    pages = [get(disk, name + "/BOOT.DAT") for name in "AB"]
    for data in pages:
        if (len(data) != 512 or data[:8] != b"MNJRNL01" or
                sha256(data[:480]).digest() != data[480:]):
            raise RuntimeError("Bad journal page")
    latest = max(pages, key=lambda data: struct.unpack_from("<I", data, 8))
    if struct.unpack_from("<III", latest, 8) != (seq, slot, revision):
        raise RuntimeError("Unexpected boot state")


def recovery(test, disk, active, a, freeze, restore):
    """Interruption with no previous dashboard, live LG handoff, and restore before LG paints."""
    no_launch = (b"MN boot previous", b"MN boot trial", b"MN boot confirmed")
    mid = test("first-copy", disk, "copying", update=a, cut=True, forbidden=no_launch)
    journal(mid, 3, 0, 1)
    copied = get(mid, "A/APP.EXE")
    if copied[:2] != b"MZ" or copied == a[368:]:
        raise RuntimeError("Missed the first partial copy")
    no_stick = test("first-without-key", mid, "LG", forbidden=no_launch)
    journal(no_stick, 3, 0, 1)
    done = test("first-with-key", no_stick, "confirmed 1", update=a, required=(b"MN boot resume",))
    journal(done, 5, 1, 1)
    frozen = test("freeze-camera", disk, "LG selected", update=freeze, reverse="lg",
                  required=(b"MN boot confirmed 1", b"MN test frozen UI", b"MN boot stopped=1"))
    journal(frozen, 6, 0, 1)
    cut = test("restore-cut", active, "LG selected", update=restore, cut=True)
    journal(cut, 6, 0, 3)
    restored = test("restore-restart", cut, "LG", forbidden=no_launch)
    journal(restored, 6, 0, 3)
    if get(done, "A/APP.EXE") != a[368:] or get(restored, "A/APP.EXE") != a[368:]:
        raise RuntimeError("Unexpected slot A after resume or restore")


def run(folder, kit, sim, qemu):
    disk = provision(folder, kit)

    def test(name, disk, expected, **kwargs):
        return boot(name, disk, kit, sim, qemu, expected, **kwargs)

    a = release(folder, kit, 1, "Dashboard.exe")
    b = release(folder, kit, 2, "Dashboard.exe")
    restore = release(folder, kit, 3)
    no_trial = (b"MN boot trial", b"MN boot copying", b"MN boot confirmed")
    test("original", disk, "LG", forbidden=no_trial)
    active = test("install", disk, "confirmed 1", update=a, reverse="early")
    journal(active, 5, 1, 1)
    test("reverse-at-boot", active, "previous 1", reverse="early", forbidden=no_trial)
    test("unplugged", active, "previous 1", reverse="dashboard", forbidden=no_trial)
    quit_disk = test("quit", active, "previous 1", leave=True, required=(b"MN boot stopped=1",))
    journal(quit_disk, 5, 1, 1)
    test("after-quit", quit_disk, "previous 1", forbidden=no_trial)
    test("bad-signature", active, "previous 1", update=b[:113] + bytes(255) + b[368:], forbidden=no_trial)
    test("bad-payload", active, "previous 1", update=b[:-1] + b"!", forbidden=no_trial)
    test("truncated", active, "previous 1", update=b[:-1], forbidden=no_trial)
    removed = test("usb-read", active, "previous 1", update=b, unplug="read", forbidden=no_trial)
    journal(removed, 5, 1, 1)
    for binary, marker in (("Hang.exe", b"MN test no heartbeat"), ("Exit.exe", b"MN test early exit")):
        failed = test(binary[:-4], active, "previous 1", update=release(folder, kit, 2, binary),
                      required=(marker, b"MN boot stopped=1"), forbidden=(b"MN boot confirmed",))
        journal(failed, 7, 1, 2)
    freeze = release(folder, kit, 1, "Freeze.exe")
    frozen = test("freeze", disk, "LG selected", update=freeze,
                  required=(b"MN boot confirmed 1", b"MN test frozen UI", b"MN boot stopped=1"))
    journal(frozen, 6, 0, 1)
    test("after-freeze", frozen, "LG", forbidden=(*no_trial, b"MN boot previous", b"MN test frozen UI"))
    # Lose the end of the LG selection record. The older page still selects Freeze.exe.
    torn = folder / "torn.img"
    subprocess.run(["cp", "--sparse=always", frozen, torn], check=True)
    put(torn, "B/BOOT.DAT", get(torn, "B/BOOT.DAT")[:256] + bytes([255]) * 256)
    repaired = test("torn-freeze", torn, "LG selected",
                    required=(b"MN boot previous 1", b"MN test frozen UI", b"MN boot stopped=1"))
    journal(repaired, 6, 0, 1)
    test("after-torn-freeze", repaired, "LG", forbidden=(*no_trial, b"MN boot previous"))
    test("first-hang", disk, "LG", update=release(folder, kit, 1, "Hang.exe"),
         required=(b"MN test no heartbeat", b"MN boot stopped=1"))

    partial = active
    for i in range(2):
        partial = test(f"cut-{i}", partial, "copying", update=b, cut=True,
                       required=(b"MN boot resume",) if i else (), forbidden=(b"MN boot trial",))
        journal(partial, 6, 1, 2)
        copied = get(partial, "B/APP.EXE")
        if copied[:2] != b"MZ" or copied == b[368:] or get(partial, "A/APP.EXE") != a[368:]:
            raise RuntimeError("Expected incomplete B and intact A")
    test("source-missing", partial, "previous 1", forbidden=no_trial)
    updated = test("resume", partial, "confirmed 2", update=b, required=(b"MN boot resume",),
                   unplug="copy", reverse="trial")
    journal(updated, 8, 2, 2)
    if get(updated, "A/APP.EXE") != a[368:] or get(updated, "B/APP.EXE") != b[368:]:
        raise RuntimeError("A or B changed after resume")
    test("cold-b", updated, "previous 2", forbidden=no_trial)
    for name, old, target, update, expected in (("first", disk, 1, a, "LG"),
                                                ("second", active, 2, b, "previous 1")):
        interrupted = test(name + "-trial", old, f"trial {target}", update=update, cut=True,
                           forbidden=(b"MN boot confirmed",))
        test(name + "-rollback", interrupted, expected, update=update, forbidden=no_trial)
    restored = test("restore", updated, "LG selected", update=restore, reverse="lg")
    journal(restored, 9, 0, 3)
    test("restore-unplugged", restored, "LG", forbidden=no_trial)
    test("stale-update", restored, "LG", update=b, forbidden=no_trial)
    recovery(test, disk, active, a, freeze, restore)


if __name__ == "__main__":
    install_exit_handlers()
    firmware, kit, sim, qemu = (Path(arg).resolve() for arg in sys.argv[1:])
    verify(sim.parent / "root/upgrade/Storage Card", kit, firmware / "build/rt/installed.exe")
    with tempfile.TemporaryDirectory(prefix="mn-", dir=os.environ.get("TMPDIR", ROOT / "build")) as tmp:
        folder = Path(tmp)
        build(firmware, folder)
        run(folder, kit, sim, qemu)
