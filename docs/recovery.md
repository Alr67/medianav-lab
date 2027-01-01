# What LG can recover on Media Nav Evolution 9.1.3

**Windows CE can start successfully while the screen stays black.** The original loader checks the operating system image. The LG dashboard loads later from a separate file. None of the observed recovery paths brought back an unusable dashboard automatically.

Use the project ZIPs only on disposable emulator disks. If a real unit is working, leave its startup files alone. If an official update is already running, [follow the Renault instructions](#if-an-official-update-stops).

For a working unit, [check what a backup must cover](backup.md). In two simulated partial restorations the LG home screen responded normally while saved data was missing.

Do not use the project's Restore program after interrupted staging. In the [alpha rollback study](rollback.md#when-recovery-itself-can-damage-windows-ce), the tool reported success while freeing part of the Windows CE file on a damaged simulated volume. The LG screen still worked in QEMU when the lab supplied the kernel separately. Check the stored image independently.

## Follow a normal start

| Stage | What the reference software does | Where recovery stops |
| --- | --- | --- |
| 1. LG bootloader | Tries the internal Windows CE images in order, then USB storage if loading fails. | A valid kernel ends this search before LG can check the screen. |
| 2. Windows CE | Runs `ULC_launcher.exe` from the kernel. The normal launcher opens `UpgradeManager.exe` on the system volume. | The kernel contains none of the next three LG applications. Loading another kernel still leaves those files on the system volume. |
| 3. UpgradeManager | Checks for a previously staged manufacturer update, then starts `MicomManager.exe`. It can retry a failed manager launch and attempt to copy a manager from removable storage. | With the manager missing or empty, neither test showed the updater evaluating the USB package. |
| 4. MicomManager | Communicates with the MICOM power controller and handles the startup notification. It launches the LG dashboard at `\Storage Card\System\AppMain.exe`. | Its background heartbeat can continue without a usable dashboard. |
| 5. LG home | The dashboard draws the interface and handles input. | Verify a screen transition after a tap. A heartbeat, backlight, logo or foreground process alone is insufficient. |

The conditional copy in step 3 concerns the manager alone. No integrity check was visible in that branch. No standalone replacement was supplied or tested. There is no verified service procedure here. Keep untrusted and improvised media away from the unit.

### Hardware boundaries

The reference software targets a MIPS processor running Windows CE. It uses a NOR flash driver for the loader and separate logical storage volumes for the kernel and applications, persistent data, update staging and navigation. These names reveal neither the physical partition layout of a particular unit nor independent copies on different chips.

During ordinary startup MicomManager reads the boot logo type from the MICOM. For recognised values it compares the vehicle type with a record accessed through the NOR driver. On a difference it can erase, write and read back that record. During shutdown it can also save a diagnostic table to the system volume. Booting the unit just to run a copying tool could therefore change data before or after the copy. These are paths in the reference code. Their execution on the vehicle is unknown.

A separate [MICOM microcontroller](micom.md#the-path) communicates with the manager over a serial link. Its software handles power events and supervises the manager. The processor, storage, power supply and controller are distinct places where startup can stop. A version number on the screen cannot identify the fitted board revision, loader, backup images, wiring or flash condition.

### Kernel selection and shutdown

The loader uses the names `NK.bin`, `NA.bin` and `NB.bin`. **Three names do not establish three installed copies.** Only `NK.bin` was present in the reference update. The loader tries the next image on open, format, read or record checksum failure. If internal storage is unavailable or every internal candidate fails, it can look for kernel images on USB. An `upgrade.lgu` is processed much later by the updater.

The selection index starts at zero on the default path. Windows CE passes the result through `BootSequence`. At orderly shutdown the manager reads it and attempts these copies.

| Value | Observed branch in the manager code |
| --- | --- |
| 0 | Reports normal kernel loading. |
| 1 | Copies NA over NK. |
| 2 | Copies NB over NK, then NB over NA. |
| 3 or unexpected | Logs the state. No kernel copy in this branch. |

This value records the loader's selection state. It cannot certify which device supplied an image or whether the dashboard worked. For example, an internal mount failure followed by successful USB loading left the index at zero in the simulation. The copies depend on readable files, writable storage and completion of shutdown. A sudden loss of power can skip them.

### What a manufacturer update can resume

The following paths were traced in the 9.1.3 binaries. No manufacturer update was applied.

| Phase | Existing mechanism | What an interruption can leave uncertain |
| --- | --- | --- |
| USB detection | UpgradeManager checks the package family, reads the installed version and evaluates the update. | With MicomManager running and the dashboard missing, the updater detected the package and declined the same version. |
| Preparation | The normal update can format its staging volume, extract files to Storage Card3 and attempt to record successful extraction. | The marker records only extraction. The success path does not visibly check that marker creation succeeded. On startup the updater can discard a stage without the marker. |
| Component changes | Depending on the package, the updater can write the bootloader in NOR flash, copy the old NK to NA, replace NK and rename the old updater before moving the new one into place. It also has separate DAB and MICOM update paths. | There are multiple writes. The NK backup error path logs a failure and can continue. A saved updater under its old name did not start in the interrupted-rename simulation. |
| Next startup | Before launching MicomManager, the updater can remove the saved updater, apply staged files to their destinations and clean up. | The updater must still start. The file loop calls copy and then deletes the source without a visible check of the copy result. There is no demonstrated rollback of all volumes. |

With a readable installed version, the normal package search compares the version strings. A missing version file leads to a separate decision branch. The equal-version results below apply to the intact version file. They do not predict the outcome of every damaged installation.

The [Naviextras FAQ](https://renault-mapupdate.naviextras.com/faq.xhtml) links a recovery archive specifically for Media Nav. The three LGU headers in the inspected `2026_recovery.zip` identify `LGU0` and `*MEDIA-NAV*`. The examined Evolution updater expects `ULC2` and `*MEDIA-NAV2*`. Those headers do not match the normal family check. The archive's French manual also shows on-screen confirmation. No recovery payload was run. This finding applies to that archive alone.

### What the data backups cover

- **Manager configuration.** MicomManager can save the same 2,560-byte settings record to a primary and a backup file on Storage Card2. It opens both for replacement before writing either record. A cut at this point could leave both files empty. The settings loader checks size and checksums. It can read the backup if the primary cannot be opened, and can initialise defaults if both are missing. Two empty files would take a different path from two missing files.
- **Periodic maintenance.** The manager updates a counter on orderly shutdown. When no update stage exists, the updater checks for a stored count above 175 and a scan flag. This counts shutdown activity. It gives no indication of how many times the dashboard failed.
- **Volume recovery.** One branch scans the second partition, saves data from Storage Card2 on Storage Card3, formats the data partition and attempts to copy the files back. Some of these operations also occur during update processing. The format routine can try deleting and recreating a partition after a format error. This process can itself be interrupted. It has no demonstrated ability to reconstruct the system applications on Storage Card.

## What happens when power changes

| Event | Evidence from the reference code |
| --- | --- |
| Ignition off, power still available | The manager can schedule shutdown after an initial 10 or 2.5 seconds, depending on state. It may wait for clients to acknowledge shutdown. These software timers provide no guaranteed writing time. |
| Ignition off during the LG update state | The manager reports the event and skips its usual timed shutdown branch. This depends on the update flag and continuing electrical power. No equivalent protection was established for the project ZIPs. |
| Low voltage | A separate notification changes the power and display state. The code examined establishes no voltage threshold or time available to finish writing. |
| Complete loss of power | The processor may stop before it can finish a write or run the shutdown code. Actual energy reserves, flash behavior and storage integrity after a cut remain unknown. |
| Lost manager heartbeat | During normal operation a manager thread sends a status message about every 7.5 seconds. At a missed-signal count of 26, the MICOM enters a power-management sequence. The timer unit and physical reset wiring remain unverified. The separate MICOM programming path explicitly stops the normal heartbeat thread. |

The loader also contains serial diagnostics and an Explorer option. No independent physical access to them has been established. A desktop selected by the emulator is a lab facility. The tests below used normal startup.

## Evidence from separate simulations

### Seven loader cases

Unicorn 2.1.4 executed the original MIPS selection and image-reading code. The harness simulated storage and file I/O, USB initialization, timing and console output. It stopped before kernel execution. It used the same reference kernel for every good candidate.

| Simulated input | Result |
| --- | --- |
| Internal primary and USB image both valid | Internal NK, no USB search |
| Primary missing | Internal NA |
| Bad primary header and second image truncated | Internal NB |
| Primary record checksum error | Internal NA |
| Three internal names absent | USB kernel |
| Internal mount failed and first USB slot empty | Kernel from the second simulated slot |
| No usable image, only an LGU filename on USB | Four logical USB slots probed, no image loaded |

All six successful loads matched the entry point and every byte of the region decoded by the [independent CE reader](../rom/nkbin.py). The missing-image case returned failure. The harness did not exercise a physical USB port, boot ROM or flash controller.

### Eleven Windows CE boots

QEMU 11.1.4 started the reference kernel directly. Each run used a fresh snapshot of a synthetic four-volume disk with 6,773 stock files before the stated fault. The three other volumes started empty. The [simulated MICOM](../tests/appmain.py) acknowledged messages. All but two runs used a read-only 4 GiB FAT32 USB image holding only the 9.1.3 package. It was inserted 15–18 guest seconds after sampling began. No desktop flag, maintenance helper, replacement program or update confirmation was used.

| Starting condition | Boots | Result over at least 120 guest seconds |
| --- | ---: | --- |
| Intact system, with and without USB | 2 | Both reached LG home and responded to Settings → Home. The USB run reported equal versions. |
| Updater absent, empty, or present only under its saved name | 3 | Launcher error, no manager heartbeat and a black screen. |
| MicomManager absent or empty | 2 | The updater logged 120 failed launch attempts in each original run and 119 in each repeat. All four runs had a black display with no package detection, version comparison or manager heartbeat. |
| AppMain absent, empty, or intact only as `AppMain.lg` | 3 | The updater saw the package and declined the same version. The manager heartbeat continued. The screen stayed black. |
| Intact files, startup notification withheld, no USB | 1 | The simulated peer still acknowledged messages. The manager heartbeat continued and the screen stayed black. |

Each failed run had 120 black frame samples. Four of the nine failed runs still had a heartbeat in every 20-sample window. The two controls also had a heartbeat. Launcher errors were `0x02` for a missing file and `0x570` for a zero-byte file where reported by ULC or MicomManager. A separate earlier test of a 100-byte AppMain returned `0xC1`. The observation window measures these runs only. It gives no probability of failure on a vehicle.

For comparison runs use only synthetic disks and the [stock boot helpers](../firmware/tests/stock_boot.py). The study changed one starting condition per snapshot. The saved-name cases model the file state between two renames. They do not model a torn write. The simulated peer sent its normal startup notification two guest seconds after detecting a request, except in the withheld case. Each sample followed a wait of 1,024 guest clock ticks. A black frame required every pixel to be zero. The controls matched LG screen hashes below the clock and passed touch checks in both directions. The heartbeat flag was reset after every 20 samples.

The loader and CE checks were separate one-off investigations. The [lab board starts at the kernel](emulation.md#what-the-machine-models). The MICOM peer does not cut power. No end-to-end physical reboot, flash interruption or vehicle repair was tested.

### Settings recovery and standby

**A standby clock is different from a completely black display.** [Renault, F.14](https://www.user-manual.renault.com/sites/renault/files/Media-Nav-Evolution-NX1196_FRA.pdf#page=18) describes a short press to toggle standby. This check is for normal operation outside an update.

In a separate series, QEMU ran the same LG software without USB. Each test used a fresh disk copy and simulated MICOM. The initial settings records came from LG itself. The test compared both files byte for byte in [disk snapshots](../firmware/tests/preferences.py). Two initial home-screen checks timed out on a visible clock. The follow-up cases below include observations before and after the [simulated standby key](../firmware/tests/tuner.py).

| Initial manager settings on Storage Card2 | Observed result |
| --- | --- |
| Both files missing | LG opened Home and wrote two identical 2,560-byte records. |
| Two valid records, or only a valid primary | Home responded. With only a primary, the backup was still absent at the checkpoint. |
| Only a valid backup | LG recreated the primary. A separate control used a backup saved in standby. Both resulting files matched that record exactly and the clock appeared, confirming that the saved state survived. |
| Empty primary with an intact backup, or two empty files | Both cases logged a checksum error, showed the clock and wrote the same new record to both files. The intact backup was overwritten. In repeat runs a simulated short press brought up Home, and Settings → Home worked. |
| Dashboard missing, both settings files initially absent | LG created both settings files. The frames before and after a simulated short press were entirely black. |

These are simulated starting states. The tests did not interrupt a physical write. A clock can indicate standby for many reasons and cannot diagnose damaged settings by itself.

### Check the reference

Use [the offline image inspection command](emulation.md#check-the-input-first) on a private, authorised copy. The earlier launcher example in that guide used a different kernel. Match the complete SHA-256 before comparing results.

| Reference input | SHA-256 |
| --- | --- |
| `upgrade.lgu` | `090ffaef5c4047a1bcd6c9a0114c4e8569e63513a11088c532c5b0f609aeb568` |
| `booter_standalone.bin` | `b499fd2f5de5e93611d106677be2b13fbe2961a8f2bb1aa5b4d12818bd844968` |
| `NK.bin` | `f313bd6763f63a59ed7e7ba536e6bd940b220b94018833c76fe616121ebf1f5f` |
| `UpgradeManager.exe` | `9e0c1ffa80e4f5b413185a8ad2175e34f93f4e170240ec6051e5817b4b3abbdb` |

See the [matching manager, dashboard and controller hashes](micom.md#where-the-evidence-is). For local verification, the following addresses identify the relevant functions in these builds. Static analysis covers selected paths, with incomplete coverage of indirect calls and exceptions.

| Component | Evidence locations |
| --- | --- |
| Loader mapped at `0x9fc00000` | Default selection `0x9fc055c0`, internal and USB dispatch `0x9fc01270`, image validation `0x9fc03004` and `0x9fc02e88` |
| Windows CE | Boot argument to registry `0x80107dc0`, ULC launcher reference to the updater at module address `0x11c30` |
| UpgradeManager | Startup `0x13be4`, retry handler `0x1513c`, package selection `0x18bfc`, preparation `0x16ba0`, extraction `0x1abd4`, component changes `0x187dc`, NOR writer `0x1b628`, post-processing `0x162d8`, file transfer `0x194ac` |
| Storage maintenance | Counter read `0x14dd8`, scan `0x183a8`, data copies `0x19758` and `0x19990`, format and retry `0x1b838` in UpgradeManager |
| MicomManager | Startup `0x22eb8`, power events `0x24c64`, update state `0x26d20`, shutdown `0x268ac`, programming `0x26764`, heartbeat `0x19140`, counter save `0x1f954`, settings save `0x35e1c` and load `0x373cc` |
| Manager storage | NOR vehicle type `0x36564` called from startup, diagnostic table save `0x22040` and load `0x20104`, navigation user data `0x1f5d0` |
| MICOM | Counter `0x1a9a9`, indirect call `0x1a9dd`, power sequence `0x1ed4f` |

## If an official update stops

During an update, leave the system switched on, keep the USB stick connected and avoid further input. An automatic restart can be part of the procedure. Wait for the radio screen. After an actual interruption, [Renault NX 1196-7, F.79](https://www.user-manual.renault.com/sites/renault/files/Media-Nav-Evolution-NX1196_FRA.pdf#page=83) describes starting the official process again. Restart it only if the normal interface offers the applicable update.

If the interface or update is unavailable or the state is unclear, stop further attempts and [contact Renault](https://www.renault.fr/contactez-nous.html). Preserve any existing access. Avoid repeated resets, file deletion and in-place storage repair. Keep diagnostic logs, device identifiers, backups and security codes private.

## What would establish recovery

The [temporary preview tests](firmware/build.md#test-the-temporary-preview) check a return to the still-running LG session and a cold boot with LG startup files preserved. They do not restore a damaged unit.

For confidence in a specific unit, identify its board and installed loader and [verify external backup and recovery without LG](backup.md#recovery-when-lg-does-not-start). Keep power-interruption testing off the vehicle.
