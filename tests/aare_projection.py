#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Use AARE's JVM phone stack over the same private USB fixture as the Python phone."""
from contextlib import contextmanager
from hashlib import sha256
import json
import os
from pathlib import Path
import ssl
import subprocess
import sys
import tempfile

from aa_phone import certificate
from aausb import finish_projection, prepare_guest
from aoa_peer import Phone
from boot import expect_screen, rpc, tap, wait_uart
import guest_io
from phone_demo import check_screen
from run import ROOT, board_command, install_exit_handlers


def java_command(directory, *args):
    java = Path(os.environ["JAVA_HOME"]) / "bin/java" if os.environ.get("JAVA_HOME") else "java"
    return [java, "-Xmx192m", f"-Djava.io.tmpdir={directory}", f"-Duser.home={directory}", *args]


@contextmanager
def attach(vm, phone, directory, classpath, pin, index, *options):
    log = directory / f"jvm-{index}.log"
    # Without a saved identity, the JVM phone makes a new one for each connection.
    identity = directory / "peer"
    saved = [f"-Dlab.identity={identity}"] if identity.with_suffix(".der").exists() else []
    command = java_command(directory, *saved, "-cp", classpath, "BenchKt",
                           ROOT / "build/phone.h264", pin, str(index), *options)
    phone.socket.setblocking(True)
    with (log.open("wb") as stream,
          subprocess.Popen(command, stdin=phone.socket, stdout=stream, stderr=stream) as app):
        try:
            rpc(vm, "device_add", **phone.device())
            yield lambda event: wait_uart(log, event + b"\n", vm=app)
            status = app.wait(timeout=8)
            if status or b"E/aap:" in log.read_bytes():
                raise RuntimeError(f"AARE phone failed with exit status {status}")
        except Exception:
            print(log.read_text(errors="replace")[-3500:], file=sys.stderr)
            raise
        finally:
            if app.poll() is None:
                app.kill()


def exercise(qemu, image, classpath, directory, *, rt, refuse):
    cert, key = certificate(directory, "unit")
    pin = sha256(ssl.PEM_cert_to_DER_cert(cert.read_text())).hexdigest()
    if rt:
        # The unit needs the phone's pin before it boots, so AARE's identity is made first.
        subprocess.run(java_command(directory, "-cp", classpath, "BenchKt", "--identity", directory / "peer"),
                       check=True, timeout=60)
        phone_pin = bytearray(sha256((directory / "peer.der").read_bytes()).digest())
        if refuse == "unit":
            phone_pin[0] ^= 1
        (directory / "phone.pin").write_bytes(phone_pin)
        kernel, disk, stick = prepare_guest(directory, image, "rt/projection.exe", cert, key,
                                            directory / "phone.pin", driver="rt/rtaausb.dll")
        closed, detached = b"LAB RT closed\n", b"LAB RT detached\n"
    else:
        kernel, disk, stick = prepare_guest(directory, image, "projection.exe", cert, key)
        closed, detached = b"LAB projection session -2\n", b"LAB projection disconnect 1167\n"
    before = guest_io.sha256(stick)
    log, wav = directory / "uart.log", directory / "speech.wav"
    screens = json.loads(subprocess.check_output(["node", "tests/compare.mjs", "--projection"]))
    command = board_command(qemu, kernel, disk, False, audio="wav,path=" + str(wav).replace(",", ",,"),
                            mic_tone=True)
    with (Phone() as first, Phone("replug") as second, log.open("wb") as stream,
          first.guest(command, directory, stream, second) as vm):
        for i, phone in enumerate((first, second)):
            wait_uart(log, b"LAB AAU attach peer\n", count=i + 1, timeout=45, vm=vm)
            if refuse == "phone":
                with attach(vm, phone, directory, classpath, pin, 0, "--reject"):
                    pass
                if b"service discovery" in log.read_bytes():
                    raise RuntimeError("Unexpected service discovery after a rejected certificate")
                print("Matched AARE refusal of a different guest certificate", flush=True)
                return
            if refuse == "unit":
                with attach(vm, phone, directory, classpath, pin, 0, "--rejected"):
                    wait_uart(log, b"LAB RT pin rejected\n", vm=vm)
                    rpc(vm, "device_del", id="peer")
                print("Matched unit refusal of a different phone certificate", flush=True)
                return
            with attach(vm, phone, directory, classpath, pin, 2 * i) as wait:
                wait(b"RUNNING")
                wait(b"NIGHT false" if i else b"NIGHT true")
                check_screen(vm, directory, 2 * i)
                tap(vm, 200, 400)
                check_screen(vm, directory, 2 * i + 1)
                wait(b"MIC OK")
                wait_uart(log, b"LAB projection microphone closed\n", count=i + 1, vm=vm)
                tap(vm, 136, 46)
                wait(b"FOCUS false")
                if not i:
                    expect_screen(vm, directory, "dashboard", screens["navReady"])
                    for step in screens["steps"]:
                        tap(vm, *step["tap"])
                        expect_screen(vm, directory, f"dashboard after {step['tap']}", step["sha256"])
                    wait(b"NIGHT false")
                    tap(vm, 400, 300)
                expect_screen(vm, directory, "connected radio", screens["connectedPreset"])
                jvm = directory / f"jvm-{2 * i}.log"
                focus = jvm.read_bytes().count(b"FOCUS ")
                tap(vm, 460, 430)
                expect_screen(vm, directory, "media tab", screens["media"])
                for x, key, state in ((108, 88, "playing"), (264, 85, "paused"), (420, 87, "stopped")):
                    tap(vm, x, 308)
                    wait(f"KEY {key} false".encode())
                    expect_screen(vm, directory, f"media {state}", screens[state])
                tap(vm, 300, 430)
                expect_screen(vm, directory, "radio after media keys", screens["connectedPreset"])
                if jvm.read_bytes().count(b"FOCUS ") != focus:
                    raise RuntimeError("Video focus changed during the media controls")
                tap(vm, 100, 430)
                expect_screen(vm, directory, "home with navigation", screens["navDay"])
                tap(vm, 328, 306)
                wait(b"KEY 65538 false")
                check_screen(vm, directory, 4)
                prior, _, resumed = jvm.read_bytes().partition(b"KEY 65538 false\n")
                if prior.count(b"FOCUS ") != focus or b"FOCUS true\n" not in resumed:
                    raise RuntimeError("Video focus must resume only after the navigation key")
                tap(vm, 136, 46)
                expect_screen(vm, directory, "home after navigation", screens["navDay"])
                tap(vm, 300, 430)
                expect_screen(vm, directory, "radio after navigation", screens["connectedPreset"])
                tap(vm, 536, 46)
                check_screen(vm, directory, 2 * i + 1)
                if i:
                    tap(vm, 600, 400)
                    wait_uart(log, closed, vm=vm)
                else:
                    tap(vm, 380, 46)
                    wait(b"UNPLUG")
                    rpc(vm, "device_del", id="peer")
            if i:
                # The JVM must receive the goodbye reply before we remove the USB device.
                rpc(vm, "device_del", id="peer")
            else:
                wait_uart(log, detached, vm=vm)
            expect_screen(vm, directory, "restored radio", screens["preset"])
        finish_projection(vm, log, stick, 2)
    guest_io.check_speech(wav, count=2)
    if before != guest_io.sha256(stick):
        raise RuntimeError("The read-only USB image changed")
    print("PASS: AARE with CE, touch, media and navigation keys, playback status, speech, microphone, "
          "day mode, radio, reconnect and USB handback")


if __name__ == "__main__":
    install_exit_handlers()
    if sys.argv[4:] not in ([], ["--rt"]):
        sys.exit("Usage: aare_projection.py QEMU IMAGE CLASSPATH [--rt]")
    rt = bool(sys.argv[4:])
    for refuse in ("phone", "unit", None) if rt else ("phone", None):
        with tempfile.TemporaryDirectory(prefix="aare-", dir=ROOT / "build") as tmp:
            exercise(Path(sys.argv[1]), Path(sys.argv[2]), sys.argv[3], Path(tmp), rt=rt, refuse=refuse)
