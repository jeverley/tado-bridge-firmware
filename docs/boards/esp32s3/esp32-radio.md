# The radio on an ESP32-S3

Plan, 2026-12-23. **Step 1 is built and has run in an emulator only.** It adds a CC1101 radio to [`boards/esp32s3/`](../../../boards/esp32s3/README.md), so that the board can talk to tado devices. The first image on a real board only listens. The SX1262 ([`sx1262.md`](sx1262.md)) is the other radio, and both stay supported (fork owner, 2026-12-30).

**The radio is to become an SX1262** (fork owner, 2026-12-28): [`sx1262.md`](sx1262.md). What is said here about two cores, flash, PSRAM and the steps holds for it as well.

**[D]** is from a datasheet, documentation or our code, **[V]** was checked, **[I]** is our own reasoning.

## In short

- **Most of the radio code carries over.** The protocol and the chip's driver build for the ESP32-S3 with no change **[V]**. New are the wiring underneath and one repair for two cores, both built.
- **The radio has a core to itself.** The network and the framework stay on the other.
- **The hard part is answering in time.** A device wants its answer within about 1 ms, whatever Wi-Fi and the flash are doing.
- **The chip's wires can spoil reception.** freedo measured it and found the cure, which we take over.
- **It listens first.** The first image cannot transmit, and measures whether the timing would hold.

## The target

```mermaid
flowchart TB
  subgraph S3["ESP32-S3"]
    subgraph C0["Core 0"]
      W["Wi-Fi, time, config page"] --> F["Bridge framework"]
    end
    subgraph C1["Core 1: the radio alone"]
      T["Radio task: protocol, pairing, wake-up of devices"]
      I["Radio interrupt: sends the answer"]
      T -- "answer, prepared" --> I
    end
    F <-- "message queues, device list" --> T
    F --> P["Flash: framework's partition"]
    T --> R["Flash: radio's partition"]
  end
  I <-- "SPI and two signal wires" --> C["CC1101 module, 868 MHz"]
  C <-- "radio" --> D["tado devices"]
```

| Part | State |
| :--- | :--- |
| Framework, storage, time, config page | Run in the emulator |
| Wi-Fi | Built, not tried |
| Radio task, protocol, driver | Run in the emulator, on a pretend chip that receives made-up frames |
| SPI, pins and the real interrupt | Built, not tried |
| Radio's partition | Runs in the emulator |
| Program in PSRAM | Built, not tried |
| Sending | Switched off in the build, until a safety review |

## What freedo shows

[freedo](https://github.com/CappyT/freedo) runs an ESP32 with a CC1101 against real tado devices. Read at `793a845` (2026-12-22); the paths below are in that repository. It is the nearest thing to this plan, with two differences: its ESP32 is an ordinary one, not an S3, and it only does the radio's timed work, with the protocol on another computer.

| freedo found | For us |
| :--- | :--- |
| Radio on core 1 and everything else on core 0 works (`firmware/cc1101_bridge/README.md`) | The same split |
| **Reading the chip while a frame arrives damages weak frames.** The ESP32's fast SPI clock disturbs the receiver. At -72 dBm, half of the long frames were lost (`docs/PROTOCOL.md`, "Weak frames and the RX FIFO read") | This matters more to us, as we read during **every** frame, to prepare the answer. See "Quiet wires" |
| Over Wi-Fi, frames below -80 dBm failed in about a quarter of cases, against 4% with Wi-Fi idle. Strong ones were not affected. One board, with another radio chip (SX1276) | Step 2 measures it. The bridge should be near its devices |
| It answers about 0.4 ms after the frame, calculated. It prepares the answer after the frame has ended, without listening first | A way out if reading during the frame still does harm |
| Its CC1101 needs a frequency correction, found by listening to devices (`cc1101/cc1101.go`, `Autotune`) | The same, in step 2 |
| Full power is `0xC0`, about 11 dBm | Not among the values our driver allows, and not needed to begin with |
| An address made up under tado's prefix is accepted by devices (`internal/install/install.go`) | Settles question 3 below for a test network |
| A design for a board with an ESP32-S3, a CC1101 and Ethernet (`hardware/radio/`). By its own words untested, with no firmware for it | Nothing to build on yet. Its pins differ from ours |

## Parts and wiring

| Part | Choice | Why |
| :--- | :--- | :--- |
| Board | ESP32-S3 with 8 MB of flash or more, best **with PSRAM** (extra memory, "R2" or "R8" in the name, such as N8R2 or N16R8) | The program can then run from PSRAM, see "Flash". Without it the board can only listen |
| Radio | CC1101 module for **868 MHz**, 26 MHz crystal, with both GDO pins brought out | 433 MHz modules look the same, but their antenna matching is for another band. Our register values are for 26 MHz |
| Antenna | One for 868 MHz, always connected | |
| Second CC1101 and any ESP32 | From step 3 on | It listens to what the bridge sends. An SDR receiver does this better |

| CC1101 | ESP32-S3 | |
| :--- | :--- | :--- |
| VCC | 3V3 | Never 5 V |
| GND | GND | |
| CSN | GPIO10 | SPI2's own pins, which need no detour in the chip **[D]** |
| MOSI (SI) | GPIO11 | |
| SCLK | GPIO12 | 6.5 MHz at most, as on the IB01 |
| MISO (SO) | GPIO13 | Also tells when the chip is ready, so it is read as a plain pin too |
| GDO0 | GPIO4 | A frame starts (up) and ends (down) |
| GDO2 | GPIO5 | A frame arrived without errors |

To leave free **[D]**: GPIO26 to 37 (flash and PSRAM), 0, 3, 45 and 46 (read at the start), 19 and 20 (USB). Wires of a few centimetres.

### Quiet wires

From freedo's measurements, for this board only:

- **SCLK, MOSI and CSN at the weakest drive strength.** This let it receive frames about 7 dB weaker.
- **Read the chip's buffer in one go,** not byte by byte. Also about 7 dB. Built: `cc110l.c` asks for a block (`spi1_read()`), which the IB01 goes on reading byte by byte.
- **Keep to about 6 MHz.** Both 2 and 8 MHz were worse.
- **Two receiver settings** (`AGCCTRL2=47`, `AGCCTRL1=49`, tado has `43` and `40`). With all of these, 84 of 86 long frames from weak devices arrived intact, against 57 of 91. They also move the level at which the chip calls the channel busy, so they are tried in step 2 and not assumed.

## What carries over

| Files | Lines | On the ESP32-S3 |
| :--- | ---: | :--- |
| Protocol: `mac`, `ccm`, `lowpan`, `csl`, `link`, `relay`, `pair`, `txgate`, `devlist`, `store` and 14 more in `src/` | 9,737 | As they are. All 24 build and run in the emulator **[V]** |
| `txrules.c`, what may be sent and when | 430 | Shared by every radio chip |
| `cc110l.c`, the chip's driver with the transmit guard | 1,067 | Builds as it is **[V]**, and needs only an SPI and a clock underneath |
| `radio.c`, `radio_rx.c`, `radio_csl.c`, `radio_pair.c` | 1,973 | Shared by every radio chip. They reach the chip through `radio_chip.h` |
| `radio_bringup.c`, `radio_cc110l_rx.c`, `radio_cc110l_tx.c` | 1,015 | The CC110L's and CC1101's part, shared by both boards. The pins, interrupts and critical sections are behind a small header that each board has, `radio_pins.h` |
| `board/devices.c` | 146 | Shared: what the radio gives the framework |
| `radio_flash.c`, `spi1.c`, `timebase.c` | | The IB01's alone. This board has its own in `boards/esp32s3/devices/radio/`: `bus.c` (SPI), `cc1101.c` (its signal pins), `storage.c`, `support.c` (clock, log, watchdog) and `start.c`, about 500 lines |

**One copy, used where it is.** The ESP32-S3 build names the files in `src/`. A copy would mean fixing every fault twice. They can move to a folder of their own when the framework gets its own repository.

**The CC1101 is the CC110L's larger relative.** The registers and commands we use are the same (`boards/ib01/datasheets/cc110l-vs-cc1101.md`), and freedo talks to tado devices with one. Three things need checking against the CC1101's datasheet:

- the output power values that the driver allows, which come from the CC110L's tables (freedo uses only full power);
- the registers that the CC110L calls "not used" and our table writes, which are for sleeping on a CC1101;
- the frequency error, which the CC110L gives only while a frame arrives. Our way of reading it should work on both.

## Answering in time

When a device sends something, it listens for the answer only briefly.

```mermaid
sequenceDiagram
  participant D as Device
  participant C as CC1101
  participant I as Interrupt, core 1
  participant T as Radio task, core 1
  D->>C: frame, 6 ms or more
  C->>I: GDO0 up: a frame starts
  I->>T: wake
  T->>C: read its first 16 bytes
  T->>I: here is the answer, prepared
  C->>I: GDO2 up: arrived without errors
  Note over I,C: wait and listen about 0.5 ms, then send
  I->>C: answer
  C->>D: begins about 0.7 ms after the frame
```

| | After the frame's end |
| :--- | :--- |
| Our limit | 1 ms |
| IB01, answering at once | 0.23 ms, measured |
| IB01, listening first (the default) | 0.72 ms, at most 0.73 ms in 71 answers, measured |
| tado's own bridge | 1.5 to 2.0 ms, measured, and devices accept it |

So the ESP32-S3 has a little over 0.25 ms to spare. What could use it up:

| Risk | What we do |
| :--- | :--- |
| Wi-Fi's work | It stays on core 0. Core 1 has only the radio's interrupts |
| ESP-IDF's SPI driver, which waits for locks and is not made for use in an interrupt | Our own few lines on the SPI hardware, polled, as on the IB01. Built |
| Code fetched from flash while Wi-Fi uses the same memory | The interrupt, the driver's sending part and their data are in internal RAM. Built (`linker.lf`), to be checked again when it may send |
| Flash being erased | See "Flash" |
| A log line | None between a frame and its answer, as now. The others wait in memory for a task on core 0 to write them |

If it is late once, no harm is done: the device sends again.

## Flash

Normally the ESP32-S3 stops **both** cores from running code out of flash while it erases or writes. Only interrupts in internal RAM go on **[D]**. An erase takes tens of milliseconds or more, and the radio chip holds just 10 ms of a frame. So a write at the wrong moment would lose frames.

**Recommended: run the program from PSRAM.** ESP-IDF copies it there at the start (`CONFIG_SPIRAM_XIP_FROM_PSRAM`), and flash work then no longer stops the cores **[D]**. This is why a board that sends needs PSRAM. Step 2 measures that it holds.

**A board without PSRAM can listen** (fork owner, 2026-12-28), as a frame lost during flash work does no harm there. The radio's interrupt then waits for the flash, and `devices/radio/start.c` refuses to build an image that may send. The listener takes 48 KB of the internal memory for its queue and log. What is left with Wi-Fi is to be seen on a real board: the "memory:" line in its log, each minute (`main/main.c`). The listener's own figure at the start is from before Wi-Fi.

To send without PSRAM, flash work would have to wait for quiet moments and pause for frames, as on the IB01. That is known to work, but it is the most delicate part of the radio code.

**The radio's own records** have a partition beside the framework's: the bridge's identity, the network's key, the message counter and the device list, 8 units of 4 KB. The counter matters most: a number used twice with the same key breaks the encryption. So the records keep their format and their tested code (`store.c`), with three new functions underneath. As on the IB01, the firmware refuses to write the identity. As on the IB01, the network key is readable by whoever holds the board.

## Two cores

The IB01 has one core, and its radio task always runs before the others. Some code relies on that. On two cores both sides really run at once.

| Shared between the tasks | On two cores |
| :--- | :--- |
| Pairing requests, new devices, device list, network key | Ready: they use ordered (atomic) accesses |
| Message queues (`msgq.c`) | Fixed. The writer marked a message as there without making sure that its bytes were visible first, harmless on the IB01. They now have the same ordered accesses as the others, and a test with two threads (`test_msgq.c`) that fails on the old code |
| The radio's critical sections | Both sides are on core 1, so holding back that core's interrupts is enough |

The fix changes the IB01's code too, so that needs a review before it is flashed.

## Steps

| | What | Needs | Done when |
| :--- | :--- | :--- | :--- |
| 1 | **Share the code. Built 2026-12-23.** The small header, the queue fix, the ESP32-S3's SPI, clock and pins, and the radio's partition | Nothing | Done: the host tests pass, the IB01's answer path is the same instructions (`tools/ack-path-diff.sh`), and in the emulator the radio code receives frames from the tests' simulated chip and sends nothing |
| 2 | **Listen only.** A build that cannot transmit (`RADIO_TX_ALLOWED=0`) | Board and CC1101 | The numbers below |
| 3 | **Send test frames**, at low power, on channel 16 near a live network | A second receiver, and a safety review first | The other receiver reads them, and nothing is on another channel |
| 4 | **Pair one spare device** | The review, and the bridge's address settled | It reports its temperature, and gets answers |
| 5 | **Send commands** (`BRIDGE_SEND=1`) | A review of its own | |

### What step 2 measures

It listens on a channel with tado traffic, such as the one a home's own bridge uses. That is allowed as it sends nothing. It logs counts and times, and no address or content. The listener that logs messages as well is a mode of the same image, for the owner's own home ([`debug-log.md`](../../debug-log.md)).

| Measure | Good enough | Why |
| :--- | :--- | :--- |
| Frames without errors, by signal strength | 99% above -70 dBm | The IB01 had 99.8% at -41 to -72 dBm. Weaker frames are compared between the settings of "Quiet wires" |
| Frames lost to a full chip | 0 | |
| From the end of a frame to the interrupt, the longest | Below 0.1 ms | Leaves more than half of the spare time |
| From there to "the answer could go now", the longest | Below 0.65 ms, with the listening | Keeps the total under 1 ms |
| Frequency error | Centred on the devices heard, after a correction | freedo's module needed one. It is found by listening, and kept for the board |

Each is taken three times: at rest, with the config page loading all the time over Wi-Fi, and with a flash unit erased every second. **If the last two are as good as the first, the design holds.** If not, we know before anything was sent.

The time to answer is measured without answering: everything runs up to the command that would send.

## To settle

| # | Question | Recommendation |
| :--- | :--- | :--- |
| 1 | PSRAM required? | To send, yes: it costs little and removes the hardest part. To listen, no (built 2026-12-28) |
| 2 | One copy of the radio code? | Yes, shared from `src/` |
| 3 | **Which address does the bridge use?** The radio's addresses assume tado's own prefix, so the board cannot simply use its Wi-Fi address | For a test network, one made up under that prefix, as freedo does. To take over from an IB01, that bridge's own, with the IB01 switched off for good. Before step 4 |
| 4 | How to see what we send, with no bench | A second CC1101 as receiver for step 3. It cannot show weak signals on other channels, which an SDR can |

Unchanged: nothing that sends on channel 26 near a live network without the owner's approval, never answer a frame that is not for us, the limits on time on air and power, and a safety review before anything that transmits. These rules are in the shared files, so the ESP32-S3 has them too.
