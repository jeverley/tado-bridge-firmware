# Matter

Status: **a design, waiting for the fork owner's yes. No code is written.** It adds Matter to the bridge with no server (`SERVER_MODE=none`), in place of HomeKit, so that Home Assistant and other apps can run the home over the local network.

Tags follow `README.md`, plus **[V build]** for a size read from a linked image and **[V host]** for something run on a computer. Sources outside the repository are listed at the end, with the version read on 24 December 2026, and cited as (S1) and so on.

## In short

- **It probably fits the original bridge, and that is not proven.** Full features need about 131 KB of flash, where 210 KB is free, and about 17.5 KB of memory, where about 31 KB can be made free. Only the flash for cryptography and the cost of IPv6 are measured. If every estimate is half as much again, it still fits, with about 6 KB of memory to spare.
- **The first step is made to find out.** It builds the hardest parts alone, and measures them, before any room is shown.
- **Rooms fit Matter well.** Hot water fits as a switch only.
- **Schedules can be written today from one place,** the web page of Home Assistant's Matter Server app. No source shows any phone app that does it. Build them last, and keep a Schedule tab on the config page as well.
- **Matter needs four things from the framework** that it does not have. They are the owner's to decide ("What Matter asks of the framework").

## How the home shows in Matter

Matter sees the bridge as one node with numbered parts, called endpoints.

```mermaid
flowchart TD
  R["Endpoint 0<br>The bridge itself"] --> A["Endpoint 1<br>Aggregator, the list of all below"]
  A --> L["Living room<br>Thermostat, humidity"]
  A --> B["Bedroom<br>Thermostat, humidity"]
  A --> T["TRV in the living room<br>Temperature, humidity, battery"]
  A --> W["Wall thermostat<br>Temperature, humidity, battery"]
  A --> H["Hot water<br>On and off"]
```

| In the home | In Matter | In Home Assistant (S1) |
| :--- | :--- | :--- |
| A room | A Bridged Node that is a Thermostat (heating only), with humidity on the same endpoint | A device with a climate entity, which shows the humidity too, and a humidity sensor |
| A TRV, wall thermostat or other device | A Bridged Node with a temperature sensor, a humidity sensor and a battery, each only if the device has it | A device with those sensors, and a low battery warning |
| Hot water, if the home has it | A Bridged Node that is an on/off plug-in unit | A switch |

Rooms and devices are separate because a room's values are not one device's (`README.md`, "Project decisions"). All are directly under the Aggregator. Alexa needs endpoint 1 to be the Aggregator or the main device, and only finds devices on port 5540 (S2) **[D]**, so both are fixed that way.

Matter does not list humidity among a thermostat's own parts, only as something it may read elsewhere (S3) **[D]**. So the room is also marked as a humidity sensor. Whether each app accepts the pair has to be tried **[I]**.

**Hot water is a switch** because the bridge can say only whether it is used and on (`bridge/include/bridge.h:127-131`). Home Assistant's water heater entity needs a temperature that is not empty (S1, `water_heater.py`, `discovery.py`) **[D]**, and the framework has none to give. Its weekly schedule therefore stays off Matter.

## Rooms that come, change and go

| In the home | In Matter |
| :--- | :--- |
| A room is made on the config page | It gets the next unused endpoint, and apps are told the list changed |
| A room is renamed | Only its name changes. Matter allows 32 bytes, the bridge 40, so a long one is cut at a whole character |
| An app renames it | Goes to `bridge_zone_name_set()`, and the framework accepts or refuses |
| A room goes with its last device | Its endpoint goes, and Home Assistant removes the device (S1, `adapter.py`) |

**An endpoint is never used again.** Home Assistant builds a bridged device's identity from its endpoint (S1, `helpers.py:124`) **[D]**. If a new room took an old endpoint, it would take over the old room's history and automations. The room's own number is not enough, as the framework starts again from 1 after 99 (`bridge/coordinator/zone_config.c:1484-1485`).

So Matter keeps a counter that only goes up, and a small table from each room and device to its endpoint. A room that goes loses its line at once, so a room that later gets the same number gets a new endpoint. The counter reaches 65,534 before it runs out.

Matter never makes or deletes rooms.

## Target, off and the schedule

| What a person does | What Matter sends | What the bridge does |
| :--- | :--- | :--- |
| Sets a target | `OccupiedHeatingSetpoint` | `BRIDGE_COMMAND_TARGET` |
| Turns a room off or on | `SystemMode`, off or heat | `BRIDGE_COMMAND_MODE` |
| Follows the schedule again | The preset "Schedule", or `SetActiveScheduleRequest` | `BRIDGE_COMMAND_RESUME` |
| Turns hot water on or off | On/Off | `BRIDGE_COMMAND_HOT_WATER` |

**"Follow the schedule" is a preset.** Home Assistant offers no automatic mode for a thermostat that only heats, and does show presets, with the name the device gives (S1, `climate.py`) **[D]**. So each room has one fixed preset called "Schedule". It is active while the room follows its schedule. After a manual change none is active, and Home Assistant shows "none". Choosing "none" keeps the target as it is now, as a manual change.

When a manual change ends (at the next block, or once it is changed) has no place in the standard. It stays the framework's setting.

Matter gives the limits of 5 to 25 °C that the framework has, passes each change on, and returns the framework's answer. A valid change counts as done once the framework has it, even if a TRV cannot be told yet.

## Readings, battery and quiet devices

- **Temperature and humidity** come from the room's measuring device. Before the first report the value is empty, which the standard allows.
- **Heating now** is shown from the room's `heating`.
- **Battery** is the framework's percentage and its low mark. A wired device shows none.
- **A quiet device** is shown as not reachable, and Home Assistant then shows its entities as unavailable (S1, `entity.py`) **[D]**. A room is not reachable only when all its devices are quiet. Otherwise one flat battery would stop the owner changing a room that still works.

`bridge_device_heard_get()` gives the time since a device was heard, and leaves the limit to its caller (`bridge/include/bridge.h:167-169`). That limit is a rule, so the framework should own it. After a restart nothing has been heard yet, and that should count as not known, not as quiet.

## Pairing

Matter normally starts over Bluetooth, to give a device its Wi-Fi. A device already on the network does not need it: the app finds it by mDNS over IPv6. Both must be in the same local network.

```mermaid
sequenceDiagram
  actor O as Owner
  participant P as Config page
  participant B as Bridge
  participant H as Home Assistant
  O->>P: Unlocks the page with the bridge's button
  O->>P: Chooses "Add an app"
  B->>P: A new setup code, for 15 minutes
  O->>H: Types or scans the code
  H->>B: Finds the bridge and proves it knows the code
  H->>B: Gives the bridge a certificate for this app
  Note over B,H: Encrypted from here on, and kept over a restart
```

- **The setup code is new each time** and random, and only the config page shows it. It works for one app and at most 15 minutes. The page is not encrypted, so someone already on the home network could read it in that time.
- **Adding another app** works from the first app's own "share" as well. The bridge takes five.
- **Removing an app** works from that app. The config page can also remove one, for an app that is lost.
- **No standard code is used in a real bridge.** The public test code is for tests on a computer only.

**The bridge will not be certified.** It uses the public test certificates, and each app treats that in its own way:

| App | What the owner sees |
| :--- | :--- |
| Home Assistant | Pairing fails until the Matter Server app's option for test certificates (`enable_test_net_dcl`) is turned on. It is off by default (S4) **[D]** |
| Apple Home | Asks whether to add an "uncertified" accessory (S2) **[D]** |
| Google Home | Asks the same (S2). Tasmota's guide says the vendor and product must first be registered in Google's developer console (S5) **[D]**. The two differ, so it has to be tried |
| Alexa | No special step (S2) **[D]** |
| SmartThings | Reports differ. To be tried |

## What stays on the config page

- Rooms, which device is in which, the measuring device, each room's controller, and all boiler settings.
- The time zone.
- New: "Add an app", and the list of apps with a way to remove one.
- Schedules for hot water, and in my view a Schedule tab for rooms too ("Weekly schedules").

Pairing a TRV stays with the bridge's button, and firmware updates with the update tool. Matter 1.7 is a draft and nothing here depends on it.

## Weekly schedules

### Who can write them today

| App | Can it edit a thermostat's Matter schedule? |
| :--- | :--- |
| Home Assistant, Matter Server app 9.4.0 | **Yes, since 17 December 2026.** Its web page has a Thermostat panel that makes, edits, removes and activates schedules (S4) **[D]** |
| Home Assistant's climate entity | No (S1) **[D]** |
| SmartThings | No. Its thermostat driver does not mention them (S6) **[D]** |
| Google Home, Alexa | Their public pages list thermostats and do not mention it **[I]** |
| Apple Home | Apple's programming interface has the calls. I found no sign that the Home app uses them **[I]** |

The Home Assistant page is a technical one, opened from the Matter Server app and not from the room. The Alexa, Apple and SmartThings pages could only be read through a search engine, so those answers are weaker, apart from the SmartThings driver, which was read.

Few devices have been tried with it. One public report, on an IKEA TRV, had the schedule stored and then not run (S7) **[D]**.

### Fitting the two kinds of schedule together

| Matter | The bridge | Solution |
| :--- | :--- | :--- |
| A list of changes, each with its days, time and target | Day programs that cover the week, each starting at midnight | Matter turns one into the other. Midnight gets the last target of the day before |
| Days start at Sunday | Days start at Monday | Shift the days |
| Off is a mode on a change | Off is the target 0 | Translate |
| Several schedules to choose from | One for each room | `NumberOfSchedules` is 1 |
| Its own limits | 12 blocks a day, 84 a week | Give those as Matter's limits. The added midnight block counts too, so the framework may refuse a very full day |
| A change can point to a preset | Targets only | Refuse those |
| A schedule needs at least one change (S3) | A room may have none | Show an empty list |
| The active schedule cannot be removed | It can be cleared at any time | Works from Matter after a manual change, and at any time on the config page |
| Written in one step, with an answer | Saved a moment later, or `BRIDGE_BUSY` | Answer once the framework says it is saved |

Reading back gives the same week, though perhaps with days grouped differently than they were written.

### Recommendation

**Build it, as the last step.** It costs about 1 KB of memory and 6 to 8 KB of flash (estimates), and there is one real user of it today. Nothing else depends on it, so it can be dropped without loss if the memory runs short, with the owner's yes.

**It does not replace a Schedule tab on the config page.** That tab would work with any app, needs no Home Assistant, and also covers hot water. `config-page.md` (Q1) already recommends the page first. If only one is built, build the tab.

## How it is built

```mermaid
flowchart LR
  APP["Apps"] <-->|IPv6| MA["Matter<br>matter/"]
  MA -->|read, command, schedules| BR["bridge.h"]
  MA -->|version, serial| BM["bridge_manage.h"]
  MA -->|network, time, random, storage| PO["A small port<br>for each board"]
```

- **An own small stack in C.** The official one is too big. For comparison, rs-matter, a small one in Rust, gives 600 to 650 KB of flash and about 80 KB of memory for its smallest build (S8) **[D]**.
- **A folder of its own,** `matter/`, that knows no board and no operating system. `MATTER=1` chooses it, and the default stays off. It is refused together with `HOMEKIT=1` or a server, and it needs `BRIDGE_SEND=1` to change anything.
- **No new task.** It runs in the network task, through the same hooks as HomeKit (`src/local_protocol.h`). That is the framework's own task, so nothing has to be handed over.
- **Known code for the cryptography,** mbedTLS, which is already in the image. Only the protocols around it are new.

**The radio.** One step of the cryptography takes up to 366 ms on the bridge (`design.md:573-575`) **[V]**. The radio task has the higher priority and is not held up. The framework shares the network task and does wait, so Matter does one step at a time and lets the rest run between them. A new connection takes about 1.5 to 2 seconds of work **[I]**. After a power cut, 15 of them take about half a minute, one after another.

**Left out on purpose:** group messages (one command to many devices at once), which the standard asks of thermostats and plugs. They would cost about 8 to 10 KB of flash and 1 KB of memory (estimates). Apps that command one room at a time do not need them **[I]**. Also left out are updates over Matter and faster reconnection.

## What Matter asks of the framework

None of these exists in `bridge.h`. Each is for the owner to decide.

| | What | Why |
| :--- | :--- | :--- |
| A | **A place for larger records,** in unused external flash | Five apps need about 6.5 KB. The present storage holds 3,680 bytes in all (`bridge/storage/kvs.h:58`). It is a new area that the firmware writes, so it needs the safety review |
| B | **A place on the config page** for a protocol to show its code and its apps | The page is the framework's, and should not know of Matter |
| C | **"Is this device quiet?"** and the same for a room | So that the limit is decided once, for every protocol |
| D | **Hot water's target,** optional | Only if hot water should be more than a switch |

## Budget

### What is free

Images linked with Ubuntu's `arm-none-eabi-gcc` 13.2.1, not the bench toolchain.

| Image, all at `1ac3385` | Flash | Fixed memory |
| :--- | ---: | ---: |
| `SERVER_MODE=none` | 242,852 | 109,916 |
| The same, with `BRIDGE_SEND=1` and an update key | 243,996 | 109,924 |
| That, with HomeKit | 399,072 | 122,872 |
| That, with Matter's cryptography instead | 260,508 | 110,052 |
| That, with IPv6 and multicast | 275,132 | 112,620 |

All **[V build]**. The last two are trials that were not kept.

- **Flash:** 214,756 bytes (210 KB) free.
- **Fixed memory:** 17,052 bytes free. It looks like 21 KB, but 4 KB of that is kept for the main stack.
- **The 32 KB heap:** about 20,450 bytes are free at rest. This is worked out from the task stacks and locks in the code, not read on a bridge **[I]**. An older bench figure of 20,800 agrees (`build.md:169`).
- **What must stay in the heap:** 3.5 KB for the cryptography at its highest, measured in an emulator **[V host]**, 1 KB for an update, and 2 KB to spare. So about 14 KB can be given back.

**Together about 31 KB of memory is there for Matter.** To give the heap back, `HEAP_BORROW_KEEP` (`src/heap_borrow.h:21`), which was set for HomeKit and TLS, has to be lower in this image.

### Memory, for full features

The standard's least is five apps, each with three connections and three subscriptions (S3) **[D]**.

| Part | Bytes | |
| :--- | ---: | :--- |
| IPv6 and multicast | 2,568 | Measured |
| Being found (mDNS) | 300 | Estimate |
| 15 connections and one for pairing, about 120 each | 1,920 | Estimate |
| Unencrypted start of a connection | 100 | Estimate |
| 8 exchanges under way | 320 | Estimate |
| 3 message buffers of 1,280 | 3,840 | Estimate |
| 15 subscriptions, about 96 each | 1,440 | Estimate |
| Long reads under way | 300 | Estimate |
| 5 apps, the part kept in memory | 720 | Estimate |
| Who may do what, 240 for each app | 1,200 | Estimate |
| One pairing or connection being made | 1,800 | Estimate |
| What has changed, and for whom | 600 | Estimate |
| Table of endpoints | 440 | Estimate |
| Events | 512 | Estimate |
| Schedules | 970 | Estimate |
| Timers, setup code, undoing a failed pairing | 420 | Estimate |
| **Total** | **17,450** | |
| **With half as much again on every estimate** | **24,891** | |

### Flash, for full features

| Part | KB | |
| :--- | ---: | :--- |
| Cryptography | 16.5 | Measured |
| IPv6 and multicast | 14.6 | Measured |
| mDNS | 6 | Estimate |
| Messages, connections, encoding | 11 | Estimate |
| Pairing, certificates, proving what it is | 19 | Estimate |
| Reading, writing, subscribing, commands | 18 | Estimate |
| The bridge's own settings (endpoint 0) | 14 | Estimate |
| Rooms, presets, schedules | 12 | Estimate |
| Sensors, battery, hot water, names | 8 | Estimate |
| Storage, tables, test certificates | 11.5 | Estimate |
| **Total** | **130.6** | |
| **With half as much again on every estimate** | **180.4** | |

Flash is comfortable. **Memory is the risk.** It does not fit in the fixed memory alone, so it depends on giving heap back.

## Steps

Each step ends with its tests passing and new sizes in this file.

| | What is built | How it is tested |
| :--- | :--- | :--- |
| M1 | IPv6, pairing and encrypted connections only, for one app | On a computer, against Home Assistant's Matter server and the official test tool, and measured in the bridge's image. **Then stop, and show the owner the numbers** |
| M2 | Rooms: read, change, subscribe, and endpoints that are never reused | The same, with a pretend home. Rooms made, renamed and removed while an app watches |
| M3 | Devices, battery, quiet devices, hot water | The same |
| M4 | Five apps, 15 connections and subscriptions, kept over a restart | Five controllers at once, and a restart in the middle of a write |
| M5 | "Add an app" and the list of apps on the config page | In a browser on a computer |
| M6 | Schedules | From the Matter Server app's page. The translation is also tested with random weeks, both ways |
| M7 | Security review and random bad messages | A separate reviewer, before anything is flashed |
| M8 | A first run on a bridge | After the safety review, on channel 16 only |

**M1 passes if,** with full features added up again from what was measured, 4 KB of fixed memory, 2 KB of heap and 20 KB of flash stay free. If not, work stops, and the owner chooses fewer features or the ESP32-S3.

**What needs no hardware:** all of M1 to M7, as the stack runs on a computer, and the sizes come from linking. **What only a bridge can show:** the radio's timing beside the cryptography, multicast on the real Ethernet chip, and the lowest free heap and stack.

## If it moves to the ESP32-S3

The same `matter/` folder would run there, with another port, so M1 is not wasted. The official stack is the other choice:

- esp-matter `release/v1.6` is the newest that recommends ESP-IDF 5.5. `release/v1.6.1` recommends 6.0 (S9) **[D]**. The board uses 5.5.7.
- **It cannot do schedules yet.** Issue 923, from 2024, was about the older weekly commands and is closed. Issue 1929 is the one that matters and is still open: reading gives an empty list, and writing gives "not implemented". A fix is under review (S9) **[D]**. The official project has had schedules since October 2026 (S10) **[D]**.
- Matter runs on the first core, as the radio has the second (`esp32-radio.md`). Changes would then be handed to the framework's task through a queue.

## Questions for the owner

| | Question | Recommendation |
| :--- | :--- | :--- |
| Q1 | Start M1? | Yes. It answers whether the rest fits |
| Q2 | Should the framework get A, B and C? | Yes to all three. M1 needs none of them, so they can wait for its result |
| Q3 | Is hot water as a switch enough? | Yes, for now |
| Q4 | Are Matter schedules built? | Yes, last, and a Schedule tab on the config page as well |
| Q5 | Is it fine to leave out group messages? | Yes. The bridge is not certified either way |

## Sources

| | What | Version read |
| :--- | :--- | :--- |
| S1 | [Home Assistant's Matter integration](https://github.com/home-assistant/core/tree/dev/homeassistant/components/matter) | `fbfbe487` |
| S2 | [matter.js, overview of the apps](https://github.com/matter-js/matter.js/blob/main/docs/ECOSYSTEMS.md) | 24 December 2026 |
| S3 | [The standard's data model, 1.6.1](https://github.com/project-chip/connectedhomeip/tree/master/data_model/1.6.1): `Thermostat.xml` (cluster and device type), `BasicInformationCluster.xml`, `OperationalCredentialCluster.xml` | `5a205d1e` |
| S4 | [Matter server](https://github.com/matter-js/matterjs-server) 1.6.2, `CHANGELOG.md:23` and `README.md`, and its [Home Assistant app](https://github.com/home-assistant/addons/tree/master/matter_server) 9.4.0, which contains it | `9df552b1` |
| S5 | [Tasmota on Matter](https://github.com/tasmota/docs/blob/development/docs/Matter.md) | 24 December 2026 |
| S6 | [SmartThings drivers](https://github.com/SmartThingsCommunity/SmartThingsEdgeDrivers), `matter-thermostat` | 22 December 2026 |
| S7 | A public gist by MaxRink on the IKEA LILJEBAGGE TRV | 5 and 6 December 2026 |
| S8 | [rs-matter](https://github.com/project-chip/rs-matter), `README.md:77-78` | 24 December 2026 |
| S9 | [esp-matter](https://github.com/espressif/esp-matter), its release branches' `README.md`, issues [923](https://github.com/espressif/esp-matter/issues/923) and [1929](https://github.com/espressif/esp-matter/issues/1929) | `8d5d1267` |
| S10 | [connectedhomeip, change 73700](https://github.com/project-chip/connectedhomeip/pull/73700) | Merged 16 October 2026 |
