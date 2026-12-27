#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Lab phone end of usb-lab-aoa's chardev: a u32 big-endian length, then 1..16384 bytes.

    with Phone() as phone, phone.guest(command, directory, log) as vm:
        rpc(vm, "device_add", **phone.device())
        phone.send_frame(phone.recv_frame())

A Phone serves one device attach: QEMU closes the socket on device_del, on a USB
reset after bulk traffic started, or on a bad length. One thread may send while
another receives.

For any number of attaches, use phone_guest and connect a new Phone(path=...)
before each device_add.
A device may also stay attached: add usb_device() once, then connect one Phone(path=...)
per session.

Run as a script with QEMU and build/ehci.bin to check the bridge without CE.
"""

from contextlib import contextmanager
import os
from pathlib import Path
import select
import socket
import struct
import sys
import tempfile
import threading
import time

from boot import qmp_guest, rpc, wait_uart
from run import board_command, install_exit_handlers

FRAME_MAX = 16384


@contextmanager
def phone_guest(command, directory, log):
    # Keep the socket in the private guest directory and its name short enough for AF_UNIX.
    path = os.path.relpath(directory / "phone.sock")
    channel = "socket,id=phone,server=on,wait=off,path=" + path.replace(",", ",,")
    with log.open("wb") as stream, qmp_guest(command + ["-chardev", channel], directory, stream) as vm:
        yield vm, path


def usb_device(name="phone", negotiate=True):
    """Arguments for rpc(vm, "device_add", **...), usable before any socket opens."""
    return {"driver": "usb-lab-aoa", "chardev": name, "bus": "usb-bus.0",
            "port": "1", "id": "peer", "negotiate": negotiate}


class Phone:
    def __init__(self, name="phone", *, small_buffer=False, path=None):
        self.name = name
        if path is None:
            self.socket, self._qemu = socket.socketpair()  # unnamed AF_UNIX stream pair
            if small_buffer:
                self._qemu.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 4096)
        else:  # one client of a QEMU server chardev, which listens again after a hangup
            if small_buffer:
                raise ValueError("A small QEMU send buffer requires a socket pair")
            self.socket, self._qemu = socket.socket(socket.AF_UNIX), None
            try:
                self.socket.connect(path)
            except OSError:
                self.socket.close()
                raise
        self.socket.setblocking(False)
        self._received = bytearray()

    def __enter__(self):
        return self

    def __exit__(self, *exception):
        self.socket.close()
        if self._qemu:
            self._qemu.close()

    @contextmanager
    def guest(self, command, directory, log, *reconnections):
        phones = (self, *reconnections)
        descriptors = tuple(p._qemu.fileno() for p in phones)
        args = command.copy()
        for phone, fd in zip(phones, descriptors):
            args += ["-chardev", f"socket,id={phone.name},fd={fd}"]
        with qmp_guest(args, directory, log, pass_fds=descriptors) as vm:
            for phone in phones:
                phone._qemu.close()  # only QEMU holds this end, so the host sees EOF on detach
            yield vm

    def device(self, negotiate=True):
        """Arguments for rpc(vm, "device_add", **...)."""
        return usb_device(self.name, negotiate)

    def _wait(self, deadline, write=False):
        sockets = [self.socket]
        ready = select.select([] if write else sockets, sockets if write else [], [],
                              max(0, deadline - time.monotonic()))
        if not any(ready):
            raise TimeoutError("Lab phone socket timed out")

    def send_frame(self, data, timeout=5):
        """A TimeoutError may leave half a frame behind: end the session then."""
        if not 0 < len(data) <= FRAME_MAX:
            raise ValueError(f"Frame length {len(data)} is outside 1..{FRAME_MAX}")
        deadline = time.monotonic() + timeout
        pending = memoryview(struct.pack(">I", len(data)) + data)
        while pending:
            self._wait(deadline, write=True)
            pending = pending[self.socket.send(pending):]

    def recv_frame(self, timeout=5):
        """One guest frame. EOFError once QEMU hung up; a TimeoutError loses nothing."""
        deadline = time.monotonic() + timeout
        while True:
            if len(self._received) >= 4:
                length, = struct.unpack_from(">I", self._received)
                if not 0 < length <= FRAME_MAX:
                    raise ValueError(f"Bad frame length from QEMU: {length}")
                if len(self._received) >= 4 + length:
                    frame = bytes(self._received[4:4 + length])
                    del self._received[:4 + length]
                    return frame
            self._wait(deadline)
            try:
                data = self.socket.recv(65536)
            except ConnectionResetError:
                data = b""
            if not data:
                raise EOFError("QEMU closed the lab phone socket")
            self._received += data


def expect_hangup(phone):
    try:
        frame = phone.recv_frame()
    except EOFError:
        return
    raise RuntimeError(f"Expected a hangup, got a {len(frame)}-byte frame")


def check_bad_frames(command, directory):
    """QEMU drops a peer that breaks the protocol. The guest CPU stays stopped."""
    for header in (struct.pack(">I", 0), struct.pack(">I", FRAME_MAX + 1), b"\xff" * 4):
        with Phone() as phone, (directory / "bad.log").open("wb") as log:
            with phone.guest(command + ["-S"], directory, log) as vm:
                rpc(vm, "device_add", **phone.device())
                for byte in header:  # a header may arrive in pieces
                    phone.socket.send(bytes([byte]))
                expect_hangup(phone)
                rpc(vm, "device_del", id="peer")


def check_bridge(command, directory):
    """The EHCI test guest, with this process doing the echo through the socket."""
    log = directory / "bridge.log"
    errors = []
    with Phone(small_buffer=True) as phone, log.open("wb") as stream:
        device = "usb-lab-aoa,id=peer,bus=usb-bus.0,port=1,negotiate=on,chardev=phone"

        def echo():
            try:
                for size in (13, 512, 513, 1024, FRAME_MAX):
                    frame = phone.recv_frame(timeout=20)
                    if frame != bytes((i * 73 + (i >> 8) + size) & 255 for i in range(size)):
                        raise RuntimeError(f"Guest frame of {size} bytes was corrupted")
                    time.sleep(0.05)  # let QEMU wait on the socket and on the guest
                    phone.send_frame(frame)
                # The 512, 1024 and 16384-byte frames each end with a ZLP. The fourth is the
                # guest's empty echo, so it has accepted all the frames above.
                wait_uart(log, b"fixture OUT 0\n", count=4)
                phone.socket.send(struct.pack(">I", FRAME_MAX + 1))
                expect_hangup(phone)
            except Exception as error:
                errors.append(error)

        with phone.guest(command + ["-device", device], directory, stream):
            thread = threading.Thread(target=echo)
            thread.start()
            thread.join(timeout=60)
            if errors or thread.is_alive():
                raise RuntimeError(f"Bridge echo failed: {errors!r}\n{log.read_text(errors='replace')}")
            wait_uart(log, b"in=0xfffffffc\n")  # EHCI_STALL: the hangup ends the pending read
    trace = log.read_bytes()
    for event in (b"fixture phone backpressure", b"fixture phone bad frame", b"fixture IN 16384"):
        if event not in trace:
            raise RuntimeError(f"The bridge check did not reach {event!r}")


def main(qemu, kernel):
    with tempfile.TemporaryDirectory(prefix="phone-", dir="build") as tmp:
        directory = Path(tmp).resolve()
        command = board_command(qemu, kernel, None, False)
        check_bad_frames(command, directory)
        check_bridge(command, directory)
    print("PASS: lab phone bad frames, fragmented IO, backpressure, 13..16384-byte frames and hangup")


if __name__ == "__main__":
    install_exit_handlers()
    main(*map(Path, sys.argv[1:]))
