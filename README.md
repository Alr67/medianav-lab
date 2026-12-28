# Media Nav Lab

Try changes to a Renault or Dacia Media Nav Evolution interface on a PC. Designers can share a single offline web page. Developers can run the same dashboard as a Windows CE MIPS program, or boot an actual CE image in a custom QEMU machine.

## Try the dashboard

On Linux, use Make, Python 3.10+, Clang with the WebAssembly target and LLD (`wasm-ld`).

```sh
make web
```

Open `build/web/index.html` from your file manager. You can copy that one file to another computer. Choose **Voir la radio → Rivage FM 103,2** to see the simulated RDS name and programme text. Select **FM 94,7** to see a station without RDS. Switch to **Affichage → Jour** and go back to **Radio** to check the selected station.

Choose **Accueil → Position GPS** for a fixed example near the Eiffel Tower. **Retour** returns home. Use **Quitter** and **Relancer la démo** to start over.

Touch, mouse and keyboard work offline. The French demo simulates playback, stations, GPS and volume. It produces no sound and never requests your location.

![The offline dashboard with radio and GPS shortcuts, volume buttons and four navigation tabs](docs/demo.png)

*The lab's 800 × 480 web interface. The original LG home screen requires separate software.*

## Run Windows CE

The [emulator guide](docs/emulation.md) covers the Linux build and required inputs. With the custom QEMU binary and a compatible local `NK.bin`, these commands inspect the image and start its own Explorer desktop.

```sh
python3 rom/run.py inspect private/NK.bin
python3 rom/run.py boot private/NK.bin --desktop --display
```

Double-click **My Device** to open the file browser. A read-only USB image can appear as **MD**. With a trusted backup, you can [open the four Storage Card folders](docs/emulation.md#boot-from-unpacked-storage) on a disposable disk. With the [MIPS build](docs/development.md#build-the-windows-ce-app), you can run the dashboard from a temporary eMMC. To launch videos from **Médias** and return to the same screen when playback ends, follow the [USB playback guide](docs/development.md#launch-the-player-from-the-dashboard). The [optional GPS build](docs/development.md#read-a-simulated-gps-in-windows-ce) reads a new position every second through the guest's serial driver.

The tested kernel comes from an EvoTech build for the 9.1.3 family. QEMU starts at the kernel entry point. The [media tests](docs/development.md#play-video-through-windows-ce) play synthetic clips through SnurkPlayer and measure stereo audio from the guest. The bootloader, factory application storage, vehicle electronics and physical speakers remain outside the verified path. This project has no installer for a car. Keep firmware, disk images and logs private.

## Try phone projection

The [wired projection demo](docs/projection.md) pairs a simulated phone with the [RT Android Auto receiver](https://github.com/guilhem/rt-androidauto-wince) inside Windows CE. With the optional dependencies installed, run `make demo-projection IMAGE=private/NK.bin`.

1. Choose **Voir le poste → Radio → Rivage FM 103,2**. The top bar shows **Connecté** on every tab. Tap **Reprendre** to return to the phone.
2. Choose **Terminer la session**. The radio keeps the selected preset. Tap **Relancer** in the top bar to start a new session without unplugging the phone.
3. Try **Simuler la coupure** to test automatic reconnection. Look for **De retour !**. To finish, choose **Voir le poste → Quitter**.

![Windows CE showing a connected phone with Reprendre, radio, navigation and volume controls](docs/projection-dashboard.png)

The phone sends the lab's own test screens and tone. This exercises the virtual USB cable, video decoder, touch and audio. It does not run Google apps or connect to a real phone.

## Test the Media Nav firmware

The lab documents and tests the replacement dashboard from [MediaNav Firmware](https://github.com/guilhem/medianav-firmware). With that repository cloned beside this one, run its host checks with GNU Make and a C11 compiler.

```sh
make test-firmware
```

The [firmware guide](docs/firmware/README.md) covers the overlay build, the QEMU tests with a private fixture and Bluetooth. It is for emulator use.

## Contribute

| Goal | Start here | Check |
| --- | --- | --- |
| Change controls or layout | [Shared C interface](app/lab.h) and [renderer](app/lab.c) | `make test` with a C11 compiler and Python 3.10+ |
| Read FM and RDS metadata | [Radio module and CE adapter](docs/radio.md) | `make test` for portable decoding, then `make test-radio IMAGE=private/NK.bin` with synthetic shared memory in CE |
| Check keyboard and touch in a browser | [Web adapter](platform/web) | [Playwright smoke test](docs/development.md#check-the-web-build) |
| Check the MIPS executable without firmware | [Windows CE adapter](platform/wince/main.c) | [PocketHLE comparison](docs/development.md#compare-the-mips-and-web-builds) |
| Model a peripheral | [Machine and device map](docs/emulation.md#what-the-machine-models) | `make test-rom` with the custom QEMU build |
| Check GPS data and signal loss | [minmea and serial setup](docs/development.md#read-a-simulated-gps-in-windows-ce) | `make test-nmea` without firmware, then `make test-gps test-gps-ui IMAGE=private/NK.bin` in CE |
| Check playback and USB removal | [SnurkPlayer tests](docs/development.md#play-video-through-windows-ce) | `make test-media` with the lab toolchains, an external player and a kernel |
| Test USB without a ROM | [RT driver setup](docs/projection.md#build-the-demo) | [`make test-ehci`](docs/development.md#exercise-usb-on-mips-without-a-rom) runs the USB host against a simulated accessory in QEMU |
| Check USB recovery in CE | [Stream driver test](docs/development.md#return-the-usb-port-to-windows-ce) | `make test-aausb IMAGE=private/NK.bin` checks that CE reads a new stick after disconnect |
| Test wired projection in CE | [Phone simulator and setup](docs/projection.md) | `make test-projection test-projection-demo IMAGE=private/NK.bin` checks video, touch, audio, microphone and reconnect |
| Explore other integrations | [Existing projects and next experiments](docs/projects.md) | See which checks need the original LG applications, a phone or vehicle hardware |

The lab's source code is [MIT licensed](LICENSE). The [Noto Sans masks](third_party/font/SOURCE.md) have their [own license](third_party/font/LICENSE). QEMU and all external projects retain their upstream licenses. No firmware is distributed here.
