# What controls the heating and the hot water

How the parts of a home's set-up relate (fork owner, 2026-12-24). This is the model and the plan. What is built and what is not is under "Plan".

Marks as in the other notes: **[D]** documented in a repo or by tado, **[I]** our own inference or choice, **[owner]** told by the fork owner. "Help N" is `https://support.tado.com/en/articles/N`.

## In short

- **Measuring a room and controlling the heating are two jobs.** A wall thermostat can do either or both. How it gets its power says nothing about it **[owner]**.
- **A wireless receiver has two switches,** one for the heating and one for the hot water. It takes the place of the heating and hot water programmer **[owner]**, help 4582310 **[D]**. A home has one at most (help 3403673) **[D]**.
- **A wall thermostat can switch the heating, its own zone's valve, or nothing.** Which one is the owner's answer.
- **The heating is set up once,** apart from zones and devices. Zones change now and then.

A **zone** is one or more devices that share a target. tado calls it a room, as do the help pages cited here. "Room" below is a real room of the house ([`pairing-journey.md`](pairing-journey.md), "What the page says").

## How it hangs together

```mermaid
flowchart TB
  subgraph once["Heating, set up once"]
    H["Heating<br/>boiler, zone valve or building's supply"]
    W["Hot water tank, if any"]
    Z["Zone Controller<br/>receiver or wall thermostat"]
    Z -->|switches| H
    Z -->|"one of them switches"| W
  end
  subgraph zones["Zones, changed now and then"]
    R["Zone"]
    M["Measuring device<br/>TRV, sensor or wall thermostat"]
    T["The zone's other devices"]
    M --- R
    T --- R
  end
  R -->|"calls for heat, or has none"| Z
```

The two parts meet in one place: which Zone Controller a zone calls.

## What belongs to what

| Belongs to | Settings | How often |
| :--- | :--- | :--- |
| Home | Which devices control the heating, whether there is a hot water tank and what switches it, the time zone | Once |
| Zone Controller | How it is connected ([`boiler-connection.md`](boiler-connection.md)), and for OpenTherm the highest water temperature or none | Once |
| Zone | Name, measuring device, Zone Controller or none, schedule, when a manual change ends | Now and then |
| Device | Its zone, its temperature offset | Now and then |

## A wall thermostat

| Where it is | What it does |
| :--- | :--- |
| In a zone with no TRV | Measures the room and calls for heat, through whichever Zone Controller the zone has **[owner]**, help 3481994 **[D]** |
| In a zone with TRVs | Gives a better reading than the TRVs' own **[owner]**, help 3405606 **[D]** |
| Wired for power alone, with a receiver in the home | Measures. The receiver controls the heating and the hot water **[owner]** |
| Installed as a wireless temperature sensor | Measures. It cannot be a Zone Controller (help 4836146) **[D]** |
| Wired to a boiler, a relay or a zone valve | Is a Zone Controller, and can measure its room too |
| Wired to its own zone's valve, with a receiver at the boiler | Opens its valve, and the receiver switches the boiler (help 3482224) **[D]** |

One that switches nothing is to the bridge what a wireless sensor is: it can be moved, have TRVs beside it, and give up measuring to another device.

## Typical homes

| Home | Controls the heating | Switches the hot water | Wall thermostat |
| :--- | :--- | :--- | :--- |
| Combi boiler, wireless | Receiver | Nothing, the boiler heats it on demand. Over OpenTherm it can have hot water control | Measures its room, or none |
| Combi boiler, wired | Wall thermostat | The same | Controls the heating, and can measure its room |
| Hot water tank | Receiver | Receiver | Measures its room, also if it is wired for power |
| Underfloor heating, thermostats alone | A wired thermostat for each room | Usually nothing | Opens its room's valve and measures the room (help 3482224) **[D]** |
| Underfloor heating with a receiver, which tado recommends | Receiver for the boiler, a wired thermostat for each room's valve | Receiver, if there is a tank | The same. **Not supported yet,** H3 |
| Two floors, each with a zone valve | A wired thermostat for each floor | Usually nothing | Controls its floor and measures its room (help 3481812) **[D]** |
| District heating with TRVs alone | Nothing | Nothing | None |

tado's compatibility guide for the Smart Thermostat V3+ (UK and Ireland, November 2021) says of these: a thermostat is wired straight to a combi boiler or replaces a controller, never straight to a system boiler, which needs a dual relay programmer; it replaces the wired on/off thermostats of underfloor heating with water; and district heating with TRVs needs no thermostat **[D]**. The guide does not name a thermostat that is wired for power alone, and no help page was found that does.

**A home with nothing that controls the heating is complete,** not one with something missing.

## What is asked, and what is assumed

| Question | Assumed until the owner says otherwise **[I]** |
| :--- | :--- |
| What does this wall thermostat switch? | Nothing if the home has a receiver, else the heating |
| Is there a hot water tank? With OpenTherm: is hot water control switched on? A combi has no tank, but can have that | Not known, so it is asked. If yes, the receiver switches it |
| Which Zone Controller does a zone call? | Its own thermostat, if that switches the heating. Else the home's only one. With several it is asked |

- **What a server had set up comes first,** as it does today.
- **Three answers for a wall thermostat:**

| Answer | The zone calls | Status |
| :--- | :--- | :--- |
| Nothing, it only measures | Its Zone Controller, or none | Host-tested, not tried on hardware |
| The heating | The thermostat itself | Host-tested, not tried on hardware |
| Its own zone's valve, while a receiver switches the boiler | The receiver as well | Not supported, see H3 |

- **With a receiver the assumption is wrong for underfloor heating,** as tado recommends both there. So the page asks this question for each wired thermostat, and says that the third answer is not supported yet.
- **A receiver that joins later** takes the zones of a thermostat that was only assumed to switch the heating. Once the owner made a setting of it as a controller, or it read a document that says so, nothing changes until the owner says so.
- **A receiver that is lost or removed** does not make a thermostat start to switch the heating.

## Zone rules

As the tado app has them (fork owner, 2026-12-24) **[owner]**. They replace the earlier choice to keep empty rooms, which tado does not have. Built 2026-12-24 for a home with no server, host-tested, not tried on hardware **[V host]**.

| Rule | Evidence |
| :--- | :--- |
| A zone is made with its first device. There is no empty zone | Help 3392828 **[D]** |
| When the last device is moved or removed, the zone goes, and its schedule too. The owner is asked first | Help 3746222 **[D]**, for the schedule **[I]** |
| A device is in no zone only between pairing and its first zone. After that it can be moved to another zone or removed from the home, never just taken out | The tado app's room page **[D]**, fork owner, 2026-12-24 **[owner]** |
| It gets its zone first, then its settings: until then the bridge refuses them and says why. A wall thermostat always has a zone. The bridge and a wireless receiver never have one. | Fork owner, 2026-12-24 **[owner]** |
| What the hot water is controlled from is in a zone as well: one sensor can do both. The hot water is shown as a zone of its own, with a name that can be changed | The live home's sensor, in the tado app, 2026-12-24 **[D]**. What such a device is sent is our inference (H4) |
| 7 devices at most in a zone, and one of them at most a wall thermostat or a wireless sensor | Help 3752302 **[D]** |
| 10 zones call one Zone Controller | Help 4689126 **[D]**. The app does not check it, and neither does this bridge: more are allowed |

- **A silent device keeps its zone,** for example one with flat batteries, or one that lost its place in the device list. Only the owner's move or removal takes a zone with it **[I]**. A zone whose devices were all lost can be deleted by `bridge_zone_delete()`, which the config page does not offer.
- **To replace the only device of a zone,** put the new one in first, then take the old one out. A sensor or thermostat that replaces another cannot be put in first, as the zone takes one. If no TRV is there, the zone and its schedule are lost then **[I]**.
- **What a server had is kept,** also if it breaks a rule. The rules are for changes made on the bridge **[I]**.
- **Still different from the app, on purpose:** any device can be moved, also a wired thermostat, which the app does not offer ([`tado-app-flows.md`](tado-app-flows.md), "Changing a device's room"). It may have been put in the wrong room, and a move does not change what it is wired to. It goes on controlling the zones it had.

## What a device is told

Each device gets a role for each zone, as a set of bits **[D]** (`freedo/docs/PROTOCOL.md:28-45`, `:1399-1405`). Bit 3 marks the one that measures. Bit 1 is not a sure sign of switching the heating, as `03` below shows.

| Role | Wall thermostat | Evidence |
| :--- | :--- | :--- |
| `0b` | Measures and controls | Captured (`PROTOCOL.md:1839-1840`) **[D]** |
| `03` | In the zone while another device measures. **The same for one that controls and one that does not** | freedo (`:1840`) for the first, tanoclo for the second **[D]** |
| `02` | Controls a zone that it is not in | tanoclo (`docs/coap_tlv.md`, 6.1b) **[D]** |
| `09` | Measures and does not control | tanoclo (the same table) **[D]**. A wireless sensor that measures has `0d` (`:1836`) **[D]** |

tanoclo keeps the two jobs apart in the same way: a thermostat with interface 200 gets `09` if it measures its zone and `03` if another does, and no record if it is in no zone (`tanoclo/ws-server/lib/db-zones/state.js:541-565`) **[D]**. freedo reads the bits likewise: with bit 3 a thermostat acts on its zone, so `09` is not a sensor's role, and bit 1 without bit 3 is a member that stands in (`freedo/docs/tanoclo_firmware_verification.md:148-172`) **[D]**. The fork owner says that both match how a home behaves (2026-12-24) **[owner]**. No capture shows either value.

**The interface, tag `015d`, is handed back as it was seen.** A thermostat that is given another rewrites the firmware of its interface part, and stops working until it is served a valid one (`freedo/docs/PROTOCOL.md:622-665`) **[D]**. So the bridge never changes it by itself when a thermostat is said to switch the heating or not. While it is not known, a thermostat that has a set-up is told nothing. A blank one has none, and is sent none.

**So a message alone does not prove that a thermostat let go.** One that switched the heating and sits in a zone where another device measures reads the same `03` before and after, but for its zone's circuit. With `09` bit 1 is gone, and whether its contact opens is not known (H2).

## Plan

Only for a home with no server. With one, the server decides and the bridge relays.

| Step | Content | State |
| :--- | :--- | :--- |
| 1 | A wall thermostat that switches nothing works like a wireless sensor | Done, host-tested. Nothing of it has run on hardware |
| 2 | The review's findings, each with a test | Done, see below |
| 3 | No refusal where a thermostat is said to switch nothing, and no warnings in the framework | Done, see below |
| 4 | Another safety review, then commit | Done |
| 5 | The zone rules above | Done, host-tested. Nothing of it has run on hardware |
| 6 | The config page ([`config-page.md`](config-page.md)) | Built, with schedules. In every image with no server |
| Later | A thermostat with its own valve beside a receiver | Needs a capture, H3 |

**What the review of 2026-12-24 found, and what was done:**

| # | Finding | Fix |
| :--- | :--- | :--- |
| 1 | A thermostat that switched the heating is taken to have stopped once it read `09` or `03`, and nobody is warned | No warning, as the fork owner decided. H2 is to be answered on hardware before anyone relies on it |
| 2 | One that a server set up, and whose set-up was not seen, is taken to switch nothing beside a receiver. It is told nothing, and nobody is warned | It is told once the owner says so or changes something in its zone: until then a server may still run it |
| 3 | An interface of 200 set by the owner is lost again | Keep it |
| 4 | A server's `03` with interface 200 is read as switching the heating | Read it as switching nothing |
| 5 | Moving more than 10 zones to the receiver at once gives no warning | None is given any more |
| 6 | A reset thermostat gets its former interface back. Needed if it switches the heating, not if it only measures | Always hand it back. With none, nothing drives the relay again and it keeps its last state, so the second review took this back |

**The framework gives no warnings** (fork owner, 2026-12-24) **[owner]**. It saves what is valid, tells the devices, and reports facts: who is in a zone, what measures there, what controls it, what is still missing, and which device has yet to read a change. The tado app keeps no such warning either. What to ask before a change is for the page.

**A thermostat that is said to switch nothing** is told so by its zone's documents. A thermostat in no zone has no such answer: the zone comes first.

## Open

| # | Question | Answered by |
| :--- | :--- | :--- |
| H1 | Does a real thermostat take `09`, and `03` when it switches nothing? | Hardware, or a capture of a home with such a one. The first try is with the owner there |
| H2 | Does one that switched a boiler open its contact when it reads `09` or `03` with its old interface? | Hardware, with the boiler's own switch in reach |
| H3 | How does tado set up a wired thermostat that opens its own valve while its zone also calls a receiver? Its help pages recommend it (3482224, 3487152), and also say that V3+ devices talk to one Zone Controller only (4689126). In the app the thermostat is always its room's Zone Controller, so whether the zone's call reaches the receiver too is up to the server **[D]**. `09` with the receiver's circuit would fit both **[I]** | A capture of such a home |
| H4 | What document does a sensor get that measures a zone and also controls the hot water? The bridge sends a record for each, the hot water's first, and lets it read both documents **[I]** | A capture of the live home's sensor |
