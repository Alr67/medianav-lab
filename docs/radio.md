# FM and RDS on the dashboard

Open **Radio** in the [offline demo](../README.md#try-the-dashboard) or the [CE projection demo](projection.md). Tap **Rivage FM 103,2** to see a station name and a programme message. Switch to **FM 94,7** to check the fallback. Only the frequency remains and the RDS badge disappears. The names and messages are fictional. The lab produces no FM sound.

![Rivage and its programme message on the CE dashboard during a simulated phone session](projection-radio.png)

## Try the read-only CE adapter

The separate `wince-radio` build follows the station selected by the original software. It hides the demo presets and sends no tuning, audio, traffic announcement or alternative frequency commands. Use it in the disposable emulator. The CE kernel alone has no station data.

With the [CE compiler and SDK](development.md#build-the-windows-ce-app), [lab QEMU build and private kernel](emulation.md), run these commands from the repository root.

```sh
make test
make wince-radio
make test-radio IMAGE=private/NK.bin
```

The portable tests cover the radio model and decoding without firmware. The CE test uses a [synthetic producer](../tests/radio_wince.c) and the same reader as `build/medianav-radio.exe`. Look for `PASS: CE radio mapping absence, read-only FM/RDS updates and producer exit`. It checks a missing mapping, a station with accents, RDS disabled, a non-FM band and removal. The producer refuses to write to an existing mapping.

![The CE reader receiving a two-line weather message from a separate test process](radio-reader.png)

The [same test](../tests/radio_ui.py) launches the CE dashboard in a separate process. It displays two successive messages at 103.2 MHz, clears the name and message when RDS is disabled and follows a change to 107.95 MHz. Closing the shared object restores **FM indisponible**. No LG application, physical tuner or antenna participated.

## Check with the original LG manager

In a separate QEMU run, the unmodified 9.1.3 `MicomManager.exe` listed below published the shared memory. A private simulator played the role of the controller on the virtual serial link. The dashboard ran as a separate CE process. Neither `AppMain.exe` nor the physical tuner was present. This experiment used local files outside the public test suite.

| Simulated input | Dashboard observation |
| --- | --- |
| Startup, then tuning completed at 103.2 MHz | FM changed from 87.6 to 103.2 MHz. |
| Eight-byte station name | **Rivage** appeared alongside the frequency. |
| Two successive 64-byte text buffers | **Le journal de la région** gave way to the weather message shown above. |
| Station without RDS | The name, text and RDS badge disappeared. FM 103.2 remained. |

The full 800 × 480 frames for both messages and the frequency-only fallback matched the synthetic shared-memory run byte for byte. In a control run without the tuning completion event the manager logged the name but did not publish it. Real reception, station changes in the car and audio remain unverified.

## Connect a source

The [radio model](../radio/radio.h) has no Windows, graphics or Android Auto dependency. A source supplies a complete `RadioStation` with integer kHz, a programme service name (`ps`) and RadioText (`text`). The strings are NUL-terminated UTF-8 in the [font's character set](../third_party/font/SOURCE.md). An empty field clears the previous value. Zero kHz means no FM station.

- The [demo](../radio/radio.c) selects complete samples synchronously. Switching tabs or restarting phone projection keeps the station.
- On the UI thread, `lab_set_radio` copies a snapshot and disables simulated tuning until the next `lab_reset`. A passive source owns the frequency. An update with a different frequency replaces the whole station. A replacement manager can publish the same fields or supply snapshots directly through this interface.
- The [CE reader](../platform/wince/micom_radio.c) opens the shared object with a zero maximum size and `PAGE_READONLY`, checks for an existing object and requests a `FILE_MAP_READ` view. It releases both view and handle after each poll. On the tested CE image a missing object returned error 87 and an existing one returned 183. The window checks for changes every 500 ms while the radio tab is selected.

## Evidence from the 9.1.3 application files

The [Renault guide](https://world.e-guides.renault.com/sites/default/files/statics_pdfs/MUL/Media-Nav-Evolution-NX1196_NLD.pdf#page=24) describes station names and optional programme text. The [MediaNavMods header](https://github.com/yosicovich/MediaNavMods/blob/5400541e340e6368a7fbd86c4ccd14d3768694b9/ce/medianav/mods/libUtils/medianav.h#L108-L121) independently identifies the shared object and its size. Static inspection of the local applications identified the fields below. The separate manager run exercised the frequency, name and programme text.

The extracted tree's `Version_Info.txt` reads `9.1.3`. These SHA-256 values identify the files inspected. The archive's provenance and a match with the installed unit remain unverified.

| File | SHA-256 |
| --- | --- |
| `MicomManager.exe` | `91668e64c7d428aad2cb430db558d9f49670178953765e6d09d570a226fcd5e8` |
| `AppMain.exe` | `8f869e476eca5a1eaf188cb822ef305f8df2ea67a52a649ada889619d7757d20` |

`MicomManager.exe` creates the 2,936-byte `MgrMcmShm` mapping. `AppMain.exe` reads it. Station name and text updates cause distinct notifications to the original application. A second dashboard can poll the same fields without intercepting messages or opening the controller's serial port.

| Byte offset | Interpretation used by the [decoder](../radio/micom.c) |
| --- | --- |
| `0x004` | Band. Zero selects FM. |
| `0x008` | Little-endian 32-bit frequency in kHz. This adapter accepts the European 87.5–108 MHz range in 50 kHz steps. |
| `0xA8C` | RDS setting. Zero suppresses cached text. A value of one alone does not establish reception. |
| `0xA96` | Character table selector. The reader supports the French subset and replaces unsupported bytes with `?`. |
| `0xA97` | Up to eight bytes of station name. The manager identifies this field as PSN. |
| `0xAA3` | Up to 64 bytes of programme text. The manager copied the simulated RadioText buffers here. |

Two successive reads must agree. If they differ, the dashboard keeps its last snapshot until the next poll. This catches changes during sampling but cannot prove freshness or make separate writes atomic. A cached name may appear before reception. Programme text is displayed as transmitted, without guessing a title or artist. A different firmware revision could use another layout.

The next hardware check is a comparison with the factory radio display on a matching spare unit. Confirm the frequency, PS and changing text on several stations, including one with no RDS. Audio switching, AF following and traffic announcement priority remain under factory control.
