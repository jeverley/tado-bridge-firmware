# How the tado app sets up a home, and what that means here

What the tado app does when a device is added or removed, and for rooms, the measuring device and the Zone Controller (2026-12-24), compared with this bridge ([`coordinator.md`](coordinator.md)).

**[D]** what the tado app does or its help articles say, **[I]** our own inference. "Help N" is `https://support.tado.com/en/articles/N`. `:N` alone is a line of `freedo/docs/PROTOCOL.md`.

- **Only V3+ and older devices** are described, the ones this bridge talks to. tado X has other pages.
- **What tado's server does with a choice is not always known.** Where that matters, this says so.

## In short

- **There is no "boiler device" in the app.** Each device wired to the heating drives a heating circuit of its own, and each room is linked to one of them, its Zone Controller, or to none. A home can have several.
- **The app never guesses which device is wired.** The owner says so once, for that device, when installing it.
- **Hardly anything is refused.** The app tells what follows and lets the owner go on. What cannot be chosen is mostly not offered.
- **Our bridge allows one boiler device for the whole home.** That is why it has to ask which one, and why it stops rooms from being changed until it knows. See "What this means here".

## Adding a device

```mermaid
flowchart TD
  A[Scan the code, or type the serial number and its code] --> B{Same generation<br/>as the home?}
  B -->|no| X[Refused]
  B -->|yes| C{Is there a bridge<br/>in the home?}
  C -->|no| X2[Asks for the bridge first]
  C -->|yes| D[Server adds the device to the home]
  D -->|belongs to a professional's installation,<br/>or may not be moved| X3[Refused, with the reason]
  D --> F{Bridge online?}
  F -->|no| X4[Asks to connect the bridge]
  F -->|yes| E{What is it?}
  E -->|receiver or extension kit| I[Straight to the wiring instructions.<br/>It pairs during them]
  E -->|valve, sensor or wall thermostat| G[Hold its button 3 s. Up to 2 minutes.<br/>The app waits until it is connected]
  G --> H[Its page, with the<br/>instructions marked]
  H --> R[Valve: choose its room]
  H --> W[Wall thermostat: say how it is installed]
  I --> K[It can be a Zone Controller]
  W -->|wired, replaces a thermostat| K
  W -->|as a wireless temperature sensor| L[It only measures]
```

- **Adding and pairing are two steps.** The server knows the device by its serial number and code before it is on the radio **[D]**.
- **The bridge's page can open pairing by itself.** It says that this stays on for 12 hours **[D]**. Ours is capped at 120 s (`radio-runtime.md`).
- **A device with no room** has a page that asks the owner to assign it. Only a valve with no room is offered a room there. How a thermostat or sensor gets its first room is up to the server **[I]**.
- **Wired or not is the owner's answer,** given in the installation instructions. It can be changed later in the same place: "reconfigure" makes a wired thermostat a sensor. The app then says that the rooms it controlled become independent **[D]** (help 4836146).

## Changing a device's room

```mermaid
flowchart TD
  A[Device's page, Room] --> B{Can this one move?}
  B -->|valve| C
  B -->|sensor, or a thermostat<br/>that only controls from the room| C
  B -->|wired thermostat, or one<br/>that switches the hot water| X[Not offered]
  C[Choose another room, or name a new one] --> D{Last device<br/>of its room?}
  D -->|no| E[Moved]
  D -->|yes| F[Says that the old room will be<br/>deleted. Go on?]
  F -->|yes| G[Moved, old room deleted]
  F -->|no| H[Nothing changes]
```

- **The app asks only when it is the last device of its room.** If the owner agrees, the room is deleted with the move (help 3746222) **[D]**.
- **Nothing is said of the measuring device,** also when the moved device was it. The server chooses **[I]**.
- **A room is only ever made by a move** into a new one on these pages, and only goes with its last device. There is no "delete room" **[D]**.
- **A room's name** has 3 to 39 characters on this page **[D]**.

## A room's measuring device

```mermaid
flowchart LR
  A[Room's page, Measuring Device] --> B[List of the room's devices<br/>that can measure the temperature]
  B --> C[Optional: Blink shows Hi<br/>on that device]
  B --> D[Tap one: saved at once]
```

- **Every device of the room that measures is offered,** and exactly one is chosen **[D]** (help 3405606).
- **No warning, no confirmation and no "none".**
- **A receiver is not in a room,** so it is never on the list. A reading from outside tado is not offered.

## A room's Zone Controller

```mermaid
flowchart TD
  A[Room's page, Heating zone] --> B{Does any device of the<br/>home drive a circuit?}
  B -->|no| N[No choice shown. Says that<br/>the home has no Zone Controller]
  B -->|yes| C{Is a wired thermostat<br/>in this room?}
  C -->|yes| F[Fixed: it is that one. To change it,<br/>reconfigure it as a sensor]
  C -->|no| L[List: every device that drives<br/>a circuit, and none]
  L --> S[Tap one: saved at once]
```

- **A choice links the room to that device's circuit,** by the circuit's number **[D]**.
- **None** means that the room "acts independently": its valves work and no boiler is called **[D]**. No warning is given.
- **Several Zone Controllers are normal.** tado's examples (help 4689126, 3481812, 3487152) **[D]**:

| Home | Zone Controllers |
| :--- | :--- |
| One wired thermostat, valves in the rooms | The thermostat, for all rooms |
| A receiver at the boiler and a wireless sensor | The receiver, for all rooms |
| Radiators, and underfloor heating with its own thermostat | The thermostat for its own circuit; the radiator rooms may have none |
| Two floors, each with a wired thermostat and a zone valve | Each floor's thermostat, for the rooms of that floor |

- **A room has one at most.** It cannot call both a floor's thermostat and a receiver with V3+ devices (help 4689126) **[D]**.

## Hot water

- **It is a room of its own in the app,** made and removed with the device that switches it, with no choice of either **[D]**.
- **Its page only lists its devices:** the one that switches it and the one to control it from, which can be the same thermostat **[D]**.

## Removing a device

```mermaid
flowchart TD
  A[Device's page, Remove device from home] --> B[Looks up what follows]
  B -->|not possible| X[Cannot be removed here:<br/>contact support]
  B --> C[Says what applies:<br/>its heating zone goes, linked rooms become independent;<br/>its hot water goes]
  C -->|remove| D{Last device<br/>of its room?}
  D -->|no| E[Removed]
  D -->|yes| F[Says that the room<br/>will be deleted. Go on?]
  F -->|yes| E
```

- **Any device but the bridge** has this, whatever its job (help 3436226) **[D]**.
- **The app names three effects:** the Zone Controller, the hot water, an empty room **[D]**.
- **The effects are shown before the removal.** Cancelling changes nothing **[D]**.
- **Nothing is said of the measuring device,** nor of a boiler that may stay on.
- **With two Zone Controllers,** only the rooms linked to the removed one become independent **[D]**. The other's go on. No other device takes its job.

## Limits

| Limit | tado **[D]** | This bridge |
| :--- | :--- | :--- |
| Bridges in a home | 1 (help 3752262) | 1 |
| Receivers or extension kits | 1 (help 3403673, 3752262) | Not checked |
| Heating devices | 25 (help 3752262) | 64 |
| Devices in a room | 7 (help 3752302) | 16 |
| Thermostats or sensors in a room | 1 (help 3752302) | Not checked |
| Rooms of one Zone Controller | 10 (help 4689126) | **Not checked, up to 16** |

**The last one is a limit of the device, not only of the app.** A wall thermostat has 11 places to listen to rooms (`:81-82`) **[D]**. Rooms beyond them would call for heat with nobody listening **[I]**.

## What this means here

### What fits already

| Point | The app | This bridge |
| :--- | :--- | :--- |
| Effects are asked for before a removal | Yes | Yes |
| Rooms of a removed Zone Controller | Independent | Independent |
| Room with a wired thermostat | Keeps that one | The same |
| Measuring device | Owner chooses one, server chooses when it leaves | The same, the bridge in the server's place |
| Empty room | Deleted | Kept, so its replacement finds name and schedule. On purpose |
| Boiler that may stay on | Not said | Said. The app has a server that can always reach the device later; here the owner should know |

### What does not fit

| Point | The app | This bridge today | Better |
| :--- | :--- | :--- | :--- |
| Devices that drive a boiler or a zone valve | Any number | One in the home | Any number, up to a small limit |
| Which device is it? | Never asked: each wired device is one | Asked when more than one could be | Not needed |
| Rooms while that is open | Always changeable | None can be changed | Always changeable |
| A second wired thermostat | A Zone Controller like the first | Its room cannot be changed | As the first |
| A thermostat that only measures | The owner said so at installation | Not told apart from an unknown one | A setting of that thermostat: wired, or a sensor |
| Rooms of one Zone Controller | 10 | Not checked | At most 10 |

### Why choosing one device for the home is the wrong question

With two wired thermostats, a floor each, there is no right answer. If the bridge took the first one and linked all rooms to it, the upper floor's valves would call the ground floor's zone valve. The upper floor would stay cold while the ground floor was heated.

So neither "ask, and block until then" nor "take the best guess for the home" is right there. **The question belongs to the room, not to the home**, and mostly answers itself.

### Proposed, not built

**Zone Controllers in place of the one boiler device.** Each device that is wired is one. Each room has one of them, or none.

```mermaid
flowchart TD
  A[Which Zone Controller does this room have?] --> C{Is a wired thermostat<br/>in the room?}
  C -->|yes| Z2[That thermostat, fixed]
  C -->|no| B{Did the owner<br/>choose one, or none?}
  B -->|yes| Z[That one]
  B -->|no| D{Was one seen<br/>listening to the room?}
  D -->|yes| Z
  D -->|no| E{How many does<br/>the home have?}
  E -->|one| Z
  E -->|none| N[None]
  E -->|several| Q[Not known: shown for this room only.<br/>The owner picks. Until then the room's<br/>link stays as its devices have it]
```

- **"Seen listening" [I]:** a thermostat registers with each of its rooms' measuring devices for their heat demand (`:47-53`, `:76-84`) **[D]**, and the bridge carries those messages. So the traffic itself tells which rooms belong to which thermostat. That a receiver does the same is not seen.
- **Is a wall thermostat wired?** It reports its boiler interface in `hvac/codes`. If it reports none, the owner says whether it is wired or a sensor, as in the app.
- **Each has its own** interface, water limit and state "held back". One that is held back holds back nothing of the others.
- **What stays refused:** taking a room's measuring device or its link away from a Zone Controller that cannot be told now. That one would go on with the room's last call for heat **[I]**.
- **What is left as "not known"** is refused only where the bridge would have to write that room's link: one room, one question, and the message names it.
- **For a home with one receiver or one wired thermostat** nothing is asked and nothing changes.

**Not settled:**

1. Two circuits were never captured. The path names the circuit (`h/<home>/c/<N>/config`) and `6060` binds a room to it (`:33`, `:1980`) **[D]**, so the protocol provides for it. That a second one runs with our documents is **[I]**.
2. The store has 7 bytes left at its fullest. Settings for each Zone Controller need room, about 60 bytes each if its circuit's document is kept as now, so the store has to grow or keep less.
3. What a wall thermostat that only measures is to be sent. tanoclo gives it role `09`, or `03`, and no capture was seen (`coordinator.md`, "The bridge decides").

### Open faults this touches

Found in the review of 0c97aec, all in `bridge/coordinator/zone_config.c`, none fixed yet. The first three come from having to pick one device for the home, so the proposal removes their cause. The other six need a fix either way.

| Fault | Goes with the proposal |
| :--- | :--- |
| Asking what a removal does can itself set the boiler device | Yes |
| Removing the receiver or thermostat heard first sets "none", though another is there | Yes |
| With two of them and none set, the boiler device no longer gets its circuit's document | Yes |
| A wrong choice cannot be taken back once any device has this bridge's documents, even if the boiler device has read none | No |
| If the boiler device is missing at a start, the bridge forgets that it still has changes to hear | No |
| Choosing another measuring device warns of a boiler that may stay on, also when the boiler device can be told | No |
| Setting the boiler device that is already set can give the same warning | No |
| Correcting the boiler device loses the owner's "none" for an empty room | No |
| Setting "none" and then the first device again loses which rooms a server had left out | No |
