# SPDX-License-Identifier: MIT
"""Exercise stock Blue with a simulated phone or a passive UART in disposable CE guests."""
from array import array
from contextlib import contextmanager
import math
from pathlib import Path
import wave
import shutil
import sys
import tempfile
from unittest.mock import patch

import appmain
from aoa_peer import Phone
from boot import button, capture, release, tap, wait_ticks, wait_uart


def pair(vm, log, directory):
    def expect(marker, start=0):
        return wait_uart(log, marker, start=start, timeout=30, vm=vm)

    reset = expect(b"CTLAB csr op=2 id=4002")
    expect(b"CTLAB bcsp_conf_resp", reset)
    expect(b"CTLAB hci opcode=1009 event=0e status=0", reset)
    ready = expect(b"LAB Bluetooth ready=1")
    expect(b"LAB Bluetooth paired=0", ready)
    wait_ticks(vm, 400)
    before = capture(vm, directory)
    start = log.stat().st_size
    if b"LAB Bluetooth hands_free=1" in log.read_bytes():
        raise RuntimeError("Reported a phone before pairing")
    tap(vm, 272, 112)
    expect(b"LAB Bluetooth visible=1", start)
    accepted = expect(b"CTLAB acl accepted", start)
    matched = expect(b"CTLAB phone matched", accepted)
    paired = expect(b"LAB Bluetooth paired=1", matched)
    expect(b"LAB Bluetooth visible=0", paired)
    rfcomm = expect(b"CTLAB hfp_rfcomm_open", matched)
    slc = expect(b"CTLAB hfp_slc", rfcomm)
    expect(b"LAB Bluetooth hands_free=1", slc)
    wait_ticks(vm, 800)
    screen = capture(vm, directory)
    if screen == before:
        raise RuntimeError("Pairing did not change the Bluetooth page")
    (appmain.BUILD / "feature-bluetooth-connected.ppm").write_bytes(screen)
    start = log.stat().st_size
    tap(vm, 674, 110)
    ready = expect(b"LAB Bluetooth ready=1", start)
    expect(b"LAB Bluetooth paired=1", ready)
    wait_ticks(vm, 500)
    if b"LAB Bluetooth hands_free=0" in log.read_bytes()[slc:]:
        raise RuntimeError("Hands-free disconnected after setup")
    print("PASS: stock Blue.exe ready, phone paired, RFCOMM and HFP confirmed by Blue.exe", flush=True)


class BluetoothPhone(Phone):
    @contextmanager
    def guest(self, command, directory, stream, *peers):
        with Phone("bt-control") as control:
            self.control = control.socket
            with super().guest(command, directory, stream, *peers, control) as vm:
                yield vm


def tone(data, rate, hz):
    # Correlate both slots over 100 ms. Count only complete windows above the noise floor.
    n = rate // 10
    basis = [complex(math.cos(i * math.tau * hz / rate), math.sin(i * math.tau * hz / rate))
             for i in range(n)]
    samples = array("h", data)
    if sys.byteorder != "little":
        samples.byteswap()
    for channel in (samples[::2], samples[1::2]):
        hits = sum(abs(sum(a * b for a, b in zip(basis, channel[i:i+n]))) > n * 100
                   for i in range(0, len(channel) - n + 1, n))
        if hits < 5:
            raise RuntimeError(f"Missing {hz} Hz at {rate} Hz, got {hits} windows")


def profiles(vm, log, directory, control):
    def music():
        # Blue buffers SBC before it opens waveOut. Wait for a second of new PCM.
        path = directory / "speakers.wav"
        size = 48000 * 4
        initial = path.stat().st_size if path.exists() else 0
        for _ in range(24):
            wait_ticks(vm, 250)
            if path.exists() and path.stat().st_size >= initial + size:
                with path.open("rb") as stream:
                    stream.seek(-size, 2)
                    tone(stream.read(size), 48000, 1000)
                return
        raise RuntimeError("Bluetooth playback did not reach the speakers")

    def expect(marker, start=0):
        return wait_uart(log, marker, start=start, timeout=40, vm=vm)

    def action(x, y, marker):
        start = log.stat().st_size
        tap(vm, x, y)
        return expect(marker, start)

    def key(x, code):
        pressed = action(x, 333, f"CTLAB avrcp_key op={code} released=0".encode())
        expect(f"CTLAB avrcp_key op={code} released=1".encode(), pressed)
        return pressed

    expect(b"CTLAB media_open channel=2")
    expect(b"CTLAB a2dp_packets=65 ")
    action(307, 432, b"LAB AppMain audio source=0 ")
    wait_ticks(vm, 320)
    selected = action(416, 117, b"LAB AppMain audio source=5 ")
    expect(b"LAB Bluetooth command=01070502 value=0 posted=1", selected)
    music()
    (appmain.BUILD / "feature-bluetooth-media.ppm").write_bytes(capture(vm, directory))
    expect(b"CTLAB a2dp_suspended", key(262, "46"))
    key(416, "4b")
    key(108, "4c")
    expect(b"CTLAB a2dp_streaming", key(262, "44"))
    wait_ticks(vm, 900)
    print("PASS: Bluetooth source, AVRCP pause, next, previous and resume", flush=True)

    def ring():
        start = log.stat().st_size
        control.sendall(b"C")
        expect(b"LAB Bluetooth call=1 ", start)
        wait_ticks(vm, 350)

    # The same spot controls playback before the call and Answer afterwards.
    start = log.stat().st_size
    button(vm, (217, 322))
    wait_ticks(vm, 280)
    ring()
    release(vm)
    wait_ticks(vm, 320)
    events = log.read_bytes()[start:]
    if b"CTLAB avrcp_key " in events or b"CTLAB call_active " in events:
        raise RuntimeError("The interrupted touch controlled playback or answered the call")
    print("PASS: incoming call cancelled held playback control", flush=True)
    incoming = capture(vm, directory)
    (appmain.BUILD / "feature-bluetooth-call.ppm").write_bytes(incoming)
    start = log.stat().st_size
    button(vm, (217, 292))
    wait_ticks(vm, 280)
    held = capture(vm, directory)
    buttons = slice(249 * 2400, 359 * 2400)
    if incoming.split(b"\n", 3)[3][buttons] == held.split(b"\n", 3)[3][buttons]:
        raise RuntimeError("Answer did not highlight while held")
    if b"CTLAB call_active " in log.read_bytes()[start:]:
        raise RuntimeError("Answered before release")
    release(vm)
    answered = expect(b"CTLAB call_active by=guest", start)
    expect(b"CTLAB sco_connected", answered)
    expect(b"LAB Bluetooth call=3 audio=1", answered)
    expect(b"LAB AppMain request w=00671504 value=1 status=1", answered)
    expect(b"CTLAB sco_pcm_from_phone frames=8000", answered)
    expect(b"CTLAB sco_pcm_to_phone frames=8000", answered)
    wait_ticks(vm, 950)
    (appmain.BUILD / "feature-bluetooth-active.ppm").write_bytes(capture(vm, directory))
    ended = action(583, 292, b"CTLAB call_ended by=guest")
    expect(b"CTLAB sco_closed", ended)
    expect(b"LAB AppMain request w=00671504 value=0 status=1", ended)
    wait_ticks(vm, 700)
    ring()
    rejected = action(583, 292, b"CTLAB call_ended by=guest")
    expect(b"LAB Bluetooth call=0 ", rejected)
    print("PASS: incoming call, answer, SCO, hang up and reject", flush=True)

    for loss in (b"D", b"L"):
        wait_ticks(vm, 650)
        start = log.stat().st_size
        control.sendall(loss)
        lost = expect(b"LAB Bluetooth hands_free=0", start)
        auto = expect(b"LAB Bluetooth command=01010501 value=0 posted=1", lost)
        if loss == b"L":
            missed = expect(b"CTLAB page timeout", auto)
            failed = expect(b"LAB Bluetooth reconnect failed", missed)
            control.sendall(b"R")
            auto = expect(b"LAB Bluetooth command=01010501 value=0 posted=1", failed)
        bond = expect(b"CTLAB bond restored", expect(b"CTLAB guest reconnected", auto))
        expect(b"LAB Bluetooth hands_free=1", expect(b"CTLAB hfp_slc", bond))
        expect(b"CTLAB media_open channel=2", bond)
        expect(b"CTLAB a2dp_packets=65 ", bond)
        music()
        if b"CTLAB phone matched" in log.read_bytes()[start:]:
            raise RuntimeError("The phone paired again after link loss")
        expect(b"CTLAB a2dp_suspended", key(262, "46"))
        expect(b"CTLAB a2dp_streaming", key(262, "44"))
    print("PASS: HFP, A2DP and AVRCP reconnect twice, including after a page timeout", flush=True)


def check_audio(directory):
    with wave.open(str(directory / "speakers.wav"), "rb") as stream:
        if stream.getparams()[:3] != (2, 2, 48000):
            raise RuntimeError("Unexpected CE audio format")
        output = stream.readframes(stream.getnframes())
    tone(output, 48000, 800)   # phone voice
    tone((directory / "uplink.pcm").read_bytes(), 8000, 500)  # simulated microphone
    print("PASS: A2DP and SCO tones on the speakers, microphone tone on the SCO uplink")


def observe(image, sim, qemu, present, active=False):
    original_disk = appmain.emmc.from_folders
    original_board = appmain.board_command
    expected = f"LAB AppMain Bluetooth service={int(present)}".encode()
    name = "started" if present else "absent"
    row = None

    def stage(directory, root):
        source = sim.parent / "root/upgrade/Storage Card/System"
        target = root / "Storage Card/System"
        (target / "qemu-blue.lab").touch()
        if active:
            (target / "qemu-audio.lab").touch()
        if present:
            shutil.copyfile(source / "Blue.exe", target / "Blue.exe")
        shutil.copyfile(source / "QtCore4.dll", target / "QtCore4.dll")
        return original_disk(directory, root)

    def exercise(vm, directory, peer, _phone, _context):
        nonlocal row
        log = directory / "uart.log"
        if not peer.boot.wait(60):
            raise TimeoutError("Missing manager startup request")
        peer.notify(2, 0, bytes.fromhex(peer.profile["boot"]))
        wait_uart(log, appmain.READY, timeout=60, vm=vm)
        wait_uart(log, expected, timeout=60, vm=vm)
        wait_ticks(vm, 500)
        tap(vm, 684, 424)
        wait_ticks(vm, 300)
        if active:
            (appmain.BUILD / "feature-settings.ppm").write_bytes(capture(vm, directory))
        tap(vm, 495 if active else 687, 308)  # Direct Bluetooth tile or System.
        peer.watchdog.clear()
        if not peer.watchdog.wait(30):
            raise TimeoutError("Manager watchdog missing during the Bluetooth check")
        wait_ticks(vm, 500)
        last = [line for line in log.read_bytes().splitlines() if line.startswith(b"LAB AppMain Bluetooth ")]
        if last[-1] != expected:
            raise RuntimeError("Bluetooth service state changed unexpectedly")
        wait_uart(log, b"LAB Bluetooth listener=1", vm=vm)
        if not active:
            tap(vm, 457, 111)
        wait_ticks(vm, 350)
        request = b"LAB Bluetooth query=0 posted=1"
        if active:
            pair(vm, log, directory)
            profiles(vm, log, directory, _phone.control)
            peer.watchdog.clear()
            if not peer.watchdog.wait(30):
                raise TimeoutError("Missing manager watchdog after Bluetooth connection")
            return
        if present:
            wait_uart(log, request, vm=vm)
            wait_uart(log, b"LAB Bluetooth readiness timeout", vm=vm)
            wait_ticks(vm, 300)
            timeout_row = capture(vm, directory).split(b"\n", 3)[3][140 * 2400:186 * 2400]
            start = log.stat().st_size
            tap(vm, 674, 110)
            wait_ticks(vm, 300)
            if request not in log.read_bytes()[start:]:
                raise RuntimeError("Refresh did not issue a readiness query")
            if capture(vm, directory).split(b"\n", 3)[3][140 * 2400:186 * 2400] == timeout_row:
                raise RuntimeError("Bluetooth page did not show a pending request")
            wait_uart(log, b"LAB Bluetooth readiness timeout", start=start, vm=vm)
            wait_ticks(vm, 350)
        elif b"LAB Bluetooth query=" in log.read_bytes():
            raise RuntimeError("Bluetooth queried an absent service")
        if b"LAB Bluetooth ready=" in log.read_bytes() or b"LAB Bluetooth query=1" in log.read_bytes():
            raise RuntimeError("Controller or paired list reported on a UART sink")
        screen = capture(vm, directory)
        (appmain.BUILD / f"feature-bluetooth-{name}.ppm").write_bytes(screen)
        row = screen.split(b"\n", 3)[3][140 * 2400:186 * 2400]
        if present and row != timeout_row:
            raise RuntimeError("Bluetooth page did not return to the timeout state")

    def board(_qemu, *args):
        if not active:
            return original_board(qemu, *args)
        path = tmp.replace(",", ",,")
        return original_board(qemu, *args, audio=f"wav,path={path}/speakers.wav", mic_tone=True) + [
            "-chardev", f"file,id=psc0-tx,path={path}/uplink.pcm"]

    with (tempfile.TemporaryDirectory(prefix="bt-", dir=appmain.BUILD) as tmp,
          patch.object(appmain.emmc, "from_folders", stage),
          patch.object(appmain, "board_command", board),
          patch.object(appmain, "Phone", BluetoothPhone if active else Phone),
          patch.object(appmain, "exercise", exercise)):
        appmain.run(image, sim, Path(tmp))
        if active:
            check_audio(Path(tmp))
    return row


if __name__ == "__main__":
    appmain.install_exit_handlers()
    appmain.BUILD = appmain.ROOT / "build/firmware"
    inputs = [Path(arg).resolve() for arg in sys.argv[1:4]]
    if sys.argv[4:] == ["--peer"]:
        observe(*inputs, True, active=True)
        sys.exit(0)
    if observe(*inputs, False) == observe(*inputs, True):
        raise RuntimeError("Expected the Bluetooth service row to change")
    print("PASS: Blue.exe detected, readiness timed out twice, no request without service")
