# From pairing to a working zone

**Agreed and built** ("The plan" below; 2026-12-29, after an idea of the fork owner), for a bridge with no server. A device that pairs gets a zone of its own at once, so that it works in a Matter app without a visit to the config page. What the fork owner has decided is marked so; the rest is open.

A **zone** is one or more devices that share a target, and shows as one thermostat in an app. "Room" here is a real room of the house.

Marks as in the other notes: **[D]** read in a source or in this repository's code, **[I]** our own inference or choice. Line numbers alone are of `freedo/docs/PROTOCOL.md` at `70e4ce2`.

## In short

- **Pairing makes the zone.** Hold the bridge's button, pair the valve, and it appears in the app as a thermostat that holds what is set there.
- **The page is for improving it:** names, devices that share a room, schedules.
- **It is not needed for each device any more, but once for the home:** for the Matter code, and for the boiler's wiring or the hot water if the bridge does not know them.
- **It stops at 10 zones on one Zone Controller,** as a further zone might never be able to call the boiler.
- **No schedule is made by itself.** It would work against somebody who sets the heating from an app.

## The journey

| Step | Before step 4 | Agreed |
| :--- | :--- | :--- |
| Pair what controls the boiler | Button, then its settings on the page | The same |
| Add the bridge to a Matter app | The page shows the code | The same |
| Pair a valve | Button, then a zone on the page | Button |
| A second valve in the same room | The page | The page: put it in the first one's zone |

```mermaid
flowchart TD
  P["A device pairs"] --> Z{"Is it in a zone already?"}
  Z -- yes --> K["It stays there"]
  Z -- no --> W{"Has it said<br/>what it is?"}
  W -- "not yet" --> W2["Wait for it"] --> W
  W -- receiver --> N["No zone, as today"]
  W -- "valve, sensor or wall thermostat" --> H{"Is it known where each<br/>device of a former<br/>server's home is?"}
  H -- "not yet" --> H2["Waits, and the page<br/>says for what"] --> H
  H -- "yes, or no server ran it" --> C{"Zone Controllers<br/>in the home?"}
  C -- "it is one itself" --> R3["A zone of its own,<br/>which calls itself"]
  C -- none --> R["A zone of its own,<br/>which calls no boiler"]
  C -- "one, with fewer than 10 zones" --> R2["A zone of its own,<br/>which calls that one"]
  C -- "one with 10, or several" --> A["Waits on the page,<br/>which says why"]
```

If all 16 zones are taken it waits on the page as well.

**A home that a server ran before** can have a device that has not said yet which zone it is in, or what it is. Until each has, no zone is made by itself ("A home that is only half known" below).

**Built 2026-12-29 (steps 4 and 5).** Host-tested, not on hardware **[V host]**. "What was chosen in building it" has the details.

## What is there already

- **The signal.** The framework hears of each device that has just paired, also with no server (`bridge/core/relay.c:44-52`). Until step 4 it only logged it **[D]**. A device of a network that was taken over does not come this way, as it does not pair again. So it gets no zone by mistake, which could split a real one.
- **The Zone Controller.** A zone with nothing set has the home's only one (`bridge/include/bridge.h`, `bridge_zone_controller_set()`) **[D]**.
- **A second one changes nothing.** A zone keeps the controller it has when another joins (`tests/host/test_zone_config.c`, `test_first_controller()`) **[V host]**.
- **A receiver takes over from a thermostat** that was only assumed to control the heating, but not from one that the owner set ([`heating-setup.md`](heating-setup.md), "What is asked, and what is assumed") **[D]**.
- **A start value.** A new zone is on at 20 °C ([`coordinator.md`](coordinator.md)) **[D]**.
- **Making a zone** is refused until the device has said what it is (`bridge/coordinator/zone_config.c:1578-1592`) **[D]**, and that can take a while. So the bridge has to remember who is waiting, also over a restart (fork owner, 2026-12-29).

So it looks like a small change in the framework, with one small record to store **[I]**.

## Rules

1. **One zone for each device,** made by the bridge, also for a wall thermostat or a sensor, as each can measure a room.
2. **Called "Zone 3"** if the home has two zones already, whatever those are called (fork owner, 2026-12-29). It replaces the choice of the same day to name it after its device, "TRV VA0123456789", as the page shows the devices on the zone's card.
   - The number is one more than there are zones. If a zone has that very name, it is the next number that none has. So it need not be the framework's own number of the zone, which nobody sees as a name.
   - The name is stored, and stays when other zones come or go. The owner renames it on the page or in a Matter app.
   - Matter names a device after its zone and kind as before, "Zone 3 TRV" ([`matter.md`](matter.md)).
   - A home that was taken over from tado keeps the names it has, also a "Zone 2" that the bridge made up for one with no name.
3. **The page asks early whether two belong together:** "Is this in the same room as another device?" It is the one thing the bridge cannot know. Until then, two valves of a room have targets of their own, and one can heat while the other is off.
4. **Putting them together removes a thermostat from the app,** and automations that used it break. So it is best done early, and the page says so. The question about deleting the zone can be shorter for one that nobody has named or given a schedule.
5. **The page shows a zone that calls no boiler,** as an app cannot. In a home with nothing that controls the heating, such as district heating, that is complete and no fault ([`heating-setup.md`](heating-setup.md), "Typical homes").
6. **What the owner has set is never changed.** A device that pairs again and still has its zone keeps it. One that was removed comes back as a new one.

7. **A device that waits gets its zone by itself** once nothing is in the way any more, for example when a zone was deleted.
   - In a home that a server ran before, it waits until the zone of every device there is known. Some devices never say it, and then the owner ends the wait: by giving the new device its zone, or by placing or removing the other ("When the wait needs the owner" below).
8. **After a controller is replaced, the page asks once** (fork owner, 2026-12-29) whether the zones that call no boiler should call the new one. Built 2026-12-29 **[V host]**. By themselves they stay without one: removing a controller sets them to none, and a new receiver does not change that. It asks in either order, also if the new one paired before the old one was removed, unless more than one other is then in the network ([`coordinator.md`](coordinator.md)). New zones do call it, so the heating looks as if it works while the old zones stay cold. The question names the zones, and leaves out what would go beyond 10.

These were checked in a mock-up, from start to end for each kind of home and device (2026-12-29). It follows the rules, but is not the real page.

## What the page says

**"Zone" in place of "room"** (fork owner, 2026-12-29). A device that has just paired has a zone of its own, which need not be a room, and two valves in one large room can be two zones. It also keeps them apart from the rooms in an app.

- The tab "Rooms" becomes "Zones", with one line at its top: "A zone is one or more devices that share a temperature. Each zone shows as one thermostat in your apps."
- **The page looks the same in every home** (fork owner, 2026-12-29). A new zone has the same card as any other, first in the list and marked, with "Same room as another device?" and "Done" added. A device that waits always gets the same two menus: a zone to join, or the controller of a new zone. The menus are left out only when there is nothing to choose, or all 16 zones are in use. All of it is under the tab "Zones", which shows how many need a look, "Zones (1)". Built 2026-12-29 **[V host]**. A device that has not said what it is only shows that, as there is nothing to do for it.
- "Room" stays where the real room is meant: "Is this in the same room as another device?"
- **Names of devices have capitals** (fork owner, 2026-12-29): "Wall Thermostat", "Temperature Sensor", "Wireless Receiver". In a sentence about any such device they stay small.
- **A device listed in a zone can be clicked** (fork owner, 2026-12-29). That opens its card under Devices, with its last contact, zone and temperature offset. Built 2026-12-29 **[V host]**, as are the next three.
- **The Zone Controller stays a menu on the card,** as before. It is called "Controller" there, as the card is a zone's already. If it cannot be changed, because the zone's own thermostat controls it or the home has no controller, the menu is there but fixed **[I]**. Texts about the whole home keep "Zone Controller", tado's name for it (fork owner, 2026-12-29).
- **"Measured by" stays a menu too,** but only for a zone with more than one device (fork owner, 2026-12-29). It also shows while no device measures the zone.
- **"Controller settings",** a button beside "Add a schedule", opens that controller's card under Heating, with its boiler connection and water limit (fork owner, 2026-12-29). It is not there if the zone has no controller.
- **A menu of zones shows only those that can take the device:** not one with 7 devices, nor one with a thermostat or sensor for a second one **[I]**.
- **What it says of a zone fits its devices:** "Its radiators only heat up while the boiler is already running." only if there is a TRV **[I]**.
- The page's requests follow, such as `zone_name` for `room_name`, and so does a name that the bridge makes up, "Zone 3" for "Room 3". A zone that has a name keeps it.

**Built 2026-12-29 (step 2),** host-tested, not on hardware **[V host]**. After an update, with no server a stored "Room 3" stays. A home run by a server does not store the names it makes up, so it shows "Zone 3", and HomeKit's configuration number should go up once **[I]**.

## Schedules

**None by itself.** With one, a target that is set in an app would end at the next block, at 22:00 for example, and the owner would never have made that schedule. Without one, the zone keeps what was set.

The page offers one on the card of a new zone: "No schedule. The current setting is kept.", with "Add a schedule" and "Done". The proposal of 20 °C and 18 °C is filled in, and nothing counts before Save, as decided on 2026-12-25. It is the same for the hot water and for zones taken over from tado.

**The price:** a zone without a schedule has no "Schedule" preset in Matter, nor the proposed "Away" ([`integration-api.md`](integration-api.md), "Home and away"). The app can set a lower target instead.

## The limits

| | tado | This bridge |
| :--- | ---: | ---: |
| Zones in a home, which tado calls rooms | 25 (help 3752262) **[D]** | 16, our own choice |
| Zones that can call one Zone Controller | 10 (help 3752262, 4689126) **[D]** | 10 for the zones that the bridge makes by itself. The owner can go beyond |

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
| 4 | What is the zone called at first? | "Zone 3" if there are two others (fork owner, 2026-12-29). It replaces "TRV VA0123456789", after its device, as the page shows the devices on the zone's card |
| 5 | Does the page ask whether a new device shares a room? | Yes |
| 6 | Is a schedule only offered, for every zone and the hot water? | Yes. It replaces the default schedule that was proposed the same day |
| 7 | Is the limit of 16 zones kept? | Yes, until somebody needs more |
| 8 | Does the bridge join the demand of further zones? | Not now |
| 9 | Does the page ask, after a controller was replaced, whether the zones call the new one? | Yes (fork owner, 2026-12-29). It does not do so by itself, as the owner may have wanted none |

## The plan

Agreed by the fork owner on 2026-12-29. **All six steps are built,** and none has run on hardware. It touches five parts of the framework, but only for images with no server (`BRIDGE_COORDINATOR`).

### What changes in each part

| Part | Before the plan **[D]** | Change |
| :--- | :--- | :--- |
| Core, `bridge/core/relay.c:44-52` | Hears that a device paired, logs it and forgets which one | Built with step 4. Tells its reader which one, as it does with messages (`struct core_reader`, `bridge/core/core.h:18`). It still knows nothing of zones |
| Coordinator, `bridge/coordinator/zone_config.c` | Makes a zone when the page asks | Built with steps 1 and 4. Remembers who has just paired, and makes the zone in `zone_config_poll()` once the rules allow it. It also remembers which zones are new, and that a controller joined while zones have none. All of it is stored |
| Interface, `bridge/include/bridge.h` | Has a zone's name, controller and devices | Built with steps 1 and 4. Adds: why a device waits, whether a zone is new, "done" with a new one, and the question about the controller with its answer |
| Model, `bridge/model/zone.c:118,514` | Makes up "Zone 3" | Built with step 2 |
| Config page, `bridge/config/` | Tabs for zones, devices, schedules, heating | Most of the work: the cards of the mock-up. Words and requests are built with step 2 |
| Matter, `matter/mt_home.c:63-92` | Names a device "Lounge TRV" | None. New zones show by the way that is there already, and their devices as "Zone 3 TRV" |

```mermaid
flowchart LR
  R["Radio: a device pairs"] --> C["Core:<br/>passes on which one"]
  C --> K["Coordinator:<br/>waits for its kind,<br/>checks the limits,<br/>makes the zone"]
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

- **In a record of its own** in the framework's key-value store. Step 1 built it with the first two (`ZONE_CONFIG_QUESTION_KEY`), and step 4 added the others with version 2. Version 1 is still read. It is written when one of them changes. The records of zones and controllers keep their format.
- **It fits.** With all zones, names, controllers, the time zone and the integrations' key, 47 of the store's 2,560 bytes were left on 2026-12-30, and 12 of 2,768 are with the ends of manual changes (`integration-api.md`, "In the flash"). The compiler checks it (`bridge/coordinator/zone_config.c`).
- **An older image** gives nobody a zone by itself, so there the owner does. One from before step 1 leaves the record alone. Back on a newer image the list may be out of date, so a device that has a zone by then is dropped from it. The image of step 1 does not know version 2, takes the record for damaged, and writes its own over it with its next change of a zone or controller. Then nobody waits any more, and a question that was open is gone **[D]**. What this image makes of either afterwards is tested **[V host]**.
- **A damaged record,** or one of a version that is not known, means that nobody waits and nothing is asked.
- **A slot that goes to another device,** or a device that is removed, leaves the list at once. If the board's list of devices cannot be read for a moment, that ends nothing. If that leaves a zone made here with nobody who measures, the bridge chooses again with the next pass that can read it **[V host]**.
- **A device that was removed and pairs again** can be reported while the board still writes its list, which has it as removed until then. The report comes only once, so the entry is made at once, and the zone once the list has the device back. If it stays removed it gets none, and the next start drops the entry **[V host]**.
- **A power cut in the moment between pairing and the write** can still lose one entry. That device is given its zone on the page.

### Steps

Each step works by itself and can be the last one for a while.

| Step | Content | Parts | Done when |
| :--- | :--- | :--- | :--- |
| 1, built | **The question after a controller is replaced,** and "This zone cannot turn on the boiler" on each such zone. It mends a fault of today | Coordinator, interface, page | Host tests: replaced, refused, more than 10 zones, several controllers, a restart, a record that is damaged or missing. `fw-reviewer` review, as the record is new and the answer changes what devices are sent |
| 2, built | **The words:** "zone" for "room", capitals, the requests, "Zone 3". No change in what the bridge does. Host-tested 2026-12-29, not on hardware **[V host]** | Model, page; Matter and HomeKit names in the code only | The same tests pass with the new words, and the notes that still say "room" follow |
| 3, built | **The zone card of the mock-up:** devices to click, "Controller settings", "Measured by" only with a choice, a fixed menu where nothing can be chosen, menus without zones that cannot take the device, schedules on the card in place of their tab, the warning at 11 | Page | Tried in a browser over the real framework (`tests/host/config_serve.c`), at the widths of a phone and a computer, for the five homes of the mock-up |
| 4, built | **A zone at pairing.** Host-tested 2026-12-29, not on hardware **[V host]** | Core, coordinator, interface | Host tests of each branch in the drawing at the top, a restart while waiting, an older image in between, a device that pairs again, a slot that goes to another device, and a home taken over that stays as it was, also one that is only half known, at random too. The new code broken on purpose. `fw-reviewer` review |
| 5, built | **The page for it:** the new zone's card, "Same room as another device?", a device that waits, the number on the tab | Page, interface | As step 3, from pairing to a named zone: a first valve, one put in with another, an 11th zone, two controllers, a device that says nothing yet, and a home that is only half known |
| 6, built | **The whole journey with real Matter apps,** on a computer: the run `pairing` ([`tests/host/matter/README.md`](../tests/host/matter/README.md)). No change in the bridge was needed **[V host]** | None | A new zone appears, is renamed from both sides, and goes when it is joined with another. The runs that are there still pass |

- Step 2 comes before 3 and 5, so that no text is written twice.
- `tools/check-all.sh` before each push of code (the rule until 2026-12-31), and the changed notes in the same commit.

### What was chosen in building it

Step 4, where the plan left it open **[I]**:

- **A device that has said nothing holds nobody else back,** though it may turn out to be a second controller. The zones made before then keep the first, as with any controller that comes later.
- **A thermostat that controls the heating always gets its zone,** also as the home's second controller, and beside one that is full. In a pass it comes before the others, so that its own zone is among its 10.
- **A controller that is only lost still counts,** with its zones, as it may come back. The page cannot remove it, as it is not in the list of devices any more. It says that a controller is not available, and the owner gives each device that waits its zone there.
- **The limit is for the zones that the bridge makes.** Zones whose controller is not known count too, as they can turn out to be the one controller's. In a home with no controller up to 16 zones call none, and the first that comes takes them all, as before ([`coordinator.md`](coordinator.md)).
- **An eleventh device that controls the heating** gets its zone like any other thermostat, but the zone waits until there is room: 10 is the most ([`coordinator.md`](coordinator.md), "Each zone's controller"). The page says so, and offers to have the thermostat only measure.
- **With more than 25 thermostats and receivers** the bridge has no place for the next. It waits as if no zone were free, with the need "place" that says why (`zone_config_device_needs_get()`), and the others wait as with several controllers.
- **A zone is new until the page says "done",** not until it is renamed, as a name can also come from an app.
- **In a home that was taken over,** a device that pairs with this bridge calls the home's one controller too. That controller is then told of the new zone, so it gets this bridge's documents, as after any edit. The other zones and their devices stay as they are.

#### A home that is only half known

After a server, the bridge learns the zones from what the devices say. One that is silent, or has not named its zone yet, can be in a zone that the bridge does not know. Two things went wrong with a zone made then (review of step 4, 2026-12-29) **[V host]**:

| Fault | Why |
| :--- | :--- |
| The silent device later landed in the new zone | That had got the number of the real one |
| The silent device's zone had no controller any more | The controller got a new document, with the known zones only |

What is done **[I]**:

- **No zone is made by itself** while a device in the network has no known zone, or has not said what it is. The new device waits (`BRIDGE_WAIT_HOME_NOT_KNOWN`), also a thermostat that would call itself.
- **Such a device ends the wait** when it names its zone, is removed, or gets a zone from the owner. These hold nobody back: one that paired here and waits itself, a receiver, a device with no document, and a thermostat whose document was seen, as it is in no zone.
- **Which devices paired here is kept only while they have no zone,** in the list above. It cannot be told of the others, but they are in a zone, so it is not needed.
- **If an entry of that list was lost,** by a power cut or an older image, the device looks like one of a server's. It asks for a document and says that it holds none, within an hour as a rule (`bridge/coordinator/zone_config.h:21-22`) **[D]**, and then it holds nobody back. After a restart it has to ask again.
- **A zone that only a controller's document names** is not a reason to wait by itself. With no device left that could be in it, nobody could ever end that wait.
- **The owner is never refused a zone.** Its number is not one that a controller's document names. And a controller keeps the document it has, as "waits for reports", while that names a zone with nobody in it here and a device's zone is not known.
- **A zone that the owner emptied does not count for that.** The controller hears of it at once, or it could go on with the zone's last call for heat. If a silent device was in that zone too, the zone comes back when it speaks, but calls no boiler until the owner chooses its controller. The bridge cannot tell these two apart.
- **What the hot water is controlled from counts,** also once it has named the hot water, as it is in a zone as well ([`heating-setup.md`](heating-setup.md), "Zone rules") **[D]**. Leaving it out brought both faults back (review, 2026-12-29) **[V host]**.
- **One gap is left when the owner changes a zone,** or removes a device from one, while a device's zone is not known and the controller's document was never seen. Then the bridge does not know what is missing: a new zone can get the number of a real one, and the controller a document without that one. To hold the controller back there too would stop every change in such a home for one dead valve.

**When the wait needs the owner.** It does not end by itself in these cases, so the page names the device that is waited for **[V host]** (`tests/host/test_zone_config.c`, `test_pairing_never_names()`, `test_pairing_own_home()`):

| The device waited for | In which home | Way out, besides giving the new device its zone by hand |
| :--- | :--- | :--- |
| Is silent for good: no battery, out of reach, thrown away | A server ran it | Bring it back, or remove it |
| Was handed the network's key at pairing and never took it. It is in the list of devices, with no report that it paired | Any | Remove it, or pair it again |
| Paired here, its entry in the list of those that wait was lost, and it is silent | Any | As the first |
| A wall thermostat whose own document was never seen, if another device measures its zone, or if it is alone there and nothing else has shown that zone | A server ran it | Put it in its zone, or make one for it |
| Was in no zone at the server either, or names the hot water alone | A server ran it | Give it a zone, or remove it |
| Its kind is not known, such as a receiver with a serial that starts with `BR` | A server ran it | None. It cannot be given a zone, and removing it takes it out of the heating |

The wall thermostat is not placed by itself, though it reads its zone's document. One that controls the heating reads that of each zone it heats, in which it need not be (`bridge/messaging/exchange.c:863-867`) **[D]**. That a thermostat controls nothing is known only from its own document, and that places it anyway. No capture shows one beside a receiver **[I]**.

### Where the mock-up and the real page differ

| | Mock-up | Real page | Recommendation |
| :--- | :--- | :--- | :--- |
| Schedules | A button on the zone's card, for one simple day | Until step 3 a tab of its own, with whole weeks, hot water and the time zone | On the zone's card, with whole weeks, and no tab (fork owner, 2026-12-29). Built, see below |
| Matter code | Shown at once in an empty home | Made when the owner asks, for a limited time | Keep that. In a home with no app, the Zones tab shows "Add an app", which does the same. Built |
| Warnings, such as a low battery or a pending update | Not shown | On each device | Keep them |

### Schedules without a tab

A schedule belongs to its zone, so it is on the zone's card and the tab goes (fork owner, 2026-12-29). The tab lists the zones a second time, and little else is on it:

| On the tab before **[D]** | Its place now **[D]** |
| :--- | :--- |
| Each zone's state, "Add a schedule", "Edit", "Resume schedule" | The zone's card |
| The week of one zone, with days, manual changes, copy and delete | The same editor, opened from the card in place of the list. Save and Cancel lead back to the zone |
| Hot water | A card of its own after the zones. What controls it stays under Heating |
| The bridge's time and time zone | Under Bridge. With no time zone, "Add a schedule" asks for it first. With no time, the top of Zones says that schedules are paused |

What the bridge does and stores for schedules stays as it is, and so do the requests, but for the word "zone". Only the page changed, in step 3 (2026-12-29) **[V host]**.

### What to watch

- **A new controller needs its settings first.** Until the bridge knows how a thermostat or receiver is wired, that one is not told of changes. Most other devices still are (`bridge/include/bridge.h:536-552`) **[D]**. So a new valve can follow its target while the boiler does not hear of its zone yet **[I]**. The page has to say so on the new card.
- **The page and the bridge change together.** Both are in one image, so the old requests can go. The scripts of the runs with real apps use them and change as well.
- **Size.** The page is 57 KB ([`config-page.md`](config-page.md)) and goes into flash as it is, until 2026-12-30: compressed since. The original bridge has about 75 KB of flash free with Matter built, and 13 KB with HomeKit in its place (`tools/check-all.sh`, 2026-12-29) ([`matter.md`](matter.md)). Measured after step 5.
- **Only a computer can show it so far.** That a real device takes its first zone this way, and that a real receiver takes over zones, can only be shown on hardware.
