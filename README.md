# Tado Bridge Firmware

A bridge framework for tado's radio devices, with the protocols that connect it to a smart home, made to run on more than one board. The first board is tado's own Internet Bridge (IB01), whose software it replaces. An ESP32-S3 is the second.

It grew out of the work of Achim Vandierendonck, see [Origins](#origins).

**Nothing added here since v0.1.0 has run on real hardware.** For a bridge that has to work, use the original project's [v0.1.0](https://github.com/aavdiere/tado-bridge-firmware/releases/tag/v0.1.0).

This is heavily AI-assisted work. The code and the documentation were written largely with AI assistance, under the direction of the project owners. Behavior was checked with automated tests, and on a real bridge only where the [Status](#status) section says so.

This project is not affiliated with tado. tado is a trademark of its owner. The name is used only to describe the hardware this firmware targets.

## Contents

- [What it is](#what-it-is)
- [Status](#status)
- [Requirements](#requirements)
- [Install](#install)
- [Safety](#safety)
- [Documentation](#documentation)
- [Development](#development)
- [Origins](#origins)
- [Licence](#licence)
- [FAQ](#faq)

## What it is

- **The framework** ([`bridge/`](docs/bridge-framework.md)) knows the home: its zones, devices, hot water and schedules. It can stand beside a server, or run the home by itself. It needs nothing of the board but the functions of one header.
- **The protocols** connect it to others: tanoclo or tado's cloud ([`src/server/`](docs/server-api.md)), [Matter](docs/matter.md) and [HomeKit](docs/homekit.md).
- **The boards** bring the radio, the storage and the network.

```mermaid
flowchart LR
  D["tado devices"] <-- "868 MHz" --> B["Board: radio, storage, network"]
  B <--> F["Bridge framework"]
  F <--> S["Server: tanoclo or tado's cloud"]
  F <--> M["Matter"]
  F <--> H["HomeKit"]
```

What an image has is chosen when it is built ([`docs/build.md`](docs/build.md)). By default it has the server's connection alone. A server and HomeKit can go together. Matter is so far only for a bridge without a server.

| Board | Chips | State |
| :--- | :--- | :--- |
| tado Internet Bridge (IB01) | STM32F411, CC110L radio, ENC28J60 Ethernet, 2 MB of flash | Has everything below. Its code is still in `src/` |
| ESP32-S3 | With a CC1101 or an SX1262 radio, Wi-Fi | A first step, run in an emulator only, and the SX1262 on a simulated chip. The radio only listens, so no device can use it yet ([`boards/esp32s3/`](boards/esp32s3/README.md)) |

## Status

Experimental. Keep a way to control the heating by hand.

**Tested on a real bridge, in v0.1.0.** One IB01, on a test network of its own, by the original project (details and evidence: [`docs/history/status.md`](docs/history/status.md), [`docs/decisions-history.md`](docs/decisions-history.md)). The code of most of this has changed since, and has not been tested on a bridge again:

- A TLS and WebSocket session to tanoclo.
- Pairing any tado device on channel 16, opened by the bridge button or by the server. The window lasts 120 s.
- Downlinks to devices with CSL wake trains.
- Polite spectrum access (listen before talk, transmit-on and transmit-off limits) with an airtime budget; a mode with a plain 1 % duty cycle is a build option.
- Frame Pending follow-ups.
- Zone plane answers and relay.
- A device list in flash, up to 64 devices.
- Over-the-air self-update with automatic rollback.
- Factory reset.

**Built since, and tested on a computer only:**

- The bridge framework, with a status page.
- A bridge without a server, with zones, schedules, a config page and updates from it (`SERVER_MODE=none`).
- HomeKit (`HOMEKIT=1`).
- Matter with up to five apps (`SERVER_MODE=none MATTER=1`). It runs against Home Assistant's server and the official controller on a computer. **Not to be flashed yet.**
- The first step to an ESP32-S3.
- Smaller device tables, in every image. They change code that sends to the devices, and what a bridge has to show is in [`docs/boards/ib01/memory-savings.md`](docs/boards/ib01/memory-savings.md#6-before-it-goes-on-a-bridge).

**Limits:**

- The stock network is not imported. Every device must be re-paired to the new network.
- One bench unit was tested. Other IB01 units may differ.
- Images are not signed. An update is checked by SHA-256. From a server it comes over TLS, whose trust is the server's certificate. With no server it comes from the unlocked config page, which is not encrypted ([`SECURITY.md`](SECURITY.md), "Image trust").
- tanoclo needs changes that are on a fork, branch `bridge-pairing-support` at <https://github.com/aavdiere/tanoclo>, until upstream tanoclo merges them (#38 of the original project).

The stage-by-stage development history up to v0.1.0 is in [`docs/history/status.md`](docs/history/status.md).

## Requirements

For the IB01:

- An IB01 bridge, opened to reach the SWD test points.
- An ST-Link (V2) and a Tag-Connect TC2050 cable or wires to the test points.
- OpenOCD, `arm-none-eabi-gcc`, CMake and make. The bench uses `arm-none-eabi-gcc` 16.2.0, CMake 4.5.1 and OpenOCD 0.12.0.
- A running tanoclo server (the fork branch above), reachable from the bridge over Ethernet.

## Install

For the IB01, and at your own risk, as an image from this repository has not run on a bridge. In short: back up the stock firmware, set up tanoclo and its certificates, build, flash the bootloader and the application over SWD, write the identity record and the server record, then pair the devices. The step-by-step guide is [`docs/boards/ib01/install.md`](docs/boards/ib01/install.md). Read it completely before you open the bridge.

## Safety

- **Back up first.** Keep the full dump of the stock internal and external flash. Without it you cannot go back. The dump holds your bridge's network key and identity: never commit it, and keep it outside any git repository, for example in `~/ib01-backups/`.
- **Radio rules.** 868 MHz is a short-range-device band with regional rules. The firmware sends on its network's channel only (26 for a new network, as stock tado, or another from 10 to 27 at build time) and keeps a duty-cycle and airtime budget. Beside another tado network choose another channel. You are responsible for following the rules where you live.
- **No warranty.** Flashing can brick the bridge, and recovery needs SWD access.
- **Power.** Power the board from its 5 V USB connection with the ST-Link's 3V3 wire disconnected: the ST-Link's 3V3 sags below what the Ethernet chip needs ([`docs/boards/ib01/install.md`](docs/boards/ib01/install.md), step 1). Never feed it from two sources at once. Do not reconfigure PA13 or PA14 (SWD).

## Documentation

- [`docs/boards/ib01/install.md`](docs/boards/ib01/install.md): step-by-step install guide.
- [`docs/history/status.md`](docs/history/status.md): the stage table, the development history.
- [`docs/README.md`](docs/README.md): index of the design notes.
- [`docs/decisions.md`](docs/decisions.md): every project decision that applies.
- [`docs/boards/ib01/design.md`](docs/boards/ib01/design.md): the design (stack, storage, self-update, server mode).
- [`docs/boards/ib01/hardware.md`](docs/boards/ib01/hardware.md): IB01 hardware, pin map, SWD test points, backup.
- [`docs/build.md`](docs/build.md): build and options.
- [`docs/bridge-framework.md`](docs/bridge-framework.md): the framework, and what a board provides.
- [`docs/matter.md`](docs/matter.md) and [`docs/homekit.md`](docs/homekit.md): the protocols for apps.
- [`boards/esp32s3/`](boards/esp32s3/README.md): a first step to an ESP32-S3, run in an emulator only.

## Development

Build with `make` (see [`docs/build.md`](docs/build.md)) and run the host tests with `make -j4 test`. Clone with `git clone --recursive`.

Contributing rules: [`CONTRIBUTING.md`](CONTRIBUTING.md).

Security reports: [`SECURITY.md`](SECURITY.md).

**Never commit firmware.** A dump of a real bridge holds its network key. Firmware images, flash dumps, captures and keys must never enter this repository. `.gitignore`, `tools/check-no-firmware.sh` and the `no-firmware` GitHub Action enforce it. Enable the pre-commit hook once per clone with `git config core.hooksPath .githooks`, and never bypass it with `git add -f` or `--no-verify`.

**Working with Claude Code.** `CLAUDE.md` gives the project rules, and `.claude/agents/` defines subagents with a fixed model and effort for each kind of task. Mapping per stage: [`docs/history/prototype-plan.md`](docs/history/prototype-plan.md#subagents-per-stage).

## Origins

This project grew out of [aavdiere/tado-bridge-firmware](https://github.com/aavdiere/tado-bridge-firmware) by **Achim Vandierendonck**. The IB01's drivers and bootloader, the radio code, pairing, storage and the server connection began as his work, and much of that code is still his. That project replaces the IB01's software one for one, and its release v0.1.0 was tested on a real bridge.

The framework, running a home with no server, Matter, HomeKit and the ESP32-S3 were added here.

You can support his work on Tipeee:

[![Support on Tipeee](https://img.shields.io/badge/Support%20on-Tipeee-f2545b?style=for-the-badge)](https://en.tipeee.com/achimvandierendonck/)

## Licence

MIT, see [`LICENSE`](LICENSE). Code ported from other projects and third-party components keep their own licences: see [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) and the texts in [`LICENSES/`](LICENSES/).

## FAQ

Written by the original project's owner, about that project.

**Q: Why make it identical to the existing internet bridge instead of simplifying for local use?**

**A:** Having the hardware mapped out, a custom API could be made.
I do feel that having a _stable_ common ground to work around will help development in the long run.
By ensuring the firmware can function as a 1-on-1 copy of the original, maybe even talking to the actual Tado servers, others (such as tanoclo) can implement the server part and have it work together by design.
After that, additional functionality or simpler designs can still be made, knowing that there is an original implementation to reference back to.

**Q: Why make this only using LLMs?**

**A:** Because I can. That's really it. I estimate myself capable of doing all this myself given enough time, but this project was an ideal test case to see how good LLMs have become and for me to learn how to prepare and constrain them. The idea is that, aside from this FAQ section, everything is done using LLMs, up to fixing any mistakes the LLM makes, using another LLM.


