# The Schedules tab

Design, 2026-12-25. **Built,** and tried in a browser on a computer over the real framework, not on hardware. A tab of the [config page](config-page.md) on which the owner gives each room and the hot water a weekly schedule. The bridge keeps and runs it ([`schedules.md`](schedules.md)). It is for images with no server alone.

**Marks:** **[D]** what the tado app does by tado's help pages (by article number), or what this framework does; **[I]** our own choice or inference, **[V host]** tried on a computer.

## In short

- One tab, with a card for each room and one for the hot water. "Edit" opens its week.
- A week is entered as in the tado app: the same every day, Monday to Friday with Saturday and Sunday apart, or each day by itself (help 3387209) **[D]**.
- The hot water is only on or off, unless a boiler with OpenTherm switches it.
- The first time, the page asks for the time zone, which the browser already knows.
- Nothing is sent to a device by the page. It saves the week, and the bridge follows it as it does today.

## What the owner sees

**The list.** Each card shows what applies now, and offers what makes sense then:

| The room | The card says | Offers |
| :--- | :--- | :--- |
| Has no schedule | "No schedule. The current setting is kept." | Add a schedule |
| Follows it | "On schedule: 21 °C." | Edit |
| Was changed by hand | "Manual: 19 °C. Scheduled: 21 °C." | Resume schedule, Edit |
| Has not told its state yet | "Waiting for data from its devices." | Edit |

The hot water comes last, and only if a device switches it. With "No hot water tank" or "No hot water control" there is no card. Its "Resume schedule" is the only one there is: Apple Home and Matter show it as a switch, which has no such button.

**One week.** It opens in place of the list:

| Part | How |
| :--- | :--- |
| Days | A choice of three: every day, Monday to Friday with Saturday and Sunday, or each day |
| Changes in a day | A time, and one list with off and the temperatures in steps of 0.5 °C, so that a change fits one line on a phone. The first is at 00:00 and stays there, as in the tado app **[D]**. 12 at most |
| When a manual change ends | At the next scheduled time, or not until someone changes it |
| Copy | To other rooms, ticked in a list. One Save then covers them all. It replaces the week they have, as in the tado app **[D]**, and leaves alone when their manual changes end. Not to or from the hot water |
| Save, Cancel, Delete | Nothing counts before Save. Delete asks first, and the room stays as it is set then |

- **A new schedule starts with a proposal,** 20 °C from 06:30 and 17 °C from 22:30 on every day, and on from 06:00 to 07:30 for the hot water **[I]**. It is only a start to edit.
- **Fewer kinds of days:** going from each day to every day takes Monday's for all, and the page says so before it does it.
- **An edit is not lost if the page locks** after 10 minutes. It is kept in that browser tab and is there again after the next unlock. Done or Cancel drops it.

**When a manual change ends** goes for the button on a thermostat, a TRV's wheel and the apps alike. The tado app has a timer as well **[D]**. It is left out.

## A default schedule for a new room

**Proposed, not decided or built** (2026-12-29). A tado account comes with a default schedule already set up (tado help 3387209) **[D]**, and tanoclo gives each new room one, 20 °C all day (`tanoclo/ws-server/api/routes/zones/base.js:220-238`) **[D]**. tado's own default values were not found. Here a new room has none until the owner adds and saves one.

| Case | Proposed | Why |
| :--- | :--- | :--- |
| A room made on the page | It gets one at once | As with tado. It can then use away and Matter's "Schedule" preset from the start |
| A room of a tado network that the bridge took over | None. The card offers one | The bridge does not have the week that tado's cloud held, and another one would change the heating of a home in use |
| Hot water | None. The card offers one | A wrong guess leaves the home without hot water, or heats it for nothing |

- **The week** is the one the page proposes now: 20 °C from 06:30 and 17 °C from 22:30, every day.
- **The page says so** when it makes the room: "This room starts with a standard schedule. Change it here."
- **The page does it,** by saving the week right after it has made the room, with the requests there are. The framework and the stored form need not change **[I]**.
- **The time zone comes first,** as the bridge refuses a week without it (`bridge/coordinator/schedule.c:160-162`). If it is not set, the page asks for it before it makes the room.
- **If the week is refused,** the room stays without one, and its card offers it as today. The bridge refuses one while another waits to be stored (`:163-165`), so the page tries again first.
- **Delete stays.** A room can still be without a schedule.

It changes one thing decided on 2026-12-25, for new rooms only: "Nothing counts before Save" (below).

## The time zone

Without one the bridge refuses a schedule, so that no home heats an hour out. So the tab first says "Set the time zone of the bridge to use schedules" and then offers the browser's own.

- **The browser works out the rule.** The bridge needs the form `GMT0BST,M3.5.0/1,M10.5.0`. The page finds when the clock changes in the next six years and makes the rule from that. Tried for the 418 places that a browser on a computer knows, by the bridge's own code against the time zone database: none gave a wrong time, and 7 gave no rule **[V host]**. The seven are Cairo, Gaza, Godthab, Hebron, Jerusalem, Santiago and Scoresbysund.
- **For those,** or for a bridge in another place, the page has a field to type the rule in.
- **The bridge's own time shows at the top of the tab,** such as "Bridge time: Friday 14:05", with a button to change the time zone. That is the easiest check that it is right.

## The hot water

- **On or off** is all that a relay can do, so the page shows no temperature. The stored form needs one, and the page gives 55 °C, as in freedo's captures (`PROTOCOL.md:208`) **[D]**.
- **With an OpenTherm boiler** that switches the hot water, the list has temperatures from 30 to 65 °C, or to the boiler's own limit. The home's answer has them as `max`, in 0.01 °C, and `tank`.
- **Below 55 °C with a tank,** the page says that legionella can survive in it. It says so only for a boiler that reports a tank (`046c`), and Save works all the same.
- **A receiver was never tried.** The message is the same as for a wall thermostat, which is what freedo and tanoclo do **[D]**. Whether a receiver follows it has to be seen on hardware ([`schedules.md`](schedules.md), H8).

## The requests

They follow the config page's, with the same key ([`config-page.md`](config-page.md), "The requests").

| Request | Gives |
| :--- | :--- |
| `GET /api/schedules` | The time zone, the bridge's own time and how it stands with each room and the hot water |
| `GET /api/schedule/3` | `{"schedule":"7f01..."}`: the week of room 3, 0 for the hot water. Or `{"result":"busy"}` while it is read from the flash, and the page asks again |

`{"time_zone":"GMT0BST,M3.5.0/1,M10.5.0","day":4,"time":"14:05","schedules":[...]}` has the day from 0 for Monday. The rule is left out while none is set, and the day and the time while the bridge does not know them. Of each room:

| Name | Is |
| :--- | :--- |
| `room` | Its number, 0 for the hot water. That is left out until its device spoke of it |
| `schedule` | `yes`, `no`, or `busy` while the bridge still reads its flash |
| `until_changed` | A manual change stays until someone changes it |
| `says` | What the schedule says now, as the room's device has it: `on`, and `target` in 0.01 °C where it has one. Left out until the device told its state |
| `manual`, `is` | A manual change stands, and what is set now, in the same form |

| Change | With | Function |
| :--- | :--- | :--- |
| `schedule_set` | Room, week | `bridge_schedule_set()` |
| `schedule_clear` | Room | `bridge_schedule_clear()` |
| `schedule_until_changed` | Room, `yes` or `no` | `bridge_schedule_until_changed_set()` |
| `schedule_follow` | Room | `bridge_command_send()` with `BRIDGE_COMMAND_RESUME` |
| `time_zone` | The rule | `bridge_time_zone_set()` |

- **A week goes as a whole,** in the framework's own form (`BRIDGE_SCHEDULE_MAX`) as hexadecimal digits. Day by day, a lost connection could leave half of it.
- **So a change can be longer:** 559 bytes and not 95, which costs about 460 bytes of memory.
- **A save is checked.** The flash is written a moment later, so the page reads the week again before it says "Saved".
- **Copying** is one `schedule_set` for each room chosen, one after the other. If one fails, the page names it and stops there. Save then goes on with that room.

```mermaid
sequenceDiagram
  participant P as Page
  participant B as Bridge
  participant D as Room's device
  P->>B: schedule_set, room 3 and its week
  B-->>P: ok
  P->>B: GET /api/schedule/3
  B-->>P: busy, then the week
  Note over P: Saved
  Note over B,D: Later, at each change in the week
  B->>D: The new scheduled target
  D-->>B: Its answer
```

## Left out

- **Home and away, starting early, a timer, several schedules for one room.** The tado app has these. The bridge does not know who is at home, and has no such functions. Home and away is proposed as a later step ([`integration-api.md`](integration-api.md), "Home and away").
- **A copy of the week on the devices,** for when the bridge is off. That is a step of its own (`schedules.md`, H7b).
- **Turning a target or a mode.** That stays with HomeKit and Matter.

## Steps

| Step | Content | Exit |
| :--- | :--- | :--- |
| P1, built | The requests and the time zone | Host tests of each change, each refusal, the longest week, and one cut off half way. Memory measured on both boards |
| P2, built | The tab | Tried in a browser at the width of a phone, against the framework on a computer. The time zone compared with the database |

This is what first lets a schedule run, so it had a safety review, 2026-12-25, which found it safe to flash after its findings were mended. Nothing has run on hardware. The way a week is stored and what is sent do not change.

## Decided

By the fork owner, 2026-12-25, from a mock-up:

- The days are grouped in three ways as in the tado app, not ticked for each part as in freedo.
- A new schedule starts with 20 °C from 06:30 and 17 °C from 22:30. Nothing counts before Save.
