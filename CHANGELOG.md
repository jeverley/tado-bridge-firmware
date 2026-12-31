# Changelog

Notable changes to the firmware, newest first. The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and versions follow [Semantic Versioning](https://semver.org/). Versions below 1.0 are experimental.

When a version is tagged, its section below becomes the release notes on GitHub.

## [Unreleased]

Nothing in this section has run on a real bridge or board.

### Added

- The bridge's model, a build option that is off by default (`BRIDGE_MODEL=1`): the bridge keeps what its devices report and shows it on a read-only status page on port 80. `STATUS_PAGE=0` leaves the page out. See [`docs/bridge.md`](https://github.com/jeverley/tado-bridge-firmware/blob/main/docs/bridge.md). Tested on the host only.
- `SERVER_MODE=none`, a build without a server: the bridge answers its devices itself and keeps their zones and schedules, for up to 25 wall thermostats and wireless receivers. See [`docs/coordinator.md`](https://github.com/jeverley/tado-bridge-firmware/blob/main/docs/coordinator.md). It sends a device commands, such as a new temperature, only if built with `BRIDGE_SEND=1`, which is off by default. Tested on the host only.
- With no server, a config page on port 80 for zones, devices, schedules and hot water, unlocked with the bridge's button. See [`docs/config-page.md`](https://github.com/jeverley/tado-bridge-firmware/blob/main/docs/config-page.md).
- With no server, a device that pairs gets a zone of its own by itself, or waits on the config page if the bridge cannot tell which. See [`docs/pairing-journey.md`](https://github.com/jeverley/tado-bridge-firmware/blob/main/docs/pairing-journey.md).
- With no server, an API for other programs in the home network, with a key that is made on the config page. It reads the home, changes its set-up and schedules, and sets temperatures. See [`docs/integration-api.md`](https://github.com/jeverley/tado-bridge-firmware/blob/main/docs/integration-api.md).
- With no server, temperatures can be set by hand on the config page and over the API, until the schedule's next change, for a duration, or until changed. Needs `BRIDGE_SEND=1`.
- With no server, updates from the unlocked config page, with the file `tado-bridge.update` that the build makes. The previous image comes back if the new one does not run for a minute with its network up. There is no signature: who may change the home may update the bridge.
- HomeKit, a build option that is off by default (`HOMEKIT=1`), on top of the bridge framework. See [`docs/homekit.md`](https://github.com/jeverley/tado-bridge-firmware/blob/main/docs/homekit.md). Tested on the host only.
- Matter, a build option that is off by default (`SERVER_MODE=none MATTER=1`), with up to five apps. See [`docs/matter.md`](https://github.com/jeverley/tado-bridge-firmware/blob/main/docs/matter.md). Tested on the host only, and not to be flashed yet.
- A first step to an ESP32-S3, which runs the framework in an emulator. Its radio only listens. See [`boards/esp32s3/`](https://github.com/jeverley/tado-bridge-firmware/blob/main/boards/esp32s3/README.md).
- The ESP32-S3 can listen to a home's own tado bridge and log the messages on its config page, to confirm what devices and tado's server send. See [`docs/debug-log.md`](https://github.com/jeverley/tado-bridge-firmware/blob/main/docs/debug-log.md). Tested in an emulator only.
- The ESP32-S3 takes its Wi-Fi details from a phone, and updates from its config page. Tested in an emulator only, except for the Wi-Fi, which is only built.
- The ESP32-S3 works with a second radio, the SX1262, beside the CC1101, on two boards: Heltec's WiFi LoRa 32 V4, whose screen says how to reach the bridge, and Seeed's XIAO kit. Both only listen. Tested with a simulated radio only.

### Changed

- **A new network is on channel 26, as tado's own, and no longer on 16.** A bridge that has a network keeps its channel. After a factory reset the next pairing makes a new network, on 26. Beside another tado network build with `RADIO_NET_CHANNEL=16` (10 to 27 are allowed) before that. The bridge sends on its network's channel only. Gone are `RADIO_ALLOW_CH26` and builds that pair one named device only.
- The device list record is version 3, with a mark for removed devices and each device's tado serial. An earlier image does not read it: after going back to one, its list starts empty and fills again as devices are heard.
- The stored settings can hold a longer value. An earlier image refuses all of them, HomeKit's pairings included, once the rooms set up with no server take more than 512 bytes. It also refuses the zone controllers' settings if one has no highest water temperature.
- The relay keeps a checksum of each device's last message in place of a copy, which saves 6 KB of RAM.
- The bridge asks its device list which devices are the home's, in place of two tables beside it, which saves about 4.3 KB of RAM. A device that a full list of 64 has no place for is sent nothing, not even the server's answers to it.
- When no receive buffer is free, a network packet waits in the Ethernet chip and is no longer dropped at once.
- The server record is read into temporary memory at the start and freed once it is used.

### Fixed

- A server that accepts the connection but never finishes the TLS handshake no longer holds the bridge's session until a restart: after 30 s the bridge closes the connection and tries again.
- The bridge no longer goes deaf until a restart when its radio chip hangs with a full receive buffer.

## [0.1.0] - 2026-12-20

First public release. Experimental: verified on one bench bridge only, on a test network of its own. Keep a way to control the heating by hand.

### Before you start

- Back up the stock firmware and the external flash first, and keep the backup outside any git repository: a dump holds your network key. See [`docs/boards/ib01/install.md`](https://github.com/aavdiere/tado-bridge-firmware/blob/main/docs/install.md).
- The image ships without a server. Write the server record (host, port, CA) with `tools/server/provision.sh` before first use.
- When updating over the air to this image from a build with a built-in CA, write the record before the update: an image that cannot open a session is not confirmed and is rolled back.
- Every device must be re-paired: the stock network is not imported.
- tanoclo needs the changes on the branch `bridge-pairing-support` of <https://github.com/aavdiere/tanoclo> until upstream merges them.

### Added

- TLS and WebSocket session to a self-hosted [tanoclo](https://github.com/tanoclo/tanoclo) server, speaking the stock bridge protocol.
- Server record in external flash: host, port and CA set over SWD with `tools/server/provision.sh`, so one image works with any server (#93).
- Radio link to tado devices on 868 MHz (6LoWPAN on IEEE 802.15.4), on the test channel 16.
- Pairing of any tado device, in a 120 s window opened by the bridge button or by the server.
- Device list in flash, up to 64 devices.
- Downlinks with CSL wake trains, steered to each device's sample phase.
- Polite spectrum access (listen before talk, transmit-on and transmit-off limits) with an airtime budget; a plain 1 % duty-cycle mode is a build option.
- Frame Pending follow-ups: a second message to a device follows its ACK without a new wake train (#76).
- Zone plane: answers to devices' zone pushes, and relay between members of a zone (#65).
- Over-the-air self-update with automatic rollback, safe against power cuts.
- Factory reset.
- Install tools over SWD: `tools/check-connection.sh` (ST-Link and Ethernet check), `tools/backup.sh` (both flashes read twice and compared) and `tools/restore.sh` (writes a full backup back, stock firmware included) (#104).
- `tools/flash.sh` also flashes the release `.bin` files, each at the address its contents show; the records in external flash, the network included, stay.
- Firmware revision 256.1 in the bridge's status to the server: 256 + major, then minor, so it never clashes with a stock version.
- Optional build mode that talks to tado's cloud directly (`SERVER_MODE=tado`), with firmware pushes from the cloud refused.

### Known limits

- HomeKit is not supported; the HomeKit coprocessor is left untouched.
- Images are not signed: an update is checked by SHA-256 and delivered over TLS to your server.
- One bench unit was tested; other IB01 units may differ.

[Unreleased]: https://github.com/jeverley/tado-bridge-firmware/compare/d721fac...HEAD
[0.1.0]: https://github.com/aavdiere/tado-bridge-firmware/releases/tag/v0.1.0
