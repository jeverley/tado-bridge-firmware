# What a server and the board plug into

**A proposal, 2026-12-23, for the fork owner to approve.** "The target" below is not built. "Built so far" is the step it starts from: `server_port.h`, in review, not run on a bridge.

## The target

Pairing, updates and a restart are not a server's business alone. HomeKit, Matter or the bridge with no server can want them too. So they move into the bridge framework, and the framework is in every image, with only the parts that the image needs.

- **One core in every image.** It relays messages and manages the bridge: the pairing window, new devices, updates, versions, restart.
- **Three parts to add:** the model, the coordinator and the status page.
- **One interface to the board**, `board_interface.h`. `server_port.h` and `bridge_port.h` go.
- **Nothing changes** for a server or a device: the same messages in the same order. Flash is laid out as today.

```mermaid
flowchart TB
  subgraph users["What people and servers use"]
    SRV["Server<br/>tanoclo or tado"]
    HK["HomeKit"]
    MT["Matter<br/>later"]
  end
  subgraph fw["Bridge framework"]
    subgraph iface["Interfaces"]
      BS["bridge_server.h<br/>relay, sign-in, network key"]
      BM["bridge_manage.h<br/>pairing, updates, restart"]
      BB["bridge.h<br/>zones: read, command, configure"]
    end
    CORE["Core<br/>always"]
    MODEL["Model<br/>optional"]
    COORD["Coordinator<br/>with no server"]
    PAGE["Status page<br/>optional"]
  end
  BI["board_interface.h"]
  BOARD["This bridge, or an ESP32<br/>radio, flash, updates, identity, light"]
  SRV <--> BS
  SRV --> BM
  HK --> BM
  HK --> BB
  MT --> BM
  MT --> BB
  BS --> CORE
  BM --> CORE
  BB --> MODEL
  PAGE --> MODEL
  COORD --> MODEL
  MODEL --> CORE
  CORE --> BI
  MODEL --> BI
  BI --> BOARD
```

Every arrow in the framework points down: the core never uses the model, and the model never uses the coordinator. That is what makes a part optional. `check_layers.sh` checks it, as it does for the coordinator today.

### The parts

| Part | What it does | Folder |
| :--- | :--- | :--- |
| Core | Passes messages between devices and the server. Knows which devices are the home's. Manages the bridge | `core/`, new |
| Model | Zones, devices, readings and commands, and what is kept of them | `model/`, `messaging/`, `storage/` |
| Coordinator | Runs the home with no server: schedules, the time, setting up zones | `coordinator/` |
| Status page | Shows the model in a browser | `status/` |

Four parts and no finer, as each switch doubles the images to test. Commands and storage stay with the model, as HomeKit needs both.

### Choosing them

| Chosen | Core | Model | Coordinator | Status page |
| :--- | :---: | :---: | :---: | :---: |
| `SERVER_MODE=tanoclo` or `tado` | Yes | | | |
| `SERVER_MODE=none` | Yes | Yes | Yes | Yes |
| `HOMEKIT=1` | Yes | Yes | | Yes |
| `BRIDGE_MODEL=1` | Yes | Yes | | Yes |

- The rows add up: `SERVER_MODE=none HOMEKIT=1` has all four.
- `STATUS_PAGE=0` leaves the page out, which frees some memory beside HomeKit.
- `BRIDGE_SEND=1` needs the model, as today. It stays off by default.
- `BRIDGE_FRAMEWORK` goes. The build stops and names `BRIDGE_MODEL` if it is still given.

**Size.** Today the whole framework adds 20,456 bytes of flash and 6,044 bytes of memory to the default image (`11b7166`). With the core alone it should add far less, as most of that is the model [I]. It is measured at step 3.

### Managing the bridge: `bridge_manage.h`

In the core, so every image has it. Any protocol may call it, from the framework's task. None of these functions waits.

```c
/* --- Pairing window ------------------------------------------------------ */
/* Open it for secs, or as long as the bridge allows, or close it. Returns a
 * ticket for the outcome, 0 if another request is in work: ask again. */
uint32_t bridge_pairing_request(bool open, uint32_t secs);
/* True if the radio had not taken it: it then never happens. */
bool bridge_pairing_withdraw(uint32_t ticket);
/* The outcome of that request, once. secs: how long the window stays open. */
bool bridge_pairing_result_take(uint32_t ticket, enum bridge_pairing_result *r, uint32_t *secs);
bool bridge_pairing_is_open(void);

/* --- Updating the bridge -------------------------------------------------- */
/* One sender at a time. Returns a ticket, 0 while another sends an image. A
 * sender that falls silent loses its turn. */
uint32_t bridge_update_begin(void);
/* The next block, copied. signed_in: the caller's own connection is good. */
bool bridge_update_block(uint32_t ticket, uint32_t num, bool more,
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

- **Two callers at once** is what the ticket is for. Today's interface has room for one: with two, one could take the other's answer. The first to ask is served, and the pair button keeps working as it does now.
- **The framework does not know who is asking.** Each protocol lets only signed-in users through, and each decides what it shows. HomeKit gets nothing new by this.
- **No keys here.** Nothing in this header returns the network key or a sign-in.
- **A new device** shows up in the model's list of devices. The report that a server wants stays in the server's interface.

### For a server alone: `bridge_server.h`

| Function | Status |
| :--- | :--- |
| `bridge_server_set()`, `bridge_server_receive()` | As today: plug a server in, and pass its message to a device |
| `bridge_server_identity_get()` | Serial and login, for signing in |
| `bridge_server_devices()` | The home's devices and when each was heard, for the neighbour report |
| `bridge_server_joiner_peek()`, `_pop()`, `_is_waiting()` | A device that has just paired, with the key it was given |
| `bridge_server_network_key_get()` | The network key. Never logged |
| `bridge_server_connected_set()` | Shows on the cloud light |

An image with no server has none of these.

**The hold for a new device stays on the server's side.** The core takes the devices' messages from the board. Before it gives one to the server, it asks whether that device must still wait, through a second function in `struct bridge_server`. The rule is the server's, and the 1.5 KB buffer for it is borrowed only while it is needed.

### The board: `board_interface.h`

"The board" is the hardware and the firmware on it. Its functions start with `board_`, and an ESP32 provides them instead. Sending to a device is in both of today's files, and becomes one function.

| Needed by | Functions | What for |
| :--- | ---: | :--- |
| Core | 22 | Sending to a device, its messages, the device list, new devices, pairing window, network key, updates, identity, versions, restart, light, log |
| Model | 9 | Storage, locks, a device's serial, random numbers |
| **Total** | **31** | 34 in two files today |

A board that runs the core alone provides 22. So an ESP32 can start as a plain relay, and gain zones and HomeKit later.

### Steps

Each one passes the session test with its checks unchanged, and all the others.

1. **One board interface.** Put the two files together, rename to `board_`, and make the two ways to send into one.
2. **The core.** Build it into every image. The session uses `bridge_server.h`, and `server_port.h` goes. This step moves the order around a new device, so it is the one to be careful with.
3. **The model and the status page become options**, with the layer check. Measure every image.
4. **`bridge_manage.h`**, with tests for two callers at once. The session, the owner's update tool, the status page and HomeKit's serial and version use it in place of the firmware's own functions.
5. **A separate safety review**, before any of it is flashed.

The review of what is built so far comes first, and its fixes go in before step 1.

### To decide

| # | Question | Recommended |
| :--- | :--- | :--- |
| 1 | Drop the default image that relays without any framework code | Yes. Two relays mean two things to test. `main` keeps the old one |
| 2 | Show pairing, updates or restart in HomeKit now | No. Offer them in the framework first, and choose what people see later |
| 3 | The status page in HomeKit images | Keep it as today. `STATUS_PAGE=0` is there if memory gets short |

---

# Built so far

**Built 2026-12-23. Not reviewed, and not run on a bridge.** The files that connect to a server are in `src/server/`. This page is the interface through which they use the bridge, instead of calling its radio, update and board code directly, so that the same files can serve an ESP32.

## In short

- **Before** `session.c` did two jobs: it talked to the server, and it reached into about ten of the firmware's modules to do what the server asks of the bridge.
- **Now** it calls one header, `server_port.h`, with 21 functions. The firmware provides them in one file, `src/board/server_port.c`.
- **Nothing changes** for a server, a device or a user: the same messages in the same order, and no change to what is kept in flash.
- **The order around a new device** is the risky part. A test of the whole session came first, and its checks pass unchanged with the interface in between.
- **This does not finish the ESP32 side.** The TLS connection and two flash records need their own work ("What this leaves").

## The picture

```mermaid
flowchart TB
  SRV["Server: tanoclo or tado"]
  subgraph conn["src/server/"]
    WS["Connection: TLS, WebSocket"]
    SES["Session: signs in, answers the server, reports"]
  end
  subgraph fw["bridge/"]
    BF["Bridge framework: reads and relays devices' messages"]
  end
  SP["server_port.h: 21 functions"]
  BP["bridge_port.h: 13 functions"]
  subgraph board["This bridge, or an ESP32"]
    SPC["src/board/server_port.c"]
    R["Radio and pairing"]
    U["Updates and restart"]
    I["Identity, light"]
  end
  DEV["Valves, sensors, thermostats"]
  SRV <--> WS
  WS <--> SES
  SES <-- "relays through" --> BF
  SES -- "takes devices' messages, does what the server asks of the bridge" --> SP
  BF --> BP
  SP --> SPC
  SPC --> R
  SPC --> U
  SPC --> I
  BP --> R
  R <--> DEV
```

A device's message comes to the session through `server_port.h`, and the session holds it back if the device is new. It then goes through the framework to the server, and the server's messages go through the framework to the radio. The default image has no framework, so `server_port.h` cannot depend on `bridge/`. There the session relays by itself.

## The interface

| Group | Functions | What a server uses it for |
| :--- | ---: | :--- |
| Identity | 1 | Signing in |
| Devices' messages | 4 | The relay, and refusing messages for devices that are not the home's |
| New devices | 3 | Reporting a device that has just paired |
| Pairing window | 4 | "Add a device" in the server's app |
| Network key | 1 | The server's request for it |
| Updates | 6 | Sending an image, and reporting which one runs |
| Bridge | 2 | Restart, and the cloud light |

[`src/server/server_port.h`](../src/server/server_port.h) has the functions with what each promises.

The other direction exists already. The firmware calls the four functions of `src/server/session.h`: run a pass, write the minute's log line, and ask whether the bridge is signed in and what the time is. Logging, random numbers and the uptime stay as they are (`log.h`, `rng.h`, the tick count), as every module uses them.

## When a new device pairs

tanoclo refuses a device's first request if it comes before the bridge's report of that device. Five steps keep the order:

```mermaid
sequenceDiagram
  participant D as New device
  participant F as Firmware
  participant S as Session
  participant V as Server
  D->>F: Answers the pairing
  F->>F: 1. Adds it to the new devices
  D->>F: Asks to sign in
  F->>F: 2. Queues the message
  S->>F: joiner_peek
  S->>V: 3. Report, first copy
  S->>F: uplink_peek
  S->>V: 4. The device's message
  V->>S: Report taken
  S->>F: joiner_pop
  S->>V: 5. Report, second copy, 10 s after the first
```

| Rule | Who keeps it |
| :--- | :--- |
| A device is among the new ones before its own messages are queued | The firmware: one task does both, in that order |
| Its messages wait until the first copy has gone, 10 s at most, while other devices' go on | The session, with `server_port_joiner_is_waiting()` |
| Every first copy goes before any second copy | The session |
| Every copy of the network key is wiped after use | Each side, for its own copies |

The rules are as before. They are now written down where the two sides meet.

## What moved

| Before | Now |
| :--- | :--- |
| `src/pair_found.[ch]` holds the radio's queue of new devices, and the report's message, answer, repeats and second copies | The queue stayed. The rest is in `src/server/joiner_report.[ch]` |
| `src/pair_remote.[ch]` holds the request to the radio, and the server's message, its checks and its copies | The request stayed. The rest is in `src/server/pair_request.[ch]` |
| The table of the home's devices was in `session.c`, and again in `src/board/coord_port.c` for no server | Once, in `src/board/devices.c`, for both |
| `port_message_send()` and reading the device list at boot were written twice, in the same two files | Once, beside that table |
| `src/members.c` also refused firmware for devices in tado mode | That rule is in the session, before the check for the home's devices. Only a server can send firmware |
| The power light's code for a missing identity, the log line for a full queue of new devices, and the channel in the pairing log line | The firmware does these itself |
| `report.c` read the update task's state | `src/board/image_report.c` does, for `server_port.c` |

The table is the one place where the two sides share memory. Both use it from the same task. Passing entries through functions instead would mean rewriting how neighbours are reported, for no gain today.

## Steps

1. **A test of the whole session, on today's code. Built 2026-12-23 [V host].** `tests/host/test_session.c` runs the real `session.c`, pairing modules and table against a scripted server and a pretend radio: signing in, two devices pairing at once, a full send queue, a lost connection in the middle of a report, a pairing request that is repeated, an update, a restart, and what is reported. It checks the messages, their order, and that no secret is logged, in 28 cases, for tanoclo and tado's cloud, with and without the framework. Of 39 mistakes put into the code on purpose, it catches 37. The other two change nothing that can be seen, as the session refuses the same thing in a second place. With the interface in between, 42 of 47 are caught. The other five change nothing a server or a device can see: four are refused in a second place too, and one only loses a log line.
2. **Split the two pairing modules. Built 2026-12-23 [V host].** Moves only.
3. **Add the interface**, with `src/board/server_port.c`. **Built 2026-12-23 [V host].** The test from step 1 passes with its checks unchanged. Two things differ from what was agreed: sending to a device answers only whether it was queued, as the session checks first and says why it refuses, and the window is asked for in seconds, as the bridge sets the limit.
4. **Tighten the layer check. Built 2026-12-23.** `session.c` lost its exception: nothing in `src/server/` may include the radio's, the update task's or the board's code.
5. **Review**, before any of it is flashed. Next. It changes every image with a server.

The images stay about the same size, as the calls are the same ones behind another name: the default image grew by 80 bytes, and the one with the framework shrank by 44. The HomeKit image has the least memory to spare, 2384 bytes, 8 fewer than before.

## What this leaves

- **TLS.** `tls.c` calls lwIP directly from its own task. An ESP32 runs lwIP in a task of its own, so that file needs changes there, or a small layer for the network connection.
- **Two flash records.** `server_cfg.c` (which server) and `etag.c` read and write this bridge's own record format through `store.h`. An ESP32 needs another store behind them.
- **The task.** `session.c`, `ws.c` and `tls.c` use FreeRTOS for the time. ESP-IDF has it too.
- **The step after.** With those done the folder can become `servers/`, as in [`bridge-framework.md`](bridge-framework.md).

## Decided 2026-12-23 (fork owner)

| # | Question | Decision |
| :--- | :--- | :--- |
| 1 | Write the session's test first | Yes. It is the only proof that the order around a new device is kept |
| 2 | The name `server_port.h` | Kept. `port_` alone already means what the framework needs from a board |
| 3 | Share the table of devices, or pass entries through functions | Shared, as above |
