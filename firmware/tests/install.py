# SPDX-License-Identifier: MIT
"""Exercise the sealed CE programs from a virtual USB stick beside a real LG guest."""
import os
import re
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from hashlib import sha256
from pathlib import Path

import emmc
from boot import (
    capture,
    double_click,
    expect_screen,
    insert_stick,
    make_stick,
    rpc,
    rtc,
    tap,
    wait_ticks,
    wait_uart,
)
from preferences import checkpoint
from run import ROOT, board_command, install_exit_handlers, load_kernel
from stock_boot import (
    LG_SCREENS,
    boot_reply,
    exercise_lg,
    expect_lg,
    expect_watchdog,
    micom_guest,
    verify,
)

FIXTURES = ROOT / "build/firmware/preview"
HOME = "c1e14671b9b657f9dfd8f82e56563561e52dd498c6fbbb2d8dc253e6655529fb"
FAULTS = {"Hung": "Hung", "compound": "Hung", "camera-hung": "Hung", "camera-both": "Hung",
          "Startup": "Startup", "slow": "Slow", "Exit": "Exit", "noalloc": "NoAlloc",
          "noinput": "NoInput", "nowatch": "NoWatch", "midguard": "MidGuard",
          "stopfailure": "StopFailure", "denied": "Denied", "denied-guard": "Denied",
          "denied-usb": "Denied", "camera-denied": "Denied", "unsignalled": "Unsignalled",
          "blocked-focus": "BlockedLG", "missing-lg": "MissingLG", "late-probe": "LateProbe",
          "camera-short": "Busy", "late-focus": "LateFocus", "missing-camera": "MissingCamera",
          "camera-long": "Denied", "camera-orphan": "Denied", "camera-late-exit": "LateExit",
          "paint-cancel": "PaintCancel", "repaint-cancel": "RepaintCancel"}
RESTORE_CAMERA = {"camera-restore": b"restore requested", "camera-restore-ack": b"restore stop confirmed",
                  "camera-restore-second": b"restore unavailable"}
MODES = {"guard": "g", "compound": "g", "camera-both": "g", "control": "c", "camera-control": "c",
         "restore": "r", "notice-cut": "r", **dict.fromkeys(RESTORE_CAMERA, "r"),
         "camera-restore-second": "z", "restore-busy": "w", "camera-late-exit": "l",
         "restore-unplug": "r", "restore-cut": "r", "restore-prompt": "p",
         "no-session": "a", "mismatch": "m", "duplicate": "d", "stale": "s",
         "retry-intact": "i", "retry-short": "t", "restore-checking": "v", "restore-corrupt": "m",
         "unacknowledged": "u", "start-cut": "b", "denied-guard": "g", "checked-cut": "r",
         "late-probe": "g", "late-focus": "g", "camera-orphan": "o", "restore-start": "e", "restore-changed": "f"}
CUTS = ("start-cut", "confirm-cut", "checking-cut", "running", "restore-cut", "checked-cut", "notice-cut")
COLD_ONLY = ("blocked-focus", "missing-lg", "missing-camera", "late-probe")
CAMERA_STOP = ("camera-denied", "camera-short", "camera-long", "camera-orphan", "camera-late-exit")
UNCONFIRMED = ("denied", "denied-guard", "denied-usb", "unsignalled", "late-focus", *CAMERA_STOP, *COLD_ONLY)
DAMAGED = ("version", "residue", "Short", "Partial", "corrupt", "retry-short")
CAMERA = ("camera", "camera-hung", "camera-control", "camera-both", "camera-signal-loss",
          "camera-prompt", "camera-checking", *RESTORE_CAMERA, *CAMERA_STOP)


def desktop(vm, log, directory):
    # Only the test harness uses the CE desktop. Stock startup never calls it.
    expect_screen(vm, directory, "desktop",
                  "7eca37cd4920dee087cb7199b9ca0348d285803a711c9bf1a96024a02cf42d41", timeout=60)
    wait_ticks(vm, 2048, timeout=30)
    double_click(vm, (37, 19))
    wait_ticks(vm, 1200, timeout=20)
    double_click(vm, (186, 136))  # MD, mounted last.
    wait_ticks(vm, 800, timeout=15)
    double_click(vm, (35, 71))
    wait_uart(log, b"MN check copied", vm=vm, timeout=30)
    wait_ticks(vm, 512)
    rpc(vm, "device_del", id="lab-usb")


def check_lg(vm, peer, directory):
    expect_lg(vm, directory, "home")
    wait_ticks(vm, 800, timeout=15)
    tap(vm, 133, 178)
    expect_lg(vm, directory, "radio")
    expect_watchdog(peer)


def check_disk(disk, restart, trace):
    # A final comparison alone misses transient FAT writes before a power cut.
    with disk.open("rb") as stream:
        stream.seek(446 + 16 + 8)
        size = int.from_bytes(stream.read(4), "little") * 512
    if not size or subprocess.run(["cmp", "-s", "-n", str(size), disk, restart], check=False).returncode:
        raise RuntimeError("Changed MBR or stock system partition")
    writes = re.findall(r"sdcard_write_block addr (0x[0-9a-f]+)", trace.read_text())
    if not writes or min(int(addr, 16) for addr in writes) < size:
        raise RuntimeError("Missing SD trace or a write to the MBR or system partition")


def cold_kernel(disk, kit):
    # A separate reference kernel can hide a truncated FAT chain on the captured disk.
    image = disk.with_suffix(".bin")
    emmc.tool(disk, "mcopy", "-i", f"{disk.name}@@1M", "::/NK.bin", image.name)
    if image.read_bytes() != (kit / "Storage Card/NK.bin").read_bytes():
        raise RuntimeError("The kernel on the captured disk no longer matches the kit")
    kernel = disk.with_suffix(".raw")
    kernel.write_bytes(load_kernel(image))
    return kernel


def pixels(vm, directory):
    return capture(vm, directory).split(b"\n", 3)[3]


def reverse(name, vm, peer, directory):
    from camera import picture, warning
    signal = name != "camera-signal-loss"
    rpc(vm, "qom-set", path="/machine", property="camera-signal", value=signal)
    peer.notify(2, 4, b"\1")  # Ignition.
    wait_ticks(vm, 500)
    log = directory / "uart.log"
    if name in RESTORE_CAMERA:
        wait_uart(log, b"MN " + RESTORE_CAMERA[name], vm=vm, timeout=60, interval=0.005)
    start = rtc(vm)
    peer.notify(2, 0x31, b"\1")
    if name in RESTORE_CAMERA:
        # A continuous scan once hid the picture for the entire three-second kernel check.
        while True:
            wait_ticks(vm, 100, timeout=15)
            seen = picture(pixels(vm, directory))
            if (rtc(vm) - start) & 0xffffffff > 1024 or b"MN restore files" in log.read_bytes():
                raise RuntimeError("Reverse picture missing during the first second of the RestoreLG scan")
            if seen:
                break
    elif name not in ("camera-control", "camera-both", *CAMERA_STOP):
        wait_uart(directory / "uart.log", b"MN preview yielded to camera", vm=vm)
        if (rtc(vm) - start) & 0xffffffff >= 512:
            raise RuntimeError("Slow camera handoff")
    samples = {"camera-short": 1, "camera-long": 36, "camera-orphan": 36, "camera-late-exit": 12}.get(name, 6)
    for _ in range(samples):
        wait_ticks(vm, 1024, timeout=15)
        if not (picture if signal else warning)(pixels(vm, directory)):
            raise RuntimeError("Lost reverse picture or missing signal warning")
    if name in RESTORE_CAMERA:
        for marker in (b"MN restore stop confirmed", b"MN restore files 0", b"MN check restore returned"):
            wait_uart(log, marker, vm=vm, timeout=30)
        if name == "camera-restore-second":
            data = log.read_bytes()
            if (data.count(b"MN restore requested") != 1 or data.count(b"MN restore stop confirmed") != 1
                    or data.count(b"MN restore files ") != 1 or data.count(b"MN restore unavailable") != 1):
                raise RuntimeError("A second client interfered with the active restore check")
        if b"MN preview notice" in log.read_bytes():
            raise RuntimeError("Unexpected notice during reverse")
    if name in CAMERA_STOP and b"MN preview focus call returned" in log.read_bytes():
        raise RuntimeError("Attempted to cover reverse")
    peer.notify(2, 0x31, b"\0")
    if name in ("camera-short", "camera-long", "camera-orphan"):
        # With a passive controller Blue can own the display for another 20 s.
        for _ in range(25):
            events = (directory / "uart.log").read_bytes()
            if b"MN preview LG fallback unconfirmed" in events:
                raise RuntimeError("Gave up after reverse")
            if b"MN preview LG focus seen without confirmed exit" in events:
                break
            wait_ticks(vm, 1024, timeout=15)
        else:
            raise RuntimeError("No guarded return after reverse")
    for _ in range(20):
        wait_ticks(vm, 1024, timeout=15)
        if sha256(pixels(vm, directory)[80 * 2400:]).hexdigest() != LG_SCREENS["home"]:
            raise RuntimeError("LG did not retain the display after reverse")


def media(name, kit, sim, disk, directory):
    stick = make_stick(directory)
    emmc.tool(stick, "mcopy", "-i", stick.name, FIXTURES / "Check.exe", sim / "probe.exe", "::/")
    restore = (kit / "RestoreLG.exe").read_bytes()
    if name == "restore-corrupt":
        restore = restore[:-1] + bytes([restore[-1] ^ 1])
    emmc.tool(stick, "mcopy", "-i", stick.name, "-", "::/RestoreLG.exe", data=restore)
    data = ((FIXTURES / (FAULTS[name] + ".exe")) if name in FAULTS else kit / "Update.exe").read_bytes()
    if name in ("Short", "retry-short"):
        data = data[:-1]
    elif name == "Partial":
        data = data[:-32]
    elif name == "corrupt":
        data = data[:-1] + bytes([data[-1] ^ 1])
    elif name == "mismatch":
        # A second valid build with different padding, still usable on its own.
        body = data[:-32] + b"\0"
        data = body + sha256(body).digest()
    emmc.tool(stick, "mcopy", "-i", stick.name, "-", "::/Update.exe", data=data)
    mode = MODES.get(name, "q").encode()
    emmc.tool(stick, "mcopy", "-i", stick.name, "-", "::/ZCase.lab", data=mode)
    if name in ("version", "residue", "restore-changed"):
        modified = directory / "changed.img"
        subprocess.run(["cp", "--sparse=always", disk, modified], check=True, timeout=60)
        disk = modified
        disk.chmod(0o600)
        path, data = ("unit.pem", b"foreign") if name == "residue" else ("Version_Info.txt", b"9.1.2")
        emmc.tool(disk, "mcopy", "-o", "-i", f"{disk.name}@@1M", "-", "::/System/" + path, data=data)
    return stick, disk


def exercise(name, vm, peer, directory):
    log = directory / "uart.log"

    def event(marker, count=1):
        wait_uart(log, b"MN " + marker, vm=vm, timeout=120, count=count,
                  interval=0.005 if name in (*CUTS, "restore-unplug") else 0.05)

    def unplug():
        rpc(vm, "device_del", id="lab-usb")
        event(b"preview source lost")

    if name == "control":
        return
    if name == "camera-control":
        # Match the launcher's delay so the LG USB notification has cleared.
        for _ in range(10):
            wait_ticks(vm, 1024, timeout=15)
        expect_lg(vm, directory, "home")
        return reverse(name, vm, peer, directory)
    if name == "start-cut":
        return event(b"check process created")
    if name == "restore-busy":
        event(b"restore no session confirmed")
        event(b"preview files 2")
        event(b"preview refused")
        event(b"restore files 0")
        event(b"check scan excluded")
        data = log.read_bytes()
        if data.index(b"MN preview files 2") >= data.index(b"MN restore files 0"):
            raise RuntimeError("No overlap with the stand-alone RestoreLG scan")
        return
    if name in ("no-session", "unacknowledged"):
        event(b"restore no session confirmed" if name == "no-session" else b"restore stop unconfirmed")
        event(b"restore files 0")
        return event(b"check restore failed")
    if name == "restore-start":
        event(b"preview startup cancelled")
        event(b"restore stop confirmed")
        event(b"restore files 0")
        return event(b"check cancelled startup")
    if name == "restore-changed":
        event(b"check simulated exit")
        event(b"restore stop confirmed")
        event(b"restore files 1")
        return event(b"check restore failed")
    if name in DAMAGED:
        event(b"preview refused", 2 if name == "retry-short" else 1)
        return
    if name in ("nowatch", "midguard", "slow"):
        if name != "nowatch":
            event(b"test delayed start" if name == "slow" else b"test early guard exit")
        if name != "midguard":
            event(b"preview LG foreground")
        for _ in range(16):
            wait_ticks(vm, 1024, timeout=15)
        return

    event(b"preview confirm")
    confirmed = rtc(vm)
    wait_ticks(vm, 1024, timeout=15)
    if name == "confirm-cut":
        return
    if name == "waiting":
        event(b"preview LG foreground")
        if (rtc(vm) - confirmed) & 0xffffffff > 16 * 1024:
            raise RuntimeError("Prompt exceeded its deadline")
        return
    if name == "camera-prompt":
        return reverse(name, vm, peer, directory)
    if name == "preprompt":
        unplug()
        return event(b"preview LG foreground")
    if name == "restore-prompt":
        event(b"restore stop confirmed")
        return event(b"check cancelled prompt")

    tap(vm, 430 if name == "cancel" else 365, 270)
    if name == "cancel":
        event(b"preview cancelled")
        return event(b"preview LG foreground")
    event(b"preview checking")
    if name == "checking-cut":
        return
    if name == "camera-checking":
        return reverse(name, vm, peer, directory)
    if name == "restore-checking":
        event(b"restore stop confirmed")
        return event(b"check cancelled prompt")
    if name == "precopy":
        unplug()
        return event(b"preview LG foreground")
    if name in ("Startup", "noalloc"):
        event(b"test stalled startup" if name == "Startup" else b"test allocation failure")
        return event(b"preview LG foreground")
    if name in ("paint-cancel", "repaint-cancel"):
        if name == "repaint-cancel":
            event(b"preview ready")
        event(b"test camera during paint")
        event(b"preview paint cancelled")
        return event(b"preview LG foreground")
    event(b"preview ready")
    event(b"preview launched")
    quit_at = None
    if name == "running":
        return
    if name in ("guard", "compound", "camera-both"):
        event(b"check guard stopped")
        if name != "guard":
            event(b"test stalled UI")
        if name != "camera-both":
            return
    if name in UNCONFIRMED:
        event(b"test stalled UI")
        if name in CAMERA_STOP:
            reverse(name, vm, peer, directory)
        elif name == "denied-usb":
            unplug()
        if name in ("denied-guard", "late-probe", "late-focus", "camera-orphan"):
            event(b"check guard stopped")
        else:
            event(b"preview stop unconfirmed")
            event(b"test no exit self=0 result=" + (b"1" if name == "unsignalled" else b"0"))
        event(b"test no exit self=1")
        if name == "camera-short":
            event(b"test occupied foreground")
            event(b"preview waiting for foreground")
            event(b"test released foreground")
        if name == "late-focus":
            event(b"preview LG fallback unconfirmed")
            event(b"test delayed focus")
            return event(b"preview focus call returned")
        if name == "camera-late-exit":
            event(b"preview late exit")
            return event(b"check late stop unconfirmed")
        if name == "late-probe":
            event(b"preview LG fallback unconfirmed")
            event(b"test late LG reply")
            return wait_ticks(vm, 1024, timeout=15)
        if name in COLD_ONLY:
            event({"blocked-focus": b"test blocked focus", "missing-camera": b"test unknown camera",
                   "missing-lg": b"test lost LG identity"}[name])
            return event(b"preview LG fallback unconfirmed")
        return event(b"preview LG focus seen without confirmed exit")
    if name in CAMERA:
        if name == "camera-hung":
            event(b"test stalled UI")
        return reverse(name, vm, peer, directory)
    if name in ("restore", "restore-unplug", "restore-cut", "checked-cut", "notice-cut"):
        event(b"restore requested")
        if name == "restore-cut":
            return
        if name == "restore-unplug":
            if b"MN restore files" in log.read_bytes():
                raise RuntimeError("The restore check finished before USB removal")
            rpc(vm, "device_del", id="lab-usb")
        event(b"restore stop confirmed")
        if name == "checked-cut":
            return
        event(b"restore files 0")
        if name == "notice-cut":
            return event(b"preview notice")
        event(b"check restore returned")
    elif name == "direct-live":
        unplug()
    elif name in ("Hung", "stopfailure", "Exit"):
        event(b"test abrupt exit" if name == "Exit" else b"test stalled UI")
        if name == "stopfailure":
            event(b"test termination failure")
    elif name == "noinput":
        tap(vm, 708, 44)
        event(b"test dropped touch")
    elif name == "settings":
        for point in ((680, 424), (686, 309), (676, 112)):
            wait_ticks(vm, 500)
            quit_at = rtc(vm)
            tap(vm, *point)
    elif name == "standby":
        peer.notify(2, 0x20, b"\0")
        for _ in range(3):
            wait_ticks(vm, 1024, timeout=15)
        if sha256(pixels(vm, directory)[80 * 2400:]).hexdigest() in (HOME, LG_SCREENS["home"]):
            raise RuntimeError("Standby did not replace the active UI")
        peer.notify(2, 0x20, b"\0")
    else:
        if name == "duplicate":
            event(b"check second refused")
        elif name == "stale":
            event(b"check stale view refused")
        elif name == "mismatch":
            event(b"restore unmatched session")
            event(b"check restore returned")
        elif name == "restore-corrupt":
            event(b"restore refused")
            event(b"check restore returned")
        for _ in range(4):
            wait_ticks(vm, 1024, timeout=15)
        if sha256(pixels(vm, directory)[80 * 2400:]).hexdigest() != HOME:
            raise RuntimeError("Unexpected preview home or phone controls")
        quit_at = rtc(vm)
        tap(vm, 708, 44)
        if name == "retry-intact":
            event(b"preview LG foreground")
            if (rtc(vm) - quit_at) & 0xffffffff >= 3 * 1024:
                raise RuntimeError("First quit did not close the preview promptly")
            event(b"preview confirm", 2)
            wait_ticks(vm, 1024, timeout=15)
            tap(vm, 365, 270)
            event(b"preview launched", 2)
            quit_at = rtc(vm)
            tap(vm, 708, 44)
    event(b"preview LG foreground", 2 if name == "retry-intact" else 1)
    if quit_at is not None and (rtc(vm) - quit_at) & 0xffffffff >= 3 * 1024:
        raise RuntimeError("Quit did not close the preview promptly")
    if name == "noinput" and (rtc(vm) - confirmed) & 0xffffffff > 31 * 1024:
        raise RuntimeError("Session exceeded its deadline without touch")


def scenario(name, kit, sim, qemu, kernel, disk, directory):
    directory.mkdir()
    log = directory / "uart.log"
    stick, disk = media(name, kit, sim, disk, directory)
    cmd = board_command(qemu, kernel, disk, False, desktop=True, usb=stick)
    trace = directory / "writes.log"
    cmd.extend(["-trace", "enable=sdcard_write_block,file=" + str(trace)])
    restart = directory / "cold.img"
    with micom_guest(sim, cmd, directory) as (vm, peer):
        desktop(vm, log, directory)
        if name in CAMERA:
            config = bytearray.fromhex(peer.profile["registers"]["13:34"])
            config[0xb] = 4
            peer.profile["registers"]["13:34"] = config.hex()
        boot_reply(vm, peer)
        peer.notify(2, 0, bytes.fromhex(peer.profile["boot"]))
        wait_uart(log, b"MN check stock", vm=vm, timeout=60)
        expect_lg(vm, directory, "home")
        insert_stick(vm, stick)
        exercise(name, vm, peer, directory)
        if name not in (*CUTS, *COLD_ONLY):
            check_lg(vm, peer, directory)
        checkpoint(vm, disk, restart)
        evidence = log.read_bytes()
        if b"MN preview confirm" in evidence and b"MN restore stop confirmed" in evidence:
            before_ack = evidence.split(b"MN restore stop confirmed", 1)[0]
            if not (b"MN preview LG foreground" in before_ack or b"MN preview yielded to camera" in before_ack):
                raise RuntimeError("RestoreLG acknowledged the stop before the display handoff")
        forbidden = [b"MN test exit failed", b"MN test unsafe focus", b"MN check status failed", b"MN check launch failed",
                     b"LAB AppMain request", b"LAB Bluetooth", b"LAB AAU ", b"LAB preferences", b"LAB preview FAIL",
                     b"MN preview LG unconfirmed", b"Exception '",
                     b"ShowErr is running", b"MN preview staging"]
        if name not in UNCONFIRMED:
            forbidden.append(b"MN preview stop unconfirmed")
        else:
            forbidden.append(b"MN preview LG foreground")
            if name == "late-focus":
                forbidden.append(b"MN preview LG focus seen without confirmed exit")
            if name != "camera-late-exit":
                forbidden.append(b"MN preview late exit")
            if name == "blocked-focus" and evidence.count(b"MN test blocked focus") != 1:
                raise RuntimeError("Unexpected number of blocked foreground attempts")
            expected = 0 if name in (*COLD_ONLY, "camera-late-exit") else 1
            if evidence.count(b"MN preview focus call returned") != expected:
                raise RuntimeError("Unexpected number of foreground attempts")
        if name != "camera-restore-second":
            forbidden.append(b"MN restore unavailable")
        if name in ("restore-corrupt", "mismatch", "unacknowledged", "no-session", "restore-busy"):
            forbidden.append(b"MN restore stop confirmed")
        if name == "restore-start":
            forbidden.append(b"MN preview files")
        if name == "restore-cut":
            forbidden.append(b"MN restore stop confirmed")
        if name == "checked-cut":
            forbidden.append(b"MN restore files")
        if name == "notice-cut":
            forbidden.append(b"MN check restore returned")
        if name in (*DAMAGED, "cancel", "Startup", "slow", "nowatch", "noalloc", "midguard", "paint-cancel",
                    "restore-prompt", "restore-checking", "waiting", "preprompt", "precopy",
                    "camera-prompt", "camera-checking", "start-cut", "confirm-cut", "checking-cut"):
            forbidden.append(b"MN preview ready")
        if name in (*DAMAGED, "control", "no-session", "restore-busy", "unacknowledged", "camera-control",
                    "slow", "nowatch", "start-cut", "restore-start", "restore-changed"):
            forbidden.append(b"MN preview confirm")
        if any(marker in evidence for marker in forbidden):
            raise RuntimeError(f"{name}: unexpected activity or failed fallback")
    check_disk(disk, restart, trace)
    if name in (*CUTS, *COLD_ONLY):
        kernel = cold_kernel(restart, kit)
        # Both boots use the captured disk and its kernel. No lab desktop.
        for label, usb in (("attached", stick), ("detached", None)):
            cold = directory / label
            cold.mkdir()
            with micom_guest(sim, board_command(qemu, kernel, restart, False, usb=usb), cold) as (vm, peer):
                exercise_lg(vm, peer, cold)
                check_lg(vm, peer, cold)
                data = (cold / "uart.log").read_bytes()
                if any(marker in data for marker in (b"MN preview", b"MN restore", b"Exception '", b"ShowErr is running")):
                    raise RuntimeError("Unexpected program or exception during normal boot")
    result = "LG after cold boot only" if name in (*CUTS, *COLD_ONLY) else "responsive LG"
    print(f"PASS: {name}, {result} and unchanged system partition", flush=True)


def run(image, sim, kit, built, qemu, directory):
    verify(sim.parent / "root/upgrade/Storage Card", kit, built / "installed.exe")
    if image.read_bytes() != (kit / "Storage Card/NK.bin").read_bytes():
        raise ValueError("Wrong 9.1.3 kernel")
    kernel = directory / "nk.raw"
    kernel.write_bytes(load_kernel(image))
    disk = emmc.from_folders(directory, kit)

    def test(name):
        with tempfile.TemporaryDirectory(dir=directory) as tmp:
            work = Path(tmp) / name
            try:
                scenario(name, kit, sim, qemu, kernel, disk, work)
            except Exception:
                log = work / "uart.log"
                if log.exists():
                    for line in log.read_bytes().splitlines():
                        if line.startswith(b"MN "):
                            print(f"{name}: {line[:85]!r}", flush=True)
                raise

    cases = ["quit", "settings", "guard", "version", "Hung", "Exit", "Startup", "cancel", "Short",
             "Partial", "corrupt", "slow", "compound", "noinput", "nowatch", "noalloc", "midguard",
             "paint-cancel", "repaint-cancel",
             "stopfailure", "retry-intact", "retry-short", "standby", "control", "mismatch", "duplicate",
             "stale", "restore", "restore-prompt", "restore-unplug", "no-session", "restore-busy", "residue", "direct-live",
             "preprompt", "precopy", "waiting", "restore-start", "restore-changed", "restore-checking",
             "unacknowledged", "restore-corrupt",
             "denied", "denied-guard", "denied-usb", "unsignalled", "late-focus", *COLD_ONLY, *CUTS]
    if b"camera-signal=" in subprocess.check_output([qemu, "-M", "medianav,help"], timeout=10):
        cases[:0] = CAMERA
    else:
        print("SKIP: camera tests require the camera mode of rom/bluetooth/build.sh")
    with ThreadPoolExecutor(max_workers=2) as pool:
        list(pool.map(test, cases))


if __name__ == "__main__":
    install_exit_handlers()
    with tempfile.TemporaryDirectory(prefix="preview-", dir=os.environ.get("TMPDIR", ROOT / "build")) as tmp:
        run(*(Path(argument).resolve() for argument in sys.argv[1:]), Path(tmp))
