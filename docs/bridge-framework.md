# The bridge framework, for this firmware and an ESP32

Design, 2026-12-22. Steps 1 to 4 are built: what the board provides and the calls below are in the code, and the files are in `bridge/` ("Steps"). The aim is one copy of the bridge framework that both this firmware and a later ESP32 firmware build on. What the framework does is in `bridge.md`, `coordinator.md` and `schedules.md`, and how tado's app sets a home up in `tado-app-flows.md`; this note is only about where its files live and what a board gives it.

Marks as in the other notes: **[D]** documented in a reference repository, **[I]** our own inference or choice. Statements about our own code were read from the code on the day above.

## In short

- The shared files move into one folder, `bridge/`, which needs nothing outside itself.
- A board provides the functions of one header, `board_interface.h`. An image needs only those of the parts that it has (`bridge-interfaces.md`, "The board", counts them).
- A board calls the framework through one header as well, in the same way with a server and without.
- A server's connection plugs in at a header of its own, and the framework relays its messages.
- The folder becomes a repository of its own, used as a git submodule, once a second firmware needs it. Until then one commit can change both sides.

```mermaid
flowchart TB
  subgraph lib["bridge/"]
    P["bridge.h: read, command, configure"]
    M["Model: what is known"]
    G["Messaging: what messages mean"]
    C["Coordinator: what is decided"]
    CO["Core: carries every message, manages the bridge"]
    K["Storage: what is kept"]
    ST["Status page or config page"]
    BI["board_interface.h"]
  end
  subgraph bridge["Bridge firmware"]
    B1["HomeKit with Apple's ADK"]
    B2["CC110L radio, SPI flash, lwIP, updates"]
  end
  subgraph esp["ESP32 firmware"]
    E1["HomeKit or Matter"]
    E2["868 MHz radio, flash partition, Wi-Fi or Ethernet, updates"]
  end
  B1 --> P
  E1 --> P
  P --> M
  P --> C
  C --> M
  C --> G
  C --> K
  G --> M
  K --> M
  ST --> P
  G --> CO
  CO --> BI
  K --> BI
  BI -. "provided by" .-> B2
  BI -. "provided by" .-> E2
```

## Folder layout

```text
bridge/
  CMakeLists.txt        a component under ESP-IDF
  LICENSE, NOTICE       step 5
  include/
    bridge.h            what HomeKit, Matter or a page uses
    bridge_network.h    what the firmware calls
    bridge_server.h     where a server's connection plugs in
    board_interface.h   what the board provides
    bridge_manage.h     pairing, updates and a restart
    members.h           which devices are the home's, and when each was heard
    status_page.h       the page's text, for the board to serve, beside a server
    config_page.h       the config page and its requests, with no server
    coap.h              the CoAP codec, which the firmware uses too
  bridge_network.c, command.c, bridge.c, bridge_configure.c, bridge_internal.h, bridge_crc32.h
  core/                 in every image
    relay               messages between the devices and the server
    uplink_hold         a new device's messages, until the server knows of it
    members             the home's devices
    manage              pairing, updates, restart
    coap                the message format
  model/                what is known
    device              readings, battery, serial, name
    device_slot         which device is in which slot of the board's list
    zone                target, mode, climate, owner, name, hot water
    system              controllers seen, circuits, offsets
  messaging/            what messages mean
    exchange            reading messages, sending commands until answered
  coordinator/          what is decided, with no server only
    zone_config         creating and changing zones, and one for each device that pairs
    schedule            setting and running schedules
    request             answering devices' requests
    utc_clock           the time
    time_zone           time zone rules
  storage/              what is kept
    kvs                 the key-value stores, the framework's and a local protocol's
    flash_wipe          erasing what a local protocol kept, in every image
    snapshot            saving and restoring the model
    flash_pair          records of two copies each, for the next two
    schedule_store      weekly schedules
    records             a local protocol's records, only with BRIDGE_RECORDS=1
  status/               status_page, beside a server
  config/               the config page, with no server only
  tests/                step 5: the host tests, with a board made of plain RAM
  docs/                 step 5: bridge.md, schedules.md, the shared part of coordinator.md
```

The folder says what kind of work it is, and the file says what it is about. The core is in every image. The model, messaging and storage come with `BRIDGE_MODEL=1`, but for the weekly schedules, which only an image with no server has. None of them uses the coordinator. `tests/host/check_layers.sh` checks that.

### Names

These are the project's own rules [I]:

- A file is a singular noun: `device`, `schedule`.
- A function is prefix, object, verb, and the verb comes last: `bridge_zone_name_set()`, `schedule_store_read()`. A question has `is_`: `bridge_time_is_known()`.
- The prefix says who it is for:

| Prefix | Who | Example |
| :--- | :--- | :--- |
| `bridge_` | A protocol calls it (`bridge.h`), a server's connection (`bridge_server.h`), or the firmware (`bridge_network.h`). What all of the framework's files share has it too (`bridge_internal.h`) | `bridge_zone_get()`, `bridge_uplink_poll()` |
| `board_` | The board provides it (`board_interface.h`). The firmware's own `src/board.h`, for pins and lights, has the prefix too | `board_message_send()` |
| The file's name | The framework's own files call it | `device_battery_set()` |

- "The bridge framework" is this code. "The bridge" is the box.
- The verbs mean one thing each. `get` reads and `set` writes a value. `take` reads what changed and clears it. `receive` hands over a message, `send` sends one. `read` takes in a message or a record. `poll` is called again and again. `load` and `save` are for what is kept over a restart.
- `coap.h` keeps the names it had, as the rest of the firmware uses it too, and the counters (`exchange_counts()`, `schedule_counts()`) have no verb.
- A zone is a zone everywhere in the code and in the names that the bridge makes up, "Zone 3" (2026-12-29, [`pairing-journey.md`](pairing-journey.md), "What the page says") **[V host]**. So is the product name that a Matter app reads for a zone's endpoint (fork owner, 2026-12-29; `matter/mt_home.c:333`) **[V host]**. "Room" stays in a name stored before.

### Where the files came from

The left column is the code before step 1.

| Before | Then |
| :--- | :--- |
| `src/local/local.h`, `local.c`, `local_configure.c` | `bridge/`, without the part a protocol provides |
| `src/local/local.h`, "What a protocol provides", and `no_protocol.c` | The firmware: it names lwIP's `struct netif`, which an ESP32 firmware may not share |
| The neutral files of `src/local/model/` and `src/local/coordinator/` | `bridge/`, in `model/`, `messaging/`, `coordinator/` and `storage/` |
| `src/local/local_port.c` | Split. Choosing what becomes of a command, noticing a reused device slot and the log lines go to the framework; reading the device list and the locks stay, in `src/board/` |
| `src/local/coordinator/coord_port.c` | Split. The order in which a device's message is answered goes to the framework; members, joiners, the time server and the LED stay, in `src/board/` |
| `src/local/model/kvs_flash.c`, `src/local/coordinator/schedule_flash.c` | One file in the firmware, behind the five storage functions |
| `src/local/coordinator/coord_update*` | Stayed in the firmware, in `src/update_direct/`, until the config page replaced it on 2026-12-30 (`coordinator.md`, "Updating the bridge") |
| `src/status/status_page.*` | `bridge/status/` |
| `src/web/web_tcp.c`, `src/homekit/` | Stay in the firmware |
| `src/coap.[ch]` | `bridge/core/`, its header in `bridge/include/`; the rest of the firmware includes it from there |

**Updates stay out [I].** `coord_update.c` (removed 2026-12-30) built without the board, but it was written around this firmware's image header and slots (`src/fwimg.h`, `src/fwupd.h`). An ESP32 has its own image format, slots and rollback. Leaving updates out takes nine functions off the port, and every need for mbedTLS out of the framework.

**CRC-32 [I].** `src/crc32.h` is one function of ten lines, which the firmware's own records and relay use too. The framework has a copy under its own name (`bridge_crc32.h`), so that neither side needs the other for it.

## What a board provides

What the parts above the core use of `bridge/include/board_interface.h`, comments shortened. What the core needs is in `bridge-interfaces.md`.

```c
/* --- Storage: raw flash, in erase units of 4096 bytes ------------------------ */
enum board_area {
    BOARD_AREA_RECORD,    /* 2 units */
    BOARD_AREA_SCHEDULES, /* 34 units: two for each of 16 zones and the hot water */
    BOARD_AREA_PROTOCOL,  /* 32 units: all that a local protocol keeps */
};
/* open() comes before an erase or a program, close() after. A program is at most
 * 64 bytes, on a multiple of 64. An erased byte reads 0xFF. */
void board_flash_open(enum board_area a);
void board_flash_close(enum board_area a);
bool board_flash_read(enum board_area a, uint32_t off, uint8_t *dst, size_t n);
bool board_flash_program(enum board_area a, uint32_t off, const uint8_t *src, size_t n);
bool board_flash_erase(enum board_area a, unsigned unit);
/* No update is on trial. Only for an image with a local protocol. */
bool board_image_is_confirmed(void);

/* --- Tasks: around copies of a few microseconds. Never nested ------------------ */
void board_lock(void);
void board_unlock(void);

/* --- The device list: slot 0 to 63, kept over a restart ---------------------- */
struct board_device {
    uint8_t iid[8];    /* the device's address in the network */
    uint8_t serial[8]; /* packed; all 0 if not known */
    bool    removed;   /* it has left the home */
    bool    gen;       /* flips each time the slot goes to another device */
};
/* False if the slot is empty, or could not be read just now. */
bool board_device_get(unsigned slot, struct board_device *out);
/* The device named its serial. It may be kept later, or dropped if the slot has
 * gone to another device: the framework gives it again. */
void board_device_serial_set(unsigned slot, const uint8_t iid[8], const uint8_t serial[8]);

/* --- Others ------------------------------------------------------------------- */
void board_random_get(uint8_t *out, size_t n); /* cryptographic quality */
void board_sha256_get(const uint8_t *p, size_t n, uint8_t out[32]); /* for the config page */

/* --- For people -------------------------------------------------------------- */
void board_log_write(const char *line); /* no serial, key or home number is in it */
```

A message to a device goes to the core, which checks that the device is one of the home's and hands it to `board_message_send()`.

How the 33 became 13 at step 1:

| Today | Count | Then |
| :--- | ---: | :--- |
| `local_kvs_port_*` and `schedule_store_port_*`, storage | 10 | 5, with the area as an argument |
| `local_kvs_port_lock`, `_unlock` | 2 | 2 |
| Slot, address, serial (read, set) and generations (read, set) | 6 | 2: the framework finds slots and compares generations itself; `board_network_is_active()` came later, as an empty list means nothing without a network |
| `zone_model_port_command`, `coord_schedule_port_write` | 2 | None: both only choose between functions of the framework |
| `zone_feed_port_send`, `_random` | 2 | 2 |
| `zone_feed_port_offline`, a log line | 1 | 1, `board_log_write`, which also takes the other log lines |
| `status_page_port_image` | 1 | 1, and none since `bridge_manage.h` says it (`bridge-interfaces.md`, step 4) |
| `coord_update_port_*` | 9 | None: updates stay in the firmware |

## What a board calls

```c
/* --- One task, "the framework's" (net on the bridge) --------------------------- */
void bridge_boot(void); /* once bridge_flash_boot() has run */
/* Takes the devices' messages from the board. Each answers one of the framework's
 * own, or goes on to the server, or with none is answered. With a server its
 * connection calls this. */
void bridge_uplink_poll(uint32_t now_ms);
/* What a zone's owner pushes to the rest of its zone. */
void bridge_push_receive(const uint8_t ipv6[16], const uint8_t *coap, size_t len, uint32_t now_ms);
void bridge_poll(uint32_t now_ms); /* at least every second, once the device list can be read */
void bridge_minute_log(void);
/* With no server alone: the time, when the board learns it, and carried on since. */
bool bridge_clock_set(uint32_t unix_s, uint32_t now_ms);
bool bridge_clock_get(uint32_t now_ms, uint32_t *unix_s);

/* --- The task that owns the flash (radio on the bridge, may be the same one) ----- */
void bridge_flash_boot(bool flash_ok);
bool bridge_flash_is_due(uint32_t now_ms);
void bridge_flash_run(uint32_t now_ms); /* one short job, at a quiet moment */
bool bridge_reset(bool everything, uint32_t now_ms); /* the last step of one */
```

The radio must not wait while the bridge writes its flash, so storage work stays a job that the flash's task picks up. A board without that problem calls `bridge_flash_run()` in the same loop.

**The radio's own work is not here.** Joining, keys, wake-up trains, acknowledgements and resends stay with the firmware. The framework sees whole CoAP messages, after decryption.

**Two build settings** take the place of `SERVER_MODE` inside the framework:

| Setting | Meaning |
| :--- | :--- |
| `BRIDGE_COORDINATOR` | 1: no server, the framework runs the home. 0: it follows a server, and `configure` answers `BRIDGE_NOT_HERE` |
| `BRIDGE_SEND` | The firmware's build option of the same name. 0 refuses commands and makes the schedule a dry run |
| `BRIDGE_RECORDS` | The firmware's build option of the same name. 1 gives a local protocol records that stay over a restart, only with no server (`local-apps.md`). A protocol that needs them sets it |
| `BRIDGE_PROTOCOL_KVS` | 1 gives a local protocol a key-value store instead, as HomeKit has. `HOMEKIT=1` sets it |

## On an ESP32

A first board is in [`boards/esp32s3/`](../boards/esp32s3/README.md), with storage, the time, the config page and the shared radio code, run in Espressif's emulator (2026-12-23).

- **Storage.** A raw data partition of 272 KB (68 units), not NVS: the records already survive a power cut, and the partition calls match the five functions one for one. What was kept is there after a restart in the emulator. The partition must not be encrypted, as an erased byte would then not read 0xFF **[I]**. The schedules hold no secret, but a local protocol's records do (`local-apps.md`).
- **Radio.** freedo runs an ESP32 with a CC1101, near relative of our CC110L, against tado devices **[D]** (`freedo/firmware/cc1101_bridge/cc1101_bridge.ino`; `radio-runtime.md`). There the ESP32 is only the radio and a computer runs the logic, on two cores with the radio on one. All of it on one ESP32, beside Wi-Fi, is not shown by any repository we have. The plan is in [`esp32-radio.md`](boards/esp32s3/esp32-radio.md).
- **Protocol files.** `src/mac.c`, `ccm.c`, `lowpan.c`, `csl.c`, `relay.c` and others are derived from freedo (Apache-2.0, `THIRD_PARTY_NOTICES.md`). A second library could hold them later, once the ESP32's radio shows what really is common.
- **Network, updates.** ESP-IDF's own. Wi-Fi is the default, with no part to add, and Ethernet stays possible.
- **Time.** The IB01's packets and checks (`src/board/coord_sntp.c`) over ESP-IDF's sockets. ESP-IDF's own client does not check that an answer belongs to a request.

## A server

Built 2026-12-22 **[V host]**, not run on hardware. It takes the code further from upstream, which the fork owner accepts.

**The framework does the relaying.** Something has to answer the devices: a server, or the framework's own coordinator, never both. Those are two choices for one role. HomeKit and Matter have another: they read, command and configure. So a server plugs into the framework too, at an interface of its own, and nothing goes around the framework.

```mermaid
flowchart TB
  HK["HomeKit, Matter, a server of the owner's"] -->|"bridge.h: read, command, configure"| B
  SV["Connection to tado or tanoclo"] <-->|"bridge_server.h: the devices' own messages"| B
  B["Bridge framework: model, messaging, coordinator, storage"]
  B <-->|"bridge_network.h, board_interface.h"| N["Board: radio, flash, network"]
```

The messages' part of `bridge/include/bridge_server.h`, comments shortened:

```c
struct bridge_server {
    /* A device's message for the server. False if it cannot be taken now: it is
     * then given again. True too if it is dropped, as without a connection. */
    bool (*send)(const uint8_t ipv6[16], uint16_t udp_port, const uint8_t *coap, size_t len);
    /* This device's messages are to wait, 10 s at most. */
    bool (*must_wait)(const uint8_t ipv6[16]);
};
void bridge_server_set(const struct bridge_server *server);
/* The server's message to a device. False if it could not be queued. */
bool bridge_server_receive(const uint8_t ipv6[16], uint16_t udp_port, const uint8_t *coap, size_t len);
```

- **The bytes stay as they are.** The framework understands only part of the messages, so ones built from the model would lose the rest. The UDP port goes along, as a request goes to the port the server names. A server of the owner's own can use `bridge.h`, as HomeKit does.
- **What stays outside.** On this bridge `src/server/session.c`, `src/server/tls.c` and `src/server/ws.c` sign in, encrypt, and answer what the server asks of the bridge itself. The session also says which new device must wait until it is reported, and in tado mode refuses firmware.
- **The connection has a folder of its own**, `src/server/`, since 2026-12-23: signing in, TLS, WebSocket, the bridge's own requests and reports, and what the server asks of the bridge. It uses the framework alone, `bridge_server.h` and `bridge_manage.h`, which `tests/host/check_layers.sh` checks and [`bridge-interfaces.md`](bridge-interfaces.md) describes, so the folder can become `servers/` below once its other ties are gone.
- **The default image** has the core and nothing else of the framework, since 2026-12-23. `main` has the relay from before, as a known version to go back to.
- **What is checked.** `test_bridge` passes 4,000 messages each way, of any bytes and every length up to the longest. `test_link` compares the datagrams on air with those of the server's whole frame, and `test_ws_send` the bytes to the server. `test_session` runs the session itself against a scripted server.
- **Only without the coordinator, so far.** An image has a server or the coordinator. Choosing while running needs both in one image, so it suits an ESP32 better than the 448 KB here.

Later, a repository of its own would have the framework in `bridge/`, and beside it `protocols/` (HomeKit, Matter), `servers/` (tado, tanoclo: sign-in, TLS, WebSocket) and `boards/` (STM32, and the ESP32-S3 that is there now).

## Licences

This repository's MIT licence and copyright notice go with the files. `bridge/model/device.c` also holds battery rules derived from freedo, so the framework carries the Apache-2.0 text and freedo's notice.

## Steps

1. **Narrow the port, in place. Built 2026-12-22 [V host].** The 13 functions and `bridge_network.h`, with the files still where they were. The host tests' own checks are unchanged, apart from two lines of the status page's text, and `tests/host/test_bridge.c` runs the framework as a whole on a board of plain RAM. Not run on hardware.
2. **Move the files. Built 2026-12-22 [V host].** Into `bridge/` as renames, with only the includes and the build files changed, so that the history follows them. The firmware's include path has only `bridge/include/`, so it cannot use what is behind it. The framework builds without `src/`. Not run on hardware.
3. **Relay through the framework. Built 2026-12-22 [V host].** At first in images that had the framework, since 2026-12-23 in every image ("A server"). Not run on hardware.
4. **Build it under ESP-IDF. Built 2026-12-23, run in an emulator only.** `bridge/CMakeLists.txt` makes it a component, and `boards/esp32s3/` is a first board, with real storage and at that time no radio. No file of the framework had to change. Its own test, `test_bridge.c`, passes on the ESP32-S3's processor with a server and without. The tests stay in `tests/host/` until step 5.
5. **Split it off** with its history when an ESP32 has exchanged a message with a device, and use it here as a submodule.

After step 2 the files were sorted into the layout above, with no change in what they do or keep (2026-12-22) **[V host]**. A second review compared the code before and after and found the same three images safe to flash. The whole then took the name "bridge framework", before that "local framework", as names only.

Steps 1 and 2 change every image with the framework. A review of both on 2026-12-22 found them safe to flash with `BRIDGE_SEND=0`: the default image, the framework beside a server, and no server. It did not cover an image built for tado's cloud, `BRIDGE_SEND=1` or HomeKit, and nothing has run on hardware. If a first run on a real bridge comes soon, it is better done before step 1, on code that has been reviewed.

HomeKit (`homekit.md`) uses `bridge.h` alone, so the move changed only names in it (2026-12-23) **[V host]**.

## To settle

| # | Question | Suggestion |
| :--- | :--- | :--- |
| 1 | The name | **Settled 2026-12-22 (fork owner):** bridge framework. It holds no brand name |
| 2 | `src/coap.[ch]` is upstream's. Moving it makes merges from upstream harder | Move it: one copy, and git follows a rename. The other way is a copy under other names, about 400 lines |
| 3 | `now_ms` starts again after 49.7 days. The callers divided it, so the seconds jumped back then | **Settled in step 1:** the framework counts its own seconds from the difference. Before, a command waiting for its answer at that moment was not sent again, and a bridge with no server asked for no zone's state, until the uptime had passed the old value: up to 49.7 days |
| 4 | More than one server's messages, or none, chosen while running | Not in this firmware: the setting stays fixed by the build. "A server" has it for an ESP32 |
