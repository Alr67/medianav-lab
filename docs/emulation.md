# Boot Windows CE on a PC

Use a private working copy of a compatible, trusted image. QEMU executes code from that image. A temporary disk overlay prevents routine guest writes from changing the base file. It provides no isolation against malicious code. Use a separate, disposable host environment for unfamiliar inputs. Keep backups elsewhere.

## Check the input first

From the repository root, store a Windows CE B000FF kernel image at `private/NK.bin`. The inspector uses only Python 3.10+ and prints metadata without executing guest code.

```sh
python3 rom/run.py inspect private/NK.bin
```

The [EvoTech reconstruction](https://disk.yandex.ru/d/j3mjgxOrlujt7A) provided the test kernel from its staged `Storage Card/NK.bin`. The identification below refers to that file alone. It does not establish a factory version, board revision or provenance of a different image.

```text
sha256: 286b1fca4f3c3cc8da6f8d821854f135a42d9fbe116fa58a61301cbef741264a
base: 0x80100000
entry: 0x80100004
modules: 146
files: 49
ULC_launcher.exe: present
explorer.exe: present
UpgradeManager.exe: absent
MicomManager.exe: absent
AppMain.exe: absent
```

The [reader](../rom/nkbin.py) checks record sums, boundaries, overlaps, CE metadata, MIPS machine type and entry coverage. This is a structural check. It cannot authenticate an image. It supports a single region, up to 64 MiB, 4,096 records and 4,096 module and file entries combined. The boot command requires the base and entry shown above. A matching address pair alone cannot establish compatibility.

A software update (`.lgu`), a CE image (`NK.bin`) and a raw storage image are different inputs. The [9.1.3 software inventory](https://github.com/EllieCZSK/medianav-android-auto/blob/2104a4322d5b96d3e65e9abd85e091792e55397d/docs/firmware-9.1.3.md) places the main LG applications on a separate filesystem. The system tests exercise Explorer, the lab applications and a separately built [SnurkPlayer](development.md#play-video-through-windows-ce).

## Build the emulator

Tested on x86-64 Linux. You need a C build toolchain, GNU tar, xz, GNU sed, coreutils, curl, pkg-config, Ninja, Python with venv, pip, setuptools and wheel, and development packages for GLib, zlib, libfdt and Pixman. Install SDL2 development files **before** building for a graphical window and host audio. The script selects a headless build if `pkg-config --exists sdl2` fails.

Example package names on Debian and Ubuntu include `build-essential`, `ninja-build`, `pkg-config`, `python3-venv`, `python3-pip`, `python3-setuptools`, `python3-wheel`, `libglib2.0-dev`, `zlib1g-dev`, `libfdt-dev`, `libpixman-1-dev`, `libsdl2-dev`, `curl` and `xz-utils`. Allow a few GiB of working space.

```sh
mkdir -p build
curl -fL https://download.qemu.org/qemu-11.1.4.tar.xz -o build/qemu-11.1.4.tar.xz
rom/build-qemu.sh build/qemu-11.1.4.tar.xz
make test-rom
```

The [build script](../rom/build-qemu.sh) checks a pinned SHA-256 digest before extracting the [QEMU release](https://www.qemu.org/download/). The digest was recorded after verifying the upstream signature. The script links the lab sources into the local extraction and builds just the MIPS little-endian system target. It uses four jobs by default. Set `JOBS` or `PYTHON` to change the build parallelism or interpreter. To rebuild after a C change, run `ninja -C build/qemu qemu-system-mipsel`.

If QEMU reports missing Python packages during its offline setup, make the wheels available locally with the same Python interpreter. Then repeat the build command.

```sh
python3 -m pip download --only-binary=:all: -d build/wheels pip setuptools wheel packaging
export PIP_FIND_LINKS="$PWD/build/wheels"
rom/build-qemu.sh build/qemu-11.1.4.tar.xz
```

The synthetic board test needs no firmware. It prints `PASS` after verifying UART output, LCD interrupts, RGB565 scanout, a DMA sector write and read, preservation of the original sector, chained DMA audio output, rejection of a writable eMMC and termination on an unsupported register.

## Choose a boot path

| Command after `python3 rom/run.py boot private/NK.bin` | What to expect |
| --- | --- |
| `--desktop --display` | The CE desktop with **My Device** and **Recycle Bin**. No disk or compiler for Windows CE is required. |
| `--desktop --usb private/stick.img --display` | A raw USB image appears as **MD** under **My Device** after enumeration. The USB device is read-only. |
| `--desktop --usb private/stick.img --display --sound` | Enable the primary stereo output through SDL. Start at low host volume. The default is muted. |
| `--demo --display` | The original ULC launcher starts the lab dashboard from a synthetic eMMC. Build [the Windows CE app](development.md#build-the-windows-ce-app) first. |
| `--demo --player private/SnurkPlayer.exe --usb build/media.img --display` | The dashboard launches a separate player from the eMMC. [Build the app and video stick](development.md#launch-the-player-from-the-dashboard) first. |
| `--disk private/emmc.img --display` | The guest sees a disposable overlay over an existing **raw whole-disk file**. Only a synthetic 4 GiB layout has been tested. |
| `--seconds 10` | A bounded, headless run of the normal launch path with no disk. Expect diagnostic output. The display can stay blank without application storage. |

Close the SDL window or press Ctrl+C in the terminal. With `--seconds`, expiration stops QEMU and returns 124, regardless of guest progress. Boot success requires visible output or a matching test. An `unmodelled` diagnostic with status 2 reports a missing device operation and its program counter. Other invalid inputs can also return 2. Guest UART messages appear on standard error and may include private data.

`--desktop` sets the observed ULC2 `bRunExplorer` field in **guest RAM** using QEMU's [generic loader](https://www.qemu.org/docs/master/system/generic-loader.html). The 16-bit field sits at physical address `0x000ffc00 + 0x94`. This asks the guest to launch its own Explorer. The on-disk kernel is unchanged.

`--demo` requires `sfdisk` and mtools (`mformat`, `mmd`, `mcopy`). It creates a sparse, 4 GiB temporary disk with a 256 MiB FAT32 partition and places the lab executable at `\Storage Card\System\UpgradeManager.exe`. This name is for the simulated disk only. **Never copy it over files on a head unit.** Use either `--demo` or `--disk`. Both can be combined with a USB image.

`--player` requires `--demo` and copies a trusted local executable to `\Storage Card\System\SnurkPlayer.exe`. The dashboard enables its video controls when that file is present. The two programs remain accessible if the virtual stick goes away.

The runner accepts regular image files, disables guest networking and the monitor, and uses [snapshot mode](https://www.qemu.org/docs/master/system/images.html) for the eMMC. Its short-lived kernel and disk files live in a private directory under `build/`. A forced kill can leave files or a child process behind. Confirm that QEMU has exited before removing any leftovers. Running QEMU directly with different drive or monitor options changes these guarantees.

## Verify the guest

Run the desired checks from the repository root. The desktop and USB screenshot hashes target the exact kernel listed above at 800 × 480. A different locale or build can render different pixels. Only hashes of CE screens are in the tests.

```sh
make test-desktop IMAGE=private/NK.bin
make test-boot IMAGE=private/NK.bin
make test-usb IMAGE=private/NK.bin
make test-storage IMAGE=private/NK.bin
make test-audio IMAGE=private/NK.bin
```

| Check | Additional tools | Evidence |
| --- | --- | --- |
| `test-desktop` | None beyond Python and the emulator | Desktop, icon selection and a double-click into **My Device** on a diskless guest |
| `test-boot` | [Windows CE and web toolchains](development.md), Node.js, sfdisk, mtools | LG launcher starts the demo. Fourteen whole-screen captures match the WebAssembly reference across 13 taps. |
| `test-usb` | Same as `test-boot` except sfdisk | Explorer opens **MD** on a temporary read-only USB image and launches `Lab.exe`. The same 14 frames match and **Quitter** returns to Explorer. |
| `test-storage` | Windows CE toolchain, sfdisk, mtools | A CE program creates, writes, flushes, closes, reopens and verifies a 4 KiB file. The base disk's full SHA-256 is unchanged after exit. |
| `test-audio` | Windows CE toolchain, sfdisk, mtools | CE queues stereo PCM on device zero. QEMU captures 24,000 frames at 48 kHz. The test checks the sign of every sample against the 1 kHz left and 500 Hz right signals. |
| [`test-player` and `test-player-h264`](development.md#play-video-through-windows-ce) | External player, GStreamer, mtools and optionally x264 | Video starts over USB, pauses, resumes and closes. The AVI test measures both audio channels. |
| [`test-media` and `test-media-sdl`](development.md#verify-playback-and-removal) | `test-boot` tools, external player, GStreamer and x264. SDL2 for the second test. | The CE dashboard launches both videos, handles removal and reinsertion, and returns to the same screen. |

## What the machine models

The [board](../rom/medianav.c) hands control directly to the kernel. The firmware runs its own memory manager, drivers, window system and launcher. QEMU supplies CPU translation, USB controllers and storage devices. Model addresses are physical. Behaviour reflects the tested image and can differ from real hardware.

| Component | Observed or implemented | Limit |
| --- | --- | --- |
| [CPU](../rom/au13xx.inc), RAM | Single little-endian MIPS32r1 core, 256 MiB RAM at zero, 256 MiB video and media bank at `0x30000000`, entry `0x80100004` | Approximate Alchemy profile, pre-initialized RAM, no boot ROM or cold power sequence |
| System, UART, GPIC | `0x10900000` clocks and counters, `0x10100000` UART group, `0x10200000` interrupt routing | Synthetic pin states and timing. UART2 produces printable diagnostic output. No MICOM peer. |
| [Display](../rom/display.c) | `0x15000000`, one 800 × 480 RGB565 window, virtual refresh interrupt | Other modes blank the output. Mali initialization is partial. No GPU rendering, video accelerator or camera overlays. |
| [Touch](../rom/touch.c) | PSC3 at `0x10a03000`, 12-bit samples consistent with a [MAX11803](https://www.analog.com/en/products/max11803.html), interrupt 67 | Empirical single-pointer calibration for this image. GPIO 35 is held high. |
| [Storage](../rom/storage.c) | SD0 at `0x10600000`, [DMA](../rom/dma.c) channels at `0x14002000`, controller at `0x14003000` | Observed descriptor formats and order, 512-byte blocks, transfers up to 16 KiB per descriptor |
| [Audio](../rom/dma.c) | PSC2 TX at `0x10a0201c`, descriptor DMA, interrupt 75. QEMU accepts 48 kHz stereo S16LE samples. | Fixed format, up to 4 KiB per descriptor. No capture, other output device, analogue codec or vehicle amplifier. |
| USB | EHCI at `0x14020000`, OHCI at `0x14020400` and `0x14020800`, configuration at `0x14021000` | A QEMU USB mass-storage device has been exercised. Device mode reports no cable. No phone or host USB passthrough. |
| Other peripherals | Partial configuration registers for the serial controllers, clocks and media devices | No tuner, Bluetooth calls, live CAN or steering wheel inputs |

The audio model uses the PSC2 configuration observed during CE startup and the TX descriptor emitted by a waveOut call. The [Linux Alchemy controller definitions](https://github.com/torvalds/linux/blob/master/arch/mips/include/asm/mach-au1x00/au1xxx_psc.h) and [descriptor definitions](https://github.com/torvalds/linux/blob/master/arch/mips/include/asm/mach-au1x00/au1xxx_dbdma.h) help identify the registers. Once a channel stops, the backend can finish the last local PCM copy without writing to guest memory. The WAV tests check the digital output. Speaker wiring, mixer routing and the physical volume scale remain unknown.

The `--sound` path uses [QEMU clock alignment](https://www.qemu.org/docs/master/system/invocation.html) and requests 512 [SDL sample frames](https://wiki.libsdl.org/SDL2/SDL_OpenAudioDevice) at 48 kHz. With the default buffer on this host the audio clock fell behind and the AVI picture could freeze after pause. QEMU may report that the guest is running late, especially on a busy host. WAV capture and muted runs use the original virtual clock.

Virtual instruction time is independent of physical performance. Passing a regression test here cannot establish camera priority, recovery after power loss, driving safety or timing on a particular head unit.
