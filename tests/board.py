#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Smoke-test the QEMU board with a synthetic MIPS little-endian image."""

import os
from pathlib import Path
import select
import struct
import subprocess
import sys
import tempfile
import time
import wave

from run import install_exit_handlers


WIDTH, HEIGHT = 800, 480
PIXELS = (
    (0, 0, 0xF800, bytes((255, 0, 0))),
    (1, 0, 0x001F, bytes((0, 0, 255))),
    (799, 0, 0x07E0, bytes((0, 255, 0))),
    (0, 1, 0xF800, bytes((255, 0, 0))),
    (799, 479, 0x0410, bytes((0, 130, 132))),
)
MARKER = b"medianav board ok\n"
TIMEOUT = 10
SECTOR = 5
ORIGINAL = b"\x5a" * 512
WORDS = ((0, 0x12345678), (4, 0xA5C3F00F), (256, 0xDEADBEEF), (508, 0x0BADCAFE))


def guest(unsupported=None, *, mic_tone=False, buffered=False, gps=None):
    # The board loads the raw image at 0x80100000 and enters at +4.
    code = [0]
    zero, t0, t1, t2 = 0, 8, 9, 10

    def insn(op, rs, rt, immediate):
        code.append(op << 26 | rs << 21 | rt << 16 | (immediate & 0xFFFF))

    def load(reg, value):
        insn(0x0F, zero, reg, value >> 16)  # lui
        if value & 0xFFFF:
            insn(0x0D, reg, reg, value)  # ori

    def store(offset, value, op=0x2B):  # sw
        load(t1, value)
        insn(op, t0, t1, offset)

    def expect(value):
        load(t2, value)
        insn(0x05, t1, t2, -1)  # bne: park here if the check fails
        code.append(0)

    def wait_bit(offset):
        insn(0x23, t0, t1, offset)  # lw
        insn(0x0C, t1, t1, 1)  # andi
        insn(0x04, t1, zero, -3)  # beq back to the load
        code.append(0)

    def frames(count):
        load(t0, 0xB5000000)
        for _ in range(count):
            store(0x48, 3)
            wait_bit(0x48)

    def check(offset, value):
        insn(0x23, t0, t1, offset)
        expect(value)

    def report(message):
        load(t0, 0xB0102000)  # UART2
        store(0x100, 3)
        for byte in message:
            store(4, byte)

    if gps is not None:
        uart, gpic = 0xB0103000, 0xB0200000
        load(t0, gpic)
        store(0x40, 1 << 27)
        load(t0, uart)
        for offset, value in ((0x100, 3), (0x14, 3), (0x28, 0x35B), (0x10, 0x2F), (8, 5)):
            store(offset, value)
        check(0x28, 0x35B)
        check(0x14, 3)
        check(0x10, 0x29)
        store(0x18, 0x10)  # 16550 loopback, separate TX and RX addresses
        store(4, 0xA5)
        load(t0, gpic)
        check(0x30, 27)
        store(0x20, 1 << 27)  # Acknowledge while data is still available.
        check(0x30, 27)
        load(t0, uart)
        check(0, 0xA5)
        load(t0, gpic)
        check(0x30, 0xFF)
        load(t0, uart)
        for byte in range(17):
            store(4, byte)
        check(0x1C, 0x63)  # 16 bytes queued and one overrun
        check(0x1C, 0x61)
        check(0, 0)
        store(0x100, 0)
        check(8, 0)
        check(0x1C, 0x60)
        store(0x100, 3)
        store(0x18, 0)
        store(0x10, 0x2F)
        if gps:
            store(0x28, 0x6B7)  # No 9600 baud input at 4800.
        frames(75)
        load(t0, uart)
        check(0x1C, 0x60)  # Also silent by default at the correct speed.
        if gps:
            store(0x28, 0x35B)
            # Poll with interrupts disabled. The second fix starts at 2 s.
            for byte in (b"$GPRMC,120002.00,A,4851.5040,N,00217.6700,E,0.0,0.0,010126,,,S*45\r\n"
                         b"$GPGGA,120002.00,4851.5040,N,00217.6700,E,8,08,0.9,35.0,M,47.0,M,,*5C\r\n"):
                wait_bit(0x1C)
                check(0, byte)
                check(0x1C, 0x60)
    elif buffered:
        # Downsample 48 kHz to an 8 kHz sink, then switch to native 8 kHz.
        # Both descriptors fit the empty host ring, but the second spans 128 ms.
        for action in ("downsample", "play", "pause", "disable", "repoint", "restart"):
            report(f"TX {action}\n".encode())
            cfg = 0xF41D34F0 if action == "downsample" else 0xF42C74F0
            load(t0, 0xA0200000)
            for offset, value in ((0, 0xBF251904), (4, 4096), (8, 0x202000),
                                  (16, 0x10A0201C), (28, 0x200000 >> 5)):
                store(offset, value)
            load(t0, 0xB4002200)
            store(4, 0x200000)
            store(0, 9)
            store(0x0C, 1)
            load(t0, 0xB0A02000)
            for offset, value in ((0, 3), (4, 3), (8, cfg), (0x10, 1)):
                store(offset, value)
            if action == "restart":
                # Disable and immediately replay the descriptor at 8 kHz.
                load(t0, 0xB4002200)
                store(0, 8)
                store(0, 9)
                store(0x0C, 1)
            frames(2)  # 33 ms into the transfer
            if action == "pause":
                load(t0, 0xB0A02000)
                store(0x10, 2)
                frames(9)
                load(t0, 0xB4002200)
                check(0x10, 0)
                load(t0, 0xB0A02000)
                store(0x10, 1)
            cancelled = action in ("disable", "repoint")
            if cancelled:
                load(t0, 0xB4002200)
                if action == "disable":
                    store(0, 8)
                else:
                    store(4, 0x200040)
            checks = ((3, action == "downsample"), (5, not cancelled))
            if action == "restart":
                checks = ((9, False), (6, True))  # 183 and 283 ms for two 128 ms blocks.
            for ticks, expected in checks:
                frames(ticks)
                load(t0, 0xB4002200)
                check(0x10, expected)
            store(0, 8)
            store(0x10, 0)
            load(t0, 0xA0200000)
            check(0, 0xBF251904 if cancelled else 0x3F251904)
            load(t0, 0xB0A02000)
            store(0x10, 2)
    elif unsupported == "lcd":
        load(t0, 0xB5000000)
        insn(0x23, t0, t1, 0)  # lw from the unsupported LCD offset zero
    elif unsupported == "rate":
        load(t0, 0xB0A02000)
        store(0, 3)
        store(4, 3)
        store(8, 0xF41D14F0)  # unobserved 96 kHz configuration
        store(0x10, 0x10)
    elif unsupported == "psc0":
        load(t0, 0xB0A00000)
        store(0, 3)
        store(4, 3)
        store(8, 0xF41D34F0)  # PSC2's clock must not start PSC0.
        store(0x10, 0x11)
    elif unsupported == "capture":
        load(t0, 0xA0200080)
        store(0, 0xA7F51904)
        store(4, 4096)
        store(8, 0x10A0201C)
        store(16, 0x0FFFFFFC)  # crosses the end of RAM
        load(t0, 0xB4002300)
        store(4, 0x200080)
        store(0, 9)
        store(0x0C, 1)
    else:
        # Map VA 0x40000000 to the first MiB of the media RAM bank.
        for reg, value in ((0, 0), (5, 0x001FE000), (10, 0x40000000),
                           (2, (0x30000000 >> 6) | 0x17), (3, 0)):
            load(t1, value)
            code.append(0x40800000 | t1 << 16 | reg << 11)  # mtc0
        code.extend((0xC0, 0x42000002, 0xC0))  # tlbwi with hazard barriers
        for x, y, rgb565, _ in PIXELS:
            address = 0x40000000 + 2 * (y * WIDTH + x)
            load(t0, address)
            store(0, rgb565, 0x29)  # sh

        # Enable the modelled full-screen RGB565 window.
        load(t0, 0xB5000000)
        for offset, value in ((0x100, 0x3FE), (0x104, 0x2C58F9DF),
                              (0x108, 0x864000), (0x10C, 0x30000000),
                              (0x24, 1), (0x48, 3), (0x4C, 1)):
            store(offset, value)
        load(t0, 0xB0200000)
        store(0x48, 1 << (91 - 64))  # unmask LCD IRQ in GPIC bank 2
        insn(0x23, t0, t1, 0x30)  # lw from GPIC IRQ number
        expect(0xFF)

        # Wait for the next virtual LCD refresh to raise the interrupt.
        load(t0, 0xB5000000)
        wait_bit(0x48)
        load(t0, 0xB0200000)
        insn(0x23, t0, t1, 0x30)
        expect(91)
        store(0x28, 1 << (91 - 64))  # GPIC ack cannot clear an active level.
        insn(0x23, t0, t1, 0x30)
        expect(91)
        code.append(0x40000000 | t1 << 16 | 13 << 11)  # mfc0 Cause
        insn(0x0C, t1, t1, 1 << 10)  # IP2
        expect(1 << 10)
        load(t0, 0xB5000000)
        store(0x48, 3)
        load(t0, 0xB0200000)
        insn(0x23, t0, t1, 0x30)
        expect(0xFF)

        # eMMC: write one sector by DMA, then read it back into another buffer.
        def command(index, argument=0):
            load(t0, 0xB0600000)  # SD controller
            store(0x24, argument)
            store(0x20, index << 8 | 1)

        def dma(command_word, source, destination):
            descriptor = 0x200000
            load(t0, 0xA0000000 + descriptor)
            for offset, value in ((0, command_word), (4, 512), (8, source),
                                  (16, destination), (28, descriptor >> 5)):
                store(offset, value)
            load(t0, 0xB4002000)  # DMA channel 0
            store(4, descriptor)
            store(0, 1)
            store(0x0C, 1)  # doorbell
            insn(0x23, t0, t1, 0x10)  # lw from channel IRQ
            expect(1)
            store(0x10, 0)

        for index, argument in ((0, 0), (1, 0xC0100000), (2, 0),
                                (3, 0x01580000), (7, 0x01580000)):
            command(index, argument)
        load(t0, 0xA0201000)
        for offset, value in WORDS:
            store(offset, value)
        load(t0, 0xB0600000)
        store(0x14, 511)  # one 512-byte block
        command(24, SECTOR)
        dma(0xBE8A1904, 0x201000, 0x10600000)
        command(17, SECTOR)
        dma(0x93FA1904, 0x10600004, 0x202000)
        load(t0, 0xA0202000)
        for offset, value in WORDS:
            insn(0x23, t0, t1, offset)
            expect(value)

        # Chain a full sector and its last half through PSC2 TX on channel 2.
        for address, size, source, link in ((0x200000, 512, 0x202000, 0x200040),
                                            (0x200040, 256, 0x202100, 0x200000)):
            load(t0, 0xA0000000 + address)
            for offset, value in ((0, 0xBF251904), (4, size), (8, source),
                                  (16, 0x10A0201C), (28, link >> 5)):
                store(offset, value)
        # Queue and cancel on channel 3 before TX starts. Channel 2 must
        # subsequently own the output and the original descriptors.
        for channel in (3, 2):
            load(t0, 0xB4002000 + channel * 0x100)
            store(4, 0x200000)
            store(0, 9)
            store(0x0C, 1)
            if channel == 3:
                store(0, 8)
        load(t0, 0xB0A02000)
        for offset, value in ((0, 3), (4, 3), (8, 0xF41D34F0), (0x10, 0x10)):
            store(offset, value)
        # A cancelled RX transfer must leave its buffer, descriptor and IRQ alone.
        load(t0, 0xA0200080)
        for offset, value in ((0, 0xA7F51904), (4, 4096), (8, 0x10A0201C),
                              (16, 0x203000), (28, 0x200080 >> 5)):
            store(offset, value)
        load(t0, 0xA0203000)
        store(0, 0xDEADBEEF)
        for stop in ("disable", "repoint", "pause"):
            load(t0, 0xB4002300)
            store(4, 0x200080)
            store(0, 9)
            store(0x0C, 1)
            if stop == "disable":
                store(0, 8)
            elif stop == "repoint":
                store(4, 0x2000C0)
            else:
                load(t0, 0xB0A02000)
                store(0x10, 0x20)
            frames(3)  # longer than 1024 stereo frames at 48 kHz
            load(t0, 0xA0203000)
            check(0, 0xDEADBEEF)
            load(t0, 0xA0200080)
            check(0, 0xA7F51904)
            load(t0, 0xB4002300)
            check(0x10, 0)

        # Resume the same descriptor alongside TX. Busy flags are independent.
        load(t0, 0xB0A02000)
        store(0x10, 0x10)
        check(0x14, 0x1323)
        store(0x10, 1)
        check(0x14, 0x1333)
        load(t0, 0xB4002200)
        for _ in range(2):
            wait_bit(0x10)
            store(0x10, 0)
        store(0, 8)
        load(t0, 0xB0A02000)
        store(0x10, 2)
        check(0x14, 0x1323)
        load(t0, 0xB4002300)
        wait_bit(0x10)
        load(t0, 0xA0203000)
        for index, value in ((0, 0x10002000), (24, 0x1000E000),
                             (48, 0xF0002000), (72, 0xF000E000), (1023, 0xF0002000)):
            check(index * 4, value if mic_tone else 0)
        # Recycling the same descriptor must advance through the next 64 ms block.
        for _ in range(3):
            load(t0, 0xA0200080)
            store(0, 0xA7F51904)
            load(t0, 0xB4002300)
            store(0x10, 0)
            wait_bit(0x10)
        store(0x10, 0)
        store(0, 8)
        load(t0, 0xA0203000)
        check(0, 0x10102010 if mic_tone else 0)
        # A late IRQ acknowledgement must not stretch a running 48 kHz sample clock.
        for mode in ("chain", "fresh", "pause", "repoint", "disable", "late"):
            report(f"PSC2 capture {mode}\n".encode())
            frames(1)
            load(t0, 0xA0200080)
            store(0, 0xA7F51904)
            load(t0, 0xB4002300)
            store(4, 0x200080)
            store(0, 9)
            store(0x0C, 1)
            frames(3 if mode == "late" else 2)  # 50 or 33 ms after starting a 21.33 ms transfer.
            load(t0, 0xB4002300)
            check(0x10, 1)
            if mode == "fresh":
                store(0x10, 0)  # Vacant next descriptor.
            elif mode == "pause":
                load(t0, 0xB0A02000)
                store(0x10, 0x20)
                store(0x10, 0x10)
            elif mode == "repoint":
                store(4, 0x200080)
            elif mode == "disable":
                store(0, 8)
                store(0, 9)
            load(t0, 0xA0200080)
            store(0, 0xA7F51904)
            load(t0, 0xB4002300)
            if mode == "fresh":
                store(0x0C, 1)
            else:
                store(0x10, 0)
            check(0x10, 0)
            frames(1)  # Only the chain should finish within another 16.67 ms.
            load(t0, 0xB4002300)
            check(0x10, mode == "chain")
            if mode != "chain":
                wait_bit(0x10)
            store(0x10, 0)
            store(0, 8)
        load(t0, 0xB0A02000)
        store(0x10, 0x20)
        check(0x14, 0x1303)
        frames(4)

        # A cancelled 8 kHz buffer must not play at the next stream's 48 kHz rate.
        load(t0, 0xA0200000)
        store(0, 0xBF251904)
        load(t0, 0xB4002200)
        store(4, 0x200000)
        store(0, 9)
        store(0x0C, 1)
        load(t0, 0xB0A02000)
        store(8, 0xF42C74F0)
        store(0x10, 1)
        load(t0, 0xB4002200)
        store(0, 8)
        load(t0, 0xB0A02000)
        store(0x10, 2)
        store(8, 0xF41D34F0)
        store(0x10, 1)
        frames(5)
        load(t0, 0xB4002200)
        check(0x10, 0)

        # Restart at the same rate before the mixer drains the final 126 frames.
        load(t0, 0xA0200000)
        store(4, 504)
        store(0x40, 0xBF251904)
        load(t0, 0xB4002200)
        for descriptor in (0x200000, 0x200040):
            store(4, descriptor)
            store(0, 9)
            store(0x0C, 1)
            if descriptor == 0x200000:
                store(0, 8)
        wait_bit(0x10)
        store(0, 8)
        store(0x10, 0)
        frames(3)
        load(t0, 0xB4002200)
        check(0x10, 0)
        load(t0, 0xA0200000)
        check(0, 0xBF251904)  # Only the replacement can complete.
        check(0x40, 0x3F251904)

        # PSC0 carries 8 kHz in two slots. Each 2048-byte transfer takes 64 ms.
        load(t0, 0xB0A00000)
        for offset, value in ((0, 3), (4, 3), (8, 0xF42C60F0), (0x10, 0x11)):
            store(offset, value)
        check(0x14, 0x1333)
        streams = ((0xB4002600, 0x200100, 0xBEE51904, 0x202000, 0x10A0001C),
                   (0xB4002700, 0x200140, 0x9FF51904, 0x10A0001C, 0x204000))
        for action in ("disable", "repoint", "pause", "restart"):
            report(f"PSC0 {action}\n".encode())
            if action == "restart":
                frames(2)  # An idle channel must not inherit the previous deadline.
            load(t0, 0xA0204000)
            store(0, 0xDEADBEEF)
            for channel, descriptor, cmd, source, dest in streams:
                load(t0, 0xA0000000 + descriptor)
                for offset, value in ((0, cmd), (4, 2048), (8, source), (16, dest),
                                      (28, descriptor >> 5)):
                    store(offset, value)
                load(t0, channel)
                store(4, descriptor)
                store(0, 1)
                store(0x0C, 1)
            if action != "restart":
                frames(1)
                if action == "pause":
                    load(t0, 0xB0A00000)
                    store(0x10, 0x22)
                    check(0x14, 0x1303)
                else:
                    for channel, *_ in streams:
                        load(t0, channel)
                        if action == "disable":
                            store(0, 0)
                        else:
                            store(4, 0x200180)
                frames(5)
            else:
                frames(2)
            for channel, descriptor, cmd, *_ in streams:
                load(t0, channel)
                check(0x10, 0)
                load(t0, 0xA0000000 + descriptor)
                check(0, cmd)
            load(t0, 0xA0204000)
            check(0, 0xDEADBEEF)
            if action in ("disable", "repoint"):
                continue
            if action == "pause":
                load(t0, 0xB0A00000)
                store(0x10, 0x11)
                frames(1)
            frames(2)  # 50 ms after resume, or 67 ms after a fresh start
            for channel, descriptor, cmd, *_ in streams:
                load(t0, channel)
                check(0x10, 1)
                store(0x10, 0)
                load(t0, 0xA0000000 + descriptor)
                check(0, cmd & 0x7FFFFFFF)
            load(t0, 0xA0204000)
            first = 0x10002000 if action == "pause" else 0x10802080
            check(0, first if mic_tone else 0)
            check(256, first + 0x00100010 if mic_tone else 0)

    if not unsupported:
        report(MARKER)

    insn(0x04, zero, zero, -1)  # park until the host stops the VM
    code.append(0)
    return struct.pack(f"<{len(code)}I", *code)


def run_guest(command, directory, marker, *, screen=False, on_uart=None):
    # QEMU puts the snapshot overlay in TMPDIR.
    with subprocess.Popen(command + ["-monitor", "stdio"], cwd=directory,
                          env={**os.environ, "TMPDIR": str(directory)},
                          stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT) as vm:
        output = bytearray()
        try:
            deadline = time.monotonic() + TIMEOUT
            while marker not in output:
                ready, _, _ = select.select([vm.stdout], [], [],
                                            max(0, deadline - time.monotonic()))
                data = os.read(vm.stdout.fileno(), 4096) if ready else b""
                output.extend(data)
                failed = b"\nFAIL " in output and output.endswith(b"\n")
                if not data or failed or time.monotonic() >= deadline:
                    raise RuntimeError(f"Guest did not reach the UART2 marker: {output!r}")
                if on_uart and on_uart[0] in output:
                    vm.stdin.write(on_uart[1])
                    vm.stdin.flush()
                    on_uart = None
            if on_uart:
                raise RuntimeError(f"Guest did not request the monitor action: {on_uart[0]!r}")
            commands = b"screendump screen.ppm\nquit\n" if screen else b"quit\n"
            tail, _ = vm.communicate(commands, timeout=TIMEOUT)
            if vm.returncode or (screen and not (directory / "screen.ppm").exists()):
                raise RuntimeError(f"QEMU monitor failed ({vm.returncode}): {tail!r}")
            return bytes(output) + tail
        finally:
            if vm.poll() is None:
                vm.kill()
                vm.wait(timeout=TIMEOUT)


def check_capture(directory):
    expected_pcm = bytearray(512)
    for offset, value in WORDS:
        struct.pack_into("<I", expected_pcm, offset, value)
    if (directory / "psc0.raw").read_bytes() != expected_pcm.ljust(2048, b"\0") * 2:
        raise RuntimeError("PSC0 did not deliver exactly the two completed descriptors")
    with wave.open(str(directory / "sound.wav"), "rb") as wav:
        if (wav.getframerate(), wav.getnchannels(), wav.getsampwidth()) != (48000, 2, 2):
            raise RuntimeError("Expected 48 kHz stereo S16LE output")
        chained = expected_pcm + expected_pcm[256:]
        restarted = expected_pcm[:504] + expected_pcm[256:]
        if wav.readframes(wav.getnframes()) != chained + restarted:
            raise RuntimeError(f"Incorrect PCM from chained or restarted DMA descriptors ({wav.getnframes()} frames)")

    header = f"P6\n{WIDTH} {HEIGHT}\n255\n".encode()
    image = (directory / "screen.ppm").read_bytes()
    (directory / "screen.ppm").unlink()
    (directory / "sound.wav").unlink()
    if not image.startswith(header) or len(image) != len(header) + WIDTH * HEIGHT * 3:
        raise RuntimeError("Expected an 800x480 RGB screendump")
    for x, y, _, expected in (*PIXELS, (1, 1, 0, bytes(3))):
        offset = len(header) + 3 * (y * WIDTH + x)
        actual = image[offset:offset + 3]
        if actual != expected:
            raise RuntimeError(f"Pixel ({x}, {y}) is {actual.hex()}, expected {expected.hex()}")


def main(executable):
    Path("build").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="medianav-board-", dir="build") as tmp:
        directory = Path(tmp).resolve()
        kernel = directory / "guest.bin"
        base = [str(Path(executable).resolve()), "-M", "medianav", "-kernel", str(kernel),
                "-display", "none"]
        command = base + ["-icount", "shift=3,sleep=off"]
        disk = directory / "synthetic.img"
        with disk.open("wb") as image:
            image.truncate(4 << 30)  # sparse
            image.seek(SECTOR * 512)
            image.write(ORIGINAL)
        drive = "if=sd,file=synthetic.img,format=raw"
        for mic_tone in (False, True):
            kernel.write_bytes(guest(mic_tone=mic_tone))
            machine = ["-M", "mic-tone=on"] if mic_tone else []
            run_guest(command + machine + ["-chardev", "file,id=psc0-tx,path=psc0.raw",
                                           "-drive", drive + ",snapshot=on", "-audio",
                                           "wav,path=sound.wav,out.frequency=48000"],
                      directory, MARKER, screen=True)
            check_capture(directory)
        kernel.write_bytes(guest(buffered=True))
        run_guest(command + ["-audio", "none,out.frequency=8000"], directory, MARKER, screen=True)
        for gps in (False, True):
            kernel.write_bytes(guest(gps=gps))
            machine = ["-M", "gps-sim=on"] if gps else []
            # Move through two seconds of UART polling at 128 ns per instruction.
            run_guest(base + machine + ["-icount", "shift=7,sleep=off", "-audio", "none"],
                      directory, MARKER)
        with disk.open("rb") as image:
            image.seek(SECTOR * 512)
            if image.read(512) != ORIGINAL:
                raise RuntimeError("Guest write reached the raw image despite snapshot=on")
        result = subprocess.run(command + ["-drive", drive, "-monitor", "none"],
                                cwd=directory, capture_output=True, timeout=TIMEOUT)
        if result.returncode != 1 or b"snapshot=on" not in result.stderr:
            raise RuntimeError(f"Writable drive exited {result.returncode}: {result.stderr!r}")
        result = subprocess.run(command + ["-chardev", "null,id=psc0-tx", "-monitor", "none"],
                                capture_output=True, timeout=TIMEOUT)
        if result.returncode != 1 or b"psc0-tx requires a file" not in result.stderr:
            raise RuntimeError(f"Unexpected PSC0 sink result {result.returncode}: {result.stderr!r}")
        for case, operation in (("lcd", b"read32 at 0x15000000"),
                                ("rate", b"write32 at 0x10a02010"),
                                ("psc0", b"write32 at 0x10a00010"),
                                ("capture", b"write32 at 0x1400230c")):
            kernel.write_bytes(guest(unsupported=case))
            result = subprocess.run(command + ["-monitor", "none"],
                                    capture_output=True, timeout=TIMEOUT)
            if result.returncode != 2 or b"unmodelled " + operation not in result.stderr:
                raise RuntimeError(f"Unexpected {case} exit {result.returncode}: {result.stderr!r}")
    print("PASS: UART2, UART3 loopback, FIFO, IRQ and GPS, LCD refresh IRQ, RGB565 screendump, eMMC snapshot "
          "round-trip, PSC0 and PSC2 duplex, playback pacing, DMA cancellation, silence, tones and unsupported MMIO")


if __name__ == "__main__":
    install_exit_handlers()
    if len(sys.argv) != 2:
        sys.exit(f"Usage: {sys.argv[0]} path/to/qemu-system-mipsel")
    main(sys.argv[1])
