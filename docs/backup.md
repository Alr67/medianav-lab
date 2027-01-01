# Can a Media Nav Evolution 9.1.3 backup restore the original radio?

**Only the simulated disk has been restored in this study.** The installed board, its storage layout and a recovery route independent of the LG screen remain unverified. Keep both project ZIPs off the vehicle.

A backup of this particular unit must account for its software, vehicle configuration and personal data. A repair that returns a responsive screen can still lose all three. Check **coverage**, **preservation of the source** and **recovery without the dashboard** separately.

**Preserve the failed state before cleanup.** In a [separate simulation](rollback.md#when-recovery-itself-can-damage-windows-ce), the alpha Restore program freed part of the kernel's allocation chain on a damaged volume. Both allocation tables then agreed, but reading the kernel file failed. Have the repairer check file ownership, chain lengths and full readback before and after restoring a spare.

## What can be established without touching the unit

- Check existing service records and photos for the LG and Renault part numbers. Ask a Renault workshop to look up the factory fit and applicable procedures in [New Dialogys](https://asos.asdh.aws.renault.com/offers/documentation). Check for replacement history. The [device catalogue](https://renault.naviextras.com/shop/portal/devicessupport) distinguishes multiple Evolution generations. The software version alone does not identify a board.
- The [USB fingerprint, F.77](https://www.user-manual.renault.com/sites/renault/files/Media-Nav-Evolution-NX1196_FRA.pdf#page=81) identifies navigation content. The [older Toolbox backup guide](https://renault.naviextras.com/shop/portal/howto-guide?guide=Toolbox&topic=Backup) describes saving and restoring recognised content. It gives no list of radio memories. The [current guide](https://renault-mapupdate.naviextras.com/guide.xhtml) requires the screen for normal synchronisation and installation. Neither documents a whole-radio restore from a blank screen.
- A reference update, the project's Full ZIP and a copy of the LG executable all lack the owner's complete state. The [factory recovery archive examined here](recovery.md#what-a-manufacturer-update-can-resume) also targets a different updater family.

## Inventory for a qualified workshop

These are **logical domains found in the reference software**. Obtain the actual storage map before interpreting any image. For each domain record its location, size, source of evidence, coverage, errors, how it would be restored and what is tied to the original component.

| Domain | Why it matters |
| --- | --- |
| Main addressable storage | Capture the whole range including partition metadata, gaps and all volumes. A folder export loses layout and filesystem state. |
| Storage Card | Contains Windows CE, the LG programs and resources. The manager can also save a diagnostic table here on shutdown. |
| Storage Card2 | Holds manager settings and their local backup, radio, Bluetooth and trip data. LG created settings even in a simulated boot without the dashboard. |
| Storage Card3 | Contains update staging and temporary recovery data. Restoring a pending update could cause a later boot to apply it. Identify a known-good, idle snapshot. |
| Storage Card4 | LG refers to navigation software, licences and user points of interest here. Copying these bytes does not establish entitlement on another unit. |
| NOR flash | The updater has a loader write path. Independently, the manager can update a vehicle type or boot logo record at startup. A main-disk image cannot establish coverage of this state. |
| MICOM, optional DAB and other persistent configuration | Check fitted components, their versions, configuration and any separate nonvolatile storage. LG has separate firmware update paths. Where access is protected, preserve the original and document the limitation and the supported service route. |

If the board uses eMMC, ask about [separate boot partitions](https://docs.kernel.org/driver-api/mmc/mmc-dev-parts.html), other hardware regions and device-specific state. The user area alone does not include them. For raw NAND ask how spare data, error correction and bad blocks are represented. The lab's 4 GiB disk is synthetic. Its capacity and offsets are unsuitable as specifications for a vehicle.

## Before accepting a backup

1. **Agree on what can remain unchanged.** [Renault, F.3](https://www.user-manual.renault.com/sites/renault/files/Media-Nav-Evolution-NX1196_FRA.pdf#page=7) refers removal and faults to a manufacturer representative. If no physical intervention is acceptable, stop at the records check unless a supported non-invasive method is established. A chip removal would itself be a physical change.
   Before handover, use existing records or already visible information to document the software version, settings, presets, paired phones and fitted options privately. Avoid an extra start just for this. Before any disconnection, the owner should confirm they have the correct [radio code, F.75](https://www.user-manual.renault.com/sites/renault/files/Media-Nav-Evolution-NX1196_FRA.pdf#page=79). Agree on responsibility for damage, loss of data or failed refit checks.
2. **Require a documented offline read.** Ask how the workshop prevents host writes and activity by the radio's own processors, avoids electrical contention and verifies the reader's behaviour on a spare. Decline an initial update, reset, change of protection settings or filesystem repair. A normal boot can change storage. Read-only host access alone cannot establish that the flash controller changed no internal state. [NIST IR 8354, sections 4.2.1–2](https://nvlpubs.nist.gov/nistpubs/ir/2022/NIST.IR.8354.pdf#page=40) gives general acquisition guidance, without qualifying a method for this board.
3. **Request two independent reads of a stable source.** Collect byte counts, logical sector size, region boundaries, dated error logs, tool versions and SHA-256 per image. Compare to the identified device's actual capacity and map. Require an explanation of any differences, including raw NAND corrections. Stop on unstable reads or unaccounted holes. Do not mask failures with zeroes. A failing medium needs a preservation specialist before further attempts.
4. **Protect the master.** Store an immutable master and a separate verified copy privately, with the inventory and hashes. Use encrypted storage, keep recovery credentials separately and agree on deletion of workshop copies. Use a disposable working copy for inspection. Images can contain destinations, phone data and identifiers.
5. **Verify before restarting the original.** Complete all image comparisons first. Once refitted, check the agreed functions and settings against the handover record at the next authorised start. Record discrepancies before accepting a reset or further work.

For two plain, trusted **image files** on Linux, this checks size and identity without mounting or running either. Use the actual filenames and compare the results with the workshop record.

```sh
stat --format='%n %s bytes' -- archive.img second.img &&
sha256sum -- archive.img second.img &&
cmp -s -- archive.img second.img && echo 'Both files match byte for byte'
```

For the [lab's 512-byte-sector disk](emulation.md#what-the-original-launcher-needs), `sfdisk --json archive.img` also reports the partition table. Matching copies can both omit the same regions or contain the same earlier fault. Report any exclusion explicitly. An incomplete image may still help a specific repair if all affected domains are covered.

## Recovery when LG does not start

**Restoration writes data.** First rule out [an update still in progress](recovery.md#if-an-official-update-stops), standby, display or supply faults with the repairer. If there is no previous backup, preserve what can be read now and ask about supported repair of the original. A post-failure copy cannot establish the previous working state.

For a verified backup, ask the workshop to demonstrate the following on a matching spare using its **own** data.

1. Show how to access the failed unit independently of LG, including what happens if the updater is unavailable. Test an unusable dashboard with a valid kernel. Record which failures the method cannot handle.
2. Preserve the failed state separately. Match the destination, board revision, storage geometry and trusted pre-fault images. Review pending updates, component identity and configuration before approving writes. Use the supported service process or a qualified external restoration method for the affected regions. Leave unrelated components alone.
3. With stable bench power, compare the written regions against the originals before normal startup where possible. Record any transformation or unreadable area. After an interrupted restoration, treat the target as incomplete until independently checked and recovered from the intact master. Do not try a cut on the working vehicle.
4. Cold-start without recovery media. Check the original version, Home → Settings → Home, saved settings and radio presets, audio, sleep and wake. Check navigation rights, Bluetooth, USB, steering controls and reversing camera as fitted in a controlled stationary setup. Record everything the bench cannot exercise.

A spare validates the method for the tested cases. It cannot certify this car's images, diagnose physical damage or guarantee that replacing a board preserves [device-bound purchases](https://renault-mapupdate.naviextras.com/faq.xhtml). Keep the working unit untouched. Before considering any installation, separately qualify the exact build, interruption behaviour and a repeatable rescue route on the spare.

## Restore a copy in the lab

Use [the offline tool](../rom/restore.py) on Linux with a **regular image file**, an existing private directory on a filesystem that supports hard links, and free space for the full image. Use the byte count and SHA-256 from the independent record made when the backup was accepted. Computing both from a suspect file now would also accept its corruption.

Run from the lab root. Set `BACKUP`, `LAB_DIR`, `BYTES` and `SHA256` to those recorded values and the trusted destination. Keep the master read-only. Use an empty, private directory and leave the files alone during verification.

```sh
python3 -B rom/restore.py "$BACKUP" --lab "$LAB_DIR" --name restored.img \
    --size "$BYTES" --sha256 "$SHA256" &&
cmp -- "$BACKUP" "$LAB_DIR/restored.img"
```

The tool reads the source, copies it to a new private file, flushes it and verifies a full readback before publishing the name. It refuses to overwrite an existing name. It never writes to a device. The result is a working copy for analysis or emulation. The test does not establish that the flash controller retained the data.

| Exit code | How to proceed |
| --- | --- |
| 0 | Expect `cmp` to finish silently with success. Use a disposable copy for experiments. |
| 2 | Check the reported error. A copy can run out of space or fail verification before publication. Keep the master unchanged. |
| 3 or 130, abnormal exit or power loss | Treat publication and durability as uncertain. Recheck any final file against the original record. Retry to a fresh name from the intact master. |

Never boot or resume a `.partial` file. After a late interruption it may share an inode with the final file. Editing one would change both. Remove only a known disposable partial after the process has stopped and the master and final file have been checked.

Run `python3 -B -m unittest discover -s rom -p test_restore.py -v` from the lab root to test publication and interruption on small synthetic files. The tests include a short write, a bad readback, failure before and after publication, a competing destination name and a killed process. They need no LG files.

## What the disk experiment proved

Seven QEMU 11.1.4 runs used the [9.1.3 reference](recovery.md#check-the-reference). One-off scripts combined the [four-volume builder](../rom/emmc.py), [LG touch and heartbeat checks](../firmware/tests/stock_boot.py) and [disk checkpoints](../firmware/tests/preferences.py). The repository test suite does not run this experiment. The first two boots established normal operation, then saved standby using the simulated power key. The 4 GiB disk started with 6,773 LG files on the first volume and one synthetic marker on each of the other three. LG wrote two matching 2,560-byte settings records.

Two separate copies of that stopped guest's disk matched byte for byte. A changed final byte escaped the partition and selected file checks but changed the full SHA-256. A copy shortened by one sector failed the length check. The next five boots each used a disposable overlay.

| Starting disk | Observed result |
| --- | --- |
| LG application, both settings records and three markers removed from a test copy | 45 black frames at intervals of at least one guest second. The manager still sent a heartbeat. |
| Only the application returned | Home → Settings → Home worked. All three markers were absent. LG recreated both records with different contents from the saved standby records. |
| Whole backup restored externally to a new disk file | Byte-for-byte match including settings and markers. The saved clock screen returned. A simulated short press restored Home and the touch check passed. |
| Copy stopped at byte 271,581,184, just before volume 2 on another damaged test copy | Correct total file size, partition layout, application and responsive Home. All three markers and both saved records were missing before boot. Whole-disk comparison failed. |
| Complete retry on that same simulated target | Full readback matched. The saved standby screen, touch checks and manager heartbeat returned. |

The four final Home frames were byte-identical across partial and complete restores. **A working screen alone would have accepted both partial recoveries.** The whole test image SHA-256 was `18be717dd4d0504692f4a99eb06fe57ff7e1d94e9f9d5a57fca8135aba59f690`. It identifies this run only.

A separate seven-boot replay used `rom/restore.py` and a freshly saved 4 GiB image. Each boot used `NK.bin` extracted from its own disk and compared in full with the reference. The tool rejected the changed last byte, the missing sector and the incomplete copy. Killing the host process during a copy left only a partial file. A new copy from the original master preserved that partial file, matched the master byte for byte and recovered the standby screen, settings and markers.

Both complete restores passed Settings → Home → Radio with a fresh manager heartbeat after opening Radio. Neither boot changed the restored image. All four Home screens, including the two partial recoveries, matched below the 80-row clock header. The earlier image hash above belongs only to the initial experiment.

The host had direct access to ordinary files. The emulator entered the reference kernel directly and used a simulated MICOM. There was no USB recovery, service menu, physical flash read, controller restore, vehicle or electrical interruption. The interrupted copy models a known prefix of a file. Real flash may lose or reorder other writes. The two file copies do not constitute independent hardware reads.
