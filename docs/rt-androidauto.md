# Run the RT receiver on Media Nav in QEMU

This variant runs the [Windows CE port](https://github.com/guilhem/rt-androidauto-wince/tree/f74a1aa1eecc63dd8ccae6c6a5e230302f898ce6) and [RT receiver](https://github.com/guilhem/rt-androidauto/tree/b022672791d803ebffd1f59a85801112bb5c36e8) behind the same 800 × 480 dashboard. Use it to compare the two implementations with a simulated phone. The original projection build stays available.

**Emulator only.** The harness boots a local Windows CE kernel and prepares a disposable eMMC with the app, driver and temporary credentials. The driver assumes an idle emulated Au1300 controller. This build has no vehicle installer or Google phone enrollment.

## Try it

Follow the [projection build instructions](projection.md#build-the-demo), including the original `AA` checkout. Add Git and sed. From the lab root, run the following commands.

```sh
git clone https://github.com/guilhem/rt-androidauto-wince.git build/rt-androidauto-wince
git -C build/rt-androidauto-wince checkout --detach f74a1aa1eecc63dd8ccae6c6a5e230302f898ce6
git -C build/rt-androidauto-wince submodule update --init core
make -j4 wince-rt
make demo-rt IMAGE=private/NK.bin
```

Set `RT=/path/to/rt-androidauto-wince` to reuse an existing checkout at these revisions. The [build rules](../projection/rt.mk) check both commits and tracked source changes. The executable and driver in `build/rt/` must stay together. The optional build incorporates GPL-3.0-only code. Keep the upstream licences with the corresponding sources.

Wait for **Téléphone simulé**. Choose **Voir le poste**, then **Radio** and **Reprendre**. Choose **Terminer la session** and tap **Relancer** without unplugging. The radio preset should survive. See [all demo controls](projection.md#use-the-controls).

## Check the integration

| Command with `IMAGE=private/NK.bin` | Expected result |
| --- | --- |
| `make test-rt` | Four sessions in one boot, touch, H.264, audio and microphone, dashboard controls, cable reconnects and USB storage. Separate boots exercise manual relaunch, video recovery after an encoder restart, transient audio focus, microphone warmup, exit during a live read, continuous mixing and mute under microphone backpressure. |
| `make test-rt-aare` | After the [AARE prerequisites](projection.md#check-against-a-second-phone-implementation), the JVM phone and CE each reject an unexpected certificate in separate boots. A paired run checks two sessions, day mode, keys, playback, speech, microphone and storage handback. |
| `make probe-rt` | Reproduces the three known session failures below. This diagnostic intentionally expects those errors at the pinned revision. |

The phone and unit use temporary identities. The harness provisions the 32-byte SHA-256 digest of the phone's DER leaf certificate in `System/phone.pin` before boot. RT uses its leaf-only verification mode without a CA or hostname. The pin must match exactly. AARE reuses one test identity across reconnects within a boot. Its JVM test runs independently of the Android app.

## What the RT projects need from this first integration

The [reproducer](../tests/rt_limits.py) starts each case on a fresh session with the same phone attached. A failure returns the user to the dashboard. Test the following changes upstream before removing the workarounds.

| Event | Observed on core `b022672` | Desired outcome |
| --- | --- | --- |
| Microphone channel opens and the phone sends PCM setup before capture | `RTAA_ENOTSUP` (−9). The AARE test uses `sendSetup=false` and the status-first response format. | Accept the optional setup and keep direct open working. |
| Phone requests key 87, then 88, 85 and 87 on the open input channel | `RTAA_ESTATE` (−4) | Replace the binding and report the active keys to the dashboard. |
| Phone stops capture, then acknowledges the last valid packet | `RTAA_EPROTO` (−3) | Tolerate an acknowledgement for a retired stream without crediting a new stream. |

Three missing interfaces currently need local code.

* **Receiver** — The [adapter](../projection/rt_receiver.c) reads the bound key mask and requests a native or projected video focus change. A keyframe request alone cannot resume a native screen. Expose both operations publicly to remove the dependency on receiver internals.
* **USB driver** — The [presence request](../projection/rt_driver.c) checks port zero before taking the controller. Expose absent, present and unavailable separately. Preserve the detach reason on transfer errors so a fast replacement cannot be mistaken for an interrupted session. The watcher cancels pending I/O on exit and checks STOP before releasing its exclusive handle.
* **Transfer size** — Make the CE chunk limit configurable for the driver and application together. With 2 KiB reads, three simultaneous PCM streams ran dry in QEMU. With 4 KiB, the screen change finished too late for the queued playback check. A generated header raises the limit to the 16 KiB EHCI bulk capacity. The [session](../projection/rt_session.c) uses `poll` for timers and feeds whole transfers through `rtaa_receiver_feed`. The unmodified audio thresholds then passed. This measures the emulator only.

The original `AA` checkout still supplies the CE audio backend, resampler, port wait logic and shared declarations. RT supplies the protocol, TLS integration and USB stack. A voice session can warm up capture locally. Only an explicit microphone open permits transmission, and the test checks that warmup samples stay local. The microphone queue holds up to 8 KiB and drops incoming samples if the phone stops acknowledging. The existing playback backend can also drop samples on CE output failures without returning an error to RT. The RT checks do not cover every blocked USB write or input recovery case in the original [projection suite](projection.md#run-the-checks-without-a-display).
