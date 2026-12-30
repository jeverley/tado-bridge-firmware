# Schedules with no server

Design, 2026-12-22. Its first step, H7a, is built and tested on the host only: the bridge runs each zone's week. A week is entered on the config page, on the zone's card ([`schedule-page.md`](schedule-page.md)). Entering one from Home Assistant is H7c. The devices' copy (H7b) is not built. It is for `SERVER_MODE=none` alone: with tado or tanoclo the server owns the week.

Marks as in the other notes: **[D]** documented in a reference repository, **[I]** our own inference or choice. `:nnn` is a line of `freedo/docs/PROTOCOL.md`. Nothing here has been tried on a device by us.

## In short

- The bridge keeps a week for each zone and runs it: at a block change it writes the zone's new scheduled target to the zone's owner, as tado's cloud does.
- Where it can, it also gives the devices a copy, which they run alone when the bridge is gone.
- These are two steps. The first changes no device's document and works in every home, one with a wireless receiver too.
- A manual change is never overwritten by the week. When it ends is a setting on top.

```mermaid
flowchart LR
  subgraph above["Above the framework"]
    L["Local protocol"]
    R["Rule: when a manual change ends"]
  end
  subgraph fw["Bridge framework"]
    W[("Each zone's week")]
    E["What should the zone be on now?"]
    S["Week as the devices read it"]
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
| Always turn offline schedules on (`02b3` = 1) | A second step, only where the bridge can write the devices' documents | A new document empties the device's store first, so everything in it must be known, and it homes a valve's motor. In a home with a wireless receiver the bridge refuses to write documents at all (`coordinator.md`, "Zones and devices") |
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

The framework has two parts, and no opinion:

- `resume(zone)` ends the manual change, `6240`=0 in the message above;
- it tells the layer above when a zone's block changes.

On top, one setting for each zone: **until the next block**, **for a duration**, or **indefinitely**. One change can have an end of its own. With the first, the block change and the end of the manual change are one message. It runs in the bridge, so it works without Home Assistant. Its limits **[I]**: a block change that passes while the bridge is off does not end a manual change. The timer for a duration, and what comes after one, is in [`integration-api.md`](integration-api.md), "The timer". Midnight is no block change when the day starts with the target the evening ended on.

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

A local protocol gives these commands through `bridge/include/bridge.h`. HomeKit gives only "Resume a zone", as Auto; nothing sets a week yet.

A program such as a Home Assistant integration gives them over the API ([`integration-api.md`](integration-api.md), "A week"). It replaced a draft that sent them over HomeKit ([`companion.md`](companion.md)).

## Steps

| Step | Content | Exit |
| :--- | :--- | :--- |
| H7a, **built** | The week, its record, the time zone, the engine, `resume`, the rule for manual changes | Host tests; later a spare valve follows a week on channel 16 |
| H7b | The devices' copy | Host tests; later the week runs with the bridge off |
| H7c, replaced 2026-12-30 by the API (`integration-api.md`) | Setting a week from another program: built. An integration for Home Assistant: not begun | A week set from the integration |

Hot water runs in H7a wherever the bridge can already command it; the wireless receiver waits for H8.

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

**Proposed, not decided** (2026-12-29): no zone gets a schedule by itself. The page offers one when it shows a new zone ([`pairing-journey.md`](pairing-journey.md), "Schedules").
