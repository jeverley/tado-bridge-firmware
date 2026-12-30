# How the tado app sets up a home, and what that means here

What the tado app does when a device is added or removed, and for rooms, the measuring device and the Zone Controller (2026-12-24), compared with this bridge ([`coordinator.md`](coordinator.md)).

The app and its help say "room" where this bridge says "zone": the devices that share a target.

**[D]** what the tado app does or its help articles say, **[I]** our own inference. "Help N" is `https://support.tado.com/en/articles/N`. `:N` alone is a line of `freedo/docs/PROTOCOL.md`.

- **Only V3+ and older devices** are described, the ones this bridge talks to. tado X has other pages.
- **What tado's server does with a choice is not always known.** Where that matters, this says so.

## In short

- **There is no "boiler device" in the app.** Each device wired to the heating drives a heating circuit of its own, and each room is linked to one of them, its Zone Controller, or to none. A home can have several.
- **The app never guesses which device is wired.** The owner says so once, for that device, when installing it.
- **Hardly anything is refused.** The app tells what follows and lets the owner go on. What cannot be chosen is mostly not offered.
- **Our bridge does the same** since 2026-12-24, with no server: a Zone Controller for each zone, or none. See "What this means here".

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
  B -->|wired thermostat| X[Not offered]
  C[Choose another room, or name a new one] --> D{Last device<br/>of its room?}
  D -->|no| E[Moved]
  D -->|yes| F[Says that the old room will be<br/>deleted. Go on?]
  F -->|yes| G[Moved, old room deleted]
  F -->|no| H[Nothing changes]
```

- **A wall thermostat or sensor can move only if** it shows and sets its room's temperature, switches no heating itself, and is no Zone Controller **[D]**. The hot water plays no part: what it is controlled from can move, and nothing is said of it **[D]**. The page of a wired thermostat shows its room, which cannot be tapped **[D]**. Set up again as a temperature sensor (see above), it should be movable **[I]**. The app says nothing then of its room or its hot water **[D]**.
- **The app does not check** whether the new room has a thermostat or sensor already **[D]**. The help allows one in a room (3752302) **[D]**, so the server may refuse it **[I]**. This bridge does.
- **The app asks only when it is the last device of its room.** If the owner agrees, the room is deleted with the move (help 3746222) **[D]**.
- **Nothing is said of the measuring device,** also when the moved device was it. The server chooses **[I]**.
- **A room is only ever made by a move** into a new one on these pages, and only goes with its last device. There is no "delete room" **[D]**. No empty room can be made first (help 3392828) **[D]**.
- **A move is described for valves and wireless sensors** (help 3746222) **[D]**.
- **A new room asks only for its name.** Its first Zone Controller and schedule are the server's choice **[D]**. That the schedule goes with a room is not said either **[D]**.
- **A room's name** has 3 to 39 characters on this page, and 2 to 40 where it is changed **[D]**. Here 1 to 40 bytes, so an accented letter counts twice.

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
| The same with a receiver at the boiler, which tado recommends | The receiver for the boiler. The thermostat opens its own valve as well |
| Two floors, each with a wired thermostat and a zone valve | Each floor's thermostat, for the rooms of that floor |

- **A room has one at most.** It cannot call both a floor's thermostat and a receiver with V3+ devices (help 4689126) **[D]**.
- **tado's pages do not agree on underfloor heating.** Beside a receiver a wired thermostat opens its own valve, and its room calls the receiver too (help 3482224, 3487152) **[D]**. How that goes with the point above, is up to the server (`heating-setup.md`, H3). In the app a wired thermostat is always its room's Zone Controller, also beside a receiver: the others are listed and cannot be chosen **[D]**.

## Hot water

- **It is a room of its own in the app,** made and removed with the device that switches it, with no choice of either **[D]**.
- **What switches it** can be a wall thermostat, a receiver or an extension kit **[D]**. The server decides, most likely by how the device was installed **[I]**. Here the owner says so.

**Setting it up**

- **The app itself never asks** whether there is a tank, or what to control the hot water from **[D]**. The steps of the installation instructions come from the server, so a question there cannot be ruled out.
- **It cannot be added or taken away later in the app,** other than by removing the device that switches it **[D]**. tado's app for installers can turn on "Hot Water control" for a device that is already in the home **[D]**, and so can the installer menu on the device ([`boiler-connection.md`](boiler-connection.md)).

**Its page**

- **It lists every device that the server names for it,** what it is controlled from first **[D]**. It does not check that there is one for each job, so two that switch it would both show **[D]**. That the server never gives two is likely, as a home has one receiver at most **[I]**.
- **Some devices have a text and some have none** **[D]**:

| Device | What the page says of it |
| :--- | :--- |
| Wall thermostat that switches it, and that it is controlled from | It controls the hot water, whose settings can be seen and changed on it |
| Wall thermostat that it is only controlled from | The settings can be seen and changed on it |
| Extension kit that switches it | It controls the hot water |
| Wireless receiver, wireless temperature sensor | Nothing |

**A change made on the device**

- **On the device,** a second press of the button leads to the hot water, and the arrows change its temperature or turn it on and off (help 3405564) **[D]**. No timer for it is named there.
- **How long it lasts is a setting of the hot water,** the same as a room has **[D]**: until the next automatic change, for a time of 1 minute or more, or until someone ends it. More changes do not start the time again. What a new home has is up to the server. This bridge has the same three choices, for hot water with a schedule as for a zone: until the next block, for a duration, or indefinitely ([`schedules.md`](schedules.md)).

**Offline**

- **The server says whether the hot water is offline** **[D]**. By which device is not known, most likely the one that switches it **[I]**. This bridge goes by that one ([`local-apps.md`](local-apps.md)).
- **The app then names one device,** by the first of these that fits **[D]**: the only one in the home that is offline, whatever its job; the bridge; the one that switches the hot water.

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
| Receivers or extension kits | 1 (help 3403673, 3752262) | Not checked: more are taken as more Zone Controllers |
| Heating devices | 25 (help 3752262) | 64 |
| Devices in a room | 7 (help 3752302) | 7 |
| Thermostats or sensors in a room | 1 (help 3752302) | 1 |
| Rooms of one Zone Controller | 10 (help 4689126). The app does not check it | More are allowed |
| Temperature offset | -9.9 to +10.0 °C in steps of 0.1 | -10.0 to +10.0 °C |
| Highest water temperature | One for the home, for one device. Whole degrees or none, in a range that the server sets | One for each Zone Controller, 30 to 75 °C or none |

**The highest water temperature** is offered only for a home that the server says can have it **[D]**. Help 9720327 names OpenTherm, through a receiver or at least one wired thermostat. A boiler that is only switched on and off would not have it **[I]**.

- It applies to one device, the receiver's or, without one, that of the first wired thermostat installed (9720327). With several, the app names the device, and only tado's support can change it.
- With none, the app sends an empty value and says nothing of what the boiler then does **[D]**. Its own maximum should then apply **[I]**.
- The app suggests 50 to 60 °C for a boiler and 35 to 45 °C for underfloor heating **[D]**.
- Whether a boiler is switched or controlled digitally is not shown. It follows from the boiler chosen in the installation **[I]**.

**The rooms of one Zone Controller** may be a limit of the device. A wall thermostat has 11 places to listen to rooms (`:81-82`) **[D]**, one of them for the hot water **[I]**. Rooms beyond them would call for heat with nobody listening **[I]**. What tado's server does with an 11th room is not known. The bridge allows it.

## What this means here

### What fits already

| Point | The app | This bridge |
| :--- | :--- | :--- |
| Says what follows before a removal | Yes | The page asks, the framework does not |
| Rooms of a removed Zone Controller | Independent | Independent |
| Room with a wired thermostat | Keeps that one | The same |
| Measuring device | Owner chooses one. Who chooses when it leaves is not known | Owner chooses one, the bridge when it leaves |
| Empty room | Deleted | The same (`heating-setup.md`, "Zone rules") |
| Moving a wired thermostat | Not offered | Allowed, on purpose. It goes on controlling the zones it had |
| Boiler that may stay on | Not said | Said. The app has a server that can always reach the device later; here the owner should know |

### Zone Controllers, built 2026-12-24

Built and host-tested, not on hardware yet **[V host]**. The rules are in [`coordinator.md`](coordinator.md), "Each zone's controller".

| Point | The app | This bridge |
| :--- | :--- | :--- |
| Devices that drive a boiler or a zone valve | Any number | Up to 25 wall thermostats and receivers in a home, 10 of them controlling the heating ([`coordinator.md`](coordinator.md)) |
| Which device is it? | Never asked: each wired device is one | The same |
| Does a wall thermostat control the heating? | The owner says so at installation | Seen from what it does, else the owner says so |
| A second wired thermostat | A Zone Controller like the first | The same |
| A thermostat that only measures | Known | Works like a sensor (`heating-setup.md`) |
| Rooms of one Zone Controller | 10 by the help pages, not checked | More are allowed, and the owner hears what may follow |
| A room whose Zone Controller is not known | Does not happen, the server knows it | Changes are saved. That zone asks, its devices wait for the answer, and the others go on |

```mermaid
flowchart TD
  A[Which Zone Controller does this room have?] --> C{Is a wired thermostat<br/>in the room?}
  C -->|yes| Z2[That thermostat, fixed]
  C -->|no| B{Did the owner<br/>choose one, or none?}
  B -->|yes| Z[That one]
  B -->|no| D{Did a server have it so,<br/>and is the room its own?}
  D -->|yes| Z
  D -->|no| E{How many does<br/>the home have?}
  E -->|one| Z
  E -->|none| N[None]
  E -->|several| Q[Not known: asked for this room only.<br/>Until then its devices<br/>keep what they have]
```

**Why the question belongs to the zone, not to the home.** With two wired thermostats, a floor each, there is no right answer for the home. One device for all rooms would have the upper floor's valves call the ground floor's zone valve: the upper floor would stay cold while the ground floor was heated.

**For a home with one receiver or one wired thermostat** nothing is asked.

**Not settled:**

1. Two circuits were never captured. The path names the circuit (`h/<home>/c/<N>/config`) and `6060` binds a room to it (`:33`, `:1980`) **[D]**, so the protocol provides for it. That a second one runs with our documents is **[I]**.
2. Whether a wall thermostat that only measures takes role `09` or `03`, as tanoclo gives it. No capture was seen (`heating-setup.md`, H1).

### Faults fixed with it

Found in the review of 0c97aec, all in `bridge/coordinator/zone_config.c`. Each has a host test in `tests/host/test_zone_config.c`. `tests/host/test_zone_random.c` changes a home at random and looks for a controller that goes on heating with nobody told.

| Fault | Now |
| :--- | :--- |
| Asking what a removal does could itself set the boiler device | There is no such question any more |
| Removing the receiver or thermostat heard first set "none" for the home, though another was there | Only its own zones get none |
| With two of them and none set, the boiler device no longer got its circuit's document | Each gets its own, whatever is not known |
| A wrong choice could not be taken back once any device had this bridge's documents | It can until that device itself has read one |
| If the boiler device was missing at a start, the bridge forgot that it still had changes to hear | It hears them when it is back |
| Choosing another measuring device warned of a boiler that may stay on, also when the boiler device could be told | No warnings any more |
| Setting the boiler device that was already set could give the same warning | No warnings any more |
| Correcting the boiler device lost the owner's "none" for an empty room | The choice belongs to the room and stays |
| Setting "none" and then the first device again lost which rooms a server had left out | What was seen is kept apart from what was set |
