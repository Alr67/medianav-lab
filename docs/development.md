# Develop and test the lab

Run commands from the repository root on x86-64 Linux. Each section stands on its own unless it refers to an earlier build. Keep trusted local images and external binaries under `private/` or `build/`. Both directories are ignored by Git.

## Start with the shared interface

With a C11 compiler, Make and Python 3.10 or later, run the native control tests and the image reader and runner tests.

```sh
make test
```

Look for `OK` in the Python report and a successful Make exit. The temporary eMMC test skips itself if sfdisk or mtools are missing. No car firmware is needed.

[app/lab.c](../app/lab.c) owns the dashboard state, hit testing and rendering. The [web](../platform/web) and [CE](../platform/wince/main.c) adapters present the same RGB565 pixels. The browser also exposes the actions to keyboards and assistive software. The four pages use simulated state. No station, vehicle setting or audio route changes when you touch a control.

## Check the web build

Use Clang with WebAssembly support and LLD. `make web` produces a self-contained `build/web/index.html`. The optional smoke test needs Playwright and Chromium. It loads a copy of the page with networking disabled, checks French controls, keyboard focus, touch, exit and restart, and writes four screenshots to `build/screenshots/`.

```sh
make web
python3 -m venv .venv
.venv/bin/python -m pip install playwright
.venv/bin/python -m playwright install chromium
make test-web PYTHON=.venv/bin/python
```

To use an existing installation, skip the browser download and pass the executable path to Make. The local run used Playwright 1.66.1 with `CHROMIUM=/usr/bin/google-chrome`.

## Build the Windows CE app

Download `clang-retro-core-linux-x86_64.tar.xz` from [Clang Retro's nightly release](https://github.com/clang-retro/toolchain/releases/tag/nightly) and place it in `build/`. The tested Linux archive requires glibc 2.38 or newer. The nightly is a moving target. Check the digest for an exact match to the [tested build](https://github.com/clang-retro/toolchain/actions/runs/51939178160) before extracting it. Other revisions can produce different results.

```sh
mkdir -p build
echo '4bf0aca6c57662a44ac8e36958e016716b05eb74b84ce7f7d05f94d451d1341a  build/clang-retro-core-linux-x86_64.tar.xz' | sha256sum -c -
tar -xf build/clang-retro-core-linux-x86_64.tar.xz -C build
git clone https://github.com/clang-retro/wince-sdk.git build/wince-sdk
git -C build/wince-sdk checkout 1696452417a0cf06e7e84e0819863e31e58b3868
make wince
file build/medianav.exe
```

Expect a PE32 Windows CE 6.00 executable for MIPS R4000. `RETRO` and `WINCE_SDK` can point to existing checkouts. The lab uses the SDK's `coredll.def` for imports and declares the small set of APIs it uses. The [audio check](../tests/audio_wince.c) adds a separate [waveOut import list](../tests/waveout.def). No CE ROM or Microsoft build environment is required for compilation.

## Compare the MIPS and web builds

Build both applications above. With a recent Rust toolchain, Git and Node.js, compile the interpreter-only CLI of [PocketPC3630](https://github.com/SzupoTseng/PocketPC3630). The first build downloads Rust dependencies.

```sh
git clone https://github.com/SzupoTseng/PocketPC3630.git build/pocket
git -C build/pocket checkout 77d5acc1bf502045aefecbd0cacd5c9c939c597f
cargo build --manifest-path build/pocket/Cargo.toml --release --locked -p pocket-cli --no-default-features
make test-wince POCKETHLE="$PWD/build/pocket/target/release/pockethle"
```

Expect `Matched 14 RGB565 frames`. [The test](../tests/compare.mjs) compares the initial screen and 13 taps pixel by pixel. It checks window and drawing resource cleanup with both **Quitter** and Escape. PocketHLE runs the executable against emulated APIs. For the actual CE kernel, use the [system tests](emulation.md#verify-the-guest).

## Play video through Windows CE

Use the [custom QEMU build and exact CE kernel](emulation.md), mtools, GStreamer 1.0 command-line tools and the base and good plugin sets. The optional H.264 test also needs the `x264` CLI with Matroska output. The tests generate their own clips and need no Windows CE compiler once the player is available.

Build [SnurkPlayer at 9b1c858](https://github.com/m-a-x-s-e-e-l-i-g/SnurkPlayer/tree/9b1c85851755ec382940c892924a4b6e3921da32) following its [build instructions](https://github.com/m-a-x-s-e-e-l-i-g/SnurkPlayer/tree/9b1c85851755ec382940c892924a4b6e3921da32#build-and-test). Keep it as a separate project. Point `PLAYER` at the resulting executable. Two local builds of that revision produced SHA-256 `71f59c2a87812729d4dade1e0bafcbda8f38c3ae9fc818c231fc8c3f76986690`. The toolchain warned about mixed MIPS ABI flags and a writable executable segment in the intermediate ELF. The final PE has separate code and data sections.

```sh
make test-player IMAGE=private/NK.bin PLAYER=private/SnurkPlayer.exe
make test-player-h264 IMAGE=private/NK.bin PLAYER=private/SnurkPlayer.exe
```

[The test](../tests/player.py) creates a disposable 64 MiB FAT32 USB image containing the player, a generated clip and a CE shortcut. It opens **My Device → MD → A-Video** through the guest touch driver. It checks the seven colour bars, movement, a still image during pause, movement on resume and return to Explorer. The noise strip is at the top so controls cannot cover it. The original USB image must keep its digest.

| Target | Generated media | Additional check |
| --- | --- | --- |
| `test-player` | 400 × 240 MJPEG/AVI, 8 fps, stereo PCM | Both channels of QEMU's WAV output carry the 600 Hz test signal |
| `test-player-h264` | 400 × 240 H.264 Baseline/MKV, 8 fps, silent | Exercises a second container and software decoder |

Both clips are 15 seconds long. The tests close the player early. They exercise software decoding, touch and output on the PC. Playback speed, synchronisation under load and performance on a head unit remain unmeasured.

## Check Android Auto components

With Git and a host C compiler, run four upstream tests in a separate checkout.

```sh
git clone https://github.com/EllieCZSK/medianav-android-auto.git build/medianav-android-auto
git -C build/medianav-android-auto checkout 2104a4322d5b96d3e65e9abd85e091792e55397d
make test-aa
```

An existing checkout can be passed as `AA=/path/to/checkout`. The checks cover connection timing and day/night selection, the simulated USB host, the H.264 filler helper and microphone downsampling. They need no phone, certificates, firmware or installer. See the [integration notes](projects.md) for what remains unverified.
