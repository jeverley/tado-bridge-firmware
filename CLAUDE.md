# tado-bridge-firmware

A bridge framework for tado's devices (`bridge/`), with protocols (a server, `matter/`, HomeKit), for more than one board. The first board is the tado Internet Bridge (IB01): STM32F411 + CC110L radio + ENC28J60 Ethernet + MX25R1635F flash, with its code in `src/`. The second is an ESP32-S3 (`boards/esp32s3/`). It began as a fork of aavdiere/tado-bridge-firmware. The fork owner has no bench, so nothing since v0.1.0 has run on hardware (`docs/README.md`, "Project decisions").

## Start here

- `docs/README.md`: index of the design notes and every project decision.
- `docs/open-questions.md`: what is still open, with a status summary at the top.
- `docs/test-bench.md`: bench setup, what Claude may do on hardware, and how the stock network is protected.
- `docs/hardware-plan.md`: the way to real hardware. The plan of each part is in its own note.
- `docs/prototype-plan.md` and `docs/status.md`: the stages up to v0.1.0, as history. Their milestones and issue numbers (`#N`) are the original project's. This repo has no issues.
- Source citations such as `freedo/...`, `tanoclo/...`, `Tado_Hardware_Teardown.wiki/...` refer to sibling folders of this repo (`../freedo`, `../tanoclo`, ...).

Before changing code, read the docs for that part, found through `docs/README.md`. For anything in `bridge/`, start with `docs/bridge-framework.md` and `docs/bridge-interfaces.md`, and add `docs/coordinator.md` for rooms, schedules and `SERVER_MODE=none`. If the docs and the code disagree, say so before building on either.

## Hard rules

- **Never commit firmware, flash dumps, captures or keys.** A dump of a real bridge holds its network key. `.gitignore`, `tools/check-no-firmware.sh` and the `no-firmware` CI job enforce this. The pre-commit hook needs `git config core.hooksPath .githooks` once per clone. Never use `git add -f` or `--no-verify` to get around them.
- **This repo is public.** Check content before every push. **Push permission (owner, 2026-11-14):** Claude may always push, as long as `tools/check-no-firmware.sh` has been run and passed on what is being pushed. Backups of the bridge belong outside any git repository, for example `~/ib01-backups/`.
- **Bench permission (owner, 2026-11-11):** Claude may flash and test the bench bridge (ST-Link + Ethernet + RTL-SDR), within the gates in `docs/test-bench.md`: P0 done first, never change option bytes without asking, verify every write, and get a `fw-reviewer` "safe to flash" verdict before radio-transmit (P5) or bootloader (P7) code. Since 2026-11-17 the transmitter is on in committed code (`RADIO_TX_ALLOWED` is a build option, default 1), so every default image counts as radio-transmit code and needs that verdict before it is flashed; `make RADIO_TX_ALLOWED=0` builds a receive-only image.
- **Channels** (fork owner, 2026-12-28; was: never transmit on channel 26). In the code no channel is special: the bridge sends on its network's own channel and no other, and a new network goes on 26, as tado's do, unless the build names another (`src/txgate.h`). For the bench:
  - **Nothing that sends on channel 26 is flashed or run near a live tado network without the owner's approval and a `fw-reviewer` "safe to flash" verdict for it.** Look at the channel of the network record as well as the image's: a bridge with a network stays on that one's.
  - **For tests within range of a live network choose channel 16** (`make RADIO_NET_CHANNEL=16`, before the first pairing). The fork owner's live network heats a home.
  - Never ACK or answer frames not addressed to our EUI-64 (a Neighbor Solicitation for our own address under our network key counts as addressed to us; owner decision 2026-12-16, #88), with one exception: inside a pairing window (opened by the owner via button, tanoclo or the tado app, at most 120 s, logged), the bridge answers any tado device's Beacon Request, as stock does (owner decision 2026-12-10, P10).
  - The limits on time on air and listening first stay as they are, on every channel. Keep SDR captures out of git. Details: `docs/test-bench.md`.
- **Stock firmware on the bench** needs the owner's approval first. **P8.2 exception (owner, 2026-12-07; ENDED 2026-12-09 by the owner after step 6 (#58)):** the bench bridge may run its own patched stock firmware from the P0 backup, which transmits as stock on its own channel 26 (the owner's live setup is different hardware, not that network), and the spare may pair to it; plan and limits in `docs/stock-capture-plan.md`. It covered the stock image only.
- **HomeKit coprocessor (MFI337S3959, probably PB6/PB7): read and sign only** (fork owner, 2026-12-21; was: never drive its I2C bus). Only an image built with `HOMEKIT=1` may drive the bus, and only to read the chip (versions, device ID, certificate, status), write a challenge, read the signature and put it to sleep, as the stock firmware does at every HomeKit pairing. Nothing else is written to it, and its contents stay as shipped. Every other image never touches the bus. Design: `docs/homekit.md`.
- **IB01 safety:** power over USB with the ST-Link's 3V3 wire disconnected (owner decision, 2026-11-14: the ST-Link 3V3 sagged below the ENC28J60's minimum; never feed the board from two sources at once); never reconfigure PA13 or PA14 (SWD); no NRST on the test points, so flash with OpenOCD, not `st-flash --connect-under-reset`. Details: `docs/hardware.md`, `docs/prototype-plan.md`.

## How much to check

- **In this order:** the tests of the changed files while working, then the review if one is due, and then one full round. A review leads to changes, so a full round before it only has to run again.
- **Ask before the long checks** (fork owner, 2026-12-30). Before the final review, the runs with real apps and `tools/check-all.sh`, put every open point to the owner in one message and wait for the answer: known gaps, trade-offs that Claude chose, limits, and anything that the final report would list as "worth knowing". The answers can change the code, and the long checks would then have to run again. With nothing open, go on without asking.
- **While working:** the tests of the files that changed, such as `make -C tests/host run-test_store`. Add a test for each change of behaviour.
- **Before each push of code:** `tools/check-all.sh`, once. It runs all host tests with the layer and parts checks, all six images and the Matter one (which sends commands, `BRIDGE_SEND=1`), `tools/ack-path-diff.sh` for each, and the emulator test if ESP-IDF is loaded.
- **When storage, radio or what a device is sent has changed:** also break the new code on purpose, and one `fw-reviewer` review when the feature is finished. After a fix, it reviews only the difference.
- **When Matter code that takes in messages has changed** (`matter/`): also a few minutes of the fuzzer before the push (`tests/host/matter/fuzz.sh`). It sees a read past the end of a message that the normal tests can miss, as their compiler may leave that read out (fork owner, 2026-12-25).
- **Runs with real apps** (`tests/host/matter/`, about 7 minutes for all, side by side). While working, run only the one that the change affects. Run all of them once, when the code is finished and reviewed, before the push (fork owner, 2026-12-25). Not beside `tools/check-all.sh`, as they count seconds.
- **If a late fix changes the code after that,** run `tools/check-all.sh` again and the runs with real apps that the fix can affect, and say in the report which were not repeated.
- **Before flashing:** `tools/check-all.sh` with ESP-IDF loaded, so that nothing is left out, and the three ESP32-S3 builds of `boards/esp32s3/README.md` (CC1101, and SX1262 for Heltec's V4 and for the XIAO, each with Wi-Fi), which the emulator test does not compile.
- **Docs only:** nothing more than `tools/check-no-firmware.sh`, which every push needs.

## Docs conventions

- One Markdown file per topic in `docs/`, listed in `docs/README.md`.
- Cite every factual claim with a path and line number. Tag claims **[V]** measured on hardware, **[D]** documented, **[I]** our inference.
- Change the docs in the same commit as the code, including the target drawing in `docs/bridge-interfaces.md` when the design changes. Draw diagrams in Mermaid.
- Record conflicts between sources instead of silently picking one. Record owner decisions in `docs/README.md` under "Project decisions".
- Update docs as findings arrive. **Each subject has one home** (`docs/README.md`, "Where each subject belongs"): state a fact and what is built there, and link to it from elsewhere. A decision that replaces an older one is marked on the older one in the same commit.

## Delegate work to the matching subagent

Pick the subagent by the task, not by the stage. Each one has its own model and effort set in `.claude/agents/`. Delegate one coherent task per subagent call, and give it the relevant docs. Do not switch models in the middle of a task.

| Task | Subagent | Model, effort |
| :--- | :--- | :--- |
| Project setup from `stm-template`, CMake, build scripts, simple GPIO (LEDs, button), routine code | `fw-routine` | Sonnet, medium |
| Clock tree, CC110L driver, ENC28J60 driver, lwIP port, mbedTLS config, entropy, storage records | `fw-driver` | Opus, high |
| freedo MAC and 6LoWPAN port, ACK timing, pairing, wake trains; bootloader, self-update, rollback | `fw-critical` | Opus, high |
| Behaviour-preserving clean-up of the whole repository (P8), in small commits | `fw-critical` (reviewed by `fw-reviewer`) | Opus, high |
| Review before anything is flashed, and of any change to bootloader, storage format or radio timing | `fw-reviewer` | Opus, high, read-only |
| RTL-SDR: channel scans, GFSK demodulation, frequency offset, ACK and beacon timing over the air | `rf-bench` | Opus, high |
| Reading long RTT logs, OpenOCD output, logic captures, size reports | `log-reader` | Haiku, low, read-only |
| Docs upkeep, commit messages | `docs-keeper` | Sonnet, low |

The main session coordinates: it talks to the owner, splits the work, delegates, and checks the results. Anything the owner must do by hand (cabling, probing, pressing buttons) is asked of the owner. Flashing and testing on the bench are allowed within `docs/test-bench.md`.

Refusals from safety filters have come up on firmware-dumping and key-extraction wording. Frame tasks as what they are: interoperability work on the owner's own device and own network key.
