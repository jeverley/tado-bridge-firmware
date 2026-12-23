# What a server's connection needs from the bridge

**Agreed 2026-12-23. Step 1, the test, is built; the interface is not.** The files that connect to a server are in `src/server/`. This page is the interface that lets them stop calling this bridge's radio, update and board code directly, so that the same files can serve an ESP32.

## In short

- **Today** `session.c` does two jobs: it talks to the server, and it reaches into about ten of the firmware's modules to do what the server asks of the bridge.
- **Then** it calls one header, `server_port.h`, with 21 functions. The firmware provides them in one file, `src/board/server_port.c`.
- **Nothing changes** for a server, a device or a user: the same messages in the same order, and no change to what is kept in flash.
- **The order around a new device** is the risky part. A test of the whole session comes first, and must pass unchanged before and after.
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

```c
#ifndef SERVER_PORT_H
#define SERVER_PORT_H

#include "fwupd.h"       /* enum fwupd_rc */
#include "pair_remote.h" /* enum pair_remote_rc */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* All of these are called from the session's task alone, and none waits. What
 * takes time is asked for with one function and collected with another. */

/* --- Identity ---------------------------------------------------------------- */
enum server_port_identity_state {
    SERVER_PORT_IDENTITY_PENDING, /* not read yet: ask again */
    SERVER_PORT_IDENTITY_NONE,    /* there is none: nothing connects */
    SERVER_PORT_IDENTITY_READY,
};
struct store_id; /* store.h: serial, EUI-64, the stock login if it has one */
/* The record stays the firmware's, so the login is never copied. */
enum server_port_identity_state server_port_identity_get(const struct store_id **out);

/* --- Devices' messages -------------------------------------------------------- */
enum server_port_send {
    SERVER_PORT_SENT,     /* queued for the radio */
    SERVER_PORT_FULL,     /* not queued: the server repeats it */
    SERVER_PORT_NOT_OURS, /* not a device of the home: nothing is sent */
};
enum server_port_send server_port_message_send(const uint8_t  ipv6[16],
                                               uint16_t       udp_port,
                                               const uint8_t *coap,
                                               size_t         len);
/* The oldest message from a device, in the server's frame (relay.h), and its
 * length: 0 if there is none. It stays the oldest until it is popped. */
size_t server_port_uplink_peek(uint8_t *out, size_t cap);
void   server_port_uplink_pop(void);
/* The home's devices and when each was last heard (members.h). One table, for
 * the check above and for the session's report of the bridge's neighbours. */
struct members;
struct members *server_port_devices(void);

/* --- New devices -------------------------------------------------------------- */
struct server_port_joiner {
    uint8_t ipv6[16];
    uint8_t key[16]; /* the network key it was given: wipe it after use */
    bool    has_key;
};
/* The device that paired longest ago and is not popped yet. A device is here
 * before any message of its own can be peeked. */
bool server_port_joiner_peek(struct server_port_joiner *out);
void server_port_joiner_pop(void);
/* The device is among them. but_oldest: not counting the oldest one. */
bool server_port_joiner_is_waiting(const uint8_t ipv6[16], bool but_oldest);

/* --- Pairing window ----------------------------------------------------------- */
/* One request at a time: false if one is in work. A request that the radio has
 * taken always ends with a result. */
bool server_port_pairing_request(bool open, uint32_t window_ms);
/* True if the radio had not taken it: it then never happens. */
bool server_port_pairing_withdraw(void);
/* Once per request. secs: how long the window stays open. */
bool server_port_pairing_result_take(enum pair_remote_rc *rc, uint32_t *secs);
bool server_port_pairing_is_open(void);

/* --- Network key -------------------------------------------------------------- */
/* False if no network is in use. Never logged, and the caller wipes it. */
bool server_port_network_key_get(uint8_t out[16]);

/* --- Updates: not for tado's cloud, but for the last one ------------------------- */
/* One block at a time. session_ok: the bridge is signed in. */
bool server_port_update_block(
    uint32_t num, bool more, const uint8_t *data, size_t len, bool session_ok);
bool server_port_update_is_busy(void);
bool server_port_update_result_take(enum fwupd_rc *rc, char *why, size_t cap);
/* The session has ended: what was received is dropped. */
void   server_port_update_cancel(void);
size_t server_port_update_status_get(char *out, size_t cap);
/* The images on the bridge and why it last started, as the session reports it. */
struct report_fw;
void server_port_firmware_get(struct report_fw *out);

/* --- Bridge ------------------------------------------------------------------- */
/* At the radio's next quiet moment, so that no flash write is cut short. */
void server_port_restart(void);
void server_port_light_set(bool on);

#endif
```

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

These are today's rules. What changes is that they are written down where the two sides meet.

## What moves

| Today | Then |
| :--- | :--- |
| `src/pair_found.[ch]` holds the radio's queue of new devices, and the report's message, answer, repeats and second copies | The queue stays. The rest goes to `src/server/joiner_report.[ch]` |
| `src/pair_remote.[ch]` holds the request to the radio, and the server's message, its checks and its copies | The request stays. The rest goes to `src/server/pair_request.[ch]` |
| The table of the home's devices is in `session.c`, and again in `src/board/coord_port.c` for no server | Once, in `src/board/`, for both |
| `port_message_send()` and reading the device list at boot are written twice, in the same two files | Once, beside that table |
| `src/members.c` also refuses firmware for devices in tado mode | That rule goes to the session, before the check for the home's devices. Only a server can send firmware |
| The power light's code for a missing identity, the log line for a full queue of new devices, and the channel in the pairing log line | The firmware does these itself |
| `report_fw_from()` reads the update task's state | `src/board/server_port.c` does |

The table is the one place where the two sides share memory. Both use it from the same task. Passing entries through functions instead would mean rewriting how neighbours are reported, for no gain today.

## Steps

1. **A test of the whole session, on today's code. Built 2026-12-23 [V host].** `tests/host/test_session.c` runs the real `session.c`, pairing modules and table against a scripted server and a pretend radio: signing in, two devices pairing at once, a full send queue, a lost connection in the middle of a report, a pairing request that is repeated, an update, a restart, and what is reported. It checks the messages, their order, and that no secret is logged, in 28 cases, for tanoclo and tado's cloud, with and without the framework. Of 39 mistakes put into the code on purpose, it catches 37. The other two change nothing that can be seen, as the session refuses the same thing in a second place.
2. **Split the two pairing modules.** Moves only.
3. **Add the interface**, with `src/board/server_port.c`. The test from step 1 must pass with its checks unchanged.
4. **Tighten the layer check.** `session.c` loses its exception: nothing in `src/server/` may include the radio's code.
5. **Review**, before any of it is flashed. It changes every image with a server.

Expect about the same flash and memory, as the calls are the same ones behind another name. The HomeKit image has the least to spare, 2392 bytes, so it is measured after each step.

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
