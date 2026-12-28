#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Positive-path Android Auto phone fixture for the head unit core in a disposable emulator.

    context = make_identity(private_temp_directory)    # then stage unit.pem and unit.key in the guest
    session = Session(phone, context)                  # phone: aoa_peer.Phone
    session.connect()
    session.open_input()
    session.start_video()
    session.send_video(access_unit)
    action, x, y = session.read_touch()
    session.goodbye()

The phone is the TLS server. It answers guest pings and drains in-flight microphone
packets during close. Other out-of-order messages raise an error.
"""

from hashlib import sha256
from pathlib import Path
import ssl
import struct
import subprocess
import tempfile
import time

CONTROL, INPUT, SENSOR, VIDEO, MEDIA, SPEECH, SYSTEM, MIC = range(8)  # channels
PLAYBACK = 9  # 8 is reserved for optional Bluetooth.
MEDIA_KEYS = (88, 85, 87)  # Android previous, play/pause, next
NAVIGATION = 65538
PHONE_KEYS = (*MEDIA_KEYS, NAVIGATION)

_FIRST, _LAST, _CHANNEL_CONTROL, _ENCRYPTED = 1, 2, 4, 8  # frame flags
# Plaintext per frame: with the TLS overhead and headers it still fits one 16384-byte lab frame.
_CHUNK = 16000


def certificate(folder, name):
    cert, key = Path(folder) / f"{name}.pem", Path(folder) / f"{name}.key"
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "30",
                    "-subj", f"/CN=lab-{name}", "-keyout", key, "-out", cert],
                   check=True, capture_output=True, timeout=60)
    return cert, key


def make_identity(directory: Path, *, pin=None) -> ssl.SSLContext:
    """Writes unit.pem and unit.key for the guest. The phone's own key does not outlive this call."""
    unit, _ = certificate(directory, "unit")
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.minimum_version = context.maximum_version = ssl.TLSVersion.TLSv1_2
    context.verify_mode = ssl.CERT_REQUIRED
    context.load_verify_locations(unit)
    with tempfile.TemporaryDirectory(dir=directory) as private:
        cert, key = certificate(private, "phone")
        context.load_cert_chain(cert, key)
        if pin is not None:
            pin.write_bytes(sha256(ssl.PEM_cert_to_DER_cert(cert.read_text())).digest())
    return context


def _require(condition, message):
    if not condition:
        raise RuntimeError(message)


def _pairs(body):
    """(field number, value) of a protobuf message: only the varint and bytes types the unit sends."""
    position = 0

    def varint():
        nonlocal position
        value = 0
        for shift in range(0, 64, 7):
            _require(position < len(body), "Truncated protobuf integer")
            byte = body[position]
            position += 1
            _require(shift < 63 or byte <= 1, "Oversized protobuf integer")
            value |= (byte & 0x7f) << shift
            if byte < 0x80:
                return value

    while position < len(body):
        number, wire = divmod(varint(), 8)
        _require(0 < number < 1 << 29 and wire in (0, 2), "Invalid or unsupported protobuf field")
        value = varint()
        if wire == 2:
            _require(position + value <= len(body), "Truncated protobuf field")
            value, position = body[position:position + value], position + value
        yield number, value


def fields(body):
    """{field number: value}. The unit's padding field (2000) is just another entry."""
    return dict(_pairs(body))


def decode_touch(body):
    event = fields(fields(body)[3])
    pointer = fields(event[1])
    return event[3], pointer[1], pointer[2]


def packed_keys(keys):
    return b"".join(b"\x82\x80\x04" if k == NAVIGATION else bytes((k,)) for k in keys)


def decode_key(body, codes=PHONE_KEYS, *, long_press=False):
    report = fields(body)
    _require(report.get(1, 0) > 0 and 3 not in report, "Expected a timestamped key report without touch")
    keys = [fields(value) for number, value in _pairs(report[4]) if number == 1]
    _require(len(keys) == 1, "Expected one key per report")
    key = keys[0]
    _require(key[1] in codes and key[2] in (0, 1) and not key.get(3) and key.get(4, 0) == long_press,
             f"Unexpected phone key: {key}")
    return key[1], bool(key[2])


class Session:
    keys = PHONE_KEYS
    timeout = 30  # seconds for each wait on the guest; the emulated CPU is slow
    mic_stream = None

    def __init__(self, peer, context: ssl.SSLContext):
        self.peer = peer
        self._incoming, self._outgoing = ssl.MemoryBIO(), ssl.MemoryBIO()
        self._tls = context.wrap_bio(self._incoming, self._outgoing, server_side=True)
        self._received = bytearray()  # guest frames are a byte stream: AA frames may be split or joined
        self._encrypted = False

    @property
    def closed(self):
        return b"LAB RT closed\n"

    @property
    def detached(self):
        return b"LAB RT detached\n"

    def send(self, channel, msg_id, body=b"", control=False):
        message = msg_id.to_bytes(2, "big") + body
        for offset in range(0, len(message), _CHUNK):
            chunk = message[offset:offset + _CHUNK]
            flags = ((_FIRST if offset == 0 else 0) | (_LAST if offset + _CHUNK >= len(message) else 0)
                     | (_CHANNEL_CONTROL if control else 0))
            total = len(message).to_bytes(4, "big") if flags & (_FIRST | _LAST) == _FIRST else b""
            if self._encrypted:
                self._tls.write(chunk)
                chunk = self._outgoing.read()
                flags |= _ENCRYPTED
            self.peer.send_frame(struct.pack(">BBH", channel, flags, len(chunk)) + total + chunk, self.timeout)

    def recv(self):
        """The next guest message: (channel, control, msg_id, body)."""
        while len(self._received) < 4 or len(self._received) < 4 + int.from_bytes(self._received[2:4], "big"):
            self._received += self.peer.recv_frame(self.timeout)
        channel, flags, size = struct.unpack_from(">BBH", self._received)
        payload = bytes(self._received[4:4 + size])
        del self._received[:4 + size]
        # The unit never splits a message over several AA frames.
        _require(flags & (_FIRST | _LAST) == _FIRST | _LAST, f"Fragmented guest message, flags {flags}")
        _require(bool(flags & _ENCRYPTED) == self._encrypted, f"Wrong encryption, flags {flags}")
        if self._encrypted:
            self._incoming.write(payload)
            plain = bytearray()
            try:
                while chunk := self._tls.read(65536):
                    plain += chunk
            except ssl.SSLWantReadError:
                pass
            payload = bytes(plain)
        _require(len(payload) >= 2, "Guest message without an id")
        control, msg_id = bool(flags & _CHANNEL_CONTROL), int.from_bytes(payload[:2], "big")
        if (channel, control, msg_id) == (MIC, False, 0) and self.mic_stream:
            self.acknowledge_microphone(self.mic_stream)  # Lets the unit send another packet.
        return channel, control, msg_id, payload[2:]

    def expect(self, channel, msg_id, control=False, *, interactive=False, allow_mic=False):
        """Wait for a specific reply, optionally draining live microphone packets."""
        deadline = time.monotonic() + self.timeout
        while True:
            got_channel, got_control, got_id, body = self.recv()
            if (got_channel, got_id, got_control) == (channel, msg_id, control):
                return body
            if self._encrypted and allow_mic and (got_channel, got_control, got_id) == (MIC, False, 0):
                _require(len(body) in (1028, 1030), "Malformed microphone packet")
            else:
                _require(self._encrypted and (got_channel, got_id) == (CONTROL, 11),
                         f"Expected channel {channel} message {msg_id:#06x}, got channel {got_channel} "
                         f"message {got_id:#06x}, control {got_control}")
                self.send(CONTROL, 12, body)  # ping response
            if not interactive and time.monotonic() >= deadline:
                raise TimeoutError(f"Waiting for channel {channel} message {msg_id:#06x}")

    def connect(self):
        """Version exchange, TLS 1.2 with the unit's certificate verified, service discovery."""
        _require(self.expect(CONTROL, 1) == b"\0\1\0\1", "Unexpected version request")
        self.send(CONTROL, 2, struct.pack(">HHH", 1, 7, 0))
        done = False
        while not done:
            self._incoming.write(self.expect(CONTROL, 3))
            try:
                self._tls.do_handshake()
                done = True
            except ssl.SSLWantReadError:
                pass
            if self._outgoing.pending:
                self.send(CONTROL, 3, self._outgoing.read())
        _require(self._tls.version() == "TLSv1.2", f"Negotiated {self._tls.version()}")
        _require(fields(self.expect(CONTROL, 4)).get(1) == 0, "Authentication did not complete")
        self._encrypted = True
        self.send(CONTROL, 5, b"\x2a\x09TestPhone")  # service discovery request, field 5
        services = [fields(value) for number, value in _pairs(self.expect(CONTROL, 6)) if number == 1]
        services.sort(key=lambda service: service[1])
        _require([s[1] for s in services] == [*range(INPUT, MIC + 1), PLAYBACK], "Unexpected services")
        _require(services[-1].get(9) == b"", "Missing media playback service")
        codes = tuple(value for number, value in _pairs(services[0][4]) if number == 1)
        # Nanopb emits the same varints as one packed field.
        _require(codes in (self.keys, (packed_keys(self.keys),)), f"Unexpected phone keys: {codes}")

    def open_channel(self, channel, *, allow_mic=False):
        self.send(channel, 7, bytes((0x08, 0, 0x10, channel)), control=True)
        reply = self.expect(channel, 8, control=True, allow_mic=allow_mic)
        _require(fields(reply).get(1) == 0, f"Channel {channel} did not open")

    def ping(self, *, allow_mic=False):
        self.send(CONTROL, 11, b"\x08\x01")
        _require(fields(self.expect(CONTROL, 12, allow_mic=allow_mic)).get(1) == 1, "Wrong ping response")

    def microphone(self, opened, *, window=1, repeated=False):
        """Return the new stream's id. The window is how many packets may await acknowledgement."""
        if not opened:
            self.mic_stream = None
        self.send(MIC, 0x8005, bytes((8, opened, 32, window)) if opened else b"\x08\x00")
        reply = fields(self.expect(MIC, 0x8006, allow_mic=not opened or repeated))
        _require(reply.get(1) == 0, "Microphone request refused")
        if opened and not repeated:
            start = fields(self.expect(MIC, 0x8001))
            _require(start.get(1) == reply.get(2), f"Unexpected microphone stream: {start}")
            self.mic_stream = start[1]
        return self.mic_stream

    def acknowledge_microphone(self, stream):
        self.send(MIC, 0x8004, bytes((8, stream, 16, 1)))

    def open_input(self, keys=()):
        self.open_channel(INPUT)
        self.bind_keys(keys)

    def bind_keys(self, keys):
        _require(len(keys) <= len(self.keys) and all(k in self.keys for k in keys), "Unexpected key list")
        packed = packed_keys(keys)
        self.send(INPUT, 0x8002, bytes((10, len(packed))) + packed if keys else b"")
        _require(fields(self.expect(INPUT, 0x8003)).get(1) == 0, "Input binding failed")

    def expect_key(self, code, *, allow_mic=False, long_press=False):
        for down in ((True,) if long_press else (True, False)):
            event = decode_key(self.expect(INPUT, 0x8001, allow_mic=allow_mic), self.keys, long_press=long_press)
            _require(event == (code, down), f"Expected key {(code, down)}, received {event}")

    def start_media(self, channel):
        """Open, set up and start VIDEO, MEDIA, SPEECH or SYSTEM. The session id is the channel number."""
        self.open_channel(channel)
        self.send(channel, 0x8000, bytes((0x08, 3 if channel == VIDEO else 1)))  # setup: H.264 or PCM
        config = fields(self.expect(channel, 0x8003))
        _require(config.get(1) == 2 and config.get(2, 0) >= 1 and config.get(3) in (0, b"\0"), f"Bad media config: {config}")
        if channel == VIDEO:
            self.expect_focus(True, unsolicited=True)
        self.send(channel, 0x8001, bytes((0x08, channel, 0x10, 0)))  # start: session, configuration 0

    def start_video(self):
        self.start_media(VIDEO)

    def send_media(self, channel, payload):
        """One timestamped media message, then its acknowledgement."""
        self.send(channel, 0, struct.pack(">Q", time.monotonic_ns() // 1000) + payload)
        self.expect_ack(channel)

    def expect_ack(self, channel):
        self.check_ack(channel, self.expect(channel, 0x8004))

    @staticmethod
    def check_ack(channel, body):
        ack = fields(body)
        _require(ack.get(1) == channel and ack.get(2) == 1, f"Bad acknowledgement: {ack}")

    def send_video(self, access_unit: bytes):
        """One Annex B access unit. The first IDR needs in-band or previously sent SPS/PPS."""
        self.send_media(VIDEO, access_unit)

    def read_touch(self, *, allow_mic=False):
        """(action, x, y) of the next touch report from the guest."""
        return decode_touch(self.expect(INPUT, 0x8001, allow_mic=allow_mic))

    def expect_focus(self, projected, *, unsolicited=False, interactive=False, allow_mic=False):
        focus = fields(self.expect(VIDEO, 0x8008, interactive=interactive, allow_mic=allow_mic))
        _require(focus.get(1) == (1 if projected else 2) and focus.get(2) == unsolicited,
                 f"Unexpected video focus: {focus}")

    def focus(self, projected: bool, *, allow_mic=False):
        """The phone asks for its screen, or for the unit's own (its exit button), and the unit agrees."""
        self.send(VIDEO, 0x8007, bytes((0x10, 1 if projected else 2)))
        self.expect_focus(projected, allow_mic=allow_mic)

    def goodbye(self):
        self.send(CONTROL, 15, b"\x08\x01")
        self.expect(CONTROL, 16)
