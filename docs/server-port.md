# What a server's connection needs from the bridge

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
