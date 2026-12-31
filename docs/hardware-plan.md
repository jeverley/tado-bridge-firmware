# To real hardware

Plan of 2026-12-27, brought up to date 2026-12-30. **Nothing here has run on real hardware yet.** Two tracks: an ESP32-S3 to develop on, and an image for the tado Internet Bridge (IB01).

**[V]** measured on hardware, **[D]** documented here or by the maker, **[I]** our inference.

## In short

- **The ESP32-S3 comes first,** as it needs no bridge to be opened. The fork owner has Heltec's V4, with an SX1262 radio (2026-12-30).
- **Its first job is to listen** to a home's own tado network. That sends nothing, and shows whether the radio is fast enough to answer devices later.
- **It cannot prove the IB01's own parts:** its radio timing, Ethernet chip, flash, updates and tight memory. Someone has to run those on a bridge.
- **The first image for the IB01 is Matter without a server.** Server and Matter together come later, at low priority (`decisions.md`).

```mermaid
flowchart LR
  subgraph A["ESP32-S3"]
    A1["A1 Review"] --> A2["A2 Listen"] --> A3["A3 Send"] --> A4["A4 One device"] --> A5["A5 Matter"]
  end
  subgraph B["IB01"]
    B1["B1 Guide, image"] --> B2["B2 Bench run"] --> B3["B3 A few testers"] --> B4["B4 Release"]
  end
  A5 --> B2
```

## What is needed

| Part | State | Needed from |
| :--- | :--- | :--- |
| Heltec's V4 with its 868 MHz antenna | Here | A2 |
| An RTL-SDR receiver, or a second radio that can receive | To get. It shows what the board sends. Only the SDR also shows other channels | A3 |
| One spare tado device | To get. A V3+ radiator valve or wireless temperature sensor. **Not tado X,** which uses another radio (Thread). It must not control anyone's heating | A4 |

A board with a CC1101 stays supported and goes the same way ([`esp32-radio.md`](boards/esp32s3/esp32-radio.md)). Nobody here has one.

## Track A: the ESP32-S3

A2 to A5 follow the steps of [`sx1262.md`](boards/esp32s3/sx1262.md), which has the details and the limits.

| | What | Done when |
| :--- | :--- | :--- |
| **A1** | **The listening image for the V4.** **Done 2026-12-30:** the `fw-reviewer` found commit `009ea32` safe to flash and saw no way for it to send, if the steps of [`boards/esp32s3/README.md`](../boards/esp32s3/README.md#the-first-flash), "The first flash", are followed. A change to its code needs a new verdict | Verdict "safe to flash" |
| **A2** | **Listen,** near a home whose tado bridge is running | The limits in `sx1262.md`, "What step 2 measures", hold |
| **A3** | **Send test frames** at lowest power, on channel 16 near a live network, after a safety review. Sending with an SX1262 is a design and has to be built first | The second receiver reads them, and nothing is on another channel |
| **A4** | **Pair the spare device,** then send it commands, each after a review. The bridge's address on this board has to be settled first (`esp32-radio.md`, "To settle") | It reports, **takes a target from the bridge,** and does both again after a restart |
| **A5** | **Matter on this board.** It has only run on a computer and has no port for this board yet | Home Assistant pairs, sets the device and follows it for two weeks, with no restart that nobody asked for |

**A4 answers the largest open question of the project:** whether a zone's device takes the bridge's own command at all ([`bridge.md`](bridge.md), "Commands"). Schedules, Matter, HomeKit and the API all rest on it.

## Track B: the IB01

| | What | Needs | Done when |
| :--- | :--- | :--- | :--- |
| **B1** | **The guide and the image.** Updates from the config page are built (question 1 below). Left: an install guide for no server, as today's sets up tanoclo (`install.md`, step 3). The release job builds the server's image only (`.github/workflows/build.yml`) | Nothing | The host tests pass, and the guide is read by someone who did not write it |
| **B2** | **The first run on a bridge,** by the lists in `bridge-interfaces.md`, `memory-savings.md`, section 6, and `matter.md`, M8 | A5. A person with a bridge, debug probe and backup, best with an SDR, and a safety review | Every item passes, and `tools/restore.sh` puts tado's firmware back |
| **B3** | **A few testers,** on spare devices first | B2 | Two bridges for a month: no lost device, an update and a return to tado's firmware on each |
| **B4** | **A release,** marked experimental | B3 | |

**Until B3 nobody should rely on it for heating.** It needs the case opened and a debug probe, and every device is paired again (`install.md`).

## To settle

| # | Question | State |
| :--- | :--- | :--- |
| 1 | How does an owner update an image with no server? | Settled (fork owner, 2026-12-30): a file on the unlocked config page, with no key, so one download suits everybody (`coordinator.md`, "Updating the bridge") |
| 2 | Who runs B2? | Open. Nobody here has a bench |
| 3 | Which stack for Matter on the ESP32-S3? | Open. Recommended: our own `matter/`, so that A5 tests what the IB01 will run (`matter.md`, "If it moves to the ESP32-S3") |

Unchanged: nothing that sends on channel 26 near a live network without the owner's approval and a verdict, a safety review before anything that sends, and no firmware, keys or captures in the repository.
