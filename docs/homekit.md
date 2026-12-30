# HomeKit

Status: built up to H7a and tested on the host. **It has not run on a bridge yet.** Proposed by the fork owner (jeverley, 2026-12-21) as an optional build of this firmware. It was meant to be offered to the original project as a draft pull request, which was never opened. Nothing here changes the default image.

Citations follow `README.md`, "Conventions". Paths starting `HomeKitADK/` are Apple's open-source HomeKit Accessory Development Kit (`https://github.com/apple/HomeKitADK`, Apache 2.0, last commit 2021-10-23), checked out next to this repo like `freedo/` and `tanoclo/`. Tags: **[V]** measured on hardware, **[V build]** measured from a build, **[D]** documented, **[I]** our inference.

## Goal

Offer the bridge's devices to Apple Home and to Home Assistant's HomeKit Device integration over the local network, better than stock does. Stock serves its devices over HomeKit, also with its internet blocked (`freedo/README.md:179-180`) **[D]**, but it exposes no hot water and no schedule, and its humidity goes stale: the tado app shows a new humidity whenever it changes by 0.5 %, while stock's HomeKit keeps reporting an old value. Temperature updates correctly over HomeKit (fork owner's observation, not checked here). tado's own help pages say the same: HomeKit controls the heating rooms and measures humidity, and "HomeKit does not support Hot Water Control" (`support.tado.com/en/articles/3387320`, read 2026-12-21) **[D]**.

Two steps:

1. **HomeKit beside tado's cloud** (`SERVER_MODE=tado`, `HOMEKIT=1`): stock with its HomeKit fixed. The cloud keeps the logic, the tado app keeps working, and every device the cloud drives today keeps working, wireless receivers included, because the bridge relays the cloud's messages as now. HomeKit adds local zone control, fresh humidity, batteries and hot water.
2. **HomeKit with no server** (`SERVER_MODE=none`, `HOMEKIT=1`): the bridge itself keeps the zones, setpoints and schedules, and schedules become writable from Home Assistant.

Targets across both: zone control (temperature, humidity, target, off, heat, follow schedule); battery state of every device; hot water on, off and target; reuse of the QR code and setup code on the bridge's label with no "uncertified accessory" warning; and, in step 2, schedules readable and writable from Home Assistant.

## Why this fits the IB01

The stock firmware runs the radio network, Ethernet and HomeKit on this STM32F411, so the processor and memory are known to be enough for the job **[I]**. What matters is the room left beside this firmware's own code.

**Sizes [V build]** (`make`, default options, commit `d721fac`, Ubuntu `arm-none-eabi-gcc` 13.2.1, not the bench toolchain of `build.md`):

| Region | Used | Size | Use |
| :--- | --: | --: | --: |
| Flash (`rom`) | 229040 B | 448 KB | 49.9 % |
| RAM (`ram`) | 116672 B | 128 KB | 89.0 % |

Most of that RAM is reserved, not used: the FreeRTOS heap is a fixed 32 KB array (`src/FreeRTOSConfig.h:48`, `ucHeap` 0x8000 B in the symbol table) that holds the task stacks and mbedTLS, with about 8.5 KB never used in the default image (`design.md:269`) **[V]**. TLS buffers alone are 4 KB in and 2 KB out (`src/tado_mbedtls_config.h:96-97`) **[D]**, and the session's code (TLS, X.509, WebSocket) is a large share of the flash, for example `mbedtls_ssl_handshake_step` at 5.5 KB **[V build]**.

Step 1 keeps the session, so it is the tight case: against the real cloud the tado image's lowest free heap was 6328 B (`direct-cloud-plan.md:112`) **[V]**, and HomeKit must fit beside it (question Q1). Stock fits both on this chip **[I]**, so the question is which buffers shrink, not whether it can be done at all. Step 2 drops the session and frees that memory **[I]**.

**HomeKit's own cost [V build]** (ADK `fb201f9`, Cortex-M4 `arm-none-eabi-gcc -Os`, unused sections dropped at link, the IP transport only, before any platform layer or zone code):

| Part | Flash, ADK log off (`HAP_LOG_LEVEL=0`) | Flash, ADK errors logged (`HAP_LOG_LEVEL=1`) |
| :--- | --: | --: |
| ADK core and IP transport, its crypto on mbedTLS 3.6 with Ed25519, and the mbedTLS additions (`src/homekit/homekit_mbedtls_config.h`) | about 120 KB | about 193 KB |

Against about 219 KB of free flash, the log-off figure leaves room for the platform layer and the zone code, and the logged one does not **[I]**. So a HomeKit image keeps its own log lines and turns the ADK's off, or keeps only a few of them.

In RAM, on the same target, the ADK's server object is 2424 B, and each connection is 856 B plus its receive and send buffers plus 24 B per characteristic for event subscriptions **[V build]**. The ADK's defaults, 17 connections with 32 KB buffers (`HomeKitADK/HAP/HAP.h:3594-3604`, `:3673`) **[D]**, are far beyond this chip, so a HomeKit image runs a few connections with small buffers, sized at H1 **[I]**. Besides the 4 KB main stack, about 10 KB of RAM is not allocated at all in the default image (131072 B less 116672 B used, `cmake/stm32f411ce.ld:16`) **[V build]**.

Pair setup is the peak for the heap. In the host test of the crypto port (`tests/host/test_hap_crypto.c`) the SRP work held at most 10560 B of mbedTLS heap with mbedTLS's default `MBEDTLS_MPI_WINDOW_SIZE` of 3, and 8256 B with a window of 1 **[V host]**. The window only affects modular exponentiation, which the firmware uses for nothing but SRP (it has no RSA, `src/tado_mbedtls_config.h`) **[D]**, at the cost of slower pairing (question Q3). Both figures are above the tado image's 6328 B low-water mark, so in step 1 the heap must grow or pairing must wait for room (question Q1).

The first `HOMEKIT=1` link, with the platform layer, two connections, 1088-byte receive and send buffers, a 1 KB scratch buffer, a 2 KB record arena and 2 KB more lwIP memory, was 5084 B over in RAM **[V build]**. HomeKit adds about 19.5 KB of static RAM. The largest parts are the two connections' buffers (4352 B), the ADK's server object (2424 B), the record arena (2048 B), lwIP's memory (2048 B), the read and write contexts (1904 B), the connections themselves (1712 B) and the scratch buffer (1024 B) **[V build]**. HomeKit's own buffers are near their floor (a HAP frame is 1042 bytes).

The room came from the relay (fork owner, 2026-12-21): each of its 64 peers kept a copy of the last datagram it took, 96 bytes, only to recognise a MAC retransmission, and now keeps its CRC-32 instead (`src/relay.h`, `struct relay_peer`; `tests/host/test_relay.c`) **[V host]**. Since 2026-12-27 a peer is 24 bytes and not 32 ([`memory-savings.md`](memory-savings.md)). The CRC-32 saves 6144 B in every image:

| At step B (2026-12-21) | Default image | `HOMEKIT=1` | Region |
| :--- | ---: | ---: | ---: |
| Flash (`rom`) | 230144 B | 385332 B (386496 B with `BRIDGE_SEND=1`) | 448 KB |
| RAM (`ram`) | 110620 B (was 116672 B) | 126460 B, 4612 B spare (4600 B with `BRIDGE_SEND=1`) | 128 KB |

The `HOMEKIT=1` figures are for one HomeKit connection and all 64 devices with the hot water ("One model of zones and devices"), with the device list record v2 (`design.md`, "Record v2"; 92 B of RAM in both images) the battery level (128 B), the feed of H3 step A (100 B) and the zone blocks and pushes of step B (328 B) **[V build]**.

Before the device model the same image had 1060 B spare. Sized as the ADK suggests, devices would not fit at all: the ADK keeps 160 B of RAM per characteristic and service (24 B of event subscription per connection, a 48-byte read context and a 64-byte write context, `HomeKitADK/HAP/HAP.h:3589`, `:3658-3724`) **[V build]**, and a device accessory has 20, so 64 devices would need about 200 KB. Read and write contexts serve one request at a time, and the request parser is given their number (`HAPIPAccessoryServer.c:1399`, `:1835`), so they are sized for one request rather than the whole database **[D]**; subscriptions are kept as bits (see the next section). Whether a controller reads more in one request than that allows is checked on the bench at H3 (question Q1). Other sources, not taken yet: the main stack (4 KB, `cmake/stm32f411ce.ld:16`), once its use is measured, and the firmware update task's 2 KB stack, used only during an update.

The 2 MB external flash has room for HomeKit's records: everything from `0x10E000` was unassigned (`design.md:30-44`) **[D]**.

## One model of zones and devices

Prototype (fork owner, 2026-12-21): `bridge/include/bridge.h`, `src/homekit/hk_device_db.h`, `tests/host/test_model.c`, `tests/host/test_hk_events.c` **[V host]**. Since H3 step A it is fed from the traffic the bridge relays (`bridge.md`, "Fed from the relayed traffic"). Since step B its commands go to the zone's owner as `z/s?lid=N` pushes in images built with `BRIDGE_SEND=1` ("Step B" below); other `HOMEKIT=1` images refuse them, so the Home app shows an error and the old value.

- **A thermostat per zone, a sensor per device** (fork owner, 2026-12-21, reversing the earlier choice to copy stock). Stock's HomeKit gives each valve its own thermostat, with its own temperature and humidity and the room's setpoint (a Home Assistant view of a stock bridge, 2026-12-21) **[D]**, so a zone of three valves shows three thermostats that set one value. Here each zone is one Thermostat accessory: its target and mode are the zone's, its temperature and humidity the zone owner's (the device that measures for the zone, the one tado's cloud reports too), and its heating demand the owner's `40a0`, shown as Eve's valve position (`E863F12E-079E-48FF-8F27-9C2605A29F52`, 0 to 100 %, read and notify) so that Eve and Home Assistant show it. Each valve, wall thermostat and sensor is its own accessory with a Temperature Sensor, a Humidity Sensor and a Battery service, so the zone's spread of readings stays visible. Each device's own demand is kept in the facts for a protocol that wants it. The zone's temperature falls back to the owner's `4060`, then to the first member with a reading, while no owner is known. Tado CE (a Home Assistant integration that merges HomeKit and the cloud) maps accessories to zones by serial and writes to a zone's first accessory, so it needs to learn this layout; it does not have to work as it does with stock (fork owner, 2026-12-21).
- **One copy of each value.** The model keeps each device's temperature, humidity, battery and valve, each zone's name, setpoint, mode and heating (any valve open), and the hot water's state. HomeKit's read callbacks read the model and each change sets a bit that becomes a HomeKit event; a zone's change reaches every device of the zone. A value cannot go stale behind a copy, the way stock's humidity does. A command from HomeKit on any device of a zone sets the zone's value at once and goes out through a port; the next report confirms or corrects it.
- **64 devices, 12 bytes each in RAM, and 16 zones.** Devices are kept by the device list's slot (`src/devlist.h`), as many as it holds. Each device list slot has a const accessory in flash with the same const services, because instance IDs need only be unique within an accessory; its name, model and serial number are read from the facts, so nothing per device is copied. Each zone slot has one too. Only the list of accessories shown is in RAM, a pointer each. The ADK's validation passes for all of them and the hot water (`HAPBridgedAccessoryIsValid()`, in the host test) **[V host]**.
- **Named as stock names them.** Stock names a device's accessory "tado", its model and its tado serial ("tado Smart Radiator Thermostat VA…", in Home Assistant, 2026-12-21), the models as the tado app lists them ("Smart Radiator Thermostat", "Wireless Temperature Sensor"; "Smart Thermostat" for the wall thermostat is not yet seen) **[V owner's screenshots]**; the serial number is the tado serial. This firmware does the same once it knows the serial, learned from the device's own `d/<serial>/...` uplinks and kept with the device list over a restart (`design.md`, "Record v3"). Until a device is first heard it shows its zone and kind ("Zone 3 valve", "Zone 3 valve 2") and its EUI-64 as the serial number. A zone's thermostat has the zone's name (one that the bridge makes up is "Zone 3") and the model "Zone", and its serial number is the bridge's with the zone ("IB…-Z3"). After an update from an image that made up "Room 3": with no server the stored name stays. With a server such names are not stored, so it shows "Zone 3", and the configuration number should go up once, as the names are in its hash (`bridge/model/zone.c:532-560`) **[I]**. The bridge is "tado Internet Bridge" and its serial, as stock names it.
- **Stable accessory IDs.** A device's accessory ID is 16 plus its slot, plus 64 under the slot's second generation; a zone's is 160 plus its slot, plus 16 under the slot's second generation (a slot goes to another zone only when all 16 are taken, the one unused longest first). Whether stock numbers its accessories by list position or from the serial is not known (question Q11). The device list never moves a device to another slot, so a device keeps its ID, and with it its room and name in the Home app, while other devices come and go. A device removed in the tado app is not shown; if it pairs again it gets its own slot back, and so its old ID. Only when the list is full does a removed device's slot go to a new device, under the slot's other generation, so the new device never takes the old one's room and name (`design.md`, "Record v2"). There are 128 const accessories in flash for this, one for each slot and generation.
- **Subscriptions as bits.** `patches/HomeKitADK/0001-events.patch` gives each characteristic that notifies an index, its place in the attribute database, and keeps a session's subscriptions and pending events as two bits for each, instead of 24 bytes per subscription. 64 devices (7 such characteristics each) and the hot water take 120 B a connection, where the ADK would take about 10.8 KB. The same patch sends a session's events 16 at a time and the rest a second later, so 16 read contexts serve and one event message stays within the 1088-byte send buffer; unpatched, the ADK drops an event message that does not fit, which would be another way to go stale **[D]**. The patched code runs in a host test against the real database (`tests/host/test_hk_events.c`) **[V host]**; sending the events needs a secured session and is checked on the bench. The patch is applied to a copy of the ADK in the build directory; the submodule stays as Apple published it.
- **Battery level from the voltage**, after freedo (`bridge.md`, "Zones and devices"). Status Low Battery turns on at 0 %, and while a valve reports a low voltage under motor load.
- **Configuration number.** A hash of the zones and devices shown, their slots, kinds, names and serials, and the hot water is kept in the HomeKit record; when it differs at a start, the server starts with `configurationChanged`, so controllers read the database again. A start takes the devices then known; since H3 step A a change while running restarts the server with the new list ("Fed from the relayed traffic").
- **One connection by default**, as stock (fork owner, 2026-12-21). A home hub keeps it, so Home Assistant and the Home app away from home go through the hub; `make HOMEKIT=1 HK_SESSIONS=2` gives a second connection for 4496 B of RAM. With the per-zone layout, the serials and the bridge framework's keep it no longer fits (2026-12-22) **[V build]**. Not a priority for now (fork owner, 2026-12-22); the build refuses to link, so it cannot be flashed by mistake. What was found, so it need not be worked out again:
  - A connection beyond the limit waits until the ADK closes an idle one (after 60 s without traffic). Until 2026-12-22 the net task did not sleep while one waited, which the watchdog would have ended with a restart (`tests/host/test_hk_tcp.c`) **[V host]**.
  - The port stays open in lwIP while the accessory server starts again with a new list. Closing it would make lwIP refuse it for two minutes after a connected controller was sent away.
  - A second connection costs its receive and send buffers (1088 B each), lwIP's heap growing by a send buffer (1088 B), the ADK's session state (428 B), and a TCP control block, four TCP segments and event references (about 300 B) **[V build]**.
  - Ruled out: fewer devices (the accessory tables are `const`, in flash, so 48 devices save only about 200 B); the FreeRTOS heap (6328 B lowest against the cloud, and pair setup needs 8 to 10.5 KB); the radio and link buffers (radio code, `fw-reviewer`); a smaller receive buffer (a HAP frame is up to 1042 B). The ADK's smallest workable send buffer is not known **[I]**.
  - What would fit it, for `HK_SESSIONS=2` only: keep lwIP's heap at one send buffer above its 6 KB base (saves 1088 B; the base peaked at 468 B on the bench, `design.md` "RAM measured", and events to two controllers are small), and 5 receive pbufs in place of 6 (saves 1532 B; 2 of 6 in use on the bench, and the ENC28J60's 6.5 KB ring absorbs bursts). About 1.8 KB spare with both **[I]**.
  - Those bench figures predate the radio work and HomeKit, and `design.md` says not to shrink lwIP's buffers before they are measured again. So either change needs a bench check first: lwIP's `MEM_STATS` and `MEMP_STATS` with two controllers connected and the radio busy.
- **RAM (2026-12-21) [V build]:** `HOMEKIT=1` uses 127412 B, 3660 B spare (4612 B before the per-zone layout: zones, their accessory list and the serials). The default image uses 111204 B, 584 B more than before, for the serials in the device list and their handover.
- **Before the buffers below moved (2026-12-22) [V build]:** `HOMEKIT=1` takes 401632 B of flash (402272 B with `BRIDGE_SEND=1`) and 126104 B of static RAM, 872 B below the limit that `build.md`, "RAM check", sets. With `SERVER_MODE=none` it takes 357432 B and 119972 B.
- **Buffers lent from the heap (2026-12-23) [V build]:** the hold for a new device's messages (1536 B, `bridge/core/uplink_hold.h`) and an update's read buffer (1024 B, `src/fwupd.c`) are borrowed from the FreeRTOS heap while they are needed, in every image that has them (one with no server has no hold). A HomeKit image gives 1 KB of that to the net task's stack, which pair setup would leave about 600 B of **[I]**, so it has 7 KB, from a heap of 33 KB. `HOMEKIT=1` had 2392 B below the limit then, and has about 1.9 KB since the framework keeps each device's id. A buffer is lent only if 9 KB of heap stay free besides it (`src/heap_borrow.h`), so pair setup still fits when it starts afterwards **[I]**. If not, the messages wait in the radio's queue, and an update is refused before anything is written. To be measured on the bench: the lowest free heap and the net task's stack after pairing with the server connected.
- **What anyone on the network can send (2026-12-23) [V host]:** a request with a header value continued on the next line restarted the bridge, paired or not; now it ends the connection (`patches/HomeKitADK/0002-folded-header.patch`). Half-open connections to HomeKit's port could take every TCP control block and keep the bridge from reconnecting to its server; now HomeKit's connections have a lower priority than the server's, so lwIP ends one of them for the server's (`src/homekit/hk_tcp.c`). It ends the one idle for longest, which may be the home hub's; the hub then connects again. The update port of an image with no server has the same priority, so that it cannot push HomeKit out.

Still open: whether 16 read contexts are enough for the Home app and Home Assistant (question Q1), and which values each device type reports (stage H3).

## Build options

`SERVER_MODE` says where the logic lives, and `BRIDGE_MODEL` keeps the home's state in the bridge (`bridge.md`, "Build options"). HomeKit adds one more option:

- `HOMEKIT` (default 0) adds HomeKit as a way in for controllers, on top of any server mode. It turns the model on. Stock runs the cloud session and HomeKit together on this chip **[I]**. With it, `HK_SESSIONS` (default 1, as stock) sets how many HomeKit connections are served at once: 2 lets a home hub and Home Assistant connect side by side.

Combinations:

| `SERVER_MODE` | `HOMEKIT` | Use | When |
| :--- | :--- | :--- | :--- |
| `tanoclo`, `tado` | 0 | As today | Unchanged |
| `tado` | 1 | tado's cloud as today, plus local HomeKit: stock with its HomeKit fixed | Step 1, stages H1-H5 |
| `tanoclo` | 1 | tanoclo as today, plus local HomeKit | Comes with step 1: same code, other server **[I]** |
| `none` | 1 | No server; HomeKit is the only control | Step 2, stages H6-H8 |
| `none` | 0 | No server, no way in for controllers | `coordinator.md` |

## The bridge framework

HomeKit is a local protocol on the bridge framework ([`bridge.md`](bridge.md)), which keeps the home's state, sends the commands and, with no server, runs the home. HomeKit includes `bridge/include/bridge.h` and nothing else of the framework, provides the calls in `src/local_protocol.h` in place of `no_protocol.c`, and keeps its own keys in a store of its own, in the flash area for local protocols (`local-apps.md`, "One place for every protocol").

What is HomeKit's own is in `src/homekit/`: the accessory tables, the ADK's platform layer, its mDNS record, the MFi driver and the hash of what it last showed (domain 0, key 3), which picks its configuration number. In the core, only `HOMEKIT=1` images have the multicast filter, lwIP's IGMP and mDNS, and the two holds of the reset button.

## HomeKit beside the cloud

In `SERVER_MODE=tado` the cloud keeps the logic, and the bridge relays between it and the devices (`direct-cloud-plan.md:104-132`, session up against the real cloud on the bench) **[V]**. The relayed messages are plain CoAP inside the WebSocket, under TLS only (`server-api.md:15,19`) **[D]**, so the bridge sees every report and every command in the clear **[I]**. HomeKit reads from those and writes in two ways:

**Setpoints and modes go up as overlays.** A manual change on a valve, the wheel, is a device overlay: the valve sends `CON PUT h/<home>/z/N/overlay` with `6280` (the new setpoint) and `6240=2` (`freedo/docs/PROTOCOL.md:309-312`), and a return to the program sends `DELETE` on the same path (`:342-344`) **[D]**. The server routes `overlay` (`server-api.md:85`) **[D]**. A HomeKit change becomes the same overlay, as if the wheel had been turned, so the cloud records it and does not undo it at the next block change **[I]**. tado's help pages agree: a change made over HomeKit puts the room into Manual Control, because "the tado° app records the change as a manual change on the device" (`support.tado.com/en/articles/3387320`) **[D]**. The cloud cannot tell such an overlay from the valve's own: a relayed uplink reaches it as the valve's datagram, its link-local address and port in the frame and its CoAP message unchanged (`server-api.md:198`, `src/relay.h:121-126`) **[D]**, and the valve signs nothing end to end; the radio's CCM ends at the bridge **[I]** (fork owner's point, 2026-12-21). What remains for step B (question Q2) is doing it cleanly: a Message ID away from the valve's own (the server drops a repeated one from the same endpoint for about 4 minutes, RFC 7252 4.5), the valve's own source port, the cloud's 2.04 taken by the bridge rather than sent on to a valve that never asked, and the zone's owner as the sender. A capture of a stock bridge is no longer needed first.

**Step B: the owner reports it (fork owner, 2026-12-21).** Rather than an uplink sent in the valve's name, the bridge pushes the change down to the zone's owner. A valve tells a wheel change from a remote one only by the query key: `PUT z/s?id=N` applies each tag at once and reports nothing, while `PUT z/s?lid=N` is queued as a local change, and when it changes `6240`, `6260` or `6280` the owner sends its own `PUT h/<home>/z/N/overlay` (or `DELETE` when `6240` returns to 0) and pushes the block to the members about 5 s later (`freedo/docs/PROTOCOL.md:1480-1486`) **[D]**. The stock bridge builds a `PUT z/s?lid=N` of its own (`:1762-1763`) and holds no zone or owner table (`:1753-1754`), and its HomeKit works with no internet, so it most likely pushes to the device HomeKit names **[I]**. `id=` writes to every member were ruled out: nobody reports them, so the cloud keeps the old block and puts it back with its next write or its answer to a device's read, and they would go out as the cloud's own writes (fork owner, 2026-12-21).

Built (`bridge/messaging/exchange.h` "Commands", `tests/host/test_exchange.c`) **[V host]**:
- The feed keeps each zone's last block (the cloud's `z/s?id=N` write, the answer to the owner's read of `h/<home>/z/N/s`, the owner's overlay and its `DELETE`) and its owner: the device the cloud writes the zone to, or that reports the zone on the home plane, as only the owner does. 16 zones and the hot water, 16 B each.
- A command becomes one `CON PUT z/s?lid=N` to the owner, built as the cloud builds its writes (Uri-Port `ffff`, Content-Format 42, a 4-byte random token, `6160 6180 6020 61e0 [6200] 6240 [6260] [6280] 62e0`, `freedo/docs/PROTOCOL.md:197-201`), with `6240=2` as a turn of the wheel makes (3 for a change with a duration of its own, `integration-api.md`, "In the flash"), `6260` on or off and `6280` the setpoint, none when off (`:352-357`), and no `6440`. A new setpoint turns the zone on, as tado's app does. It goes through the radio task's queue as the cloud's downlinks do, from port 4005, and only to a device of our network.
- Pushing to the owner rather than to the device HomeKit named saves a hop: a member would only pass it on to `63a0` after its 5 s pass (`:1457-1466`).
- The owner's answer is the bridge's own and is not relayed: an ACK by Message ID, a separate response by token, which gets the bridge's empty ACK; kept 480 s, past a device's 465 s give-up (`:1469-1472`). The push is kept that long even once answered, so a separate response the device sends again, our ACK lost on the air, is ACKed again and never relayed; and its Message ID is matched only until its first ACK, as the cloud picks its own Message IDs and a device's ACK to a cloud downlink that reuses ours must still reach the cloud (review findings, 2026-12-21). A push with no answer is sent again for 230 s (`coordinator.md`, "Following the state and getting a command through").
- With no block or owner known yet (after a start, until the cloud writes the zone or the owner reads it; the owner reads every 1200 s), or the radio queue full, the command fails: HomeKit gets an error and keeps the value the devices have.

**Fed from the relayed traffic (H3 step A).** The bridge framework fills the model from what the bridge relays and keeps the layout over a restart, so the accessories stay (`bridge.md`, "Fed from the relayed traffic").

**New devices appear without a reboot.** When what HomeKit would show has differed from what it shows for 30 s, the accessory server stops and starts again with the new list and a new configuration number; a connected controller reconnects **[I, not on the bench yet]**.

**Schedules stay with the cloud.** The server keeps the schedules (`server-api.md:138`) and pushes each zone's program down at every block change (`freedo/docs/PROTOCOL.md:588-590`) **[D]**. No capture shows a schedule going up from the network **[D]**. A device fetches its zone's week with `GET h/<home>/z/<N>/sched` when its document has `02b3` = 1 (`:559-564`); it was 0 in the home freedo captured (`:588`) **[D]**, but tado is rolling out locally stored schedules by region and hardware (support.tado.com, article 3477781), which is probably this **[I]**. Where it is on, the week passes through the bridge and can be read ("Schedules"). A schedule set over HomeKit would be overwritten by the cloud's next push **[I]**. So in tado mode schedules are edited in the tado app; HomeKit offers none to write, and at most one to read. This is also one reason stock's HomeKit has no schedules, besides HomeKit's thermostat having no place for one **[I]**.

**Devices appear as the bridge learns them.** tado says a newly added bridge or device can take up to 40 minutes to show in the Home app (`support.tado.com/en/articles/3387341`) **[D]**, which suggests stock builds its HomeKit list from the cloud's room data and refreshes it now and then **[I]**. This firmware builds the list from its own device list (`src/devlist.h`), so a newly paired device can appear at once **[I]**.

**Hot water** works through whatever device drives it today, because the cloud keeps driving it. To switch it from HomeKit, the bridge must send what the cloud sends. The bridge relays those commands itself, so it can learn their form in the clear on the owner's own network, which is the capture a wireless receiver still lacks (question Q8) **[I]**. Captures stay outside git (`CLAUDE.md`, "Hard rules").

The safety rules of tado mode stay: cloud firmware pushes are refused, and downlinks reach only the devices of our own network (`direct-cloud-plan.md:39-40`) **[D]**.

## With no server

`SERVER_MODE=none` (step 2). The design is in [`coordinator.md`](coordinator.md); in short:

- No session: no DNS, TLS, WebSocket or server record. Ethernet, DHCP and lwIP stay for HomeKit.
- The bridge answers its devices itself where a server answers them today: the zone and device documents, setpoint and overlay writes, schedules (`server-api.md`) **[D]**. This is the largest piece of work, and the part that tanoclo and freedo document: freedo's setpoint write path (`freedo/docs/PROTOCOL.md:191`), weekly schedule (`:532`), zone read path (`:1285`) and zone config document (`:1961`) **[D]**.
- Radio rules, pairing and storage do not change.

## HomeKit stack: Apple's ADK

The ADK implements the HomeKit Accessory Protocol behind a platform abstraction layer (PAL), so a port supplies only the platform parts (`HomeKitADK/PAL/HAPPlatform*.h`) **[D]**:

| PAL part | On the IB01 |
| :--- | :--- |
| Run loop, timers, clock | A FreeRTOS task with its own queue **[I]** |
| TCP stream manager | lwIP's raw or netconn API, as the session uses today **[I]** |
| Service discovery | lwIP's mDNS responder, already in the vendored tree (`vendor/lwip/src/apps/mdns/`) **[D]**, not yet enabled **[I]** |
| Key-value store | Slotted records in the unassigned external flash (`design.md:30-44`), with the store's power-cut rules **[I]** |
| Random numbers | The existing CTR_DRBG (`design.md:460-462`) **[I]** |
| Crypto | The ADK's mbedTLS backend, ported to mbedTLS 3.6 (`src/homekit/hap_crypto_mbedtls3.c`); Apple's crypto test and the RFC 6070 PBKDF2 vectors pass against it on the host (`tests/host/test_hap_crypto.c`) **[V host]** |
| Accessory setup | Setup code, setup ID: see "Setup code and QR code" below |
| MFi hardware authentication | The coprocessor over I2C: see below |
| Crypto | The ADK's mbedTLS backend (`HomeKitADK/PAL/Crypto/MbedTLS/HAPMbedTLS.c`), which brings its own Ed25519 and Curve25519 (`HomeKitADK/PAL/Crypto/MbedTLS/Ed25519/`) **[D]** |

Crypto notes:

- The ADK backend was written against mbedTLS 2.x, and `vendor/mbedtls` is 3.6.7 (`design.md:462`); some calls will need porting **[I]**.
- HomeKit pairing uses SRP with a 3072-bit prime (`SRP_PRIME_BYTES` 384, `HomeKitADK/PAL/HAPCrypto.h:124-128`) **[D]**. It runs only while pairing a controller, in the net task, so the radio task is not held off. Cycle counts from an emulator on the built image: 1.3 s for an exponent of 512 bits and 0.65 s for one of 256, one after the other in the same step **[I]**. To measure on the bench.
- While it runs, the housekeeping task cannot kick the watchdog, which may fire after 2 s. So the net task waits for a fresh kick before each exponentiation, about half a second at most (`src/homekit/hap_crypto_port.h`; 2026-12-22 review). Pair verify needs several curve operations of up to 0.15 s and anyone on the network can ask for it, so each of those waits too if the last kick is over 0.6 s old. The net task also sleeps for a kick once a second when it has had no reason to sleep.
- While the bridge is not paired and the server's TLS handshake runs, controllers wait: pair setup and the handshake each need most of the heap.
- A few X25519 public keys, 0 among them, give no shared secret, and the ADK's backend asserted on them: one request from any device on the home network, with no setup code, restarted the bridge. Such a key now gets a random secret, so the next step of pair-verify fails as with a wrong key (`tests/host/test_hap_crypto.c`) **[V host]**.

## MFi coprocessor

The board carries an MFI337S3959 on I2C (`hardware.md:15`), probably on PB6 and PB7 (external pull-ups seen, `hardware.md:68`) **[I]**. It holds a factory certificate and a private key that cannot be read out (`hardware.md:87`) **[I]**. In HomeKit pairing the accessory sends that certificate and a signature the chip makes over a challenge, which is how a controller tells a certified accessory from an uncertified one (`HomeKitADK/HAP/HAPPairingPairSetup.c:616-622`) **[D]**.

The ADK documents the chip's interface:

- Register map: versions, device ID, error code, control and status, challenge, response, certificate length and pages, self-test, sleep (`HomeKitADK/HAP/HAPMFiHWAuth+Types.h:38-408`) **[D]**.
- 7-bit I2C address `0x10`, with a second address chosen by the RST pin's state, for coprocessor 2.0C (`HomeKitADK/PAL/Raspi/HAPPlatformMFiHWAuth.c:29-38`) **[D]**. That the MFI337S3959 is a 2.0C part, and which address the IB01 uses, are open (question Q4).
- A working Linux I2C driver as a reference (`HomeKitADK/PAL/Raspi/HAPPlatformMFiHWAuth.c`) **[D]**.

**Rule (fork owner, 2026-12-21):** the firmware may drive the coprocessor's I2C bus only to read it and to have it sign, as the stock firmware does at every pairing: read its version, device ID, certificate and status, write a challenge, read the signature, and put it to sleep. Nothing else is written to it, and its contents stay as shipped. This replaces the earlier rule never to drive the bus (`CLAUDE.md`, "Hard rules"). Only `HOMEKIT=1` images contain the driver; every other image never touches the bus.

There is no separate switch for the chip: every IB01 carries it (`hardware.md:15`) **[D]**, so a HomeKit image always tries it. If the chip does not answer, the bridge pairs without it: the ADK pairs with the setup code alone, and Apple Home shows an "uncertified accessory" warning **[I]**. The fallback is logged, so a missing chip is never silent; the LEDs do not show it yet.

**Driver (H5, built 2026-12-21, not yet on a board)** (`src/homekit/hk_mfi.h`, `hk_mfi.c`, `hk_mfi_i2c.c`; `tests/host/test_hk_mfi.c`) **[V host]**:
- I2C1 on PB6 (SCL) and PB7 (SDA), AF4, open drain with no internal pull, 100 kHz, polled. Not named by any reference, but the only fit: PB6 and PB7 read high against the internal pull-downs (`hardware.md:68`), they are I2C1's pair on this chip, and the other I2C pin choices are taken (PB8 the pairing LED, PB9 the flash's CS#, PB10 the reset button) **[I]**.
- At boot it reads the version register (0x00) at 7-bit address 0x10, then 0x11, which the chip's RST pin selects (`HomeKitADK/PAL/Raspi/HAPPlatformMFiHWAuth.c:28-38`), and takes the first that answers 2.0C (0x05) or 3.0 (0x07) (`HAPMFiHWAuth+Types.h:412-431`); the ADK handles either. The log names the address and the version, nothing else read from the chip. Question Q4 is answered by the first boot's log.
- Each transfer is tried again for up to 500 ms while the chip sleeps or signs, as the ADK's reference driver does; the net task checks in with the watchdog while it waits. A hung bus resets the peripheral and is reported as a failure.
- Writes: `HAPPlatformMFiHWAuthWrite` passes only the writes of a signature, each by register, length and value (challenge length 20, the challenge of 20 or 32 bytes, response length 0x80, control = 1), and refuses and logs every other. Reads are free, up to 128 bytes.
- **The self-test command is refused (decision for the fork owner).** Before it uses a 2.0C chip the ADK writes 1 to register 0x40, "run X.509 certificate and private key tests", then reads the result, and it does without the chip if that write fails (`HAPMFiHWAuth.c:282-301`). The write starts a check and stores nothing, but the read-and-sign rule does not list it. With `HK_MFI_SELF_TEST` set to 1 in `hk_mfi.c` it is let through. Until the owner decides, a 2.0C chip is found and logged but not used in pairing; a 3.0 chip is not sent the command.
- The default image is unchanged (230144 B) and never touches PB6 or PB7 (`src/board.c`); `hk_mfi_i2c.c` does not build without `HOMEKIT=1`.

## Setup code and QR code

A controller pairs with the 8-digit setup code. The QR code on the label carries the setup code and a 4-character setup ID, and the setup ID also appears in the bridge's mDNS record **[I]**. To reuse the label, a HomeKit image must present the same pair. The ADK loads them through `HAPPlatformAccessorySetupLoadSetupInfo` (SRP salt and verifier, `HomeKitADK/PAL/HAPPlatformAccessorySetup.h:88-96`), `LoadSetupCode` (`:107-109`) and `LoadSetupID` (`:118-123`) **[D]**.

Proposed: the owner reads the setup code from the label and the setup ID from the QR code's payload (a phone's camera shows the `X-HM://` link), and the identity tool (`tools/identity/`) writes them into a new identity record version, as it writes the serial and EUI-64 (`design.md:120-126`) **[I]**. The firmware derives the SRP salt and verifier from the code once and stores those. Whether the stock image keeps the code, a verifier or both in its flash, which would let the tool read it from the P0 backup, is open (question Q5).

The salt and verifier (400 bytes) are held in RAM once, in the store: `src/homekit/hk_pal.c` hands them to the ADK when a controller starts to pair. If they could not be stored, it makes a new pair for the same code (`tests/host/test_hk_setup.c`) **[V host]**.

The code is fixed for the bridge's life: tado says "we are not able to regenerate HomeKit codes", and a bridge whose label is lost cannot use HomeKit again (`support.tado.com/en/articles/3387324`) **[D]**. The MFi coprocessor holds Apple's certificate and the key it signs with, not the setup code **[I]**, so stock keeps the code or its verifier in its own flash, written at the factory and never cleared by a reset **[I]**. The label is therefore always right for its bridge.

**Reset.** Stock's 10-second press of the reset button "will remove all the HomeKit data from the Internet Bridge" and keeps the rooms and the device pairings (`support.tado.com/en/articles/3387334`) **[D]**. The setup code survives it, because the label stays valid. This firmware's factory reset does the same for HomeKit (fork owner, 2026-12-21): it clears what the ADK's own factory reset clears (the accessory's keys and configuration, the characteristic configuration and the pairings, `HomeKitADK/HAP/HAPAccessoryServer+Reset.c`) and keeps the setup information, so the bridge pairs again with the same code and QR code (`src/local_protocol.h`, `local_protocol_reset_request()`; `tests/host/test_kvs.c`) **[V host]**. The net task clears the store and stops HomeKit, then the radio task writes what is left and erases the other slot, so no dropped key stays in the flash. The rest of the area for local protocols is erased too. In any other image the factory reset erases all of that area, the setup information with it, so HomeKit has a new code if its image comes back. The same happens when an image with another protocol takes over. The store takes no change from the request on; if the net task does not answer within 1 s the radio task clears it instead, and whichever task claims the reset first (a compare-and-swap) is the only one that does (review finding, 2026-12-21). **The reset button in a `HOMEKIT=1` image** (fork owner, 2026-12-21) works as tado's help page describes: from 10 s all LEDs flash together, 500 ms off and 500 ms on, and a release then clears HomeKit's keys and pairings only, keeping the setup code, the network and the device list. Held on to 20 s, the button does the factory reset, which also clears the network record, the device list, the zones, what was learned about the devices and, with no server, the time zone and each zone's week (fork owner, 2026-12-22); in the last 3 s before it the LEDs flash every 100 ms (`src/app.c`, `button_poll2()` and `button_two_led()` in `src/button.h`; `tests/host/test_button.c`) **[V host]**. Other images keep the 10 s factory reset and its warning flicker from 7 s. Stock confirms its HomeKit reset with 5 LED flashes; this firmware restarts instead.

## What a controller sees

One bridge accessory, "tado Internet Bridge" and its serial (category Bridges, `kHAPAccessoryCategory_Bridges` = 2, `HomeKitADK/HAP/HAP.h:3324`) **[D]**, with one thermostat accessory per zone, one sensor accessory per device and one for the hot water ("One model of zones and devices"). Identify is accepted and does nothing yet: stock flashes the device, and the radio command for that is not known.

| tado value | Source | HomeKit |
| :--- | :--- | :--- |
| Zone temperature | The owner's own reading, else `4060` (`tanoclo/docs/coap_tlv.md:437`) **[D]**, else the first member's | Zone thermostat, Current Temperature (`kHAPServiceType_Thermostat`, `HomeKitADK/HAP/HAPServiceTypes.h:220`) |
| Device temperature | `012d` of its `d/<serial>/sen` **[D]** | Device's Temperature Sensor |
| Zone target | `4020` (`tanoclo/docs/coap_tlv.md:435`), written through freedo's setpoint path (`freedo/docs/PROTOCOL.md:191`) **[D]** | Thermostat, Target Temperature |
| Humidity | `0135`, 0.1 % steps (`tanoclo/docs/coap_tlv.md:258`) **[D]** | Device's Humidity Sensor, and the zone thermostat's Current Relative Humidity from the owner, updated from every report that carries it with an event to subscribed controllers **[I]**. This is the fix for stock's stale humidity |
| Heat demand | The owner's `40a0`, 0 to 100 % (`tanoclo/docs/coap_tlv.md:439`) **[D]** | Zone thermostat: Current Heating Cooling State, heat while above 0, and Eve's valve position, the percentage |
| Off, manual, schedule | Overlays (`freedo/README.md:439-441`) **[D]** | Target Heating Cooling State: Off, Heat (manual overlay), Auto (follow the schedule) **[I]** |
| Battery | `0162`, mV (`tanoclo/docs/coap_tlv.md:273`) **[D]**; a valve's fault word `01a3` | Battery service per device: the level from the voltage and Status Low Battery, after freedo ("Battery level from the voltage") **[I]** |
| Hot water | Zone type `6020` = 2 (`tanoclo/docs/coap_tlv.md:446`), target `045b` (`:411`) **[D]** | A Switch (`HAPServiceTypes.h:192`) for on and off, and a Thermostat for the target **[I]** |

Hot water is driven by a wall thermostat in freedo (`freedo/README.md:57`) and is not yet supported through a wireless receiver (BR02, BP02), for want of a complete capture (`freedo/README.md:139-141`) **[D]**. In tado mode the cloud keeps driving it, and the bridge learns the commands from what it relays (see "HomeKit beside the cloud"). A local image supports what the network's devices are known to support (question Q8).

In tado mode the Target Heating Cooling State maps to overlays (Off and Heat) and to their removal (Auto). With no server the bridge applies them itself **[I]**.

## Schedules

A local protocol can write schedules only with no server (`bridge.md`, "Schedules"; `schedules.md`). Auto in HomeKit then means that the zone follows its week. An image with a server does not offer Auto. A week is entered on the config page ([`schedule-page.md`](schedule-page.md)). Choosing Auto for a zone without one is refused.

## Stages

| Stage | Content | Exit |
| :--- | :--- | :--- |
| H0 | This note and the rule change | Reviewed |
| **Step 1** | **HomeKit beside the cloud** | |
| H1 | ADK and its PAL, `HOMEKIT=1` in `SERVER_MODE=tado`, one bridge accessory with no zones, paired without the chip | Paired from Apple Home and Home Assistant with the session up; heap low-water mark and pairing time logged. If it does not fit, step 2 comes first |
| H2 | Capture of a stock bridge making a HomeKit change, through tanoclo's proxy | The uplink for a HomeKit change is known |
| H3 | Zones as thermostats, humidity, batteries; changes sent as overlays. Step A (the model fed from the relayed traffic) built and host-tested 2026-12-21; step B (commands as `z/s?lid=N` pushes to the zone's owner, behind `BRIDGE_SEND=1`) built and host-tested 2026-12-21, not yet on the air | Spare valve controlled from Home Assistant, the change shown in the tado app |
| H4 | Hot water, its commands learned from what the bridge relays | On, off and target through the owner's own setup |
| H5 | MFi coprocessor driver with its fallback, setup code and ID in the identity record. The driver built and host-tested 2026-12-21; the self-test write awaits the owner; setup code and ID not yet | Pairs with the label's QR code, no warning |
| **Step 2** | **HomeKit with no server** | |
| H6 | `SERVER_MODE=none`: no session, the bridge as coordinator, in steps H6.0 to H6d (`coordinator.md`, "Stages") | Spare valve paired and controlled on channel 16, host tests |
| H7 | Schedules, in steps H7a to H7c (`schedules.md`): the bridge runs the week, the devices' copy, another program over the API (`integration-api.md`, in place of `companion.md`) | Week set from the companion integration, kept with the bridge off |
| H8 | Hot water and the devices of step 1 with no server | The owner's setup runs with no server |

Every stage keeps the hard rules of `CLAUDE.md`: channel 16 for tests near a live network, no transmit on 26 there without the owner's approval, a `fw-reviewer` verdict before anything that transmits is flashed. Stages H1 to H4 talk to tado's cloud, which needs the owner's go-ahead as in `direct-cloud-plan.md:24` **[D]**.

## Open questions

| # | Question | Notes |
| :--- | :--- | :--- |
| Q1 | Do the TLS session and HomeKit fit side by side, and which buffers must shrink? | The `HOMEKIT=1` image fits with 64 devices, 16 zones (sizes under "One model of zones and devices"): the relay keeps a CRC-32 per peer, subscriptions are bits and one connection is served ("Why this fits the IB01"). Pair setup and the cloud's TLS handshake should not overlap. The tado image's lowest free heap was 6328 B (`direct-cloud-plan.md:112`); pair setup needs 8 to 10.5 KB of heap on the host; measure at H1 |
| Q2 | What does stock send to the cloud for a HomeKit change: a device-style overlay or something else? | The cloud cannot tell a bridge-made overlay from the valve's (fork owner, 2026-12-21); step B has the zone owner send the overlay, from a `z/s?lid=N` push (built behind `BRIDGE_SEND=1`, "Step B: the owner reports it"), to be tried on tanoclo first |
| Q3 | How long does SRP pair setup take on the F411, and does it disturb the radio task? | About 2 s of work for the longest step, by an emulator's cycle count **[I]**. Measure at H1, with `MBEDTLS_MPI_WINDOW_SIZE` 1 and 3 |
| Q4 | Is the MFI337S3959 a coprocessor 2.0C, and at which I2C address and pins? | The H5 driver probes 0x10 and 0x11 on PB6/PB7 and logs which answers with which version: the first boot of a `HOMEKIT=1` image answers it |
| Q5 | Where does the stock image keep the setup code or its verifier and the setup ID? | P0 backup, read-only search |
| Q6 | Can a companion integration reuse Home Assistant's existing HomeKit pairing, or must it pair as a second controller? | Answered from the source (2026-12-22): it can share Home Assistant's connection, as other custom integrations do. That is not a public interface, so a release may change it (`companion.md`). Not needed any more: the API replaced that draft (2026-12-30) |
| Q7 | At what battery voltage should Status Low Battery turn on? | Answered (fork owner, 2026-12-21): freedo's, 1100 mV a cell with 50 mV hysteresis, and a valve's low voltage under motor load ("Battery level from the voltage") |
| Q8 | How does a wireless receiver (BR02, BP02) take heat demand and hot water? | Learned from relayed cloud commands at H4. The fork owner's hot water is switched by their wireless receiver (the tado app, 2026-12-23). A read of the zone (`GET z/s?lid=<N>` to its owner, as a member sends one) would give a zone's kind without waiting for the cloud; planned as its own change, as it is new radio transmit code (`fw-reviewer`), and it would show whether a receiver answers one |
| Q9 | Should every image get the two-hold reset button, or only `HOMEKIT=1` ones? | `HOMEKIT=1` only for now (fork owner, 2026-12-21); revisit with no server |
| Q10 | How do devices show in HomeKit: each with its own readings and battery as stock's HomeKit does, beside the zone's thermostat? | Answered again (fork owner, 2026-12-21): a thermostat per zone with the zone owner's readings and demand, and each device as sensors with its battery; this reverses the first answer, each device as a thermostat as stock ("One model of zones and devices") |
| Q11 | How does stock number its bridged accessories, and what is its HomeKit Device ID? | Tado CE's stored map in Home Assistant holds stock's accessory IDs; the Device ID needs the P0 backup (with Q5) |
