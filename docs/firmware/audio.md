# Radio and media in QEMU

Run [the Windows CE scenario](build.md#boot-in-qemu) with the original 9.1.3 MicomManager. The public overlay sends no radio, source, volume or settings commands and no Bluetooth requests. It therefore cannot ask the manager for the USB input that USB playback waits for.

The controls below are exercised with the lab's separate test `AppMain`. The [tuner test](../../firmware/tests/tuner.py) creates `qemu-audio.lab` beside it on a disposable disk to enable manager commands. The marker is a test switch and provides no hardware detection. Keep this build in the emulator.

## Radio and settings

- **Radio FM** opens the radio. **FM**, **AM**, **AUX** and **USB** select the input. **BT** appears when Blue reports a connected remote player. After projection ends, the dashboard returns to Radio and requests FM if the manager reports no active source. Existing AUX or USB selections survive this return.
- **−** and **+** step through 87.50–108.00 MHz in 50 kHz increments. The double arrows seek a station. The manager handles AM stepping and seeking across its two ranges.
- **Mémoires** shows 12 presets per band. Tap **Mémoriser**, then a slot to store the current station. Tap a saved slot to recall it.
- **Liste** shows up to 36 scan results. Tap **Actualiser** to scan or **Arrêter** to cancel. FM names and RadioText come from manager updates.
- **Volume du poste** adjusts the manager level from 0 to 31. **Couper** writes zero. **Rétablir** recalls the last nonzero level. MicomManager handles physical volume, mute and power keys.
- **Réglages** exposes automatic volume, fader, balance, bass, midrange, treble, RDS, traffic announcements and regional mode. The tests verify manager readback. They cannot establish reception quality or amplifier response.

While **En cours...** is visible the dashboard waits for confirmation. **Non confirmé** appears after 2.5 seconds, or 10 seconds for a seek. Another tap is then possible. A late matching update clears the warning. No automatic retry is sent.

## Android Auto

When the connected phone releases video focus, **Médias** displays the reported track, artist, playback, battery and call status. Available actions depend on the keys the phone binds. **Navigation** sends the phone's navigation key and returns video focus. **Reprendre** returns to the current projected app. Phone output gain is separate from the manager volume.

While the phone is on screen, the steering wheel's previous and next keys seek radio stations if the tuner is active and the phone reports no playback. Otherwise, they control phone media when the phone has bound those keys.

The voice button works in the dashboard and in projection when the phone binds the [voice/search key used by OpenAuto](https://github.com/JanRi3D/OpenAuto/blob/main/docs/protocol-reference.md) (84). A short press sends down and up. A long press sends one RT long-press event. AppMain suppresses it in standby, during a reported call or while the rear camera covers the screen. The [simulated phone](../../firmware/tests/dashboard_phone.py) checks the input reports and video focus. Whether a particular phone opens its assistant still needs a phone test.

![Phone media with playback controls, reported battery and a button to resume projection](phone.png)

### Audio priorities

[The mixer](https://github.com/guilhem/medianav-firmware/blob/main/app/mix.c) controls the three Windows CE projection streams. It keeps the listener's selected level and recomputes the effective gain as events overlap.

| Condition, highest priority first | Phone music | Speech and system sounds |
| --- | --- | --- |
| Physical standby, physical mute or zero phone level | Silent | Silent |
| Call indication, voice session or open microphone | Silent | Selected level |
| Speech queued for playback | About 12 dB lower | Selected level |
| Otherwise | Selected level | Selected level |

A screen blanked by touch leaves the sound on. A speech STOP can arrive before CE finishes playback. The adapter checks outstanding wave headers until the last buffer completes. Disconnect clears the phone's contributions independently of Bluetooth. Silencing music does not pause the phone's playback clock. The mixer sends no master volume or source commands. FM and AUX still need a separately verified attenuation path.

[The QEMU test](../../firmware/tests/audio_mix.py) sends synthetic stereo music and mono speech over the simulated phone connection and measures their levels separately in the guest's output. It also checks that ending a voice session during a call keeps the music silent.

## Native Bluetooth

Open **Réglages → Bluetooth**. A shortcut also appears under **Système**. **Service détecté** means both service mappings exist. **Sans réponse** means the module has not confirmed readiness. Use **Actualiser** to retry. Unknown profile states and an unavailable paired count are distinct from a disconnected profile and a count of zero.

With the [peer build](build.md#test-the-original-bluetooth-service), wait for **Prêt** and a device count, then tap **Associer**. The disposable phone supplies the lab PIN. The dashboard requests that Blue stop advertising after the paired count increases, on **Annuler**, or after two minutes. **Mains libres → Connecté** comes from a successful profile result. An associated device alone does not establish a hands-free session.

![Hands-free connected with one paired phone in QEMU](bluetooth-connected.png)

### Play music and answer calls

Choose **Radio → BT**. If the remote player is connected and the Android Auto media page is showing, **Médias → Audio Bluetooth** also selects it. After MicomManager confirms source 5, the dashboard requests playback from Blue. Use **Précédent**, **Lire / pause** and **Suivant**. Blue decides which play or pause key to send. The track buttons also work from the steering controls while this source is selected. The volume panel on the right adjusts the head unit. With a USB stick attached, **Musique USB** switches back to it.

![Bluetooth media controls in the emulator](bluetooth-media.png)

An incoming call opens **Répondre** and **Refuser**. Use **Appel** to return to the call after browsing another tab. The camera retains priority. When Blue reports an active call with audio on the car, the dashboard requests the hands-free path from MicomManager. **Raccrocher** ends the call. If Android Auto is projected, the projection returns after answering. Manual audio transfer to the handset is unavailable because the service sometimes reopened the voice channel immediately.

![Incoming call in the emulator](bluetooth-call.png)
![Active call with audio on the car](bluetooth-active.png)

A hands-free disconnect with reason 1 starts a six-second delay. AppMain then asks Blue to reconnect automatically using its paired list. If Blue reports failure, the dashboard retries after six seconds. If no result arrives, it waits 30 seconds before another attempt. A hands-free connection, a normal disconnect or opening the pairing panel cancels the retry. The test drops the link twice in one boot, keeps the phone out of range for one attempt and requires a fresh hands-free exchange, a media stream and working remote keys after each loss. It does not test pairing persistence across a reboot.

### Test boundaries

With the passive build, the service starts without an answering controller.

![Bluetooth screen after the stock service has started without a responding controller](bluetooth.png)

In the lab test build, the [CE adapter](https://github.com/guilhem/medianav-firmware/blob/main/platform/wince/blue_service.c) enables a hidden HOMER window only with the disposable `qemu-blue.lab` marker. It sends a scalar readiness query to BLUE, waits two seconds for confirmation, and retries after ten seconds. After a positive confirmation, it requests the paired count. **Actualiser** checks readiness again before refreshing that count. An ongoing call retains priority during the check. A negative reply or timeout clears stale profile and call states. These window messages are local emulator observations with no authenticated sender. The dashboard reads no mapping contents, device names, contacts or phone numbers.

[Host tests](../../firmware/tests/appmain_ui.c) supply synthetic scalar replies and notifications for the paired count, hands-free and remote-control links and single-call events. A native call suppresses projected music and suspends the local USB player using its existing pause and resume logic. During a call, the steering wheel's track keys cannot change the background music or radio station. Android Auto call status remains independent. The guest test measures decoded A2DP, incoming voice and microphone audio using three synthetic tones. It uses no physical Bluetooth radio, mobile network or vehicle. Acoustic echo suppression and concurrent calls are unverified.

[Run the Bluetooth scenario](build.md#test-the-original-bluetooth-service) to compare these two configurations.

## USB music

Connect a simulated stick. Under **Médias**, use **Titres** to select a numbered track or **Lecture** to start. The progress bar shows elapsed time when a duration is available. If the separate video player is installed, **Vidéo** opens its AVI and MKV launcher. The player lists MP3, WAV and WMA files at the root of `\MD` first, then groups tracks by folder. For example, `Album\E-Rose.wav` appears as **E-Rose (Album)**. The player waits for the manager to confirm the USB input before playback. If the mount appears before its files, the player retries an empty directory once after two seconds. Use **Actualiser** to rescan a stopped player if files appear later.

The scan skips names starting with a dot and hidden or system folders. It sorts names alphabetically, ignoring ASCII case. If a folder is unreadable, **Liste partielle** appears and the other tracks remain available. The same label appears when the scan reaches a limit of 128 tracks, 128 directories including the root, 8,192 entries examined or 259 characters per full CE path. A long label may hide part of the folder name.

![The USB list in QEMU shows four root files and E-Rose in Album](usb-tracks.png)

**Recherche des titres...** appears during a background scan. The list becomes available when the scan finishes. You can use the dashboard while it runs. Removing the stick discards the pending results.

To [check the controls and swap a stick](../../firmware/tests/usb_scan.py) during a scan, run `make test-usb-scan IMAGE="$IMAGE" SIM="$SIM"` in the lab. It creates 8,192 synthetic directory entries in reverse order, sends steering keys, removes the stick during a rescan and checks the next stick's single track. It then reinserts the large stick and quits the dashboard during the scan. Shutdown waits for any directory lookup already in progress to return.

Switching sources or entering standby pauses USB playback. Selecting USB again or waking the radio resumes the track if it was playing. A manual pause stays in effect.

Removing the stick stops playback even if Windows CE keeps its folder open. Once the track list clears, you can plug in a phone. The [reconnection test](../../firmware/tests/tuner.py) does this immediately and checks that Android Auto reports the driving restrictions again.

![CE playing the synthetic WMA track with repeat and shuffle enabled](usb.png)

[The USB test](../../firmware/tests/usb_music.py) generates four stereo tones, navigates with touch and steering controls and checks pause, repeat, shuffle, file rejection, source changes and removal. It measures the 500, 750, 1000 and 1250 Hz tones with opposite channel polarities in QEMU's captured audio and verifies that the stick remains unchanged. The last tone comes from a subfolder. The [format probe](https://github.com/guilhem/medianav-firmware/blob/main/media/format.c) screens headers before Windows CE DirectShow opens a file. Decoder support still depends on the guest image.

## Manager interface

[AppMain](https://github.com/guilhem/medianav-firmware/blob/main/platform/wince/micom_radio.c) posts message `0x8064` to the `MGRMCM` window. The high word of `wParam` is the code. The low word is `0x1504` for scalar requests in `lParam`, or `0x1500` for requests without a payload. [The command builder](https://github.com/guilhem/medianav-firmware/blob/main/app/audio.c) limits the available operations. AppMain samples a read-only view of `MgrMcmShm` every 200 ms and on touch. A successful post only means the message was queued.

| Operation | Code | Payload | Manager state |
| --- | --- | --- | --- |
| Window ready for steering keys | `0xB7` | None | Key notifications |
| Source | `0x64` | 0 radio, 1 AUX, 2 USB, 5 Bluetooth | `0xAEC`, 9 means none |
| Hands-free audio | `0x67` | 1 start, 0 end | PCM activity on PSC0 in QEMU |
| Band | `0x65` | 0 FM, 1 AM | `0x004` |
| Seek or AM step | `0x6A`, `0x6B` | 0 up, 1 down | Frequency at `0x008` |
| Start or cancel scan | `0x6D`, `0x6E` | None | Scan state and progress at `0xAE7–0xAE8` |
| Tune FM or recall | `0x6F` | kHz or slot 0–47 | Frequency and selection at `0xA93–0xA94` |
| Store preset | `0x70` | Slot 0–11 | Preset index and name in the band table |
| Main volume | `0x72` | 0–31 | `0xAEE` |
| Auto volume, fader, balance, bass, midrange, treble | `0x77–0x7C` | 0–5 for auto volume, 123–133 for other settings | `0xAF3–0xAF8` |
| RDS, traffic, regional | `0x81–0x83` | 0 or 1 | `0xA8C–0xA8E` |

The fixture emulates the tuner's completion and RDS notifications over a local socket. At 87.55 MHz it deliberately withholds completion to check the timeout and late recovery. Inspect `build/firmware/audio-timeout.ppm` and `build/firmware/audio-recovered.ppm`. AppMain sends no serial commands and never writes shared memory.
