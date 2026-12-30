# The bridge framework

Status: built and tested on the host, 2026-12-22. **It has not run on a bridge yet.** Its core is in every image. The model of the home is off by default beside a server, and an image without it has none of what this page describes.

With the bridge framework the bridge keeps what its devices report: each zone's target, temperature, humidity and demand, each device's readings and battery, and the hot water. It can show that in a browser and take commands from code on the bridge. With `SERVER_MODE=none` it also runs the home without a server ([`coordinator.md`](coordinator.md)).

Citations follow `README.md`, "Conventions".

## Build options

Three options, because they answer different questions:

- `SERVER_MODE` says where the logic lives: tanoclo, tado's cloud, or with `none` the bridge itself.
- `BRIDGE_MODEL` (default 0) adds the zones and devices to an image with a server. With no server and under HomeKit they are always there. The framework's core is in every image (`bridge-interfaces.md`).
- `STATUS_PAGE` (default 1 with the model and a server) is the page that shows them. 0 leaves it out. With no server the config page is always there in its place ([`config-page.md`](config-page.md)).

| `SERVER_MODE` | `BRIDGE_MODEL` | Use |
| :--- | :--- | :--- |
| `tanoclo`, `tado` | 0 | The bridge passes messages on, and keeps nothing of them |
| `tanoclo`, `tado` | 1 | The server as before; the bridge also keeps the home's state and shows it on the status page |
| `none` | 1, the default there | The bridge runs the home itself |
| `none` | 0 | Refused by the Makefile and CMake |

`BRIDGE_SEND=1`, refused without the model, lets the model's commands reach the devices. With 0, the default, a command is logged and refused, so that no controller shows a change that never reached a device. HomeKit, Matter, the config page and the API give commands. It holds back commands and schedules alone: a change of the set-up, such as an offset, goes out in every image with no server (`integration-api.md`, "Steps").

## The parts

A local protocol is how controllers on the home network would reach the bridge, HomeKit or Matter for example. An image has one at most, and none by default. Under them is the bridge framework, `bridge/`, which holds what does not depend on any one protocol, so another protocol or another board, such as an ESP32, can reuse it **[V host]**. It has one interface over two parts (fork owner, 2026-12-22), the model and the coordinator:

```mermaid
flowchart TB
  LP[A local protocol, later] -.-> I
  SP[Status page or config page] --> I
  subgraph framework [Bridge framework]
    I[One interface, bridge.h: read, command, configure]
    I -->|read, command| F[Model, messaging and storage: with or without a server]
    I -->|configure| C[Coordinator: decides, only with no server]
    C -->|uses| F
  end
  F <-->|all messages| K[Core: radio, pairing, network]
  C <-->|answers| K
  K <--> D[tado devices]
  S[Connection to tado or tanoclo, only with a server] <-->|bridge_server.h: their messages, unchanged| F
```

- **Read:** what the home does and how it is set up: zones, devices, the system configuration, each zone's scheduled target now and whether a manual change stands over it, with any server or none.
- **Command:** what the owner wants now: a target, off, hot water, or back to the schedule (`bridge_command_send()`). Over OpenTherm the hot water takes a target too ([`boiler-connection.md`](boiler-connection.md)). Whether the device got it is in `bridge_command_state_get()`.
- **Configure:** how the home is set up: schedules, the time zone, zones and offsets. `BRIDGE_CONFIGURABLE` says at build time whether this image may. Beside a server it answers "not here", and a read of it what was seen, or "not known". The config page, the API and Matter use it.

A protocol includes `bridge.h` and nothing else of the framework. It also keeps its own keys there, in a store or records of its own (`local-apps.md`), and provides the calls that the core makes on it. The coordinator uses the model, messaging and storage, and none of those uses the coordinator. `tests/host/check_layers.sh` checks both. The core goes through `bridge_network.h` alone. Only the radio task may write the flash, so it runs the framework's flash jobs. In turn the framework uses nothing of the firmware's: it builds without `src/`. The firmware sees only `bridge/include/`; its include path in `cmake/CMakeLists.txt` has no other folder of the framework, and the script checks it too.

The model holds three things:

- **Devices** (`model/device`): what each one reports, kept as reported, with nothing worked out from it but the battery level, which needs memory of past readings. Temperature, humidity, its own heating demand, battery (the level, the raw peaks it comes from, low), fault word, kind and serial.
- **Zones** (`model/zone`): owner, the owner's `4060`, target and mode, and the hot water's state. Also what a zone shows of its devices, each value from the zone's owner first ("Zones and devices"): temperature, humidity, demand and heating. These are kept in the zone, so a read costs nothing (fork owner, 2026-12-21). Here too are which zones are shown, and the layout kept over a restart.
- **The system** (`model/system`): of each device that drives a boiler its interface, circuit and zones, and the devices' offsets, which running with no server needs.

A protocol may use the zones, the devices, or both. They could also be sent on to a server of the owner's.

Where the zones and schedules are decided is a separate choice, `SERVER_MODE` ("Build options"): tado's cloud, tanoclo, or the bridge itself with `none`. The framework is the same in each.

Files, in `bridge/`, with its headers for others in `bridge/include/`. The files marked "bridge" are the firmware's own, in `src/`:

| File | What it is | Depends on |
| :--- | :--- | :--- |
| `bridge.h`, `bridge.c` | The interface; `bridge.c` has the reads that join more than one part, the model has the others | The model |
| `bridge_configure.c` | Configuring: the coordinator's calls with no server, and "not here" beside one | The coordinator with no server, else nothing |
| `bridge_network.h`, `.c` | What the firmware calls: a device's message, a pass, the flash's jobs, a reset. The same calls with a server and with none (`bridge-framework.md`) | The model; with no server the coordinator |
| `bridge_server.h` | Where a server's connection plugs in; the calls are in `core/` (`bridge-framework.md`, "A server") | |
| `board_interface.h` | What a board provides (`bridge-interfaces.md`) | |
| `bridge_manage.h` | The pairing window, updates, what the bridge is and a restart, for more than one caller; the calls are in `core/manage.c` | |
| `core/` | In every image: the relay, the home's devices, a new device's held messages, managing the bridge (`bridge-interfaces.md`) | `board_interface.h` |
| `core/coap.c` | The CoAP codec, which the firmware's own messages use too | The C library |
| `command.c` | What becomes of a command and of the schedules' writes, by `BRIDGE_SEND` and the server mode | The model; with no server the coordinator |
| Bridge: `board/core.c`, `board/devices.c`, `board/model.c`, `board/storage.c` | This board's side of `board_interface.h`: what the core needs; the lock, serials and random bytes; the storage at `FLASH_LOCAL_BEGIN`, `FLASH_SCHEDULES_BEGIN` and `FLASH_PROTOCOL_BEGIN` | FreeRTOS, `src/link.h`, `src/devlist.h`, `src/mx25r.h`, `src/store.h` |
| `model/device.h`, `.c` | The devices: readings, battery, serial and name, with a change bit per value ("Zones and devices") | The C library, `device_slot` |
| `model/zone.h`, `.c` | The zones and the hot water: target, mode, what a zone shows of its devices, the layout and its hash | `device` |
| `messaging/exchange.h`, `.c` | Reads the relayed messages into the model, and sends commands as `z/s?lid=N` pushes until they are answered ("Beside a server") | The model, `coap` |
| `storage/kvs.h`, `.c` | The key-value stores, one for the framework and, with HomeKit, one for the protocol in the area of its own. Each is an arena in RAM written to two storage slots with the power-cut rules of the store. At boot the newest valid record loads; if reading it again fails, the other valid one does, and the next write ranks above both (review finding, 2026-12-21) | The C library, the port's storage and lock |
| `storage/snapshot.h`, `.c` | What the framework keeps over a restart in its own domain of the store: the zones' kinds, the layout and the system configuration | The model, `kvs` |
| `model/system.h`, `.c` | What running with no server needs, learned beside a server, and what is still missing (`coordinator.md`, "Adopting a network") | The C library, `bridge/include/coap.h` |
| `model/device_slot.h`, `.c` | The devices behind the model's slots. A slot reused by another device is cleared from the model before that device's first message is read | The port's device list |
| Bridge: `board/no_protocol.c` | The calls the core makes on a local protocol, for an image with none | The store |
| `coordinator/` | `request`, `zone_config`, `schedule`, `utc_clock` and `time_zone`: running with no server (`coordinator.md`) | The other three folders |
| `bridge_apps.h` | What a local protocol gives the config page of its apps; the two calls are in `bridge.c` (`local-apps.md`) | |
| `storage/flash_pair.h`, `.c` | Records of two copies each, which a power cut leaves whole: the shared part of the next two | The port's storage |
| `storage/schedule_store.h`, `.c` | The zones' weekly schedules, a record each (`schedules.md`) | `flash_pair` |
| `bridge_protocol_storage.h`, `storage/flash_wipe.h`, `.c` | Erasing what a local protocol kept, for the factory reset of every image (`local-apps.md`) | The port's storage |
| `bridge_records.h`, `storage/records.h`, `.c` | A local protocol's own records, with `BRIDGE_RECORDS=1` (`local-apps.md`) | `flash_pair` |
| Bridge: `board/coord_port.c`, `board/coord_sntp.c`, `update_direct/` | With no server: what stands in for the session, the time server and updates | FreeRTOS, lwIP, mbedTLS |

The status page is `bridge/status/status_page.c`, its text, and `src/web/web_tcp.c`, port 80 on this board (`coordinator.md`, "Logs and the status page"). It is a read-only diagnostic, not a way to control the home, and reads through the same interface. With no server the config page is on that port instead, `bridge/config/` ([`config-page.md`](config-page.md)).

The core (`src/net.c`, `src/server/session.c`, `src/radio.c`, `src/radio_flash.c`, the reset button) calls the model under `BRIDGE_MODEL`, and the status page under `STATUS_PAGE`. The host tests check that the portable files build with the C library and `bridge/` alone, with no FreeRTOS or libopencm3 on the include path (`tests/host/Makefile`, `framework-neutral`), and run them as a whole on a board of plain RAM (`test_bridge.c`) **[V host]**.

A local protocol provides the calls in `src/local_protocol.h`, in place of `no_protocol.c`, and uses `bridge.h`. A new board implements `board_interface.h` and calls `bridge_network.h`.

## Zones and devices

- **One copy of each value.** The model keeps each device's temperature, humidity, battery and valve, each zone's name, setpoint, mode and heating (any valve open), and the hot water's state. A protocol reads the model, and each change sets a bit for it to take, so a value cannot go stale behind a copy. A command sets the zone's value at once and goes out through a port; the next report confirms or corrects it.
- **64 devices and 16 zones.** Devices are kept by the device list's slot (`src/devlist.h`), as many as it holds. A device keeps its slot while others come and go, and a slot that goes to another device changes its generation (`design.md`, "Record v2"), so a protocol can give each device an ID that stays.
- **A zone's values come from its owner first**, the device that measures for the zone and that tado's cloud reports too. Its temperature falls back to the owner's `4060`, then to the first member with a reading, while no owner is known. Each device's own readings and demand stay with the device.
- **Names.** A device is named as stock names it once its serial is known, "tado", its model and its tado serial. Until then it shows its zone and kind ("Zone 3 valve 2"). The serial is learned from the device's own `d/<serial>/...` uplinks and kept with the device list (`design.md`, "Record v3").
- **Battery level from the voltage** (fork owner, 2026-12-21, after freedo). Each device reports its battery in mV, tag `0162` of its `d/<serial>/sen` uplink (`freedo/tado/tlv.go:274`, `tanoclo/docs/coap_tlv.md:273`) **[D]**. The level is linear per cell from 1100 mV (0 %) to 1500 mV (100 %), 2 AA cells in a valve and 3 AAA in the wall thermostat and the sensor, as freedo rates it (`freedo/tado/config.go:298-343`) **[D]**: a valve reads 0 % at 2200 mV, the wall thermostat at 3300 mV. The highest reading of this 3 h period and the last counts, because a valve dips 87 to 142 mV for minutes (`freedo/tado/battery.go:5-8`); a device not heard keeps its level. The low mark turns on at 0 % and off only 50 mV a cell higher, and also while a valve reports a low voltage under motor load (fault word `01a3` state code 13 or 5, kept through code 7; `freedo/docs/PROTOCOL.md:2185-2222`) **[D]**. Before the first reading the level is 100 %. The levels are freedo's choice from its captures, not tado's **[I]**; two bytes a device (`bridge/model/device.h`, "Battery"; host test `test_model`) **[V host]**.

## Beside a server

The server keeps the logic, and the framework relays between it and the devices (`bridge-framework.md`, "A server"). The relayed messages are plain CoAP inside the WebSocket, under TLS only (`server-api.md:15,19`) **[D]**, so the bridge sees every report and every command in the clear **[I]**. The model is filled from those, and commands go to the devices.

### Commands: the zone's owner reports the change

The bridge pushes a change down to the zone's owner, which reports it to the server as its own. A valve tells a wheel change from a remote one only by the query key: `PUT z/s?id=N` applies each tag at once and reports nothing, while `PUT z/s?lid=N` is queued as a local change, and when it changes `6240`, `6260` or `6280` the owner sends its own `PUT h/<home>/z/N/overlay` (or `DELETE` when `6240` returns to 0) and pushes the block to the members about 5 s later (`freedo/docs/PROTOCOL.md:1480-1486`) **[D]**. `id=` writes to every member were ruled out: nobody reports them, so the server keeps the old block and puts it back.

Built (`bridge/messaging/exchange.h` "Commands", `tests/host/test_exchange.c`) **[V host]**:
- `exchange` keeps each zone's last block (the cloud's `z/s?id=N` write, the answer to the owner's read of `h/<home>/z/N/s`, the owner's overlay and its `DELETE`) and its owner: the device the cloud writes the zone to, or that reports the zone on the home plane, as only the owner does. 16 zones and the hot water, 16 B each.
- A command becomes one `CON PUT z/s?lid=N` to the owner, built as the cloud builds its writes (Uri-Port `ffff`, Content-Format 42, a 4-byte random token, `6160 6180 6020 61e0 [6200] 6240 [6260] [6280] 62e0`, `freedo/docs/PROTOCOL.md:197-201`), with `6240=2` as a turn of the wheel makes (3 for a change that ends by itself, `integration-api.md`, "In the flash"), `6260` on or off and `6280` the setpoint, none when off (`:352-357`), and no `6440`. A new setpoint turns the zone on, as tado's app does. It goes through the radio task's queue as the cloud's downlinks do, from port 4005, and only to a device of our network.
- Pushing to the owner rather than to another member saves a hop: a member would only pass it on to `63a0` after its 5 s pass (`:1457-1466`).
- The owner's answer is the bridge's own and is not relayed: an ACK by Message ID, a separate response by token, which gets the bridge's empty ACK; kept 480 s, past a device's 465 s give-up (`:1469-1472`). The push is kept that long even once answered, so a separate response the device sends again, our ACK lost on the air, is ACKed again and never relayed; and its Message ID is matched only until its first ACK, as the cloud picks its own Message IDs and a device's ACK to a cloud downlink that reuses ours must still reach the cloud (review findings, 2026-12-21). A push with no answer is sent again for 230 s (`coordinator.md`, "Following the state and getting a command through").
- With no block or owner known yet (after a start, until the cloud writes the zone or the owner reads it; the owner reads every 1200 s), or the radio queue full, the command fails and the model keeps the value the devices have.

Open until tried on the air, on tanoclo first: whether the owner takes a `lid=` push from the bridge's link-local address and port 4005 (the devices push to each other under context 0, `:2446`), and what a zone the coordinator owns does. There every device is a member, none sends the overlay PUT (`:1519-1520`), and a member pushes to `63a0`, which names the bridge, which answers it itself, so the cloud may not hear of the change. A capture would show which zones those are; until then such a zone may change in the room and not in the app.

### Fed from the relayed traffic

`bridge/messaging/exchange.h` reads each message the framework relays, in the net task, and fills the model; nothing new is sent **[V host]** (`tests/host/test_exchange.c`, messages in freedo's documented shapes):
- A device's kind from the serial in its own `d/<serial>/...` paths: `VA` a valve, `RU` the wall thermostat, `SU` the wireless sensor (`freedo/tado/serial_learn.go:30-42`, `tlv.go:60`) **[D]**. The serial itself is kept with the device list over a restart (`design.md`, "Record v3"), so it changes the configuration once in a device's life, when first heard. `BP` is a wireless receiver, as the tado app lists it; whether it names itself so on the air is not known **[I]**. It is in no zone and is not shown.
- Its readings from `d/<serial>/sen`: `012d` temperature, `0135` humidity, `0162` battery; only what changed comes (`freedo/docs/PROTOCOL.md`, "Delta reports") **[D]**. Its fault word from `d/<serial>/err` (`01a3`).
- Its zone, from the `015e` records `[role][zone]` of its `d/config` document: the answer to its `GET d/<serial>/config` and the cloud's `PUT d/config`, their first block only, as a later block starts in the middle of a record (Block2 or Block1 NUM 0). Every device of a zone has one, the hot water's zone is 0 (`PROTOCOL.md:28-31`, `596-640`, `1674-1700`) **[D]**. Also from its `h/<home>/z/<N>/...` requests and the cloud's `z/s?id=<N>` writes, which only the zone's owner sends and gets (`PROTOCOL.md:1363-1366`, `1410-1413`) **[D]**, except the hot water's: the device that drives the hot water owns that zone too, a wall thermostat in freedo's captures and probably the wireless receiver (BP) in the fork owner's home (fork owner, 2026-12-21). So only a valve or a sensor joins a zone from its own requests before the zone's kind is known (6020 from a cloud write or the answer to a read); a wall thermostat, a receiver or a device of unknown kind waits for that, and its reports for the hot water's zone give its own zone no demand (review finding, 2026-12-21). A receiver is not shown. A device fetches its document after a change and checks it hourly; an unchanged one comes back as a 2.03 with no body, so after an update a plain member may show only at its next document change, or once the kept layout has it **[I]**. The zone's heating demand is the owner's `40a0` in its `z/<N>/act`, worked out by the owner for the whole zone, with the zone temperature `4060` beside it (`PROTOCOL.md:28-55`, `1409-1411`) **[D]**; the zone heats while it is above 0. Other members' own `40a0`, if they send any, is kept per device. A record of role `02` is skipped too: that zone the wall thermostat only heats, and is not in.
- The zone's setpoint and mode from the zone state: the cloud's `z/s?id=<N>` writes, the answers to the owner's `GET h/<home>/z/<N>/s` (matched by token; four in flight at most), and the device's own `PUT .../overlay` when the wheel turns. With `6240` = 0 the zone follows the schedule, on as `61e0` says and at `6200`; with an overlay it is on as `6260` says and at `6280` (`PROTOCOL.md:191-345`, `1285-1320`) **[D]**. A zone with `6020` = 2 is the hot water, not a heating zone.
- Zones are named "Zone <N>" (`bridge/model/zone.c:114-121`): the bridge does not get tado's names (nothing in the relayed traffic is known to carry them) **[I]**. At most 16 zones. After an update from an image that said "Room <N>": with no server a stored name stays. A home run by a server does not store these names, so it shows "Zone <N>", and HomeKit's configuration number should go up once **[I]**.
- **Kept over a restart.** The bridge framework keeps, in its own domain of the store (domain 1, `bridge/storage/snapshot.h`), and a local protocol's own reset leaves it:
  - the layout (key 1, 482 bytes): each zone slot's zone, generation and use, each device's zone and kind, the hot water, and the id of the device in each slot (5 bytes: a tado interface identifier without its first three, which are the same for all). All that is kept names a device by its slot, and the device list is written at other times, up to 10 minutes later for a device first heard. So once the network and its list are there after a start, whatever was kept for a slot that no longer holds the same device is dropped, and learned again from its next reports (`snapshot_devices_check()`, `tests/host/test_bridge.c` with a power cut between the two writes). A start that cannot use its network has an empty list, which says nothing: nothing is dropped or written then. It is looked at every 30 s and written once it differs from the store at two looks in a row (`coordinator.md`, "Wear"), so a start shows the last run's zones and devices before their reports come in again;
  - each zone's kind and the hot water's zone number (key 0, 36 bytes);
  - what was learned for running with no server (key 2, 528 bytes), loaded only with the layout.

  With the kinds, after a restart the hot water's owner stays out of the zones and the hot water has its zone before the cloud's next write. The zones' blocks and owners are not kept: a block from before a restart may be stale, and a push must restate the zone as it is. The owner's next report or the cloud's next write brings both again, and until then a command is refused. All three entries are new storage and need a `fw-reviewer` verdict. With no server, key 3 holds the zones set up here (`coordinator.md`, "What is kept"; 773 bytes at most), key 4 the time zone and key 5 the zone controllers (376 bytes at most). The framework's store holds 2560 B, 67 more than all of it at its fullest. A local protocol has its own, of 1728 B. In an image with HomeKit beside a server the framework's holds 1664 B, as HomeKit leaves no more RAM there.
- A slot that went to another device (`src/devlist.h`) is cleared in the model at the next pass, before any message of the new device is read, as is the slot of a device that was removed. It then owns no zone either, so no command for the old one's zone reaches the new one.

## Schedules

Whoever decides the zones owns the schedules (`SERVER_MODE`), and nothing in the device protocol sends one up to a server, so a local protocol can write them only with no server (fork owner, 2026-12-22):

| `SERVER_MODE` | Read the week | Write it from a local protocol |
| :--- | :--- | :--- |
| `tado` | Where the cloud has `02b3` = 1; otherwise only the current block's `6200` | No: the tado app |
| `tanoclo` | Not from a device's request (below); it writes the days into the devices' documents for zones with its offline schedule on | No: tanoclo's own editor and API |
| `none` | Yes, the bridge owns it | Yes |

### Reading the week beside a server

Passive, nothing is sent:

1. **Built 2026-12-22:** the bridge logs whether offline schedules are on for each device, at the first sight and at each change (`device_slot_offline_set()`): from `02b3` in the device's document, or from the device's own `GET .../sched`. An unchanged document comes back as a 2.03 with no body, so after a flash the document may say nothing for a long time; the `GET` comes at the device's boot and every 24 h (`freedo/docs/PROTOCOL.md:559-564`) **[D]**. So a home whose devices show neither for a few days most likely has them off **[I]**.
2. **Planned, if a device has them on:** read the week from the relayed answers (Block2 of 128 bytes, freedo's nanopb document, `:532-557`) and show it read only. No capture shows tado's cloud answering this request **[D]**. The decoder and the week's format serve the no-server mode too, and a week read this way could be its first one, when the owner leaves the cloud.

**Asking the server, not built.** The bridge could send the devices' own request, `GET h/<home>/z/<N>/sched`, to whichever server it has, and take only an answer that covers all seven days (fork owner's idea, 2026-12-22). What would come back:

- **tado's cloud:** not known. No capture shows the request, and a try needs the owner's go-ahead.
- **tanoclo 0.10.3:** the zone's state, not its week. It has no case for the path, and what it does not know under a zone is answered as `z/s` (`tanoclo/ws-server/lib/handlers/path-classifier.js`, `zone-handlers.js` `handleZoneState()`) **[D]**. In its proxy mode it also passes the request to the cloud **[D]**. A small handler there could serve the week, as it has the timetable.
- **A possible fault for devices beside tanoclo:** with `02b3` = 1 a device sends this request itself, and an answer without all seven days makes it stop its stored week (`freedo/docs/PROTOCOL.md:582-585`) **[D]**. So tanoclo's answer may switch off the offline schedule it wrote before **[I]**.

### Owning the week with no server

Design: `schedules.md`. The bridge keeps and runs each zone's week, and a manual change ends by a setting for each zone. Built and tested on the host. A week is entered on the config page, over the API or from a Matter app.

## Resources

Static RAM counts what the linker places; an image must stay at or under 126976 B (`build.md`, "RAM check").

| Image | Flash | Static RAM |
| :--- | :--- | :--- |
| Default | 232660 B | 105624 B |
| `BRIDGE_MODEL=1` | 254920 B | 112812 B |
| `SERVER_MODE=none` | 213852 B | 108452 B |

These are of 2026-12-22, before the config page. Newer ones are in `matter.md`, "Does it fit", and `memory-savings.md`.
