# Coordinator: running the network with no server (H6)

Design (2026-12-22). Built so far, and tested on the host only: listening (H6.0), the first image with no server (H6a, `make SERVER_MODE=none`), the zones' state (H6b) and setting up zones, of valves and sensors (H6c) and with the wall thermostat that drives the boiler (H6d), and running each zone's week (H7a). It covers `SERVER_MODE=none`: what a server does for the network today, and how the bridge takes each part over. The bridge framework is in [`bridge.md`](bridge.md); schedules are in [`schedules.md`](schedules.md).

Status tags: **[V]** seen on hardware, **[D]** stated in a repo, **[I]** our own inference. `:N` alone is a line of `freedo/docs/PROTOCOL.md`.

## In short

- The devices of a zone run it between themselves: they share its target, its temperature and its heat demand, and the bridge passes that on. What is missing with no server is the part that **answers** the devices and **writes the documents** that say which device is in which zone.
- **Adopt the network, do not rebuild it.** Devices keep the configuration they have. The bridge answers their checks with "unchanged" until the owner edits something.
- **The devices hold the state.** The bridge follows it and carries commands out. It keeps no wanted state of its own, and a target stays until something changes it.
- **Functionality is left above the framework** (fork owner, 2026-12-22): what an open window does, when a manual change ends, and away. Two of these have changed since: what ends a manual change is the framework's, with its timer (C3), and so is away, later ([`integration-api.md`](integration-api.md)). The framework reports what the devices say and carries out commands.
- **Two documents can do harm** if served wrong: the wall thermostat's (it can stop the boiler interface) and any valve's (each new one homes the motor). Both have rules of their own below.

## The bridge decides

**Built and host-tested 2026-12-23 [V host]**, not on hardware yet (fork owner, 2026-12-23: the controller is authoritative). With no server the bridge is the authority on how the home is set up. It keeps settings, and makes the devices' documents from them.

```mermaid
flowchart LR
  O[Owner, through an app] -->|settings| B[Bridge: holds the home's set-up]
  T[What was seen of a server's set-up] -.->|first values, once| B
  B -->|documents| D[Devices]
  D -->|readings, and what they have read| B
```

| Setting | Interface | First value | While it is not set |
| :--- | :--- | :--- | :--- |
| Whether a wall thermostat controls the heating | `bridge_device_controls_set()` | What a server had. Else yes in a home without a receiver, no in one with. A receiver always does | Nothing waits for it |
| Of each controller, its boiler interface, `015d` | `bridge_controller_interface_set()`, from a list | Its own report, or a server's document | That controller is held back, below |
| Of each controller, the highest water temperature, 30 to 75 °C | `bridge_controller_water_max_set()` | Its circuit's document, `2040`. Else none | Nothing waits for it, but for one case below |
| What switches the hot water: one of the controllers, or none | `bridge_hot_water_device_set()` | What was seen | Each controller that could is held back |
| What the hot water is controlled from, or none | `bridge_hot_water_control_set()` | What was seen | None |
| Each zone's controller, or none | `bridge_zone_controller_set()` | What a server's documents say, else the home's only one | The devices of that zone are held back |
| Each zone's devices and measuring device | `bridge_device_zone_set()`, `bridge_zone_measuring_set()` | What was seen | |
| Each device's temperature offset | `bridge_device_offset_set()` | What was seen | A sensor's is taken as 0. A valve or thermostat is held back, and soon tells its own |

- **A valid change is always saved** (fork owner, 2026-12-24), whatever is not known yet. A device that is held back goes on with what it has, and is told nothing until all is known. `bridge_device_needs_get()` says all that is missing for a device, and the config page shows it.
- **A first value is taken once.** After that the setting stands, and nothing a device reports changes it. One thing goes above it: a thermostat in the zone that controls the heating.
- **Taking over changes nothing by itself.** Devices keep the documents they have until the owner changes something.
- **Settings name a device by its identifier,** not by its slot. If the device list loses a controller, the zones stay its own. The owner can wait for it, or set another or none.
- **A wall thermostat that controls the heating, or a receiver, is a zone controller.** A home can have up to 25 wall thermostats and receivers, and 10 of them can control the heating ("Each zone's controller"). While a setting of one is missing it is held back: it goes on with the set-up it has, and is told nothing. **The zones can still be changed, and the other controllers go on.** Reports cannot be asked for, only waited for.
- **A controller keeps a server's document** while that names a zone with no known device, and some device has not said where it is. A new document would drop that zone, and the controller would not come back to it by itself. A zone that the owner emptied does not count. It ends when each device has named its zone or was removed ([`pairing-journey.md`](pairing-journey.md), "A home that is only half known") **[V host]**.
- **A controller waits for a zone's new measuring device** if that one is held back, so that it does not ask a device that does not know yet that it measures. A device that measured there already holds back only itself.
- **A zone never changed here whose measuring device is lost** holds its controller back until the owner chooses another, as nobody measures there.
- **A zone's changes do not wait for it.** They are saved, `bridge_device_is_due()` shows that the controller has not read them yet, and it is told once nothing is missing.
- **None is refused for its sake,** also not moving the zone's measuring device out. Until the controller has read, it goes on asking that one, so the boiler may heat for the wrong room or stay on **[I]**. `bridge_device_needs_get()` says whether the moved device itself has to wait.
- **Its interface is a fact, not a choice.** A document without it stops the boiler interface, and a wrong one makes a wall thermostat rewrite its interface chip until it gets a right one (`:635-675`) **[D]**. A wall thermostat reports it in `hvac/codes`, with no server too. One that was reset does so only after it has a document (freedo `docs/PROTOCOL.md`), so then the owner picks it.
- **The highest water temperature can be left out** (fork owner, 2026-12-24). The document of the circuit is then empty, as freedo serves it (`freedo/tado/flow_limit_test.go:24-32`), and the boiler's own limit counts **[D]**. It is asked for in one case: the controller has a server's documents, its limit was not seen, and its interface is not a relay's. Then a document without one could lift a limit that protects underfloor heating, so the owner says which, or none. [`boiler-connection.md`](boiler-connection.md) has the reasons.
- **Whether a thermostat controls the heating can be changed at any time,** and the answer is always saved. Its zone's document tells it.
- **One that is said to control nothing is told so once,** by its zone's documents. If it is lost it hears it once it is back. Whether it then lets go of the boiler was never seen (H2 in [`heating-setup.md`](heating-setup.md)). Beside a receiver, one whose documents were not seen is taken to control nothing. It is not told so for that alone, as a server may still run it, but once its owner says so or changes something in its zone. 200 is never sent by the bridge's own choice.
- **Another device may go on heating** after a zone got a new controller: one that is lost or held back, until it has read the change. `bridge_device_is_due()` says who has yet to read, and `bridge_device_needs_get()` what holds one back. A lost one is told once it is back. No timer is known that would end it: a wall thermostat keeps a zone's last demand when it no longer hears of it (freedo `docs/PROTOCOL.md:115-126`) **[D]**. What a receiver does is not known.
- **A change waits for a controller that is lost,** also over a restart, and it is told when it is back.
- **If a zone's measuring device is lost while its controller is held back,** another can be chosen. The controller hears of it once nothing holds it back, and until then the boiler may stay on **[I]**.
- **The hot water can be taken from a controller** that is held back. It goes on with it until it has read, and shows as not having read. A home has one device that switches it.
- **If the owner said that there is no hot water, that stands.** A device can still speak of it, with its factory settings or before it has read the change. The model does not take that, so no app shows it. A device with this bridge's documents is told to read them again, as they have no hot water, once an hour at most in case it goes on **[V host]**. One that still has a server's documents is only not listened to: new ones could take the boiler from a thermostat that was not seen to drive it yet. Before the owner has said anything, what a device says is taken.
- **Two thermostats that both speak of the hot water:** if both control the heating, the bridge can take the one that spoke last for what switches the hot water, though the owner chose the other, and send a command there. That lasts until the wrong one has read documents of this bridge, or the other speaks. A thermostat that only measures, or one beside a receiver, is never taken for it. Known and left: a home has one receiver at most, and no home with two such thermostats was seen **[I]**.
- **A wall thermostat that does not control the heating** is as a wireless sensor: it can be moved, have valves beside it, and leave the measuring to another device. It gets role `09` while it measures its zone, else `03`, and its interface `015d` back as it was seen ([`heating-setup.md`](heating-setup.md)). While that is not known it is told nothing, unless it is blank. After a reset it gets the one kept here back: with none, nothing drives its relay again, which keeps its last state (freedo `docs/PROTOCOL.md`) **[D]**.
- **A sensor's offset of 0** clears one that was set in the tado app and never seen here. The owner is to check it. `bridge_device_offset_get()` goes on saying that it is not known.
- **A receiver that was reset asks for a document with no edit,** and gets this bridge's if nothing is missing. This holds in the images with no server, so the owner must know it before a first run.

## What moves into the bridge

```mermaid
flowchart LR
  subgraph today["Today: tado or tanoclo"]
    D1[Devices] <-->|radio| B1[Bridge: radio, pairing, relay between devices]
    B1 <-->|session| S1[Server: answers, decides, remembers]
  end
  subgraph none["No server"]
    D2[Devices] <-->|radio| B2[Bridge: radio, pairing, relay between devices]
    B2 <--> C2[Coordinator: answers, sets up zones]
    C2 <--> H2[Bridge framework]
  end
```

The coordinator sits where the session is. An uplink that the framework gives to a server (`bridge-framework.md`, "A server") goes to the coordinator instead, and the coordinator's messages go down the way the server's do. `exchange` keeps reading both directions, so the model, the zone view and what reads them keep working as they are. A local protocol's command still goes to the zone's owner as a turn of its dial does (`bridge.md`, "Commands"), and the owner tells the others.

## Everything to manage

| Area | What it involves | Today | Stage |
| :--- | :--- | :--- | :--- |
| Sign-in | Answer `auth/token` with a session ID and its lifetime | Server | H6a |
| Clock | Answer `GET time`; the UTC offset in `02b2` | Server | H6a |
| Reports | Acknowledge every report, or the device repeats it | Server | H6a |
| Device configuration | `d/config`: zones and roles, temperature offset, boiler interface | Server | H6a keeps it, H6c and H6d edit it |
| Zone configuration | `h/<home>/z/N/config`: members, open window detection, controller gains | Server | H6a keeps it, H6c and H6d edit it |
| Zone state | Follow it, and get a command to the owner | Server, and the zone's owner | H6b |
| Open window, away | See [`integration-api.md`](integration-api.md) | Server | Agreed for later, not built |
| End of a manual change | `bridge/coordinator/manual.h` | Server | Built, host-tested (`integration-api.md`, "The timer") |
| Zones | Create, rename, delete, move a device, choose the measuring device | Server | H6c |
| New and removed devices | Pairing works; the new device needs a zone, which it gets by itself since 2026-12-29 ("Zones and devices"), and a removed one leaves a gap | Server | H6c |
| Own memory | Zones and roles over a restart; a backup | Server | H6c |
| Bridge updates and support | Updating the firmware, reading logs | Server | Before H6 leaves the bench |
| Schedules | The week and the block changes | Server | H7: the bridge runs the week (H7a, built) |
| Boiler | Flow limit, interface, fault codes | Server and thermostat | H8 |
| Hot water | On, off, target, timer | Server | Built, host-tested. Not for a real home before H8 |
| Child lock, identify | `d/lock`, `d/identify` | Server | After H8 |
| Device firmware | Acknowledge `fw/state`, offer nothing | Server | H6a; no updates, see "What is lost" |

Radio, network key, Router Advertisements, pairing, `z/extui` and the forwarding between a zone's devices stay as they are (`server-api.md`, "Who does what") **[D]**.

## Parts

```mermaid
flowchart TB
  HK[Local protocol] -->|commands| ZF
  HK -->|configure| CZ[zone_config: zones and documents]
  UP[Traffic from devices, and between them] --> ZF[exchange: reads it, sends commands again until answered]
  UP --> AN[request: answers each request]
  UP --> CZ
  ZF -->|what devices report| ZM[Model: zones and devices]
  CZ -->|zone, measuring device, name| ZM
  ZF & AN & CZ --> DOWN[Downlinks to devices]
  CLK[utc_clock] --> AN
```

In `bridge/coordinator/`, beside the model and portable like it, reached by a protocol only through `bridge/include/bridge.h`. The last two are the bridge's own, in `src/board/`:

| File | Job |
| :--- | :--- |
| `request` | Answers a device's request |
| `zone_config` | Zones: the edits, the two documents, and telling the devices |
| `utc_clock` | The time |
| `schedule`, `time_zone` | The weekly schedules and the time zone's rule (`schedules.md`) |
| `coord_sntp` | A time server's packets; the bridge's own |
| `coord_port` | The bridge's side of it all, which stands in for `src/server/session.c` behind `src/server/session.h`: it hands each message to `bridge/include/bridge_network.h`, which has it answered, and asks for the time |

The config page and the API configure zones ("Zones and devices").

## What each request gets

| Request from a device | Answer | Source |
| :--- | :--- | :--- |
| `POST auth/token` | 2.05: an 8-byte ID (`025e`) made from the device's address, lifetime 1440 (`025f`). The credential in `0007` cannot be checked and does not need to be: only a holder of the network key gets this far **[I]** | `:500-530`, `server-api.md` |
| `GET time` | 2.05: `0D` and Unix seconds, no options | `:1385-1390` |
| `GET d/<serial>/config`, `h/<home>/z/N/config`, `h/<home>/c/N/config` | See "Adopting a network" | `:596-735`, `:1961-2030` |
| `GET h/<home>/z/N/s` | 2.05 with the zone's block. Not known yet: an empty 2.05, which changes nothing in the device | `:1285-1340` |
| `PUT h/<home>/z/N/overlay`, `DELETE` | 2.05. The dial was turned, or the change ended | `:309-345` |
| `PUT h/<home>/z/N/ow` | 2.05. Nothing is written back, and the model does not keep it (`bridge/coordinator/request.c:221-223`). A status in the model is agreed, not built ([`integration-api.md`](integration-api.md), "What tado's API teaches") | `:1345-1361` |
| `GET h/<home>/z/N/sched` | 2.03 until H7b, the devices' own copy, with or without an ETag. An empty body or one without all seven days would stop the stored week | `:582-585` |
| `GET d/<serial>/lock` | 2.03 with or without an ETag, as the lock's state is not known here. 2.05 with it once the bridge manages the lock | `:843-846` |
| `sen`, `act`, `mnt`, `err`, `fallback`, `fw/state`, `hvac/...` | 2.04 | `server-api.md` |
| Anything else | 4.04, and a log line, so gaps show on the bench | |

The wall thermostat sends no reports until its `d/config` read gets a 2.05 or 2.03; an error keeps it silent (`:715-720`) **[D]**. A thermostat that was reset gets its document from the bridge only if everything in it was learned before ("Adopting a network"). Otherwise it stays silent.

**As built in H6a [V host]:**

- An answer depends only on the request and the time, so a repeated request gets the same answer and nothing has to be remembered.
- A configuration read with no ETag, or for a later block, gets 5.03 and a log line. That device is new, was reset, or was cut off in the middle of a server's document. Since H6c a valve or a sensor in a zone gets its document instead ("Zones and devices"); one in no zone gets the 5.03 until it is given one. **Do not reset or pair a wall thermostat** while the log names something missing for it: it would stay silent.
- `auth/key`, which a device sends when it holds no credential, gets the same answer as `auth/token`, as freedo does. No capture shows it **[I]**.
- The dial and an open window are answered, and nothing is written back. The dial's change is shown in the model. The open window is not: this note said so until 2026-12-29, but the model has no field for it. The owner tells the other devices of a dial change itself. An open window does not turn the heating off.
- Commands reach the devices as beside a server, as a push to the zone's owner, and only in an image built with `BRIDGE_SEND=1`. In any other image a command is refused, and the schedule is a dry run: each target is logged, not sent.
- The cloud LED is on with the network and the time, blinks without the time, and is off without the network.

## Adopting a network

A device asks for its configuration with the tag (ETag) of what it holds. A 2.03 with the same tag means "unchanged": it keeps everything (`:638`, `:727-729`) **[D]**.

```mermaid
flowchart TD
  Q[Device asks for its configuration] --> E{Has the owner edited it here?}
  E -- no --> T{Did it send an ETag?}
  T -- yes --> K[2.03: keep what you have]
  T -- no, it was reset or is new --> N{What is it?}
  E -- yes --> N
  N -- valve or sensor in a zone --> M[2.05: the document from the record]
  N -- wall thermostat or receiver --> B{Is nothing missing for its document?}
  B -- yes --> M
  B -- no --> W[5.03: it keeps what it has, or stays silent if that is nothing]
```

So a network that ran on tado or tanoclo with this firmware can go to no server with **no new pairing and no change on any device**, as the network key stays in the bridge **[I]**. freedo has to pair every device again (`freedo/README.md`, "Scope and limits") **[D]**. Going back works the same way: the server compares its own tags and sends its documents again where they differ **[I]**. A device keeps the session ID it got here until it signs in again, at most a day later, and tado's cloud may refuse it until then, as it does for a bridge with an ID it did not give out (`server-api.md`, "Option 2048") **[I]**. Taking a valve's batteries out and in should make it sign in at once **[I]**.

**What is learned**, by listening while a server still runs. It gives the settings their first values ("The bridge decides"), and what is missing the owner sets:

- each zone's devices, owner and kind (kept today by `snapshot` and `exchange`);
- the home number, from any `h/<home>/...` path;
- each wall thermostat's and receiver's boiler interface, `015d`, which it also reports in `hvac/codes` (`:685-687`);
- of each of them its circuit's number and document, with the flow limit `2040` (`:1877-1895`);
- which devices drive a boiler or a zone valve, which zones each heats, and which switches the hot water, if any;
- each device's temperature offset, `0140`: writing 0 would clear one the owner set (`:770-771`), and so would leaving it out, as a new document first empties the device's store (`:2697-2699`).

**Built 2026-12-22 (H6.0) [V host]**, in every image with the model, beside any server (`bridge/model/system.h`). It sends nothing. The bridge keeps what it learns over a restart and an update, in the framework's store. It logs a minute after the start, whenever the picture changes, and every hour, either `system: 9 devices, nothing missing for running with no server` or which devices still lack what. The home number itself is not logged.

- Zones are watched for all devices, owners and offsets too. Owners are heard again after each restart, or kept with the zones once one was set up here.
- The thermostat's `hvac/codes` comes about every 30 minutes, so its interface should be known within the hour.
- **The offset** comes from a document, or from a valve's or thermostat's own reports. They carry the temperature with the offset and without (`012d`, `012e`), 0.01 to 0.03 °C off (`:2115`, `:2507`) **[D]**. Three reports in a row that agree on a tenth of a degree settle it.
- **A wireless sensor's reports do not tell its offset.** freedo saw its two readings differ by up to 0.22 °C with none set (`:2634`) **[D]**. Without a document, the owner states it with `zone_config_offset_set`, as the app shows it.
- **The heat source** is the device that reads the circuit's document or reports `h/<home>/c/N/act`. The hot water is its own if its document or its requests name zone 0. If they do not for 50 minutes, a whole round of its hourly reads, there is none.
- **The hot water has two jobs.** In the tado app they are the device that switches it and the one to control it from **[D]**. The second is optional and can be removed without the hot water. On the air both can name zone 0. A wireless sensor switches nothing, so it is taken for the second, and so is a wall thermostat beside a wireless receiver **[I]**. Such a device is in a zone as well, as in the tado app **[D]**. Its document has a record for the hot water, `0500`, and then its zone's, and it can read the hot water's document. No capture shows what one gets **[I]** ([`heating-setup.md`](heating-setup.md), H4).
- **Which zones the heat source heats** is seen from its own document, which has a record for each. It passes only when a server writes a new one. Without it every zone is taken as heated, which the owner can change.
- **Only the heat source's document counts for this.** A second thermostat has the same records for its own zone.
- **The first device seen as the heat source stays the one** while it is there, also if another speaks of the boiler later.
- **The circuit's document** passes only after the thermostat got a new one of its own (`:639`), which may be long ago. A change of the thermostat's offset in the server's app and back makes that happen.
- 0, 112 and `7fff` are not taken as a wall thermostat's interface. 200 is the one of a thermostat that drives nothing: it is kept and handed back, and one that controls the heating with it stays on the missing list. A receiver's is kept whatever it is, and handed back as it was seen.
- One circuit is kept, up to 48 bytes. The log says if the real one is longer.
- **A wireless receiver** is known by its serial, `BP`, as the app lists it. If it names itself otherwise on the air, its kind stays unknown and it cannot be set to drive the boiler. The owner must then set another, or none, before zones can be changed. The same goes for an extension kit or an older `BR` receiver (Q8).

The documents themselves pass only when they change. What was never seen stays "unchanged" in the device, until the owner sets it.

**Rules for the two dangerous documents:**

1. **Wall thermostat.** A 2.05 first wipes its stored configuration, so a document without `015d` stops the boiler interface, and a wrong ID makes it rewrite its interface chip (`:635-665`) **[D]**. It then reads the circuit's document with no tag, and only when it has that one does the interface start. So it gets a new document only when everything in it is known, and `015d` is never guessed: the device reports it, or the owner picks it from the list of known ones. The circuit's document is answered, with the owner's water temperature, whenever it asks for it with no tag, whoever its own came from.
2. **Valves.** Each new document homes the motor (`:754-756`) **[D]**, which costs battery and makes noise. Edits are gathered, and valves get theirs one a minute.

## Who decides a zone's state

The zone's owner, the device that measures it, does. The bridge only gives it commands. What the devices do between themselves, with the bridge passing it on **[D]**:

- **A dial change** on any device goes to the owner, which tells every member (`:1363-1366`).
- **The owner sends a new state** to each member, again after 10 to 15 s and up to 4 times, and once more every 8 minutes until it is acknowledged (`:1473-1479`).
- **Temperature and demand** pass between them too, and the wall thermostat drives the boiler from each owner's demand.

So a table of rules in the bridge, its own record of the wanted state and a delivery mark for every device were dropped from this design (2026-12-22). They would have done the owner's work a second time.

## Following the state and getting a command through (H6b)

Built and host-tested 2026-12-22, not on hardware yet (`bridge/messaging/exchange.h`) **[V host]**:

- **The devices' own pushes** to the bridge's address, which it only acknowledged before, are read as well as the traffic between devices. This is in every image with the model.
- **A command is sent again** until the owner answers: the same message after 10, 30, 70 and 150 s, given up after 230 s. Only the newest command of a zone waits. A change at the device or a server's write ends it, so an old target is never sent after a newer one. A device that only says again what it was on before the command does not end it (2026-12-26). An answer of 5.03 means the device is reading its configuration, and the next try is a new message.
- **What became of it** is in `bridge_command_state_get()` (2026-12-26): being sent, arrived, or given up, which is no answer or a refusal. It is about the last message only. The schedule's own at a block counts too, as it carries the whole state. It is not known after a restart, or once the zone was changed at its device or by the server. A device that takes a command reports the new state itself, which counts as arrived **[V host]**. `bridge/include/bridge.h` says what cannot be told apart. If the device repeated its old state while the command waited, the bridge asks it for its state 10 s after its answer, as somebody may have set it back. The zone's schedule waits until it has said so: asked three times a minute apart, then every hour. For the hot water a change of it is in `bridge_hot_water_changes_take()`, so that Matter can end a boost again whose end got lost.
- **After a restart**, with no server, the bridge asks each zone's owner once with `GET z/s?lid=N`, as another device of the zone does (`:1421-1422`) **[D]**: from 20 s after the start, a zone every 5 s, three tries a minute apart, then every hour until one is answered. It also asks after a command that was given up.
- An empty answer to a device's state read changes nothing. H6a took it for the zone's new state and then refused commands to that zone.

The repos answer whether that works. The handler for a push tests neither the sender nor its own role (`:1757-1775`), and a sensor answered the same question from freedo (`SENSOR.md`) **[D]**. Our bridge asking has not run on hardware. Commands are sent only in an image built with `BRIDGE_SEND=1`; the questions are sent in every no-server image.

## After a restart or a power cut

1. Load the zones, their kinds and measuring devices, the names, and which devices have this bridge's documents. The documents come out the same, so their tags match and the devices keep them.
2. Get the time.
3. Ask each zone's owner for its state. Nothing is written: the devices kept it, and a dial turned meanwhile stands.

**While the bridge is off** the devices keep their last target, and the valves of a zone keep heating to it. With offline schedules on they also run the week alone after 25 minutes (`:585-586`) **[D]**. A multi-valve zone also needs the bridge to pass the measured temperature on; without it each valve goes to its own sensor after 30 minutes (`:1424-1427`) **[D]**.

## Zones and devices

How the tado app does the same is in [`tado-app-flows.md`](tado-app-flows.md), with flow charts.

Built and host-tested 2026-12-22 for **valves, wireless sensors and the wall thermostat that drives the boiler**, not on hardware yet (`bridge/coordinator/zone_config.h`) **[V host]**. Two documents say who is in which zone, and every edit is an edit of these:

| Document | Says |
| :--- | :--- |
| `d/<serial>/config` | The device's zone and its role in it: owner or member |
| `h/<home>/z/N/config` | The addresses of the zone's devices, for state, temperature and valve position |

| Command | What it does |
| :--- | :--- |
| `zone_config_create`, `_name_set`, `_delete` | A zone and its name, which stays in the bridge. It is made with its first device and goes, with its schedule, when the owner moves or removes the last. Only one whose devices were all lost can be deleted. A new zone does not get the number of one that is gone until the numbers run out, as a lost device may come back with it |
| `zone_config_device_paired` | A device has just paired. If it is in no zone, the next pass makes it one of its own, "Zone 3" beside two others, once it has said what it is and nothing is in the way. `bridge_device_wait_get()` says what is |
| `zone_config_is_new`, `_new_clear` | Whether a zone was made that way, until the owner is done with it |
| `zone_config_hot_water_name_set`, `_get` | The hot water's name, which stays in the bridge too |
| `zone_config_device_set` | Puts a device in a zone, out of the one it was in |
| `zone_config_measuring_set` | Chooses the measuring device |
| `zone_config_controller_set`, `_get` | The zone's controller, which calls the boiler for it, or none ("Each zone's controller") |
| `zone_config_offset_set` | States a device's temperature offset, where it cannot be learned |
| `bridge_device_remove` | Takes a device out of the home ("Removing a device") |

- **A device that pairs gets a zone by itself** (built 2026-12-29, [`pairing-journey.md`](pairing-journey.md)) **[V host]**. It calls the home's one controller, up to 10 zones, or itself if it is one. With none in the home nothing is set, so it gets the first that comes. With several, a full one or no free zone it waits, also over a restart. In a home that a server ran, it also waits until the zone of every device there is known, as the new zone could get the number of a real one. A device of a network that was taken over does not pair, so it gets none.
- **Few edits are refused:** those that are not valid, any before there is a network, the move of a device that has not said what it is, and those in "The bridge decides". What else is not known holds back the devices, not the edit.
- **A wall thermostat that controls the heating** has a record for every zone it heats, and its tag also covers each zone's owner and the circuit's document (freedo `emu.go`, `measureETagInput()`, `flowETagInput()`). So every edit of those zones reaches it, and its boiler pauses for the seconds it takes to read. Its role is `02` in a zone it only heats, `03` as a member and `0b` as the measuring device, never `05` or `0d`, with which it would ignore the flow limit (`emu.go:4641-4649`) **[D]**. The hot water's record is `0d00`.
- **A wireless receiver is the same to the bridge as a wall thermostat that controls the heating** (fork owner, 2026-12-23): both switch the boiler when a zone calls for heat. It gets the same documents, as tanoclo gives it ("The wireless receiver"), but is in no zone and has no offset. **Not proven [I]:** no capture has a receiver's own. If it does not take them, it goes on with the old setup, and the boiler could stay on or a zone get no heat. `bridge_device_is_due()` tells whether it has read all it was told, also after a restart, and the config page shows it. That it has read a change does not say that it acts on it. The first change in a home is tried with its owner there.
- **Each zone needs exactly one measuring device** (role bit 3). With none, the valves fall back to their own sensors, and no device moves the role by itself (`:1680-1685`, `:1819-1832`) **[D]**. The bridge chooses again when that device leaves.
- **The device that measures stays the one that does** until it leaves or the owner chooses another. The cloud keeps it too when another device joins (`:1692-1695`) **[D]**. When it leaves, a wireless sensor takes over here, else a wall thermostat, else the first device. That is our choice, after freedo (`:1714-1722`), which calls the part about the sensor and the thermostat an inference. What the cloud does then was never captured (`:1709-1710`). A wireless sensor that joins is only a member, and its readings do nothing for the zone until it is chosen.
- **Who gets a document:** every device of an edited zone from then on, its controller, and a device with none that is in a zone. All others keep hearing "unchanged".
- **Telling them:** a valve gets a `PUT d/config` with its whole document and its tag (`015a`), as the cloud writes it (`:1700-1706`). The others take a document only as the answer to their own read, so they get an empty one, which makes them read (`:1748-1760`) **[D]**. One device a minute, as each valve homes its motor, and 5 times at most. After that its own hourly look finds the change. Which have read it is saved once nobody is left to tell, so a dead valve does not have the others told again after a restart. So an edit of a zone with four valves takes about four minutes.
- **In between** a moved device still reports as its old zone's. Those reports do not move it back in the model.
- **A new zone** starts on at 20 °C. A device that has just read its documents gets its zone's state from the bridge, until it reports for that zone.
- **Block sizes:** a wireless sensor asks for 128 bytes at a time but is served 64, and counts its blocks in those (`:2640-2662`) **[D]**. All others get 128.
- **What an edit resets on a valve:** a display turned upside down goes back to upright, as the bridge does not learn that setting (`0149`).
- **A new home** gets a random home number with its first device. If a thermostat or receiver has a server's documents, or a device has not said what it is, the bridge waits, as the home may have a number.
- **A device leaves the network** only by the button on it; nothing sent by radio can do it (`:1251-1252`) **[D]**. tanoclo's notes list a debug command that may, which nobody here has tried (`open-questions.md` row 50). The bridge can forget it without that ("Removing a device").
- **Who calls them:** the config page and the API, through the configure part of the framework's interface (`bridge/include/bridge.h`).

The documents follow freedo's builders, and the host test compares them with its captured documents: a valve's whole, and the fields and their order for a zone with a boiler and for the hot water. The thermostat's follows its code and the captured records. A zone with no wall thermostat was never captured from the cloud, but homes run freedo's **[D]**.

### Each zone's controller

Built and host-tested 2026-12-23, and with several controllers in a home 2026-12-24 **[V host]**. The controller of a zone is the device that calls the boiler when the zone wants heat: a wired wall thermostat or a wireless receiver. The tado app calls it Zone Controller and sets it for each room, or None **[D]**. With none, the zone's valves still open and close by its target and schedule, and no boiler is called.

```mermaid
flowchart LR
  A[Zone A: valves, target, schedule] -->|wants heat| Z[Its controller: wall thermostat or receiver]
  B[Zone B: valves, target, schedule] -->|wants heat| Z
  Z --> K[Boiler]
  D[Zone D: valves, target, schedule] -->|wants heat| Y[Another controller]
  Y --> V[Its boiler or zone valve]
  C[Zone C: valves, target, schedule, controller none]
```

**Which one it is,** the first of these that applies:

1. The thermostat in the zone that controls the heating. It has that zone for good, as in the app.
2. What the owner set, or none.
3. What the documents of a server that ran the home before say. Not for a zone that was created here.
4. The home's only one. With none in the home, none.
5. Else it is not known. The owner is asked for that zone alone (`BRIDGE_CONTROLLER_NOT_KNOWN`), and until then its devices are held back.

While a device in the zone has not said what it is, a zone that was set up here keeps its controller, and its devices what they have.

**Who decides:**

| Situation | Who decides |
| :--- | :--- |
| A server in use | The server, always. Changes here are refused, as they cannot be sent up to it |
| No server, zone not changed here | The server's remembered set-up, as a starting point |
| No server, zone set up here | The owner's choice on the bridge |
| Going back to a server | The server again |

- **What was seen is kept apart from what was set.** What a server had never replaces a zone that was set up here. A server's document that names no zone counts too: that device heats none.
- **Once this bridge has made a zone's documents,** its controller is kept as if it had been set. A second controller that comes later does not put it in question.
- **A zone set up here before there was a controller** gets the first one that comes.
- **A controller that comes while zones were set to none** changes nothing by itself, as the owner may have wanted that. Often it replaces one that was removed, so the owner is asked once whether those zones call it (`bridge_controller_question_get()`, built 2026-12-29) **[V host]**.
  - Also a thermostat, once it has its zone, and one that is set to control the heating.
  - Also if the new one paired before the old one was removed, as long as it is the only other one in the network. With more, the owner chooses in each zone.
  - One question at a time. A controller that comes later does not replace it, unless the one asked about controls nothing any more or has left the network.
  - Not for a zone that a server had set up with no controller, until something in that zone is changed here or a controller of the home is lost. From then on it counts as set to none.
  - It ends with an answer, once no such zone is left, or when the controller is removed. Over a restart it stays, in a record of its own (`bridge/coordinator/zone_config.h`), which is written only when it changes.
- **Each controller has its own** interface, water temperature, circuit and documents, and is told of its own zones alone. A zone's document names its controller's address and, in `6060`, the number of that one's circuit. The number is the one seen, or the lowest that no other has if none was seen or another has it already.
- **Its circuit's document is answered whatever else is missing,** as nothing drives the boiler without it (`:639-645`) **[D]**. One with no water temperature waits for the interface, so that the device does not start with none.
- **More than 10 zones with devices on one controller** are allowed ([`open-questions.md`](open-questions.md), row 51). One of them may not be able to call for heat **[I]**. 10 is what tado's help gives (4689126). A wall thermostat has places for 11 (`:81-82`) **[D]**, one of them for the hot water **[I]**. What it does with a 12th is not known.
- **At most 25 wall thermostats and receivers, 10 of them controllers** (fork owner, 2026-12-29; was 8 in all, a number of this bridge's own). Host-tested, not on hardware **[V host]**.
  - 25 is what tado's help gives for all heating devices of a home (3752262), and tanoclo has the same (`ws-server/api/routes/devices.js:465`) **[D]**. So any home that tado supports fits.
  - 10, as a device's table of circuits has 11 entries, by the circuit's number (freedo `tado/config.go:781-783`) **[D]**, and this bridge numbers from 1. What a device does with a higher number is not known. One that a server gave is left as it is. Number 9 may be special ([`open-questions.md`](open-questions.md), row 52).
  - An eleventh controller is held back like one with a setting missing, and so are the devices of its zone: `BRIDGE_DEVICE_NEEDS_CIRCUIT`. It goes on with the set-up it has. No other zone, nor the hot water, can be set to it, and it cannot be moved to a zone that another controller heats (`BRIDGE_CONTROLLERS_FULL`). It gets its number once another controller is removed or only measures. The owner can also have a thermostat only measure.
  - Those that have no number yet get theirs in the order of their places, so a new one can come before one that waits. One that paired here, or whose number was seen, keeps it from when the owner has a zone or the hot water call it. One of a server's whose number was not seen yet waits for that, unless a device of its zone reads its document first: then it gets the lowest that is free. One that is lost keeps its own, unless it was only assumed to control and a receiver joined.
  - With all 16 zones in use, an eleventh that has no zone yet cannot be set up until the owner frees a zone or removes a controller.
- **If a controller drops out of its slot** and the owner did not remove it, the zones stay its own, also over a restart, and their documents go on naming it.
- **A thermostat that controls the heating and moves to another zone** takes that one over, and goes on heating the zone it left. The controller that had the zone hears of it, and so does one that may have had it. The same holds when a thermostat in the zone is said to control the heating or shows that it does.
- **Two circuits were never captured [I].** The path names the circuit and `6060` binds a zone to it (`:33`, `:1980`) **[D]**, so the protocol provides for it. That a second one runs with these documents is to be seen on hardware.

### A room temperature from outside

**Planned (fork owner, 2026-12-23), not built.** A zone could be heated by the reading of any sensor, for example a Zigbee one in Home Assistant, or by an average that Home Assistant works out. Each zone then has one source of its temperature: a device of the zone, or the outside value.

Today the measuring device compares its reading with the target, works out the zone's heat demand and tells the others. With an outside value the bridge takes that job, and all devices of the zone are members. freedo does this (`owner: coordinator`, `tado/zone_owner.go`, `internal/daemon/zone_owner.go`) **[D]**.

```mermaid
flowchart LR
  Z[Any sensor, or an average] --> H[Home Assistant]
  H -->|temperature| B[Bridge: works out the zone's demand]
  B -->|temperature and demand| V[The zone's valves open and close]
  B -->|demand, as a notification| C[Zone Controller]
  C --> K[Boiler]
  V -.->|own reading, if the outside value stops| B
  V -.->|no word from the bridge for up to 30 minutes| O[Each valve by its own sensor]
```

- **The setting:** the zone's measuring device, or outside. A temperature is taken only for a zone set to outside.
- **The documents** name the bridge as the zone's owner and as where to read the measure (`63a0`, `6040`), a valve gets the member's role `05`, a wall thermostat another.
- **The demand** is worked out with the valve's own formula and the gains of the zone's document (`ctrl_pct_update`, `docs/PROTOCOL.md`) **[D]**.
- **Telling the members:** `PUT z/p?lid=N` with temperature, demand and humidity. freedo sends one a minute, or only real changes and at least one every 5 minutes. A member seen on the air went back to its own sensor between pushes 3 to 5 minutes apart (`internal/daemon/zone_owner.go`), so one a minute is the safe choice. Each costs the valve battery.
- **Telling a zone controller:** a wall thermostat takes the demand only from notifications (freedo `docs/API.md`, "Coordinator as zone owner"). So the bridge must serve a path for each such zone, `/z01` and so on, and notify on it. A receiver should work the same way **[I]**.
- **If the outside value stops,** the bridge uses a device of the zone after 30 minutes, and says so. freedo's limit is the same.
- **If the bridge stops,** each valve goes back to its own sensor after 1800 s without a push (`:1424-1427`) **[D]**. A zone controller does not: it keeps the last demand until a new notification (`:125-126`) **[D]**, so the boiler could stay on.
- **Only with no server,** as a server's documents say who measures.

**Not settled:**

1. **What stops the boiler if the bridge stops** while a zone calls for heat. This comes first.
2. Whether it works on the air. freedo's sources disagree: `tado/zone_owner.go` says that it runs in a home, `internal/daemon/zone_owner.go` that it is unverified, and `docs/API.md` says both.
3. How the value gets in. HomeKit has no standard way for a controller to give a thermostat its room temperature **[I]**, so Home Assistant needs another one.
4. The battery use.

It transmits something new and decides when to heat, so it is built after the first run on a bridge, and needs its own `fw-reviewer` verdict.

### Removing a device

Built and host-tested 2026-12-23 **[V host]**. Any device can be removed, also one that is broken or never said what it is. The framework does not say beforehand what follows. Which device is a zone controller, switches the hot water or is the last of its zone can be read, so a page can ask "Are you sure?" as the tado app does **[D]**.

- **If the others of its zone cannot be told yet,** as something of theirs is not known or their controller is held back, they go on listening to it. Each then falls back on its own sensor, as read in the firmware and not seen **[D]**.
- **A boiler may stay on with the last call for heat [I]** if the zone's controller cannot be told, or if the removed device is a controller that is still powered. Reset that one, or cut its power.

**No zone is lost.** When a zone controller is removed, each zone it had keeps its name, devices, schedule, target and measuring device. Only its controller becomes none, and its devices get documents that name none. The zones of another controller do not change, and no other takes its place by itself.

**A wall thermostat that pairs again after its removal** can be a zone controller again, and is set for its zones again.

What a removal does:

1. The device list marks its slot as removed, and that is written to flash at once.
2. The framework sees the mark, forgets the device's zone, readings and offset, and chooses the zone's measuring device again if it was that one. After a power cut in between it does this at the next start. If it switched the hot water, the home has none until a device reports it again.
3. The others of the zone get new documents, and so do those of each zone it was the controller of. If those cannot be made yet, the bridge keeps a note of the zone, also over a restart, and tells them once they can be. Until then they keep what they have.

- **Its slot** stays its own. If it pairs again it gets that back, in no zone, and a new one is made for it. Once all 64 slots are in use, a device that pairs takes the slot of the one removed longest ago. HomeKit then shows a new accessory. The accessory numbers of a slot are two, taken in turn, so a slot's third device has the number of its first.
- **Reset the device too, with its button.** Until then it holds the network key and goes on with its last settings, and the bridge still answers it but shows nothing of it, for as long as its slot is its own.
- **A removed device whose slot went to another** no longer counts as one of the home's (fork owner, 2026-12-27, `memory-savings.md`). If it was not reset it still speaks, but gets no more settings or answers, and pushes none of the 64 out **[I]**. Only the table that finds repeated messages still counts it, so a repeat may now and then be taken as new.
- **A power cut** within the moment in which a removed device's slot has already gone to a new one, but the framework has not saved the removal, leaves the others of its zone untold. It takes 64 slots in use and a device that pairs right after the removal.
- **Beside a server** it answers "not here": the server decides who is in the home, and what the bridge sees of that is not known (`open-questions.md` row 39).

## The clock

Devices ask for the time when they sign in, so the clock is needed in H6 and not only for schedules. Today it comes from the server. All three are built **[V host]**:

1. SNTP from the time server the router names (DHCP option 42), in turn with a public one while there is no answer (`NTP_SERVER`, `pool.ntp.org` unless the build says otherwise). Every hour, and from 15 s to 16 minutes apart while there is no answer. An answer from a server that is not synchronised itself, or that does not return the request's random number, is not taken.
2. A stored time zone rule for local and summer time. The devices get their week in UTC, so a clock change writes no document (`schedules.md`).
3. With no time yet, `GET time` gets no answer, so the device asks again. What a device does without one for long is not known and is a bench check.

## What is kept

| What | Where | About |
| :--- | :--- | --: |
| Each device's zone and kind, each zone's slot | The framework's store, `snapshot` | 2 B a device or zone |
| Which device each slot is about, checked after a start | The framework's store, `snapshot` | 5 B a device |
| The hot water's settings, each zone's name, measuring device and controller, which devices have this bridge's documents, and which have not read the newest | The framework's store, `zone_config` | 24 B, and 27 B a zone at most |
| Of each zone controller and wall thermostat its kind, interface and water temperature, whether it controls the heating, and its zones | The same, a record of its own | 121 B for up to 8, 15 B for each one more, 376 B at most |
| The controller that the owner is asked about, the devices that have paired and wait for a zone, and the zones that are new | The same, a record of its own, only once there was one of them | 12 B |
| Offsets, the home number, and what was seen of each thermostat and receiver: its interface, its circuit and the zones it heats | The framework's store, `system` | 528 B for up to 8 of them, 739 B for more |
| Each zone's kind | The framework's store, `exchange` | |
| Each zone's week (H7a, `schedules.md`) | Two flash sectors for each zone | 284 B a zone at most |
| The time zone rule | The framework's store, `schedule` | 47 B at most |
| The integrations' key | The framework's store, `config_access` ([`integration-api.md`](integration-api.md)) | 16 B |

**Older images:** a home that never had more than 8 thermostats and receivers has the same records as before, so an image that knows 8 reads them after a rollback. It takes those of a larger home, or of one that was larger, for damaged, and the owner has to set that home up again there **[V host]** for the records, **[I]** for the older image.

The documents are not kept: they are made from this each time. A backup is this store and the week, without the network key; the owner's own system could hold it.

**Wear.** Flash is written only for a real change:

- **What was learned** is compared with the store every 30 s, and written when it differs and was the same at two looks in a row. After 16 such writes there is one an hour at most, whatever a device keeps changing. At 24 a day over two sectors of 100,000 erases each that is more than 20 years. A power cut loses about the last minute, or the last hour once the 16 are used up.
- **An edit by the owner** is written at once.
- **The whole store** is compared with its newest record before a sector is erased, so a change that was undone costs nothing.
- **A write that fails** is tried again after 2 s, then after twice as long each time, up to 10 minutes.
- **The other records** (network, counters, device list, config ETag, update) already skip a write that would change nothing, or write only when they must (`design.md`).
- **A device that goes on with a hot water that the home does not have** costs up to 48 writes a day, as it is told once an hour and reads. Together with the rest that is still 7 years or more.

**RAM.** With no server the session's heap is free: 7976 B in steady use and 11232 B more in a handshake (`design.md`, "RAM measured", before the later radio work) **[V]**. The coordinator needs roughly 1 to 2 KB **[I]**. What each image uses is in `bridge.md`, "Resources".

## What is lost, and what takes its place

| Lost with the server | Instead |
| :--- | :--- |
| **Updating the bridge.** Updates come through tanoclo (`b/fw`), and in tado mode there is no path | A file sent by the unlocked config page ("Updating the bridge" below) |
| Opening pairing from an app | The bridge's button, later a local protocol |
| Device firmware updates | None. A device needing one goes back to tado for it |
| History, energy, geofencing, weather, notifications | Home Assistant |
| Logs from afar | The config page, or the status page beside a server, shows the present state; the log itself needs the debug probe ("Logs and the status page" below) |

## Logs and the status page

**Today every log line goes to the debug probe and nowhere else**, in every image, with a server or without. `log_printf()` writes to a 1 KB buffer in RAM (RTT, `src/rtt.c`), which `tools/rtt.sh` reads through an ST-Link on the SWD pads (`build.md`). With no probe attached the buffer fills after about 2 minutes and new lines are dropped (`build.md`, "Start `tools/rtt.sh` before testing") **[V]**. Nothing is written to flash or sent over the network, and a power cut empties the buffer. So wherever this document says that the bridge logs something, an owner with no probe attached never sees it.

What was **learned** is different: it is kept in the framework's store over restarts and updates ("Adopting a network"). The status page shows it beside a server.

**The status page, built 2026-12-22 [V host].** Plain text, read with a browser at `http://<the bridge's address>/` on the home network, in every image with a server and the model, unless built with `STATUS_PAGE=0` (`bridge/include/status_page.h`, `src/web/web_tcp.c`):

```mermaid
flowchart LR
  D[Traffic between devices and server] --> L[Model: what was learned]
  L --> K[(Local store, kept)]
  L --> P[Status page, home network, read only]
  F[Log lines] --> R[1 KB in RAM] --> S[Debug probe]
```

- **It shows the present state, not a history.** The facts are kept already, so nothing has to be collected and no log is stored. The text is made as it is sent.
- **Contents:** the image and its uptime; whether everything learned is saved, and how often the store was written; what is missing for running with no server; and for each device its kind, zone, offset and boiler interface, when it was last heard, and which ones drive a boiler and the hot water.
- **With no server the config page is in its place** (fork owner, 2026-12-24), which shows more once it is unlocked ([`config-page.md`](config-page.md)).
- **Read only, and with no sign-in**, so it holds nothing private: no home number, serial, device address, key or zone name. Devices are named by kind and number, zones by number.
- **Crashes** stay on the debug probe.
- **It gives way.** One connection at a time, 20 s at most, at the lowest priority: when all connections are in use, the server's, a local protocol's or the update's takes the page's.
- **Memory.** About 68 B of RAM.

## The wireless receiver

In the live home a wireless receiver is the controller of a zone and switches the hot water, which has a wireless sensor beside it to control it from (the tado app, 2026-12-23) **[D]**. The app offers the receiver as the only Zone Controller of the home, or none, so no wall thermostat drives the boiler there **[D]**. One set up as a wireless temperature sensor would not be on that list. With no server, zones can be changed there, and the receiver follows once its interface is known and the water temperature set ("The bridge decides"). Changing a room's Zone Controller in the app and back should make tado send both while the bridge listens **[I]**.

**What the repos say.** freedo does not support a receiver, for want of a complete capture (`freedo/README.md:139-141`) **[D]**. tanoclo registers a `BP` or `BR` serial as an RU02 and gives it the thermostat's roles: `02` for each zone it heats and `0d` for the hot water (`tanoclo/ws-server/api/routes/devices.js:434`, `lib/db-zones/state.js:541-620`). It lists interface 200 as a room unit that only measures (`tanoclo/docs/coap_tlv.md:558`). No capture or test of a receiver backs this, so it is a hypothesis here. Two parts are not to be copied:

- An interface that is not known becomes 71 there (`lib/db-utils.js:195`). A wrong one makes a wall thermostat rewrite its interface chip (`:635-665`) **[D]**; what a receiver does is not known.
- A thermostat with 200 gets the roles of a controller too, although the document of the same repo names `09` for one that only measures (`docs/coap_tlv.md`, 6.1b).

**Proposed, not built: record what tado sends the receiver.** With this firmware in tado mode the cloud stays in charge, and the bridge reads what it relays anyway. For the receiver, and for a wall thermostat if there is one, it would keep, and show on the status page:

| Fact | Settles |
| :--- | :--- |
| The interface, `015d`, also 112 and 200 | Which device drives the boiler |
| The records `015e`: role and zone | Whether the receiver has the thermostat's roles, and the thermostat `09` or another |
| Who reads `h/<home>/c/N/config` | The heat source |
| Who reports for zone 0 | The hot water |
| Numbers and lengths of the other tags in their documents | Anything tanoclo's model lacks |

The cloud sends a document only when it changes, so each device's offset is changed in tado's app and back once. The bridge gives the receiver the thermostat's documents already. The record would show whether that is right.

**Before it can run:** the live home is on channel 26, where this firmware sends only with the owner's approval (C5), and a tado image goes on with the debug probe and takes no update over the network afterwards. Both need the owner's decision, and the image a `fw-reviewer` verdict.

## Updating the bridge

Decided by the fork owner on 2026-12-30, in place of the signed upload of 2026-12-22. Built and host-tested, and the page tried in a browser over the real framework, not on hardware **[V host]**. The slots, the checks, the install and the rollback are those of an update through a server (`design.md`, "Implementation: self-update, application side (#24)"). Only the way in is new: the unlocked config page.

1. `make SERVER_MODE=none BUILD_DIR=build-none` makes `tado-bridge.update` beside the image: a first block with its size and SHA-256, and then the image (`tools/update/upload.py body`). The first image with no server goes on with the debug probe or through tanoclo.
2. On the config page, unlocked with the bridge's button, under Bridge: Firmware update, Select file.
3. The page sends the file, the bridge restarts on it, and the page loads again.

```mermaid
flowchart LR
  U["Page unlocked"] --> S["File sent, SHA-256 checked"] --> R["Restart on the new image"]
  R -->|"runs a minute with its network up"| K["Kept"]
  R -->|"crashes, or has no network, 3 starts"| B["The old image is back"]
```

**The rules [V host]:**

- **There is no key and no signature.** Who may change the home may update the bridge. The SHA-256 finds a damaged file and not a wrong one.
- **The unlock is asked for with every block** of 1024 bytes. A page that is locked in between sends no more, and what was sent is never installed.
- **A block is answered once it is in the flash** (`config_page_waits()`). A block whose answer was lost is sent again and counts once.
- **The new image is kept by itself,** with nothing to do on the page: after a minute with an identity, the network and the radio (`src/server/session.h`). One that has them for no minute in 10 starts again, and after 3 starts the old one is back.
- **An older image is taken like any other,** so that you can go back to one. The exception is one with no server built from 2026-12-22 to 2026-12-30: it waits for a sign-in by the old tool, and the newer image returns. An image for a server is taken too, and is kept only if it reaches its server. One for tado's cloud then takes no update at all.
- **Other programs cannot update the bridge.** Their key opens no request of the page's own (`integration-api.md`).
- **A bridge with nothing paired takes updates too** (fork owner, 2026-12-30). Until then the IB01 refused one without a network record. The notes give no reason for that, and it would have kept a bridge whose record is damaged from its repair. One without an identity record is still refused, as no new image would ever be kept there.
- **One sender at a time,** as before (`bridge_update_begin()`).

**What this leaves open,** accepted by the fork owner:

- An image that runs and has its network, but whose config page is broken, is kept. Then only the debug probe can replace it.
- The page is not encrypted. Someone who listens on the home network while it is unlocked can copy its key and install an image until it locks (`config-page.md`, "What protects it").

### On the ESP32-S3

Decided by the fork owner on 2026-12-30. Built, and run in the emulator, not on a real board (`boards/esp32s3/main/update.c`, `test_emulator.sh`). The page and its requests are the same. What is under them is ESP-IDF's own: two places for an image, its check, and its rollback.

| | IB01 | ESP32-S3 |
| :--- | :--- | :--- |
| The file | `tado-bridge.update`: size and checksum, then the image | `bridge-heltec_v4.update` or that of another board: the image itself, which ESP-IDF closes with a SHA-256 |
| Another board's file | Refused | Refused, by the board's name in the image (`main/board_id.cmake`) |
| Kept after | A minute with its identity, network and radio | A minute with an address in the home network. A listener needs no identity, and one whose radio fails can still be updated on its page |
| The old one is back after | 3 starts of 10 minutes at most | **Any** restart before it is kept, a power cut too, or 10 minutes without the network. The page says so meanwhile |

- **The first image over USB brings the rollback along,** as it is a setting of the start program, which an update never replaces.
- **Speed:** 36 ms for each block of 1 KB in the emulator's time, so about 35 s for the V4's image of 955 blocks. Wi-Fi adds to that, and has not been measured **[I]**. The board could take larger blocks. 1 KB is the IB01's size, and one size keeps one page and one set of rules.
- **While the flash is erased or written** the radio can lose frames, as with every write there.


## Safety

- **A new image counts as good** once it has had an identity, the network and the radio for a minute (`src/server/session.h`). The time is not asked for, so that an outage of the internet never undoes an update.
- **Never two coordinators on one network.** Going to no server means the other server is off for this bridge. A stock bridge on the same network key must be off.
- **Fail towards the last state**, not towards off. Losing the clock, a controller or the record never writes "off" to a zone.
- **An unreadable record** is as none: every device that holds a document hears "unchanged" and keeps it.
- **Hot water.** The bridge runs no cycle against legionella, see the next section. The control itself is built and has met no real boiler.
- **The live network's channel.** It is on 26, where our firmware sends near it only with the owner's approval. H6 runs with the spare valve on 16. A network adopted there keeps its channel, as the record decides it. Moving the live home is a separate decision.

### Hot water and legionella

**The bridge does not disinfect a tank, and the config page says so** when the hot water is off with nothing that turns it on again (fork owner, 2026-12-30). There is no default schedule and no weekly cycle of its own.

- **What tado says [D]** (help 3403613, read 2026-12-30): keep the tank above 55 °C, or raise it above that once a week. Most boilers have a protection of their own, which tado leaves alone. "In rare cases, tado° replaces the controller that activates Legionella disinfection. If so, the same feature is activated on tado°." The thermostat has a symbol for it (help 3387237).
- **In the devices [D]:** they take a `POST` on `z/legionella` with tag `63c0`, of 3 bytes at most, and have no way to read it (`freedo/tado/emu.go:1540-1564`, `build_extui.go:9-28`, version `41de06e`). No capture has one. freedo never sends it, and tanoclo does not know it: it has `63c0` as a "circuit association" (`tanoclo/docs/coap_tlv.md:467`), which conflicts with freedo.
- **So tado's cloud probably starts it,** in the homes that need it **[I]**. What the byte does is not known, so the bridge sends none.

A receiver replaces the programmer or the controller on the wall, not the boiler's own electronics. What looks after the tank then depends on the home **[I]**:

| Home | What looks after the tank | With this bridge |
| :--- | :--- | :--- |
| A relay, and a tank with its own thermostat | That thermostat, often at 60 °C, whenever the hot water is on | Fine if it is on often enough. Off, the boiler is never asked to heat the tank |
| OpenTherm or another digital connection, in place of the maker's controller | Maybe the controller that was removed | **The gap:** nothing does it, unless the owner sets a time above 55 °C each week |
| A boiler that runs its tank by itself | The boiler | No change |
| A combi boiler with no tank | Not needed | No change |

**Left for later:** heating the tank by itself after a week off. Over a relay the bridge cannot know how hot the tank got. First the hot water has to run on a real boiler (H8).

## Stages

| Stage | Content | Exit |
| :--- | :--- | :--- |
| H6.0 | Built and host-tested 2026-12-22, not on hardware yet. Listening only, with a server: learn `015d`, offsets, the circuit and the home number, and log what is still missing | The log names nothing missing for the bench network |
| H6a | Built and host-tested 2026-12-22, not on hardware yet. `SERVER_MODE=none`: sign-in, clock, reports, "unchanged" | The spare valve goes from tanoclo to no server and back, 24 h each, with no new configuration and no motor homing |
| H6b | Built and host-tested 2026-12-22, not on hardware yet. Following the state, commands sent again, asking after a restart | A target from Home Assistant and from the dial, both seen in the bridge after a power cut |
| H6c | Built and host-tested 2026-12-22 for valves and sensors, not on hardware yet. Zones and documents | The spare valve reset, paired and set up with no server ever involved |
| H6d | Built and host-tested 2026-12-22, not on hardware yet. The same with the wall thermostat that drives the boiler | A thermostat takes the bridge's document and still drives its boiler |
| H6e | The status page: built 2026-12-22 **[V host]**. Recording what tado sends the receiver: proposed | The facts of the live home read from the page |
| H7 | Schedules | `schedules.md` |
| H8 | Boiler, hot water and the wireless receiver, proven. The control of hot water and the receiver's documents are built and host-tested | Needs captures from the owner's own set-up (Q8) |

Each stage that transmits something new needs a `fw-reviewer` verdict, and so do the new records. Host tests replay freedo's documented messages against each part.

## Decisions for the owner

| # | Question | Proposed |
| :--- | :--- | :--- |
| C1 | Adopt devices as they are, or write every document anew? | **Decided: adopt** (fork owner, 2026-12-22) |
| C2 | Where does the time come from? | **Decided: SNTP** (fork owner, 2026-12-22), the router's server first, then a public one. The time zone is a setting in the bridge, needed from H7. A controller that offers the time, as Matter's can, is a bonus and never required |
| C3 | When does a manual change end, once schedules exist? | **Decided: not the framework's** (fork owner, 2026-12-22). A target stays until something changes it; the functionality above may end it. Proposed as a setting for each zone (`schedules.md`, S1). **Changed** (fork owner, 2026-12-30): three ends, the next block, a duration or indefinite, as the zone's default and for each change, with one timer in the framework. Built ([`integration-api.md`](integration-api.md), "The timer") |
| C4 | How is the bridge updated with no server? | **Decided (fork owner, 2026-12-30): a file on the unlocked config page**, with no key; a new image is kept once it has run for a minute with its network up; only images with no server take it. Replaces the signed upload of 2026-12-22 |
| C5 | How does the live home on channel 26 move over? | Open, and needed for H6e: recording there means running this firmware on channel 26 beside tado's cloud |
| C6 | How does an owner without a debug probe see what the bridge knows? | **Decided (fork owner, 2026-12-22): a read-only status page** on the home network, with nothing private on it. With no server the config page has replaced it (2026-12-24). The log itself stays on the probe |

A later possibility, not planned: the same coordinator could take over while tado's cloud cannot be reached. It would need rules for handing the zones back.
