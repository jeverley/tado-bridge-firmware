# How heat demand and Zone Controller changes flow

Process flows for a room that calls for heat, and for each change of its Zone Controller or measuring device (2026-12-24). The yardstick is what tado's server was seen to do, and what is simplest.

**Status: agreed by the fork owner on 2026-12-24, built and host-tested [V host]. Not run on hardware.** The rules in full are in [`coordinator.md`](coordinator.md), the app's own flows in [`tado-app-flows.md`](tado-app-flows.md).

## How sure each step is

| Mark | Meaning |
| :--- | :--- |
| Solid arrow, **[D]** | Documented: seen in a capture, read in a device's firmware by freedo, or what the tado app does |
| Dashed arrow, **[I]** | Inferred by us or by freedo. Not seen |
| Thick arrow, **ours** | What this bridge or its owner does. A choice, not a claim about tado |
| **Not known** | Nobody has seen it, and nothing here relies on a guess of it |

- `:N` is a line of `freedo/docs/PROTOCOL.md`. Nothing here has run on our bridge.
- **What tado's server decides is "not known" unless a capture shows it.** What the tado app shows or asks says nothing of that.
- **"Controller" is a wired wall thermostat in every [D] below.** That a wireless receiver does the same is **[I]** throughout: no capture has its messages.

## 1. A room calls for heat

The same with a server and without. The bridge only passes these messages on.

```mermaid
flowchart TB
  M["Measuring device of the room<br/>works out the demand, 0 to 100%"]
  V["The room's other valves"]
  C["Zone Controller<br/>takes the highest demand of its rooms"]
  B["Boiler or zone valve"]
  C -->|"1. asks to be kept informed"| M
  M -->|"2. temperature and demand"| V
  M -->|"2. temperature and demand"| C
  C -->|"3. heat on or off"| B
```

- **The controller asks, the room answers** (`:66-73`) **[D]**. Its documents say which rooms it has and where to ask.
- **It asks again by itself** when the answers stop, and until one comes it keeps the room's last demand (`:115-117`, `:123-124`) **[D]**.
- **It can also stop asking.** A thermostat's places for the rooms can get stuck, and then it asks none of them until it gets a new document or restarts (`:129-144`) **[D]**. freedo saw a boiler ignore its rooms for 19 hours. How the places get stuck is freedo's inference **[I]**.
- **How a valve keeps the list of who asked** is not known.

## 2. A change is made

One path for every change, taken from what tado's server was seen to do when the measuring device of a room was changed (`:1701-1708`, `:1755-1761`) **[D]**.

```mermaid
flowchart TB
  O["Owner changes something"] --> S["Saved at once"]
  S --> D["New documents for every device<br/>that the change concerns"]
  D --> P["Each is told to read"]
  P --> R{"Has it read?"}
  R ==>|yes| F["Done"]
  R ==>|no| W["Shown as: has not read the change yet"]
  W -->|"its own look, every hour"| R
```

| Step | tado's server | This bridge |
| :--- | :--- | :--- |
| Saves at once | Not known what it checks | Yes, always, also while a controller cannot be told |
| Warns the owner | The app saves a new controller or measuring device with no warning. It warns before a removal, and when a room's last device leaves **[D]** | It reports the effects of a change, before and after, for the app or page that asks |
| Tells the room's devices | Within 1 to 7 s **[D]** | One device a minute, controllers first, 5 times at most |
| Tells the controller | Not known: the capture names the two valves only | Yes |
| Tells one again that did not answer | Not known | Yes, see above |
| The device looks by itself every hour | Yes (`:145-146`) **[D]** | The same, it is the device that does it |
| Shows who has not read yet | Not known | Yes, for every device, with when it was last heard |

**When something is not known yet.** A valid change is always saved. This is not about being offline: a device that is offline reads the change when it is back. But a new document replaces all that a device has, so it is made only once all that belongs in it is known. Until then the device goes on as before, shows as not having read the change, and what is missing is named (`bridge_device_needs_get()`, and the status page):

```mermaid
flowchart LR
  E["Owner changes something"] --> V{"Is it valid?"}
  V -->|no| X["Refused"]
  V -->|yes| S["Saved"]
  S --> K{"Is all known for<br/>the device's document?"}
  K -->|yes| T["Device is told, and reads"]
  K -->|no| W["Device goes on as before.<br/>The bridge shows what is missing"]
  W -->|"it is set, or reported"| T
```

| Missing | Holds back | Who gives it |
| :--- | :--- | :--- |
| Boiler interface, highest water temperature, what switches the hot water | That controller | The owner, or a report |
| Which controller a room has, or whether the thermostat in it is wired | That room's devices, and the room's controller if another device is to measure there | The owner, or a report |
| A valve's or thermostat's offset | That device, and the room's controller if it is new as the one that measures there | Its reports, within minutes **[I]**, or the owner |
| What a device is, or the home's number | The room's devices, or all | Reports. A device that stays silent is removed |
| What to send beside a thermostat that only measures | That room's devices, for good, and the room's controller if another device is to measure there | Nobody: it was never seen. Remove the thermostat, or give the room no controller |

**Why the controller waits too:** it would ask a device that does not know yet that it measures there. It waits with all its rooms, as its document names them all. If it is reset meanwhile it gets no document until the wait is over. The owner can end it by setting the offset, choosing another device, or removing that one. Beside a thermostat that only measures, the device that measured before can be chosen again, but not after a restart of the bridge, which can also bring the wait back: then give the room no controller, or remove the thermostat.

**What is refused** is what is not valid: a room or a device that is not there, a value out of range, a second wall thermostat in a room, a receiver in a room, or more than there is space for. Five more: a device that has not said what it is cannot be moved, as it may be a receiver. A thermostat that is not known to be wired cannot be moved, made a controller, or given a controller's settings, before the owner says whether it is. One that only measures cannot be moved, nor another device be put beside it or chosen to measure there. One that heats by this bridge's documents cannot be said to only measure: remove it first. And nothing can be changed before the bridge knows its network after a start.

The app has no check for missing controller settings when a room is changed **[D]**.

## 3. A room gets another controller, or none

```mermaid
flowchart TB
  A{"Is a wired thermostat in the room?"}
  A -->|yes| X["It is the controller,<br/>with no choice"]
  A -->|no| Y["Owner picks a controller, or none"]
  X --> S["Saved"]
  Y --> S
  S ==> N["New controller is told to read"]
  S ==> L["Old controller is told to read"]
  S ==> V["The room's devices are told to read"]
  N --> N2["It asks the room for its demand"]
  L -.-> L2["It drops the room"]
  L -.->|"not read yet"| K["It goes on hearing the room,<br/>and heats while the room wants heat"]
  K -.-> L
```

- **A wired thermostat in the room is always that room's controller** **[D]**. To give the room another one, move the thermostat out.
- **Reading makes a controller start over:** it drops all it asked for and asks each room in its documents (`:106-108`) **[D]**. That a room no longer in them stops counting at once is **[I]**.
- **An old controller that has not read yet is not stuck.** It still hears the room, so it stops when the room is warm **[I]**, from flow 1.
- **It matters** if the two drive different circuits, or if the room was set to none: then the old one goes on heating its circuit for that room until it reads **[I]**.
- **What tado's server sends here** was never captured. tanoclo tells the home's wall thermostats and its devices of type `BU`, and the devices of the room (`ws-server/api/routes/zones/devices.js`). freedo tells each device whose document changed (`tado/reload.go`). Neither refuses it for the old controller's sake **[D]**.
- **This bridge** does not refuse it either. While the old controller cannot be told, or is not known to be wired, it reports that this one may go on heating (`BRIDGE_EFFECT_HEAT_STAYS`), beside "has not read the change yet".

### An 11th room on one controller

- **tado's help pages give 10 rooms** for one Zone Controller (help 4689126) **[D]**. The app itself has no check **[D]**. What tado's server does with an 11th is not known. tanoclo refuses an 11th linked room in the home (`ws-server/api/routes/zones/devices.js`) **[D]**.
- **This bridge allows it,** and reports that one of the rooms may not be able to call for heat (`BRIDGE_EFFECT_UNHEARD`), also on the status page.
- **A wall thermostat has 11 places** (`:81-82`) **[D]**, and the hot water takes one of them **[I]**. What it does with a 12th is not known. The hot water comes first in its document, so it is a room that would be left out **[I]**.

## 4. The room's measuring device changes

```mermaid
flowchart TB
  A{"What happens?"}
  A -->|"another is chosen"| B["Both devices stay in the room"]
  A -->|"it is moved to another room"| M["Saved, never refused"]
  A -->|"it is removed, or falls silent"| Q["It answers no more"]
  M ==> E["The next device measures"]
  M -.->|"until the controller has read"| C2["The moved device may answer it<br/>with its new room's demand"]
  Q --> Q2["The controller keeps the last demand<br/>until it has read"]
  B ==> T["The room's devices and<br/>its controller are told to read"]
  Q ==>|removed| E
  E ==> T
  T --> H["The controller asks the new device"]
```

A device that falls silent stays in its room, and nobody is told anything: flow 6. If no other device is left, the room is empty and no controller serves it.

**Which device measures next** when the one that did has left:

1. A wireless sensor.
2. A wall thermostat.
3. The first device left.

- **The order is our choice, after freedo** (`:1714-1722`). freedo calls the part about the sensor and the thermostat an inference (`:1723-1724`). tanoclo takes whichever its database returns first. What tado's server does was never captured (`:1709-1710`).
- **Choosing another:** both valves were told, and the new one measured 91 s later (`:1701-1708`) **[D]**. The old one stays in the room and repeats the new one's values (`:1413-1418`) **[D]**, so a controller that still asks the old one probably hears the right demand **[I]**.
- **Moved to another room:** the device still answers. Until the controller has read, it may get the new room's demand for the old room **[I]**.
- **Removed or silent:** nobody answers, and the controller keeps the last demand (`:123-124`) **[D]**. After a removal that ends when it reads, an hour at most if it can be reached **[I]**. A removed device that still has power may go on answering until it is reset **[I]**.
- **The controller's own document must change too.** If only the room's does, it goes on asking the former device (`:108-110`) **[D]**. Ours changes with both, as its tag covers each room's measuring device.

**Nothing here is refused.** If something is not known yet the controller reads later (flow 2). Until then the boiler may heat for the moved device's new room, or stay on **[I]**. The owner can be told so before the change (`bridge_device_removal_effects_get()`, and `bridge_device_needs_get()` for the moved device itself), and afterwards the controller shows as not having read it, with what is missing. The tado app does not check this when a device is moved **[D]**.

## 5. The controller itself goes

```mermaid
flowchart TB
  A{"What happened to it?"}
  A -->|"the owner removes it"| R["Its rooms have no controller<br/>and go on by themselves"]
  R ==> R2["Owner resets it or cuts its power"]
  A -->|"it was reset and paired again"| P["It asks for its documents"]
  P --> P2["It gets them, and asks<br/>its rooms for their demand"]
  A ==>|"no power, or out of reach"| Q["Nothing changes. Its rooms stay its own"]
  Q -.-> Q2["Back again, it asks its rooms.<br/>What it missed, it reads within the hour"]
```

- **Removed:** its rooms become independent, as in the app **[D]**. It can go on by the documents it has until it is reset or has no power **[I]**. No message can make a valve leave (`:1251-1252`) **[D]**. That this holds for a wall thermostat or a receiver is **[I]**.
- **Reset:** a wall thermostat is silent until it gets its document (`:715-720`) **[D]**. The bridge can give it only if it knows all that belongs in it.
- **No power:** it heats nothing, so nothing is stuck. **Out of reach but powered:** it hears no room, and keeps the last demand (`:123-124`) **[D]**. The bridge cannot help, with a server or without.
- **The bridge shows** when it last heard the controller, and that it has not read a change.

## 6. The room's measuring device falls silent

A flat battery, for example. No change was made, so nobody reads anything.

```mermaid
flowchart TB
  A["The measuring device is silent"] --> V["After 30 minutes each other valve<br/>uses its own sensor"]
  A --> C["The controller keeps the last demand"]
  C -.->|"it was calling for heat"| H["Heat can stay on"]
  C -.->|"it was not"| N["The boiler is not<br/>called for this room"]
  A ==> S["The bridge shows that<br/>the device is silent"]
  S ==> O["Owner changes the battery<br/>or chooses another device"]
```

- **The valves' 30 minutes** (`:1424-1428`) **[D]**, **and the controller's last demand** (`:123-124`) **[D]**, both read in the firmware. What follows from the two together is **[I]**.
- **The tado app shows** when a room's measuring device was disconnected **[D]**. What its server does about it is not known.
- **This bridge** shows for every device when it was last heard. It decides nothing by itself.

## The rule

> Save it, tell everyone it concerns, and show who has not read it yet.

| Before | Now |
| :--- | :--- |
| Changes were refused while something was not known: a controller's setting, a room's controller, an offset, the home's number | Saved, and read once it is known |
| Only the first thing that is missing was shown, for controllers | All of it, for every device |
| An 11th room was refused | Allowed, with an effect |
| The first device left measured next | A sensor, then a wall thermostat, then the first left |
| Nothing was shown of a silent device | "Not heard since" for every device |

"May go on heating" stays beside "has not read the change yet", as it says what can follow from it. It is an inference, and two cases where it is not exact are in [`coordinator.md`](coordinator.md), "The bridge decides".

**Left out, as nothing shows tado's server doing it:** asking for the subscriptions again, restarting a thermostat, and taking a room off a silent device by ourselves.

## To see on a real bridge

These are the inferences that matter most. The first run can settle them.

1. A receiver behaves as a wired wall thermostat in all of this.
2. An old controller stops heating for a room once it has read.
3. A controller that still asks the former measuring device hears the right demand.
4. A controller asks the new measuring device soon after it has read.
5. What a controller does with an 11th room.
