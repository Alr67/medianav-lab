# Existing projects and next experiments

The lab targets the Windows CE 6 MIPS generation of Media Nav Evolution. Version 9.1.3 is a useful starting point for research. Confirm the installed version, hardware revision, display and connected accessories on each unit before assuming compatibility.

## What we can already test

| Project | How it fits | Evidence in this lab |
| --- | --- | --- |
| [QEMU](https://www.qemu.org/download/) | CPU execution, timers, USB host, storage, display surface and audio backends. The lab models the missing board devices. | The [system tests](emulation.md#verify-the-guest) exercise a real CE kernel, Explorer, a synthetic eMMC, USB storage, display, touch and stereo playback. |
| [PocketPC3630 / PocketHLE](https://github.com/SzupoTseng/PocketPC3630) | Fast iteration on a CE application with emulated APIs. | A [frame comparison](development.md#compare-the-mips-and-web-builds) checks the MIPS executable without firmware. |
| [Clang Retro](https://github.com/clang-retro/toolchain) and [wince-sdk](https://github.com/clang-retro/wince-sdk) | Cross-compile small CE applications on Linux. | The dashboard, storage probe and waveOut probe run in the guest. The full LG SDK is outside this build. |
| [minmea](https://github.com/kosma/minmea) | A small C parser for NMEA 0183 sentences. | The [optional GPS dashboard](development.md#read-a-simulated-gps-in-windows-ce) reads synthetic positions through the CE serial driver. The screen test covers signal loss and recovery. |
| [SnurkPlayer](https://github.com/m-a-x-s-e-e-l-i-g/SnurkPlayer) | A standalone GPL player originally aimed at first-generation MediaNav. | The dashboard [launches the unmodified player](development.md#launch-the-player-from-the-dashboard) from eMMC. Tests cover two USB clips, stereo output, removal, return and reinsertion. |
| [Media Nav Android Auto](https://github.com/EllieCZSK/medianav-android-auto) | A separate MIT project for wired phone projection on CE. | The lab runs [four upstream tests](development.md#check-android-auto-components) and the [USB host on MIPS](development.md#exercise-usb-on-mips-without-a-rom). CE tests cover the [USB driver](development.md#return-the-usb-port-to-windows-ce) and [audio module](development.md#test-simultaneous-speech-and-microphone-audio-in-ce). The author's [field notes](https://github.com/EllieCZSK/medianav-android-auto/blob/2104a4322d5b96d3e65e9abd85e091792e55397d/docs/firmware-9.1.3.md) describe a single 9.1.3 vehicle. The [projection demo](projection.md) supports repeated phone connections and USB storage in one CE boot. The lab has not used a physical Android phone. |
| [RT Android Auto for Windows CE](https://github.com/guilhem/rt-androidauto-wince) | A GPL-3.0-only CE transport and Au1300 driver with a separate [receiver core](https://github.com/guilhem/rt-androidauto). | The [optional RT build](rt-androidauto.md) runs the dashboard with a simulated phone or AARE's JVM stack. The guide covers the required CE transfer size and three reproducible session failures. |
| [AARE](https://github.com/prototux/AARE/tree/9a82bb056faf87413f98d423982bdc592669ccd6/aap) | A separate implementation of the phone side of Android Auto. | The [optional JVM check](projection.md#check-against-a-second-phone-implementation) tests certificate refusal, two sessions, media buttons, playback status, the navigation shortcut and return to storage. The separate [Android emulator run](projection.md#project-from-an-android-emulator) opened Auxio and the AndroidX Navigation Sample through the AARE app. CE controlled playback and displayed scripted turns. |

Keep external projects in their own trees. The lab builds adapters against pinned sources and passes local files to external programs. The MIT licence covers the lab's own code. Each external program and its dependencies retain their upstream terms.

## Lessons from other head units

[DrumSlayers' PSA NAC emulator](https://github.com/DrumSlayers/psa-nac-emulator) separates application experiments, system boot and a simulated car. That separation also works here. The board and operating system differ, so the NAC machine and CAN definitions cannot establish how the Renault hardware works.

The [EvoTech source snapshot](https://github.com/yosicovich/MediaNavMods) documents ideas for the 9.1.3 interface. Its author describes an incomplete recovery and non-commercial reuse conditions. The [test kernel](emulation.md#check-the-input-first) comes from a separate reconstruction. Keep these inputs outside the lab's own source tree.

[MAXmade](https://github.com/m-a-x-s-e-e-l-i-g/MediaNav-to-Evolution-Upgrade) targets first-generation MediaNav hardware and explicitly excludes factory Evolution units. [AutoKitMIPS](https://github.com/debeliakvitalii-ux/AutoKitMIPS-LAN2100) targets a CE 5 LAN2100 with an external adapter. Neither project establishes a working CarPlay setup for a factory Evolution running 9.1.3.

## What to explore next

| Experience | Next useful evidence | What it depends on |
| --- | --- | --- |
| Phone projection | Measure sustained video, touch latency and microphone cadence on a bench unit. Confirm that the previous audio source returns after disconnect. | The [emulator checks](projection.md#run-the-checks-without-a-display) cover the digital path. A real phone, the matching media components and LG audio routing need separate tests. |
| Everyday controls | Have a passenger try choosing a preset, changing contrast and returning home in the [offline demo](../README.md#try-the-dashboard). Record missed taps and confusing labels. | No firmware. Start with the family's common tasks. |
| LG home screen and radio | Identify the launcher, applications and required resources in an authorized backup. Boot a disposable copy and record the first missing dependency. | Matching application storage and a model of the relevant controller responses. The CE kernel alone lacks the factory applications. |
| Media and calls | Test focus loss during playback, including how an interruption should hand control back to the previous screen. | Radio routing, microphone, Bluetooth and amplifier control require separate evidence. A valid PCM stream covers only the digital output path. |
| Maps and guidance | Check the navigation shortcut with the family's preferred phone and app. Revisit [offline maps](https://renault-mapupdate.naviextras.com/) if the family needs navigation without a phone. | The [Android test](projection.md#results-with-android-9) uses a scripted route. Google Maps has not run in this setup. |
| Vehicle integration | Start from the [CAN data available in 9.1.3](micom.md). Model a controller only from documented interfaces or authorized observations. Check camera priority, steering buttons, power loss and recovery on a spare bench unit. | Exact hardware, wiring and a recovery method independent of the normal UI. |

A test on a PC cannot establish safe behaviour while driving. The project currently provides no procedure for modifying a car.
