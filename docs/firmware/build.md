# Build the Windows CE dashboard

Use an x86-64 Linux host with glibc 2.38 or newer, Git, GNU Make 4.3+, GNU coreutils, sed, patch, tar, xz, gzip and curl. Run the build commands on this page from the [firmware repository](https://github.com/guilhem/medianav-firmware) root unless a step names the lab root. Compiling the dashboard uses public inputs. For both release packages, go directly to the [local rehearsal](#local-rehearsal) with a fresh checkout and access to GitHub Packages.

## Prepare the toolchain

Place `clang-retro-core-linux-x86_64.tar.xz` from the [tested Clang Retro build](https://github.com/clang-retro/toolchain/actions/runs/51939178160) in `build/`. The [nightly release](https://github.com/clang-retro/toolchain/releases/tag/nightly) moves. Check the digest before extracting the archive. Stop if it differs.

```sh
mkdir -p build
echo '4bf0aca6c57662a44ac8e36958e016716b05eb74b84ce7f7d05f94d451d1341a  build/clang-retro-core-linux-x86_64.tar.xz' | sha256sum -c - &&
    tar -xf build/clang-retro-core-linux-x86_64.tar.xz -C build
git clone https://github.com/clang-retro/wince-sdk.git build/wince-sdk
git -C build/wince-sdk checkout --detach 1696452417a0cf06e7e84e0819863e31e58b3868
```

## Prepare the external projects

The [RT build](https://github.com/guilhem/medianav-firmware/blob/main/projection/rt.mk) checks both the WinCE port and its core submodule (`89fbfa50ce4685d6793c3234cec4c666046e85ba`), including the public Google root used by the receiver. The audio patch applies to a build copy of the Media Nav Android Auto source.

```sh
git clone https://github.com/guilhem/rt-androidauto-wince.git build/rt-androidauto-wince
git -C build/rt-androidauto-wince checkout --detach 389e112f919488a84b87a60e33794fb902c95e4f
git -C build/rt-androidauto-wince submodule update --init core

git clone https://github.com/EllieCZSK/medianav-android-auto.git build/medianav-android-auto
git -C build/medianav-android-auto checkout --detach 2104a4322d5b96d3e65e9abd85e091792e55397d

git clone --filter=blob:none --sparse https://github.com/oneam/h264bsd.git build/h264bsd
git -C build/h264bsd checkout --detach 42bcb5d753ad86d84903354bf3c68423c28adb7b
git -C build/h264bsd sparse-checkout set src

curl -fL https://bearssl.org/bearssl-0.6.tar.gz -o build/bearssl-0.6.tar.gz
echo '6705bba1714961b41a728dfc5debbe348d2966c117649392f8c8139efc83ff14  build/bearssl-0.6.tar.gz' | sha256sum -c - &&
    tar -xf build/bearssl-0.6.tar.gz -C build
```

To reuse existing sources, set `RETRO`, `WINCE_SDK`, `RT`, `AA`, `H264BSD` and `BEARSSL` to the corresponding absolute directories before invoking Make. Pass the same variables to the lab test targets.

```sh
make -j4 overlay
(cd out && sha256sum -c SHA256SUMS)
```

The three entries in `out/SHA256SUMS` should report `OK`. The overlay contains the following files in `out/Storage Card/System/`.

| File | Build input |
| --- | --- |
| `AppMain.exe` | `build/rt/AppMain.exe`, the MIPS dashboard |
| `aausb.dll` | `build/rt/rtaausb.dll`, renamed for CE startup |
| `gal-root.pem` | The public Google Automotive Link root from `core/tests/data/gal-root.pem` in the pinned RT checkout |

## Package a private receiver identity

Run `make overlay` first, without credentials. It rejects unexpected files in `out/`. The optional [private packaging step](https://github.com/guilhem/medianav-firmware/blob/main/tools/private_overlay.py) needs Python 3.10+, [cryptography](https://cryptography.io/en/latest/) 43 or newer and OpenSSL 3 or newer. From the lab root, run `make test-private-overlay` with the pinned RT checkout to [test disposable identities](../../firmware/tests/private_overlay.py) and rejection of the public RT test certificate. Run `make private-overlay` itself from the firmware root. Set `PYTHON` to the interpreter path as needed.

Store one multiline **secret** named `MEDIANAV_UNIT_PEM` in a protected CI environment. Supply a receiver identity you are authorized to use. Put one PEM certificate first, followed by its matching unencrypted RSA private key (PKCS#1 or PKCS#8). Preserve the line breaks. Never pass the value on the command line.

Expose the secret only to the final step on a trusted revision. For [GitHub Actions](https://docs.github.com/en/actions/how-tos/write-workflows/choose-what-workflows-do/use-secrets), the step after the public build would be

```yaml
- name: Package private receiver
  env:
    MEDIANAV_UNIT_PEM: ${{ secrets.MEDIANAV_UNIT_PEM }}
  run: make private-overlay
```

Use a fresh workspace for each run. The step checks the public checksums, certificate dates, key match and CE size limits. It rejects the RT test identity and refuses to overwrite an existing `private/overlay/`. It writes exactly the three public files plus `unit.pem` and `unit.key` under `private/overlay/Storage Card/System/`. It omits `phone.pin`. A successful build cannot establish whether a phone accepts the identity.

**Treat the entire private overlay as a secret.** Anyone who can read the image can recover the key. Use a protected delivery channel and destroy the disposable workspace after use. Never run this step on untrusted pull requests or include the private output in logs, caches, public artifacts or releases. Publish only the public files listed above. To rotate the identity, replace the secret and rebuild in a fresh workspace.

## Assemble a private 9.1.3 installation kit

From the firmware root, point `STOCK` at a local extracted 9.1.3 update directory containing `Storage Card/NK.bin` and `Storage Card/System/`. Use the toolchain above. Start with a fresh output directory and leave `MEDIANAV_UNIT_PEM` unset for the emulator checks.

```sh
make firmware STOCK="$STOCK"
```

The builder checks the names and SHA-256 contents of all 6,773 original files before and after copying. It refuses to overwrite an existing `private/firmware/`. The resulting private kit contains the following items.

| Item | Purpose |
| --- | --- |
| `Storage Card/` | Complete system tree with the original kernel, managers and Bluetooth service. The new dashboard enables audio, Bluetooth and preferences. The original interface is saved as `System/AppMain.lg`. |
| `Install.exe` | Standalone MIPS Windows CE installer. Requires a maintenance environment with AppMain stopped. Checks the version, kernel, original application and managers, refuses collisions and asks for confirmation before writing. |
| `Restore.exe` | Matching recovery program. Verifies the LG backup and accepts a missing AppMain or this kit's dashboard. Restores the original, removes matching payload files and can resume interrupted cleanup while the staged dashboard is intact. |

If supplied through the environment, the same private receiver bundle as above is validated and included in both the system tree and `Install.exe`. Keep the whole kit private. Without that identity the dashboard runs with Android Auto unavailable. The public overlay stays separate.

Run the checks from the lab root with the private simulator, the CE image and the passive UART0 QEMU build. The same checks accept a kit with or without a receiver identity. With an identity they require both files, Google root selection and a ready USB receiver.

```sh
make test-install IMAGE="$STOCK/Storage Card/NK.bin" SIM="$SIM"
make test-stock-boot SIM="$SIM" QEMU_BLUE="$QEMU_BLUE"
```

[Installer checks](../../firmware/tests/install.py) launch the two programs in place of UpgradeManager on disposable disks only. They compare the card after version refusal, cancellation, installation, repeat installation, restoration and two interrupted rename or cleanup sequences. [Stock boot](../../firmware/tests/stock_boot.py) checks the entire assembled tree against the original, then boots its actual kernel and launch chain with a simulated MICOM. The other storage partitions are empty in this test.

**Hardware deployment remains unverified.** This kit does not contain a USB `upgrade.lgu`, bootloader update, MICOM firmware or a complete device backup. The two file renames are not atomic together. A power loss can require independent access to CE recovery, and a partial staging write can require manual cleanup. Verify the unit version, a separate backup and a recovery path independent of AppMain before any physical deployment. The emulator's replacement of UpgradeManager is a test fixture only.

## Build both 9.1.3 packages

The [release workflow](https://github.com/guilhem/medianav-firmware/blob/main/.github/workflows/release.yml) builds two ZIPs for interoperability testing. Both contain identical installer and recovery executables. The installer provisions the public JVC Kenwood test identity for Android Auto. See the [maintenance and recovery requirements](#assemble-a-private-913-installation-kit) before using either package.

| Output | Contents | Destination on release |
| --- | --- | --- |
| `build/medianav-9.1.3.zip` | `Install.exe` and `Restore.exe` for the existing 9.1.3 installation | Public release with SHA-256 checksum |
| `private/medianav-9.1.3-full.zip` | Both executables plus the assembled system partition, including the original LG interface backup | Public release and [GitHub Packages](https://github.com/users/guilhem/packages/container/package/medianav-system) under `full-9.1.3-<commit SHA>` |

Download both ZIPs and `SHA256SUMS` from the [release page](https://github.com/guilhem/medianav-firmware/releases). Run `sha256sum -c SHA256SUMS` in the download directory and expect `OK` for both files.

The [GHCR package](https://github.com/users/guilhem/packages/container/package/medianav-system) also stores the original system as one gzip-compressed tar layer tagged `stock-9.1.3`. The workflow retrieves the layer by digest and verifies it before extraction. It checks the contents again before packaging. The original input archives stay out of Git and release assets.

In the package settings, grant `guilhem/medianav-firmware` **Write** under **Manage Actions access** for the workflow token. Review [GitHub's package access rules](https://docs.github.com/en/packages/learn-github-packages/configuring-a-packages-access-control-and-visibility) before granting a public repository access, including possible fork access. Keep the release job in the protected `firmware-release` environment. A manual run on `main` builds and verifies both ZIPs without uploading either one.

### Local rehearsal

Start in a fresh firmware checkout without `build/` or `private/stock/`. Install only the host tools listed above, Python with the [packaging dependencies](#package-a-private-receiver-identity) and ORAS 1.5.0. Authenticate ORAS with read access to GHCR. Set `LAB` to the lab checkout. Skip the earlier manual toolchain setup. The first script verifies both the stock system and the archived compiler by SHA-256. The second downloads the pinned source dependencies and compiles the dashboard and driver. Supply the JVC test identity through the environment for the packaging step.

```sh
bash tools/release-inputs.sh
env -u MEDIANAV_JVC_TEST_PEM bash tools/release-build.sh
make bundles STOCK="$PWD/private/stock"
STOCK="$PWD/private/stock" python3 -B "$LAB/firmware/tests/release.py"
```

With a prepared toolchain and extracted stock directory, run `make -j4 bundles STOCK="$STOCK"` directly. Use fresh output paths. The [release test](../../firmware/tests/release.py) compares the release files to the original system, checks both JVC packages and exercises a separate disposable identity.

### Android Auto test identity in both release packages

Only the packaging step receives the `MEDIANAV_JVC_TEST_PEM` environment secret. Set it to the pinned RT interoperability certificate followed by its test key. A missing or substituted identity fails the build. Never supply a private production credential here.

* Both ZIPs embed the certificate and key in `Install.exe`. The installer refuses to overwrite an existing identity. `Restore.exe` contains only the file digests and sizes for these files.
* The full ZIP also includes `unit.pem` and `unit.key` in `Storage Card/System/`. Neither package uses `phone.pin`.

**Anyone who downloads either ZIP can recover the test key.** The [public JVC identity](https://github.com/opencardev/aasdk/tree/newdev/cert) is for interoperability testing. It does not identify this project as a certified receiver. Extract the full ZIP to an empty directory and set `KIT` to its absolute path for `test-install` and `test-stock-boot`. These checks do not establish phone acceptance.

For a separate local ZIP containing an authorized receiver identity, supply `STOCK` and `MEDIANAV_UNIT_PEM`, then run `make release`. The output is `private/medianav-9.1.3.zip`. Never upload this credential-bearing archive.

## Phone authentication and driving state

The dashboard needs its own local `unit.pem` and `unit.key` beside `AppMain.exe`. These identify the receiver to the phone. Keep both out of Git. The standalone overlay omits these files. The release ZIPs include the public test identity described above.

The public overlay verifies the phone against the Google root only. [The receiver adapter](https://github.com/guilhem/medianav-firmware/blob/main/projection/rt_session.c) checks the root fingerprint, the phone's certificate chain, dates and organization. The guest needs a correct UTC clock.

The lab's separate test `AppMain` also supports `phone.pin` for the synthetic phone.

| `phone.pin` in the test build | What happens |
| --- | --- |
| Absent | RT verifies the phone against the Google root, as the public overlay does. |
| Exactly 32 readable bytes | Only this raw SHA-256 fingerprint of the phone's leaf certificate is accepted. |
| Any other size, or an error opening or reading the file | Projection initialization fails. |

An authentication failure never switches methods. Check Windows CE time if the log says `certificate expired` or `certificate not yet valid`. These messages can also indicate a certificate outside its validity period.

The phone can subscribe to night mode (type 10) and driving restrictions (type 13). Each new receiver starts with `RTAA_DRIVING_RESTRICTED` (27). RT acknowledges a driving subscription and sends one report. Voice remains available. There is no validated parked signal. Trip averages, zero speed and the parking display never relax restrictions. Any future parked-state provider must return to 27 on missing or ambiguous data.

## Boot in QEMU

Run the QEMU tests from the lab root. Prepare the [build dependencies](#prepare-the-toolchain) in the firmware checkout and the [private 9.1.3 fixture](../appmain.md#reproduce-the-boot). The host needs Python 3.10+, OpenSSL with `x509 -not_before` and `-not_after`, x264, FFmpeg with MP3 and WMA encoding, mtools and sfdisk. Set `IMAGE` to the local CE kernel and `SIM` to the private simulator directory. Use absolute paths.

```sh
make test-firmware-appmain IMAGE="$IMAGE" SIM="$SIM"
```

[The test adapter](../../firmware/tests/emulator.py) starts the original manager on disposable disks with temporary credentials. The first boot checks the exact public executable with the audio, Bluetooth and preference markers and a matching test phone pin. It must ignore all four files and reject the synthetic phone. Subsequent boots use the lab executable, linked from the same sources with [the test policy](../../firmware/policy.c) in place of the production policy. No physical car, hardware USB port or Google-issued phone certificate is involved.

- [Trust checks](../../firmware/tests/trust.py) reject a self-signed phone with valid dates, expired and future certificates, a mismatched pin, malformed pin files and a missing or substituted root. Without a receiver identity, Android Auto stays disabled while CE can still list USB music.
- [Phone checks](../../firmware/tests/tuner.py) require a positive subscription acknowledgement and a single value of 27, including after a USB reconnect. The firmware tests own this expectation independently of the lab's unrestricted projection test.
- The first successful projection boot checks that audio commands stay disabled. A separate boot enables [manager controls](audio.md) with the `qemu-audio.lab` marker and checks the simulated tuner and USB playback.

Look for `PASS: driving remains restricted (27) after a USB reconnection` and a successful Make exit. Screenshots are written to `build/firmware/` in the lab, with names starting with `appmain-`, `audio-` and `feature-`.

## Restore dashboard settings

From the lab root with the same private fixture, run

```sh
make test-preferences IMAGE="$IMAGE" SIM="$SIM"
```

In the lab build, `qemu-preferences.lab` enables saving the dashboard language, theme, clock format, local minute offset and phone gain including mute. The top row of **Réglages** switches languages. **Réglages → Apparence** controls the day and night themes. **Réglages → Horloge** changes display time only. The system clock used for certificate checks stays untouched. The public overlay keeps these choices for the session.

![Clock settings in QEMU with a 61-minute local offset and 12-hour display](clock.png)

The [test](../../firmware/tests/preferences.py) selects **Deutsch**, changes the theme, phone gain and clock, then restarts the guest from a clone of its disposable disk. It compares the German settings screen and initial phone gain. It then truncates the latest record on the clone and checks that a third boot recovers the previous one. Look for `PASS: cold restart`. QEMU keeps `snapshot=on` throughout. The test needs GNU cp and QMP block backup support.

AppMain waits 1.5 seconds after the last change or saves on normal close. It alternates between `prefs.a` and `prefs.b` under `\Storage Card2\MediaNavFirmware`, flushes and checks the written bytes. Each 16-byte record contains the format tag, a wrapping sequence, the local values and CRC32. Invalid records are ignored. A failed write leaves the settings usable for the session and shows **Réglages non enregistrés**. An interruption can lose the latest change. Both records depend on the same FAT volume.

The high four bits of byte 7 store the language. Older records select French and keep their original clock format. Older firmware ignores records saved in another language and may load earlier settings or defaults after a downgrade.

The [host storage test](../../firmware/tests/preferences_wince.c) runs with `make test-firmware`. It checks that an unreadable slot blocks writes, that the sequence wraps correctly and that undoing a change after a write, flush, close or readback failure saves the restored value.

## Check the climate banner and steering keys

On the dashboard, tap the **Véhicule** strip on **Accueil**. Raw manager codes remain available under **Réglages → Système**.

| View | What to check |
| --- | --- |
| **Aperçu** | The car illustration follows the lights. Contact indicates ignition status. The outside sensor is independent of the climate setpoint. An enabled parking flag says nothing about distance to obstacles. |
| **Trajet** | Distance, running time, average speed, average consumption, total used and distance without consumption. |
| **Éco-conduite** | The overall score and its three components. The vehicle's DRIVE configuration affects updates. Values can survive a restart. |
| **Capteurs** | Last reported speed, two tilt angles and remote start timing when supplied. The axes and program code meanings are unconfirmed. This page sends no commands. |

Missing values show as `--` or **Indisponible**. A zero parking flag is ambiguous and shows as **Non signalé**. The [shared data](../micom.md#values-that-mean-no-data) has no timestamps. Speed can freeze or drop to zero. The dashboard neither treats this as proof of parking nor uses it to change Android Auto restrictions.

MicomManager owns the centre of the banner and draws the climate setting. On the dashboard, AppMain detects the visible 9.1.3 manager window at (108, 16) with a size of 582 × 63 pixels. It replaces the usual header controls with the clock and outside temperature beside that window. Other notices using this same rectangle receive the same treatment. AppMain does not read a cabin setpoint from the outside sensor, change the climate settings or move the manager window. During projection the original banner remains above the phone image. Reverse takes priority.

The climate and camera scenarios need the private 9.1.3 theme under `$SIM/../root/upgrade/Storage Card/System/Img/M0`. The [test fixture](../../firmware/tests/climate.py) copies the `adas`, `rvc` and `eco/HAVC` subdirectories to the disposable disk. Keep the original spelling of `HAVC`.

```sh
make test-climate IMAGE="$IMAGE" SIM="$SIM"
```

The [climate test](../../firmware/tests/climate.py) boots two fresh guests. It checks that pressing the **Véhicule** strip highlights it, that sliding onto **Radio** cancels the gesture and that a tap opens the overview. It switches the lights, verifies tilt updates on **Capteurs** and checks that the banner cancels a pending press on **Veille** and blocks new taps there. Keep the manager artwork in `build/firmware/vehicle-climate.ppm` local. With AIR enabled, the original manager shows a temporary banner when the simulated setpoint changes from 21.5 to 22 °C. Inactive display requests, invalid setpoints and a second boot without AIR leave it hidden. The test checks the changed screen region and its return to the dashboard. It also checks the voice and phone key events delivered to AppMain. The [Android Auto test](audio.md#android-auto) checks what the phone receives.

## Test the reverse camera

Use the private 9.1.3 simulator with its configured QEMU build, UART1, camera decoder stub, `env.sh`, `rom/medianav.c` and `rom/display.c`. The host needs Ninja, a C compiler and the tools listed above. Run from the lab root with the simulator libraries available.

```sh
sh rom/camera/build.sh "$SIM" build/camera
make test-camera IMAGE="$IMAGE" SIM="$SIM"
```

The [build script](../../rom/camera/build.sh) recompiles the two board files in a separate directory and [checks the model](../../rom/camera/check.py) without a guest. The [camera scenario](../../firmware/tests/camera.py) boots the original MicomManager and RVC library. It checks the missing-signal warning, moving colour bars, signal loss and recovery during projection, the latest phone frame after reverse, radio after unplug and the manager watchdog. The climate banner stays visible over a fresh Android Auto frame and leaves the reversing picture unobstructed. Touch and voice events stop reaching the phone during reverse. Look for `PASS: reverse camera, signal loss and return, projection and dashboard recovery`. Keep the captures under `build/firmware/camera-*.ppm` private.

Before engaging reverse, the test also checks each of the [six parking zones](../micom.md#parking-sensors-0x5e7), their green, orange and red arcs, the clear state and return to radio. The private theme described above is required.

The camera model supplies synthetic fields and simulates the decoder, capture, scaling and LCD overlay used by this guest. Byte order, signal status bits and colour keying still need hardware verification. The picture cannot establish real camera quality, latency or vehicle behavior.

## Test the original Bluetooth service

Use the [private 9.1.3 simulator](../appmain.md#reproduce-the-boot) and the [UART0 build prerequisites](../../rom/bluetooth/NOTES.md#requirements). Set `IMAGE` and `SIM` as above. The test copies the original `Blue.exe` and `QtCore4.dll` into a disposable guest. Neither is distributed. Keep the guest disk and raw logs private. The original service can print a pairing code.

Run from the lab root. If your simulator needs local shared libraries, source its environment first.

```sh
sh rom/bluetooth/build.sh "$SIM" "$PWD/build/blue-peer" peer
make test-bluetooth-peer IMAGE="$IMAGE" SIM="$SIM" QEMU_BLUE="$PWD/build/blue-peer/qemu-system-mipsel"
```

The [test](../../firmware/tests/bluetooth.py) pairs a simulated phone, selects Bluetooth music, exercises the transport controls, answers and rejects calls and drops the link twice. Look for `PASS: A2DP and SCO tones on the speakers, microphone tone on the SCO uplink` and a successful Make exit. Inspect `build/firmware/feature-bluetooth-{connected,media,call,active}.ppm`. See [the controls and test boundaries](audio.md#native-bluetooth). The peer build uses both disposable markers, `qemu-blue.lab` and `qemu-audio.lab`. The test deletes the guest disk, logs and audio captures on exit.

Use the passive build for the negative controls.

```sh
sh rom/bluetooth/build.sh "$SIM" "$PWD/build/blue-passive" passive
make test-bluetooth IMAGE="$IMAGE" SIM="$SIM" QEMU_BLUE="$PWD/build/blue-passive/qemu-system-mipsel"
```

The first boot omits the service. The second runs it without a responding controller. The first boot must issue no queries and the second must show a timeout after both automatic and manual checks. Inspect `build/firmware/feature-bluetooth-{absent,started}.ppm`. Both scenarios check the manager watchdog.

## Component licenses

| Component | License |
| --- | --- |
| Dashboard and Media Nav Android Auto integration | [MIT](https://github.com/guilhem/medianav-firmware/blob/main/LICENSE) and [upstream MIT](https://github.com/guilhem/medianav-firmware/blob/main/third_party/medianav-android-auto/LICENSE) |
| RT port, receiver, driver and RT build rules | [GPL-3.0-only](https://github.com/guilhem/medianav-firmware/blob/main/LICENSES/GPL-3.0-only.txt) |
| [BearSSL](https://bearssl.org/) | MIT |
| [h264bsd](https://github.com/oneam/h264bsd/blob/42bcb5d753ad86d84903354bf3c68423c28adb7b/LICENSE.md) | Apache-2.0 and MIT |
| [Noto Sans bitmap masks](../../third_party/font/SOURCE.md) | [SIL Open Font License 1.1](https://github.com/guilhem/medianav-firmware/blob/main/third_party/font/LICENSE) |

The two compiled files include GPL components. Keep the corresponding sources and upstream notices with any binary distribution. Both repositories publish sources only.
