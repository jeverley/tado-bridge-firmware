# From pairing to a working zone

**Agreed, and built in part** (steps 1 and 2 of "The plan" below; 2026-12-29, after an idea of the fork owner), for a bridge with no server. A device that pairs gets a zone of its own at once, so that it works in a Matter app without a visit to the config page. What the fork owner has decided is marked so; the rest is open.

A **zone** is one or more devices that share a target, and shows as one thermostat in an app. "Room" here is a real room of the house.

Marks as in the other notes: **[D]** read in a source or in this repository's code, **[I]** our own inference or choice. Line numbers alone are of `freedo/docs/PROTOCOL.md` at `70e4ce2`.

## In short

- **Pairing makes the zone.** Hold the bridge's button, pair the valve, and it appears in the app as a thermostat that holds what is set there.
- **The page is for improving it:** names, devices that share a room, schedules.
- **It is not needed for each device any more, but once for the home:** for the Matter code, and for the boiler's wiring or the hot water if the bridge does not know them.
- **It stops at 10 zones on one Zone Controller,** as a further zone might never be able to call the boiler.
- **No schedule is made by itself.** It would work against somebody who sets the heating from an app.

## The journey

| Step | Today | Proposed |
| :--- | :--- | :--- |
| Pair what controls the boiler | Button, then its settings on the page | The same |
| Add the bridge to a Matter app | The page shows the code | The same |
| Pair a valve | Button, then a zone on the page | Button |
| A second valve in the same room | The page | The page: put it in the first one's zone |

```mermaid
flowchart TD
  P["A device pairs"] --> Z{"Is it in a zone already?"}
  Z -- yes --> K["It stays there"]
  Z -- no --> W{"Has it said what it is,<br/>and its serial?"}
  W -- "not yet" --> W2["Wait for it"] --> W
  W -- receiver --> N["No zone, as today"]
  W -- "valve, sensor or wall thermostat" --> C{"Zone Controllers<br/>in the home?"}
  C -- "it is one itself" --> R3["A zone of its own,<br/>which calls itself"]
  C -- none --> R["A zone of its own,<br/>which calls no boiler"]
  C -- "one, with fewer than 10 zones" --> R2["A zone of its own,<br/>which calls that one"]
  C -- "one with 10, or several" --> A["Waits on the page,<br/>which says why"]
```

If all 16 zones are taken it waits on the page as well.

## What is there already

- **The signal.** The framework hears of each device that has just paired, also with no server, and only logs it (`bridge/core/relay.c:42-49`) **[D]**. A device of a network that was taken over does not come this way, as it does not pair again. So it gets no zone by mistake, which could split a real one.
- **The Zone Controller.** A zone with nothing set has the home's only one (`bridge/include/bridge.h`, `bridge_zone_controller_set()`) **[D]**.
- **A second one changes nothing.** A zone keeps the controller it has when another joins (`tests/host/test_zone_config.c`, `test_first_controller()`) **[V host]**.
- **A receiver takes over from a thermostat** that was only assumed to control the heating, but not from one that the owner set ([`heating-setup.md`](heating-setup.md), "What is asked, and what is assumed") **[D]**.
- **A start value.** A new zone is on at 20 °C ([`coordinator.md`](coordinator.md)) **[D]**.
- **Making a zone** is refused until the device has said what it is (`bridge/coordinator/zone_config.c:1513-1527`) **[D]**, and its serial is needed for the name. So the bridge has to remember who is waiting, also over a restart (fork owner, 2026-12-29).

So it looks like a small change in the framework, with one small record to store **[I]**.

## Rules

1. **One zone for each device,** made by the bridge, also for a wall thermostat or a sensor, as each can measure a room.
2. **Named after its device** (fork owner, 2026-12-29), as the page names it already: "TRV VA0123456789" (`bridge/config/config.html:194`). The serial is on the device, so the owner can tell which is which, also after pairing several. That fits the 32 bytes that Matter allows. The zone is made once the serial is known.
   - The owner renames it on the page or in a Matter app.
   - When a second device joins the zone, the page asks for a name, as the zone is then no longer that one device.
   - Matter names a device after its zone and kind ([`matter.md`](matter.md)), which would give "TRV VA0123456789 TRV". For such a zone it shows the zone's name alone.
3. **The page asks early whether two belong together:** "Is this in the same room as another device?" It is the one thing the bridge cannot know. Until then, two valves of a room have targets of their own, and one can heat while the other is off.
4. **Putting them together removes a thermostat from the app,** and automations that used it break. So it is best done early, and the page says so. The question about deleting the zone can be shorter for one that nobody has named or given a schedule.
5. **The page shows a zone that calls no boiler,** as an app cannot. In a home with nothing that controls the heating, such as district heating, that is complete and no fault ([`heating-setup.md`](heating-setup.md), "Typical homes").
6. **What the owner has set is never changed.** A device that pairs again and still has its zone keeps it. One that was removed comes back as a new one.

7. **A device that waits gets its zone by itself** once nothing is in the way any more, for example when a zone was deleted.
8. **After a controller is replaced, the page asks once** (fork owner, 2026-12-29) whether the zones that call no boiler should call the new one. Built 2026-12-29 **[V host]**. By themselves they stay without one: removing a controller sets them to none, and a new receiver does not change that. It asks in either order, also if the new one paired before the old one was removed, unless more than one other is then in the network ([`coordinator.md`](coordinator.md)). New zones do call it, so the heating looks as if it works while the old zones stay cold. The question names the zones, and leaves out what would go beyond 10.

These were checked in a mock-up, from start to end for each kind of home and device (2026-12-29). It follows the rules, but is not the real page.

## What the page says

**"Zone" in place of "room"** (fork owner, 2026-12-29). A device that has just paired has a zone of its own, which need not be a room, and two valves in one large room can be two zones. It also keeps them apart from the rooms in an app.

- The tab "Rooms" becomes "Zones", with one line at its top: "A zone is one or more devices that share a temperature. Each zone shows as one thermostat in your apps."
- **The page looks the same in every home** (fork owner, 2026-12-29). A new zone has the same card as any other, first in the list and marked, with "Same room as another device?" and "Done" added. A device that waits always gets the same two menus: a zone to join, or the controller of a new zone. The menus are left out only when there is nothing to choose, or all 16 zones are in use. All of it is under the tab "Zones", which shows how many need a look, "Zones (1)" **[I]**.
- "Room" stays where the real room is meant: "Is this in the same room as another device?"
- **Names of devices have capitals** (fork owner, 2026-12-29): "Wall Thermostat", "Temperature Sensor", "Wireless Receiver". In a sentence about any such device they stay small.
- **A device listed in a zone can be clicked** (fork owner, 2026-12-29). That opens its card under Devices, with its last contact, zone and temperature offset. Today the names there are plain text (`bridge/config/config.html:317`).
- **The Zone Controller stays a menu on the card,** as today (`bridge/config/config.html:315`). It is called "Controller" there, as the card is a zone's already. If it cannot be changed, because the zone's own thermostat controls it or the home has no controller, the menu is there but fixed **[I]**. Texts about the whole home keep "Zone Controller", tado's name for it (fork owner, 2026-12-29).
- **"Measured by" stays a menu too,** but only for a zone with more than one device (fork owner, 2026-12-29). Today it is on every card (`bridge/config/config.html:314`), also where there is nothing to choose.
- **"Controller settings",** a button beside "Add a schedule", opens that controller's card under Heating, with its boiler connection and water limit (fork owner, 2026-12-29). It is not there if the zone has no controller.
- **A menu of zones shows only those that can take the device:** not one with 7 devices, nor one with a thermostat or sensor for a second one **[I]**.
- **What it says of a zone fits its devices:** "Its valves still open and close" only if there is one **[I]**.
- The page's requests follow, such as `zone_name` for `room_name`, and so does a name that the bridge makes up, "Zone 3" for "Room 3". A zone that has a name keeps it.

**Built 2026-12-29 (step 2),** host-tested, not on hardware **[V host]**. After an update, with no server a stored "Room 3" stays. A home run by a server does not store the names it makes up, so it shows "Zone 3", and HomeKit's configuration number should go up once **[I]**.

## Schedules

**None by itself.** With one, a target that is set in an app would end at the next block, at 22:30 for example, and the owner would never have made that schedule. Without one, the zone keeps what was set.

The page offers one on the card of a new zone: "No schedule. It keeps the temperature you set: 20 °C", with "Add a schedule" and "Done". The proposal of 20 °C and 17 °C is filled in, and nothing counts before Save, as decided on 2026-12-25. It is the same for the hot water and for zones taken over from tado.

**The price:** a zone without a schedule has no "Schedule" preset in Matter, nor the proposed "Away" ([`integration-api.md`](integration-api.md), "Home and away"). The app can set a lower target instead.

## The limits

| | tado | This bridge |
| :--- | ---: | ---: |
| Zones in a home, which tado calls rooms | 25 (help 3752262) **[D]** | 16, our own choice |
| Zones that can call one Zone Controller | 10 (help 3752262, 4689126) **[D]** | Not checked |

A wall thermostat has 11 places to listen to zones (`:81-82`) **[D]**, one of them for the hot water **[I]**. What it does with a further zone is not known ([`zone-controller-flows.md`](zone-controller-flows.md), "An 11th zone on one controller"). The owner can still make an 11th on the page, as today, and the page should then warn. That is also why no such zone is made silently: it would look fine in the app and might stay cold.

## Later: larger homes

**An idea, not part of this proposal.** The Zone Controller asks one device of each zone for its demand, through the bridge, and uses only the highest (`:104-105`) **[D]**. The documents say whom it asks (`6040`), and with no server the bridge writes them. So the bridge could name itself for the zones beyond the ninth, as one, and answer with the highest demand among them **[I]**.

- **Shown so far:** freedo names itself in place of a device for single zones, and a thermostat took several of them (`:84-96`) **[D]**. Nobody is known to have joined zones into one.
- **What it does not add:** a new way to lose the bridge. The demand passes through it today as well, and if the answers stop, the thermostat keeps the last one it had, either way (`:123-124`) **[D]**.

Its downsides **[I]**:

| Downside | Why |
| :--- | :--- |
| A fault of ours can heat or not heat | Today the bridge passes a demand on. Then it would work one out |
| After a restart it knows no demand | Devices report changes, so a zone that wants heat may say nothing for a while. The bridge must ask each one first, and guess neither 0 nor 100 |
| A silent device needs a rule | The bridge has to decide how long its last demand counts. Too long heats for nothing, too short leaves a room cold |
| The thermostat no longer knows these zones one by one | It takes a target and a temperature from one lead zone (`:2459-2461`) **[D]**. The joined zone must not become that one, and what else it uses of a zone is not fully known |
| It differs from tado | A receiver was never captured, so whether one takes it is not known. With a server it cannot be used, as the server writes the documents |

- **So:** only for homes that need it, and only once the rest has run on hardware.

## For the owner to decide

| # | Question | Recommendation |
| :--- | :--- | :--- |
| 1 | Does each newly paired device get a zone of its own at once? | Yes, with no setting to turn it off. It changes the decision of 2026-12-24 that the owner gives a device its first zone |
| 2 | Also a wall thermostat and a sensor? | Yes |
| 3 | What happens from the 11th zone on a Zone Controller, or with several of them? | The device waits on the page, which says why |
| 4 | What is the zone called at first? | After its device, "TRV VA0123456789" (fork owner, 2026-12-29) |
| 5 | Does the page ask whether a new device shares a room? | Yes |
| 6 | Is a schedule only offered, for every zone and the hot water? | Yes. It replaces the default schedule that was proposed the same day |
| 7 | Is the limit of 16 zones kept? | Yes, until somebody needs more |
| 8 | Does the bridge join the demand of further zones? | Not now |
| 9 | Does the page ask, after a controller was replaced, whether the zones call the new one? | Yes (fork owner, 2026-12-29). It does not do so by itself, as the owner may have wanted none |

## The plan

Agreed by the fork owner on 2026-12-29. **Steps 1 and 2 are built,** the rest is not. It touches five parts of the framework, but only for images with no server (`BRIDGE_COORDINATOR`).

### What changes in each part

| Part | Today **[D]** | Change |
| :--- | :--- | :--- |
| Core, `bridge/core/relay.c:42-49` | Hears that a device paired, logs it and forgets which one | Tells its reader which one, as it does with messages (`struct core_reader`, `bridge/core/core.h:18`). It still knows nothing of zones |
| Coordinator, `bridge/coordinator/zone_config.c` | Makes a zone when the page asks | Remembers who has just paired, and makes the zone in `zone_config_poll()` once the rules allow it. It also remembers which zones are new, and that a controller joined while zones have none. All of it is stored |
| Interface, `bridge/include/bridge.h` | Has a zone's name, controller and devices | Adds: why a device waits, whether a zone is new, "done" with a new one, and the question about the controller with its answer |
| Model, `bridge/model/zone.c:118,514` | Makes up "Zone 3" | Built with step 2 |
| Config page, `bridge/config/` | Tabs for zones, devices, schedules, heating | Most of the work: the cards of the mock-up. Words and requests are built with step 2 |
| Matter, `matter/mt_home.c:63-92` | Names a device "Lounge TRV" | The zone's name alone while it is still named after its device. New zones show by the way that is there already |

```mermaid
flowchart LR
  R["Radio: a device pairs"] --> C["Core:<br/>passes on which one"]
  C --> K["Coordinator:<br/>waits for its kind and serial,<br/>checks the limits,<br/>makes the zone"]
  K --> M["Model: the zone"]
  M --> A["Matter: a thermostat"]
  M --> P["Page: a new card"]
  K -->|"why it waits,<br/>the question"| P
```

**Not touched:** the radio, pairing itself, messaging, the records that are stored today, the boards, images with a server, and HomeKit, but for names in its code (step 2).

### What stays over a restart

**The list of waiting devices is kept** (fork owner, 2026-12-29), so a restart does not leave a device to be set up by hand. The other two are kept with it, as they cost 3 bytes **[I]**:

| What | Bytes |
| :--- | ---: |
| Version | 1 |
| The controller that the page asks about: its place, or none | 1 |
| Devices that have paired and have no zone yet, a bit for each slot | 8 |
| Zones that are new, a bit for each | 2 |

- **In a record of its own** in the framework's key-value store. Step 1 has built it with the first two (`ZONE_CONFIG_QUESTION_KEY`), and step 4 adds the others with a new version. It is written when one of them changes. The records of zones and controllers keep their format.
- **It fits.** With all zones, names and controllers 31 bytes of the store are left beside what step 1 has built, and step 4 adds 10 **[V host]**. The integrations' record needs more room anyway ([`integration-api.md`](integration-api.md), "Where it is kept").
- **An older image** leaves it alone. Its devices then wait on the page, as today. Back on a newer image the list may be out of date, so a device that has a zone by then is dropped from it.
- **A slot that goes to another device,** or a device that is removed, leaves the list at once.
- **A power cut in the moment between pairing and the write** can still lose one entry. That device is given its zone on the page.

### Steps

Each step works by itself and can be the last one for a while.

| Step | Content | Parts | Done when |
| :--- | :--- | :--- | :--- |
| 1, built | **The question after a controller is replaced,** and "This zone cannot turn on the boiler" on each such zone. It mends a fault of today | Coordinator, interface, page | Host tests: replaced, refused, more than 10 zones, several controllers, a restart, a record that is damaged or missing. `fw-reviewer` review, as the record is new and the answer changes what devices are sent |
| 2, built | **The words:** "zone" for "room", capitals, the requests, "Zone 3". No change in what the bridge does. Host-tested 2026-12-29, not on hardware **[V host]** | Model, page; Matter and HomeKit names in the code only | The same tests pass with the new words, and the notes that still say "room" follow |
| 3 | **The zone card of the mock-up:** devices to click, "Controller settings", "Measured by" only with a choice, a fixed menu where nothing can be chosen, menus without zones that cannot take the device, schedules on the card in place of their tab, the warning at 11 | Page | Tried in a browser over the real framework (`tests/host/config_serve.c`), at the widths of a phone and a computer, for the five homes of the mock-up |
| 4 | **A zone at pairing** | Core, coordinator, interface, Matter | Host tests of each branch in the drawing at the top, a restart while waiting, an older image in between, a device that pairs again, a slot that goes to another device, and a home taken over that stays as it was. The new code broken on purpose. `fw-reviewer` review |
| 5 | **The page for it:** the new zone's card, "Same room as another device?", a device that waits, the number on the tab | Page | As step 3, from pairing to a named zone |
| 6 | **The whole journey with real Matter apps,** on a computer | None | A new zone appears, is renamed from both sides, and goes when it is joined with another. The runs that are there still pass |

- Step 2 comes before 3 and 5, so that no text is written twice.
- Step 4 is not for use without step 5, as a device that waits would not say why.
- `tools/check-all.sh` before each push of code, and the changed notes in the same commit.

### Where the mock-up and the real page differ

| | Mock-up | Real page | Recommendation |
| :--- | :--- | :--- | :--- |
| Schedules | A button on the zone's card, for one simple day | A tab of its own, with whole weeks, hot water and the time zone (`bridge/config/config.html:615-643`) | On the zone's card, with whole weeks, and no tab (fork owner, 2026-12-29). See below |
| Matter code | Shown at once in an empty home | Made when the owner asks, for a limited time (`bridge/config/config.html:396-398`) | Keep that. In a home with no app, the Zones tab shows "Add an app", which does the same |
| Warnings, such as a low battery or a pending update | Not shown | On each device (`bridge/config/config.html:284-291`) | Keep them |

### Schedules without a tab

A schedule belongs to its zone, so it is on the zone's card and the tab goes (fork owner, 2026-12-29). The tab lists the zones a second time, and little else is on it:

| On the tab today **[D]** | Its new place **[I]** |
| :--- | :--- |
| Each zone's state, "Add a schedule", "Edit", "Resume schedule" | The zone's card |
| The week of one zone, with days, manual changes, copy and delete | The same editor, opened from the card in place of the list. Save and Cancel lead back to the zone |
| Hot water | A card of its own after the zones. What controls it stays under Heating |
| The bridge's time and time zone | Under Bridge. With no time zone, "Add a schedule" asks for it first. With no time, the top of Zones says that schedules are paused |

What the bridge does and stores for schedules stays as it is, and so do the requests, but for the word "zone". Only the page changes, in step 3.

### What to watch

- **A new controller needs its settings first.** Until the bridge knows how a thermostat or receiver is wired, that one is not told of changes. Most other devices still are (`bridge/include/bridge.h:501-515`) **[D]**. So a new valve can follow its target while the boiler does not hear of its zone yet **[I]**. The page has to say so on the new card.
- **The page and the bridge change together.** Both are in one image, so the old requests can go. The scripts of the runs with real apps use them and change as well.
- **Size.** The page is 49 KB ([`config-page.md`](config-page.md)) and goes into flash as it is. The original bridge has about 100 KB of flash free with everything built ([`matter.md`](matter.md)). Measure after steps 3 and 5.
- **Only a computer can show it so far.** That a real device takes its first zone this way, and that a real receiver takes over zones, can only be shown on hardware.
