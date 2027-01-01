# Bluetooth UART0 and BCSP peer fixture

This fixture connects the stock Bluetooth service in a Windows CE guest to a simulated hands-free phone. Use it to test the dashboard on a PC without a physical radio.

## Requirements

Pass the path of a simulator directory, called `SIM` below, that provides

- `env.sh`
- `rom/medianav.c`, `rom/dma.c` and their headers
- a configured and built `build/qemu`

The host needs a C compiler, Ninja, Python 3 and `patch`.

The patches expect a board that already connects UART1 to a character device named `micom`. They do not apply to this repository's `rom/medianav.c`, which has no UART1 model.

## Build

Run the offline model tests with a C11 compiler from the lab root. They need no ROM.

```sh
sh rom/bluetooth/test.sh
```

The tests cover wire framing, CRC rejection, controller commands, a mismatched PIN, channel setup and the AT dialogue. All modes run the same checks before linking. Follow the [boot guide](../../docs/firmware/build.md#test-the-original-bluetooth-service) to test the dashboard with the stock service.

| Build mode | Guest behavior |
| --- | --- |
| `passive` (default) | UART0 transmits to a sink. Blue starts but cannot initialize its controller. |
| `peer` | Blue configures a simulated controller. The offline phone initiates a connection when the user makes the receiver discoverable. |
| `camera` | Passive UART0 with the rear camera fixture. Blue can restart and take the foreground. |
| `camera-peer` | The rear camera fixture with the simulated Bluetooth controller. |

## How to read the trace

1. **UART and BCSP.** The driver fills alternating TX descriptors. The DMA current pointer must advance on completion or the second write lands in the previous buffer. The peer sends RX bursts of up to 384 bytes and signals an idle interrupt. It accepts both UART divisors observed during initialization. [The framing code](trace.c) checks link packets, acknowledges sequence numbers and advertises the initial HCI command credit.
2. **Controller startup.** The guest reads build information, writes volatile settings and requests a warm reset. The second BCSP exchange precedes [HCI initialization](hci.c). The BCCMD identifiers match the [BlueZ CSR definitions](https://kernel.googlesource.com/pub/scm/bluetooth/bluez/%2B/5.43/tools/csr.h). The dashboard must receive a readiness response and a paired count of zero.
3. **Association.** The [synthetic phone](phone.c) waits for inquiry and page scan. Blue must accept the ACL connection and answer a PIN request. Only a matching test PIN produces the synthetic link notification. The controller models event outcomes in memory. It implements neither radio traffic nor cryptographic pairing. The disposable lab PIN and token must never be used on hardware.
4. **Service connection.** Blue looks up the Audio Gateway record over SDP, configures RFCOMM on a separate L2CAP channel and opens the [hands-free service](hf.c). The test requires the BRSF, CIND and CMER exchange and the subsequent successful Blue notification received by the dashboard. A failed result carries the same event number with a nonzero status.

5. **Music.** The [media peer](media.c) negotiates AVDTP and sends SBC joint stereo at 48 kHz. An empty answer to Blue's additional 128-bit SDP search lets discovery finish. AVCTP carries AVRCP pass-through commands. The test checks both press and release for pause, next, previous and play.
6. **Calls.** The guest receives an incoming call over HFP. Blue accepts a [synchronous voice link](sco.c). The emulated controller supplies a tone to PSC0 capture. The original manager bridges it to the speaker path and sends microphone samples to PSC0 playback. The test checks at least one second of PCM in each direction and measures 800 Hz voice and 1 kHz music on both speaker channels and a 500 Hz microphone component in the uplink.
7. **Link loss.** The optional `bt-control` socket pair accepts `C` to ring and `D` to drop the ACL link. Use `L` to drop the link and keep the phone out of range until `R`. Only the guest can initiate reconnection. The second loss must produce a page timeout, a failure notification and a new connection request from AppMain. The controller checks that the guest returns the disposable token before processing any deferred L2CAP connection request. No second PIN exchange is allowed.

## Limits

The fixture models the command subset used by this guest, one phone and one ACL handle. Use a fresh QEMU process and a disposable disk for each cold boot. It accepts complete L2CAP frames, one SBC configuration and a single call. There is no general packet-loss recovery, UART timing model, radio link, air codec or contact database. The traces establish the digital audio path in the emulator only.
