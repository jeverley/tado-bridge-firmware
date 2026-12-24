# What controls the heating and the hot water

How the parts of a home's set-up relate (fork owner, 2026-12-24). This is the model to work towards. **The code does not follow it yet:** see "What the code does today".

Marks as in the other notes: **[D]** documented in a repo or by tado, **[I]** our own inference or choice, **[owner]** told by the fork owner.

## In short

- **Measuring a room and controlling the heating are two jobs.** A wall thermostat can do either or both. How it gets its power says nothing about it **[owner]**.
- **A wireless receiver has two switches,** one for the heating and one for the hot water. It takes the place of the heating and hot water programmer **[owner]**.
- **The heating is set up once,** apart from rooms and devices. Rooms change now and then.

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
  subgraph rooms["Rooms, changed now and then"]
    R["Room"]
    M["Measuring device<br/>TRV, sensor or wall thermostat"]
    T["The room's other devices"]
    M --- R
    T --- R
  end
  R -->|"calls for heat, or has none"| Z
```

The two parts meet in one place: which Zone Controller a room calls.

## What belongs to what

| Belongs to | Settings | How often |
| :--- | :--- | :--- |
| Home | Which devices control the heating, whether there is a hot water tank and what switches it, the time zone | Once |
| Zone Controller | How it is connected, the highest water temperature where that applies | Once |
| Room | Name, measuring device, Zone Controller or none, schedule, when a manual change ends | Now and then |
| Device | Its room, its temperature offset | Now and then |

## A wall thermostat

| Where it is | What it does |
| :--- | :--- |
| In a room with no TRV | Measures the room and calls for heat, through whichever Zone Controller the room has **[owner]** |
| In a room with TRVs | Gives a better reading than the TRVs' own **[owner]** |
| Wired for power alone, with a receiver in the home | Measures. The receiver controls the heating and the hot water **[owner]** |
| Wired to a boiler, a relay or a zone valve | Is a Zone Controller, and can measure its room too |

One that does not control the heating is to the bridge what a wireless sensor is: it can be moved, have TRVs beside it, and give up measuring to another device.

## Typical homes

| Home | Controls the heating | Switches the hot water | Wall thermostat |
| :--- | :--- | :--- | :--- |
| Combi boiler, wireless | Receiver | Nothing, the boiler heats it on demand | Measures its room, or none |
| Combi boiler, wired | Wall thermostat | Nothing, the boiler heats it on demand | Controls the heating, and can measure its room |
| Hot water tank | Receiver | Receiver | Measures its room, also if it is wired for power |
| Underfloor heating | A wired thermostat for each zone | Usually nothing | Controls its zone and measures the room |
| District heating with TRVs alone | Nothing | Nothing | None |

tado's compatibility guide for the Smart Thermostat V3+ (UK and Ireland, November 2021) says of these: a thermostat is wired straight to a combi boiler or replaces a controller, never straight to a system boiler, which needs a dual relay programmer; it replaces the wired on/off thermostats of underfloor heating with water; and district heating with TRVs needs no thermostat **[D]**. It names neither the receiver nor a thermostat that is wired for power alone.

**A home with nothing that controls the heating is complete,** not one with something missing.

## What is asked, and what is assumed

| Question | Assumed until the owner says otherwise **[I]** |
| :--- | :--- |
| What controls the heating? | The receiver, if there is one, and then wall thermostats only measure. Else each wall thermostat does |
| Is there a hot water tank? | Not known, so it is asked. If yes, the receiver switches it |
| Which Zone Controller does a room call? | Its own thermostat, if that controls the heating. Else the home's only one. With several it is asked |

- **What a server had set up comes first,** as it does today.
- **A home with both,** such as radiators on a receiver and underfloor heating on a wired thermostat, is the exception. The owner says that this thermostat controls the heating too.

## What a device is told

Each device gets a role for each room, as a set of bits **[D]** (`freedo/docs/PROTOCOL.md:28-45`, `:1399-1405`). Bit 3 marks the one that measures. Bit 1 goes with controlling the heating **[I]**, from the values below.

| Role | Wall thermostat | Evidence |
| :--- | :--- | :--- |
| `0b` | Measures and controls | Captured (`PROTOCOL.md:1839-1840`) **[D]** |
| `03` | In the room and controls, while another measures | freedo (`:1840`) **[D]** |
| `02` | Controls a room that it is not in | tanoclo (`docs/coap_tlv.md`, 6.1b) **[D]** |
| `09` | Measures and does not control | tanoclo alone (the same table) **[D]**. No capture was seen. A wireless sensor that measures has `0d` (`:1836`) **[D]** |
| Not known | In the room, and neither measures nor controls | tanoclo sends `03`, which looks like controlling **[I]** |

## What the code does today

| Today | In this model |
| :--- | :--- |
| Asks whether a wall thermostat is wired or only measures | Asks what controls the heating |
| One that only measures cannot be moved, nothing can be put beside it, and no other device can measure there | As a wireless sensor |
| One not known to be wired cannot be moved | No such state |
| The devices beside one that only measures are told nothing, for good | They are told as in any other room |
| With a receiver and a wall thermostat, the owner is asked for each room | The receiver is assumed |

A change to this sends thermostats something that the bridge does not send today, so it needs its own tests and a safety review.

## Open

| # | Question |
| :--- | :--- |
| H1 | What is a thermostat sent that neither measures nor controls? Until it is known, that one case could stay refused: a thermostat that does not control the heating always measures its room |
| H2 | Does a real thermostat take `09`? To be seen on hardware, or in a capture of a home that has one |
