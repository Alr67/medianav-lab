# Try wired projection in Windows CE

Use a simulated phone to test the [Media Nav Android Auto core](https://github.com/EllieCZSK/medianav-android-auto/tree/2104a4322d5b96d3e65e9abd85e091792e55397d) on a PC. Tap the projected screen, hear a test tone, interrupt the cable and reconnect without rebooting Windows CE. The phone renders the lab's own French controls. No Android device, Google app, host microphone or physical USB port participates.

![Windows CE showing the lab phone's first projected screen with sound and disconnect controls](projection.png)

*QEMU capture after software decoding in the guest. The phone sends H.264 frames and receives touch events over the virtual USB cable.*

## Build the demo

Use an x86-64 Linux host with the [lab QEMU build and trusted private kernel](emulation.md), the [CE compiler and SDK](development.md#build-the-windows-ce-app) and the [pinned Android Auto checkout](development.md#check-android-auto-components). Rebuild QEMU after changing the accessory model. The interactive demo needs SDL2 enabled at QEMU build time.

Install Make, a host C compiler, Python 3.10+ with OpenSSL, the `openssl` command, GNU patch, mtools, `sfdisk` and the x264 CLI. The demo screens use GStreamer with `rawvideoparse` and `videoconvert`. The automated protocol test also needs Node.js, Clang and LLD for the [web reference](development.md#check-the-web-build). The standalone [USB check](development.md#exercise-usb-on-mips-without-a-rom) uses the Clang MIPS target and LLVM tools.

From the repository root, prepare two external source trees. The archive digest matches the [upstream build](https://github.com/EllieCZSK/medianav-android-auto/blob/2104a4322d5b96d3e65e9abd85e091792e55397d/CMakeLists.txt).

```sh
mkdir -p build
curl -fL https://bearssl.org/bearssl-0.6.tar.gz -o build/bearssl-0.6.tar.gz
echo '6705bba1714961b41a728dfc5debbe348d2966c117649392f8c8139efc83ff14  build/bearssl-0.6.tar.gz' | sha256sum -c -
tar -xf build/bearssl-0.6.tar.gz -C build
git clone --filter=blob:none --sparse https://github.com/oneam/h264bsd.git build/h264bsd
git -C build/h264bsd checkout 42bcb5d753ad86d84903354bf3c68423c28adb7b
git -C build/h264bsd sparse-checkout set src
make -j4 demo-projection IMAGE=private/NK.bin
```

With existing checkouts, set `BEARSSL`, `H264BSD`, `AA`, `RETRO` and `WINCE_SDK` to their roots. Each retains its upstream licence. [h264bsd](https://github.com/oneam/h264bsd/blob/42bcb5d753ad86d84903354bf3c68423c28adb7b/LICENSE.md) includes Apache-2.0 and MIT code.

## Use the controls

Start at low speaker volume. Wait for **Téléphone simulé**. The first boot includes a pause while CE prepares the USB driver.

1. Choose **Tester le son**. The waveform changes and the phone sends half a second of 400 Hz audio. Choose **Rejouer le son** to repeat.
2. Choose **Simuler la coupure**. The dashboard reappears. The phone reconnects automatically on the same port. Look for **De retour !** and the green button.
3. Choose **Retour au poste**. The phone ends the session and CE reads a marker from a separate read-only USB stick. The lab dashboard stays available. Close the QEMU window to finish.

The guest borrows the emulated EHCI controller. **Use these binaries only inside the disposable emulator.** The harness supplies its own application and test driver on a temporary eMMC. It provides no vehicle installation path.

## Run the checks without a display

```sh
make test-aoa-peer
make test-aausb IMAGE=private/NK.bin
make test-projection IMAGE=private/NK.bin
make test-projection-demo IMAGE=private/NK.bin
```

| Target | What success establishes |
| --- | --- |
| `test-aoa-peer` | Without a ROM, the portable USB host and synthetic accessory handle transfers up to 16 KiB, partial socket writes, bad lengths and disconnects. |
| `test-aausb` | CE loads the upstream driver, exchanges 513 bytes with each peer and [returns the port to storage](development.md#return-the-usb-port-to-windows-ce). |
| `test-projection` | Two sessions in one boot. The test verifies the client identity and seven services, checks every displayed pixel of one IDR and two dependent P pictures, and receives taps and a swipe. It also checks the day/night setting, audio, microphone closure on unplug, the retained radio preset, reconnection, orderly shutdown and an unchanged USB disk. |
| `test-projection-demo` | The four full phone screens span multiple transfers. Automated taps exercise both buttons before and after the interruption. The host checks distinctive pixels, two recorded tones and storage handback. Captures appear in `build/screenshots/phone-*.ppm`. |

For a visible automated run with SDL audio, build the demo and use `PYTHONPATH=rom python3 -B tests/phone_demo.py build/qemu/qemu-system-mipsel private/NK.bin --display --check`. The WAV checks run in headless mode.

## What runs where

| Component | Role |
| --- | --- |
| [Simulated phone](../tests/aa_phone.py) | Python's TLS server checks the guest certificate. Both identities are generated for one run and removed with the temporary directory. The server key stays on the host. |
| [QEMU accessory](../rom/usb-lab-aoa.c) | The optional `chardev` carries a four-byte big-endian size followed by 1 to 16,384 bytes. Each attachment gets its own private socket pair. No network listener is opened. |
| [CE adapter](../tests/projection_wince.c) | The upstream USB driver, protocol core, BearSSL, audio module and [software video adapter](../projection/video.c) run as MIPS code. The adapter returns control to the lab dashboard on focus loss or disconnect. |
| [Audio clock experiment](../third_party/medianav-android-auto/ce-audio.patch) | GNU patch writes a build-only copy of `audio.c`. The first speech or alert packet opens the 48 kHz media output before playing 16 kHz audio. The upstream checkout and [baseline test](development.md#test-simultaneous-speech-and-microphone-audio-in-ce) stay unchanged. |

With speech first, the original code selected a 16 kHz clock in the guest and the microphone sequence failed at sample 1,056. The patched test sends speech first without a dummy media packet. It checks 12 pairs of microphone messages for timing and continuity against a synthetic signal. The WAV output must also contain the expected 400 Hz tone.

## Limits

This is a controlled interoperability fixture. Only use the generated peer and trusted media. The upstream guest core does not verify the phone's certificate chain. This setup cannot establish trust with a real phone. The decoder expects complete 800 × 480 Baseline access units in Annex B format with limited-range BT.601 colour and in-band SPS/PPS at the start. The checks advance at test speed and give no evidence of sustained 30 fps playback.

The [Google Desktop Head Unit](https://developer.android.com/training/cars/testing/dhu) emulates the car side. Here the CE guest fills that role, so the lab supplies a phone-side test peer. Google Maps, voice recognition, actual calls, LG's radio, hardware decoding, the amplifier and camera priority remain untested. Keep the kernel, credentials, private captures and logs out of public commits.
