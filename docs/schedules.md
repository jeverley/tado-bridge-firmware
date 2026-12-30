# Schedules with no server

Design, 2026-12-22. Its first step, H7a, is built and tested on the host only: the bridge runs each zone's week. A week is entered on the config page, on the zone's card ("On the config page"), over the API ([`integration-api.md`](integration-api.md), "A week") or from a Matter app ([`matter.md`](matter.md), "Weekly schedules"). The devices' copy (H7b) is not built. It is for `SERVER_MODE=none` alone: with tado or tanoclo the server owns the week.

Marks as in the other notes: **[D]** documented in a reference repository, **[I]** our own inference or choice. `:nnn` is a line of `freedo/docs/PROTOCOL.md`. Nothing here has been tried on a device by us.

## In short

- The bridge keeps a week for each zone and runs it: at a block change it writes the zone's new scheduled target to the zone's owner, as tado's cloud does.
- Where it can, it also gives the devices a copy, which they run alone when the bridge is gone.
- These are two steps. The first changes no device's document and works in every home, one with a wireless receiver too.
- A manual change is never overwritten by the week. When it ends is a setting of the zone, or of the change itself.

```mermaid
flowchart LR
  L["Config page, API, Matter, HomeKit"]
  subgraph fw["Bridge framework"]
    W[("Each zone's week")]
    E["What should the zone be on now?"]
    S["Week as the devices read it<br/>(H7b, not built)"]
    R["Rule and timer:<br/>when a manual change ends"]
  end
  C["Clock and time zone"] --> E
  L -- "set, read, clear a week" --> W
  L -- "resume" --> E
  R -- "resume" --> E
  W --> E
  W --> S
  C --> S
  E -- "scheduled target, z/s?id=N" --> O["Zone's owner"]
  O -- "passes it on" --> M["Other devices of the zone"]
  S -- "copy, when they ask" --> O
  S -- "copy, when they ask" --> M
```

## What the recheck changed

| Earlier plan | Now | Why |
| :--- | :--- | :--- |
| Always turn offline schedules on (`02b3` = 1) | A second step, only where the bridge can write the devices' documents | A new document empties the device's store first, so everything in it must be known, and it homes a valve's motor. |
| The time zone goes to the devices as `02b2`, written to every valve at each clock change | The devices get `02b2` = 0 and a week already in UTC. A clock change is then only a new week to fetch | No new documents and no motor homing twice a year **[I]** |
| One record pair of 6 KB for all zones | A pair for each zone | 6 KB does not fit a 4 KB sector, and an edit then writes only its own zone |
| A stored week stops when it is deleted | The bridge must serve an empty week once | A 2.03, which it answers today, makes the device keep the old week and run it when the bridge is gone (`:582-585`) **[D]** |
| Nothing brings a zone back to its week | A `resume` command | Every command sent today is a manual change, which hides the week until something ends it |

## What the week does to a zone

A zone's state has two parts (`:191-260`) **[D]**: the scheduled target (`61e0` on or off, `6200` the temperature) and, over it, the manual change (`6240`, `6260`, `6280`). The week writes the first part only.

One rule covers everything: **each second, compare what the week says now with the scheduled part the owner holds, and write if they differ.** So:

- a block change, an edit of the week, a clock change and a block missed while the bridge was off are the same case;
- nothing is written to flash at a block change;
- no time, no time zone, no week or an unknown zone state means nothing is sent;
- a zone that keeps answering with another value is written again after 10 minutes, not in a loop.

The message is the cloud's own at a block change, captured on 2026-12-03 (`:267-271`) **[D]**: `PUT z/s?id=<N>` to the owner with `6160`=1, `61e0`, `6200`, `6240` and `62e0`, and no `6440`. The owner passes it on. A manual change is restated in it as it stands. Resending is that of the commands (`coordinator.md`, "Following the state and getting a command through").

A block turned off sends `61e0`=0. The device then uses 5 °C for a zone (`:534-539`) **[D]**.

## Manual changes

A dial always sends the same manual change, and the devices do not know when it should end: that was a room setting in tado's cloud (`:309-325`) **[D]**. So it needs something in the bridge. A timer from tado's app, or "until the next block", is sent as another kind, `6240`=3, but with no end either (`:277-302`) **[D]**.

The framework decides (fork owner, 2026-12-30; until then it was left to the layer above). `resume(zone)` ends a manual change, `6240`=0 in the message above. When that happens by itself is one setting for each zone: **until the next block**, **for a duration**, or **indefinitely**. One change can have an end of its own. With the first, the block change and the end of the manual change are one message. It runs in the bridge, so it works without Home Assistant. Its limits **[I]**: a block change that passes while the bridge is off does not end a manual change. The timer for a duration, and what comes after one, is in [`integration-api.md`](integration-api.md), "The timer". Midnight is no block change when the day starts with the target the evening ended on.

A block that is to end a manual change waits while a command to the zone has no answer, or was given up and the device has not said yet what it is on. A newer manual change drops it. `due` in `bridge_schedule_now_get()` says that a block waits (2026-12-26), until the device has it. The end of a duration is owed to the device in the same way. A device that was out of reach is asked every hour, so the block can be that late **[V host]**.

A protocol's "follow the schedule", such as a thermostat's Auto, is `resume`. Off, on and a new target are manual changes.

## The devices' own copy

From freedo's reading of the firmware (`:532-590`) **[D]**: a device with `02b3`=1 asks for `h/<home>/z/<N>/sched` when it starts and every 24 hours, keeps the week, and runs it after 25 minutes without the bridge's answers. An empty `POST d/sched` makes it ask at once.

- The bridge makes the document from the stored week each time, 128 bytes at a time, with a tag to tell whether it changed. Days that are the same are sent once.
- After an edit or a clock change each device of the zone gets the `POST`.
- `02b3`=1 and `02b2`=0 go into the documents the bridge already makes for zones set up here. A device that kept tado's document needs a new one: a command of its own, refused under the rules zone edits have, one valve a minute.
- Hot water never gets a copy: devices run the week for heating zones only (`6020`=1).
- While the bridge is off, a clock change is missed until it is back: the devices are an hour out.

The copy and the bridge follow the same week, so if a device ever ran its copy while the bridge is there, both would say the same.

**How sure this is**

| Point | Evidence |
| :--- | :--- |
| The bridge runs the week with `6200` | Captured from the cloud, and in use in a home on freedo **[D]** |
| Devices fetch a week, and accept the `POST` | Seen on a wireless sensor (`:2704-2706`); freedo's README says an edit reaches the valves in one home **[D]** |
| Different days in one document | Not seen on the air by anyone **[D]** |
| Running alone after 25 minutes | Read from the firmware, never tested **[D]** |
| What a device alone does with a manual change | Not known. Most likely it stands, as the week writes only the scheduled part **[I]** |
| Offset 0 with a week in UTC | Follows from the above, never tried **[I]** |

tanoclo does this differently: it writes each day into the valve's document as a list of seconds and tenths of a degree (`tanoclo/ws-server/lib/commands/schedule.js`). That disagrees with freedo's reading of what the valve stores, so it is not followed.

## The time zone

One setting for the home: the rule for local and summer time in the POSIX form, for example `GMT0BST,M3.5.0/1,M10.5.0`. A local protocol can take it from the owner's system. A week is refused until it is set, so that no home heats an hour out without anyone noticing.

Blocks are kept in local time. On the night of a clock change a block in the hour that is skipped starts when the hour ends, and one in the hour that comes twice starts once, at the first.

## On the config page

Each zone's card under Zones has its schedule, and the hot water has a card after them ([`config-page.md`](config-page.md)). A week is entered as in the tado app (help 3387209) **[D]**. The page sends nothing to a device: it saves the week, and the bridge follows it. Tried in a browser on a computer over the real framework, with a safety review on 2026-12-25 **[V host]**.

### What the owner sees

**The cards.** Each shows what applies now, and offers what makes sense then:

| The zone | The card says | Offers |
| :--- | :--- | :--- |
| Has no schedule | "No schedule. The current setting is kept." | Add a schedule |
| Follows it | "On schedule: 21 °C." | Edit schedule |
| Was changed by hand | "Manual: 19 °C. Scheduled: 21 °C." | Resume schedule, Edit schedule |
| Has not told its state yet | "Waiting for data from its devices." | Edit schedule |

The hot water comes last, and only if a device switches it. With "No hot water tank" or "No hot water control" there is no card. Its "Resume schedule" is the only one there is: Apple Home shows it as a switch, which has no such button, and in Matter it is a water heater ([`matter.md`](matter.md)).

**One week.** It opens in place of the list of zones, and Save and Cancel lead back to its card:

| Part | How |
| :--- | :--- |
| Days | A choice of three: every day, Monday to Friday with Saturday and Sunday, or each day |
| Changes in a day | A time, and one list with off and the temperatures in steps of 0.5 °C, so that a change fits one line on a phone. The first is at 00:00 and stays there, as in the tado app **[D]**. 12 at most |
| When a manual change ends | At the next scheduled time, after a duration from 15 minutes to 24 hours, or not by itself |
| Copy | To other zones, ticked in a list. One Save then covers them all. It replaces the week they have, as in the tado app **[D]**, and leaves alone when their manual changes end. Not to or from the hot water |
| Save, Cancel, Delete | Nothing counts before Save. Delete asks first, and the zone stays as it is set then |

- **A new schedule starts with a proposal,** 20 °C from 07:00 and 18 °C from 22:00 on every day, and on from 07:00 to 22:00 for the hot water (fork owner, 2026-12-30). It is only a start to edit. The values are in `bridge/config/defaults.json`, in the API's form of a schedule, and the build puts them in the page (fork owner, 2026-12-30). The heating's is what tado gives a new room, by its engineering blog ("How tado° starts heating hundreds of thousands of homes at 7:00", part 1) **[D]**. That was read in the excerpts of a search only, is about five years old, and does not say what tado gives the hot water. That tado has the same hours there is the fork owner's recollection. A post of 2016 on tado's API shows a hot water schedule with them, by the excerpts of a search, but it may be its writer's own ("The Tado API", blog.scphillips.com) **[I]**. tanoclo starts with 20 °C and 50 °C all day (`tanoclo/ws-server/api/routes/zones/schedule.js:88-108`, version `345347a`) **[D]**.
- **Fewer kinds of days:** going from each day to every day takes Monday's for all, and the page says so before it does it.
- **An edit is not lost if the page locks** after 10 minutes. It is kept in that browser tab and is there again after the next unlock. Done or Cancel drops it.

**When a manual change ends** goes for the button on a thermostat, a TRV's wheel and the apps alike. It is one menu with the tado app's three choices (fork owner, 2026-12-30). A zone that is turned off by hand comes on again after a duration too, which the page says beside the menu. A single change can last differently ([`integration-api.md`](integration-api.md), "Step 4: targets and modes").

### A new zone

A tado account comes with a default schedule already set up (tado help 3387209) **[D]**. Here a new zone has none until the owner saves one, and it keeps what is set on the thermostat or in an app.

**Agreed** (fork owner, 2026-12-29): that stays so, and the page offers a schedule when it shows a new zone. A default schedule was proposed the same day and is dropped by this: it would end a target that somebody set from a Matter app at the next block. Reasons and wording: [`pairing-journey.md`](pairing-journey.md), "Schedules".

### Setting the time zone

Without one the bridge refuses a schedule, so that no home heats an hour out. So "Add a schedule" first asks for it and offers the browser's own. It can be set and changed under Bridge.

- **The browser works out the rule.** The bridge needs the form `GMT0BST,M3.5.0/1,M10.5.0`. The page finds when the clock changes in the next six years and makes the rule from that. Tried for the 418 places that a browser on a computer knows, by the bridge's own code against the time zone database: none gave a wrong time, and 7 gave no rule **[V host]**. The seven are Cairo, Gaza, Godthab, Hebron, Jerusalem, Santiago and Scoresbysund.
- **For those,** or for a bridge in another place, the page has a field to type the rule in.
- **The bridge's own time shows under Bridge,** such as "Friday 14:05", with a button to change the time zone. That is the easiest check that it is right. While the bridge does not know the time, the top of Zones says that schedules are paused.

### Hot water on the page

- **On or off** is all that a relay can do, so the page shows no temperature. The stored form needs one, and the bridge puts in 55 °C, as in freedo's captures (`PROTOCOL.md:208`) **[D]**.
- **With an OpenTherm boiler** that switches the hot water, the list has temperatures from 30 to 65 °C, or to the boiler's own limit. The hot water's answer has them as `max`, in 0.01 °C, and `tank`.
- **Off with nothing that turns it on again,** its card says that a tank should be heated above 55 °C once a week, and that the bridge does not do so by itself (fork owner, 2026-12-30). So does the editor for a week that never turns it on. It says "a tank" as only OpenTherm tells whether there is one. Why: [`coordinator.md`](coordinator.md), "Hot water and legionella".
- **Below 55 °C with a tank,** the page says that legionella can survive in it. It says so only for a boiler that reports a tank (`046c`), and Save works all the same.
- **A receiver was never tried.** The message is the same as for a wall thermostat, which is what freedo and tanoclo do **[D]**. Whether a receiver follows it has to be seen on hardware ("Steps").

### The page's requests

They are those of the API, with the page's own key ([`integration-api.md`](integration-api.md), "Requests" and "A week"). How it stands with each zone comes with the zone: `schedule`, `follows`, `scheduled` and `ends`.

- **A week goes as a whole.** Day by day, a lost connection could leave half of it.
- **A save is checked.** The flash is written a moment later, so the page reads the week again before it says "Saved".
- **Copying** is one `PUT` for each zone chosen, one after the other. If one fails, the page names it and stops there. Save then goes on with that zone.

```mermaid
sequenceDiagram
  participant P as Page
  participant B as Bridge
  participant D as Zone's device
  P->>B: PUT /api/v1/zones/3/schedule, with its week
  B-->>P: 204
  P->>B: GET /api/v1/zones/3/schedule
  B-->>P: 503, busy, then the week
  Note over P: Saved
  Note over B,D: Later, at each change in the week
  B->>D: The new scheduled target
  D-->>B: Its answer
```

### Left out of the page

- **Home and away, starting early, several schedules for one zone.** The tado app has these. The bridge does not know who is at home, and has no such functions. Home and away is agreed for later ([`integration-api.md`](integration-api.md), "Home and away").
- **A copy of the week on the devices,** for when the bridge is off. That is a step of its own ("Steps", H7b).

## Limits, storage and cost

- 7 days for each zone, 1 to 12 blocks a day, the first at 00:00. Heating zones 5 to 25 °C, hot water 30 to 65 °C, or to the boiler's own limit if that is lower ([`boiler-connection.md`](boiler-connection.md)), or off. The document is then at most 945 bytes and a day 132, of the 1817 and 255 the device takes (`:548-558`).
- 3 bytes a block, at most 284 bytes a zone with the header and the checksum. 16 zones and the hot water, each with its own two 4 KB sectors: 136 KB from `0x110000`, which no firmware has used on the bench unit. It is a new writable area, which only an image with no server can select. A write goes to the older of the two sectors and is read back, so a power cut leaves the week before.
- Written only when a week or its rule for manual changes really changes. A rule that is a duration takes two bytes more. The time zone goes into the framework's store. A local protocol's own reset leaves them, a factory reset clears both.
- 1.2 KB of RAM and 6 KB of code. The image with no server then has 7.0 KB above its reserve.

**Reading the flash.** The flash shares its bus with the radio, and a frame must be acknowledged within microseconds, so the radio task alone drives it. Any other task asks. The net task posts one read or write (`bridge/storage/schedule_store.h`), the radio task does it at its next quiet moment, and the net task finds the result at a later pass of its loop. That takes up to 100 ms, and about 2 s more while a device is being reached **[I]**. Nothing waits for it:

- between two blocks each zone's target is in RAM. Its week is read when a block ends, and each half hour, as the clock may change then;
- a caller that reads a week gets "busy" until it is there, and asks again;
- a read or a write that failed is tried again after a minute.

## Commands

| Command | Refused when |
| :--- | :--- |
| Set a zone's week | No such zone, a limit broken, no time zone, or the flash is busy. If the write fails the week before stays, and reading it says so |
| Read or clear a zone's week | No such zone or no week. Busy until it is read |
| Read or choose when a manual change ends | No such zone or no week. Busy until the record was read after a start |
| Resume a zone | No such zone or no week, or an image built with `BRIDGE_SEND=0` |
| Read or set the time zone | None is set, or not a valid rule |
| Give the devices their copy, or stop it | As a zone edit |

A local protocol reaches all but the last through the framework's interface (`bridge/include/bridge.h`), resume as the command `BRIDGE_COMMAND_RESUME`. It is told when a week, its rule for manual changes or the time zone changed.

The config page, the API and Matter set weeks. HomeKit gives only "Resume a zone", as Auto.

A program such as a Home Assistant integration gives them over the API ([`integration-api.md`](integration-api.md), "A week"). It replaced a draft that sent them over HomeKit ([`companion.md`](companion.md)).

## Steps

| Step | Content | Exit |
| :--- | :--- | :--- |
| H7a, **built** | The week, its record, the time zone, the engine, `resume`, the rule for manual changes | Host tests; later a spare valve follows a week on channel 16 |
| H7b | The devices' copy | Host tests; later the week runs with the bridge off |
| H7c, replaced 2026-12-30 by the API (`integration-api.md`) | Setting a week from another program: built. An integration for Home Assistant: not begun | A week set from the integration |

Hot water runs in H7a. With a wireless receiver it is built too, but no capture shows that one takes it ([`coordinator.md`](coordinator.md), "The wireless receiver"), so see that on hardware before relying on it.

**Host tests:** each day and minute of a week, both clock changes in both hemispheres, a restart in the middle of a block, a manual change across a block change under both rules, an owner that never answers, the served document read back and compared with freedo's encoder, a UTC week that crosses midnight and Sunday, an empty week after a delete, a power cut at each step of a write.

H7a's are in `tests/host/test_schedule.c`; local time is checked against the C library's for ten places. An owner that gave no answer is read again within the hour, and only then told the block it missed.

The new record, its flash area and the new messages need a `fw-reviewer` verdict before they are flashed.

## Decisions

The fork owner took all three as proposed (2026-12-22).

| # | Question | Decided |
| :--- | :--- | :--- |
| S1 | When does a manual change end, if nothing is chosen? | At the next block, as freedo has it. The other choice is one setting away |
| S2 | Devices' copy: a step of its own? | Yes, after the bridge runs the week |
| S3 | A week in UTC for the devices, or the offset in their documents? | UTC |

**On the page** (fork owner, 2026-12-25): the days are grouped in three ways as in the tado app, and a new schedule starts with a proposal (20 °C from 07:00 and 18 °C from 22:00 since 2026-12-30), which counts only once it is saved.

**No zone gets a schedule by itself** (fork owner, 2026-12-29). The page offers one when it shows a new zone ([`pairing-journey.md`](pairing-journey.md), "Schedules").
