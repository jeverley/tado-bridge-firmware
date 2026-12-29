# An API for integrations

**A proposal, 2026-12-29. Nothing here is decided or built.** The config page is driven by a small HTTP API ([`config-page.md`](config-page.md), "The requests"). This note is about opening it to a program of the owner's choice, such as a Home Assistant integration, with the page and its protection as they are. It is for images with no server, on the IB01 and the ESP32-S3.

Marks as in the other notes: **[D]** read in a source, **[V build]** read from a linked image, **[V host]** run on a computer, **[I]** our own inference or choice. Line numbers are of `ec55491`. Nothing has run on hardware.

## In short

- The owner adds an integration on the config page and copies a key into it. The key lasts until it is removed.
- The integration reads zones, devices and hot water in one request, `GET /api/v1/state`, and is told in a few bytes if nothing changed.
- At first a key can only read. Changes come later, with a different kind of key that is never sent.
- Daily control stays with Matter and HomeKit.
- It does not copy tado's own server API ("Why not tado's own API").

```mermaid
flowchart LR
  O["Owner, page unlocked"] -->|"adds an integration"| P["Config page"]
  P -->|"key, shown once"| O
  O -->|"copies the key"| I["Integration"]
  I -->|"GET /api/v1/state, with the key"| A["API, read only"]
  P --> F["Bridge framework"]
  A --> F
  M["Matter or HomeKit"] -->|"daily control"| F
```

## What is there today

| Fact | Evidence |
| :--- | :--- |
| The page's key needs the button, and ends 10 minutes after the last change or after an hour. One browser at a time | `bridge/config/config_lock.h:22-23`, `config_lock.c`, `config_lock_ask()` **[D]** |
| `GET /api/home` has no temperature, humidity, demand or battery level. It does say whether a battery is low and a device is quiet | `bridge/config/config_home.c:117-118` **[D]** |
| `GET /api/schedules` has each zone's target, on or off, and whether a manual change stands | `bridge/config/config_schedule.c:62-76` **[D]** |
| Nothing sets a target. One change does send a command: `schedule_follow` | `bridge/config/config_change.c:123`, [`schedule-page.md`](schedule-page.md) **[D]** |
| Commands and the schedules' targets are not sent in a default build | `Makefile:93`, `boards/esp32s3/CMakeLists.txt:8`, `bridge/command.c` **[D]** |
| Changes to the set-up do not depend on that option: the devices are told of them in a default build with no server too | `BRIDGE_SEND` is used in `bridge/command.c` and a log line of `bridge_network.c` alone, not in `bridge/coordinator/zone_config.c` **[D]** |
| Reading the change bits clears them. HomeKit and Matter both take them | `bridge/include/bridge.h:172`, `src/homekit/hk_app.c:432`, `matter/mt_home.c:187` **[D]** |
| A second client is treated differently on the two boards ("One connection") | `src/web/web_tcp.c:115-123`, `boards/esp32s3/main/web_socket.c` **[D]** |

## The key

- **Added on the Bridge tab,** with a name of up to 24 bytes. The page is unlocked, so the owner has pressed the button. The key is shown once. If that answer is lost, the owner removes the integration and adds it again.
- **16 random bytes,** from the same source as the page's (`board_random_get()`).
- **It ends** when it is removed on the page, or at a factory reset. Removing the apps with the reset button leaves it.
- **The page lists** each integration by name and when it was last seen. That time is kept in RAM alone, so that reading never writes the flash.
- **Four at most.**
- **It can never** add or remove keys, unlock the page, or use the page's own requests.
- **The page's lock does not know of it,** so an integration never makes the page say "in use".

Two changes for the page's own list, both behind its unlock: `integration_new` with a name, whose answer has the key, and `integration_remove` with the integration's number.

**The key is kept as it is, not as a hash [I].** A hash would protect only against someone who reads the flash, and that person has the network key as well. Without it, reading needs no cryptography in the framework, which has none today.

### Where it is kept

In the framework's key-value store, as one record of 173 bytes at most.

| | Bytes |
| :--- | ---: |
| The store in an image with no server | 2,048 |
| What the framework can need, with all zones, names and controllers | 2,017 |
| Left | 31 |
| Four integrations | 173 |

Worked out from the code's own sizes, compiled **[V host]**. **So the store has no room in the worst case, and must grow by 256 bytes,** in RAM too. If it did not, a home with many zones could no longer save a change.

**An older image** keeps a record that it does not know, and does nothing with it: `kvs.c` checks only that the entries are whole **[D]**. But it refuses a store longer than its own 2,048 bytes (`bridge/storage/kvs.c:113`), and then takes the copy before it, or starts empty. That needs four integrations and nearly all 16 zones with long names. The same limit exists today between images with and without a server (`bridge/storage/kvs.h`).

## The requests

- **The path begins with `/api/v1/`.** What is there never changes its meaning. New fields can come, and an integration ignores those it does not know. A change that breaks this gets `/api/v2/`.
- **The page's own requests stay free to change.** They are not part of this promise.
- **Every request has the header `X-Integration-Key`,** and calls the bridge by its IPv4 address, as the page does. The bridge still answers no `OPTIONS`. So a website in the owner's browser gets nothing.
- **Each answer closes the connection,** so an integration never holds it.

| Request | Gives |
| :--- | :--- |
| `GET /api/v1/info` | `{"api":1,"firmware":"1a2b3c4","serial":"IB0000000000","can":["read"]}` |
| `GET /api/v1/state` | The home as it is now |
| `GET /api/v1/state?since=5f3a91c2` | `{"revision":"5f3a91c2","changed":false}` if nothing changed, else the whole state |

| Answer | Code | When |
| :--- | :--- | :--- |
| Nothing | 403 | No key, a wrong or removed one, or not called by an address |
| `{"result":"listening"}` | 409 | An ESP32-S3 that listens to another bridge has no home of its own to show |

**The bridge's serial names it,** in `info` alone and only with a key. Device serials are in `state` for the same reader, so it tells no more. It is left out on a board with no identity.

### The state

```json
{"zones":[{"id":3,"name":"Lounge","temp":2051,"humidity":4830,"on":true,"target":2100,"min":500,"max":2500,"follows":false,"scheduled":{"on":true,"target":1900},"ends":"next","demand":35,"reach":"heard"}],
 "devices":[{"serial":"VA0000000000","kind":"valve","zone":3,"temp":2051,"humidity":4830,"demand":35,"battery":80,"low":false,"reach":"heard","heard_s":412}],
 "unnamed":0,
 "hot_water":{"on":true,"reach":"heard"},
 "revision":"5f3a91c2"}
```

| Name | Is |
| :--- | :--- |
| `temp`, `target` | 0.01 °C. `humidity` is in 0.01 % |
| `on`, `target` | What is set now. **A zone that is off has `target` 500,** its frost protection (below). `scheduled` has the same while it says off |
| `min`, `max` | The targets that it takes. Left out for hot water that is only on or off |
| `follows` | It follows its schedule, under no manual change. Not one `mode` with `on`, as a zone can follow its schedule and be off by it |
| `scheduled` | What the schedule says now, in the same form (`bridge_schedule_now_get()`) |
| `ends` | When a manual change ends: `next`, at the schedule's next change, or `changed`, once somebody changes it (`bridge_schedule_until_changed_get()`). Only while there is one and the zone has a schedule |
| `demand`, `battery` | 0 to 100 % |
| `reach` | `heard`, `quiet` or `unknown`, by the framework's one rule (`local-apps.md`, C) |
| `heard_s` | Seconds since the device's last message |
| `unnamed` | Devices whose serial is not known yet |
| `hot_water` | Left out if there is none. It has `on`, `follows`, `scheduled`, `ends` and `reach` as a zone. With OpenTherm also `target`, `min`, `max` and `temp` |

- **Off is not cold without limit** (fork owner, 2026-12-29). tado does not let a room drop below 5 °C while its heating is off (tado help 3403597) **[D]**. So `target` always says what the zone is held at, and `on` tells off from a zone that is set to 5 °C. The model does not know this: it keeps the target from before, which `state` must not pass on for a zone that is off. Hot water has no frost protection here, so its `target` is left out while it is off.
- **The devices themselves appear to keep the 5 °C** **[I]**. The message that turns a zone off has no temperature. By freedo's reading of the firmware, the thermostat then sets the zone's target to 5.00 °C (`freedo/docs/PROTOCOL.md:1313-1325`), and an "off" in a stored week selects 5 °C (`:536-538`) **[D]**. No capture shows it, so it is to be tested on hardware before anyone relies on it.
- **What is not known is left out.** The framework does not always say so by itself, and these three would be wrong if passed on as they are **[D]**: a zone's target is 20 °C before its first report (`bridge/model/zone.c:80-81`), a battery level is 100 % before the first reading (`bridge.h:217-219`), and a zone's demand is 0. The first is known once `bridge_schedule_now_get()` answers, the others from the devices' own fields.
- **A device goes by its serial,** never by its place. One without is only counted in `unnamed`. Its serial comes with the first messages that name it (`bridge/messaging/exchange.c:769`), so an address in `bridge.h` is not worth adding.
- **A zone goes by tado's number for it.** The number of a zone that is gone is not given again until all 99 have been used ([`coordinator.md`](coordinator.md), "Zones and devices").

### The revision

**A checksum of the answer, not a counter [I].** The bridge makes the state's text without `heard_s`, and takes a CRC-32 of it.

- A counter would need a place in the code for every change, and would have to share the change bits with HomeKit or Matter. The checksum needs neither.
- A counter in RAM starts again at a restart. An integration that holds 42 from before could then be told that nothing changed. The checksum depends on the content alone.
- **What it costs:** the text is made twice for a full answer. The time for that on the IB01 is to be measured.
- **Its limits:** two different states have the same checksum once in 4 billion. A value that changes and changes back while one answer is being sent can be missed until the next change.

**Asking every 10 to 30 s is enough,** as devices report about every half hour (`bridge.h`, `BRIDGE_QUIET_S`). So there is no push.

## One connection

Both boards serve one client at a time, and they differ in what the next one meets:

| | IB01 | ESP32-S3 |
| :--- | :--- | :--- |
| While another is being answered | Refused at once (`web_tcp.c:115-123`) | Waits in line (`web_socket.c`, `listen(s, 1)`) |
| While another is open and idle | Takes its place | Takes its place |

The page asks again after half a second if a read fails, **but not after a change** (`bridge/config/config.html:127-131`), as that could make it twice. So on the IB01 a "Save" that meets an integration's request would fail, and say so. It is rare, as an answer is short.

**Proposed for step 2:** on the IB01 the next client waits too. lwIP has two connections there with no server and no HomeKit (`src/lwipopts.h:114`), one of them for the update, which keeps its priority over the page. If that does not work out, an integration's request gives way to the page.

## Protection

| | Reading | Changing |
| :--- | :--- | :--- |
| Way | A: the key goes along with the request | B: the request is signed with the key, which is never sent |
| Someone who listens on the home network | Can read the home too, for as long as the key lasts | Cannot make a change or repeat one. Can still read what is answered |
| Works with | Any tool, `curl` too | A few lines of code |

**One key must not do both.** A key that was sent for reading has been heard by whoever listens, who could then sign changes with it. So a key is of one kind from the start: one that reads and is sent, or one that may change things and always signs, also when it reads. The record has a place for the kind from step 1, and the page asks for it once there are two.

**Why not sign everything?** For reading it gains little, as the answers can be overheard in any case. It would cost the use of ordinary tools.

**Signing, for step 4 [I]:**

- HMAC-SHA256 over the method, the path, the bridge's number for this start, a number that goes up, and the body.
- The bridge makes a random number at each start and gives it in `info`. So it keeps the last number of each key in RAM alone, and an old request is worth nothing after a restart. Nothing is written to flash for it.
- The code is partly there **[V build]**: HMAC is linked with HomeKit and with Matter. The plain image has SHA-256 alone, from its update check, so it needs the rest. The framework gets it from the board, as it has no cryptography of its own.
- The longest line that a request may have is 64 bytes (`config_page.h:17`), and a signature needs more.

**HTTPS** is left out: certificates that every client would complain about, and memory that the IB01 does not have **[I]**.

**The gaps that are left:** the page is not encrypted, so a key can be overheard at the moment it is shown. The answers have zone names and serials, which someone who listens can read. And a key gives that access for months, where the page's gives it for minutes.

## Why not tado's own API

Could the bridge speak as tado's server does, so that Home Assistant's own tado integration or Tado CE works with it? **Recommended: no.**

| For | Against |
| :--- | :--- |
| Its form is known, and tools exist | **They would not find the bridge.** The library `python-tado` 0.19.5 has tado's addresses fixed in its code (`PyTado/http.py:30-36`, `:402`, `:472`) **[D]**, and they are HTTPS. Pointing them elsewhere takes a changed library, or false names and certificates in the owner's network |
| tanoclo offers tado's paths already (`bench-radio.md:235`) | **Signing in is tado's OAuth,** with a browser and tokens that are renewed **[D]**. The bridge would have to imitate it |
| | **It is large.** That library reads the user, homes, zones, zone states, capabilities, timetables, weather, presence and mobile devices, each with its own path **[D]**. Most of them the bridge does not have, and would have to make up |
| | **It is not ours to keep stable.** tado can change it, and its form is not published as a standard **[I]** |

What the core integration and Tado CE each need beyond that library was not read in their source.

**What we take from it** is the zone numbers, which are the same, so a program can match zones. If somebody wants tado's form after all, a small program on a computer can translate from this API. For Home Assistant a small integration of its own is less work than an imitation. And an owner who wants tado's API on their own network has tanoclo, with a server.

## What tado's API teaches

Read from `python-tado` 0.19.5 alone (`PyTado/zone/my_zone.py`, `PyTado/interface/api/my_tado.py`), not from tado's own documentation **[D]**.

| tado's API | Here |
| :--- | :--- |
| A manual change lies over the schedule and says how it ends | In `state`: `on` and `target`, `scheduled`, `ends`. The framework has all three already |
| Power and temperature are apart, and a zone that is off need have no temperature | `on` and `target` are apart too. A zone that is off has its frost protection as `target` |
| Each zone says what it can do | `min` and `max` |
| Each manual change can have its own end: the next block, a timer, or none. The zone has a default | One setting for each zone, and no timer ([`schedule-page.md`](schedule-page.md), "Left out"). Matter runs its own for a boost of the hot water. **Open, for step 5:** question 10 |
| An open window is part of a zone's state: detected, and apart from that active | **Proposed, not built:** "detected" in the model |

**The open window [I].** The bridge answers a device's `PUT h/<home>/z/N/ow` and drops what it says (`bridge/coordinator/request.c:221-223`) **[D]**. The model would get one field for each zone and a change bit, with a test. The bridge would still do nothing about it, as that is above the framework ([`coordinator.md`](coordinator.md), "In short"). It is a job of its own and no step here waits for it. Whether devices report a window with the documents that this bridge gives them was not checked, and only hardware can show that they do.

**Not taken:** a time for each reading, as devices send only what changed and an old reading can still be right; three timetables for each zone, as one week holds them; weather, for which the bridge has nothing to go by; early start, which would need a design of its own, as the bridge would have to learn how fast each room warms up. Home and away is proposed below. The child lock is planned for after H8 (`coordinator.md`).

## Home and away

**Proposed as a later step, not decided or built** (fork owner, 2026-12-29: the schedule should have the same options as tado's). The bridge cannot know who is at home, but an integration can tell it. The schedule keeps tado's options, but away itself is a state of each zone.

### How tado has it

| Layer | In tado's API | Meaning |
| :--- | :--- | :--- |
| Home | `presence`, `presenceLocked` | One state for the whole home, set by the phones' location or by hand |
| Zone | `awayConfiguration` | A heating zone: `minimumAwayTemperature`, 5 °C by default, which means off. Hot water: on or off, and a temperature |
| Time block | `geolocationOverride` | True: the block applies also while the home is away. False by default |

Sources: the types of `node-tado-client` 1.1.1, tado help 3387209, `tanoclo/ws-server/api/openapi.yaml:7591-7600` **[D]**. Hot water has the same choice for each block as a heating zone (fork owner, from the tado app).

### What the devices are sent

freedo captured tado's cloud at such a switch (`freedo/docs/PROTOCOL.md:204-261`) **[D]**. The cloud works out each zone's target and writes it, one message for each zone, all within about 20 s and to a sleeping valve later:

| Tag | Home | Away, with an away temperature | Away, at the default |
| :--- | :--- | :--- | :--- |
| `6160` | 1 | 2 | 2 |
| `61e0`, on | 1 | 1 | 0 |
| `6200`, the target | The schedule's | The away temperature | Left out |

- **`6160` looks like a label only.** freedo found no use of it for the target in the thermostat's firmware (`:1325`), by reading alone.
- **`6440`=1 goes along** when the target of a zone with no manual change really changes (`:249-257`), a rule that freedo inferred from 16 messages.
- **A manual change** that is to stay does stay. One that ends "at the next automatic change" ends at the switch (`:296-306`).
- **Hot water was off in away** in the captures, except under a manual change (`:380-401`). **Sources conflict:** freedo takes it as having no away setting, while tado's API and app have one. That home probably had it set to off **[I]**.
- **A block that ignores away is in no capture.** tanoclo stores the choice, and no use of it was found there. freedo does not have it.

### What Matter means by it

Matter's presets are set for each thermostat, and "Unoccupied" is defined as "The thermostat-controlled area is unoccupied". Only "Vacation" speaks of the people: "Users are on vacation" (`connectedhomeip`, `data_model/1.4/clusters/Thermostat.xml:229-241`) **[D]**. No cluster for a whole home being empty was found in its list. So whoever knows that everybody has left tells each thermostat **[I]**.

### The design

**With no server, away is a state of each zone, not of the home.** Each zone gets its own message with its own target, so nothing found so far makes them switch together, except that tado's cloud does it so **[I]**. tado's model stays for setups with a server.

| | No server | tado's cloud or another server |
| :--- | :--- | :--- |
| Who decides | The bridge | The server |
| Away | Each zone by itself | What the server sends: with tado, the same for all |
| Set through the bridge | Yes | No, only shown |

1. **Each zone, and the hot water, is home or away by itself,** kept over a restart. A program with a key for changes sets it, or the page, or a Matter app. The bridge never guesses it.
2. **"Away" and "home" for the whole home set all zones at once,** in one request and with one button on the page. This is an action and not a second state, so the two cannot disagree. The page and the API say "away" for the home when all zones are.
3. **Each block says whether it follows away,** yes by default, for zones and hot water. The page can set it for all blocks of a zone at once. A block that ignores away does so also when its zone alone was set to away. `state` and the page then say both.
4. **Each zone has its away setting.** A heating zone: a temperature, or off, which keeps 5 °C. Hot water: off by default, or on, with a temperature over OpenTherm only.
5. **Away takes the place of what the schedule says,** and is no manual change. The bridge writes it as it writes a change of block (`bridge/messaging/exchange.h`, `exchange_program_set()`).
6. **`6160` stays 1 (home) in every message, as today.** So away is an ordinary schedule message with another target. tado sends one value for the whole home, and zones that differ are in no capture. It also avoids the open point on hot water: with `6160`=2, it is not verified that the thermostat keeps it on without a manual change (`freedo/docs/PROTOCOL.md:400-401`). Whether `6440` is needed is to be settled in the design of this step: tado sends it at a switch, and not at a change of block.
7. **A manual change** that ends at the next block also ends when its zone goes to away or back. One that stays until changed stays.
8. **A zone with no schedule** cannot be set to away, as it has nothing to return to. The action for the whole home leaves it out. A new zone has none until the owner adds one ([`pairing-journey.md`](pairing-journey.md), "Schedules").
9. **Matter** gets a second preset, "Away", of the type Unoccupied, beside "Schedule", for each zone that has a schedule. Choosing it sets that zone alone, and "Schedule" ends it. There is no preset of the type Vacation, as it would suggest the whole home. How hot water shows it is open, as it has modes in place of presets ([`matter.md`](matter.md)). **HomeKit** has nothing for it and shows the target alone.
10. **In Home Assistant** an "away" preset then changes its own zone only. In its tado integration it switches the whole home (fork owner, 2026-12-29).
11. **"An app says that people are away" and "this zone follows away" are kept apart in the code.** Matter's suggestions, which came with 1.6, work that way: an app suggests a preset and the thermostat decides. They can then be added later with no new design ([`matter.md`](matter.md), "Matter 1.7").

**Stored form.** A block has three bits to spare (`bridge/include/bridge.h`, "Configure: schedules"), and this takes one, so weeks do not grow. Each zone's state and setting need a small place of their own, not yet worked out.

**Risks:**

- **An app may tell one thermostat and expect the whole home to follow,** as with tado. The other zones then go on heating. That wastes energy, but the opposite mistake turns down rooms with people in them.
- **Coming home resets every zone,** also a spare room that was set to away by itself. A zone that should stay low is better given a low target that stays until changed.
- **An older image refuses a week that uses the bit** (`bridge/coordinator/schedule.c:78-103`), so that zone would run no schedule after going back to one.
- **A week changed in a Matter app loses the choices for its blocks,** as Matter has no field for them. Either blocks that start at the same time keep theirs, or the page says that they were reset.
- **If the program that sets it stops, zones stay away.** The page must show this and be able to end it.
- **If the bridge fails while the home is away,** devices that hold a week run it after 25 minutes (`freedo/docs/PROTOCOL.md:585-586`), and it has no away setting, so the home probably heats as normal **[I]**.

**To test:** which presets the real apps show and can set for each zone, and on hardware that a zone follows its away target with `6160`=1.

**When:** after step 5 and its run on a real bridge, as it changes what devices are told. It changes the decision of 2026-12-22 that away stays above the framework ([`coordinator.md`](coordinator.md), "In short"). Left out: preheating before arrival, as a program can end away early, and tado's three stored groupings of the days.

## Beside `companion.md`

That draft has schedules entered from Home Assistant over its HomeKit connection ([`companion.md`](companion.md)).

| | Over HomeKit | This API, with signed changes |
| :--- | :--- | :--- |
| Encrypted | Yes | No |
| Images | HomeKit's alone, so not the ESP32-S3 | All with no server |
| Programs | Home Assistant alone | Any |
| Stands on | An inner part of Home Assistant that is not a public interface | HTTP |
| Set-up | Nothing to type in | A key to copy |
| Readings, set-up, diagnostics | Would each need more messages | The same way in |

**Recommended:** this one, as one way in is enough. The draft is marked as replaced once step 4 is agreed. Its ideas for the integration itself, such as the Schedule helper as an editor, stay of use.

## Memory

Measured on 2026-12-29 at `ec55491`, with GCC 13.2.1 and the default options **[V build]**. "Fixed memory free" does not count the 4 KB kept for the main stack.

| IB01 image | Fixed memory free | Program flash free, of 448 KB |
| :--- | ---: | ---: |
| `SERVER_MODE=none` | 22,660 | 184,160 |
| `SERVER_MODE=none HOMEKIT=1` | 7,920 | 28,420 |
| `SERVER_MODE=none MATTER=1` | 12,572 | 92,408 |

`config-page.md` has older figures, about 20 KB and 7.5 KB **with** the reserve. The savings of 2026-12-27 came after them.

**Steps 1 and 2 should cost** about 0.4 KB of memory, 256 bytes of it the store, and 3 to 5 KB of flash **[I]**. All three images have room for that. HomeKit's flash is the tightest.

## Steps

| Step | Content | Done when |
| :--- | :--- | :--- |
| 1 | The keys: store, page, checks | Host tests of every way in, a removed key refused at once, the lock's tests unchanged, a full store. `fw-reviewer` review, as storage and access change |
| 2 | `info` and `state`, and the next client waits on the IB01 | Host tests of each field while it is not known, and of a page and an integration at once. A small Python example that reads a home from `config_serve`. Memory and time measured |
| 3 | This note becomes the reference | Someone can build on it without reading our code |
| 4 | Signed keys, then the page's changes and schedules | Repeated, changed and old requests refused. Review |
| 5 | Targets and modes | Only once commands have run on a real bridge, and question 10 is settled, as it decides the form of a command |
| Later | Home and away, as above | Host tests, a review as storage and what devices are sent change, and a run on a real bridge |
| Later | A Home Assistant integration, in a repository of its own | A design of its own |

Each step is for both boards. Step 4 lets a program change what devices are told, also in a build that sends no commands ("What is there today").

The target drawing in [`bridge-interfaces.md`](bridge-interfaces.md) gets the integration once this is agreed.

## For the owner to decide

| # | Question | Recommendation |
| :--- | :--- | :--- |
| 1 | Is it for set-up, schedules, diagnostics and readings, with daily control left to Matter and HomeKit? | Yes |
| 2 | Read only, to begin with? | Yes |
| 3 | How is it protected? | A for reading and B for changes, but with a separate key for each |
| 4 | Is the key made on the page and copied by hand? | Yes |
| 5 | Does the IB01 get it too? | Yes. It has the memory |
| 6 | Does it replace the draft in `companion.md`? | Yes, once step 4 is agreed |
| 7 | Do images with a server get the readings? | Not now |
| 8 | Does it take the form of tado's own server API? | No |
| 9 | May the framework's store grow by 256 bytes, with the limit for older images above? | Yes |
| 10 | Before step 5: may a command say when it ends, also after a time, with the zone's setting as the default? | Yes, with the timer in the framework, once for Matter and this API. It reopens the choice to leave a timer out |
| 11 | Does the model get "open window detected" for each zone? | Yes, as a job of its own |
| 12 | Does the framework get home and away, for each zone and with one action for the whole home? | Yes, after step 5 |
