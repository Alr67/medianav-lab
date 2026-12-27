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
from aausb import prepare_guest
from aoa_peer import Phone
from boot import expect_screen, insert_stick, rpc, tap, wait_uart
import guest_io
from phone_demo import check_screen
from run import ROOT, board_command, install_exit_handlers


@contextmanager
def attach(vm, phone, directory, classpath, pin, index, *, refuse=False):
    log = directory / f"jvm-{index}.log"
    java = Path(os.environ["JAVA_HOME"]) / "bin/java" if os.environ.get("JAVA_HOME") else "java"
    command = [java, "-Xmx192m", f"-Djava.io.tmpdir={directory}", f"-Duser.home={directory}",
               "-cp", classpath, "BenchKt", ROOT / "build/phone.h264", pin, str(index)]
    if refuse:
        command.append("--reject")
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


def exercise(qemu, image, classpath, directory, *, refuse):
    cert, key = certificate(directory, "unit")
    pin = sha256(ssl.PEM_cert_to_DER_cert(cert.read_text())).hexdigest()
    kernel, disk, stick = prepare_guest(directory, image, "projection.exe", cert, key)
    before = guest_io.sha256(stick)
    log, wav = directory / "uart.log", directory / "speech.wav"
    screens = json.loads(subprocess.check_output(["node", "tests/compare.mjs", "--projection"]))
    command = board_command(qemu, kernel, disk, False, audio="wav,path=" + str(wav).replace(",", ",,"),
                            mic_tone=True)
    with (Phone() as first, Phone("replug") as second, log.open("wb") as stream,
          first.guest(command, directory, stream, second) as vm):
        for i, phone in enumerate((first, second)):
            wait_uart(log, b"LAB AAU attach peer\n", count=i + 1, timeout=45, vm=vm)
            if refuse:
                with attach(vm, phone, directory, classpath, pin, 0, refuse=True):
                    pass
                if b"service discovery" in log.read_bytes():
                    raise RuntimeError("Unexpected service discovery after a rejected certificate")
                print("Matched AARE refusal of a different guest certificate", flush=True)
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
                tap(vm, 600, 400)
                if i:
                    wait_uart(log, b"LAB projection session -2\n", vm=vm)
                else:
                    wait(b"UNPLUG")
                    rpc(vm, "device_del", id="peer")
            if i:
                # The JVM must receive the goodbye reply before we remove the USB device.
                rpc(vm, "device_del", id="peer")
            else:
                wait_uart(log, b"LAB projection disconnect 1167\n", vm=vm)
            expect_screen(vm, directory, "restored radio", screens["preset"])
        wait_uart(log, b"LAB AAU attach stick\n", vm=vm)
        insert_stick(vm, stick)
        wait_uart(log, b"LAB projection OK\n", vm=vm)
    guest_io.check_speech(wav, count=2)
    if before != guest_io.sha256(stick):
        raise RuntimeError("The read-only USB image changed")
    print("PASS: AARE with CE, touch, media and navigation keys, playback status, speech, microphone, "
          "day mode, radio, reconnect and USB handback")


if __name__ == "__main__":
    install_exit_handlers()
    for refuse in (True, False):
        with tempfile.TemporaryDirectory(prefix="aare-", dir=ROOT / "build") as tmp:
            exercise(Path(sys.argv[1]), Path(sys.argv[2]), sys.argv[3], Path(tmp), refuse=refuse)
