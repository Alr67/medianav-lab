# What the 9.1.3 Update can break and what comes back

**Keep both ZIPs off a working vehicle. Do not run the alpha Restore tool after an interrupted installation.** In a simulated fault, one recovery attempt made part of a readable Windows CE file inaccessible and still reported success. A separate failure during either installation or restoration leaves the LG startup name missing.

This study records the released alpha and the earlier `Try.exe` preview. The [current local pair](firmware/build.md#test-the-temporary-preview) runs directly from virtual USB. `Update.exe` keeps LG running. `RestoreLG.exe` can close its matching preview and check files. Neither can repair an existing installation. See [offline restore](backup.md#restore-a-copy-in-the-lab) to verify a backup using ordinary files.

The decision for a unit with no backup and no demonstrated way in without LG is **no vehicle test**. For an existing incident, preserve any working access and [check whether a Renault update is in progress](recovery.md#if-an-official-update-stops). Avoid another install, a forced restart, deleting duplicate files or repairing the volume in place.

[Identify a ZIP](#identify-the-code-first) · [Installation failures](#installation-and-the-next-boot) · [Restore decisions](#what-restore-actually-accepts) · [Side effects](#what-an-installed-dashboard-can-change) · [Simulated interruptions](#power-loss-during-file-changes) · [Temporary preview](#temporary-preview) · [Before a vehicle trial](#reference-builds-and-remaining-decisions)

## What the current tools leave on disk

`Update.exe` starts a temporary preview and leaves LG selected at startup. `RestoreLG.exe` requests a stop and checks the stock files. A confirmed stop, a responsive interface and a consistent filesystem are three separate observations. These programs can give evidence for the first one. They cannot certify the other two.

The [emulator checks](firmware/build.md#what-happens-on-failure) captured seven disks at process creation, confirmation, the second file check, active display, the RestoreLG stop request, acknowledgement before the file report and display of the result. Each disk supplied its own kernel and started twice through LG, once with the stick and once without it. All 14 boots responded to Settings and Radio taps and sent fresh manager messages. The first volume and partition table were unchanged, with no writes there in the trace. An additional eight interruptions during file reads or while waiting for a stop passed 16 cold boots. None of these trials simulates an electrical failure inside a flash chip.

The lab also opened the new tools on a desktop without a running LG dashboard on the 62 simulated disks changed by the old Restore. Neither tool changed any of those disks. Both detected the five unreadable kernels and seven sets of leftover files. Of the 50 disks that matched all five file checks, **16 still had a filesystem finding**. Lost clusters and an orphaned long name escaped the file checks.

A separate replay gave the [reference loader](recovery.md#seven-loader-cases) only the bytes read from the ten disks with partial FAT entries. All ten kernels loaded before the old Restore. With no other kernel available, the five truncated copies failed afterwards, even though a separate kernel had allowed LG to display normally. This check used a simulated file service and stopped before running the kernel.

LG can save settings while the preview is running. An interrupted save can change the stored station or leave the clock on screen after restart. In 85 simulated cuts after consecutive sector writes, all 85 boots reached a responsive LG screen, sometimes after leaving standby. Five settings volumes still had directory entries pointing to free clusters after a second boot. The two FAT copies agreed. Four cases affected access to the Bluetooth database and one affected the settings backup. A control without the preview showed the same sequence of sector addresses. Keep an independent [backup and recovery plan](backup.md#recovery-when-lg-does-not-start).

In a [separate timing experiment](firmware/build.md#what-happens-on-failure), the stop and five file checks succeeded while reversing during startup. The camera and Home appeared. A Radio tap then left a static screen without a new manager heartbeat. Both cold starts succeeded. The lab also saw a missed heartbeat with neither program on the stick and no reverse. A later successful boot cannot restore access to a missed control or warning during the original session.

## When recovery itself can damage Windows CE

The published alpha never needs to open the kernel for writing to cause this failure. A FAT allocation chain tells Windows CE which blocks belong to a file. In the affected image, a newly staged file had the right length and contents, but its chain continued past the listed end into storage used by `NK.bin`. Ordinary reads stopped at the declared length. Deleting the staged file freed the shared part of the chain too.

The test used **a hypothetical partial sector write** on the simulated volume described [below](#what-happened-on-the-simulated-disks). A partly written end-of-chain marker became a link to another allocated cluster. Before running Restore, the lab could read the full 16,046,679-byte kernel and verify it against the reference. The staged dashboard also matched the release. The original LG application was already in place.

### Results and controls

The lab selected the final allocation entry of each of the five files staged by the installer. It tested both FAT copies separately, using the corresponding write in the original trace. These ten tests form a **separate series** from the 198 cases in the next section.

| Simulated input | Recovery message | File and allocation checks afterwards |
| --- | --- | --- |
| Partial marker in the first FAT for each of the five files | Five successes | In all five, both tables now marked 3,666 of the kernel's 3,918 clusters free. Full readback failed. |
| Corresponding partial marker in the second FAT | Five successes | Both FATs agreed afterwards. The full kernel matched and the volume passed the read-only check. This result is specific to these images and this driver. |

For the staged dashboard case, a separate reader decoded the partition and FAT32 parameters, followed both chains and predicted their exact overlap before another CE run. The volume had two tables with mirroring enabled. The dashboard should have occupied 139 clusters. Its chain in the first table contained 3,805. The 3,666 shared clusters were **exactly** the ones subsequently marked free in both tables. Replaying all 65 captured sector writes matched the resulting first partition and MBR byte for byte. Only directory and allocation metadata changed. The raw kernel bytes at their old locations still matched, but further writes could reuse that space. `fsck.fat -n` found a free cluster in the kernel chain. A separate file read was incomplete and the [CE image reader](../rom/nkbin.py) rejected it.

| Control on disposable copies | Result |
| --- | --- |
| Same damaged image, wait on the lab desktop or decline the prompt | No SD writes in either case. The cross-link remained and the kernel still read back in full. |
| Same input with the complete end marker, or a partial marker pointing at unused space | Restore succeeded. Both FATs agreed and the kernel still matched. |
| Ordinary CE file deletion on volumes holding only inert fixtures | Without overlap the other file stayed intact, with a stale free-space count. With 48 and 108 shared clusters, exactly those clusters were freed in both tables. Moving the overlap while keeping file sizes constant changed the first loss from 48 to 101 clusters as predicted. This last control tested the mechanism independently of any power-loss model. No project installer or radio files were present on these test volumes. |
| Repeat Restore after the kernel chain was broken | Refusal and no disk change. The file was still incomplete. |
| Start the damaged image with the reference kernel supplied independently by QEMU | Home → Settings → Home → Radio and the manager heartbeat all passed. **The screen check missed the damage.** |
| Replace the entire virtual disk from the protected external master | The 4 GiB comparison, SHA-256, FAT check and kernel file readback passed. QEMU used the kernel decoded from this restored copy. The same touch checks passed. |

All of this concerns a logical test volume. The hardware might complete or lose whole sectors, cache or reorder them, or fail in other ways. The observation establishes a consequence **if** the injected state occurs. There is no measured likelihood, hardware boot verdict or proof of recovery on a physical radio. The lab already had external disk access. Matching FAT copies **after** a cleanup can conceal an identical error in both.

**Preserve before any repair.** Interrupted staging, unknown completion, inconsistent tables, invalid or shared chains and an uncertain backup all rule out trying this tool on the unit. Have the original preserved offline and the whole filesystem checked without repair. Recheck the original files, full kernel readback, both tables, chain lengths and ownership after a proposed recovery on a spare. These are detection measures. They cannot make a potentially destructive cleanup safe.

## What the recovery message tells you

The lab supplied independent access to the matching **alpha Restore** in 198 scenarios. These include incomplete installs, a completed install, interrupted cleanup and deliberately damaged copies. The table counts file checks **before and after** that intervention. A working system can reject an unnecessary repair.

| Message | Cases | Original LG already active | Original LG active afterwards | LG regained its active name | Seven names back to baseline and no FAT warning |
| --- | ---: | ---: | ---: | ---: | ---: |
| Restored | 45 | 38 | 45 | 7 | 29 |
| Failed | 16 | 8 | 12 | 4 | 0 |
| Refused | 137 | 127 | 127 | 0 | 1 |
| Total | 198 | 173 | 184 | 11 | 30 |

“Active” here means the original reference bytes were readable under the expected startup name. Of the 25 inputs without that file in place, **11 regained it and 14 did not**. Four of the 11 reported failure after returning LG because a supporting file had changed. The single clean refusal was an already completed restoration. Sixteen success messages coincided with filesystem warnings, including ten trials starting from the same earlier lost allocation. These are selected examples and controls. The counts give no estimate of the odds on a car.

### What appeared on the next normal start

The lab rebuilt the 198 inputs and repeated the independent Restore attempts. It checked the messages, file classifications and filesystem results against the initial records. Recognised files had to match a reference SHA-256 digest. For unrecognised data the lab compared the recorded length and classification only. It then tested normal startup on the input and output states. These trials used the original LG launch chain, no helper or USB stick, and a separately supplied CE kernel. Each boot used a fresh snapshot. Boot-time writes did not become part of the manual recovery input.

| Before manual intervention | After the attempt | Cases |
| --- | --- | ---: |
| LG responded to touch | LG still responded | 173 |
| Alpha window and display output | LG responded | 8 |
| Black screen | LG responded | 3 |
| Alpha window and display output | Alpha window and output remained | 7 |
| Black screen | Black screen remained | 7 |

The LG check required Home → Settings → Home → Radio and a manager heartbeat. The other inputs were sampled 20 times about a guest second apart, with a separate heartbeat check. The seven persistent black screens comprise three missing files and four files of unexpected contents or length. Alpha output records a window-ready message and nonblack pixels. It does not certify working controls. Five starts with the alpha window also logged a projection failure.

The [omission study](#missing-writes-are-a-separate-hypothesis) identified 24 cases where the original names were lost or only the alpha name survived. Six were in the 198 above. The other 18 omitted the same early restoration write and stopped at different later positions. All 18 produced refusal, no recovery writes and twenty black samples. This completes the checks for that particular set of 24 directory outcomes.

There were **268 normal guest starts for 216 inputs**. For 52 inputs the recovery attempt wrote to disk, so the lab booted the before and after images separately. The other 164 attempts had no recorded SD write and matching images over the MBR and first partition. One boot of that unchanged state represents both columns. The ten partial-FAT tests above are outside this table. An externally supplied kernel can mask damage to the stored kernel.

## Identify the code first

The ZIP names have been reused. These results apply to the following builds only.

| What the archive contains | What it can change | Recovery boundary |
| --- | --- | --- |
| [Alpha Update](https://github.com/guilhem/medianav-firmware/releases/tag/v0.1.0-alpha.1) with `Install.exe` and `Restore.exe` | Replaces the program that owns the LG screen at boot. The installed dashboard can operate services and save settings. | Manual, conditional file recovery. No verified automatic fallback. |
| Alpha Full | Same two programs, plus a prepared system tree with the replacement already in place. | Copying the tree wholesale would bypass the installer's checks and could overwrite unrelated files. The LG executable in Full is a reference copy. |
| Earlier unpublished Update with `Try.exe` | Stages a temporary executable and displays an extra window. LG remains the boot target. | The supervisor can return focus to a running LG. It cannot repair LG. |
| Earlier unpublished Full | Same preview, an intact reference system tree and a separate active dashboard and driver under `Lab/`. | Use only as an emulator fixture. Overlaying the lab payload invalidates the preview conclusions. |

Neither project archive is a Renault update. The [normal USB workflow](https://renault-mapupdate.naviextras.com/guide.xhtml) uses the screen. In [stock boot tests](recovery.md), a valid kernel, a manager heartbeat and an intact LG program under the saved name all coexisted with a black screen. With a readable version file the updater declined a same-version package. Both alpha tools check for an existing AppMain window and refuse if they find it.

### What counts as recovery

1. **Can the unit start on its own?** Require the original LG interface, a working touch transition and the expected services. A saved file under a different name cannot meet this test.
2. **If it cannot, can we recover without the failed interface?** Require demonstrated access, a way to restore verified originals and a way to repeat recovery after an interruption. Every manual result below assumes the lab supplied this access.
3. **What was lost?** Check volume integrity, original files, saved settings and fitted functions separately. A working screen or a success message can hide damage. An already sent command or phone action may be irreversible.

## Published alpha

The [tagged setup code](https://github.com/guilhem/medianav-firmware/blob/64a492c0beb319da60ffac3401b07b861a272978/platform/wince/setup.c) directly targets seven names under `\Storage Card\System`. They are `AppMain.exe` (active), `AppMain.lg` (saved LG), `AppMain.mnnew` (staged dashboard), `aausb.dll`, `gal-root.pem`, `unit.pem` and `unit.key`. The two moves that change the active name are separate operations. Both directions have a gap. The saved name lives on the same filesystem.

### Installation and the next boot

The recovery column describes what the code can do in the lab. File moves and cleanup assume valid, independent allocation chains. The alpha tools do not establish this condition.

| Failure or interruption | Effect | Can it roll back? |
| --- | --- | --- |
| Wrong build or unit, damaged download, unrelated Full tree or mixed recovery tools | The filename and displayed version do not identify a build or a board. Code from an unverified archive has unknown effects. | Stop before execution. Only the matching tool and input files are covered. |
| Setup lock unavailable, AppMain window present, base mismatch, occupied destination, declined prompt or interruption before project writes | Normal rejection or cancellation leaves setup files alone. Existing faults can remain. | No project file rollback needed. Starting CE itself may change other data. |
| A service starts or a file changes while setup is open | The window test can miss a starting or stalled process. Setup checks five reference hashes initially. The manager, Blue and kernel checks do not repeat after confirmation. | No isolation from concurrent changes. A successful file move cannot establish compatibility. |
| No space, read-only media, lost source, failed create, short write, failed flush, close or readback | Before the first move LG normally remains active. Setup attempts cleanup. A partially written file, a failed delete or an interrupted cleanup can block a new attempt. | LG may need no repair. Complete staged data can permit cleanup. A partial staged dashboard can make both tools refuse. Unknown files require preservation. |
| Power lost after staging, before the first move | LG keeps its name. The dashboard and some or all supporting files can be present. | Restore can attempt cleanup when the staged dashboard matches. Unknown data can survive. A cross-link can make this cleanup [damage Windows CE](#when-recovery-itself-can-damage-windows-ce) even though LG was already active. |
| First move fails with no effect | LG stays active. Cleanup can succeed or leave debris. | No LG move required. If cleanup leaves only supporting files, neither tool will necessarily resume. |
| Power lost after LG moves to the saved name, before the dashboard moves into place | No active file. Normal startup produced a black screen. | No automatic rescue observed. A matching Restore recovered this gap when started separately with the saved LG intact. |
| Second move fails | Setup attempts one move back and ignores its return value. A second failure can leave no active file, even after cleanup. | Conditional on access and an intact saved original. A restart alone cannot change the name. |
| Final verification fails after both moves | Setup can report failure with the replacement already active. | An exact replacement can be moved back out of the way. A damaged or different replacement can make Restore refuse even with a valid saved LG. |
| Lost, stale, reordered or torn directory, allocation or file data | Possible missing names, cross-linked names, partial contents, orphaned space or inconsistent allocation tables. Some states boot normally. | No general recovery in either program. Preserve the medium. Removing a duplicate name could free blocks used by another file. |
| Replacement crashes, hangs, starts too slowly, lacks a dependency or exits | A blank, stalled or incomplete screen can coexist with manager activity. The replacement persists at next boot. | Quitting does not restore LG. A running AppMain window can also block Restore. There is no verified independent launch route on this unit. |

The installer has no observed direct write to the partition table, kernel, bootloader or MICOM firmware. This does not exclude [indirect damage to the kernel file](#when-recovery-itself-can-damage-windows-ce), flash failure, a driver fault or [LG's own startup and shutdown writes](recovery.md#hardware-boundaries).

### What Restore actually accepts

Restore requires its lock, no detected AppMain window, the expected version file and confirmation. A read failure can cause refusal. In the table, **alpha** means the exact dashboard for this Restore. **Other** includes a truncated file and a different build. The table assumes reliable reads and ordinary, independent files.

| Active | Saved LG | Staged | Result if Restore can start |
| --- | --- | --- | --- |
| LG | Absent | Absent | Refuses. Normal if already clean. Supporting files alone can remain stranded. |
| LG | Absent | Alpha | Can resume cleanup. |
| LG | Absent | Other | Refuses. Install also refuses. |
| Absent | LG | Any | Attempts to put LG back. An unknown staged file can then block complete cleanup. |
| Alpha | LG | Absent | Attempts to move alpha aside and put LG back. |
| Alpha | LG | Occupied | The first move fails. Alpha remains active. |
| Other | LG | Any | Refuses despite the saved original. |
| LG | LG | Any | Refuses. Check for shared clusters before interpreting apparent duplicates. |
| Any other combination | | | Refuses. Restore contains expected hashes, with no embedded LG replacement. |

During restoration, losing power after moving alpha aside can leave the same black-screen gap. A failed LG move triggers one attempt to return alpha, which can also fail. Once LG is back, Restore checks its hash, removes matching auxiliaries and tries to remove the staged dashboard last. A failed cleanup can retain that dashboard for a retry. If both saved and staged names are already gone, another Restore refuses. A failed check after the LG move may therefore mean a working LG with residual data. A successful check says nothing about unrelated files, the second volume or a future boot.

### What an installed dashboard can change

These are capabilities of the installed alpha. Activation depends on the fitted equipment, configuration, phone and user actions. No physical peripheral was exercised.

| Function at risk | What the code can do | What remains after file recovery |
| --- | --- | --- |
| [Dashboard preferences](https://github.com/guilhem/medianav-firmware/blob/64a492c0beb319da60ffac3401b07b861a272978/platform/wince/preferences_wince.c) | Writes alternating records under `\Storage Card2\MediaNavFirmware`. A partial record or an unrelated file at a reserved path can be replaced. | Both `prefs.a` and `prefs.b` survived a successful Restore in CE. A later installation can read them again. |
| [Radio and audio](https://github.com/guilhem/medianav-firmware/blob/64a492c0beb319da60ffac3401b07b861a272978/platform/wince/micom_radio.c) | Can change source, stations, presets, level, mute, tone, balance, fader and radio options through MicomManager. | Restore has no snapshot of the earlier values. Settings that persist need a separate record to reconstruct them. |
| [Bluetooth and calls](https://github.com/guilhem/medianav-firmware/blob/64a492c0beb319da60ffac3401b07b861a272978/platform/wince/blue_service.c) | Can enable discovery, pair, reconnect, control media, answer, reject or end a call and change voice routing. Cleanup can be interrupted. | Check both endpoints. Pairings and call history can outlive the session. A completed call action cannot be undone. |
| [USB, projection and media](https://github.com/guilhem/medianav-firmware/blob/64a492c0beb319da60ffac3401b07b861a272978/platform/wince/projection_wince.c) | Can copy and register a driver, take over the controller, reset a port, use DMA, scan media, send touch and microphone data and start playback. | The recovery tool neither restores controller state nor stops other players, removes temporary driver state or reverses phone actions. USB availability for recovery is itself uncertain. |
| [Screen, vehicle information and controls](https://github.com/guilhem/medianav-firmware/blob/64a492c0beb319da60ffac3401b07b861a272978/platform/wince/main.c) | Can obscure the stock UI, navigation, camera, alerts or controls. Stale data, focus loss and service contention are possible. | Verify each fitted function separately. A missed warning or lost camera view cannot be recovered afterwards. No direct engine, braking or CAN command was identified in the reviewed paths. |

The public test receiver identity is shared. Treat a private image or identity as sensitive. File deletion gives no assurance that old bytes were erased. No settings, credentials or user data from the vehicle were collected.

### Effects without a tap

The following paths are present in the published source. Which ones run depends on the services and attached devices.

* **Startup.** The installed application reads preferences, checks camera and audio state, creates the foreground window, starts projection workers and can announce readiness to the manager. A window-ready message precedes some of those steps. A timer or thread creation failure can still close the application.
* **USB.** After successful initialization, the [accessory code](https://github.com/guilhem/medianav-firmware/blob/64a492c0beb319da60ffac3401b07b861a272978/platform/wince/accessory_wince.c#L44-L75) tries to create `\Temp\aa`, copy and register its driver and open the device. Port monitoring and starting a phone connection are separate steps. An existing temporary directory blocks that creation path. A newly mounted stick can also start a [media scan](https://github.com/guilhem/medianav-firmware/blob/64a492c0beb319da60ffac3401b07b861a272978/platform/wince/local_audio.c#L334-L352).
* **Audio and phone events.** The Bluetooth service integration can follow a source change, request a reconnect after abnormal loss or change hands-free routing during a call. Disconnecting a projected phone can trigger a request for FM when the manager reports source 9, the radio is awake and no other action is pending. A queued request does not prove that the manager applied or saved it.
* **Closing.** Normal exit tries to release the driver, end discovery, save changed preferences and stop media activity. Projection and media scan shutdown contain waits without a timeout. An unresponsive worker can therefore delay exit indefinitely. The dashboard closes its handle to an external player without explicitly terminating that player. An interrupted exit cannot be relied on to finish cleanup.

## What happened on the simulated disks

The lab used the [9.1.3 reference](recovery.md#check-the-reference), Windows CE, QEMU 11.1.4 and a disposable four-volume 4 GiB image. The first volume had 6,773 stock files, FAT32, 4 KiB clusters and 512-byte sectors. QEMU starts at the kernel. Normal boots used the original LG launch chain with a simulated MICOM. For manual recovery **the test harness supplied a CE desktop in a separate guest**. It ran the release binaries on a virtual stick. None of these checks establishes how to enter maintenance on a vehicle.

### Direct checks with the release binaries

**Could the stick alone start recovery?** Three additional normal boots used a virtual stick containing only the two unmodified alpha executables under their release names, with no lab desktop or helper. In one run the stick arrived while LG Home was working. In two runs the active file was missing at installation position 1,303, with the stick present at boot or inserted once the screen was black. Each time the updater detected USB and logged the absence of `upgrade.lgu`. No project confirmation, staging or result appeared during 20 samples roughly a guest second apart. LG Radio responded in the working case. Both other runs stayed black. The MBR and first partition were unchanged in all three. This gives no demonstrated USB rescue for those cases.

| Test | Result |
| --- | --- |
| Start Restore with the installed dashboard still running | Refused without a confirmation prompt. There was no observed write to the MBR or first volume in this check. |
| Use the installed dashboard's Quit button | The last Settings frame remained after exit and a tap. The next boot launched alpha again. |
| Change theme, hour format and display offset, then run Restore independently | Both valid preference records survived byte for byte. The seven system names returned to the expected state, the read-only FAT check passed and a new guest completed Home → Settings → Home. |
| Detach the source USB during the install prompt before accepting, or at the start of staging | Both trials produced a CE application exception. Each left an empty staged dashboard. On the first image both tools refused when launched again. LG still passed the cold touch test. |
| Detach the USB during the Restore prompt before accepting | Restore completed in this one run. That result cannot establish that CE has already read everything it needs in another run. |

### Power loss during file changes

The lab recorded each successful 512-byte write and its address during a normal installation, then during restoration of that installation. Replaying all writes matched the captured MBR and first partition byte for byte in each direction. All recorded addresses were in the first partition. The control image passed `fsck.fat -n` before installation. Immediately after installation the free-cluster summary was stale. Uninterrupted restoration cleared that warning.

**Even uninterrupted recovery left traces.** After restoring that control, both allocation tables matched the original and the 148 added clusters were free. All 597,044 payload bytes were still present in free space, including the public test identity. Twelve deleted directory entries also remained. These are reusable blocks, distinct from the *orphaned* allocations below, which still count as occupied. No sanitisation or physical flash behaviour was tested.

For each interruption, replay stopped after the numbered write. The ordered model preserves earlier writes completely and discards all later writes. The numbers below identify positions in these traces only.

| Trace | Writes replayed individually | Positions where the two FAT copies disagree | Position with no active file | Manual Restore trials |
| --- | ---: | ---: | ---: | ---: |
| Install | 1,305 | 41 | 1,303 | 132 |
| Restore | 22 | 6 | 2 | 22 |

For installation, the lab grouped consecutive positions by the entire System directory, both allocation tables, and data through the last allocated cluster or listed file extent. A separate check verified contiguous allocation within the tracked chains on this layout. Of the 1,173 positions grouped with an earlier one, five rewrote identical bytes. The other 1,168 wrote beyond the listed lengths into clusters still free in both tables. One representative per group was tried in CE. This grouping assumes Restore sees the same files. Unallocated bytes can differ. All 22 restoration positions received a separate trial, including the final completed state. Two pilot trials at positions 5 and 18 are counted once in that total.

| Starting trace | Message from a separately launched Restore | Actual result on the first volume |
| --- | --- | --- |
| Install, 132 representatives | 107 refusals | LG retained its active name. Includes partial staging and a pair of linked LG names. A refusal alone does not mean a black screen. |
| | 9 failures | Eight retained LG with other damage or residue. One retained alpha with shared clusters. |
| | 16 successes | Fifteen had the LG file and no FAT warning. One left an orphaned long filename. |
| Restore, 22 positions | 6 refusals | Five had FAT warnings. The final state was already clean by the checks used. |
| | 1 failure | Alpha stayed active with a cross-linked staged copy. |
| | 15 successes | Eleven had the LG file and no FAT warning. Four retained allocated clusters without a file. |

The trial checks used the seven tracked names and their contents, both FATs and read-only `fsck.fat -n`. A stale count, a cross-linked file and a lost allocation have different consequences. The counts measure tested states, never likelihood. The [separate boot series](#what-appeared-on-the-next-normal-start) covers each representative, including cases with a refusal or a failure.

| Cut | Normal start or file state | Recovery result |
| --- | --- | --- |
| Install 1,302 or Restore 3 | Active LG and its saved name shared the same blocks. | Refusal. Apparent duplicate protection can mask filesystem damage. |
| Install 1,303 or Restore 2 | The active name was missing. Both normal boots produced 20 black samples about a guest second apart while the manager still signalled activity. | In a separate maintenance session Restore put LG back. Both disks passed the FAT check and then Home → Settings → Home. |
| Install 1,304 or Restore 1 | Alpha and its staged name shared blocks. | Failure. The staged destination was occupied. |
| Install 1,276 | A long filename fragment for `gal-root.pem` survived. | Reported success. The orphaned name remained and the cold touch check passed. |
| Restore 5, 8, 12 or 15 | The directory entry had gone before its allocation was released. | Reported success on retry with 4,096 bytes still allocated in each of the first three cases and 24,576 bytes in the last. The first case passed the cold touch check. |
| Restore 18–21 | The staged name had disappeared. Allocation cleanup was incomplete. | Refusal. At 18, 569,344 bytes were orphaned and the cold touch check still passed. |

**A further interruption during recovery matters.** After each of the two black-screen gaps, a separate Restore wrote 20 sectors. After each of those writes the MBR and first volume matched the corresponding state after writes 3–22 of ordinary restoration. The same interruption hazards therefore apply during recovery from either gap.

The retry from Restore position 5 took 15 writes. At each position the lab retained that much of the retry, then started Restore again. Ten attempts reported success and five refused. All 15 images retained the active LG file and still failed the read-only FAT check. Repeating the recovery program never reclaimed the first orphaned cluster.

### Missing writes are a separate hypothesis

The lab also constructed hypothetical images by leaving out a write while keeping later writes from the same trace. A real device might behave differently or stop much earlier. This tests the recovery tool against damaged inputs. It does not show that a flash controller actually lost or reordered a write.

| Hypothetical loss | Observed on selected CE images |
| --- | --- |
| One sector of the dashboard data lost, original saved LG intact | The replacement kept its expected length but had different bytes. Restore refused. |
| One sector lost from each supporting file in separate cases | Restore returned the LG file, preserved the unknown contents and reported failure. |
| Saved LG directory entry lost while the new application survives | Restore refused. It cannot reconstruct the original from a hash. |
| New application name lost with the saved name intact and the staged name already removed | Restore reported success. The dashboard's 139 clusters remained allocated without a file. |
| Restoration write 3 lost while subsequent writes including removal of the saved name survive | Both names were absent. All 20 normal boot samples were black with a heartbeat. Restore refused even from the lab desktop. |

For the last case the host replaced the entire disposable target from its protected pre-installation master. A full 4 GiB comparison and SHA-256 matched, the system FAT check passed, and a cold guest completed Home → Settings → Home. **The host already had raw access to both image files.** The clean synthetic master contained no owner's data. This establishes neither full coverage of a physical radio nor a way to restore one from USB. The [separate backup study](backup.md#what-the-disk-experiment-proved) includes saved settings and markers on other volumes.

The omission study checked the final image with each single write omitted in turn. It also checked the **presence of short directory names only** for every combination of an ordered cut and one skipped write at or before that cut. Missing data or FAT writes can make files unreadable even when the names survive. In the first series, 23 selected omitted-write images went through CE Restore. The tool refused 14, failed on five and reported success on four. One of those four retained orphaned clusters. The [boot series](#what-appeared-on-the-next-normal-start) covers 18 additional omitted-write images separately.

### A partial sector can point into an unrelated file

Another hypothetical model split each changed System directory sector at each interior byte, keeping either the new prefix or the new suffix and the old remainder. It looked at the short entries, starting clusters and lengths of the three application names. Six ranges produced a combination of those classifications different from both endpoint states. Restore was tried on the first example in each range. Five attempts refused and one failed.

The following two inputs kept just the first 411 new bytes of one sector. Read-only allocation inspection and byte comparisons confirmed both overlaps.

| Sector in this trace | What the active name referred to |
| --- | --- |
| Install 1,304 | The last 1,200,640 bytes of the saved LG program followed by 3,584 bytes of cluster padding. |
| Restore 3 | 569,344 bytes from within the original LG font file `MSGOTHIC.AC3`. The font itself still matched the reference. |

Neither result means the installer deliberately edits a font. The name now refers to storage that another file needs. Restoring or deleting by filename alone can endanger that file. Arbitrary corruption, write order, controller behaviour and all possible hardware failures remain outside the model.

### What a partial allocation-table sector can change

The ordered traces contain 94 FAT writes, 65 System directory writes and 1,168 file-data writes. For each FAT write, the lab compared every split at the 511 internal byte boundaries in both directions. Each case kept the full earlier writes, the new prefix or suffix of the current sector and the old remainder. Later writes were discarded.

Of 96,068 split positions, 90,976 produced an endpoint sector and 3,136 combined old and new entries without introducing a new entry value. In 1,956 the split produced a value different from both endpoint values. In 294 of those, the affected entry was reachable from a staged file within its declared extent in that copy of the FAT and pointed at a cluster allocated in the original image. This is a structural check of one table at a time. Only ten of those inputs were used in the [paired CE tests](#results-and-controls). The 1,168 file-data writes all targeted space still free in both tables beyond the listed lengths at that instant. An earlier data write lost **while later writes survive** is covered separately by the [omission study](#missing-writes-are-a-separate-hypothesis).

### Reverse camera with the published dashboard

Nine additional normal starts used a simulated camera configuration, with no lab desktop, helper or USB stick. For seven inputs, the moving test pattern was present at all six samples in reverse. The two signal-loss controls showed a warning throughout reverse. The lab sampled the screen another 20 times, about one guest second apart, after leaving reverse.

| Initial state | After leaving reverse | Touch check |
| --- | --- | --- |
| LG with and without video, manually restored installation gap, restored LG with an orphaned allocation | LG Home | Radio opened. |
| Installed alpha with and without video | Alpha Home | Settings opened. |
| Missing active name, both names missing, or installed alpha closed through Quit | Dark screen with a camera warning in all 20 samples | Tapping the LG Radio position left the same warning. |

The manager signalled activity in every run. Camera output during reverse did not establish that the normal controls would return afterwards. No physical video input, vehicle movement or actual steering controls were involved.

## Temporary preview

These results cover the earlier `Try.exe` build only. Its launcher checks five original files twice. Its only explicit file destination is `\Temp\MediaNav-9499fd0cf6a94243.exe` for this build. The preview has no persistent startup entry, full dashboard preferences, Android Auto, Bluetooth listener or USB driver. The session can occupy the screen and consume input, memory and CPU. The physical storage behind `\Temp` is unknown.

| Situation | What returns and what can remain wrong |
| --- | --- |
| Wrong original files, old install markers, lock conflict, active preview or unavailable LG | Launch can be refused. There is no repair of a previous installation. The confirmation waits for a decision. Cancellation left LG responsive. |
| No space, partial copy, mismatched contents, write or verification error | The launcher will not start the mismatched file. Two attempts after a simulated short write produced two refusals and one staging attempt. A partial file can persist and block that build. Two normal launches reused one intact copy. Other builds can consume additional space. |
| Source USB disconnects | The packaged launcher was also started directly from a virtual stick by a test helper. Removal during confirmation or early staging triggered a CE exception. Removal after launch was tolerated once. LG Radio responded in all three trials, and each captured disk passed a cold touch test. |
| Guest stopped and RAM discarded before acceptance, during staging or while visible | A fresh guest started LG. At the first 16 KiB staging block and during an active session this worked with and without the virtual stick. Keeping the original boot files avoids the alpha rename gap. No physical power loss was tested. |
| Startup allocation fails, the preview exits or it stops painting | The tested individual failures left LG responsive with a healthy supervisor. The nominal paint limits are eight seconds initially and three seconds thereafter, subject to scheduling. |
| Supervisor ends while the UI still processes messages | The preview detected the lost supervisor and closed. Both the LG button and the Settings exit also returned to LG in normal tests. |
| UI stalls and supervisor is also stopped | **Automatic return failed.** After 11 guest seconds and attempts to exit and use Radio, the preview still covered LG. The manager heartbeat continued. A separate cold guest passed the LG touch check. |
| Screen redraws but touch input is ignored | Dropping preview touch events left the preview visible ten guest seconds after tapping exit. Drawing can continue with no usable touch input. A cold guest passed. |
| Supervisor delayed or launcher exits early | With a 14.5-second injected delay the launcher first reported refusal, then the preview appeared. A separate early launcher exit also left the preview able to start. Both could be closed in these runs. |
| Child termination fails | An injected failure to terminate a stalled child logged unconfirmed stop and unconfirmed LG return. Home and Radio were visible in this run. Child termination remained unproven. |
| Camera, phone, alerts, steering controls, standby or wake | A normal preview and a single stalled UI yielded to the simulated camera with a healthy supervisor. A simulated standby key showed the clock and wake showed Home. Actual camera priority, call visibility, physical sleep and wake remain unqualified. |
| LG itself stalls, exits, loses its window, or CE, display, input or power fails | The supervisor cannot repair or restart LG, reset hardware or guarantee that the foreground window responds. There is no independent vehicle recovery result. |

The original 14 scenarios passed. Extra tests used the packaged launcher, separate fault builds and controls. The combined stall used the lab’s stalled UI plus termination of the supervisor. Delays, dropped input, failed graphics allocation and unavailable termination were deliberate injections. They give no failure frequency for the shipped bytes.

**After leaving reverse**, the difference was visible even though the simulated camera pattern had appeared in all three trials. The check sampled the pattern six times in reverse and the display 20 times afterwards, at intervals of about one guest second.

| Same simulated camera input | After reverse ended | Tap on the LG Radio tile |
| --- | --- | --- |
| Helper without a preview | Home in all 20 samples | LG Radio |
| Packaged preview | Home in all 20 samples | LG Radio |
| Stalled preview and stopped supervisor | A dark camera screen with the warning remained in all 20 samples. | Same warning screen. A separate cold guest passed Home → Settings → Home. |

The standard scenarios and 17 additional checks, including controls, showed no traced SD writes to the MBR or first partition and no byte changes there. In the 17 checks the only observed SD writes were on the second volume. Fifteen second-volume images, including the helper control, were identical. The normal stock boot without the helper and the standby exercise differed. The harness changes boot conditions and timing. It cannot attribute all storage activity to the preview or guarantee a write-free radio.

## What the host model covers

The host compiled the tagged C setup logic with simulated Windows CE file and window calls, the five alpha payloads, reference files and BearSSL. These are logic tests. The model treats each successful move and delete as indivisible, keeps completed writes in order, and represents an interrupted write only at the tested block boundaries or one byte short. It has no disk cache, linked directory entries or physical controller. The CE tests above show where those assumptions matter.

| Enumeration | Result |
| --- | --- |
| 15,552 file configurations | Four choices each for active, saved and staged contents. Three choices each for the four supporting files and version file. Only one combination allowed Install with all other prerequisites satisfied. Restore refused 14,823, succeeded on 64, reported failure with LG active on 422 and failed with alpha active on 243. Some combinations require unrelated damage or a different build. |
| 57 installation and 7 restoration operations on the normal paths | Installation had five creates, 40 writes, five flushes, five write-handle closes and two moves. Restoration had two moves and five deletes. Interrupting installation immediately after 40 of the 57 operations left residue even after the modeled recovery attempts. In 35 cases the staged dashboard was incomplete. In five a supporting file was incomplete. |
| 825 fault sequences | Includes 518 initial scenarios and 307 further cuts during recovery. The initial cases include interruption before mutation or after each operation, single failures, pairs of failures on error paths, error followed by interruption, and one-byte-short writes with and without interruption. With a working independent launcher and a final fault-free attempt, all ended with LG at the active name. Only 607 ended clean across the seven names. The other 218 retained files. |
| 2,040 single transient errors at read-side calls | One failed open, read or close per normal-path position, 1,541 during installation and 499 during restoration. In 38 installation runs the final verification failed with alpha already active. Recovery was allowed to start independently with healthy reads. A permanently unreadable file is outside this test. |

The model also checked cancellation, lock contention, the AppMain window appearing at a guard check and changes to base files at confirmation. It does not exclude a race after the final check. The model's predicted file states were checked separately against the results. This checks internal consistency only. The counts from these different studies overlap and cannot be summed into a probability or used as a coverage percentage.

## Reference builds and remaining decisions

| Artifact | SHA-256 |
| --- | --- |
| Published Update ZIP | `68c87c385f1d523cfc938663ba05ddb1ee21a0f3b554ac6ccaee94afbc399d8a` |
| Published Full ZIP | `430b51a6afe7f0279d565d8c555ea8667fc7f0d863dc1f7a91ddf55bfd7488cb` |
| Release Install.exe | `213c618e11795bb8cae764256796bf758ef790dd960421736b836b4ec87856c3` |
| Release Restore.exe | `2ecb382d768139b870b28f3f2cd4c9a45c219eee0129071032966d8fa2c2014f` |
| Unpublished Update ZIP | `0040447d2a0d1dd9edae943376181badaae652680301d645e6ace101445cdc0b` |
| Unpublished Full ZIP | `6a21371d10ce2d482ef6ee9c06ad2cecf014a518ee10a1b13cce0bf960ff628e` |
| Unpublished Try.exe | `caa5d2057c4a885d7adaf53cb7e3e6b4623389b883ba8c3eda93755b930a3f7b` |

The lab used two local copies with different ZIP timestamps. A fresh download of the [published alpha](https://github.com/guilhem/medianav-firmware/releases/tag/v0.1.0-alpha.1) matched its release digests and manifest. Both Update entries and all 6,780 Full entries matched the lab copies in name, order and uncompressed bytes. Clearing only the modification times in both sets of ZIP headers in memory made the archives byte-identical. Both published programs matched the exact executables used in the tests.

The earlier preview launcher was rebuilt and matched the local packaged bytes. The packaging worktree was based on firmware `4829276` and lab `061dd5d` with local changes. Those commits alone cannot reproduce that preview. The original suite covered 14 cases. The other studies above used one-off audit programs. Write positions differ across layouts, directory ordering, builds and runs. The [current suite](firmware/build.md#test-the-temporary-preview) exercises the new file pair.

**Before reconsidering a vehicle trial**, require all of the following.

1. Identify the fitted board, loader, memory layout, original files, options and power conditions. Preserve and verify a [unit-specific backup](backup.md) of all affected domains.
2. Demonstrate independent access on a matching recoverable spare with its own backup. Show recovery after missing, damaged and nonresponsive applications, an unavailable updater, interrupted file moves and an interrupted recovery. Fail the trial if the proposed route itself depends on the failed screen or unavailable USB controller.
3. Qualify the exact candidate. Recheck storage, actual loss of power, low voltage, cold start, sleep and wake, responsiveness, calls, steering controls, sound, USB, navigation and camera entry **and exit** on the spare. The preview needs reliable cancellation of late launches and a demonstrated response to lost input and combined failures.
4. Compare the full expected state after recovery, including configuration and personal data. Account for anything deliberately left changed. Stop if the only evidence is a working screen, an installer message or a file hash.

Software checks cannot establish whether a controller reorders writes, how long power persists, or what survives a board or medium failure. Never induce a power cut on the working vehicle.
