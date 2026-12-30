# Matter

Status: **steps M1 to M7 are done, and it still fits.** M8, the first run on a bridge, waits for the owner. Each zone shows as a thermostat that an app can read, watch and set, each device with its readings and battery, and the hot water as a water heater with a boost. An app can also read, make, change and remove each zone's week and the hot water's. Five apps can do so at the same time, and they stay over a restart. They are added and removed on the config page. All of it runs on a computer only, and nothing was flashed. What the next steps need from the framework is there ("Steps"). With no server (`SERVER_MODE=none`) and in place of HomeKit, it lets Home Assistant and other apps run the home over the local network.

Tags follow `README.md`, plus **[V build]** for a size read from a linked image and **[V host]** for something run on a computer. Sources outside the repository are listed at the end, with the version read on 24 December 2026, and cited as (S1) and so on.

## In short

- **It fits the original bridge, by what is measured so far.** With all features built, about 8 KB of fixed memory, 7.5 KB of heap and 75 KB of flash stay free (the flash measured 2026-12-29). Two of the numbers behind this can only be checked on a bridge ("What is measured").
- **Home Assistant's Matter server and the official test tool both pair** with the bridge's code, follow its zones and devices as they come, change and go, and set them, at the speed of the bridge's processor.
- **Zones fit Matter well.** Hot water fits as a water heater. How warm the water is, only a boiler with OpenTherm can say.
- **Schedules can be written today from one place,** the web page of Home Assistant's Matter Server app. No source shows any phone app that does it. They are built (M6), and the schedules on the config page stay, for homes without Home Assistant.
- **Matter needed three things from the framework,** and it has them now (`local-apps.md`).

## How the home shows in Matter

Matter sees the bridge as one node with numbered parts, called endpoints.

**One zone is one Matter thermostat.** A zone is one or more devices that share a target, often those of one room. The rooms that an app has, such as the areas of Home Assistant, are its own, and moving a thermostat between them changes nothing here. The config page says "zone" too (`README.md`, "Project decisions") **[D]**.

```mermaid
flowchart TD
  R["Endpoint 0<br>The bridge itself"] --> A["Endpoint 1<br>Aggregator, the list of all below"]
  A --> L["Living room<br>Thermostat, humidity"]
  A --> B["Bedroom<br>Thermostat, humidity"]
  A --> T["TRV in the living room<br>Temperature, humidity, battery"]
  A --> W["Wall thermostat<br>Temperature, humidity, battery"]
  A --> H["Hot water<br>On, off, schedule, boost"]
```

| In the home | In Matter | In Home Assistant (S1) |
| :--- | :--- | :--- |
| A zone | A Bridged Node that is a Thermostat (heating only), with humidity on the same endpoint | A device with a climate entity, which shows the humidity too, a humidity sensor and a temperature sensor |
| A TRV, wall thermostat or other device | A Bridged Node with a temperature sensor, a humidity sensor and a battery | A device with those sensors, the battery's level and a low battery warning |
| Hot water, if the home has it | A Bridged Node that is a water heater | Whether a boost is on and a button that stops it, and a water heater once Home Assistant takes an empty temperature |

Zones and devices are separate because a zone's values are not one device's (`README.md`, "Project decisions"). All are directly under the Aggregator. Alexa needs endpoint 1 to be the Aggregator or the main device, and only finds devices on port 5540 (S2) **[D]**, so both are fixed that way.

Matter does not list humidity among a thermostat's own parts, only as something it may read elsewhere (S3) **[D]**. So the zone is also marked as a humidity sensor. Home Assistant accepts the pair **[V host]**. The other apps have to be tried **[I]**.

**Hot water is a water heater,** as the standard has it (device type 0x050F) **[D]**. Three things about it are special:

- **How warm the water is** stays empty with a relay, as nothing in the home measures it. The standard allows that (S3, `Thermostat.xml`) **[D]**. Over OpenTherm it is what the boiler reports, and empty until it does. Some boilers never do.
- **Its target can be changed over OpenTherm,** from 30 to 65 °C or to the boiler's own limit if that is lower ("Temperature over OpenTherm"). A relay has no target, and the bridge shows the 55 °C that the config page gives its schedule.
- **Its weekly schedule is there as a zone's is** ("Weekly schedules"). The mode "Schedule" has the standard's tag "Timed", which means the schedule of this thermostat (S3) **[D]**. A block is off, or on at a target within the limits that an app is told: the one of a relay, 55 °C, or those of OpenTherm. A week with a target outside them, from before the boiler named its limit or before a relay, has to be changed before an app can save it.

| What an app reads | What it means |
| :--- | :--- |
| `SystemMode` heat | On: the tank is heated if it needs it |
| `SystemMode` off | Not heated, by the schedule or by hand |
| Mode "Off", "Manual" or "Schedule" | Off by hand, on by hand, or by the schedule. The framework calls both of the first two manual |
| `HeatDemand` | Heat is asked for. Whether the tank takes any now, only its own thermostat knows, and the bridge is not told. The standard has no value for "not known" |
| `BoostState` | A boost goes on over the mode, which stays as it was |

**Home Assistant leaves the water heater itself out for now,** because it wants a water temperature that is not empty (S1, `water_heater.py`, `discovery.py`) **[D]**. It takes an empty one from a thermostat, so this looks like an oversight, and one line there changes it. The owner reports it there. With OpenTherm it should show once the boiler has reported a temperature **[I]**. Until then Home Assistant shows only whether a boost is on and a button that stops one, so **it cannot turn the hot water on or off** **[V host]**.

With that line it has the water heater, with "off", "eco" and "high demand" **[V host]**. It has nothing for the list of modes, so it cannot pick "Schedule". The hot water goes back to its schedule at the next change, after a boost, or on the config page.

## Zones and devices that come, change and go

| In the home | In Matter |
| :--- | :--- |
| A zone is made on the config page | It gets the next unused endpoint, and apps are told the list changed |
| A zone is renamed | Only its name changes. Matter allows 32 bytes, the bridge 40, so a long one is cut at a whole character |
| An app renames it | Goes to `bridge_zone_name_set()`, and the framework accepts or refuses |
| A zone goes with its last device | Its endpoint goes, and Home Assistant removes the device (S1, `adapter.py`) |

**An endpoint is never used again.** Home Assistant builds a bridged device's identity from its endpoint (S1, `helpers.py:124`) **[D]**. If a new zone took an old endpoint, it would take over the old zone's history and automations. The zone's own number is not enough, as the framework starts again from 1 after 99 (`bridge/coordinator/zone_config.c:1624-1626`).

So Matter keeps a counter that only goes up, and a small table from each zone and device to its endpoint. A zone that goes loses its line at once, so a zone that later gets the same number gets a new endpoint. The counter reaches 65,534 before it runs out.

Matter never makes or deletes zones.

| In the home | In Matter |
| :--- | :--- |
| A TRV or other device joins a zone | It gets the next unused endpoint |
| It moves to another zone | It keeps its endpoint, and its name follows the zone |
| It is in no zone for a time | Its endpoint goes, and is the same one when it comes back |
| It is removed from the home | Its endpoint goes for good, also when the next device takes its place in the bridge's list |
| The home has no hot water, and then has it again | The same endpoint, as there is only one |

**A device is told from the next one by its serial.** The bridge's list of devices uses a place again, and `bridge.h` has no mark for that. A device that has not said its serial yet, and is in no zone, gets a new endpoint when it comes back, as nothing shows that it is the same one.

**A device is named by its zone and what it is,** "Lounge TRV", with a number from the second of a kind in a zone. The framework's own name has the model and the serial, which is more than the 32 bytes that an app has room for. Those show in their own places. An app can rename a zone and the hot water, but not a device, as the framework keeps no name for one.

**Built in M2.** The table of zones is compared with the framework's on every pass of the network task. The framework has no notice for a new name, so Matter keeps a check sum of each name. Since M4 the table is stored, so a zone or device has the same endpoint after a restart. An app that writes back the shortened name it read changes nothing, so a long name on the config page is not cut by accident.

## Target, off and the schedule

| What a person does | What Matter sends | What the bridge does |
| :--- | :--- | :--- |
| Sets a target, also the hot water's over OpenTherm | `OccupiedHeatingSetpoint` | `BRIDGE_COMMAND_TARGET` |
| Turns a zone off or on | `SystemMode`, off or heat | `BRIDGE_COMMAND_MODE` |
| Follows the schedule again | The preset "Schedule", or `SetActiveScheduleRequest` | `BRIDGE_COMMAND_RESUME` |
| Makes, changes or removes a week, also the hot water's | An atomic write of `Schedules` | `bridge_schedule_set()` or `bridge_schedule_clear()` |
| Turns hot water on or off | `SystemMode`, off or heat, or the mode "Manual" or "Off" | `BRIDGE_COMMAND_HOT_WATER`. On over OpenTherm: `BRIDGE_COMMAND_TARGET` with the target that shows |
| Has the hot water follow its schedule | The mode "Schedule", or activating the schedule | `BRIDGE_COMMAND_RESUME` |
| Boosts the hot water, and stops that | `Boost` and `CancelBoost` | On as above, then `BRIDGE_COMMAND_RESUME`, or off or on as above |

**"Follow the schedule" is a preset.** Home Assistant offers no automatic mode for a thermostat that only heats, and does show presets, with the name the device gives (S1, `climate.py`) **[D]**. So each zone has one fixed preset called "Schedule". It is active while the zone follows its schedule. After a manual change none is active, and Home Assistant shows "none". Choosing "none" keeps the target as it is now, as a manual change. A zone without a schedule has no such preset, and Home Assistant shows only "none".

Three cases need care, as apps often send what is already so:

- **"Heat" to a zone that already heats** changes nothing, so the zone goes on following its schedule.
- **A target always is a manual change,** also when it is the same as now, because that is how a person holds a zone at it. It turns on a zone that is off.
- **Hot water that is told by `SystemMode` what it already is** goes on with its schedule, as a zone does. So does hot water that is told the target it has, which a zone would hold. The mode "Manual" holds the hot water.

### Boost and modes of the hot water

| What a person picks | The hot water | Then |
| :--- | :--- | :--- |
| Mode "Schedule" | Follows its schedule. Refused if it has none | |
| Mode "Manual" or "Off" | On or off by hand | Until the schedule's next change, as with a zone |
| Boost, "high demand" in Home Assistant for an hour | On for that time. The mode stays as it was | Off if it was off by hand (not from Home Assistant, see below), else back to its schedule. Without one, back to on or off as it was. If its schedule is deleted meanwhile, off |
| "Eco" in Home Assistant | On, and a boost ends | If there was a boost, back to its schedule |
| "Off", also during a boost | Off, and the boost ends | Until the schedule's next change |

### Temperature over OpenTherm

It is there if the device that switches the hot water says that it is connected by OpenTherm **[V host]**. No real boiler has seen any of it, and with a receiver it is untested there too, as only wall thermostats were captured doing this ([`boiler-connection.md`](boiler-connection.md)).

| What a person does | The hot water |
| :--- | :--- |
| Sets another target | On at it by hand, also if it was off or in a boost, which ends. Until the schedule's next change |
| Turns it on | On at the target that shows |
| Boosts it | On at the target that shows |
| Boosts it at a temperature of its own | On at that one. The target that shows stays the one from before, and counts again afterwards, whatever ended the boost |
| Makes it warmer or cooler, alone or with a group | By one degree at least. Off stays off |

- **Whole degrees.** Any other target is rounded, as the tado app has whole degrees only and nothing else was seen to be taken. A target or a limit that already is no whole degree, from the boiler or a schedule, can be written back as it is.
- **The target in a boost** is this bridge's reading of the standard, which has the boost's own as a temporary one and does not say what the target shows meanwhile **[I]**. The event `BoostStarted` has the boost's.
- **The target from before a boost** is written to the flash with the boost, so it counts after a power cut too.
- **On before the boost and with no schedule,** the hot water has to be told its target again afterwards. If that gets lost, it is sent again like any other end of a boost.
- **Another temperature that somebody sets at the device in a boost** does not end the boost. Afterwards the target from before counts.
- **If the device is out of reach for more than about three hours,** the hot water can stay on at the boost's temperature, as with any boost whose end got lost ("More on boosts"). The target from before is then lost too.
- **If the connection stops being OpenTherm in a boost,** which takes a change of the wiring, the bridge cannot send a temperature any more, and a boiler that was on with no schedule keeps the boost's.

### More on boosts

- **On by hand before a boost, it goes to its schedule afterwards** and not back to on. Home Assistant turns it on before each boost, and would otherwise never get it back to the schedule.
- **A boost ends early** when the schedule has its next change, or when somebody turns the hot water off at its device or sets it back to its schedule on the config page. "On" at its device looks the same as the boost, which goes on. If the hot water is set to hold a manual change until it is changed, the schedule does not end the boost.
- **A boost does not go on after a restart.** The bridge writes to the flash that there is one before it turns the hot water on, and a restart ends it once the hot water's device has spoken. Otherwise a power cut could leave the hot water on.
- **The end of a boost can get lost on the radio.** The framework tries for nearly four minutes and says what became of it (`bridge_command_state_get()`). If it gave up, the bridge sends the end again after 5, 10, 20, 40 and 80 minutes, about three hours in all if the device is not heard. Once the device says that it is still on, the pause is 5 minutes, and the tries are used up sooner. It stops when the device has it, when somebody changes the hot water, or when it follows its schedule again. After the last try the hot water can still be on, until its schedule's next change, and until somebody turns it off if there is no schedule or a manual change is to hold until it is changed.
- **A block of the schedule that begins meanwhile wins over the end of a boost.** If the hot water was off by hand before the boost, Matter's "off" would count as a newer change by hand and drop that block. So Matter looks at `due` in `bridge_schedule_now_get()` before each end that it sends, and leaves the rest to the framework if a block waits. A device that was out of reach is asked every hour, so the block can be that late. `due` does not know of a block that began before a restart. There the "off" can still win, and the hot water stays off until the block after.
- **"Off" or "Schedule" picked in a boost** is its end, so it is sent again too if it gets lost. An "Off" without a boost, "Manual" and a new target are not: the framework tries for nearly four minutes, and then the app shows what the device says.
- **Somebody who turns the hot water on just after a boost** keeps it on. Only if the end got lost can the bridge not tell that from the boost, and sends the end again.
- **All apps together may start 20 boosts in a row,** and then one every 10 minutes, as each is written to the flash. More than that gets "busy".
- **Home Assistant turns the hot water on before it boosts it.** What it was before is therefore always "on". Hot water that was off by hand goes to its schedule afterwards, and without a schedule it stays on.

**When a manual change ends** is the framework's setting. Matter has a part of it, which this bridge does not have: a thermostat can hold its target against the schedule, for 1 to 1440 minutes or until changed (`TemperatureSetpointHold` and `TemperatureSetpointHoldDuration`, both optional, `Thermostat.xml` of the data model 1.6.1) **[D]**. "At the next block" has no place in it. This note said until 2026-12-30 that the standard had nothing of the kind, which was wrong. A default with a time, and a boost on the framework's timer, are designed ([`integration-api.md`](integration-api.md), "Step 4: targets and modes").

Matter gives the limits of 5 to 25 °C that the framework has, passes each change on, and returns the framework's answer. A valid change counts as done once the framework has it, even if a TRV cannot be told yet.

## Events

An event is a numbered note that something happened. The values say how things are now. The events say what happened, and in which order, also to an app that was away for a while.

| What happened | Event of the standard | Who can have it |
| :--- | :--- | :--- |
| The bridge started | `StartUp`, with the software's version | Every app that may look |
| Why it started: power, a short drop of the supply, the watchdog, its software, or not known | `BootReason` | The same |
| A zone, device or the hot water can no longer be reached, or can again | `ReachableChanged` | The same |
| A boost was accepted, also one during a boost, with what the app asked for | `BoostStarted` | The same |
| A boost is over, whatever ended it | `BoostEnded` | The same |
| Somebody changed an app's rules | `AccessControlEntryChanged`, with who did it but not the rule itself, which the standard allows | That app alone, if it may manage |

- **The last 16 are kept, in memory.** A restart clears them.
- **A number is never used twice.** Apps skip numbers that they have had. The table in the flash has a number that is not in use yet, 64 ahead, and no event is told before the flash has a number above it. That is one more writing after each start and for about every 32 events. All of them together may have 20 writings in a row, and then one every 10 minutes. Until then the events wait.
- **The time is counted from the bridge's start,** as the standard allows. Matter has no clock from the framework. It begins again after 49.7 days, so the numbers give the order and not the time.
- **One app can push out the others' events,** as each boost during a boost is one more. It needs the right to manage the hot water. The values are still told at once.
- **They are told as soon as a change is,** whether the app marks them as urgent or not.
- **A device that is quiet when it is added** is no event. A boost that began before a restart ends with one after it, also if its end was told already and had not arrived yet.
- **An app has three paths for each subscription,** for values and events together, which is the standard's least.
- **Home Assistant** does nothing with the events of the hot water (S1, `water_heater.py`, `event.py`) **[D]**.

## Readings, battery and quiet devices

- **Temperature and humidity** come from the zone's measuring device. Before the first report the value is empty, which the standard allows.
- **Heating now** is shown from the zone's `heating`.
- **Battery** is the framework's percentage and its low mark. Until a device has reported it, the percentage is empty. The framework itself says 100 % then. A wireless receiver has no battery, and is not shown.
- **A quiet device** is shown as not reachable, and Home Assistant then shows its entities as unavailable (S1, `entity.py`) **[D]**. A zone is not reachable only when all its devices are quiet. Otherwise one flat battery would stop the owner changing a zone that still works.

**When a device is quiet is the framework's rule,** the same for every protocol: nothing was heard of it for 90 minutes (`local-apps.md`, "C. Is a device quiet?"). After a restart nothing is known for a while, and that shows as reachable. An app can still set a zone that is quiet, and the framework takes the change or refuses it. The hot water goes by the device that switches it, such as the receiver at the tank.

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
  O->>H: Types the code
  H->>B: Finds the bridge and proves it knows the code
  H->>B: Gives the bridge a certificate for this app
  Note over B,H: Encrypted from here on, and kept over a restart
```

- **The setup code is new each time** and random, and only the config page shows it. It works for one app and at most 15 minutes. The page is not encrypted, so someone already on the home network could read it in that time.
- **Adding another app** works from the first app's own "share" as well. The bridge takes five.
- **Removing an app** works from that app. The config page can also remove one, for an app that is lost.
- **No standard code is used in a real bridge.** The public test code is for tests on a computer only.
- **The bridge's reset button removes all apps.** Released after 10 to 20 seconds, it clears them and nothing else, as it does for HomeKit. Held for 20 seconds it is the factory reset, which clears them too, in every image.
- **After an update from HomeKit's image nobody can pair for the first minute or so.** The bridge keeps HomeKit's data until it is sure of the update, and Matter's storage says "not yet" so long (`local-apps.md`, "Resets"). "Add an app" then says that the bridge is busy. It can take up to 10 minutes a try if the bridge is not healthy. Matter waits, answers no app and shows no code (`tests/host/test_matter.c`, `test_records_wait()`, 12 minutes) **[V host]**. An update from one Matter image to another does not wait.

## Several apps and a restart

**An app here is a whole system,** such as Home Assistant or Apple Home, and not each phone. The standard asks every device to take at least five (S3). Each has its own certificates, its own name and its own rules, and cannot see the rules of another.

**On the config page** the Bridge tab has the apps (`local-apps.md`, "B. Apps on the config page"). The bridge lets nobody pair by itself, also not at its first start. A new app comes in with the code of "Add an app", or from an app that is there, through its "share", for as long as that app says. Only one can be let in at a time.

| What the owner does | What happens |
| :--- | :--- |
| "Add an app" | A new code for 15 minutes. It takes the place of a window that an app has open. While another app is in the middle of pairing the bridge is busy. With five apps there is no space |
| "Stop" | The code no longer works, also if its time is up while an app still pairs. An app that has begun to pair with it and has not finished is gone too. A window that an app opened stays, as the page does not show it |
| "Remove" | The app can do nothing more from that moment, also with a message that is half done. Its connections end, and a window that it opened for another one closes. What it had set stays |

- **An app shows once its pairing is finished,** and under the name that it gives itself. One without a name shows as "App 2", by its number.
- **An app can close any window,** also the owner's or another app's. The standard gives every app that manages the bridge this right.
- **The code is on the page alone.** It is not in the log, and it is gone after a restart.

**Rules.** An app's rules say which of its controllers may read, change or manage. An app has room for four rules, each with four controllers and three targets. A target is a part of the bridge, a kind of function, or both. A new list counts only once all of it is there and stored, and a list with a fault in it changes nothing. So a power cut in the middle leaves the old rules or the new ones.

**Connections.** There are 15 for all apps, and one more for pairing. When a new one finds no room, the app with the most connections loses one. So one app cannot push out the others. One app connects at a time, and the others try again by themselves.

**After a restart** each app is there again with its rules. It connects and subscribes anew by itself, as it does with any device. The bridge answers apps only once the framework has its device list, at the latest after 10 seconds. Before that an app would see its devices gone, and might forget them.

| What happens | What the bridge does |
| :--- | :--- |
| The power goes while an app pairs | The app is there only if the pairing was finished. Else nothing of it stays |
| The power goes while an app is removed | It is removed, or it is still there and can be removed again. This is a moment of well under a second, on the page too **[I]** |
| Storage cannot keep a change | The app is told that it failed. For the table of endpoints and for a removal the bridge tries again every 5 seconds. An app that was removed on the page shows there again until it is erased |
| A new zone or device comes | 32 endpoint numbers are kept in storage ahead of their use, so no number is ever given twice, also after a power cut |

**The bridge will not be certified.** It uses the public test certificates, and each app treats that in its own way:

| App | What the owner sees |
| :--- | :--- |
| Home Assistant | Pairing fails until the Matter Server app's option for test certificates (`enable_test_net_dcl`) is turned on. It is off by default (S4) **[D]** |
| Apple Home | Asks whether to add an "uncertified" accessory (S2) **[D]** |
| Google Home | Asks the same (S2). Tasmota's guide says the vendor and product must first be registered in Google's developer console (S5) **[D]**. The two differ, so it has to be tried |
| Alexa | No special step (S2) **[D]** |
| SmartThings | Reports differ. To be tried |

## One message to many zones

An app can put zones and the hot water in a **group**, and then set all of them with one message. "Everything to 17" reaches 16 zones at once instead of one after another. The standard asks this of thermostats (S3) **[D]**. Home Assistant has no use of it that I know of **[I]**. It is there for other apps.

```mermaid
sequenceDiagram
    participant A as App
    participant B as Bridge
    participant R as Zones
    A->>B: A key, and which group uses it
    A->>B: Lounge and Kitchen are in the group
    A->>B: A rule: the group may set zones
    Note over A,B: later, once and to nobody in particular
    A--)B: "Group: target 21"
    B->>R: Lounge 21
    B->>R: Kitchen 21
    B->>A: The usual report of what changed
```

- **Nobody answers such a message.** It is sent once, and can get lost on the way. An app that watches the zones sees from the reports whether it worked.
- **What a group can do:** set a target, make zones and hot water over OpenTherm warmer or cooler, and turn zones and the hot water off or on. For the last the standard wants a rule with more rights. A target for the zones does not touch the hot water. It cannot change a schedule, boost the hot water, change a name, a rule or a group. The app must also have a rule that lets the group do it.
- **TRVs, wall thermostats and sensors are in no group.** Their zone is.
- **A zone that is deleted leaves its groups.** What comes in its place is in none.
- **They stay over a restart,** with their keys. An app that is removed takes its groups with it.
- **While the bridge works on something else,** which can take a few seconds when an app pairs, it keeps one such message for later. More of them in that time are lost.
- **Up to four senders are heard for each app.** A fifth is not, until the bridge restarts, as forgetting one of the four would let anybody send its old messages again.

| Limit for each app | | The standard's least |
| :--- | ---: | ---: |
| Groups | 4, and 8 for all apps together | 4 for each zone |
| Sets of keys, and the one for connecting | 3, and 4 for all apps together beside those for connecting | 3 |
| Changes to groups, all apps together | 120 in a row, then one every 10 minutes | none |

So zones can be in four different groups for each app in all, where the standard would let each zone have its own four. A group's name is not kept, which the standard allows. The places are shared, as few apps use groups: two apps can use them in full, and a later one is told that there is no room. That halved the memory for them. Naming many groups at once can take up to five of the 120 changes.

## What stays on the config page

- Zones, which device is in which, the measuring device, each zone's controller, and all boiler settings.
- The time zone.
- "Add an app", and the list of apps with a way to remove one.
- Schedules for zones and hot water: built on the config page (`schedule-page.md`).

Pairing a TRV stays with the bridge's button, and firmware updates with the update tool. Nothing here depends on Matter 1.7 ("Matter 1.7").

## Weekly schedules

### Who can write them today

| App | Can it edit a thermostat's Matter schedule? |
| :--- | :--- |
| Home Assistant, Matter Server app 9.4.0 | **Yes, since 17 December 2026.** Its web page has a Thermostat panel that makes, edits, removes and activates schedules (S4) **[D]** |
| Home Assistant's climate entity | No (S1) **[D]** |
| SmartThings | No. Its thermostat driver does not mention them (S6) **[D]** |
| Google Home, Alexa | Their public pages list thermostats and do not mention it **[I]** |
| Apple Home | Apple's programming interface has the calls. I found no sign that the Home app uses them **[I]** |

The Home Assistant page is a technical one, opened from the Matter Server app and not from the zone. The Alexa, Apple and SmartThings pages could only be read through a search engine, so those answers are weaker, apart from the SmartThings driver, which was read.

Few devices have been tried with it. One public report, on an IKEA TRV, had the schedule stored and then not run (S7) **[D]**.

### Fitting the two kinds of schedule together

| Matter | The bridge | Solution |
| :--- | :--- | :--- |
| A list of changes, each with its days, time and target | Day programs that cover the week, each starting at midnight | Matter turns one into the other. Midnight gets the last target of the day before. An app is not shown that block, unless the target changes there |
| A day may have no change, and goes on with the day before (S3) | Every day has a program | The day gets one block, at midnight |
| Targets in hundredths of a degree | Targets in tenths | Rounded to the nearest tenth |
| Days start at Sunday | Days start at Monday | Shift the days |
| Off is a mode on a change | Off is the target 0 | Translate |
| Several schedules to choose from | One for each zone and for the hot water | `NumberOfSchedules` is 1 |
| Its own limits | 12 blocks a day, 84 a week | Give those as Matter's limits. The added midnight block counts too, so a day with 12 changes and none at midnight is refused |
| A change can point to a preset | Targets only | Refuse those |
| A schedule needs at least one change (S3) | A zone may have none | Show an empty list |
| The active schedule cannot be removed | It can be cleared at any time | Works from Matter after a manual change, and at any time on the config page |
| Written in one step, with an answer | Saved a moment later, or `BRIDGE_BUSY` | Answer once the framework has read the new week back from the flash. If it has another one, the app hears of a failure |
| Needs no time zone | Refuses a schedule without one | The app gets an error. Set the time zone on the config page first |

Reading back gives the same week, though perhaps with days grouped differently than they were written.

**Set the time zone first,** on the config page under Bridge. Until then the bridge takes no schedule from anyone. The Matter Server app then says "the thermostat ended or refused the edit, try again", as Matter has no words for the real reason.

### How an app changes a week

An app says that it begins, sends the whole week, and commits. The old week stays until the commit, and also if anything goes wrong.

```mermaid
sequenceDiagram
  participant App
  participant Matter
  participant Framework
  App->>Matter: Begin, for up to 30 seconds
  App->>Matter: The whole week
  Note over Matter: Turned into day programs and kept in memory
  App->>Matter: Commit
  Matter->>Framework: bridge_schedule_set()
  Note over Framework: Checks the week, then writes it to the flash
  Matter->>Framework: bridge_schedule_get(), until it is not busy
  Matter->>App: Saved, or why not
  Matter->>App: Every other app is told of the new week
```

- **One edit at a time in the whole home.** Another app that begins is told "busy". An edit ends after 30 seconds at most, and at once when its connection, its app or its zone goes.
- **An app and the config page at once** give one week or the other, never a mix. The last one to save wins, and the app is told of a failure if the page's week is the one that stayed.
- **It needs the right to manage** (S3). An app that may only look, or only set a target, cannot change a week.
- **The schedule that a zone or the hot water follows cannot be removed** by an app, nor replaced by a "new" one. It can be changed. After a manual change it can be removed too. In a boost over the mode "Schedule" it counts as followed.
- **The flash is protected.** All apps together may save 60 times in a row, and then once every 10 minutes. More than that gets "busy".
- **A week that cannot be read** from the flash is reported as an error and never as "no schedule".

| What is wrong | What the app is told |
| :--- | :--- |
| A preset, a name, cooling, a target out of range, no day or "away", two changes at once | `CONSTRAINT_ERROR` |
| More than 12 blocks in a day, or a second schedule for the zone | `RESOURCE_EXHAUSTED` |
| Nothing was begun, it took too long, the active schedule would go, or no time zone is set | `INVALID_IN_STATE` |
| Another app is at it, or there were too many saves | `BUSY` |
| The schedule's handle is not this zone's | `NOT_FOUND` |
| The flash failed | `FAILURE` |

**Two small differences from the standard (S3).** A zone's schedule keeps its handle when it is removed and made again, where the standard wants a new one each time. A zone has only one, so nothing can be mixed up, and what an app stored to activate it goes on working. And a removal is answered at once, as `bridge_schedule_clear()` has no later answer. If the flash then fails, every app is told again of the week that is still there.

### Recommendation

**Built, by the owner's decision of 25 December 2026,** before the first run on a bridge. Editing schedules from an app is the main reason to offer Matter as well as HomeKit. It costs 4 KB of flash, and the image even takes a little less memory than before, as a table that was kept for it since M1 got smaller.

**Schedules on the config page stay** (`schedule-page.md`). They work with any app, and need no Home Assistant. Both show and change the same week.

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

**Left out on purpose:** updates over Matter and faster reconnection.

## What Matter asks of the framework

The owner agreed to A, B and C in principle (24 December 2026). **All three are built,** and are in this branch since 25 December: `local-apps.md` has their design. What follows is what Matter asked for. C is in use since M3, A since M4 and B since M5. D was about the hot water, and is not needed.

### A. A place for larger records

| | What Matter needs |
| :--- | :--- |
| Records | 16 places: three for each of five apps, and one for the table of zones and devices |
| Sizes | An app's root certificate, up to 400 bytes. The bridge's certificates and key for that app, up to 836. The app's name, numbers and rules, up to 400. The table, up to 340. **Each record up to 1,024 bytes, about 8.5 KB in all** |
| Writing | Replaces one record. After a power cut it is the old one or the new one, never a part. The data comes in up to three pieces, which stay in memory until it is done |
| Not waiting | Reading and writing answer "done", "not yet" or "failed". On "not yet" Matter calls again, so the network task never waits for the flash, and one is under way at a time |
| How long | Under 1 second for reading and 5 seconds for writing, as an app waits for the answer |
| Reading | Straight into the caller's memory, as a new connection reads the certificates each time |
| Removing | One record. And all of them on a factory reset and on "forget the controllers", over a power cut too, through `local_protocol_reset_request()` |
| How often | Only when an app is paired, removed or changes its rules, and when a zone or device comes or goes. No counter is written regularly |
| Secret | The records hold private keys. They must not show in a log, a backup of the settings or on the page |

The shape Matter calls today is `matter_port_read()` and `matter_port_write()` (`matter/include/matter_port.h`). The storage at that time held 3,680 bytes in all. The new area is one that the firmware writes, so it needs the safety review.

### B. A place on the config page

It should not know of Matter, so that another protocol can use it. All of it is only for an unlocked page.

| | What the page needs from the protocol |
| :--- | :--- |
| Show | The protocol's name. Whether the window is open, and the seconds left. While it is open, a code of 11 digits and the text for a QR code, up to 22 characters |
| Do | Open the window for 15 minutes, close it. Opening takes about a second, so the code comes with the next answer |
| List | Up to five apps, each with a number and a name of up to 32 bytes that the app chose. The name can be empty, and must be shown as text and never as HTML |
| Remove | One app by its number. It is gone at once for new connections, and from storage a moment later |

The code must not be in the page's log, and not be sent once the window is closed. Drawing the QR code in the browser is optional, as the digits are enough.

### C. Is it quiet?

| | What Matter needs |
| :--- | :--- |
| A device | One of three answers: heard, quiet, or not known yet. "Not known yet" is for the time after a restart, before a device had its chance to speak |
| A zone | Quiet only if every device in it is quiet. Not known yet if none was heard and one is not known yet |
| A change | The same notice that `bridge.h` gives for other changes, also when a device goes quiet by the clock alone |
| The limit | The framework's to choose, once for every protocol |

## What is measured

What it can do: be found over IPv6, pair five apps with a setup code each, make encrypted connections, let an app set its rules, keep all that over a restart, and remove an app. An app can read and watch each zone's temperature, humidity, target, mode, heating and name, and set the target, off or heat, the name and "follow the schedule". It can read, make, change and remove the zone's week. It can watch each device's temperature, humidity, battery and whether it is quiet, and watch the hot water, turn it off and on, set its target over OpenTherm, boost it and have it follow its schedule. The tables have their full size for five apps, 15 connections, 15 subscriptions, their rules, and 16 zones, 64 devices and hot water.

### Does it fit

| | Flash | Fixed memory | Heap free at rest |
| :--- | ---: | ---: | ---: |
| Free without Matter | 214,744 | 17,052 | 20,450 **[I]** |
| M1, with all tables at full size | -57,744 | -14,948 | 0 |
| Heap given back, 32 KB to 24 KB | 0 | +8,192 | -8,192 |
| M2, zones | -6,556 | -116 | 0 |
| The framework's new parts since then | -2,484 | -4 | 0 |
| M3, devices and hot water | -2,100 | -128 | 0 |
| The framework again: the Schedules tab, quiet hot water | -19,404 | -496 | 0 |
| Hot water that is quiet | -12 | 0 | 0 |
| M4, five apps kept over a restart | -7,496 | -1,400 | 0 |
| M5, the apps on the config page | -740 | -16 | 0 |
| M7, the fixes of the security review | -1,416 | -244 | 0 |
| The framework again: one area for every protocol's data | -764 | +1,632 | 0 |
| M6, weekly schedules | -3,860 | +104 | 0 |
| Messages to groups, and one longer message kept | -5,692 | -1,084 | 0 |
| Hot water as a water heater | -1,584 | -24 | 0 |
| The hot water's week | -792 | +4 | 0 |
| The framework again: what became of a command | -832 | 0 | 0 |
| The end of a boost is sent again | -128 | 0 | 0 |
| Events | -2,472 | +112 | 0 |
| The framework again: a block that waits, and what a boost does with it | -128 | 0 | 0 |
| The framework again: hot water over OpenTherm | -1,860 | -32 | 0 |
| Its temperature in an app, and "Off" in a boost sent again | -728 | -8 | 0 |
| Four messages to groups kept while the bridge is busy, not one | -140 | -452 | 0 |
| Each app that leaves is noted until the network is told | 0 | -64 | 0 |
| **Free in the image now** | **97,812** | **8,080** | **12,258** |
| The highest use of the heap: cryptography 3,456, an update 1,024 | 0 | 0 | -4,480 |
| **Left with full features** | **97,812** | **8,080** | **7,778** |
| **Needed to pass** | **20,480** | **4,096** | **2,048** |

Flash and fixed memory are read from linked images **[V build]**. The image is `SERVER_MODE=none MATTER=1 BRIDGE_SEND=1` with an update key. Images without Matter do not change with it: up to M7 the default one kept its size to the byte. Since then it grew by 236 bytes of flash, as its factory reset clears the apps' keys too. `HOMEKIT=1` and the one with no server grew by the framework's own new parts alone, by 832 and 2,368 bytes of flash up to M3. M4, M5 and M7 change neither.

Nothing is an estimate any more. For M6 32,260 bytes of flash and 584 of memory were kept, which was far too much: its table was in the image since M1, and is a little smaller now. The framework's own growth since M1 is a line of its own: quiet devices, and the part of the config page for apps. The framework's records for larger data are only in an image that asks for them, as `MATTER=1` does since M4. They count in the line of M4.

The heap at rest is worked out from the code and not read on a bridge **[I]**. An older bench figure agrees.

### The tables

| | Bytes | The design's estimate |
| :--- | ---: | ---: |
| 3 message buffers | 3,780 | 3,840 |
| 16 connections and one for groups, 112 each | 1,904 | 2,020 |
| Rules, 256 for each of five apps | 1,280 | 1,200 |
| Storage: one record's copy and the request | 480 | 0 |
| The framework's records | 196 | 0 |
| 15 subscriptions, 64 each | 960 | 1,440 |
| A week that is being edited, and one that is being read | 586 | 970 |
| A list of rules while it is written | 264 | 0 |
| Five apps, 160 each | 800 | 720 |
| One pairing or connection being made | 760 | 1,800 |
| Setup code, undoing a failed pairing, and the like | 550 | 420 |
| Events, the last 16 | 264 | 512 |
| What has changed | 419 | 600 |
| Zones, devices and hot water | 522 | 440 |
| Long reads under way, one for each app and one more | 868 | 300 |
| 2 short messages and 4 longer ones kept while the bridge is busy | 768 | 0 |
| 8 groups, 4 sets of keys and 8 senders | 552 | 0 |
| 8 conversations | 192 | 320 |
| Being found | 124 | 300 |
| IPv6, multicast and the rest | about 2,700 | 2,568 |
| **All** | **about 18,200** | **17,450** |

### The network task's stack

It has 6 KB, and HomeKit needed 1 KB more. **Matter needs no more.**

| | The deepest step | Matter's part | With the task's own part |
| :--- | :--- | ---: | ---: |
| Pairing | The app's certificates are checked | 2,284 | 2,950 |
| A new connection | The same, for the app's signature | 1,748 | 2,420 |
| All other messages | Reading the weeks of all zones | 1,700 or less | 2,370 |

The numbers are those with groups built, with five apps, 16 zones and full weeks written and read by all of them. The first two are the same as in M7. Up to M5 pairing took 2,500. What the page asks for is only noted at that moment, and Matter does it in its own next step. The ones up to M3 were too low, 2,004 for pairing, as the compiler had moved a part of the work into the measuring program, where it was not counted. Matter's part comes from recorded runs, played again on an emulated Cortex-M4 with the bridge's compiler options **[V host]**. The emulated bridge sent the same bytes as the program on the computer. The task's own part is added from the image: 464 bytes of the task, and about 204 for a switch to another task **[I]**. A line for the log takes about 1 KB, but not in those steps. So about 3.1 KB stay free. What the framework itself needs to carry out a change is not in these numbers, as the recorded runs use a pretend home. A change would need about 1 KB more there than here to reach the depth of pairing. The heap's highest use, 3,456 bytes, was measured in the same way.

### How it was tested

How to start the runs with real apps, and how long each takes, is in [`tests/host/matter/README.md`](../tests/host/matter/README.md).

- **Against real controllers,** in a Linux of their own with IPv6: Home Assistant's Matter server 1.6.2, with its option for test certificates, and the official SDK's Python controller 2025.7.0. Both pair and read, and the official one also connects again and removes the bridge.
- **Messages to a group,** `tests/host/test_matter_group.c`: 30 tests, with keys and results from the official SDK's own tests, 16 zones and the hot water by one message, each byte of a message changed, old messages, two apps, and power cuts. The official controller set up a group in the virtual machine and set two zones and the hot water by real multicast, and the bridge sent nothing back but its usual reports **[V host]**.
- **Events,** `tests/host/test_matter_event.c`: each kind with all that it says, each way a boost ends, an end that got lost, rules that no other app hears of, reads from a number on, long reports, paths that are refused, a flash that fails or is slow, and restarts at any moment, after which no number came twice.
- **Under random bad messages (M7),** `tests/host/test_matter_random.c`: messages that the tests really send, with bytes changed, cut, repeated, mixed or too long. They come from an app that may do everything, one that may only look, one that is pairing, and a stranger who also sends old messages again. Address and undefined-behaviour checkers are on. Whatever comes, the bridge gets to rest, only an app that may changes anything, no key is in an answer, and an app can still pair and connect. Every test run sends a few thousand of these inputs, and `test_matter_random <seed> <seeds>` sends more. The code as it is had 225,000 inputs of up to ten steps, and about 50,000 more from a tool that looks for new paths by itself (libFuzzer), with no fault **[V host]**.
- **Under attack (M7),** `tests/host/test_matter_attacks.c`: one test or more for each finding of the review ("Security review").
- **At the bridge's speed,** with 350 ms added to each step, more than most take: about 23 seconds to pair with the official controller and 38 with Home Assistant's server, both on a slow virtual machine.
- **With zones, against the same two (M2).** A pretend home on the framework's own model starts with two zones. While the app watches, a temperature changes, a zone is made, renamed on the config page, renamed by the app, given a target, turned off and removed, and a new zone then takes its number. Each change reached the app: values within about 2 seconds, and a new zone or a rename right after it within 6, all with the 350 ms added to each step. The new zone got an endpoint of its own. A target of 30 °C was refused. After more than a minute of silence with Home Assistant's server the next change still arrived.
- **With devices and hot water, against the same two (M3).** The pretend home starts with two zones, a wall thermostat, two TRVs and hot water. While the app watches, a TRV's temperature and battery change, its battery gets low and is fine again, it goes quiet and is heard again, and the only TRV of a zone does the same. The hot water is switched from the app and from home, and renamed. A TRV is added, moved to the other zone and removed, another takes its place, and the hot water goes and comes back. Each change reached the app: values within about 2 seconds, and a new device within 6. The new TRV got an endpoint of its own, and the hot water its old one.
- **The water heater, against the same two.** Turned on and off by the app and at home, each of its modes, "Schedule" refused in words where there is none, and boosts that run out, are stopped or end by "off". The messages are the ones that Home Assistant's water heater sends, in its order. The empty water temperature was read as empty **[V host]**. What Home Assistant's server had stored was also loaded into its Matter integration (development version of 25 December 2026), with the one line and without it. With it, "high demand", "eco" and "off" sent the messages that the bridge had taken from the server **[V host]**. The official controller also wrote a week for the hot water and read the same one back, and one at 60 °C was refused, as a relay has it **[V host]**.
- **Hot water over OpenTherm, against the same two.** The pretend home changed to OpenTherm while they watched: the limits, a measured temperature of 48.12 °C, a target of 50 and one that is refused, and with the official controller a boost at 60 in which the target stayed 50, and a boiler with a limit of 60 **[V host]**. The boosts were also run over the framework's real code for commands and schedules with a pretend thermostat, 1,092 of them, where commands, answers or the thermostat were gone for up to 200 minutes. No loss of a few minutes left the hot water at the boost's temperature.
- **With a full home,** 16 zones, 63 devices and hot water: Home Assistant's server pairs, reads all 80 parts below the bridge (4,386 values), and a change arrives in 0.2 seconds. This run had only 20 ms added to each step.
- **In Home Assistant itself.** What its server had stored was loaded into the Matter integration of Home Assistant 2026.10.4. Each zone is a device with a climate entity: off and heat, 5 to 25 °C, humidity, and the preset "Schedule" where the zone has a schedule. Each TRV and wall thermostat is a device with its model, serial, temperature, humidity and battery, and the hot water was a switch then (it is a water heater now). A quiet TRV shows as unavailable, and its zone, where another device still speaks, does not. The messages that it sends for a target, off and both presets are ones that the tests cover. This was not one live run, as the server and Home Assistant were tried one after the other.
- **With five apps and restarts (M4).** Four apps of the official controller, each with its own certificates, and Home Assistant's server as the fifth. Each is let in by one that is there already, about 10 seconds each. A change of temperature reaches all five in 1.6 seconds. Four set a target at the same moment, and all see the last one. Each has its own rules, with one to four of them. A second window at the same time is refused, and one app closes another's. The bridge's program was ended twice in the middle of a change of rules. Once the old rules were there and once the new ones, which the app had been told of. All five apps kept their number, and the zones their endpoints. All were connected and up to date after about a minute, half of which the official controller takes to notice. A new zone reached all, two apps were removed, and three were left, also after another restart. This run had 100 ms added to each step.
- **On the config page, in a browser (M5).** Chromium with the real page, the framework and Matter in one program, and two apps of the official controller. The owner unlocks the page, presses "Add an app", and the code shows after about 2 seconds. An app pairs with that code, names itself with characters that a browser could take for its own, reads a zone and sets it. A code that was stopped lets nobody in. A second app pairs, "Remove" asks first and "Cancel" keeps the app, and the app that is removed can set nothing more while the other goes on. The page has five tabs, as before. This run had 350 ms added to each step.
- **Weekly schedules from the app's own page (M6).** Chromium with the page of Home Assistant's Matter Server app and the config page side by side, over the framework and Matter in one program. Without a time zone the app shows its error and no week is made. With one, the week made in the app is on the config page, and is the active one. A change in the app, with other days and "off", shows on the config page, and a week saved on the config page shows in the app within 0.3 seconds. After a change by hand "Set active" brings the zone back to its schedule. Twelve changes a day with none at midnight are refused and the old week stays. "Remove" works after a change by hand only. This run had 350 ms added to each step.
- **A full home of weeks (M6).** 16 zones, each with 84 different changes, the most there can be, written by four apps of the official controller. Four that edit at the same moment get one edit at a time. All five apps, Home Assistant's server among them, then read all 16 weeks at once and get every change right. This run had 20 ms added to each step: a step for a week takes up to 0.5 million instructions, which is 5 to 10 ms on the bridge **[I]**. Reading them all took each app 12 to 14 seconds on a slow virtual machine. The first runs failed, and showed the last two faults in the list below. With 100 ms added to each step, far more than the bridge takes, an app could still lose a write; that was before the fixes and is not tried again.
- **Weeks on every test run,** `tests/host/test_matter_week.c`, for a zone and the hot water, over the framework's real schedules on a pretend flash: 400 random weeks from an app and 400 from the config page, both compared minute by minute with a second calculation of what they mean. Also full weeks, weeks that must be refused, steps in the wrong order, no time zone, two apps, the page saving at any moment of a commit, edits that are left, a zone deleted at any moment of a commit, a flash that fails or is slow, rights, reports, and a restart. The random messages have edits among them too. The finished code had 60,000 inputs, which wrote about 1,280 weeks that all were ones the framework takes, and 23,000 more from libFuzzer, with no fault **[V host]**.
- **On every test run,** `tests/host/test_matter.c`: public certificates and values of the SDK, an app that pairs and connects, lost messages, slow and failing storage, wrong codes, pairings that stop in the middle, and 26,000 random or damaged messages from the network. For zones also every value and change, changes in the middle of a long report, 15 subscriptions, apps that go away, and random messages to the zones. For devices every reading, a battery that is low by its level or its motor, moving, leaving and coming back, another device in the same place, quiet devices and zones, the hot water, and a full home. For several apps also five at once with 15 connections that all hear of a change, rules that are right, wrong, too many or cut into several messages, two apps that write rules at once, windows that an app opens and closes, storage that fails, and a restart: at rest, and with the power cut at each write of a pairing, of a change of rules, of a removal and of a new zone. For the config page also "Remove" at every point of connecting, of setting a target and of naming, and "Stop" at every point of a pairing: an app that is removed sets nothing more, and a pairing is there whole or not at all.

The tests found these faults, now fixed. Acknowledgements were lost while a long step ran, so that pairing stopped. Home Assistant's root certificate has the number 0, which was refused. An app that went away in the middle of a long read kept its place for good.

Several apps at once showed more of them:

- **While one app paired, another one lost its connection.** Checking certificates takes seconds, and the bridge did not hear the other app's short answers in that time. It keeps them now until it is free.
- **Two apps could wait for each other.** Both places for messages were waiting for answers that the bridge did not take in, as a third app's command needed one of those places.
- **A pairing or connection hung for up to a minute** when a message was lost and its repeat came after a later acknowledgement. All other apps waited too. The repeat is taken now, and an app that goes away while it connects holds up others for 20 seconds at most.
- **A third long read was refused as busy.** There is room for one of each app now.
- **An app's long message was dropped until the app gave up (found with M6).** The bridge works on one long message at a time, and trusts the app to send others again. The bridge asks for a second between tries, but said so only in its answers over mDNS. An app that connects from what it remembers used 0.3 seconds, and gave up after 2 to 4. The bridge says it in the first answer of each pairing and connection now, so the app goes on for about 7 seconds or more **[I]**.
- **Home Assistant lost a read while other apps read a lot (found with M6).** The short answers that the bridge keeps while it is busy were only known in one form. Home Assistant's server also puts the numbers of both sides in the head of a message, so its answers were dropped. All forms are kept now.
- **Home Assistant lost a read when the bridge had more to do (found with groups).** It asks five times in 8 seconds. With four other apps reading 16 full weeks at once, the bridge was at work each time and dropped it, as its message was one byte too long to be kept. One longer message has a place of its own now, which the short ones cannot take.
- **Messages to a group were lost while the bridge was busy (found with groups).** Each comes once only, and nobody hears that it is missing. The bridge kept one while it worked on another message, so further ones were lost: when an app connected, which is one message of about 1.1 seconds of work **[I]**, only one or two of four presses of "warmer" counted. It also happened with three messages right after each other. Four are kept now, in their order. A fifth is lost.
- **A waiting message could be overwritten when two apps were removed at the same moment (found by the reviewer).** The bridge tells the network that an app is gone, and put that together where a message can be waiting. It notes each app now, and tells of it once no message is there.
- **One of five apps that read a lot at the same time could give up (found with groups).** After each part an app says that it wants the next one. The bridge kept two such words while it was busy, so with five apps one of them could have bad luck each time. That word counts at once now, and needs no place.
- **An older target could win over a newer one.** Somebody who moves a slider while the bridge is busy sends several targets, and the ones that waited were not done in their order. The oldest is done first now.

### What is left out

- **New certificates for an app that is paired** (`UpdateNOC`). It is refused. The app can be removed and paired again. Doing it safely over a power cut needs one more record, and I know of no app at home that uses it **[I]**.
- **A kind of device as the target of a rule.** It is refused. A part of the bridge or a kind of function works.
- **How often the bridge has restarted.** It always says 0, as nothing counts it.
- **Another key for connecting.** An app can store keys for groups, but not replace the key that it paired with. It is told that there is no room.

### What only a bridge can show

- The lowest free heap and stack, in the log's `alive:` line.
- Multicast on the real Ethernet chip, and the radio's timing beside the cryptography.
- An address from a router's IPv6 network. The tests used only the local one that every IPv6 device has.

**The image must not be flashed.** The review of Matter is done ("Security review"), but the first run on a bridge is a step of its own, M8, and the owner decides it.

## Security review

On 25 December 2026 a separate reviewer, who had not written the code, read it and attacked it on a computer. It found nothing that stops the bridge for good, crashes it or gives a key away. What it did find is fixed, and it checked the fixes in three more rounds. R12 was fixed later, in the framework. The same reviewer looked at that fix, at its merge, at the weekly schedules (M6) and twice at messages to groups (G and H) afterwards.

| | What could happen in the home | What the bridge does now |
| :--- | :--- | :--- |
| R1, high | An app that another app had removed could set zones for 2 seconds more, and for as long as it kept the bridge busy | It has no rights from that moment, and nothing can put its removal off |
| R2, high | One small packet a second from any device at home kept all apps from connecting or pairing | A bad message is refused once and holds nothing. Whoever is silent for 4 seconds gives way to another address |
| R3 | An app opened a window with its own code, was removed, and came back with that code | The window goes with the app, and so does a pairing that began in it |
| R4 | Someone with the setup code could stay connected for good without finishing, and the page did not show it | 15 minutes in all. "Stop" and "Add an app" end it once the code's time is up |
| R5 | Junk messages kept a window open, and apps heard of no changes | Times run out between messages, and reports take turns with them |
| R6 | Wrong guesses of the code did not count if the guesser gave up in time | Each counts as soon as the bridge has answered it. After 20 the window closes |
| R7 | An app that was there could spoil another one's pairing, or add itself a second time and survive its removal | Only the one that began a pairing goes on with it, and what an app was adding goes with it |
| R8 | One packet of questions on the network cost the bridge an estimated 10 to 50 ms | About a tenth of that. Questions from outside the home network are not answered |
| R9 | An old message, sent again from elsewhere, moved an app's connection there | Only a new message does |
| R10 | If the flash failed, a removed app was off the page and came back with a restart | It has no rights, and the page shows it again until it is erased |
| R11 | An app that never stopped renaming itself or a zone could wear the flash out in days | Each app can make 20 such changes in a row, then one every 10 minutes. Names of zones and pairings that the owner did not start also have a limit for all apps together: 20, then one an hour |
| R12 | Going from an image with Matter back to one without left the apps' keys in the flash, also after a factory reset there | A factory reset clears them in every image, and so does a change to HomeKit's image once that update is confirmed (`local-apps.md`, "Resets") |
| W1 | With many zones and a slow flash, an app that read all weeks at once missed some, without an error and for good | Each zone's week has its own time. One that cannot be read is told again 30 seconds later |
| W2 | An app went on showing a week that it had sent and never saved, if something else about the schedule changed in between | It is told again of the week that there is |
| G1 | With more than ten senders to groups, old messages worked again | Four senders for each app, and none is forgotten for another one |
| G2 | Forged messages took the place in which a message to a group waits | Only one with a right key gets it |
| G5 | An app was told that a group was saved when the flash had failed | It hears of the failure |
| H1 | After a power cut in the middle of a change, there could be more groups in the storage than places, and the last app's keys were read wrongly | Its keys are right. It loses its groups, and the log says so |

Those rounds found ways around some of the fixes, and mistakes in three of them. They are fixed too, and the table has the result. The random messages found one more fault, a wrong address that was worked out and never used.

**What was checked and is sound.** An app that may only look can change nothing. Each app's own rules hold. The keys are in no log line, not on the page and in no answer: all 221 messages that the bridge sent in a run with two apps were searched for them, 189 of them decrypted first. That the log and the page have none was checked by reading. A reset leaves every sector for apps empty. After a power cut in the middle of one, each app is there whole or not at all, and a second reset finishes it.

**What stays, as limits:**

- The config page is not encrypted. Someone who listens on the home network while the owner adds an app can read the code.
- The flash is not encrypted. Someone who opens the bridge can read the keys.
- Someone on the home network who sends many packets a second from several addresses can make a new app wait, 38 seconds at 5 a second and 158 at 20. An app that is connected goes on.
- An app that manages the bridge can use up the changes that all apps share, or keep "Add an app" busy. The owner can remove it on the page.
- An app that manages the bridge can also keep other apps from changing weeks, by beginning an edit again and again, or by using up the 60 saves. The config page is not held up.
- While a week is being saved the other apps wait. With a flash that never answers that is 10 seconds.
- Saving weeks as often as the limit allows would wear out their place in the flash in about 2 years **[I]**.
- If the power fails right after an app removed a week, the week can be there again.
- **K1, won't be fixed** (fork owner, 2026-12-25). HomeKit's keys from an image of before 25 December 2026 (before `ea472f7`) would outlive every factory reset, as that image kept them in the framework's own record and newer ones do not look for them there. No such image ever ran on a bridge, so there are no such keys.
- 20 wrong codes close the window, so anyone on the home network can close it. The standard asks for this.
- Whoever listens can send an app's first message again, and the bridge then sends up to 5 messages for that one.
- A reset that the power cuts short does not go on by itself. Apps that were not erased yet are still on the page, and the button has to be held once more.
- After a restart the bridge does not know which messages to a group it had. Someone on the home network who kept old ones can send them again then, each of them once and in their order, until the app has sent a newer one. They set the group as they did the first time, for example zones to 21, and nothing else. The standard's way for messages that nobody answers allows this **[D]**.
- The timing on the real chip, and a flood on its real Ethernet, are not measured.

## Budget

This is the estimate from before M1. "What is measured" replaces it.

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
| Zones, presets, schedules | 12 | Estimate |
| Sensors, battery, hot water, names | 8 | Estimate |
| Storage, tables, test certificates | 11.5 | Estimate |
| **Total** | **130.6** | |
| **With half as much again on every estimate** | **180.4** | |

Flash is comfortable. **Memory is the risk.** It does not fit in the fixed memory alone, so it depends on giving heap back.

## Steps

Each step ends with its tests passing and new sizes in this file.

| | What is built | How it is tested |
| :--- | :--- | :--- |
| M1, **built** | IPv6, pairing and encrypted connections only, for one app | On a computer, against Home Assistant's Matter server and the official test tool, and measured in the bridge's image. **Then stop, and show the owner the numbers** |
| M2, **built** | Zones: read, change, subscribe, and endpoints that are never reused | The same, with a pretend home. Zones made, renamed and removed while an app watches |
| M3, **built** | Devices, battery, quiet devices, hot water | The same |
| M4, **built** | Five apps with their access rules, 15 connections and subscriptions, kept over a restart | Five controllers at once, and a restart in the middle of a write |
| M5, **built** | "Add an app" and the list of apps on the config page | In a browser on a computer |
| M6, **built and reviewed**, after M7 | Schedules | From the Matter Server app's page. The translation is also tested with random weeks, both ways |
| M7, **done** | Security review and random bad messages | A separate reviewer, before anything is flashed |
| Group messages, **built and reviewed** | One message to many zones | With the official controller over real multicast, and by random bad messages |
| M8 | A first run on a bridge | After the safety review, on channel 16 near a live network |

**M1 passes if,** with full features added up again from what was measured, 4 KB of fixed memory, 2 KB of heap and 20 KB of flash stay free. It passes, and still does with everything built.

**What needs no hardware:** all of M1 to M7, as the stack runs on a computer, and the sizes come from linking. **What only a bridge can show:** the radio's timing beside the cryptography, multicast on the real Ethernet chip, and the lowest free heap and stack.

## If it moves to the ESP32-S3

The same `matter/` folder would run there, with another port, so M1 is not wasted. The official stack is the other choice:

- esp-matter `release/v1.6` is the newest that recommends ESP-IDF 5.5. `release/v1.6.1` recommends 6.0 (S9) **[D]**. The board uses 5.5.7.
- **It cannot do schedules yet.** Issue 923, from 2024, was about the older weekly commands and is closed. Issue 1929 is the one that matters and is still open: reading gives an empty list, and writing gives "not implemented". A fix is under review (S9) **[D]**. The official project has had schedules since October 2026 (S10) **[D]**.
- Matter runs on the first core, as the radio has the second (`esp32-radio.md`). Changes would then be handed to the framework's task through a queue.
- An image with Matter sets `BRIDGE_RECORDS` to 1 and `BRIDGE_PROTOCOL_KVS` to 0 in `boards/esp32s3/CMakeLists.txt`. Both at 1 do not compile.

## Matter 1.7

**Nothing is built for it, and the direction stays as it is.** Read on 29 December 2026, by comparing the public data model of 1.7 with 1.6.1 and 1.4 (S11). That lists the parts and their rules, not the standard's text. No announcement or date for 1.7 was found, so it is treated as a draft that can change.

### What it has for a thermostat

| Part | Since | What it would be here |
| :--- | :--- | :--- |
| Sensors: a list of them, which ones count, and a schedule for them (`Thermostat.xml:119`, `:670`, `:1204-1251`) **[D]** | 1.7 | "Measured by" in an app, see below |
| "Thermostat Mode", with tags such as Vacation, Night and Low energy (`Mode_Thermostat.xml:82-88`). Optional **[D]** | 1.7 | Overlaps with presets. Wait for what the apps use |
| `CriticalFreezeProtection`, a yes or no that can only be read (`Thermostat.xml:1190`) **[D]** | 1.7 | Could show that frost protection is at work **[I]** |
| Events of the thermostat: provisional in 1.6 and 1.6.1, no longer in 1.7 **[D]** | 1.6 | Optional, and not needed |
| Suggestions: an app suggests a preset for 30 minutes to 24 hours (`:1312-1337`). The thermostat can say why it does not follow, such as a hold (`:1183`). Only with presets (`:114`) **[D]** | 1.6 | An app says that people are away, and the zone decides, as with "follows away" ([`integration-api.md`](integration-api.md), "Home and away") |

Away is still told to each thermostat: no state for a whole home that is empty was found. Schedules and the kinds of preset are unchanged from 1.6.1, and so are the parts for a bridge.

### Sensors of a zone

Zones and devices are separate here ("How the home shows in Matter"), and that is what 1.7 links: an entry of a thermostat's list can name the endpoint of a sensor.

| In 1.7 | Here |
| :--- | :--- |
| `Sensors` and `AvailableSensorHandles` | The zone's devices, with the temperature sensors they have already |
| `EnabledSensorHandles` | "Measured by", which only the config page shows and changes today |
| `SensorSchedule` | Nothing. It may be possible to keep none, as the data model sets no least number (`:1244`) **[I]** |

- **The zone stays the only thermostat.** A TRV in the list is a sensor. TRVs with controls of their own are possible in every version, but all devices of a zone share one target, so an app would show several controls for one thing.
- **One device measures here, and Matter allows several.** The bridge would take exactly one and refuse the rest. How apps take that is not known.
- **Sensors of other makes** can be named too. The bridge would have to read them and pass the value on. Left out.
- **It can be added later** with no change to any endpoint, so no automation breaks.

### With an older app

**All that the bridge does today should go on working.** This is from the data model and was not tried with an app **[I]**. The new parts are optional, and an app that does not know them does not show them. What 1.7 removed since 1.4 is setback, the first kind of weekly schedule and a few others, and the bridge has none of them (`matter/mt_zone.c:35-53`).

1. **Nothing that is needed goes only into a new part.** "Measured by" stays on the config page, and away is a preset.
2. **What the bridge does by itself shows in the old parts too.** If it follows a suggestion, the target and the active preset change with it.

**The bridge says that it is a device of 1.4** (`matter/mt_root.c:194`). It stays so until a part of a newer version is wanted.

- **Single newer parts on 1.4** would be less work, but not by the standard, and an app may ignore them **[I]**.
- **To say 1.7,** the bridge must meet all of its rules. Among them are three commands for its certificates that 1.4 does not have (`OperationalCredentialCluster.xml:537-575`) **[D]**. Test first that Home Assistant and the official controller accept the higher number.

**Look at it again** when 1.7 is final and an app uses one of these parts.

## The owner's answers

Q1 to Q5 are of 24 December 2026, Q6 to Q8 came after M1.

| | Question | Answer |
| :--- | :--- | :--- |
| Q1 | Start M1? | Yes, with the network task's stack in the budget and all tables at full size. Then stop and show the numbers |
| Q2 | Should the framework get A, B and C? | In principle yes. The framework session builds them once M1 has passed |
| Q3 | Is hot water as a switch enough? | Yes, for now. **Then: a water heater, by the standard** (25 December 2026), with its week (26 December 2026) |
| Q4 | Are Matter schedules built? | Yes, last. The Schedules tab on the config page is built since (25 December 2026), and the owner decided again: yes, now, before M8. Editing schedules from an app is the main reason to offer Matter as well as HomeKit |
| Q5 | Is it fine to leave out group messages? | For now (see Q8) |
| Q6 | Start M2? | Yes, tested against Home Assistant's Matter server as well as the official controller, with a zone made, renamed and removed while the app watches. Then stop and show the result |
| Q7 | Who builds A, B and C? | The framework session, on `framework-library`, design first. They are not built on `matter` |
| Q8 | Group messages after M1? | Not for now. They stay in the budget, and the owner decides after M6. **Then: build them, before M8** (25 December 2026) |
| Q9 | M6 or M7 after M5? | M7 first. M6 after it and before M8 (25 December 2026) |

## Sources

| | What | Version read |
| :--- | :--- | :--- |
| S1 | [Home Assistant's Matter integration](https://github.com/home-assistant/core/tree/dev/homeassistant/components/matter) | `fbfbe487` |
| S2 | [matter.js, overview of the apps](https://github.com/matter-js/matter.js/blob/main/docs/ECOSYSTEMS.md) | 24 December 2026 |
| S3 | [The standard's data model, 1.6.1](https://github.com/project-chip/connectedhomeip/tree/master/data_model/1.6.1): `Thermostat.xml` (cluster and device type), `OnOffPlug-inUnit.xml`, `BasicInformationCluster.xml`, `OperationalCredentialCluster.xml` | `5a205d1e` |
| S4 | [Matter server](https://github.com/matter-js/matterjs-server) 1.6.2, `CHANGELOG.md:23` and `README.md`, and its [Home Assistant app](https://github.com/home-assistant/addons/tree/master/matter_server) 9.4.0, which contains it | `9df552b1` |
| S5 | [Tasmota on Matter](https://github.com/tasmota/docs/blob/development/docs/Matter.md) | 24 December 2026 |
| S6 | [SmartThings drivers](https://github.com/SmartThingsCommunity/SmartThingsEdgeDrivers), `matter-thermostat` | 22 December 2026 |
| S7 | A public gist by MaxRink on the IKEA LILJEBAGGE TRV | 5 and 6 December 2026 |
| S8 | [rs-matter](https://github.com/project-chip/rs-matter), `README.md:77-78` | 24 December 2026 |
| S9 | [esp-matter](https://github.com/espressif/esp-matter), its release branches' `README.md`, issues [923](https://github.com/espressif/esp-matter/issues/923) and [1929](https://github.com/espressif/esp-matter/issues/1929) | `8d5d1267` |
| S10 | [connectedhomeip, change 73700](https://github.com/project-chip/connectedhomeip/pull/73700) | Merged 16 October 2026 |
| S11 | [The standard's data model, 1.7](https://github.com/project-chip/connectedhomeip/tree/master/data_model/1.7), beside `1.4`, `1.6` and `1.6.1`: `Thermostat.xml`, `Mode_Thermostat.xml`, `OperationalCredentialCluster.xml`, and the device types | `8f6d273` |
