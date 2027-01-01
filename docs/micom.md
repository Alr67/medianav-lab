# How Media Nav 9.1.3 reads the car's CAN bus

This page is for developers who want vehicle data in a Media Nav application. It describes the path from the CAN bus to Windows CE, the fields that can be read and the constraints on a replacement for `MicomManager.exe`.

Most of this page comes from **static analysis** of the 9.1.3 update package. The serial framing and the main shared values were also checked by running the original `MicomManager.exe` in a private build of the [emulator](emulation.md) against a simulated MICOM. The [last sections](#what-was-checked-in-the-emulator) list what that covers. Nothing has been checked on a vehicle. A field listed below exists in the software, and a given car may never send it.

## The path

| Step | Component | Role |
| --- | --- | --- |
| 1 | Renesas 78K0R microcontroller, called the MICOM | Owns the CAN controller. Filters frames, detects lost ones and forwards changes. Its program is `firmware.hex`, version 9.1.3.0210. |
| 2 | `COM2:` | Serial link between the MICOM and Windows CE, 300,000 baud, 8N1. |
| 3 | `MicomManager.exe` | Opens `COM2:`, decodes messages and publishes results. It also handles radio, audio routing, power and the watchdog. |
| 4 | `MgrMcmShm` and window messages | Deliver the results to `AppMain.exe` and to the camera window. |

Windows CE has no direct access to the bus. The CAN bit timing uses 16 time quanta with sampling at 81.2%. That gives 500 kbit/s if the CAN clock is 8 MHz, which the analysis did not confirm.

## Frames the MICOM accepts

The hardware filter accepts 14 exact identifiers. Every other frame is dropped before any software sees it. Bytes and bits count from zero, and multi-byte values are big-endian.

| CAN ID | Bytes | Serial code | Content |
| --- | --- | --- | --- |
| `0x548` | 2 | `0x80` | Vehicle speed, 16 bits, 0.01 per count, apparently in the cluster's unit (see below) |
| `0x558` | 3 | `0x81` | b0[1:0] display activation. b2 outside temperature, value minus 40 °C, `0xFF` if unavailable |
| `0x314` | 8 | `0x82` | Trip computer, detailed below |
| `0x315` | 4 | `0x83` | Inputs to the driving scores in the upper 7 bits of b0 (acceleration), b1 (gear shift) and b2 (anticipation). b3 feeds the distance without consumption |
| `0x31B` | 8 | `0x84` | Climate control, detailed below |
| `0x5A8` | 1 | `0x85` | Reversing camera information, bits [7:6] and [5:4] |
| `0x4DE` | 3 | `0x86` | Remote engine start. b0[7:5] status, b0[4:3] programming state. Minutes remaining are b1 (high 8 bits) and b2[7:5] |
| `0x410` | 1 | `0x87` | Multi-view camera, bits [7:5] active view |
| `0x407` | 5 | `0x88` | "4x4 info" screen. Upper 7 bits of b0 and b1 are two tilt angles, value minus 60 degrees, valid from 30 to 90. The other fields are unidentified |
| `0x409` | 1 | `0x89` | Three flags in bits 7, 6 and 5. MicomManager stores them without using them |
| `0x559` | 8 | `0x8A` | b7 bit 1 voice key, b7 bit 2 phone key. b4 bit 0 is unidentified |
| `0x5E7` | 8 | `0x8B` | Parking sensors, detailed below |
| `0x58F` | 2 | `0x8C` | b0 is `0x80` for a valid message. b1[1:0] wake-up context |
| `0x712` | 8 | none | Diagnostic requests. The MICOM answers on `0x732` |

**Not available through this path.** No accepted frame was found to carry engine speed, coolant temperature, fuel level, odometer, door state or tyre pressure.

**Speed unit.** `AppMain.exe` compares the speed with 7 when the distance unit is km and with 4 when it is miles. The value therefore appears to be in km/h or mph according to the instrument cluster.

### Trip computer, `0x314`

| Bits | Meaning |
| --- | --- |
| b0[7] | Trip reset from the instrument cluster |
| b0[6:4] | Consumption unit. 0 l/100 km, 1 km/l, 2 MPG US, 3 MPG UK, 4 kWh/100 km, 5 miles/kWh |
| b0[3:2] | Distance unit. 0 km, 1 miles |
| b0[1:0], b1 | Average consumption, 0.1 per count, `0x3FE` if unavailable |
| b2, b3, b4[7] | Distance, 0.1 per count |
| b4[6:0], b5 | Total consumption, 0.1 per count, or 1 per count for the electric units |
| b6, b7[7:4] | Average speed, 0.1 per count, `0xFFE` if unavailable |

### Climate control, `0x31B`

The original manager draws its own three-second banner. The replacement AppMain does not need to decode a setpoint message or redraw it. The [QEMU scenario](firmware/build.md#check-the-climate-banner-and-steering-keys) checks two simulated setpoints with AIR enabled (configuration byte `0x24`, bit 5), plus the disabled case. The dashboard first reports its window ready. Outside temperature uses the separate `0x558` path.

| Bits | Meaning |
| --- | --- |
| b0[5:4] | Rear defroster, 1 on, 2 off |
| b1 | Set temperature. 8 is MIN, 10 is MAX, 20 and above is 0.5 °C per count |
| b2[7:4] | Air distribution |
| b2[3:2] | Air recycling, 1 on, 2 off |
| b2[1:0] | Eco mode, 1 on, 2 off |
| b3[7:4] | Blower level, `0xF` for off |
| b3[3:0] | Last function changed by the user |
| b4[7:6] | MicomManager shows changes only when this equals 2 |
| b6[3:2] | Automatic mode, 1 on, 2 off |
| b6[1:0] | Air conditioning, 1 off, 2 on |
| b7[7:6] | Maximum ventilation, 1 on, 2 off |

### Steering keys, `0x559`

In the [guest test](../firmware/tests/climate.py), a raw `0x12:0x8A` update alone produces no key message. The MICOM classifies button duration before sending a separate notification. The tests inject that notification towards the manager. They do not measure switch timing.

| Incoming route and code | Byte | AppMain message `0x8064`, `wParam=0x00750300` |
| --- | --- | --- |
| `0x02:0x36` | 3 | Voice short press, `lParam=10` |
| `0x02:0x36` | 4 | Voice long press, `lParam=11` |
| `0x02:0x36` | 5 or 6 | No AppMain key observed for the CAN phone button |
| `0x02:0x20` | 9 | Generic telephone key, `lParam=0` |

### Parking sensors, `0x5E7`

b1 bit 7 and b1 bit 3 report whether front and rear sensors are enabled. b5[7:5] selects the display, 2 for front, 5 for rear, 3 for both. Read the six 4-bit zones from b2 to b4, high nibble first. In the [camera test](../firmware/tests/camera.py), each zone changes a separate part of the picture.

| Screen position | Left | Centre | Right |
| --- | --- | --- | --- |
| Front | b2[7:4] | b2[3:0] | b3[7:4] |
| Rear | b3[3:0] | b4[7:4] | b4[3:0] |

With both displays enabled (configuration byte `0x2B` set to 8), outer levels 5, 6 and 7 add green, orange and red arcs. The corresponding centre levels in the test are 1, 3 and 4. Zero clears the arcs. Those are display levels. The physical distances and wiring of an actual car are unknown.

## Frames the MICOM can send

There is no generic transmit command. The serial protocol only changes fields in four predefined frames.

| CAN ID | Serial command | Purpose |
| --- | --- | --- |
| `0x31C` | `0x0D` | Trip reset pulse |
| `0x434` | `0x0E` | Remote engine start timer |
| `0x318` | `0x30`, `0x31` | Enable front or rear parking sensors |
| `0x408` | `0x32` to `0x34` | Vehicle access options, exact effect unknown |
| `0x408` | `0x35` | Camera view |

The only evidence for `0x32` to `0x34` is their log names, `WAC_APRUN`, `BuzzerWAC` and `IKeyAccess`. No menu text for them was found in the English language file. All these commands act on the car. A data reader has no reason to send them.

## Serial messages

```text
AA | manager << 4 | group | command | length | payload (up to 64 bytes) | XOR of all previous bytes
```

The second byte holds the manager in its upper half and the group in its lower half. `A6` acknowledges a command. MicomManager makes up to three attempts.

- CAN notifications arrive in group 2 with the codes above.
- `0x8D` carries the first five frames of the table above and answers command `0x0B`. `0x8E` carries all 13 data frames in 54 bytes and answers command `0x0C`.
- `0x8F` is a bitmap of lost frames. The MICOM also sends defaults for each lost frame. Speed and trip distance become 0 and outside temperature becomes `0xFF`. The units, average consumption, total consumption and average speed are filled with ones.
- Group 5 reads by address. Manager `0x0C` takes the CAN ID as a 32-bit little-endian address. Reading the three bytes of `0x558` is `AA C5 03 04 58 05 00 00 35`. The answer uses group `0x0D`.

## Reading data without touching the MICOM

`COM2:` is already held by MicomManager. The simplest source is its named file mapping `MgrMcmShm`, 0xB78 bytes long. A CE process can open it by name and map it read-only.

| Offset | Type | Value |
| --- | --- | --- |
| `0xAFE` | u16 | Speed in cm/s. Refreshed about every 200 ms only after the navigation program asks for it. Otherwise 0 or an old value, so do not rely on it |
| `0xB00` | bits | Bit 1 lights on, bit 2 ignition on |
| `0xB07` | u8 | 1 when manager 0, address `0x40` last read 0, which probably means the accessory supply is off. MicomManager reads it only on some events and with some vehicle options. If `DRIVE` or `TEMP` is enabled, a change to 1 also resets speed and trip values and keeps the scores. With either option, a change back to 0 requests the first five frames with command `0x0B`. A later `0x548` can write the speed again in either state |
| `0xB10` | double | Speed from `0x548`, apparently in the cluster's unit |
| `0xB18` | double | Internal counter that stops at 0.4. It delays the scores after a reset and is not the trip distance |
| `0xB20`, `0xB24` | u32 | Running time of the unit since the trip reset, as seconds within the day and whole days |
| `0xB28`, `0xB2C` | u32 | Consumption and distance units |
| `0xB30`, `0xB38` | double | Average consumption, distance |
| `0xB40`, `0xB48` | double | Total consumption, average speed |
| `0xB50`, `0xB54`, `0xB58`, `0xB5C` | u32 | Scores for acceleration, gear shift, anticipation and overall, computed by MicomManager from `0x315` |
| `0xB60` | double | Distance without consumption |
| `0xB68`, `0xB6C` | u32, u8 | Remote start minutes and programming state |
| `0xB70`, `0xB71` | u8 | Raw tilt angles from `0x407` |
| `0xB72`, `0xB73` | u8 | Front and rear parking sensors enabled |

### The vehicle configuration limits these values

At startup, MicomManager reads a 52-byte configuration block from the MICOM (manager `0x0D`, address `0x22`). Bits in its byte `0x24` are logged as `DRIVE` (bit 7), `ENG` (bit 6), `AIR` (bit 5), `TEMP` (bits 4 and 3) and `ADAC` (bits 2 to 0).

With `DRIVE` off, MicomManager stops computing the trip time, the scores and the distance without consumption. A trip reset or the values restored at startup can still change them. Average consumption, total consumption and average speed stop updating after the first trip reset. Speed and trip distance still work. The configuration of a given car must be read to know which case applies.

Outside temperature, climate settings, parking distances and reverse gear were not found in this mapping. MicomManager sends the temperature to `AppMain` in message `0x8064`, code `0xC9`. It sends camera and parking updates to the `RVC WND` window.

### Values that mean "no data"

The mapping has no timestamp or validity flag for individual fields. A reader should apply these rules.

| Field | Value to treat as unavailable | Reason |
| --- | --- | --- |
| Average consumption | 102.2 and above | 102.2 is the reset value. A lost frame gives 102.3 |
| Average speed | 409.4 and above | 409.4 is the reset value. A lost frame gives 409.5 |
| Consumption unit | Above 5 | A lost frame gives 7 |
| Distance unit | Above 1 | A lost frame gives 3 |
| Overall score | 101 | Set by a trip reset until MicomManager computes a score |
| Component scores | 100 with an overall score of 101 | All three start at 100 after a reset |
| Tilt angles | Outside 30 to 90 | Both start at 127, and a lost frame gives 127 |
| Speed, distance, total consumption | None | 0 can be a real value, a lost frame or a reset |

Three more cases have no marker.

- **Before the first `0x314`**, both units are 0, which also means l/100 km and km.
- **After a trip reset**, the speed keeps its previous value until a `0x314` frame clears the reset bit and a new `0x548` notification then arrives. The MICOM forwards changes, so a steady speed can stay wrong for longer. In the emulator the value stayed at 50 while `0x548` announced 80.
- **After a restart**, scores, trip time and distance without consumption are reloaded from `\Storage Card2\DriveInfo.cfg`. They can come from an earlier trip.

The speed can therefore be wrong in both directions, and 0 is no proof that the car is stopped. An application must not use it to unlock anything while driving.

There is no lock around the mapping. A reader can catch a 64-bit value halfway through an update, so it should read twice and compare. Two equal reads do not show that the value is recent.

To open the mapping without creating it, call `CreateFileMappingW` with a maximum size of 0 and require `ERROR_ALREADY_EXISTS`. On the tested CE image this fails when MicomManager is absent. Map the view with `FILE_MAP_READ`.

## Do we need our own MicomManager?

| Goal | Suitable approach |
| --- | --- |
| Speed, trip computer, scores, ignition, lights | A small read-only program using `MgrMcmShm`, within the limits of the vehicle configuration |
| Temperature, climate, parking distances | Something that sees MicomManager's messages, or a full replacement |
| Any frame outside the table | Different MICOM firmware |

A replacement would receive the same 13 data frames. It would also have to take over radio, audio source switching, volume, power states, keys and the camera.

During normal operation MicomManager sends command `0xFF` about every 7.5 seconds from its watchdog thread. At a missed-signal count of 26, the MICOM calls a power-management sequence also reached during shutdown. The counter units and the effect on the processor's reset line remain unverified. The manager continued sending heartbeats during [black-screen tests](recovery.md#eleven-windows-ce-boots). This signal alone cannot establish that the LG interface works. Do not stop MicomManager on a car.

Changing the MICOM firmware could leave the unit unable to start. This page does not cover it.

## What was checked in the emulator

The original `MicomManager.exe` ran in Windows CE while a script played the MICOM. A separate program read `MgrMcmShm` through a read-only view. `COM2:` is UART1 of the Au13xx in this kernel. The manager exits at once unless it receives the argument that the LG launcher normally passes.

| Checked | Result |
| --- | --- |
| Framing, checksum, `A6`, group 5 reads and group `0x0D` answers | MicomManager accepted the simulated answers and its own checksums matched |
| `0x548`, `0x314` | Speed 50.00, consumption 6.3, distance 1234.5, total 77.7 and average speed 48.2 appeared unchanged. Unit codes too |
| `0x315` | With inputs 80 and 70, acceleration and gear shift scores reached 80 and 70. The anticipation score did not change from 100 |
| `0x407`, `0x4DE` | Angles 60 and 75, 90 minutes and state 2. The injected default for a lost `0x407` gave 127 for both angles |
| Trip reset, `0xB18` limit | As described above |
| Default values for a lost `0x314` or `0x548` | The values derived from the firmware were injected and gave the results in the table above. The firmware's own loss detection did not run |
| `0xB07` | With configuration byte `0xE8`, it changed to 1 and reset speed and trip values. With `0x00`, it stayed at 0. The change back to 0 was not run |
| Ignition and lights bits | Both changed with their notifications |
| `DRIVE` on and off | Configuration bytes `0xE8` and `0x00` gave the results described above |

The private emulator build also had stand-ins for the NOR flash and the camera video decoder. The initial run omitted AppMain. A [second test with the replacement dashboard](appmain.md) checked ignition, illumination and both valid and unavailable temperature notifications. Later firmware tests exercised the [climate banner](firmware/build.md#check-the-climate-banner-and-steering-keys), [rear parking window](../firmware/tests/tuner.py) and [six parking zones and reverse camera](firmware/build.md#test-the-reverse-camera) with synthetic inputs.

The original RVC library has no embedded PE resource directory (REA `inspect_pe_resources`, `ev_35a02e1ee6bc0007dcfdad263e520d4b8d9afe240195bb56b07dadec0b7c10a6`). With no theme images the parking window opened, but its arcs were missing. Adding just the private `Img/M0/adas` directory to the guest restored the arcs.

## What to verify next

The frames available on a specific vehicle and its `DRIVE` configuration remain unknown. Use existing authorised recordings or simulated inputs. Running a reader on a vehicle would require separate hardware qualification. See the [power and recovery limits](recovery.md#what-happens-when-power-changes).

## Where the evidence is

Addresses let another developer repeat the analysis with their own copy of the package. No LG file or decompiled code is stored in this repository.

| Finding | File | Address |
| --- | --- | --- |
| Accepted identifiers, lengths and buffers | MICOM | `0x83EC`, `0x8424`, `0x8432` |
| Transmitted identifiers | MICOM | `0x83AE` |
| CAN ID to serial code | MICOM | `0x30285` |
| Defaults for lost frames | MICOM | `0x2FF87`, `0x30029` |
| Commands to transmitted fields | MICOM | `0x1B16D`, `0x310B2` |
| Port setup, send and receive | MicomManager | `0x2BA5C`, `0x2BDC8`, `0x2BE7C` |
| CAN message decoding | MicomManager | `0x173CC`, `0x16720`, `0x17338` |
| Shared values, reset and unavailable values | MicomManager | `0x156CC`, `0x15558`, `0x171A0`, `0x207FC` |
| Score and distance counter | MicomManager | `0x15AE8`, `0x15C0C`, `0x15D30`, `0x15F58`, `0x160E0` |
| Speed thresholds by unit | AppMain | `0x13DD4` |
| Parking zones | RVC | `0x10003B3C` |
| Watchdog thread | MicomManager | `0x19140` |
| Startup configuration and `DRIVE` | MicomManager | `0x22EB8`, `0x166A4`, `0x1713C` |
| Speed request from navigation | MicomManager | `0x297C8` |
| Missing watchdog command and power sequence | MICOM | `0x1A9A9`, `0x1B8A5`, `0x1A9DD`, `0x1ED4F` |

SHA-256 of the analysed files

- `MicomManager.exe` `91668e64c7d428aad2cb430db558d9f49670178953765e6d09d570a226fcd5e8`
- `AppMain.exe` `8f869e476eca5a1eaf188cb822ef305f8df2ea67a52a649ada889619d7757d20`
- `RVC.dll` `dbbc0aa037f908d3ae3142c1d2295fada31c37f20855c7ced8313b59b246fca0`
- `firmware.hex` `aedc5e71b9e6e156f92fa6b1939f8f402eb609a1201e229457bbfe4d943a0940`
