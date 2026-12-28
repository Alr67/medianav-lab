# Media Nav firmware in the lab

Try the French touchscreen dashboard from [MediaNav Firmware](https://github.com/guilhem/medianav-firmware) for Media Nav Evolution 9.1.3 on a PC. The lab holds its documentation, tests and emulation. The firmware repository holds the code that produces the overlay.

**Emulator only.** Booting the dashboard requires a private Windows CE fixture. The source trees omit LG binaries and receiver credentials. Both [release ZIPs](build.md#build-both-913-packages) include the CE installer and a recoverable public JVC test key. Installation on a vehicle and acceptance by a real phone remain unverified.

![Home with Radio FM, Android Auto, the USB connection state and the last manager notification](dashboard.png)

*The lab test build running in QEMU.*

## Test on Linux

You need Git, GNU Make and a C11 compiler. These host checks run without a ROM or a CE toolchain. Clone both repositories side by side.

```sh
git clone https://github.com/guilhem/medianav-firmware.git
git clone https://github.com/guilhem/medianav-lab.git
cd medianav-lab
make test-firmware
```

The tests cover the dashboard, saved settings, steering keys, radio, trip display, USB player and video color conversion. Look for `PASS: all 16,777,216 YUV colours and flat I420 blocks` and a successful Make exit. The lab targets use `../medianav-firmware` by default. Set `FIRMWARE=/path/to/medianav-firmware` to test another checkout.

## Choose your next step

| Goal | Run from | Command | Guide |
| --- | --- | --- | --- |
| Build the public overlay | Firmware root | `make overlay` | [Toolchain and build](build.md) |
| Add your receiver identity | Firmware root | `make private-overlay` | [Private packaging](build.md#package-a-private-receiver-identity) |
| Check private packaging | Lab root | `make test-private-overlay` | [Private packaging](build.md#package-a-private-receiver-identity) |
| Boot the dashboard | Lab root | `make test-firmware-appmain IMAGE=... SIM=...` | [QEMU](build.md#boot-in-qemu) |
| Restore settings across cold boots | Lab root | `make test-preferences IMAGE=... SIM=...` | [Settings](build.md#restore-dashboard-settings) |
| Test the climate banner and steering keys | Lab root | `make test-climate IMAGE=... SIM=...` | [Manager events](build.md#check-the-climate-banner-and-steering-keys) |
| Reverse while Android Auto is visible | Lab root | `make test-camera IMAGE=... SIM=...` | [Camera build and test](build.md#test-the-reverse-camera) |
| Pair a simulated hands-free phone | Lab root | `make test-bluetooth-peer IMAGE=... SIM=... QEMU_BLUE=...` | [Bluetooth](build.md#test-the-original-bluetooth-service) |

## Public overlay and test build

| Behavior | Public overlay | Lab test `AppMain` |
| --- | --- | --- |
| Phone verification | Google root only | Google root, or a temporary `phone.pin` |
| Radio, source, volume and settings commands | Disabled | Enabled by the `qemu-audio.lab` marker |
| Native Bluetooth requests | Disabled | Enabled by the `qemu-blue.lab` marker |
| Dashboard preferences | Session only | Saved on the test disk with `qemu-preferences.lab` |

The lab builds its test `AppMain` separately. Use it only with disposable guest disks.

## What to try in QEMU

- **Android Auto** opens on USB connection. Use **Reprendre** to return to projection or **Relancer** after an interrupted session. Unplugging returns to Radio. Navigation runs only on the phone.
- **Radio** shows FM station names and RadioText. With the test build, try AM, station search, presets, source selection and mute with the [simulated tuner](audio.md).
- **Médias** shows phone playback and call status. With a USB stick, **Titres** [lists songs by folder](audio.md#usb-music).
- **Réglages → Système → Bluetooth → Associer** pairs a [simulated hands-free phone](audio.md#native-bluetooth) with the original service in the peer build.
- **Réglages** includes sound, radio options, theme, clock, trip data and Eco scores. Automatic night mode follows the lights.

![Radio with a simulated RDS station at 103.2 MHz, RadioText and head unit volume controls](radio.png)

The dashboard always reports restricted driving until a reliable parked signal is available. See [authentication and driving state](build.md#phone-authentication-and-driving-state).

## Find the code

| Area | Source |
| --- | --- |
| Home, radio, settings, media and rendering | [app](https://github.com/guilhem/medianav-firmware/tree/main/app) |
| AppMain window, manager notifications and USB lifecycle | [platform/wince](https://github.com/guilhem/medianav-firmware/tree/main/platform/wince) |
| Tuner, RDS and read-only trip data | [radio](https://github.com/guilhem/medianav-firmware/tree/main/radio) |
| USB track list and format checks | [media](https://github.com/guilhem/medianav-firmware/tree/main/media) |
| Android Auto sessions, audio and video | [projection](https://github.com/guilhem/medianav-firmware/tree/main/projection) and [CE audio patch](https://github.com/guilhem/medianav-firmware/blob/main/third_party/medianav-android-auto/ce-audio.patch) |
| Firmware tests and QEMU scenarios | [firmware/tests](../../firmware/tests) |

The lab's [manager interface notes](../appmain.md) describe how the original MicomManager starts `AppMain.exe`. The receiver and Au1300 driver are maintained in [rt-androidauto-wince](https://github.com/guilhem/rt-androidauto-wince).

## Licensing

Original dashboard code uses the [MIT license](https://github.com/guilhem/medianav-firmware/blob/main/LICENSE). The RT build rules and linked RT components use [GPL-3.0-only](https://github.com/guilhem/medianav-firmware/blob/main/LICENSES/GPL-3.0-only.txt). See the [dependency list](build.md#component-licenses) before redistributing a build.
