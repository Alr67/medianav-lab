# Media Nav firmware in the lab

Try the multilingual touchscreen dashboard from [MediaNav Firmware](https://github.com/guilhem/medianav-firmware) for Media Nav Evolution 9.1.3 on a PC. The lab holds its documentation, tests and emulation. The firmware repository holds the code that produces the overlay.

**Emulator only.** Booting the dashboard requires a private Windows CE fixture. The source trees omit LG binaries and receiver credentials. Both [local preview packages](build.md#build-both-913-packages) include `Update.exe` and `RestoreLG.exe`. The first opens a temporary window beside LG. The second asks it to close and checks five files. Neither installs or repairs files. Full also contains the separate lab dashboard and a recoverable public JVC test key.

Keep both ZIPs off the vehicle. The published alpha uses the same filenames. An interruption can leave a black screen, and [Restore can damage the Windows CE file on a corrupted volume](../rollback.md). Read [what the original LG software can recover](../recovery.md) before interpreting a successful boot.

![Home with FM radio, Android Auto and the vehicle shortcut showing ignition, lights and outside temperature](dashboard.png)

*The lab test build running in QEMU.*

## Test on Linux

You need Git, GNU Make and a C11 compiler. These host checks run without a ROM or a CE toolchain. Clone both repositories side by side.

```sh
git clone https://github.com/guilhem/medianav-firmware.git
git clone https://github.com/guilhem/medianav-lab.git
cd medianav-lab
make test-firmware
```

The tests cover touch navigation, saved settings, steering keys, radio, trip display, USB playback and video color conversion. Look for `PASS: all 16,777,216 YUV colours and flat I420 blocks` and a successful Make exit. The lab targets use `../medianav-firmware` by default. Set `FIRMWARE=/path/to/medianav-firmware` to test another checkout.

### Preview every screen without a ROM

Run `make screens` in the lab. Open `build/firmware/screens/home-day.ppm` and `home-night.ppm` in an image viewer. The [screen scenarios](../../firmware/tests/screens.c) draw the native 800 × 480 interface with synthetic data. They include long titles, disconnected devices, incoming calls and unavailable readings. The blank centre of the climate banner is reserved for MicomManager.

Both `make screens` and `make test-firmware` check navigation, button labels and press feedback in all five languages and both themes. Touch targets must stay on screen, measure at least 48 × 48 pixels and never overlap. Only `make screens` writes the French previews, about 100 MB.

## Choose your next step

| Goal | Run from | Command | Guide |
| --- | --- | --- | --- |
| Build the public overlay | Firmware root | `make overlay` | [Toolchain and build](build.md) |
| Add your receiver identity | Firmware root | `make private-overlay` | [Private packaging](build.md#package-a-private-receiver-identity) |
| Check private packaging | Lab root | `make test-private-overlay` | [Private packaging](build.md#package-a-private-receiver-identity) |
| Test a return to the running LG session | Lab root | `make test-install IMAGE=... SIM=... QEMU_BLUE=...` | [Preview tests](build.md#test-the-temporary-preview) |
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

The examples use the default French labels. To change the dashboard language, tap **Réglages** at the bottom right and select **Français**, **English**, **Español**, **Italiano** or **Deutsch** next to the globe. The highlighted language takes effect immediately.

The four tabs stay at the bottom of every active dashboard page. Touch a control to highlight it, then release to confirm. Slide off it to cancel. A call or reverse camera interrupt cancels a held dashboard button. **Veille** shows a dark clock screen while keeping audio on. Tap the clock to return.

- **Android Auto** opens on USB connection. Use **Reprendre** to return to projection or **Relancer** after an interrupted session. Unplugging returns to Radio. Navigation runs only on the phone.
- **Radio** shows FM station names and RadioText. With the test build, try AM, station search, presets, source selection and mute with the [simulated tuner](audio.md).
- **Médias** shows phone playback and call status. With a USB stick, **Titres** [lists songs by folder](audio.md#usb-music).
- **Réglages → Bluetooth → Associer** pairs a [simulated hands-free phone](audio.md#native-bluetooth) with the original service in the peer build.
- **Accueil → Véhicule** opens the overview. Tap **Trajet**, **Éco-conduite** or **Capteurs** to inspect the available measurements. The [vehicle test](build.md#check-the-climate-banner-and-steering-keys) also exercises the climate banner.
- **Réglages → Apparence** offers **Jour**, **Nuit** and **Automatique**. The automatic setting follows the lights. **Trajet et éco** opens the same vehicle pages as **Accueil → Véhicule**. **Retour** takes you back to the tab you came from.

![Vehicle overview at night with the ignition and lights on, an outside temperature of 18 °C and both parking sensor flags enabled](vehicle.png)

![Radio with a simulated RDS station at 103.2 MHz, RadioText and head unit volume controls](radio.png)

![Settings in QEMU with French selected and all five language buttons above the eight shortcuts](settings.png)

The dashboard always reports restricted driving until a reliable parked signal is available. See [authentication and driving state](build.md#phone-authentication-and-driving-state).

## Find the code

| Area | Source |
| --- | --- |
| Home, radio, settings, media and rendering | [app](https://github.com/guilhem/medianav-firmware/tree/main/app) |
| AppMain window, manager notifications and USB lifecycle | [platform/wince](https://github.com/guilhem/medianav-firmware/tree/main/platform/wince) |
| Read-only vehicle status, trip data and Eco scores | [vehicle](https://github.com/guilhem/medianav-firmware/tree/main/vehicle) |
| Tuner and RDS | [radio](https://github.com/guilhem/medianav-firmware/tree/main/radio) |
| USB track list and format checks | [media](https://github.com/guilhem/medianav-firmware/tree/main/media) |
| Android Auto sessions, audio and video | [projection](https://github.com/guilhem/medianav-firmware/tree/main/projection) and [CE audio patch](https://github.com/guilhem/medianav-firmware/blob/main/third_party/medianav-android-auto/ce-audio.patch) |
| Firmware tests and QEMU scenarios | [firmware/tests](../../firmware/tests) |

The lab's [manager interface notes](../appmain.md) describe how the original MicomManager starts `AppMain.exe`. The receiver and Au1300 driver are maintained in [rt-androidauto-wince](https://github.com/guilhem/rt-androidauto-wince).

## Licensing

Original dashboard code uses the [MIT license](https://github.com/guilhem/medianav-firmware/blob/main/LICENSE). The RT build rules and linked RT components use [GPL-3.0-only](https://github.com/guilhem/medianav-firmware/blob/main/LICENSES/GPL-3.0-only.txt). See the [dependency list](build.md#component-licenses) before redistributing a build.
