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

## Test the temporary preview

For updates after a launcher has already been provisioned in QEMU, see the [permanent dashboard tests](permanent.md). The two ZIPs below contain the preview only as their update mechanism.

**Use disposable QEMU disks only.** The published alpha `v0.1.0-alpha.1` contains `Install.exe` and `Restore.exe`, which rename the original LG executable on FAT. Losing power between two directory updates could leave no launchable `AppMain.exe` or two names sharing one cluster chain. Do not run these tools, remove apparent duplicates or copy a system tree over an affected unit. The preview leaves existing files alone and cannot repair that state.

The [rollback study](../rollback.md) also found that the released Restore program could report success while freeing part of the Windows CE file on a simulated damaged volume. Starting QEMU with a separately supplied kernel can hide this loss.

Check the source pair first. The preview uses `platform/wince/session.c` in the firmware tree and [preview_boot.c](../../firmware/tests/preview_boot.c) in the lab. Earlier revisions use the same ZIP names and the same `test-install` target for different programs. Stop if the sources or contents differ. See [the original LG recovery paths](../recovery.md) for what happens when the OS starts without its dashboard.

From the firmware root, point `STOCK` at a local extracted 9.1.3 update containing `Storage Card/NK.bin` and `Storage Card/System/`. Use the toolchain above, a fresh output directory and no `MEDIANAV_UNIT_PEM` for the first run.

```sh
make firmware STOCK="$STOCK"
```

The builder verifies the paths and SHA-256 contents of all 6,773 stock files before and after copying. It refuses to overwrite an existing `private/firmware/`. Keep the whole directory private.

| Item | Purpose |
| --- | --- |
| `Storage Card/` | Unchanged stock system with LG at `System/AppMain.exe`. No automatic start of the preview. |
| `Update.exe` | Opens the preview from the virtual USB file. Reads radio and vehicle data exposed in shared memory. The **LG** button closes it. |
| `RestoreLG.exe` | Requests closure of this build’s preview and reports whether five LG files match. It cannot reinstall LG or repair files. |
| `Lab/` | Full dashboard, driver, trust root and optional receiver credentials. Only the separate full-dashboard boot test overlays these files on a disposable disk. |

Run these checks from the lab root. Use the [private simulator and probe](../appmain.md#reproduce-the-boot), mtools, sfdisk, cmp and the same compiler and dependencies as the firmware build. The `camera` mode supplies a camera and leaves the Bluetooth controller unresponsive. The `camera-peer` mode supplies both a camera and a simulated Bluetooth controller. Run both to cover the LG service restarting and the controller responding. The [passive UART0 build](#test-the-original-bluetooth-service) alone skips the camera cases.

```sh
sh rom/bluetooth/build.sh "$SIM" "$PWD/build/preview-qemu" camera
QEMU_BLUE="$PWD/build/preview-qemu/qemu-system-mipsel"
make test-install IMAGE="$STOCK/Storage Card/NK.bin" SIM="$SIM" QEMU_BLUE="$QEMU_BLUE"
make test-stock-boot SIM="$SIM" QEMU_BLUE="$QEMU_BLUE"

sh rom/bluetooth/build.sh "$SIM" "$PWD/build/preview-peer" camera-peer
make test-install IMAGE="$STOCK/Storage Card/NK.bin" SIM="$SIM" \
    QEMU_BLUE="$PWD/build/preview-peer/qemu-system-mipsel"
```

The [preview test](../../firmware/tests/install.py) selects Explorer through a QEMU RAM flag. A [test helper](../../firmware/tests/preview_boot.c) copies only itself and the private manager probe to `\Temp`. The harness disconnects the virtual stick during LG startup, waits for Home, then remounts it. Both ZIP programs run directly from the stick. The desktop and the probe provide lab access that has never been established on the vehicle. Cold boots use the original startup sequence.

[Stock boot](../../firmware/tests/stock_boot.py) checks the kit against the stock tree and the local executables, boots LG, taps Settings and returns home. A second boot uses the lab payload on a disposable copy. It requires the manager watchdog, Bluetooth listener and, when an identity is present, Google root selection and a ready USB receiver.

### What happens on failure

1. **Before opening**, the launcher checks its own file, the visible LG window and process path, and the original version file, LG application, kernel, MicomManager and Blue. It refuses old application names, driver or credential files, a second session and a visible camera window. The prompt defaults to **No**. The child checks the stock files again after approval.
2. **From the USB file**, one process supervises a second instance of the same executable. Neither creates a temporary program or replaces a startup file. Both check an appended SHA-256 digest. The check detects a damaged copy when the checker can still run. It cannot authenticate an executable or make damaged code safe to load. The build marks code, read-only data and writable data as nonpageable to reduce reliance on removable storage. Keep the stick connected.
3. **While running**, the session starts with an eight-second startup budget and a confirmation deadline 15 seconds from session creation. After approval, the first completed paint has eight seconds. Consecutive paints may be at most three seconds apart. The session requests a stop at 30 seconds including the prompt. The launcher checks the source path, the LG window and camera visibility. A separate thread in the child checks the time limits and the launcher even if the UI stalls.
4. **On exit or freeze**, the launcher may terminate only its own child through the handle obtained at creation. The child can stop itself on loss of its supervisor. The launcher checks for process exit and yields to the camera or checks the LG foreground process. **LG** or **Réglages → Système → Quitter** requests a normal return. A foreground window alone cannot prove touch input works.
5. **When `RestoreLG.exe` runs**, it checks its own file and requests a stop through a shared memory object tied to the matching build. It polls for acknowledgement up to 80 times with 50 ms sleeps. Exit code 0 requires a confirmed stop and five matching files. No session, an unmatched session, no acknowledgement, an old marker or a failed check gives a nonzero result. The file check can stop at the first discrepancy. No result certifies FAT integrity or repairs an alpha installation.
6. **On a simulated power cut**, the test captures the disk at one of seven points. These cover process creation, the confirmation prompt, the second file check, active display, the stop request, acknowledgement before the file report, and display of the result. The test discards guest RAM and reads `NK.bin` from the captured disk with mtools. An incomplete read or any byte difference from the original kit fails the test. The two cold starts use that recovered kernel with and without the stick. QEMU skips the hardware loader stage. The tests compare the MBR and system partition byte for byte and reject sector writes there during the session. LG can write to other volumes. A power cut during an LG write remains a separate risk.

During either LG file scan, Update checks for cancellation before each 16 KiB block. When a stop interrupts the first scan, no child exists. Update can acknowledge once the current operation finishes. During a normal shutdown of a running preview, the launcher waits for the child to exit and checks that LG owns the foreground or the camera is visible before acknowledging. A blocked OS read or foreground call can outlast the nominal four-second wait. This wait excludes RestoreLG's own file check.

Only one RestoreLG process and one LG file scan can proceed at a time. Two named mutexes reserve these activities while their handles exist. A duplicate stop client exits with code 1 before reading its own file. A competing scan reports an unverified system immediately. After a timeout, RestoreLG still attempts its own check. If Update is stuck reading a file, RestoreLG cannot check the system and returns failure. A restart loses all reservations. These safeguards cannot coordinate older builds that lack them.

The file reader in `platform/wince/stock.c` pauses after each 64 KiB when more data remains. A continuous scan once delayed the reversing camera until the kernel check ended. Even with pauses, two simultaneous scans delayed the first picture by more than two guest seconds. The `restore-busy` case now starts Update during a standalone RestoreLG check and requires refusal before the prompt. The `camera-restore`, `camera-restore-ack` and `camera-restore-second` cases require a picture within one guest second and before the file result. They also check six further pictures, 20 Home samples, Radio input and a new manager heartbeat. The last case requires exactly one file report and one refused client. These thresholds apply only to QEMU. Camera timing and disk speed on the physical unit are unknown.

The [fault builds](../../firmware/tests/preview_fault.c) inject startup delays, missing graphics resources or a missing watchdog, dropped input, failed termination, stalled painting and abrupt process exits. They stay outside the ZIPs. The tests open the LG radio through its tile after a return. Cold boots also exercise Home → Settings → Home and the MICOM heartbeat. Camera checks cover both reverse and the display after leaving reverse. A case requiring a cold boot never counts as a live return.

The `paint-cancel` and `repaint-cancel` tests introduce a camera indication just as the first or a later successful paint ends. They require a cancelled frame and LG in front. The first case must never announce readiness. A real graphics error still fails the test and names the failed operation. This signal is local to the test process. Only the reverse trials exercise a visible camera window.

### If Windows CE cannot stop the preview

The launcher waits for the child's process handle to signal. A successful termination call alone proves nothing. If the child is still alive after two seconds, the launcher reports an unconfirmed stop. A late exit during fallback leaves the session in the stopping phase. Even if RestoreLG is still waiting, it receives no acknowledgement and cannot report success. The `camera-late-exit` trial checks that phase after the launcher exits. The child's watchdog can also try to terminate its own process twice. The session stays reserved while a participant holds it. A new preview cannot take over.

Only one process gets a fallback attempt. If the camera window cannot be identified, the attempt ends without requesting focus. The same applies if that window changes, LG loses its window, the session leaves the stopping phase or the child exits.

The fallback waits while the camera is visible or a third party owns the foreground. This includes a short reverse that ended before the fallback began. It never requests focus over that third party. An empty or unidentified foreground, or LG already in front, ends the attempt. Otherwise the same preview window or hidden camera must hold the foreground with the camera hidden for at least 250 ms.

A helper checks the foreground window, the LG process and its response to a harmless window message. It checks again before requesting focus. A reply taking 750 ms or longer is discarded. The caller waits at most one second for the helper. A focus call already in progress can still block or finish after an unconfirmed result. Camera visibility can change between the checks and the switch.

**Seeing LG again does not confirm that the child exited.** If the stop remains unconfirmed, the launcher returns failure. A stalled LG process or missing LG window can leave the display blocked. The passive wait has no time limit while the child remains alive and the camera or another service holds the display. The 30-second limit requests a stop. It cannot guarantee that Windows CE will complete it.

A 36-second reverse on the passive fixture exposed this sequence. The camera stayed visible. After reverse, the Bluetooth service held the foreground for about 19 seconds. The screen still showed the camera warning. The fallback waited for the preview to regain the foreground before trying LG. The tests require 20 consecutive Home samples and a successful Radio tap. They also cover a lost launcher and a child that exits during reverse. These observations apply to the emulator and give no upper bound for a radio. No process restarts the head unit, changes the startup path or repairs the disk.

**Why these cases matter.** The [earlier `Try.exe` study](../rollback.md#temporary-preview) reproduced a late launch, an indefinite window after losing touch or its supervisor, and CE exceptions on USB removal. The new suite removes the staging step and exercises these failure conditions against the current code. A successful session leaves the original LG startup path selected. A disk already missing that path still needs [external recovery](../backup.md#recovery-when-lg-does-not-start).

**Additional timing failure.** The silent Bluetooth fixture missed a manager heartbeat after RestoreLG cancelled startup during reverse. The camera appeared within one guest second. All 20 Home samples passed. Radio opened, then the screen ignored a Home tap. Both cold starts from that disk passed. The same symptom occurred in earlier reverse trials without either project program on the stick. In a separate control without reverse or either program, the lab also missed a heartbeat after opening Radio. Normal LG startup without the desktop passed nine early Radio checks with no stick, an empty stick or the pair present. The cause remains open. These timings do not establish a safe delay.

**Hardware limits.** The deadlines require a functioning CE scheduler, clock and process manager. Actual flash behaviour, low voltage, a stalled OS or LG, USB removal while loading, suspend and resume, incoming calls, camera priority and recovery access all need separate qualification on a matching spare. The preview never forces a reset. Keep vehicle testing on hold pending an external, restorable backup and independent recovery.

## Build both 9.1.3 packages

The preview source pair builds two ZIPs for emulator testing. Both carry the same `Update.exe` and `RestoreLG.exe`. See the [preview tests](#test-the-temporary-preview) before using a package. The destinations below describe what the release workflow publishes.

| Output | Contents | Destination on release |
| --- | --- | --- |
| `build/medianav-9.1.3.zip` | `Update.exe` and `RestoreLG.exe` only | Public release with SHA-256 checksum |
| `private/medianav-9.1.3-full.zip` | Preview, stock system and separate `Lab/` payload | Public release and [GitHub Packages](https://github.com/users/guilhem/packages/container/package/medianav-system) under `full-9.1.3-<commit SHA>` |

For just the preview ZIP, run `make installer` in a fresh firmware checkout with the toolchain, SDK and BearSSL prepared. The target name is historical. Local `make bundles` checks both ZIPs. The release workflow also generates a combined `SHA256SUMS` file. The [first alpha](https://github.com/guilhem/medianav-firmware/releases/tag/v0.1.0-alpha.1) uses the same filenames for older programs. Never use either archive as an `upgrade.lgu` or a vehicle backup.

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

With a prepared toolchain and extracted stock directory, run `make -j4 bundles STOCK="$STOCK"` directly. Use fresh output paths. The [release test](../../firmware/tests/release.py) compares the release files to the original system, checks both packages and exercises a separate disposable identity.

### Android Auto test identity in the Full lab fixture

Only the packaging step receives the `MEDIANAV_JVC_TEST_PEM` environment secret. Set it to the pinned RT interoperability certificate followed by its test key. A missing or substituted identity fails the build. Never supply a private production credential here.

The Full test package built by `make bundles` includes `Lab/unit.pem` and `Lab/unit.key`. The preview executable contains neither file. Neither package uses `phone.pin`.

**Anyone with the Full test package can recover the test key.** The [public JVC identity](https://github.com/opencardev/aasdk/tree/newdev/cert) is for interoperability testing. It does not identify this project as a certified receiver. Extract the full ZIP to an empty directory and set `KIT` to its absolute path for `test-install` and `test-stock-boot`. These checks do not establish phone acceptance.

For a separate local ZIP containing an authorized receiver identity, supply `STOCK` and `MEDIANAV_UNIT_PEM`, then run `make release`. The output is `private/medianav-9.1.3.zip`. Never upload this credential-bearing archive.

## Phone authentication and driving state

The dashboard needs its own local `unit.pem` and `unit.key` beside `AppMain.exe`. These identify the receiver to the phone. Keep both out of Git. The standalone overlay omits these files. The Full test package includes the public test identity described above.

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
