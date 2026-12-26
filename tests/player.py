# SPDX-License-Identifier: MIT
"""Open a synthetic SMPTE clip in SnurkPlayer from the CE desktop."""

from pathlib import Path
import subprocess
import sys
import tempfile
import time

from boot import button, capture, exercise_desktop, expect_screen, guest, make_stick, release
from run import install_exit_handlers, regular_file
from guest_io import pcm, sha256

HEADER = b"P6\n800 480\n255\n"
SUN, INK = bytes((255, 203, 49)), bytes((33, 16, 41))


def pixel(frame, x, y):
    i = len(HEADER) + 3 * (y * 800 + x)
    return frame[i:i + 3]


def bars(frame):
    # Allow the slightly different range of the two decoders.
    for i, mask in enumerate((7, 6, 3, 2, 5, 4, 1)):
        rgb = pixel(frame, 57 + 114 * i, 240)
        if any(abs(value - (255 if mask & bit else 0)) > 32
               for value, bit in zip(rgb, (4, 2, 1))):
            return False
    return True


def wait_frame(vm, directory, label, matches):
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        time.sleep(0.10)
        frame = capture(vm, directory)
        if not frame.startswith(HEADER) or len(frame) != len(HEADER) + 800 * 480 * 3:
            raise RuntimeError("Expected an 800x480 PPM")
        if bars(frame) and matches(frame):
            print(f"Matched {label}", flush=True)
            return frame
    raise TimeoutError(f"Missing {label}")


def noise(frame):
    # The test pattern is flipped so the noise stays above the playback controls.
    start = len(HEADER) + 3 * (60 * 800 + 650)
    return frame[start:start + 300]


def expect_motion(vm, directory):
    first = wait_frame(vm, directory, "SMPTE bars", lambda frame: len(set(noise(frame))) > 8)
    wait_frame(vm, directory, "second video frame",
               lambda frame: len(set(noise(frame))) > 8 and noise(frame) != noise(first))


def tap(vm, x, y):
    button(vm, (x, y))
    time.sleep(0.10)
    release(vm)


def exercise_player(vm, directory, *, close=True):
    def icon(frame):
        return pixel(frame, 386, 435), pixel(frame, 400, 435)

    expect_motion(vm, directory)
    tap(vm, 400, 180)
    wait_frame(vm, directory, "playback controls", lambda frame: icon(frame) == (INK, SUN))
    tap(vm, 400, 435)
    paused = wait_frame(vm, directory, "paused", lambda frame: icon(frame) == (SUN, INK))
    for _ in range(4):  # four 125 ms frame intervals
        time.sleep(0.125)
        if capture(vm, directory) != paused:
            raise RuntimeError("The paused screen changed")
    tap(vm, 400, 435)
    wait_frame(vm, directory, "playing icon", lambda frame: icon(frame) == (INK, SUN))
    wait_frame(vm, directory, "resumed video", lambda frame: noise(frame) != noise(paused))
    if close:
        tap(vm, 729, 438)


def check_audio(path):
    frames = pcm(path)
    if len(frames) < 12000:
        raise RuntimeError("Expected at least 250 ms of audio")
    if any(left != right for left, right in frames):
        raise RuntimeError("Expected the same tone on both channels")
    crossings = sum(a[0] < 0 <= b[0] for a, b in zip(frames, frames[1:]))
    hz = crossings * 48000 / len(frames)
    if abs(hz - 600) > 5:
        raise RuntimeError(f"Expected 600 Hz, got {hz:.1f} Hz")
    print(f"Matched {hz:.1f} Hz audio on both channels")


def main(qemu, image, player, video):
    ext = video.suffix.lower()
    if ext not in (".mkv", ".avi"):
        raise ValueError("Expected a .mkv or .avi clip")
    with tempfile.TemporaryDirectory(dir="build") as tmp:
        directory = Path(tmp).resolve()
        stick = make_stick(directory)
        command = r"\MD\SnurkPlayer.exe \MD\bars" + ext
        copy = ["mcopy", "-i", str(stick)]
        subprocess.run(copy + ["-", "::/A-Video.lnk"], check=True,
                       input=f"{len(command)}#{command}".encode("ascii"))
        subprocess.run(copy + [regular_file(player), "::/SnurkPlayer.exe"], check=True)
        subprocess.run(copy + [regular_file(video), "::/bars" + ext], check=True)
        before = sha256(stick)
        audio = "wav,path=" + str(directory / "sound.wav").replace(",", ",,")
        with guest(qemu, image, directory, desktop=True, stick=stick, audio=audio) as vm:
            exercise_desktop(vm, directory,
                             "369a7e2b0afde48ab8881c0a001d6916ddaf1f04da85e49ae22dd1fd18d7086d")
            exercise_player(vm, directory)
            expect_screen(vm, directory, "return to Explorer",
                          "e2ae3530ac9c61636c7ef50766ce15ea04a0ecec65e240cdc959986b233a99dd")
        if ext == ".avi":
            check_audio(directory / "sound.wav")
        if sha256(stick) != before:
            raise RuntimeError("The read-only USB image changed")
        print(f"PASS: SnurkPlayer {ext}, USB image unchanged")


if __name__ == "__main__":
    install_exit_handlers()
    main(*map(Path, sys.argv[1:]))
