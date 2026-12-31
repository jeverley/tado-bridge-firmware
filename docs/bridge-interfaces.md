# The bridge framework's interfaces

**Agreed 2026-12-23 (fork owner).** The diagram below is the target, and the table under it says what is built. A change to the plan or the code updates both in the same commit. All five steps are done. Nothing here has run on a bridge yet: "The first run on a bridge" says what to look at.

## The target

Pairing, updates and a restart are not a server's business alone. HomeKit, Matter or the bridge with no server can want them too. So they move into the bridge framework, and the framework is in every image, with only the parts that the image needs.

- **One core in every image.** It relays messages and manages the bridge: the pairing window, new devices, updates, versions, restart.
- **Three parts to add:** the model, the coordinator and a page in the browser.
- **One interface to the board**, `board_interface.h`, which only the framework uses.
- **Nothing changes** for a server or a device: the same messages in the same order. Flash is laid out as today.

```mermaid
flowchart TB
  HK["HomeKit<br/>optional"]
  MA["Matter<br/>zones, devices, hot water, schedules"]
  SV["tado or tanoclo<br/>sign-in, TLS; or none"]
  PG["Config page<br/>only with no server"]
  IN["Integrations<br/>any program with the key"]
  subgraph FW["Bridge framework"]
    PI["Protocol interface<br/>bridge.h"]
    MI["Manage interface<br/>bridge_manage.h"]
    SI["Server interface<br/>bridge_server.h"]
    CO["Coordinator<br/>what is decided,<br/>only with no server"]
    MO["Model<br/>what is known,<br/>with or without server"]
    ST["Storage<br/>what is kept"]
    ME["Messaging<br/>what messages mean"]
    CR["Core<br/>carries every message, manages the bridge"]
    DL["Debug log<br/>planned"]
    BI["Board interface<br/>board_interface.h"]
  end
  FI["Firmware<br/>radio, pairing, flash, network<br/>on this bridge or an ESP32-S3"]
  LI["Listener<br/>in place of the firmware's radio part,<br/>only on an ESP32-S3"]
  DE["tado devices<br/>valves, sensors, thermostat"]
  PG --> PI
  IN -->|api/v1, beside the page| PG
  HK --> PI
  HK --> MI
  MA --> PI
  MA -.-> MI
  SV --> MI
  SV <--> SI
  PI -->|read, command| MO
  PI -->|configure| CO
  CO --> MO
  CO <-->|answers| ME
  MO <--> ST
  MO <--> ME
  MI -->|pairing, updates, restart| CR
  SI <-->|raw messages| CR
  ME <--> CR
  CR -->|who has just paired| CO
  PG -.->|shows| DL
  DL -.->|takes copies| CR
  ST <--> BI
  CR <-->|every message| BI
  BI <-->|messages, time, storage, sending| FI
  FI <-->|radio| DE
  PG -->|bridge_listener.h| LI
  DE -.->|only hears| LI
  classDef default fill:none,stroke:#888888
  classDef interface fill:none,stroke:#1f6feb,stroke-width:3px
  style FW fill:none,stroke:#888888,stroke-dasharray:6 4
  class PI,MI,SI,BI interface
```

The boxes with a blue edge are the interfaces. HomeKit uses the manage interface for its serial and version alone so far, as nothing new shows in it. The status page is not drawn: it reads through `bridge.h`.

**The core carries messages, and messaging understands them.** The core passes on the bytes unchanged. Messaging works out what they say, for the model, and sends commands until they are answered. So the core never uses the parts above it, and the model never uses the coordinator, which `check_layers.sh` checks. That is what makes a part optional. Messaging is told of each message through a small table of functions that it gives the core, and an image without a model has none. With no server the coordinator is told in the same way which device has just paired, as there is no server to report it to.

| Part of the target | State |
| :--- | :--- |
| One interface to the board | Built, step 1 |
| The core in every image, and the server interface | Built, step 2 |
| The model, HomeKit, and the coordinator for no server | Built |
| Choosing the model and the status page at build | Built, step 3 |
| The manage interface for more than one caller, with HomeKit, the status page and the config page's updates on it | Built, step 4 |
| A separate safety review, before anything is flashed | Done, step 5 |
| A first run on a bridge | Next |
| An ESP32-S3 behind the board interface | Begun: the framework, storage, the time and the config page run in an emulator. So does the radio code, on a pretend chip and only receiving. Wi-Fi, the wires to a real CC1101, and a listener with an SX1262 are built and not tried ([`esp32-radio.md`](boards/esp32s3/esp32-radio.md), [`sx1262.md`](boards/esp32s3/sx1262.md)) ([`boards/esp32s3/`](../boards/esp32s3/README.md)) |
| Removing a device, and its slot for the next one | Built 2026-12-23 for the bridge with no server; the config page and the API offer it |
| Each zone's controller, or none | Built 2026-12-23 for the bridge with no server; the config page and the API offer it |
| Changing zones in a home with a wireless receiver | Built 2026-12-23, as with a wall thermostat; not proven with a receiver |
| The bridge decides the home's set-up, and no longer waits to learn it from a server | Built 2026-12-23 for the bridge with no server; the config page and the API offer it ([`coordinator.md`](coordinator.md), "The bridge decides") |
| A zone of its own for each device that pairs, or why it waits for one | Built 2026-12-29 for the bridge with no server; the config page shows it ([`pairing-journey.md`](pairing-journey.md)) |
| Several Zone Controllers in a home, each with its zones, in place of one boiler device | Built 2026-12-24 for the bridge with no server; the config page and the API offer it ([`tado-app-flows.md`](tado-app-flows.md)) |
| A room temperature from outside, such as a Home Assistant sensor | Planned, after the first run on a bridge ([`coordinator.md`](coordinator.md), "A room temperature from outside") |
| A debug log to share | Designed 2026-12-25, not built ([`debug-log.md`](debug-log.md)). Not the listener below |
| A listener to another tado bridge, on a board that has one | Built 2026-12-27 for the ESP32-S3 and run in an emulator only ([`debug-log.md`](debug-log.md)). It is the board's own, and the config page reaches it through `bridge/include/bridge_listener.h`. No image of the IB01 has it |
| Matter | Pairing, zones, devices, hot water, five apps that stay over a restart and their place on the config page, weekly schedules and messages to groups of zones are built and measured (`MATTER=1`) ([`matter.md`](matter.md)) |

### The parts

| Part | What it does | Folder |
| :--- | :--- | :--- |
| Core | Passes messages between devices and the server. Knows which devices are the home's. Manages the bridge | `core/` |
| Model | Zones, devices, readings and commands, and what is kept of them | `model/`, `messaging/`, `storage/` |
| Coordinator | Runs the home with no server: schedules, the time, setting up zones, one for each device that pairs | `coordinator/` |
| Status page | Shows the model in a browser, beside a server | `status/` |
| Config page | Sets up zones and devices in a browser, with no server | `config/` |

Four parts and no finer, as each switch doubles the images to test. Commands and storage stay with the model, as HomeKit needs both.

### Choosing them

Built 2026-12-23 **[V host]**.

| Chosen | Core | Model | Coordinator | Status page | Config page |
| :--- | :---: | :---: | :---: | :---: | :---: |
| `SERVER_MODE=tanoclo` or `tado` | Yes | | | | |
| `SERVER_MODE=none` | Yes | Yes | Yes | | Yes |
| `HOMEKIT=1` with a server | Yes | Yes | | Yes | |
| `BRIDGE_MODEL=1` with a server | Yes | Yes | | Yes | |

- **One page, not two** (fork owner, 2026-12-24). An image with no server always has the config page ([`config-page.md`](config-page.md)), which also shows how the bridge is doing.
- `STATUS_PAGE=0` leaves the status page out of an image with a server. `STATUS_PAGE=1` is refused without the model, as there is nothing to show, and with no server.
- `BRIDGE_SEND=1` needs the model, as today. It stays off by default.
- `BRIDGE_FRAMEWORK` is gone. The build stops and names `BRIDGE_MODEL` if it is still given.
- **A part never asks which others are built.** The build files choose. `check_layers.sh` checks that, and that nothing in the framework uses either page. `check_parts.sh` compiles each choice and checks that it needs the board and nothing else.

**Size** after step 5's fixes, in bytes **[V build]**. The two rows with no server are from before the config page took the status page's place ([`config-page.md`](config-page.md), "How it is built"):

| Image | Flash | Without the status page | Memory | Without the status page |
| :--- | ---: | ---: | ---: | ---: |
| Relay only, the default | 232,240 | | 105,624 | |
| `BRIDGE_MODEL=1` | 252,248 | 249,024 | 111,644 | 111,620 |
| `SERVER_MODE=none` | 203,656 | 200,388 | 107,044 | 106,972 |
| `HOMEKIT=1` | 402,272 | 399,736 | 124,600 | 124,544 |
| `SERVER_MODE=none HOMEKIT=1` | 357,572 | 354,436 | 120,012 | 119,940 |

- **The model** costs 16,784 bytes of flash and 5,996 of memory beside a server.
- **The status page** costs about 3 KB of flash and only 24 to 72 bytes of memory. Leaving it out does not help an image that is short of memory, as HomeKit's is.

### Managing the bridge: `bridge_manage.h`

In the core, so every image has it. Any protocol may call it, from the framework's task. None of these functions waits.

Built 2026-12-23 **[V host]**. The server's session, the config page, the status page and HomeKit use it.

```c
/* --- Pairing window ------------------------------------------------------ */
/* Open it for secs, or as long as the bridge allows, or close it. Returns a
 * ticket for the outcome, 0 if the radio still has another request: ask again.
 * Also 0 to open it for no time. */
uint32_t bridge_pairing_request(bool open, uint32_t secs);
/* True if the radio had not taken it: it then never happens. */
bool bridge_pairing_withdraw(uint32_t ticket);
/* False once there is no outcome left to wait for. */
bool bridge_pairing_is_known(uint32_t ticket);
/* The outcome of that request, once. secs: how long the window stays open. */
bool bridge_pairing_result_take(uint32_t ticket, enum bridge_pairing_result *r, uint32_t *secs);
bool bridge_pairing_is_open(void);

/* --- Updating the bridge -------------------------------------------------- */
/* One sender at a time. Returns a ticket, 0 while another sends an image. A
 * sender that is silent for 120 s loses its turn once another one asks. */
uint32_t bridge_update_begin(uint32_t now_ms);
bool bridge_update_is_held(uint32_t ticket);
/* The next block, copied. signed_in: the caller's own connection is good. */
bool bridge_update_block(uint32_t ticket, uint32_t now_ms, uint32_t num, bool more,
                         const uint8_t *data, size_t len, bool signed_in);
bool bridge_update_is_busy(void);
bool bridge_update_result_take(uint32_t ticket, enum bridge_update_result *r, char *why, size_t cap);
void bridge_update_cancel(uint32_t ticket);
/* A line of text for whoever sends an image. */
size_t bridge_update_status_get(char *out, size_t cap);

/* --- The bridge itself ----------------------------------------------------- */
/* Serial, the images on it and which one runs, uptime, why it last started. */
void bridge_info_get(struct bridge_info *out);
/* At the radio's next quiet moment. */
void bridge_restart(void);
```

- **Two callers at once** is what the ticket is for: only the one who asked can collect the outcome or take the request back. The first to ask is served, and the pair button keeps working as it did.
- **A caller that goes away holds nobody up.** The core collects the outcome in its place. A pairing outcome is kept for it until two more requests have been made. `bridge_pairing_is_known()` then says that there is nothing to wait for.
- **An update belongs to one sender** until the image is whole, the sender leaves, or it has been silent for 120 s and another one asks. What it had sent is then dropped, unless its last block is already being stored. The image is checked as part of that, and the bridge restarts into it only if it passes. The firmware dropped a silent transfer after the same time already.
- **The board still does one thing at a time.** The tickets are the core's alone, so an ESP32 provides nothing for them.
- **The framework does not know who is asking.** Each protocol lets only signed-in users through, and each decides what it shows. HomeKit gets nothing new by this.
- **No keys here.** Nothing in this header returns the network key or a sign-in.
- **A new device** shows up in the model's list of devices. The report that a server wants stays in the server's interface.

### For a server alone: `bridge_server.h`

Built 2026-12-23.

| Function | What for |
| :--- | :--- |
| `bridge_server_set()` | Plugs a server in: how it takes a device's message, and which devices must wait |
| `bridge_server_receive()` | Passes the server's message to a device |
| `bridge_server_identity_get()` | Serial and login, for signing in |
| `bridge_server_devices()` | When each of the home's devices was last heard, for the neighbour report |
| `bridge_server_joiner_peek()`, `_pop()`, `_is_waiting()` | A device that has just paired, with the key it was given |
| `bridge_server_network_key_get()` | The network key. Never logged |
| `bridge_server_light_set()` | The cloud light, which also blinks while connecting |

An image with no server has none of these.

**Which device has to wait stays the server's rule.** The core takes the devices' messages from the board. Before it gives one to the server, it asks `must_wait()` for that device. The core does the holding, 10 s at most, and borrows the 1.5 KB for it only while it is needed.

### The board: `board_interface.h`

"The board" is the hardware and the firmware on it. Its functions start with `board_`, and an ESP32 provides them instead.

| Needed by | Functions | What for |
| :--- | ---: | :--- |
| Core | 26 | Sending to a device, its messages, the device list, new devices, pairing window, network key, updates, identity, what the bridge is, restart, light, log, borrowing memory, whether the network and the device list are there |
| Model | 10 | Storage, whether an update is confirmed, locks, a device's serial, random numbers |
| Coordinator | 1 | Removing a device |
| Config page | 1 | SHA-256, for the integrations' key |
| **Total** | **38** | |

The status page needs none of its own. The page's build, server and uptime come from `bridge_info_get()`, with the serial and the images.

A board that runs the core alone provides 26. So an ESP32 can start as a plain relay, and gain zones and HomeKit later.

### Steps

Each one passes the session test with its checks unchanged, and all the others.

1. **One board interface. Built 2026-12-23 [V host].** Two files are one, the functions start with `board_`, and there is one way to send. What pairing and updates can end in went to `bridge_manage.h`.
2. **The core. Built 2026-12-23 [V host].** In every image, with the only relay. The session uses `bridge_server.h` and `bridge_manage.h`, and no longer the board. The simple `bridge_manage.h` came forward from step 4, as the session needs pairing and updates.
3. **The model and the status page are options. Built 2026-12-23 [V host].** `BRIDGE_MODEL` and `STATUS_PAGE`, with the checks and the sizes above.
4. **`bridge_manage.h` for more than one caller. Built 2026-12-23 [V host].** The session, the config page (until 2026-12-30 the owner's update tool), the status page and HomeKit's serial and version use it in place of the firmware's own functions. `test_manage.c` has two callers at once, and the session's test has a second one beside the server.
5. **A separate safety review. Done 2026-12-23**, on `47f9fc7`, by a separate agent that also built the images and ran the tests. Nothing critical, high or medium. "Reviewed" below has its verdicts.

### The first run on a bridge

With the debug probe attached, for every image, as none has run on a bridge.

1. **Memory.** The `alive:` line after signing in, after a pairing and after an update: the lowest free heap, and the unused stack of the radio, net, housekeeping and update tasks. With HomeKit also after its pairing.
2. **A new device pairs while another one reports.** The report's first copy goes before the new device's first message, the hold is well under 10 s, and the second copy follows 10 s after the first.
3. **A whole update**, then one that is broken off and started again. With no server also one kept from its network: after 3 starts, 10 minutes each, it must go back to the old image. And one with the network cable pulled during the last block.
4. **A few hours of relaying.** No watchdog in the reset cause, and the ACK and beacon times as in the bench notes.
5. **A message for a device that is not the home's** is refused, and nothing is sent.
6. **HomeKit images.** The server connects again while HomeKit is in use, and an update starts with a controller connected. Its 1 KB buffer needs 9 KB of heap to stay free.

### Decided 2026-12-23 (fork owner)

| # | Question | Decision |
| :--- | :--- | :--- |
| 1 | The default image, which relays without any framework code | It went, at step 2: every image uses the framework's relay, so there is one relay to test. `main` keeps the old one |
| 2 | Pairing, updates or restart in HomeKit | Not now. The framework offers them first, and what people see is chosen later |
| 3 | The status page in HomeKit images | Kept as today. `STATUS_PAGE=0` is there if flash gets short. It saves hardly any memory |

---

# Built so far

**Built 2026-12-23, and not run on a bridge.** The files that connect to a server are in `src/server/`. They use the framework, and never the bridge's radio, update or board code, so that the same files can serve an ESP32.

**Reviewed up to `bb0e332`**, steps 1 to 4 and the fixes for the review's four low findings included: a sender that never collected its last result kept others from updating until a restart, a pairing outcome lost to later requests left the server's request open for ever, a cancelled block 0 could still start a transfer, and a comment promised too much about the last block. Nothing could cause the first two yet, as each image has one caller.

**One low finding is open.** The 120 s of silence count from when a block was sent, not from when it was stored. A block that takes longer than that would cost its sender the turn, and the transfer would start again. It needs a second sender, which no image has, and the slowest block seen took about 11 s.

| Image | Verdict |
| :--- | :--- |
| Default, and `BRIDGE_MODEL=1` | Safe to flash |
| `SERVER_MODE=none` | Safe to flash, by who holds the private half of its `UPDATE_KEY`. Without it only the debug probe can update the bridge. The way to update was replaced on 2026-12-30 (`coordinator.md`, "Updating the bridge"), which this review did not see |
| `HOMEKIT=1`, with or without a server | Safe for a supervised bench test: its heap and stacks were never measured |
| `SERVER_MODE=tado` | Nothing found by reading. For a bench test alone, and only once it builds and its tests pass where the certificate is. There is no update over the network |

## In short

- **Before** `session.c` did two jobs: it talked to the server, and it reached into about ten of the firmware's modules to do what the server asks of the bridge.
- **Now** it talks to the server alone, and asks the bridge framework for the rest. The framework's core is in `bridge/core/`: `relay.c` passes messages on and knows the home's devices, `uplink_hold.c` holds a new device's messages, `manage.c` manages the bridge, and `coap.c` is the message format.
- **The firmware** provides `board_interface.h` in `src/board/`: `core.c` for the core, `model.c` and `storage.c` for the model.
- **Nothing changes** for a server, a device or a user: the same messages in the same order, and no change to what is kept in flash.
- **The order around a new device** is the risky part. A test of the whole session came first, and its checks pass unchanged after each step.
- **This does not finish the ESP32 side.** The TLS connection and two flash records need their own work ("What this leaves").

## A message's way

A device's message comes from the board to the core. The core holds it if the server's rule says that the device must wait, lets the model read it, and gives it to the session, which sends it on. The server's message goes the other way: the session, the core, the model reading along, the board. With no server the coordinator answers in the session's place. A device that has just paired is told to it before that device's first message.

## What a server's connection uses

| Group | Functions | Where | What a server uses it for |
| :--- | ---: | :--- | :--- |
| Devices' messages | 4 | `bridge_server.h`, `bridge_network.h` | The relay, and refusing messages for devices that are not the home's |
| New devices | 3 | `bridge_server.h` | Reporting a device that has just paired |
| Identity, network key, light | 3 | `bridge_server.h` | Signing in, the server's request for the key, and the cloud light |
| Pairing window | 5 | `bridge_manage.h` | "Add a device" in the server's app |
| Updates | 8 | `bridge_manage.h` | Sending an image, and reporting which one runs |
| Restart | 1 | `bridge_manage.h` | The server's request for it |

The headers in [`bridge/include/`](../bridge/include/) have what each function promises.

The other direction exists already. The firmware calls the four functions of `src/server/session.h`: run a pass, write the minute's log line, and ask whether the bridge is signed in and what the time is. Logging, random numbers and the uptime stay as they are (`log.h`, `rng.h`, the tick count), as every module uses them.

## When a new device pairs

tanoclo refuses a device's first request if it comes before the bridge's report of that device. Five steps keep the order:

```mermaid
sequenceDiagram
  participant D as New device
  participant F as Firmware
  participant C as Core
  participant S as Session
  participant V as Server
  D->>F: Answers the pairing
  F->>F: 1. Adds it to the new devices
  D->>F: Asks to sign in
  F->>F: 2. Queues the message
  S->>C: joiner_peek
  S->>V: 3. Report, first copy
  S->>C: uplink_poll
  C->>F: uplink_peek
  C->>S: must_wait? No, the report has gone
  C->>S: send
  S->>V: 4. The device's message
  V->>S: Report taken
  S->>C: joiner_pop
  S->>V: 5. Report, second copy, 10 s after the first
```

| Rule | Who keeps it |
| :--- | :--- |
| A device is among the new ones before its own messages are queued | The firmware: one task does both, in that order |
| Its messages wait until the first copy has gone, 10 s at most, while other devices' go on | The core holds them, and the session says which device must wait |
| No device's message goes while a report is ready but the send queue is full | The session: it does not ask the core for messages on that pass |
| Every first copy goes before any second copy | The session |
| Every copy of the network key is wiped after use | Each side, for its own copies |

The rules are as before.

## What moved

| Before | Now |
| :--- | :--- |
| `src/pair_found.[ch]` holds the radio's queue of new devices, and the report's message, answer, repeats and second copies | The queue stayed. The rest is in `src/server/joiner_report.[ch]` |
| `src/pair_remote.[ch]` holds the request to the radio, and the server's message, its checks and its copies | The request stayed. The rest is in `src/server/pair_request.[ch]` |
| The table of the home's devices was in `session.c`, and again in `src/board/coord_port.c` for no server | Once, in `bridge/core/relay.c`, for every image |
| Sending to a device, and reading the device list at boot were written twice, in the same two files | Once, beside that table. Since 2026-12-27 nothing is read at boot: `members_has()` asks the board's list each time. Only the core may send, so nothing goes to a device that is not the home's |
| The default image relayed by itself, and an image with the framework through it | One relay, `bridge/core/relay.c` |
| `src/server/uplink_hold.[ch]` held the messages of a new device | `bridge/core/uplink_hold.[ch]` |
| Tado mode's rule against firmware requests was checked before the framework | In the function that takes every message for the server, so no way goes around it |
| `bridge/core/members.c` also refused firmware for devices in tado mode | That rule is in the session, before the check for the home's devices. Only a server can send firmware |
| The power light's code for a missing identity, the log line for a full queue of new devices, and the channel in the pairing log line | The firmware does these itself |
| `report.c` read the update task's state | `src/board/image_report.c` does, for `core.c`, and says it in the framework's own terms |

The table is the one place where the core and the session share memory. Both use it from the same task. Passing entries through functions instead would mean rewriting how neighbours are reported, for no gain today.

## How it was built

1. **A test of the whole session, on today's code. Built 2026-12-23 [V host].** `tests/host/test_session.c` runs the real `session.c`, pairing modules and table against a scripted server and a pretend radio: signing in, two devices pairing at once, a full send queue, a lost connection in the middle of a report, a pairing request that is repeated, an update, a restart, and what is reported. It checks the messages, their order, and that no secret is logged, in 28 cases, for tanoclo and tado's cloud, with and without the framework. Of 39 mistakes put into the code on purpose, it catches 37. The other two change nothing that can be seen, as the session refuses the same thing in a second place. With the interface in between, 42 of 47 are caught. The other five change nothing a server or a device can see: four are refused in a second place too, and one only loses a log line.
2. **Split the two pairing modules. Built 2026-12-23 [V host].** Moves only.
3. **Add the interface**, then `server_port.h` with 21 functions. **Built 2026-12-23 [V host].** The test from step 1 passes with its checks unchanged. Two things differ from what was agreed: sending to a device answers only whether it was queued, as the session checks first and says why it refuses, and the window is asked for in seconds, as the bridge sets the limit.
4. **Tighten the layer check. Built 2026-12-23.** `session.c` lost its exception: nothing in `src/server/` may include the radio's, the update task's or the board's code.
5. **Review**, by a separate agent. **Done 2026-12-23**, as above.
6. **Put it together with the framework's interface to the board**, step 1 of the target. The session logs the same lines in every case of its test as before the change.

7. **The core**, step 2 of the target. The session's log is the same in all 28 cases, but for the lines about held messages and the device list, which the core writes in its own words. Of 58 planted mistakes the session's test catches 50, and one does not build. The framework's own tests catch two of the others. The other five change nothing that can be seen, as the same thing is refused or done in a second place, or lose only a log line.

8. **More than one caller**, step 4 of the target. The session's 28 cases pass with their checks unchanged, and four are new: two open the pairing window, a pairing outcome that is lost, two send an update, and what the bridge says of itself. `test_fwupd_task.c` runs the real update task with the net task coming in at the worst moments. The update task was fixed for two orders of events: a cancel can no longer drop another sender's first block, and a cancelled block that was not stored yet is not stored any more.

Sizes at step 7:

| Image | Flash | Change by the core | Memory |
| :--- | ---: | ---: | ---: |
| Default | 231,200 | +444 | 105,592 |
| With the model and the status page | 251,336 | +256 | 111,620 |
| No server | 202,796 | +352 | 107,036 |
| HomeKit beside tanoclo | 401,360 | +264 | 124,584 |

Flash and memory in bytes **[V build]**. The memory is as before, or 16 bytes less. HomeKit beside tanoclo has the least to spare, 2,376 bytes after step 5.

## What this leaves

- **TLS.** `tls.c` calls lwIP directly from its own task. An ESP32 runs lwIP in a task of its own, so that file needs changes there, or a small layer for the network connection.
- **Two flash records.** `server_cfg.c` (which server) and `etag.c` read and write this bridge's own record format through `store.h`. An ESP32 needs another store behind them.
- **The task.** `session.c`, `ws.c` and `tls.c` use FreeRTOS for the time. ESP-IDF has it too.
- **The step after.** With those done the folder can become `servers/`, as in [`bridge-framework.md`](bridge-framework.md).

## Decided 2026-12-23 (fork owner)

| # | Question | Decision |
| :--- | :--- | :--- |
| 1 | Write the session's test first | Yes. It is the only proof that the order around a new device is kept |
| 2 | The name | First `server_port.h`. Then one `board_interface.h`, as "interface" says it better than "port", and the board is one thing |
| 3 | Share the table of devices, or pass entries through functions | Shared, as above |
