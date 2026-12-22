# The local framework as a library

Design, 2026-12-22. Steps 1 and 2 are built: the port and the calls below are in the code, and the files are in `framework/` ("Steps"). The aim is one copy of the local framework that both this firmware and a later ESP32 firmware build on. What the framework does is in `local-framework.md`, `coordinator.md` and `schedules.md`; this note is only about where its files live and what a board gives it.

Marks as in the other notes: **[D]** documented in a reference repository, **[I]** our own inference or choice. Statements about our own code were read from the code on the day above.

## In short

- The shared files move into one folder, `framework/`, which needs nothing outside itself.
- A board provides 13 functions in one header. Before step 1 the same files asked for 33, in 8 headers.
- A board calls the framework through one header as well, in the same way with a server and without.
- The folder becomes a repository of its own, used as a git submodule, once a second firmware needs it. Until then one commit can change both sides.

```mermaid
flowchart TB
  subgraph lib["framework/"]
    P["local.h: read, command, configure"]
    M["Model: what is known"]
    G["Messaging: what is said"]
    C["Coordinator: what is decided"]
    K["Storage: what is kept"]
    ST["Status page text"]
    PORT["framework_port.h"]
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
  G --> PORT
  K --> PORT
  PORT -. "provided by" .-> B2
  PORT -. "provided by" .-> E2
```

## Folder layout

```text
framework/
  CMakeLists.txt        step 3: a component under ESP-IDF
  LICENSE, NOTICE       step 4
  include/
    local.h             what HomeKit, Matter or a page uses
    framework.h         what the firmware calls
    framework_port.h    what the board provides
    status_page.h       the page's text, for the board to serve
    coap.h              the CoAP codec, which the firmware uses too
  framework.c, command.c, local.c, local_configure.c, framework_internal.h, framework_crc32.h
  model/                what is known
    device              readings, battery, serial, name
    device_slot         which device is in which slot of the board's list
    zone                target, mode, climate, owner, name, hot water
    system              boiler interface, circuit, offsets
  messaging/            what is said
    coap                the message format
    exchange            reading messages, sending commands until answered
  coordinator/          what is decided, with no server only
    zone_config         creating and changing zones
    schedule            setting and running schedules
    request             answering devices' requests
    utc_clock           the time
    time_zone           time zone rules
  storage/              what is kept
    kvs                 the key-value store
    snapshot            saving and restoring the model
    schedule_store      weekly schedules
  status/               status_page
  tests/                step 3: the host tests, with a board made of plain RAM
  docs/                 step 4: local-framework.md, schedules.md, the shared part of coordinator.md
```

The folder says what kind of work it is, and the file says what it is about. The model, messaging and storage are in every image with the framework, but for the weekly schedules, which only an image with no server has. None of them uses the coordinator. `tests/host/check_layers.sh` checks that.

### Names

These are the project's own rules [I]:

- A file is a singular noun: `device`, `schedule`.
- A function is prefix, object, verb, and the verb comes last: `local_zone_name_set()`, `schedule_store_read()`. A question has `is_`: `local_time_is_known()`.
- The prefix says who it is for:

| Prefix | Who | Example |
| :--- | :--- | :--- |
| `local_` | A local protocol or the status page calls it (`local.h`) | `local_zone_get()` |
| `framework_` | The firmware calls it (`framework.h`), or every part of the framework shares it (`framework_internal.h`) | `framework_uplink_receive()` |
| `port_` | The board provides it (`framework_port.h`) | `port_message_send()` |
| The file's name | The framework's own files call it | `device_battery_set()` |

- The verbs mean one thing each. `get` reads and `set` writes a value. `take` reads what changed and clears it. `receive` hands over a message, `send` sends one. `read` takes in a message or a record. `poll` is called again and again. `load` and `save` are for what is kept over a restart.
- `coap.h` keeps the names it had, as the rest of the firmware uses it too, and the counters (`exchange_counts()`, `schedule_counts()`) have no verb.
- A zone is a zone everywhere in the code. "Room" stays only in names that people read, such as "Room 3".

### Where the files came from

The left column is the code before step 1.

| Before | Then |
| :--- | :--- |
| `src/local/local.h`, `local.c`, `local_configure.c` | `framework/`, without the part a protocol provides |
| `src/local/local.h`, "What a protocol provides", and `no_protocol.c` | The firmware: it names lwIP's `struct netif`, which an ESP32 firmware may not share |
| The neutral files of `src/local/model/` and `src/local/coordinator/` | `framework/`, in `model/`, `messaging/`, `coordinator/` and `storage/` |
| `src/local/local_port.c` | Split. Choosing what becomes of a command, noticing a reused device slot and the log lines go to the framework; reading the device list and the locks stay |
| `src/local/coordinator/coord_port.c` | Split. The order in which a device's message is answered goes to the framework; members, joiners, the time server and the LED stay, in `src/local/` |
| `src/local/model/kvs_flash.c`, `src/local/coordinator/schedule_flash.c` | One file in the firmware, behind the five storage functions |
| `src/local/coordinator/coord_update*` | Stays in the firmware, in `src/update_direct/` |
| `src/status/status_page.*` | `framework/status/` |
| `src/status/status_tcp.c`, `src/homekit/` | Stay in the firmware |
| `src/coap.[ch]` | `framework/messaging/`; the rest of the firmware includes it from there |

**Updates stay out [I].** `coord_update.c` builds without the board, but it is written around this firmware's image header and slots (`src/fwimg.h`, `src/fwupd.h`). An ESP32 has its own image format, slots and rollback. Leaving updates out takes nine functions off the port, and every need for mbedTLS out of the library.

**CRC-32 [I].** `src/crc32.h` is one function of ten lines, which the firmware's own records and relay use too. The framework has a copy under its own name (`framework_crc32.h`), so that neither side needs the other for it.

## What a board provides

The whole of `framework/include/framework_port.h`, comments shortened:

```c
/* --- Storage: raw flash, in erase units of 4096 bytes ------------------------ */
enum port_area {
    PORT_AREA_RECORD,    /* 2 units */
    PORT_AREA_SCHEDULES, /* 34 units: two for each of 16 zones and the hot water */
};
/* open() comes before an erase or a program, close() after. A program is at most
 * 64 bytes, on a multiple of 64. An erased byte reads 0xFF. */
void port_flash_open(enum port_area a);
void port_flash_close(enum port_area a);
bool port_flash_read(enum port_area a, uint32_t off, uint8_t *dst, size_t n);
bool port_flash_program(enum port_area a, uint32_t off, const uint8_t *src, size_t n);
bool port_flash_erase(enum port_area a, unsigned unit);

/* --- Tasks: around copies of a few microseconds. Never nested ------------------ */
void port_lock(void);
void port_unlock(void);

/* --- The device list: slot 0 to 63, kept over a restart ---------------------- */
struct port_device {
    uint8_t iid[8];    /* the device's address in the network */
    uint8_t serial[8]; /* packed; all 0 if not known */
    bool    removed;   /* it has left the home */
    bool    gen;       /* flips each time the slot goes to another device */
};
/* False if the slot is empty, or could not be read just now. */
bool port_device_get(unsigned slot, struct port_device *out);
/* The device named its serial. It may be kept later, or dropped if the slot has
 * gone to another device: the framework gives it again. */
void port_device_serial_set(unsigned slot, const uint8_t iid[8], const uint8_t serial[8]);

/* --- Radio ------------------------------------------------------------------- */
/* Queues a CoAP message. Sends only to a device of our own network, and says
 * false otherwise, or if the queue is full. */
#define PORT_SEND_MAX /* the longest: 155 bytes with no server, else 96 */
bool port_message_send(const uint8_t iid[8], const uint8_t *coap, size_t len);
void port_random_get(uint8_t *out, size_t n); /* cryptographic quality */

/* --- For people -------------------------------------------------------------- */
void port_log_write(const char *line); /* no serial, key or home number is in it */
void port_image_get(struct status_page_image *out); /* build, server, uptime */
```

How the 33 become 13:

| Today | Count | Then |
| :--- | ---: | :--- |
| `local_kvs_port_*` and `schedule_store_port_*`, storage | 10 | 5, with the area as an argument |
| `local_kvs_port_lock`, `_unlock` | 2 | 2 |
| Slot, address, serial (read, set) and generations (read, set) | 6 | 2: the framework finds slots and compares generations itself |
| `zone_model_port_command`, `coord_schedule_port_write` | 2 | None: both only choose between functions of the framework |
| `zone_feed_port_send`, `_random` | 2 | 2 |
| `zone_feed_port_offline`, a log line | 1 | 1, `port_log_write`, which also takes the other log lines |
| `status_page_port_image` | 1 | 1 |
| `coord_update_port_*` | 9 | None: updates stay in the firmware |

## What a board calls

```c
/* --- One task, "the framework's" (net on the bridge) --------------------------- */
void framework_boot(void); /* once framework_flash_boot() has run */
/* A device's message. True if it answered one of the framework's own: it goes no
 * further. With a server the caller then relays any other; with none the framework
 * answers it through port_message_send(). */
bool framework_uplink_receive(const uint8_t ipv6[16], const uint8_t *coap, size_t len, uint32_t now_ms);
/* A server's message to a device, as it is relayed. */
void framework_downlink_receive(const uint8_t ipv6[16], const uint8_t *coap, size_t len);
/* What a zone's owner pushes to the rest of its zone. */
void framework_push_receive(const uint8_t ipv6[16], const uint8_t *coap, size_t len, uint32_t now_ms);
void framework_poll(uint32_t now_ms); /* at least every second, once the device list can be read */
void framework_minute_log(void);
/* With no server alone: the time, when the board learns it, and carried on since. */
bool framework_clock_set(uint32_t unix_s, uint32_t now_ms);
bool framework_clock_get(uint32_t now_ms, uint32_t *unix_s);

/* --- The task that owns the flash (radio on the bridge, may be the same one) ----- */
void framework_flash_boot(bool flash_ok);
bool framework_flash_is_due(uint32_t now_ms);
void framework_flash_run(uint32_t now_ms); /* one short job, at a quiet moment */
bool framework_reset(bool everything, uint32_t now_ms); /* the last step of one */
```

The radio must not wait while the bridge writes its flash, so storage work stays a job that the flash's task picks up. A board without that problem calls `framework_flash_run()` in the same loop.

**The radio's own work is not here.** Joining, keys, wake-up trains, acknowledgements and resends stay with the firmware. The framework sees whole CoAP messages, after decryption.

**Two build settings** replace `SERVER_MODE_NONE` and `LOCAL_FRAMEWORK` inside the library:

| Setting | Meaning |
| :--- | :--- |
| `FRAMEWORK_COORDINATOR` | 1: no server, the framework runs the home. 0: it follows a server, and `configure` answers `LOCAL_NOT_HERE` |
| `FRAMEWORK_SEND` | As `LOCAL_SEND` today: 0 refuses commands and makes the schedule a dry run |

## On an ESP32

- **Storage.** A raw data partition of 144 KB (36 units), not NVS: the records already survive a power cut, and the partition calls match the five functions one for one **[I]**. The partition must not be encrypted, as an erased byte would then not read 0xFF **[I]**. The schedules hold no secret.
- **Radio.** freedo runs an ESP32 with a CC1101, near relative of our CC110L, against tado devices **[D]** (`freedo/firmware/cc1101_bridge/cc1101_bridge.ino`; `radio-runtime.md`). There the ESP32 is only the radio and a computer runs the logic, on two cores with the radio on one. All of it on one ESP32, beside Wi-Fi, is not shown by any repository we have.
- **Protocol files.** `src/mac.c`, `ccm.c`, `lowpan.c`, `csl.c`, `relay.c` and others are derived from freedo (Apache-2.0, `THIRD_PARTY_NOTICES.md`). A second library could hold them later, once the ESP32's radio shows what really is common.
- **Time, network, updates.** ESP-IDF's own.

## Licences

This repository's MIT licence and copyright notice go with the files. `framework/model/device.c` also holds battery rules derived from freedo, so the library carries the Apache-2.0 text and freedo's notice.

## Steps

1. **Narrow the port, in place. Built 2026-12-22 [V host].** The 13 functions and `framework.h`, with the files still where they were. The host tests' own checks are unchanged, apart from two lines of the status page's text, and `tests/host/test_framework.c` runs the framework as a whole on a board of plain RAM. Not run on hardware.
2. **Move the files. Built 2026-12-22 [V host].** Into `framework/` as renames, with only the includes and the build files changed, so that the history follows them. The firmware's include path has only `framework/include/`, so it cannot use what is behind it. The framework builds without `src/`. Not run on hardware.
3. **Build it alone**: its tests from its own folder, and an ESP-IDF component with a port that does nothing. This proves that it compiles there, not that it works.
4. **Split it off** with its history when an ESP32 has exchanged a message with a device, and use it here as a submodule.

After step 2 the files were sorted into the layout above and renamed by the rules above, with no change in what they do or keep (2026-12-22) **[V host]**. A second review compared the code before and after and found the same three images safe to flash.

Steps 1 and 2 change every image with the framework. A review of both on 2026-12-22 found them safe to flash with `LOCAL_SEND=0`: the default image, the framework beside a server, and no server. It did not cover an image built for tado's cloud, `LOCAL_SEND=1` or HomeKit, and nothing has run on hardware. The default image must stay the same size. If a first run on a real bridge comes soon, it is better done before step 1, on code that has been reviewed.

The HomeKit branch builds on this one. It uses `local.h` alone, so it changes only in its includes and its build files.

## To settle

| # | Question | Suggestion |
| :--- | :--- | :--- |
| 1 | The library's name | `local-framework`. It holds no brand name |
| 2 | `src/coap.[ch]` is upstream's. Moving it makes merges from upstream harder | Move it: one copy, and git follows a rename. The other way is a copy under other names, about 400 lines |
| 3 | `now_ms` starts again after 49.7 days. The callers divided it, so the seconds jumped back then | **Settled in step 1:** the framework counts its own seconds from the difference. Before, a command waiting for its answer at that moment was not sent again, and a bridge with no server asked for no zone's state, until the uptime had passed the old value: up to 49.7 days |
| 4 | More than one server's messages, or none, chosen while running | Not now: the setting stays fixed by the build |
