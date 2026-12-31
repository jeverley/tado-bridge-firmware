# Design notes

Research and design notes for the bridge framework, its protocols and its boards. This file is the index.

## Where each subject belongs

Each subject has one home. Every other note links to it and does not repeat its state, so that one change is made in one place (fork owner, 2026-12-30).

| Subject | Home |
| :--- | :--- |
| What runs on real hardware, and what a user can rely on | Root [`README.md`](../README.md), "Status" |
| What of the framework is built | [`bridge-interfaces.md`](bridge-interfaces.md), "The target" |
| What a board provides, and how many functions | [`bridge-interfaces.md`](bridge-interfaces.md), "The board" |
| Schedules, on the page too | [`schedules.md`](schedules.md) |
| When a manual change ends, and the timer | [`integration-api.md`](integration-api.md), "Step 4: targets and modes" |
| Home and away, open window | [`integration-api.md`](integration-api.md), "Home and away" and "What tado's API teaches" |
| Zones, controllers, the wireless receiver, updates with no server | [`coordinator.md`](coordinator.md) |
| The way to real hardware | [`hardware-plan.md`](hardware-plan.md) |
| What nobody knows yet | [`open-questions.md`](open-questions.md) |
| Decisions | [`decisions.md`](decisions.md). A replaced one moves to [`decisions-history.md`](decisions-history.md) and says by what |

**History, and no rules for today:** all of `docs/history/`, and `decisions-history.md`.

## Source repos

Citations such as `freedo/docs/PROTOCOL.md:1305` are relative to a working folder that holds these repos side by side:

| Repo | What it is |
| :--- | :--- |
| `freedo/` | Coordinator for tado V3+ 868 MHz devices: Go daemon, ESP32 + CC1101 radio, Home Assistant integration. |
| `tanoclo/` | Self-hosted Tado backend: REST/WebSocket server, patched Internet Bridge, ESP32 + SX1276 sniffer and emulator. |
| `Tado_Hardware_Teardown/` | Teardown material: logic captures and an over-the-air protocol dissector for Wireshark. |
| `Tado_Hardware_Teardown.wiki/` | Wiki for the teardown: CC110L registers, RF parameters, board analysis, link protocol. |
| `HomeKitADK/` | Apple's open-source HomeKit Accessory Development Kit (Apache 2.0): the HomeKit protocol, its platform layer and the MFi coprocessor interface. |

## Conventions

- One Markdown file per topic, created when the topic comes up and listed in the table below.
- Every claim about hardware, tado's protocol or another project cites its source as a repo-relative path (e.g. `freedo/docs/PROTOCOL.md`), with a line number where useful. Our own code is named by file and function.
- Mark each claim's status: **verified** (seen on hardware), **documented** (stated in a repo or its docs), or **inferred** (our own reasoning).
- When repos disagree, record the conflict rather than picking one silently.
- Update notes as findings arrive, not at the end of the work.
- Datasheet PDFs, their text extracts (`boards/ib01/datasheets/*.pdf`, `boards/ib01/datasheets/*.txt`) and firmware dumps are kept locally only and never committed.

## Topics

Names are unique, so a note may name another without its folder.

### For every board

| File | Covers |
| :--- | :--- |
| [`decisions.md`](decisions.md) | Every decision that applies, by topic. |
| [`decisions-history.md`](decisions-history.md) | Decisions that are done, ended or replaced. |
| [`open-questions.md`](open-questions.md) | Master list of what is still required for the IB01 firmware. Start here. |
| [`server-api.md`](server-api.md) | Bridge-to-server API the firmware must implement. |
| [`radio-runtime.md`](radio-runtime.md) | How to drive the CC110L after init: RX, TX, ACKs, wake trains, anchors. |
| [`polite-access-plan.md`](polite-access-plan.md) | Plan (owner, 2026-12-15): cut radio traffic and build EN 300 220 polite spectrum access (LBT) behind `RADIO_PSA`; requirements, gaps, airtime model, stages S2-S5, decisions. |
| [`build.md`](build.md) | Build, flash (OpenOCD) and RTT log commands. |
| [`bridge.md`](bridge.md) | The bridge framework, off by default: what the bridge keeps of its devices, its interface, how it is fed beside a server and how commands go out, what is kept over a restart. Host-tested only. |
| [`homekit.md`](homekit.md) | HomeKit on the bridge framework (`HOMEKIT=1`): Apple's ADK, how it fits the IB01, the MFi coprocessor, setup code, what a controller sees, stages, open questions. Host-tested only. |
| [`matter.md`](matter.md) | Matter on the bridge with no server, in place of HomeKit (`MATTER=1`): how zones, devices and hot water show, pairing, schedules and which apps can write them, what it asks of the framework, what is measured, the steps, what Matter 1.7 would change. Pairing, zones, devices, hot water, weekly schedules, five apps that stay over a restart and their place on the config page are built. |
| [`coordinator.md`](coordinator.md) | Running the network with no server (H6): what a server does today, how the bridge takes it over, adopting a network without pairing again, stages and open decisions. H6.0 and H6a are built, host-tested only. |
| [`tado-app-flows.md`](tado-app-flows.md) | The tado app's flows for adding and removing a device, rooms, the measuring device and the Zone Controller, with its limits, compared with this bridge. Each room of the app has a Zone Controller or none, as each zone has here. |
| [`boiler-connection.md`](boiler-connection.md) | How a Zone Controller is connected to the boiler: tado's connections and codes, who sets them, the highest water temperature, and what this bridge does with no server. |
| [`zone-controller-flows.md`](zone-controller-flows.md) | How a zone's demand reaches its Zone Controller, and what happens when either changes, is removed or falls silent. Marks what is documented and what is inferred, against tado's server. Agreed and built, not on hardware yet. |
| [`schedules.md`](schedules.md) | Schedules with no server (H7): how the bridge keeps and runs each zone's week, the devices' own copy, how a manual change ends, the steps. H7a, the bridge running the week, is built and host-tested; a week is entered on the config page. |
| [`bridge-framework.md`](bridge-framework.md) | Steps 1 to 4 of 5 built: the bridge framework for this firmware and an ESP32, and how a server plugs in. Folder layout, the one port interface, steps. |
| [`hardware-plan.md`](hardware-plan.md) | The way to real hardware, for the ESP32-S3 and the IB01: what is needed, the steps, what to settle. |
| [`heating-setup.md`](heating-setup.md) | What controls the heating and the hot water, what measures a room, and which settings belong to what. The model, typical homes, the zone rules, the plan with what is built, and what was never seen on hardware. |
| [`config-page.md`](config-page.md) | A page on the bridge for setting up zones, devices and schedules with no server, built and host-tested, not on hardware: what it offers, what it shows before it is unlocked, unlocking it with the bridge's button, what protects it, the IB01 and the ESP32, the steps. |
| [`pairing-journey.md`](pairing-journey.md) | Agreed and built, host-tested and run with real Matter apps on a computer, not on hardware: a device that pairs gets a zone of its own at once, with no server. The rules, why no schedule is made by itself, the limit of 10 zones on a Zone Controller, an idea for larger homes, the questions for the owner. |
| [`integration-api.md`](integration-api.md) | The API for other programs, such as a Home Assistant integration, on a bridge with no server. The key, reading the home, changing the set-up and schedules, and setting temperatures with a duration are built. The requests, what protects them, why it is not tado's own API, home and away as a later step, memory measured, the steps and what was decided. The config page uses it too. |
| [`debug-log.md`](debug-log.md) | The ESP32-S3 as a listener to a home's own tado network, which logs its messages to confirm what devices and tado's server send (built, run in an emulator only). And a design, not built: a log of this bridge's messages with private details hidden, to attach to an issue. |
| [`local-apps.md`](local-apps.md) | What a local protocol such as Matter gets from the framework: records that stay over a restart, its apps on the config page, and one rule for a quiet device. |
| [`bridge-interfaces.md`](bridge-interfaces.md) | What the bridge framework offers and needs. The target's diagram, which is kept up to date, what of it is built, and its steps. Below it, what is built in detail: the framework's core in every image, one interface to the board, and a server's connection (`src/server/`) on the framework. |
| [`radio.md`](radio.md) | 868 MHz PHY, CC110L registers, frames, coordinator behaviour, repo conflicts, reuse. |

### The IB01

| File | Covers |
| :--- | :--- |
| [`install.md`](boards/ib01/install.md) | Step-by-step install for a new user: backup, build, flash, identity and server records, tanoclo, pairing, updates, going back to stock. |
| [`hardware.md`](boards/ib01/hardware.md) | IB01 components, pin map, RF path, handling. |
| [`cc110l-vs-cc1101.md`](boards/ib01/datasheets/cc110l-vs-cc1101.md) | CC110L against CC1101, and what carries over from freedo. Datasheet PDFs and text extracts are kept locally in `boards/ib01/datasheets/`, not in git. |
| [`read_ib01_system_areas.tcl`](boards/ib01/tools/read_ib01_system_areas.tcl) | Read-only OpenOCD script for option bytes, OTP and unique ID. Superseded by `tools/backup.sh` (install guide, step 2), which reads these areas with the full backup. |
| [`test-bench.md`](boards/ib01/test-bench.md) | Bench setup (ST-Link, Ethernet, RTL-SDR), what Claude may do on hardware, protecting the stock network. |
| [`memory-savings.md`](boards/ib01/memory-savings.md) | Where the firmware can use less memory, part by part: what each saving gives and costs, what was looked at and left alone, and what the owner chose. |
| [`design.md`](boards/ib01/design.md) | Firmware design proposals. Persistent storage, entropy, software stack, self-update and first flash. |

### The ESP32-S3

Building and flashing: [`boards/esp32s3/README.md`](../boards/esp32s3/README.md).

| File | Covers |
| :--- | :--- |
| [`esp32-radio.md`](boards/esp32s3/esp32-radio.md) | A CC1101 radio on the ESP32-S3. Receiving is built and has run in an emulator only; sending is a plan. Wiring, what carries over from the IB01, answering in time, a listen-only first test. |
| [`sx1262.md`](boards/esp32s3/sx1262.md) | The newer SX1262 radio on ESP boards, with Semtech's driver. The listening image is built and has only met a simulated chip; sending is a design. Answering in time, the missing frequency reading, the transmit guard, hardware, steps. |

### History

Finished plans and records. No rules for today.

| File | Covers |
| :--- | :--- |
| [`status.md`](history/status.md) | Development history, stage by stage (P0-P12). |
| [`frame-pending-trial.md`](history/frame-pending-trial.md) | Frame Pending coalescing trial (S3-5, C4, #76): design, timing, bench result. |
| [`bench-radio.md`](history/bench-radio.md) | Bench radio and over-the-air records: channel scan, demodulator, stock network reference, first transmit, pairing, ACK timing, joiner report, P7.1 channel 26 plan (split off `test-bench.md`, 2026-12-15). |
| [`bench-flash-update.md`](history/bench-flash-update.md) | Bench flash, bootloader, update and identity records: flash work during traffic, bootloader, self-update, identity v2, P8 images, power cut, batch C, P8.2 step 6 (split off `test-bench.md`, 2026-12-15). |
| [`release-pass-v0.1.0.md`](history/release-pass-v0.1.0.md) | v0.1.0 release bench pass (#98): gcc-13 image, SDR, OTA, rollback, release .bin flash. |
| [`test-bench-p10.md`](history/test-bench-p10.md) | P10 stage 3 bench log and lessons (split off `test-bench.md`). |
| [`p71-results.md`](history/p71-results.md) | Stage P7.1 (#20) results on channel 26: receive-only baseline, runs A1 (LBT on) and B (LBT off), the move back to channel 16. |
| [`pan43-results.md`](history/pan43-results.md) | Own PAN ID (#43) bench results: the spare accepts only PAN `0xABCD`; what stays in the code. |
| [`repair42-results.md`](history/repair42-results.md) | Re-pair of a known device (#42): anchor drop on re-pair, bench run r4, the remaining attempt-1 miss. |
| [`direct-cloud-plan.md`](history/direct-cloud-plan.md) | Plan (P8.1): connect to tado's cloud in place of tanoclo. Built, `SERVER_MODE=tado`. |
| [`any-device-plan.md`](history/any-device-plan.md) | Plan (P10): pair any device, and a device list in flash. Built. |
| [`stock-capture-plan.md`](history/stock-capture-plan.md) | Plan (P8.2): run the bench bridge's stock firmware through tanoclo to close gaps in the protocol. Done. |
| [`stock-capture-results.md`](history/stock-capture-results.md) | Stage P8.2 results: desk work, saved state, review (stock bootloader descriptor format, tanoclo CRC bug), flashing the stock image, captures A-C, step 6 and step 7 (#59) bench checks, write-up check (#57). |
| [`prototype-plan.md`](history/prototype-plan.md) | Staged prototype plan P0-P9 (with P7.1 and P8.1) based on `stm-template`, with GitHub progress tracking. |
| [`companion.md`](history/companion.md) | Replaced by `integration-api.md`, not built. Entering schedules from Home Assistant (H7c), a design: sharing Home Assistant's HomeKit pairing, the three characteristics and their messages, the companion integration, the steps. |
| [`cleanup-p8.md`](history/cleanup-p8.md) | P8 clean-up survey (#32): baseline sizes, rules per commit, the ordered #33 commit list, #34 proposals, progress by module. |
| [`open-questions-v0.1.0.md`](history/open-questions-v0.1.0.md) | What the prototype settled, and the closed rows of `open-questions.md`. |

## Project decisions

In files of their own since 2026-12-31: [`decisions.md`](decisions.md) has what applies, by topic, and [`decisions-history.md`](decisions-history.md) what is done, ended or replaced.
