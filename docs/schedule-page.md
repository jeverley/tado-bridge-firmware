# The Schedules tab

Design, 2026-12-25. **Not built.** A tab of the [config page](config-page.md) on which the owner gives each room and the hot water a weekly schedule. The bridge can already keep and run one ([`schedules.md`](schedules.md)), but nothing can enter it yet. It is for images with no server alone.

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
| Has no schedule | "No schedule. It stays as it is set." | Add a schedule |
| Follows it | "On schedule, 21 °C now." | Edit |
| Was changed by hand | "Changed by hand. The schedule says 21 °C." | Follow the schedule again, Edit |
| Has not told its state yet | "Waiting to hear from its devices." | Edit |

The hot water comes last, and only if a device switches it. With "No hot water tank" there is no card. Its "Follow the schedule again" is the only one there is: Apple Home and Matter show it as a switch, which has no such button.

**One week.** It opens in place of the list:

| Part | How |
| :--- | :--- |
| Days | A choice of three: every day, Monday to Friday with Saturday and Sunday, or each day |
| Changes in a day | A time, and one list with off and the temperatures in steps of 0.5 °C, so that a change fits one line on a phone. The first is at 00:00 and stays there, as in the tado app **[D]**. 12 at most |
| When a manual change ends | At the next change in the schedule, or not until someone changes it |
| Copy | To other rooms, chosen from a list. It replaces what they have, as in the tado app **[D]**. Not to or from the hot water |
| Save, Cancel, Delete | Nothing counts before Save. Delete asks first, and the room stays as it is set then |

- **A new schedule starts with a proposal,** 20 °C from 06:30 and 17 °C from 22:30 on every day, and on from 06:00 to 07:30 for the hot water **[I]**. It is only a start to edit.
- **Fewer kinds of days:** going from each day to every day takes Monday's for all, and the page says so before it does it.
- **An edit is not lost if the page locks** after 10 minutes. It is kept in that browser tab and is there again after the next unlock.

**When a manual change ends** goes for the button on a thermostat, a TRV's wheel and the apps alike. The tado app has a timer as well **[D]**. It is left out.

## The time zone

Without one the bridge refuses a schedule, so that no home heats an hour out. So the tab first says "Your time zone is Europe/London. Is that where the bridge is?" and offers "Use it".

- **The browser works out the rule.** The bridge needs the form `GMT0BST,M3.5.0/1,M10.5.0`. The page finds when the clock changes in the next six years and makes the rule from that. Tried for the 400 places that a browser on a computer knows: 394 gave the same as the time zone database, 6 gave none, and none a wrong one **[V host]**. The six are Cairo, Gaza, Hebron, Jerusalem, Santiago and Scoresbysund.
- **For those six** the page has a field to type the rule in.
- **The bridge's own time shows at the top of the tab,** such as "The bridge's time is 14:05", with a button to change the time zone. That is the easiest check that it is right.

## The hot water

- **On or off** is all that a relay can do, so the page shows no temperature. The stored form needs one, and the page gives 55 °C, as in freedo's captures (`PROTOCOL.md:208`) **[D]**.
- **With an OpenTherm boiler** that switches the hot water, a temperature from 30 to 65 °C shows beside "On".
- **A receiver was never tried.** The message is the same as for a wall thermostat, which is what freedo and tanoclo do **[D]**. Whether a receiver follows it has to be seen on hardware ([`schedules.md`](schedules.md), H8).

## The requests

They follow the config page's, with the same key ([`config-page.md`](config-page.md), "The requests").

| Request | Gives |
| :--- | :--- |
| `GET /api/schedules` | The time zone's rule, the bridge's local time, and for each room and the hot water: whether it has a schedule, what that says now, whether a manual change stands, and when such a change ends |
| `GET /api/schedule/3` | The week of room 3, 0 for the hot water, or `busy` while it is read from the flash. The page asks again then |

| Change | With | Function |
| :--- | :--- | :--- |
| `schedule_set` | Room, week | `bridge_schedule_set()` |
| `schedule_clear` | Room | `bridge_schedule_clear()` |
| `schedule_until_changed` | Room, `yes` or `no` | `bridge_schedule_until_changed_set()` |
| `schedule_follow` | Room | `bridge_command_send()` with `BRIDGE_COMMAND_RESUME` |
| `time_zone` | The rule | `bridge_time_zone_set()` |

- **A week goes as a whole,** in the framework's own form (`BRIDGE_SCHEDULE_MAX`) as hexadecimal digits. Day by day, a lost connection could leave half of it.
- **So a change can be longer:** 560 bytes and not 96, which costs about 460 bytes of memory.
- **A save is checked.** The flash is written a moment later, so the page reads the week again before it says "Saved".
- **Copying** is one `schedule_set` for each room chosen, one after the other. The page says which are done if one fails.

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

- **Home and away, starting early, a timer, several schedules for one room.** The tado app has these. The bridge does not know who is at home, and has no such functions.
- **A copy of the week on the devices,** for when the bridge is off. That is a step of its own (`schedules.md`, H7b).
- **Turning a target or a mode.** That stays with HomeKit and Matter.

## Steps

| Step | Content | Exit |
| :--- | :--- | :--- |
| P1 | The requests and the time zone | Host tests of each change, each refusal, the longest week, and one cut off half way. Memory measured on both boards |
| P2 | The tab | Tried in a browser at the width of a phone, against the framework on a computer. The time zone compared with the database |

This is what first lets a schedule run, so it needs a safety review before a flash. The way a week is stored and what is sent do not change.

## For the owner to decide

| # | Question | Recommendation |
| :--- | :--- | :--- |
| Q1 | Three ways to group the days as in the tado app, or tick the days for each part as in freedo? | As in the tado app. It is known already, and fits a phone |
| Q2 | Is the proposal for a new schedule right: 20 °C from 06:30, 17 °C from 22:30? | Yes, as nothing counts before Save |
