#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Self-check of the camera model with no guest: qtest drives the registers and
screendump reads the pixels. Source SIM/env.sh first for the QEMU libraries.
Usage: check.py qemu-binary"""
import base64, contextlib, json, os, select, shutil, struct, subprocess, sys, tempfile, time
from pathlib import Path

QEMU = Path(sys.argv[1]).resolve()

CIM, ITE, LCD, PENDING = 0x14004000, 0x14010000, 0x15000000, 0x10200020
PSC3 = 0x10a03000
RESTART, STOP = 1 << 28, 1 << 29
DECODER_SETUP = (0x02, 0x03, 0x08, 0x0a, 0x0d, 0x10, 0x11, 0x12,
                 0x13, 0x14, 0x15, 0x17, 0x1a, 0x1c, 0x24, 0x2f)
FIELD_A, FIELD_B, SOURCE, CAMERA, UI = 0x30800000, 0x30854600, 0x308b0000, 0x30960000, 0x30000000
# Register values observed from the CE 9.1.3 camera path.
JOB = {0x000: 0xe5c4, 0x004: 0x10000, 0x400: 0x4a7, 0x408: 0x662, 0x40c: 0x4a7,
       0x410: 0x1191, 0x414: 0x1340, 0x418: 0x4a7, 0x41c: 0x811, 0x424: 0xf211,
       0x428: 0x879, 0x42c: 0xeeb3, 0x500: 0x44, 0x504: 0x01e002ce,
       0x508: SOURCE, 0x50c: 0x59c, 0x510: SOURCE, 0x514: 0x59c, 0x518: SOURCE,
       0x51c: 0x59c, 0x600: 0x408, 0x604: 0x1e0, 0x608: CAMERA, 0x60c: 0x640,
       0x700: 1, 0x70c: 1}
UI_ONLY = {0x004: 0x98f9df00, 0x024: 1, 0x028: 8, 0x02c: 0xffffff, 0x100: 0x3fe,
           0x104: 0x2c58f9df, 0x108: 0x864000, 0x10c: UI, 0x114: 0}
WITH_CAMERA = UI_ONLY | {0x024: 9, 0x164: 0x8c18f9df,
                                     0x168: 0x03064000, 0x170: CAMERA, 0x174: 1}


class Qemu:
    def __init__(self, machine="medianav"):
        self.dir = Path(tempfile.mkdtemp(prefix="cim-check-"))
        (self.dir / "kernel").write_bytes(bytes(16))
        for end in ("in", "out"):
            os.mkfifo(self.dir / f"qmp.{end}")
        self.errors = open(self.dir / "stderr", "w+")
        self.process = subprocess.Popen(
            ["timeout", "60", QEMU, "-M", machine, "-accel", "qtest", "-qtest", "stdio",
             "-qmp", f"pipe:{self.dir / 'qmp'}", "-display", "none", "-nodefaults",
             "-audio", "none", "-kernel", self.dir / "kernel"],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.errors)
        self.qmp_in = os.open(self.dir / "qmp.in", os.O_RDWR)
        self.qmp_out = os.open(self.dir / "qmp.out", os.O_RDWR)
        self.pending = b""
        self.qmp_ready = False

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.process.kill()
        self.process.wait()
        with contextlib.suppress(BrokenPipeError):
            self.process.stdin.close()
        self.process.stdout.close()
        os.close(self.qmp_in)
        os.close(self.qmp_out)
        self.errors.close()
        shutil.rmtree(self.dir)

    def stderr(self):
        self.errors.seek(0)
        return self.errors.read()

    def command(self, line):
        self.process.stdin.write(line.encode() + b"\n")
        self.process.stdin.flush()
        while True:
            reply = self.process.stdout.readline().split()
            if not reply:
                raise RuntimeError("QEMU stopped: " + self.stderr())
            if reply[0] == b"OK":
                return reply[1:]

    def write(self, address, value):
        self.command(f"writel {address:#x} {value:#x}")

    def program(self, base, registers):
        for offset, value in registers.items():
            self.write(base + offset, value)

    def readl(self, address):
        return int(self.command(f"readl {address:#x}")[0], 16)

    def load(self, address, size):
        return base64.b64decode(self.command(f"b64read {address:#x} {size:#x}")[0])

    def store(self, address, data):
        self.command(f"b64write {address:#x} {len(data):#x} {base64.b64encode(data).decode()}")

    def step(self):
        self.command("clock_step 40000000")

    def qmp(self, command, **arguments):
        if not self.qmp_ready:
            self.qmp_ready = True
            self.qmp("qmp_capabilities")
        request = {"execute": command} | ({"arguments": arguments} if arguments else {})
        os.write(self.qmp_in, json.dumps(request).encode() + b"\n")
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            while b"\n" in self.pending:
                line, self.pending = self.pending.split(b"\n", 1)
                reply = json.loads(line)
                if "return" in reply or "error" in reply:
                    assert "error" not in reply, reply
                    return reply["return"]
            if select.select([self.qmp_out], [], [], 0.2)[0]:
                self.pending += os.read(self.qmp_out, 65536)
        raise RuntimeError("QMP timeout")

    def screen(self):
        path = self.dir / "screen.ppm"
        self.qmp("screendump", filename=str(path))
        data = path.read_bytes()
        pixels = data.split(b"\n", 3)[3]
        assert len(pixels) == 800 * 480 * 3
        return lambda x, y: tuple(pixels[(y * 800 + x) * 3:][:3])

    def smbus(self, *words):
        """One master transfer on PSC3; returns the event bits it raised."""
        self.write(PSC3, 5)
        for word in words:
            self.write(PSC3 + 0x1c, word)
        self.write(PSC3 + 0x10, 1)
        events = self.readl(PSC3 + 0x18)
        self.write(PSC3 + 0x18, events)
        return events

    def decoder_read(self, register):
        assert self.smbus(0x88, RESTART | register, 0x89, STOP) == 1 << 4
        return self.readl(PSC3 + 0x1c)

    def signal(self, value):
        self.qmp("qom-set", path="/machine", property="camera-signal", value=value)

    def start_capture(self, a=FIELD_A, a_len=345600, b=FIELD_B, b_len=345600):
        self.program(CIM, {0x04: 0x44a88, 0x08: 0x93, 0x80: a, 0x8c: a_len,
                           0xa0: b, 0xac: b_len, 0x18: 0xbf, 0x00: 1})
        self.write(CIM + 0x10, 4)
        self.write(CIM + 0x10, 2)
        self.step()

    def guest_interleave(self):
        """What the guest does: A even lines, B odd lines, first two pixels cut."""
        a, b = self.load(FIELD_A, 345600), self.load(FIELD_B, 345600)
        self.store(SOURCE, b"".join(field[n * 1440 + 4:(n + 1) * 1440]
                                    for n in range(240) for field in (a, b)))

    def convert(self):
        self.program(ITE, JOB)
        self.write(ITE + 0x704, 1)


def rgb565(data, x, y):
    return struct.unpack_from("<H", data, (y * 800 + x) * 2)[0]


def fields(pixel):
    return pixel >> 11, pixel >> 5 & 63, pixel & 31


def close(pixel, rgb):
    """One RGB565 step of tolerance against an 8-bit reference colour."""
    want = (rgb[0] >> 3, rgb[1] >> 2, rgb[2] >> 3)
    return all(abs(a - b) <= 1 for a, b in zip(fields(pixel), want))


def reference(y, u, v):
    """Floating point BT.601 limited range, independent of the Q10 registers."""
    c = 1.164 * (y - 16)
    return tuple(min(255, max(0, round(channel))) for channel in (
        c + 1.596 * (v - 128), c - 0.391 * (u - 128) - 0.813 * (v - 128),
        c + 2.018 * (u - 128)))


def output_x(capture_x):
    return round((capture_x - 2) * 800 / 718)


with Qemu() as q:
    # Registers, interrupts and acknowledge.
    q.start_capture()
    assert (q.readl(CIM + 0x1c), q.readl(PENDING + 12)) == (1, 1)
    q.write(CIM + 0x1c, 0x1ff)
    assert (q.readl(CIM + 0x1c), q.readl(PENDING + 12)) == (0, 0)

    # Full path: capture, guest-style interleave, scaler, real output pixels.
    q.guest_interleave()
    q.convert()
    assert q.readl(PENDING + 8) == 1 << 28
    frame = q.load(CAMERA, 768000)
    bars = [(191, 191, 191), (191, 191, 0), (0, 191, 191), (0, 191, 0),
            (191, 0, 191), (191, 0, 0), (0, 0, 191), (0, 0, 0)]
    for index, colour in enumerate(bars):
        for y in (8, 150):
            got = rgb565(frame, output_x(45 + 90 * index), y)
            assert close(got, colour), (index, y, hex(got), colour)
    assert close(rgb565(frame, output_x(48), 48), (191, 0, 0))  # corner marker
    assert rgb565(frame, 400, 240) == 0
    assert all(rgb565(frame, x, y) == 0 for y in (192, 287) for x in (0, 399, 799))
    ramp = [fields(rgb565(frame, x, 330))[1] for x in range(0, 800, 50)]
    assert ramp == sorted(ramp) and ramp[0] <= 1 and ramp[-1] >= 55, ramp
    block = lambda data: [x for x in range(800) if rgb565(data, x, 430)]
    first = block(frame)
    q.write(ITE + 0x710, 0xffffffff)
    assert q.readl(PENDING + 8) == 0
    q.start_capture()
    q.guest_interleave()
    q.convert()
    second = block(q.load(CAMERA, 768000))
    assert first and second and first != second, (first[:1], second[:1])

    # Byte order, crop-free scaling and edges with an input unrelated to the CIM.
    line = bytearray()
    for pair in range(359):
        u, v = 16 + pair % 224, 240 - pair % 224
        line += bytes((u, 16 + pair * 7 % 220, v, 16 + pair * 11 % 220))
    assert len(line) == 1436
    q.store(SOURCE, bytes(line) * 480)
    q.write(ITE + 0x710, 0xffffffff)
    q.write(CAMERA - 4, 0x5a5a5a5a)
    q.write(CAMERA + 768000, 0x5a5a5a5a)
    q.convert()
    frame = q.load(CAMERA, 768000)
    for x in (0, 1, 2, 3, 100, 399, 400, 798, 799):
        sx = x * 0xe5c4 >> 16
        u, y0, v, y1 = line[4 * (sx // 2):][:4]
        want = reference(y1 if sx & 1 else y0, u, v)
        for row in (0, 479):
            assert close(rgb565(frame, x, row), want), (x, row, sx, want)
    assert q.readl(CAMERA - 4) == q.readl(CAMERA + 768000) == 0x5a5a5a5a

# Video decoder: absent by default, locked only while the fixture is on.
with Qemu() as q:
    assert (q.decoder_read(0), q.decoder_read(1)) == (0, 0x80)
    q.signal(True)
    assert (q.decoder_read(0), q.decoder_read(1)) == (0, 0x68)
    q.signal(False)
    assert q.decoder_read(1) == 0x80
    for register in DECODER_SETUP:
        assert q.smbus(0x88, register, STOP | 0x5a) == 1 << 4, hex(register)
    assert q.decoder_read(1) == 0x80
with Qemu("medianav,camera-signal=on") as q:
    assert q.decoder_read(1) == 0x68

# Screen composition: black UI with a white "message" bar and a key-colour hole.
with Qemu() as q:
    q.start_capture()
    q.guest_interleave()
    q.convert()
    ui = bytearray(768000)
    for y, x0, x1, value in [(y, 200, 600, 0xffff) for y in range(235, 260)] + \
                            [(y, 0, 100, 0x0001) for y in range(120, 170)]:
        ui[(y * 800 + x0) * 2:(y * 800 + x1) * 2] = struct.pack("<H", value) * (x1 - x0)
    q.store(UI, bytes(ui))
    q.program(LCD, UI_ONLY)
    pixel = q.screen()
    assert pixel(400, 247) == (255, 255, 255) and pixel(50, 150) == (0, 0, 8)
    assert pixel(349, 8) == (0, 0, 0)
    q.program(LCD, WITH_CAMERA)
    pixel = q.screen()
    white, camera_white, camera_green = (255, 255, 255), pixel(50, 150), pixel(349, 8)
    assert pixel(400, 247) == white  # what the guest drew stays on top
    assert all(c > 180 for c in camera_white), camera_white  # key hole
    assert camera_green == (0, 0, 0)  # black UI pixels hide the camera
    # An unobserved window setting is not rendered.
    for offset, value in ((0x164, 0x4c18f9df), (0x168, 0x01064000),
                          (0x174, 0), (0x170, 0x3ff80000), (0x028, 0)):
        q.write(LCD + offset, value)
        assert q.screen()(400, 247) == (0, 0, 0), hex(offset)
        q.write(LCD + offset, WITH_CAMERA[offset])
        assert q.screen()(400, 247) == white, hex(offset)


def rejected(address, action):
    """The action must stop the machine with an unmodelled access."""
    with Qemu() as q:
        try:
            action(q)
            q.process.stdin.close()
        except (RuntimeError, BrokenPipeError):
            pass
        q.process.wait(20)
        errors = q.stderr()
        assert "unmodelled " in errors and f"at 0x{address:08x}" in errors, (hex(address), errors)


def job_with(offset, value):
    def action(q):
        q.program(ITE, JOB | {offset: value})
        q.write(ITE + 0x704, 1)
    return action


rejected(CIM + 0x20, lambda q: q.readl(CIM + 0x20))
rejected(CIM + 0x84, lambda q: q.write(CIM + 0x84, 0))
rejected(ITE + 0x708, lambda q: q.write(ITE + 0x708, 0))
for offset, value in ((0x000, 0x10000), (0x424, 0), (0x500, 0), (0x504, 0x01e00320),
                      (0x50c, 0x640), (0x510, SOURCE + 4), (0x604, 481),
                      (0x608, 0x3ff80000), (0x608, 0x0ff80000), (0x608, CAMERA + 2)):
    rejected(ITE + 0x704, job_with(offset, value))
rejected(ITE + 0x704, lambda q: q.program(ITE, JOB | {0x508: 0x3fff0000, 0x510: 0x3fff0000,
                                                      0x518: 0x3fff0000}) or
         q.write(ITE + 0x704, 1))
rejected(CIM + 0x10, lambda q: q.start_capture(a_len=1440))
rejected(0x0ffffff0, lambda q: q.start_capture(a=0x0ffffff0))
rejected(0x3ffffff0, lambda q: q.start_capture(b=0x3ffffff0))
for words in ((0x88, RESTART | 2, 0x89, STOP), (0x88, 0x01, STOP),
              (0x88, 0x04, STOP), (0x88, 0x10, 0x10, STOP), (0x89, STOP)):
    rejected(PSC3 + 0x10, lambda q: q.smbus(*words))
print("PASS: capture, conversion, scaling, composition, decoder, DMA bounds, unknown settings")
