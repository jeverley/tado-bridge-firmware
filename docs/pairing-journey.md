# From pairing to a working room

**A proposal, not decided or built** (2026-12-29, after an idea of the fork owner), for a bridge with no server. A device that pairs gets a room of its own at once, so that it works in a Matter app without a visit to the config page.

Marks as in the other notes: **[D]** read in a source or in this repository's code, **[I]** our own inference or choice. Line numbers alone are of `freedo/docs/PROTOCOL.md` at `70e4ce2`.

## In short

- **Pairing makes the room.** Hold the bridge's button, pair the valve, and it appears in the app as a thermostat that holds what is set there.
- **The page is for improving it:** names, devices that share a room, schedules.
- **It is not needed for each device any more, but once for the home:** for the Matter code, and for the boiler's wiring or the hot water if the bridge does not know them.
- **It stops at 10 rooms on one Zone Controller,** as a further room might never be able to call the boiler.
- **No schedule is made by itself.** It would work against somebody who sets the heating from an app.

## The journey

| Step | Today | Proposed |
| :--- | :--- | :--- |
| Pair what controls the boiler | Button, then its settings on the page | The same |
| Add the bridge to a Matter app | The page shows the code | The same |
| Pair a valve | Button, then a room on the page | Button |
| A second valve in the same room | The page | The page: put it in the first one's room |

```mermaid
flowchart TD
  P["A device pairs"] --> Z{"Is it in a room already?"}
  Z -- yes --> K["It stays there"]
  Z -- no --> W{"Has it said what it is,<br/>and its serial?"}
  W -- "not yet" --> W2["Wait for it"] --> W
  W -- receiver --> N["No room, as today"]
  W -- "valve, sensor or wall thermostat" --> C{"Zone Controllers<br/>in the home?"}
  C -- none --> R["A room of its own,<br/>which calls no boiler"]
  C -- "one, with fewer than 10 rooms" --> R2["A room of its own,<br/>which calls that one"]
  C -- "one with 10, or several" --> A["Waits on the page,<br/>which says why"]
```

If all 16 rooms are taken it waits on the page as well.

## What is there already

- **The signal.** The framework hears of each device that has just paired, also with no server, and only logs it (`bridge/core/relay.c:42-49`) **[D]**. A device of a network that was taken over does not come this way, as it does not pair again. So it gets no room by mistake, which could split a real one.
- **The Zone Controller.** A room with nothing set has the home's only one (`bridge/include/bridge.h`, `bridge_zone_controller_set()`) **[D]**.
- **A start value.** A new room is on at 20 °C ([`coordinator.md`](coordinator.md)) **[D]**.
- **Making a room** is refused until the device has said what it is (`bridge/coordinator/zone_config.c:1458-1460`) **[D]**, and its serial is needed for the name. So the bridge has to remember who is waiting. If it restarts first, the device waits on the page, as today **[I]**.

So it looks like a small change in the framework, with nothing new to store **[I]**.

## Rules

1. **One room for each device,** made by the bridge, also for a wall thermostat or a sensor, as each can measure a room.
2. **Named after its device** (fork owner, 2026-12-29), as the page names it already: "TRV VA0123456789" (`bridge/config/config.html:193`). The serial is on the device, so the owner can tell which is which, also after pairing several. That fits the 32 bytes that Matter allows. The room is made once the serial is known.
   - The owner renames it on the page or in a Matter app.
   - When a second device joins the room, the page asks for a name, as the room is then no longer that one device.
   - Matter names a device after its room and kind ([`matter.md`](matter.md)), which would give "TRV VA0123456789 TRV". For such a room it shows the room's name alone.
3. **The page asks early whether two belong together:** "Is this in the same room as another device?" It is the one thing the bridge cannot know. Until then, two valves of a room have targets of their own, and one can heat while the other is off.
4. **Putting them together removes a thermostat from the app,** and automations that used it break. So it is best done early, and the page says so. The question about deleting the room can be shorter for one that nobody has named or given a schedule.
5. **The page shows a room that calls no boiler,** as an app cannot. In a home with nothing that controls the heating, such as district heating, that is complete and no fault ([`heating-setup.md`](heating-setup.md), "Typical homes").
6. **What the owner has set is never changed.** A device that pairs again and still has its room keeps it. One that was removed comes back as a new one.

## Schedules

**None by itself.** With one, a target that is set in an app would end at the next block, at 22:30 for example, and the owner would never have made that schedule. Without one, the room keeps what was set.

The page offers one when it shows a new room: "It keeps the temperature you set, on the thermostat or in an app", with "Add a schedule" and "Done". The proposal of 20 °C and 17 °C is filled in, and nothing counts before Save, as decided on 2026-12-25. It is the same for the hot water and for rooms taken over from tado.

**The price:** a room without a schedule has no "Schedule" preset in Matter, nor the proposed "Away" ([`integration-api.md`](integration-api.md), "Home and away"). The app can set a lower target instead.

## The limits

| | tado | This bridge |
| :--- | ---: | ---: |
| Rooms in a home | 25 (help 3752262) **[D]** | 16, our own choice |
| Rooms that can call one Zone Controller | 10 (help 3752262, 4689126) **[D]** | Not checked |

A wall thermostat has 11 places to listen to rooms (`:81-82`) **[D]**, one of them for the hot water **[I]**. What it does with a further room is not known ([`zone-controller-flows.md`](zone-controller-flows.md), "An 11th room on one controller"). The owner can still make an 11th on the page, as today, and the page should then warn. That is also why no such room is made silently: it would look fine in the app and might stay cold.

## Later: larger homes

**An idea, not part of this proposal.** The Zone Controller asks one device of each room for its demand, through the bridge, and uses only the highest (`:104-105`) **[D]**. The documents say whom it asks (`6040`), and with no server the bridge writes them. So the bridge could name itself for the rooms beyond the ninth, as one, and answer with the highest demand among them **[I]**.

- **Shown so far:** freedo names itself in place of a device for single rooms, and a thermostat took several of them (`:84-96`) **[D]**. Nobody is known to have joined rooms into one.
- **What it does not add:** a new way to lose the bridge. The demand passes through it today as well, and if the answers stop, the thermostat keeps the last one it had, either way (`:123-124`) **[D]**.

Its downsides **[I]**:

| Downside | Why |
| :--- | :--- |
| A fault of ours can heat or not heat | Today the bridge passes a demand on. Then it would work one out |
| After a restart it knows no demand | Devices report changes, so a room that wants heat may say nothing for a while. The bridge must ask each one first, and guess neither 0 nor 100 |
| A silent device needs a rule | The bridge has to decide how long its last demand counts. Too long heats for nothing, too short leaves a room cold |
| The thermostat no longer knows these rooms one by one | It takes a target and a temperature from one lead room (`:2459-2461`) **[D]**. The joined room must not become that one, and what else it uses of a room is not fully known |
| It differs from tado | A receiver was never captured, so whether one takes it is not known. With a server it cannot be used, as the server writes the documents |

- **So:** only for homes that need it, and only once the rest has run on hardware.

## For the owner to decide

| # | Question | Recommendation |
| :--- | :--- | :--- |
| 1 | Does each newly paired device get a room of its own at once? | Yes, with no setting to turn it off. It changes the decision of 2026-12-24 that the owner gives a device its first room |
| 2 | Also a wall thermostat and a sensor? | Yes |
| 3 | What happens from the 11th room on a Zone Controller, or with several of them? | The device waits on the page, which says why |
| 4 | What is the room called at first? | After its device, "TRV VA0123456789" (fork owner, 2026-12-29) |
| 5 | Does the page ask whether a new device shares a room? | Yes |
| 6 | Is a schedule only offered, for every room and the hot water? | Yes. It replaces the default schedule that was proposed the same day |
| 7 | Is the limit of 16 rooms kept? | Yes, until somebody needs more |
| 8 | Does the bridge join the demand of further rooms? | Not now |

## Steps

| Step | Content | Done when |
| :--- | :--- | :--- |
| 1 | The framework makes the room | Host tests of each branch in the drawing, a restart while waiting, a device that pairs again, and a home taken over that stays as it was. `fw-reviewer` review, as what devices are sent changes |
| 2 | The page: the question about sharing a room, the offer of a schedule, the reasons for waiting, the warning at 11 | Tried in a browser at the width of a phone |
| 3 | A run with the real Matter apps, on a computer | The new room appears, can be renamed, and goes when it is joined with another |

That a real device takes its first room this way can only be shown on hardware.
