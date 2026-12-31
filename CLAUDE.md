# tado-bridge-firmware

A bridge framework for tado's devices (`bridge/`), with protocols (a server, `matter/`, HomeKit), for more than one board. The first board is the tado Internet Bridge (IB01): STM32F411 + CC110L radio + ENC28J60 Ethernet + MX25R1635F flash, with its code in `src/`. The second is an ESP32-S3 (`boards/esp32s3/`). It is a project of its own, which began as a fork of aavdiere/tado-bridge-firmware. The fork owner has no bench, so nothing since v0.1.0 has run on hardware (`docs/decisions.md`).

## Start here

- `docs/README.md`: index of the design notes.
- `docs/decisions.md`: every project decision that applies, by topic. Replaced and finished ones: `docs/decisions-history.md`.
- `docs/open-questions.md`: what is still open, with a status summary at the top.
- `docs/boards/ib01/test-bench.md`: bench setup, what Claude may do on hardware, and how the stock network is protected.
- `docs/hardware-plan.md`: the way to real hardware. The plan of each part is in its own note.
- `docs/history/prototype-plan.md` and `docs/history/status.md`: the stages up to v0.1.0, as history. Their milestones and issue numbers (`#N`) are the original project's. This repo has no issues.
- Source citations such as `freedo/...`, `tanoclo/...`, `Tado_Hardware_Teardown.wiki/...` refer to sibling folders of this repo (`../freedo`, `../tanoclo`, ...).

Before changing code, read the docs for that part, found through `docs/README.md`. For anything in `bridge/`, start with `docs/bridge-framework.md` and `docs/bridge-interfaces.md`, and add `docs/coordinator.md` for rooms, schedules and `SERVER_MODE=none`. If the docs and the code disagree, say so before building on either.

## Hard rules

- **Never commit firmware, flash dumps, captures or keys.** A dump of a real bridge holds its network key. `.gitignore`, `tools/check-no-firmware.sh` and the `no-firmware` CI job enforce this. The pre-commit hook needs `git config core.hooksPath .githooks` once per clone, so also at the start of each cloud session. Never use `git add -f` or `--no-verify` to get around them.
- **This repo is public.** Check content before every push. **Push permission (owner, 2026-11-14):** Claude may always push, as long as `tools/check-no-firmware.sh --new` has been run and passed on what is being pushed (it takes every commit that no remote has yet). Backups of the bridge belong outside any git repository, for example `~/ib01-backups/`.
- **Bench permission (owner, 2026-11-11):** Claude may flash and test the bench bridge (ST-Link + Ethernet + RTL-SDR), within the gates in `docs/boards/ib01/test-bench.md`: P0 done first, never change option bytes without asking, verify every write, and get a `fw-reviewer` "safe to flash" verdict before radio-transmit (P5) or bootloader (P7) code. Since 2026-11-17 the transmitter is on in committed code (`RADIO_TX_ALLOWED` is a build option, default 1), so every default image counts as radio-transmit code and needs that verdict before it is flashed; `make RADIO_TX_ALLOWED=0` builds a receive-only image.
- **Channels** (fork owner, 2026-12-28; was: never transmit on channel 26). In the code no channel is special: the bridge sends on its network's own channel and no other, and a new network goes on 26, as tado's do, unless the build names another (`src/txgate.h`). For the bench:
  - **Nothing that sends on channel 26 is flashed or run near a live tado network without the owner's approval and a `fw-reviewer` "safe to flash" verdict for it.** Look at the channel of the network record as well as the image's: a bridge with a network stays on that one's.
  - **For tests within range of a live network choose channel 16** (`make RADIO_NET_CHANNEL=16`, before the first pairing). The fork owner's live network heats a home.
  - Never ACK or answer frames not addressed to our EUI-64 (a Neighbor Solicitation for our own address under our network key counts as addressed to us; owner decision 2026-12-16, #88), with one exception: inside a pairing window (opened by the owner via button, tanoclo or the tado app, at most 120 s, logged), the bridge answers any tado device's Beacon Request, as stock does (owner decision 2026-12-10, P10).
  - The limits on time on air and listening first stay as they are, on every channel. Keep SDR captures out of git. Details: `docs/boards/ib01/test-bench.md`.
- **Stock firmware on the bench** needs the owner's approval first. **P8.2 exception (owner, 2026-12-07; ENDED 2026-12-09 by the owner after step 6 (#58)):** the bench bridge may run its own patched stock firmware from the P0 backup, which transmits as stock on its own channel 26 (the owner's live setup is different hardware, not that network), and the spare may pair to it; plan and limits in `docs/history/stock-capture-plan.md`. It covered the stock image only.
- **HomeKit coprocessor (MFI337S3959, probably PB6/PB7): read and sign only** (fork owner, 2026-12-21; was: never drive its I2C bus). Only an image built with `HOMEKIT=1` may drive the bus, and only to read the chip (versions, device ID, certificate, status), write a challenge, read the signature and put it to sleep, as the stock firmware does at every HomeKit pairing. Nothing else is written to it, and its contents stay as shipped. Every other image never touches the bus. Design: `docs/homekit.md`.
- **IB01 safety:** power over USB with the ST-Link's 3V3 wire disconnected (owner decision, 2026-11-14: the ST-Link 3V3 sagged below the ENC28J60's minimum; never feed the board from two sources at once); never reconfigure PA13 or PA14 (SWD); no NRST on the test points, so flash with OpenOCD, not `st-flash --connect-under-reset`. Details: `docs/boards/ib01/hardware.md`, `docs/history/prototype-plan.md`.

## Ask before building

Fork owner, 2026-12-31, as sessions had made poor choices without thinking them through.

- **Before building, think the design through and put the choices to the owner,** in one message, and wait for the answer. A choice is the owner's if it changes what a user sees or can do, how the home is heated, what is stored or sent to a device, or what other parts or programs build on, or if it is hard to change later.
- **For each choice:** the options, what each one costs, what speaks against the one you recommend, and why you recommend it still. Read the docs and the code for that part first, and say what you could not find out.
- **One that comes up while building** is asked then, not at the end. Go on meanwhile only with what it cannot affect.
- **Decide alone** only names, the inside of a function or file, and what an earlier decision or the code around it already settles. If in doubt, ask.
- **The pull request brings no surprises:** it lists what was agreed, the small choices in brief, and known gaps and limits.

## How much to check

Three levels (fork owner, 2026-12-31). CI does the full round, so a branch may be red for a while and `main` may not.

| When | What it takes |
| :--- | :--- |
| **Push to a branch** | The tests of the changed files, such as `make -C tests/host run-test_store`, and `tools/check-no-firmware.sh --new`. For notes alone, only the second |
| **Merge to `main`** | CI's `full` check has passed on the pull request. If `matter/` or what it shows has changed, also the runs below |
| **Before flashing** | `tools/check-all.sh` with ESP-IDF loaded, which adds the emulator test, the three ESP32-S3 builds (CI has them, or `boards/esp32s3/README.md`), and the `fw-reviewer` verdict |

- **Add a test for each change of behaviour.**
- **Bootloader, storage format, or code that sends or acknowledges on the radio:** before the merge, also break the new code on purpose, and get one `fw-reviewer` review when the feature is finished. After a fix, it reviews only the difference. Other code needs neither until it is flashed.
- **Matter, before the merge:** once, when the code is finished.
  - Code that takes in messages (`matter/`): a few minutes of the fuzzer (`tests/host/matter/fuzz.sh`). It sees a read past the end of a message that the normal tests can miss, as their compiler may leave that read out.
  - What an app sees: the runs with real apps that the change can affect (`tests/host/matter/`, about 7 minutes for all). Not beside other heavy work, as they count seconds.
- **`tools/check-all.sh`** is the full round on this computer, for when CI is not enough or not there. What CI runs and when: `docs/build.md`, "CI".

## Branches and pull requests

| Prefix | For | Starts from |
| :--- | :--- | :--- |
| `feature/` | New behaviour, with its tests and docs | our `main` |
| `fix/` | Something that is broken | our `main` |
| `docs/` | Notes alone | our `main` |
| `chore/` | CI, tools, these rules, clean-up | our `main` |

- After the prefix a few words, such as `fix/boost-lost-after-restart`. A pull request's title starts with the type too: `fix: keep a boost after a restart`.
- **Claude may create and push branches with these prefixes** (fork owner, 2026-12-31), in place of the name that a cloud session was given. A `claude/...` branch is fine where the session allows no other.
- **Claude opens a pull request only when the owner asks,** and offers to when the work is finished (fork owner, 2026-12-31). Until then the quick check runs on each push, and `tools/check-all.sh` is there for risky work. Merging stays with the owner.

## Docs conventions

- One Markdown file per topic, listed in `docs/README.md`: in `docs/`, or in `docs/boards/<board>/` if it is about one board. A finished plan or record goes to `docs/history/`, with a **History** note at its top. Names are unique, so a note may name another without its folder.
- Cite every claim about hardware, tado's protocol or another project with a path and line number. For our own code name the file and function, as line numbers go stale (fork owner, 2026-12-31). Tag claims **[V]** measured on hardware, **[D]** documented, **[I]** our inference.
- Change the docs in the same commit as the code, including the target drawing in `docs/bridge-interfaces.md` when the design changes. Draw diagrams in Mermaid.
- **A change that a user would notice** also goes into `CHANGELOG.md`, under `Unreleased`, on the same branch: what it does for them, what they have to do, and how far it is tested. Not refactoring, tests, CI or notes. Correct an entry that a later change makes wrong.
- Record conflicts between sources instead of silently picking one.
- **Owner decisions go in `docs/decisions.md`,** at the top of their topic, with who and when, in a few sentences. The details go in that topic's note. Name another entry by its title and date, never as "above" or "below" (fork owner, 2026-12-31).
- Update docs as findings arrive. **Each subject has one home** (`docs/README.md`, "Where each subject belongs"): state a fact and what is built there, and link to it from elsewhere. A decision that replaces an older one moves the older one to the top of `docs/decisions-history.md` in the same commit, with a mark that names the new one. If only a part is replaced, the older one stays and that part is marked.

## Subagents

**Optional, except `fw-reviewer`** where a review is due (fork owner, 2026-12-31). Each starts cold and reads the docs again, so use one where that pays: a large task of its own, or long output. Pick it by the task, not by the stage. Each one has its own model and effort set in `.claude/agents/`. Delegate one coherent task per subagent call, and give it the relevant docs. Do not switch models in the middle of a task.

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

The main session talks to the owner and checks the results. Anything the owner must do by hand (cabling, probing, pressing buttons) is asked of the owner. Flashing and testing on the bench are allowed within `docs/boards/ib01/test-bench.md`.

Refusals from safety filters have come up on firmware-dumping and key-extraction wording. Frame tasks as what they are: interoperability work on the owner's own device and own network key.
