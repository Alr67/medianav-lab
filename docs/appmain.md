# Run the dashboard as AppMain in the emulator

On Media Nav 9.1.3, the original MicomManager starts the lab dashboard from `\Storage Card\System\AppMain.exe`. The two large tiles open the FM display and resume or restart Android Auto when the phone allows it. Connecting the simulated phone starts projection automatically. Unplugging after projection opens the radio page.

**Emulator only.** FM and RDS are read-only. The volume buttons adjust phone audio. Selecting an actual FM audio source, tuning and writing settings are still untested. The camera window exists without the LG interface, but no reverse video or camera takeover has been demonstrated.

## Reproduce the boot

Run `make test` with a C compiler and Python for the host checks. For the MIPS build, follow the [projection setup](projection.md#build-the-demo) and run `make wince-appmain`. This produces `build/rt/AppMain.exe` and `build/rt/rtaausb.dll` with the same [licensing requirements](projection.md#build-the-demo) as the projection demo.

The integration check requires the private simulator directory `SIM` and a matching CE kernel. Keep them outside version control. The standard lab QEMU build lacks the required board devices.

| Private input | Required content |
| --- | --- |
| `$SIM/build/qemu/qemu-system-mipsel` | UART1 connected to the `micom` socket, emulated NOR and camera decoder, USB lab phone |
| `$SIM/../root/upgrade/Storage Card/System` | Original 9.1.3 manager, support libraries, parameters and data named in [stage](../tests/appmain.py). The manager digest is checked. The LG AppMain is excluded. |
| `$SIM/probe.exe` | Private CE bootstrap that starts MicomManager and leaves AppMain startup to it |
| `$SIM/appmain.json` | Private simulator profile. `boot` is the boot status payload in hex. `registers` maps decimal `manager:address` strings to hex bytes from the simulator's register table. Unspecified reads return zero. Use the profile with temperature enabled and ignition on. |

From the lab root with the dependencies configured and the private workspace in its usual location, run

```sh
make test-appmain IMAGE=private/NK.bin SIM=../../work/micom/sim
```

The [test](../tests/appmain.py) creates a disposable eMMC with temporary phone credentials. It holds the simulated boot reply for two seconds of guest time and checks that the dashboard is absent. After the reply it checks the module path, the `AppMain`, `MGRMCM` and `RVC WND` windows, and actual messages delivered to the dashboard. The guest log should include

```text
LAB AppMain 0x8064 w=00820300 l=00000001
LAB AppMain 0x8064 w=00C90300 l=00001601
LAB AppMain 0x8064 w=00C90300 l=0001A201
```

Open `build/appmain-temperature.ppm` and `build/appmain-unavailable.ppm` to see **22 °C** and **Indisponible**. The test checks the pixels in both notification strips. It also checks the day/night change on the dashboard and the phone, a projected H.264 frame, and the same radio page after unplugging and tapping **Radio FM**. It waits for another manager watchdog frame before closing QEMU. Success starts with `PASS: AppMain boot`. The private disk, guest log and credentials are temporary.

## What the dashboard receives

MicomManager looks up the window class `AppMain`. For message `0x8064`, the low word of `wParam` is `0x0300`, the high word is the event code and `lParam` holds the value. The dashboard logs both words and displays the latest matching event on the home screen. It keeps the temperature separately. Unit 2 indicates Fahrenheit. The signed value above the low byte is the temperature, with `0x1A2` meaning unavailable.

| Code | Interpretation | Evidence |
| --- | --- | --- |
| `0x82` | Ignition | Received in QEMU |
| `0xC9` | Outside temperature from simulated CAN ID `0x558`, including lost data | Received and rendered in QEMU |
| `0x7F` | Observed during illumination changes | Received in QEMU. Theme selection uses the shared bits instead. |
| `0x75`, `0xCA`, `0xCB` | Key event and two trip reset notifications | Static analysis only |

A read-only view of `MgrMcmShm` supplies bit 1 (lights) and bit 2 (ignition) of byte `0xB00` every 500 ms. Once known, the lights control both the native theme and the phone night sensor. A missing or unstable sample leaves the theme unchanged. The simulator feeds illumination **notifications** to the manager on group 2. The dashboard sends no MICOM commands, has no serial port access and never stops the manager. It does not infer a stopped vehicle from speed. See the [signal limitations](micom.md#values-that-mean-no-data).

## AppMain to MicomManager command inventory

These are **static findings** for the [9.1.3 binaries](micom.md#where-the-evidence-is). No outbound operation in these tables was exercised. The manager window `MGRMCM` dispatches `0x8064` by the high word of `wParam` and receives the scalar in `lParam`. The original AppMain wrapper uses logical sender `0x15` and recipient `3`. Its outbound low word remains unverified. Do not copy the incoming `0x0300` into a sender. These Windows messages and [serial commands](micom.md#frames-the-micom-can-send) have separate numbering.

Addresses below identify function entry points for follow-up with private copies. A means AppMain and M means MicomManager. The dispatch and reverse sender are at M `0x29894`, `0x2B680` and `0x3BB18`.

| Outgoing code | Source and tuner | Evidence |
| --- | --- | --- |
| `0x64` | Source at shared `0xAEC`. 0 radio, 1 AUX, 2 USB, 3 iPod, 4 DAB, 5 Bluetooth audio, 6 Aha Bluetooth, 7 Aha USB, 8 Siri. The source suitable for projection is unverified. | A `0xD2F8C`, M `0x131FC`, `0x12E5C` |
| `0x65` | Band at `0x04`. 0 FM, 1 AM | A `0x110B8`, M `0x30DF8` |
| `0x6A`–`0x6C` | Seek, single step, continuous step. 0 up, 1 down | A `0x9BEBC`, M `0x2D67C`, `0x2F5CC`, `0x308B8` |
| `0x6D`, `0x6E` | Start and stop automatic scan, no payload | A `0x9FB24`, M `0x2FD18` |
| `0x6F` | Recall preset 0–11 or list entry 12–47. Values 101–199999 enter a direct kHz branch subject to band limits. | A `0x85990`, M `0x2ED50`, `0x36080` |
| `0x70` | Store current station in preset 0–11 | A `0x8A918`, M `0x30DF8` |
| `0x81`, `0x82`, `0x8D` | Boolean RDS, traffic announcements and alternative frequencies | A `0xA01A4`, M `0x3191C` |
| `0x83`–`0x85` | Boolean. Regional mode and PTY31 are tentative for the first two. Last option unknown. | A `0xA0800`, M `0x30DF8` |

| Outgoing code | Audio and display settings | Evidence |
| --- | --- | --- |
| `0x72`, `0x75`, `0x74`, `0x73`, `0x76` | Volume for channels 0 through 4 in that order. Shared bytes `0xAEE`, `0xAF1`, `0xAF0`, `0xAEF`, `0xAF2`. Values 0–31, minimum 1 for channel 1 in AppMain. May clear mute. Channel labels unverified. | A `0xB7740`, M `0x13090`, `0x12C0C` |
| `0x8C`, `0x8E` | `0x8C` with 0 clears mute. Nonzero is ignored. `0x8E` resets volume presets and can clear mute. | A `0xD124C`, M `0x1155C`, `0x131FC` |
| `0x77`, `0x7D` | Speed-dependent volume 0–5 at `0xAF3` and unidentified boolean at `0xAF9` | A `0xAE750`, M `0x11328`, `0x112B8` |
| `0x78`–`0x7C` | Fader, balance, bass, mid and treble at `0xAF4`–`0xAF8`. Values `0x7B`–`0x85` encode −5 to +5. | A `0xBC114`, M `0x131FC`, `0x373CC` |
| `0x80`, `0x7E`, `0x7F` | Save tone snapshot, discard, restore and discard | A `0xBC608`, M `0x131FC` |
| `0xBA`, `0x86` | Display mode 0–2 (likely day, night, automatic) and brightness preset 0–2 at `0xAFA + mode` | A `0xB3410`, M `0x26D20`, `0x29380` |

**Direction matters.** From the manager, `0x65` and `0x66` report frequency in kHz, `0x68` and `0x69` report scan progress and completion, and `0x6A`–`0x6C` signal updates to the station name, programme type and RadioText. See the [radio reader](radio.md). Incoming `0x74` reports mute and `0x81` identifies the volume channel to refresh (5 means all). Incoming `0x82` reports ignition.
