# Memory savings

Where the firmware can use less memory, part by part, and what each saving costs. Fixed memory comes first, then the heap's highest use, then flash. One image is to hold a server's connection and Matter together one day (low priority, and with no schedules from Matter: `README.md`, "Project decisions", 2026-12-30), and `HOMEKIT=1` beside a server had 520 bytes left.

## Part 0: the device tables across parts

Found against `490ea22`, 2026-12-26; line numbers are that commit's. Each saving was first built in a copy and measured there. **Owner decision (fork owner, 2026-12-27):** all seven, A to G, and a device that is not on the list no longer counts as one of the home's.

### 1. The answer

About 4,300 bytes of fixed memory can be saved in each image (measured), with no heap and at most 280 bytes of flash. The tables were partly wasteful: the same 64 devices are listed three times over, and most of the rest is padding or exchange state that at most two devices use at once.

| Image | Fixed memory left before | After all seven steps | Flash |
|---|---:|---:|---:|
| Server (`BRIDGE_MODEL=1`) | 14,896 | 19,224 (4,328 more) | +208 |
| Server and HomeKit (`HOMEKIT=1`) | 520 | 4,840 (4,320 more) | +280 |
| Matter, no server | 8,084 | 12,668 (4,584 more) | -200 |

All measured. For one image with a server and Matter, expect about 4,300 more as well (inferred, that image was not built).

**The two member tables.** The second is there because two tasks use the set. It needs neither a lock nor a new owner. The device list (`src/devlist.c`) already has one writer, the radio task, and the net task already reads it safely through its sequence counter. Both tables can go, and both tasks can ask the list instead.

### 2. Savings, largest first

Bytes saved in the server image. No step uses any heap. "Same" under ACK path means `tools/ack-path-diff.sh` finds no difference in any of the three images.

| | What | Where | Fixed memory | Flash | Risk | ACK path |
|---|---|---|---:|---:|---|---|
| A | z/extui: keep token, message IDs and answer times in 8 shared places, not for all 64 devices | `src/extui.c:214` | 864 | +384 | Low | Same |
| B | Radio task's member table: ask the device list | `src/link.c:235` | 824 | -56 | Medium, see 3 | Differs with HomeKit |
| C | Net task's member table: ask the device list, keep only when each neighbour was last heard | `bridge/core/relay.c:27`, `bridge/core/members.c` | 568 (HomeKit 560, Matter 840) | +56 (Matter -388) | Medium, see 3 | Differs with HomeKit |
| D | Anchors: work the sample time out from the refresh and phase, and move the drift in. 36 to 28 bytes each | `src/csl.c:139`, `:170` | 520 | -128 | Medium, wake timing | Same |
| E | Queues: drop `used`, and keep 32 bits of the time to wait for. 24 to 16 bytes each | `src/csl.c:124` | 520 | +64 | Medium, transmit timing | Same |
| F | z/extui: refer to a device by its list number, not its address. Needs B | `src/extui.c:214` | 520 | -64 | Low once B is in | Differs with HomeKit |
| G | Relay peers: drop a second time stamp and pack the flags. 32 to 24 bytes each | `src/relay.h:84` | 512 | 0 | Low | Same |

**How sure this is.** The totals above are of the finished branch. The sizes below are from the copy, each step on top of the ones before it (F came last there), and differ from the totals by a few bytes. All host tests pass on the seven steps together, with the checks below. The anchor and queue tests pass unchanged, with new ones for the clocks. Tests were changed for a new struct size (G), for the new interface (C), for the behaviour in 3, and because test devices now have to be on the list. Nothing ran on a bridge. Each step was broken on purpose when it was built, and its tests failed.

**Worst case of each**

- **A:** at most 2 requests are in flight and reads are 30 s apart, so 8 places outlast any answer. An answer later still would be relayed as an ordinary message (inferred).
- **B and C:** each check compares up to 64 addresses, as now. In C each also copies them from the list, about 0.1 ms in the net task (inferred).
- **D:** the sample time comes out exact, because the time units divide evenly. The refresh time wraps after 8.9 years.
- **E:** a queue left alone for 71 minutes may wait up to 10 s once more. `test_queue_clock_wrap()` in `tests/host/test_csl.c` covers it.
- **G:** if a 65th device needs a place, which one leaves can differ, but only by a repeat within 10 s.

**When a place goes to another device.** The list flips a marker for that place, and keeps it in flash. C and F compare it, so nothing kept for the old device is used for the new one. These checks are in the sizes above and cost no fixed memory (measured).

- **F:** every use of a z/extui entry compares the marker, and so does a pass every 100 ms. An entry of another device is dropped.
- **C:** every pass of the net task, at least every 50 ms when nothing holds it up, drops a neighbour whose place has changed hands. The same check covers a new network, where the list starts empty.
- **Limit:** the marker has two states, so two changes between two passes would look like none. Each change needs a device to pair, which takes seconds.
- **Test:** a new one runs the real list, radio, z/extui and neighbour code together. It fills all 64 places, removes a device with a request to it waiting, pairs another, and then reuses one place twice. Taking out a check that decides something makes a test fail. A few in `src/extui.c` repeat what another one catches.

**ACK path with HomeKit.** From B on, the compiler lays out `exti1_isr` differently: 222 instructions, not 224. Its source is untouched, but this needs `fw-reviewer` and a timing run on the bench.

### 3. What gives something up

| Step | What is lost | When | Today |
|---|---|---|---|
| B, C | A device with our key that is **not on the list** no longer counts as ours. Its messages still go to the server, but **no message from the server is sent to it, not even the answers to them**, so it repeats each one that wants an answer. It gets no zone settings, z/extui reads or unicast advertisements either, and is not reported as a neighbour | All 64 places are taken. This includes a removed device whose place went to a new one | It counts as ours by pushing out the real device silent longest, until that one speaks. Documented as "Full", `docs/design.md:245` |
| C | A server command to a joining device is accepted slightly **earlier**, once it is listed and not after its report | During pairing | Accepted after the report |

With up to 64 tado devices, all listed, nothing is lost. Removed devices keep their place, so they count towards the 64. The new behaviour is better, as an unlisted device can no longer push out a real one. The owner accepted it.

Without B, C and F, the other four steps save 2,416 bytes and give nothing up.

### 4. Looked at, and best left alone

| What | Bytes | Why |
|---|---:|---|
| `list`, `src/devlist.c:14` | 1,100 | The one true list, in the same form as its flash record. The net task needs the serials (512) and cannot read flash |
| `device_list`, `bridge/model/device.c:20` | 768 | 12 bytes a device, already by number, no address in it |
| Relay peers by list number | about 512 more (inferred) | A device's first message comes before it has a number, so a repeat of it would pass as new |
| Addresses out of anchors and queues | about 1,030 more (inferred) | Joining devices and broadcasts have no number, and this is the riskiest radio code |
| `heard`, `bridge/model/device.c:25`, joined with C's times | about 256 more (inferred) | The two treat removed devices differently. Look again after C |
| `seen`, `told` and the offsets | small | Already by number |
| The list refuses an address without tado's prefix (`src/store.c:700`) | none | No device is lost by this in B and C. The radio layer puts that prefix on every sender's address (`src/mac.c:260`) |

**Who uses what.** The radio task alone writes and reads the anchors, queues, z/extui state, relay peers and its member table. It alone writes the list, which the net task also reads. The net task alone uses its member table and `device_list`.

The job pool belongs to part 1.

### 5. The order

One commit each:

1. **G**, relay peers
2. **D**, anchors
3. **E**, queues, with a new test for the 71 minutes
4. **A**, z/extui exchanges
5. **F**, z/extui by number, with its marker check. Done before B, which then needs no way to tell z/extui that a device has left
6. **B**, radio members
7. **C**, net members, with its marker check

**Checks, by `../CLAUDE.md` as it was then** (changed 2026-12-31)

- **Each step:** the tests of the changed files, the new code broken on purpose, and the docs in the same commit.
- **Before each push:** `tools/check-all.sh` and `tools/check-no-firmware.sh`.
- **When the steps are finished:** one `fw-reviewer` review.
- **Before flashing:** `tools/check-all.sh` with ESP-IDF, both ESP32-S3 builds, and a "safe to flash" verdict from `fw-reviewer`.
- **On the bench:** D and E need wake and transmit timing. B, C and F need the ACK timing with HomeKit. B and C also need a pairing, and a removed device whose place is reused.
- **The fuzzer** is not needed, as `matter/` is not touched.

### 6. Before it goes on a bridge

**Done, 2026-12-27, at `1e30cda` [V host].** `tools/check-all.sh 490ea22` with ESP-IDF v5.5.7 loaded: all host tests, the seven images and the emulator test pass. The ACK path differs in the image with a server and HomeKit only, as in 2. Both ESP32-S3 builds are made with no warning, and the Wi-Fi one also with a made-up network name, as without a name the compiler leaves most of Wi-Fi out. `fw-reviewer`: safe to flash on the bench bridge, on channel 16, and with `HOMEKIT=1` for the timing run.

**Merged without the runs below** (fork owner, 2026-12-27), as there is no bench. They have to pass before an image from this code runs a home.

**Still to do, on the bench.** Follow the rules of `test-bench.md`. Captures and logs stay outside git.

| Run | Image | What to do | Good if |
|---|---|---|---|
| 1. ACK timing with HomeKit | `HOMEKIT=1` of `490ea22`, then of this branch | The method of `bench-radio.md`, "ACK timing (#18)", with `tools/sdr/ackgap.py`, the same way for both | The two agree, and no ACK is later than before |
| 2. Wake and transmit timing | `make`, this branch | One start of more than 72 minutes, so that the 32-bit clock wraps, with a command to the spare device every few minutes, also around the wrap | Short trains are answered as before, the anchor errors in the log stay as in `radio-runtime.md`, and nothing waits longer at the wrap |
| 3. Pairing | The same start | A window, then the spare device in pairing mode (`bench-radio.md`, "Pairing test (#19)"), then a restart | It pairs, its zone record is read, and a command reaches it. After the restart one reaches it before it has spoken |
| 4. A place that is used again | `SERVER_MODE=none` | A list with all 64 places taken, one device removed, then the spare device paired | The spare device takes that place, is read and gets its settings |

- **Run 4 needs a prepared list** of 63 made-up devices, as there is one spare device. No tool here makes one, so it has to be written first. The host test `test_slots` covers the same steps until then.
- **The owner is needed** for the cables and to put the spare device into pairing mode.
