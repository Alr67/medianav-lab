# Permanent dashboard updates in the 9.1.3 simulator

The test starts with a launcher already installed on a **disposable virtual disk**. The dashboard can then start without a USB stick. The stock LG updater does not recognize the project's `MN913.UPD` file. Neither the Update ZIP nor the Full ZIP installs this launcher.

## What the two tests establish

| Starting point | What reads the stick | Evidence |
| --- | --- | --- |
| Original 9.1.3 system | LG UpgradeManager | The [USB probe](../../firmware/tests/lg_probe.py) attaches a read-only stick at power-on or at LG Home and records the updater messages, screen changes and manager heartbeat. It sends no touch input. |
| Preconfigured lab disk | Project launcher | The [cold boot test](../../firmware/tests/permanent.py) verifies the package, installs the dashboard into the inactive slot and restarts the guest from the captured disk. The dashboard stays on internal storage. |

On the original system, the manufacturer package was detected and its equal version was refused. The manager saw the USB directory but found no update for either the project payload or the pair of preview programs. The [Renault update service](https://renault-mapupdate.naviextras.com/faq.xhtml) documents distribution of manufacturer updates. We have no verified manufacturer tool or accepted package for deploying the launcher.

The [normal startup sequence](../recovery.md#follow-a-normal-start) depends on the original startup filename. No code in the new launcher can recover that file if power fails before the launcher can run. The test prepares the launcher, original LG copy, driver, trust root, optional test identity and empty slots offline. It never simulates that preparation as a successful first installation.

## Restart decisions

The fixture uses a fresh project signing key for each run. Each dashboard package binds its revision, action, image and required driver and trust root. The launcher verifies it in memory before writing. It writes only the two preallocated 512-byte journal pages and the inactive 1 MiB application file on volume 4. A completed write must survive a flush, close, reopen and comparison. LG and Windows CE can independently write other data.

| Failure or request | Next action |
| --- | --- |
| Missing, truncated, modified, incompatible or stale package, or removal during the USB read | Run the last verified dashboard, or LG if none is usable. After the whole package has been verified in RAM, the current copy no longer needs the stick. |
| Cut during the copy | With the same valid package, recheck and rewrite the unfinished slot from the beginning if necessary. Without it, start the previous dashboard or LG. The journal keeps the pending revision, package digest and target. |
| Cut during the trial | The launcher spends the attempt before starting the candidate. A reset before confirmation returns to the previous selection. Retrying a failed trial needs a newer signed revision. |
| Cut during confirmation or LG selection | Read both records. A complete valid record can survive a torn peer. Unreadable records, two invalid records or inconsistent valid records lead to LG without a journal write. |
| Confirmed dashboard stops responding | Once termination is confirmed, recheck LG, the active image and both journal snapshots. If unchanged, record LG without discarding a pending copy. If the selection write tears, a subsequent confirmed freeze can record it again. |
| Ordinary dashboard exit | Return to LG for this session. Keep the dashboard selected for the next boot. |
| Damaged active image | Refuse an ordinary update. A signed LG restore can clear the selection. The host test then applies a newer signed release on readable storage. |
| Child termination cannot be confirmed | Avoid launching a second interface over a potentially live process. |
| Signed LG restore | Select the verified LG copy and cancel the pending update. Keep the launcher and both slots. This does not reinstall the system, repair storage or restore user data. |

The supervisor requires a visible window belonging to its child and at least ten UI signals over three seconds after a successful paint. The startup deadline is 15 seconds. The running deadline is eight seconds without a signal. While the rear camera is visible, the supervisor defers these decisions. A failed LG integrity check prevents launching that copy.

## Reproduce the checks

Run the following commands from the lab root with the adjacent firmware checkout. The host test needs a C11 compiler with AddressSanitizer and UndefinedBehaviorSanitizer, and OpenSSL 3 development headers. It runs two workers by default. Set `JOBS=1` to limit CPU use or `QUICK=1` for the directed subset.

```sh
make test-permanent-host
```

For guest tests, prepare the [verified stock kit, simulator, CE toolchain and camera builds](build.md#test-the-temporary-preview). Include OpenSSL, mtools, dosfstools, sfdisk and GNU coreutils on the path. Set `TMPDIR` to a private disk-backed directory with enough space for multiple sparse guest snapshots. Run both camera builds, once with the credential-free kit and once with the lab receiver fixture.

```sh
make test-permanent IMAGE="$STOCK/Storage Card/NK.bin" SIM="$SIM" \
  QEMU_BLUE="$QEMU_CAMERA" KIT="$KIT"
make test-permanent IMAGE="$STOCK/Storage Card/NK.bin" SIM="$SIM" \
  QEMU_BLUE="$QEMU_CAMERA_PEER" KIT="$KIT_WITH_TEST_IDENTITY"
```

To check recognition separately, use the unmodified synthetic reference `emmc.img` from the 9.1.3 lab archive. The probe verifies its digest before booting. Run once with the original manufacturer package as a control, then separately with the files being evaluated. The output directory contains private reports, screen captures and serial logs.

```sh
PYTHONPATH=tests:rom:firmware/tests python3 -B firmware/tests/lg_probe.py \
  --disk "$REFERENCE_DISK" --qemu "$QEMU_CAMERA" --sim "$SIM" \
  --work "$PRIVATE_RESULTS" "$STOCK_PACKAGE"
PYTHONPATH=tests:rom:firmware/tests python3 -B firmware/tests/lg_probe.py \
  --disk "$REFERENCE_DISK" --qemu "$QEMU_CAMERA" --sim "$SIM" \
  --work "$PRIVATE_RESULTS" "$KIT/Update.exe" "$KIT/RestoreLG.exe"
```

Repeat with `--at-boot` for a stick present before startup. The probe distinguishes a completed scan with no package, detection, refusal and an inconclusive scan. Identifying a confirmation dialog requires a separately verified reference screen. Detection alone cannot demonstrate installation or recovery.

## Limits

The host simulates storage and process outcomes. QEMU executes CE code and checks the MBR, system partition, kernel and filesystems on volumes 1 and 4. The guest checks do not establish the health of the other volumes. Neither model proves real eMMC persistence, power supply behavior, a working phone session, complete backups or independent hardware recovery. A stick mounted after the launcher's scan needs another boot. A failing storage device or an unavailable LG copy can still leave the screen unusable.
