# An API for integrations

**Built so far (2026-12-30): one key, reading the home with all its settings, changing its set-up and schedules, and setting temperatures.** It is host-tested, also with `curl` and, for reading, three Python libraries, and has never run on hardware. A default build sends no commands to devices, so there a temperature is refused (`BRIDGE_SEND=0`). The API lets a program of the owner's choice, such as a home automation system, use a bridge that runs the home itself. The bridge's own config page uses the same requests. It is for images with no server, on the IB01 and the ESP32-S3.

Marks as in the other notes: **[D]** read in a source, **[V build]** read from a linked image, **[V host]** run on a computer, **[I]** our own inference or choice. Nothing has run on hardware.

## In short

- The owner makes a key on the config page and copies it into each program. There is one key for the home. It lasts until it is replaced or removed.
- A program reads the zones, the devices and the hot water, each with a request of its own, and is told in a few bytes if nothing changed.
- **The key itself is never sent.** Every program shows that it has it with HTTP Digest, which common tools and libraries know.
- It is RESTful: a path names a thing, the method says what to do with it, and the usual HTTP codes say how that went.
- With the key a program reads the home, changes the set-up and schedules ("Step 3: changes"), and sets temperatures ("Step 4: targets and modes").
- **One API for the page and for programs** (fork owner, 2026-12-30). They differ in how they show that they may: the page with the bridge's button, a program with the key.
- It does not copy tado's own server API ("Why not tado's own API").

```mermaid
flowchart LR
  O["Owner"] -->|"presses the button"| P["Config page, unlocked"]
  P -->|"key, shown once"| O
  O -->|"copies the key"| I["Integration"]
  I -->|"/api/v1/..., signed with the key"| A["API"]
  P -->|"/api/v1/..., with its unlocked session"| A
  A --> F["Bridge framework"]
  M["Matter or HomeKit"] -->|"daily control"| F
```

## To try it

On a computer, with a made-up home (`config-page.md`, "How it is built"), or with a bridge's IPv4 address:

```
curl --digest -u api:<key> -H "X-Bridge-Api: 1" http://192.168.1.20/api/v1/zones
```

`tools/api/read-home.py` is a small example in Python. It shows the zones, and again whenever something changes.

## The key

- **Made on the Bridge tab,** with the page unlocked, so the owner has pressed the button. It is shown once. If it is lost, the owner makes another.
- **16 random bytes,** from the same source as the page's (`board_random_get()`), given as 32 hexadecimal digits.
- **One for the whole home** (fork owner, 2026-12-30). Replacing it cuts off every program until each has the new one.
- **It ends at once** when it is replaced or removed. A factory reset removes it. Removing the apps with the reset button leaves it.
- **The page shows when it was last used.** That time is kept in RAM alone, so reading never writes the flash.
- **It can never** make or remove a key, add an app, unlock the page, reset the bridge or update the firmware.
- **The page's lock does not know of it.** A program never makes the page say "in use", nor keeps it unlocked.

**Kept as it is, not as a hash [I]:** Digest needs the key itself on both sides. Somebody who can read the flash has the network key as well.

**Where:** in the framework's store, 20 bytes with its header (`bridge/config/config_access.h`). With all zones, names, controllers and the time zone, 47 of its 2,560 bytes were left. Step 4 made the store larger for a record of its own, and 12 of 2,768 are left. The compiler checks that all of it fits (`bridge/coordinator/zone_config.c`). An older image keeps the record and does nothing with it, as its store checks only that the entries are whole **[D]**.

## The requests

- **The path begins with `/api/v1/`.** What is there never changes its meaning. New fields can come, and a program ignores those that it does not know. A change that breaks this gets `/api/v2/`.
- **Requests with no `v1`** (`/api/status`, `/api/unlock`, `/api/log` and so on) are private to the page and may change at any time.
- **Each answer closes a program's connection,** so it never holds it. The unlocked page keeps its own while it reads.

| Path | Is |
| :--- | :--- |
| `/api/v1/bridge` | The bridge itself |
| `/api/v1/zones`, `/api/v1/zones/3` | The zones, or one by its number |
| `/api/v1/devices`, `/api/v1/devices/VA0000000000` | The devices, or one by its `id` |
| `/api/v1/hot_water` | The hot water |
| `/api/v1/zones/3/schedule`, `/api/v1/hot_water/schedule` | A schedule ("A week") |
| `/api/v1/apps` | The apps of Matter or HomeKit that are paired. Only in an image that has one of them |

**Every 10 to 30 s is enough to ask,** as devices report about every half hour (`bridge.h`, `BRIDGE_QUIET_S`). So there is no push.

**There is no request for all at once** (fork owner, 2026-12-30; until then `/home` was one, for less than a day). It would be a second way to read the same, to be kept as long as `/api/v1` is. Between two requests a device can come or go, so a zone may name one that is not in the list of devices. The next look puts that right. One answer for all would only make this rarer, as it too is made while it is sent. If it is missed, it can be added later and breaks nothing.

| Answer | When |
| :--- | :--- |
| 200 | Here it is |
| 304 | Nothing changed ("What changed") |
| 401, with a `WWW-Authenticate` header | The key is wrong, or its proof is still missing or used up. A library asks again by itself |
| 403 | There is no key, the header `X-Bridge-Api` is missing, or the bridge was not called by its IPv4 address |
| 403 `{"state":"locked"}` | To the page: its session has ended |
| 404 `{"error":"not_found"}` | There is no such zone, device or path |
| 404 `{"error":"no_schedule"}` | The zone has none |
| 405 `{"error":"not_allowed"}` | The path does not take this method. `Allow` names those that it takes |
| 409 `{"error":"listening"}` | An ESP32-S3 that listens to another bridge has no home of its own to show. `/bridge` still works, and says so |
| 503 `{"error":"busy"}`, with `Retry-After: 1` | A schedule is being read from the flash. Ask again |

### What they say

`/bridge`, one of `{"zones":[...]}`, one of `{"devices":[...]}`, and `/hot_water`, here a line each:

```json
{"api":1,"firmware":"1a2b3c4","serial":"IB0000000000","can":["read","change"],"ready":true,"time_zone":"GMT0BST,M3.5.0/1,M10.5.0","day":2,"time":"14:05","key":{"used_s":0}}
{"id":3,"name":"Lounge","temp":2051,"humidity":4830,"schedule":true,"on":true,"target":2100,"follows":false,"scheduled":{"on":true,"target":1900},"ends":"next","min":500,"max":2500,"demand":35,"reach":"heard","measuring":"VA0000000000","controller":"BR0000000000"}
{"id":"VA0000000000","kind":"valve","zone":3,"temp":2051,"humidity":4830,"demand":35,"battery":80,"low":false,"reach":"heard","heard_s":412,"offset":0,"due":false,"needs":[]}
{"name":"Hot water","device":"BR0000000000","schedule":true,"on":true,"follows":true,"scheduled":{"on":true},"reach":"heard","control":null}
```

**Readings and what is set,** of a zone, a device or the hot water:

| Name | Is |
| :--- | :--- |
| `temp`, `target` | 0.01 °C. `humidity` is in 0.01 % |
| `on`, `target` | What is set now. **A zone that is off has `target` 500,** its frost protection (below). `scheduled` has the same while it says off |
| `min`, `max` | The targets that it takes. Left out for hot water that is only on or off |
| `schedule` | Whether it has one. Left out for a moment after a start, until the flash was read |
| `follows` | It follows its schedule, under no manual change. False without a schedule. Not one `mode` with `on`, as a zone can follow its schedule and be off by it |
| `scheduled` | What the schedule says now, in the same form (`bridge_schedule_now_get()`). Only with a schedule |
| `ends`, `left_s` | How a manual change ends, and the seconds that are left of a duration ("Step 4: targets and modes"). Only while there is one |
| `command` | What became of the last command, as there |
| `demand`, `battery` | 0 to 100 % |
| `kind` | `valve`, `thermostat`, `sensor`, `receiver` or `unknown` |
| `reach` | `heard`, `quiet` or `unknown`, by the framework's one rule (`local-apps.md`, C) |
| `heard_s` | Seconds since the device's last message |

**The set-up** (`bridge/config/config_state.c`):

| Of | Name | Is |
| :--- | :--- | :--- |
| The bridge | `can` | What this API does here: `read` and `change` |
| | `ready` | False just after a start, while nothing can be changed yet |
| | `listening` | It listens to another bridge ([`debug-log.md`](debug-log.md)). Only on a board that can |
| | `time_zone`, `day`, `time` | The rule for its clock, and its local time, with 0 for Monday. Left out while not set or not known |
| | `key` | `null` if there is none, and `used_s`, the seconds since it was last used |
| A zone | `measuring` | The device that measures it, or null |
| | `controller` | The device that calls the boiler for it, or null. Left out if it is not known. `controller_lost` is true if it is no longer there |
| | `new` | The bridge made this zone for a new device, and nobody has confirmed it |
| A device | `id` | Its serial, or its place until that is known (below) |
| | `offset` | What is added to its reading, in 0.01 °C |
| | `due` | It has not read the last change yet |
| | `needs` | What is missing, as a list of `interface`, `water_max`, `hot_water`, `reports`, `controller`, `place` and `circuit` (more than 10 control the heating) |
| | `wait`, `unplaced` | Why it has no zone yet: `kind`, `controller_full`, `controllers`, `no_zone` or `home`. And that it is one that `home` waits for ([`pairing-journey.md`](pairing-journey.md)) |
| | `controls`, `interface`, `water_max` | A thermostat or receiver: whether it switches the heating, how it is wired to the boiler, and the hottest heating water in °C, 0 for no limit |
| | `zones_to_take` | It came while these zones have no controller, and somebody has to say whether they use it |
| The hot water | `device`, `control` | What switches it, and which device it can also be set from, or null |
| | `tank` | The boiler has one. Only with OpenTherm |
| The apps | `name`, `list`, `open_s` | The protocol, its apps, and how long another one can still be added. The code for that shows on the unlocked page alone |

- **Off is not cold without limit** (fork owner, 2026-12-29). tado does not let a room drop below 5 °C while its heating is off (tado help 3403597) **[D]**. So `target` always says what the zone is held at, and `on` tells off from a zone that is set to 5 °C. The model does not know this: it keeps the target from before, which is not passed on for a zone that is off. Hot water has no frost protection here, so its `target` is left out while it is off.
- **The devices themselves appear to keep the 5 °C** **[I]**. The message that turns a zone off has no temperature. By freedo's reading of the firmware, the thermostat then sets the zone's target to 5.00 °C (`freedo/docs/PROTOCOL.md:1313-1325`), and an "off" in a stored week selects 5 °C (`:536-538`) **[D]**. No capture shows it, so it is to be tested on hardware before anyone relies on it.
- **What is not known is left out.** The framework does not always say so by itself, and these three would be wrong if passed on as they are **[D]**: a zone's target is 20 °C before its first report (`bridge/model/zone.c`, `zone_slot_init()`), a battery level is 100 % before the first reading (`bridge.h`, `bridge_device_battery_get()`), and a zone's demand is 0. `config_state.c` takes the first only once `bridge_schedule_now_get()` answers, and the others from the devices' own fields.
- **A device goes by its serial.** That comes with the first messages that name it. Until then, up to an hour after it was paired, its `id` is its place in the bridge's list, `slot5`, so that it can be seen and removed. That one ends once the serial is known, and another device can have it later. A program should not keep it.
- **A zone goes by tado's number for it.** The number of a zone that is gone is not given again until all 99 have been used ([`coordinator.md`](coordinator.md), "Zones and devices").

### What changed

**HTTP's own way:** each answer has an `ETag`, and a program sends it back as `If-None-Match`. If nothing changed, the answer is 304 with no text.

- **It is a checksum of the text without `heard_s`, `used_s`, `open_s`, `day` and `time`,** which change by themselves, so it is a "weak" one: `W/"5f3a91c2"` **[I]**. A counter would need a place in the code for every change, and one in RAM starts again at a restart.
- **What it costs:** the text is made twice for a full answer: for the tag, and to send it. The time for that on the IB01 is not measured, as it takes hardware.
- **Something that changes while it is sent, and changes back,** is not missed: the bridge compares what it sent with the tag, and every tag is another one after that. They are also other ones after a restart.
- **Its limits:** two different texts have the same tag once in 4 billion. A tag stands for one path, and the first one in the header counts.

## Protection

**HTTP Digest with SHA-256 (RFC 7616).** It is what a router or camera without HTTPS uses at its best. The bridge gives a number (a "nonce"). The program sends a hash of the key, that number, a count that goes up, the method and the path. The bridge works out the same hash and compares.

| | |
| :--- | :--- |
| User name | `api`. The key is the password |
| Realm | `tado-bridge` |
| Algorithm, `qop` | `SHA-256`, `auth`. Nothing weaker is taken: no MD5, and no key that is sent as it is |
| Also needed | The header `X-Bridge-Api` with any value, and the bridge's IPv4 address in place of a name |

**The page shows its own key instead,** in `X-Config-Key`, which it got with the press of the button and which ends with its session ([`config-page.md`](config-page.md), "Unlocking"). With that header the other key is not looked at.

- **A request that was overheard is worth nothing.** It fits one method and path, and its number and count are used up.
- **A website in the owner's browser gets nothing.** A browser that knows the key would add it by itself to what another website asks for. But it lets that website send our header only if the bridge agrees when asked with `OPTIONS`, and it never does. Without the header the answer is 403 and does not ask for a key, so a browser shows no window for one either.
- **Several programs at once** each get a number of their own. The bridge remembers the four that were used last, and one more program only means that some requests are made twice. A stranger who asks for numbers all day does not push those four out. After a restart every program gets a new number, and its library does that unseen.
- **The bridge keeps no list of the numbers it gave.** Each has a part that only it can make (`config_access.c`). Its own answers are compared in a time that does not depend on where they differ.

**It was tried with** `curl` 8.5.0, `requests` 2.34.2, `httpx` 0.29.0 and `aiohttp` 3.14.5, the last with eight requests at once **[V host]**. Home Assistant uses `aiohttp`.

**The gaps that are left:**

- **Readings can be overheard** by someone who can listen on the home network, with zone names and serials. So can the page's key, which is sent as it is, while the page is unlocked. That was so before.
- **The key can be overheard at the moment it is shown,** as the page is not encrypted.
- **Someone who can alter the traffic,** and not only listen, could change what an answer says, and later what a change says while it is on its way: with `auth`, Digest does not cover the body. Full encryption would close all three and could come with a later version. HTTPS is left out for its certificates, which every client would complain about, and its memory **[I]**.

## One connection

Both boards serve one client at a time, and **the next one waits** ("The page keeps working while an integration is connected"):

| | IB01 (`src/web/web_tcp.c`) | ESP32-S3 (`web_socket.c`) |
| :--- | :--- | :--- |
| While another asks or is answered | Its first packet is not answered. Every system sends that again by itself, after about 1, 3 and 7 s, so it takes a little longer. Behind one that is slow to send or read, up to 20 s, a program with a shorter limit can fail and has to ask again | It waits in line |
| While another is open and idle | It takes its place | It takes its place |

Until 2026-12-30 the IB01 refused the next client at once. A "Save" on the page that met another request would then have failed, as the page does not ask twice for a change.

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
| A manual change lies over the schedule and says how it ends | `on` and `target`, `scheduled`, `ends` |
| Power and temperature are apart, and a zone that is off need have no temperature | `on` and `target` are apart too. A zone that is off has its frost protection as `target` |
| Each zone says what it can do | `min` and `max` |
| Each manual change can have its own end: the next block, a timer, or none. The zone has a default | **Built:** the same three ends as tado, as the zone's default and for each change ("How a manual change ends") |
| An open window is part of a zone's state: detected, and apart from that active | **Agreed, not built:** "detected" in the model |

**The open window [I].** The bridge answers a device's `PUT h/<home>/z/N/ow` and drops what it says (`bridge/coordinator/request.c:221-223`) **[D]**. The model would get one field for each zone and a change bit, with a test. The bridge would still do nothing about it, as that is above the framework ([`coordinator.md`](coordinator.md), "In short"). It is a job of its own and no step here waits for it. Whether devices report a window with the documents that this bridge gives them was not checked, and only hardware can show that they do.

**Not taken:** a time for each reading, as devices send only what changed and an old reading can still be right; three timetables for each zone, as one week holds them; weather, for which the bridge has nothing to go by; early start, which would need a design of its own, as the bridge would have to learn how fast each room warms up. Home and away is proposed below. The child lock is planned for after H8 (`coordinator.md`).

## Home and away

**Agreed for later, not built** (fork owner, 2026-12-30, "Decided", 12; asked for on 2026-12-29, as the schedule should have the same options as tado's). The bridge cannot know who is at home, but an integration can tell it. The schedule keeps tado's options, but away itself is a state of each zone.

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

### Why turning zones off is not enough

An app that knows no "away" can turn each thermostat off when everybody has left. That is a manual change, and by default it ends at the schedule's next change, so **an empty home is heated again from the next block on**. Changed to "indefinite" it stays off, but then each zone has to be turned back on, and a target that somebody had set by hand is lost. Away is a state beside the schedule: it stays over any number of blocks, and "home" goes back to what the schedule says by then **[I]**.

### The design

**With no server, away is a state of each zone, not of the home.** Each zone gets its own message with its own target, so nothing found so far makes them switch together, except that tado's cloud does it so **[I]**. tado's model stays for setups with a server.

| | No server | tado's cloud or another server |
| :--- | :--- | :--- |
| Who decides | The bridge | The server |
| Away | Each zone by itself | What the server sends: with tado, the same for all |
| Set through the bridge | Yes | No, only shown |

1. **Each zone, and the hot water, is home or away by itself,** kept over a restart. A program with the key sets it, or the page, or a Matter app. The bridge never guesses it.
2. **"Away" and "home" for the whole home set all zones at once,** in one request and with one button on the page. This is an action and not a second state, so the two cannot disagree. The page and the API say "away" for the home when all zones are.
3. **Each block says whether it follows away,** yes by default, for zones and hot water. The page can set it for all blocks of a zone at once. A block that ignores away does so also when its zone alone was set to away. The API and the page then say both.
4. **Each zone has its away setting.** A heating zone: a temperature, or off, which keeps 5 °C. Hot water: off by default, or on, with a temperature over OpenTherm only.
5. **Away takes the place of what the schedule says,** and is no manual change. The bridge writes it as it writes a change of block (`bridge/messaging/exchange.h`, `exchange_program_set()`).
6. **`6160` stays 1 (home) in every message, as today.** So away is an ordinary schedule message with another target. tado sends one value for the whole home, and zones that differ are in no capture. It also avoids the open point on hot water: with `6160`=2, it is not verified that the thermostat keeps it on without a manual change (`freedo/docs/PROTOCOL.md:400-401`). Whether `6440` is needed is to be settled in the design of this step: tado sends it at a switch, and not at a change of block.
7. **A manual change** that ends at the next block also ends when its zone goes to away or back. One that stays until changed stays.
8. **Away has no duration and no timer,** so it takes none of the 60 writes in a row that changes with a duration have ("In the flash"). One request for the whole home is one write. A Matter app has no such request, and sets one thermostat after the other: zones set within about a quarter of a second share a write, and the others take one each. That must not use up a limit after which zones are no longer kept, as a state that is lost in a power cut would heat an empty home. A write is needed only when a zone's state changes, so an app that repeats itself costs nothing.
9. **A zone with no schedule** cannot be set to away, as it has nothing to return to. The action for the whole home leaves it out. A new zone has none until the owner adds one ([`pairing-journey.md`](pairing-journey.md), "Schedules").
10. **Matter** gets a second preset, "Away", of the type Unoccupied, beside "Schedule", for each zone that has a schedule. Choosing it sets that zone alone, and "Schedule" ends it. There is no preset of the type Vacation, as it would suggest the whole home. How hot water shows it is open, as it has modes in place of presets ([`matter.md`](matter.md)). **HomeKit** has nothing for it and shows the target alone.
11. **In Home Assistant** an "away" preset then changes its own zone only. In its tado integration it switches the whole home (fork owner, 2026-12-29).
12. **"An app says that people are away" and "this zone follows away" are kept apart in the code.** Matter's suggestions, which came with 1.6, work that way: an app suggests a preset and the thermostat decides. They can then be added later with no new design ([`matter.md`](matter.md), "Matter 1.7").

**Stored form.** A block has three bits to spare (`bridge/include/bridge.h`, "Configure: schedules"), and this takes one, so weeks do not grow. Each zone's state and setting need a small place of their own, not yet worked out.

**Risks:**

- **An app may tell one thermostat and expect the whole home to follow,** as with tado. The other zones then go on heating. That wastes energy, but the opposite mistake turns down rooms with people in them.
- **Coming home resets every zone,** also a spare room that was set to away by itself. A zone that should stay low is better given a low target that stays until changed.
- **An older image refuses a week that uses the bit** (`bridge/coordinator/schedule.c:78-103`), so that zone would run no schedule after going back to one.
- **A week changed in a Matter app loses the choices for its blocks,** as Matter has no field for them. Either blocks that start at the same time keep theirs, or the page says that they were reset.
- **If the program that sets it stops, zones stay away.** The page must show this and be able to end it.
- **If the bridge fails while the home is away,** devices that hold a week run it after 25 minutes (`freedo/docs/PROTOCOL.md:585-586`), and it has no away setting, so the home probably heats as normal **[I]**.

**To test:** which presets the real apps show and can set for each zone, and on hardware that a zone follows its away target with `6160`=1.

**When:** after step 4 and its run on a real bridge, as it changes what devices are told. It changes the decision of 2026-12-22 that away stays above the framework ([`coordinator.md`](coordinator.md), "In short"). Left out: preheating before arrival, as a program can end away early, and tado's three stored groupings of the days.

## Step 3: changes

**Decided by the fork owner on 2026-12-30:** nothing is for the page alone. The page and a program make the same requests, and a program with the key can do what the page can. This replaced a proposal that kept most of the set-up on the page.

### What needs the button

| | A program with the key | The unlocked page |
| :--- | :--- | :--- |
| Zones, devices, boiler, hot water, time zone, schedules, the listener | Yes | Yes |
| To make, replace or remove the key | No | Yes |
| To add an app of Matter or HomeKit, and to see its code | No | Yes |

- **Why those two:** both give access that lasts. An app that was added stays when the key is removed, so a key that got out could never be taken back.
- **The answer to a program** is 403 `{"error":"needs_button"}`.
- **The risk that comes with the rest:** a wrong boiler setting can stop the heating or leave the boiler on (`config.html`, "Confirm the boiler connection") **[D]**. The page asks twice before it. A program has to do so itself.

### Requests

All under `/api/v1`. A change that worked is answered with 204, and one that made something with 201.

| Request | Does |
| :--- | :--- |
| `PATCH /zones/3` | One of: `{"name":"Study"}`, `{"measuring":"VA0000000000"}`, `{"controller":"BR0000000000"}` or `null` for none, `{"new":false}` once somebody has confirmed it |
| `POST /zones` with `{"name":"Study","device":"VA0000000000"}` | Makes a zone with this device in it. The answer is `{"id":4}` |
| `PATCH /devices/VA0000000000` | One of: `{"zone":3}`, `{"offset":-50}`, `{"controls":true}`, `{"interface":71}`, `{"water_max":55}`, `{"take_zones":true}` or `false`, for its `zones_to_take` |
| `DELETE /devices/VA0000000000` | Removes it. The last one of a zone takes the zone with it |
| `PATCH /hot_water` | One of: `{"name":"Tank"}`, `{"device":"BR0000000000"}` or `null`, `{"control":"RU0000000000"}` or `null` |
| `PUT /zones/3/schedule`, `/hot_water/schedule` | Sets the whole week, as below |
| `PATCH` to the same with `{"ends":"next"}`, `3600` or `"indefinite"` | How a manual change ends, without the week ("How a manual change ends") |
| `DELETE` to the same | Removes the schedule. The zone stays as it is set then |
| `DELETE /zones/3/manual`, `/hot_water/manual` | Ends the manual change: the schedule goes on. A build without `BRIDGE_SEND=1`, the default, sends no commands and answers 409 `not_here` |
| `PATCH /bridge` | One of: `{"time_zone":"GMT0BST,M3.5.0/1,M10.5.0"}`, `{"listening":true}`, after which the bridge restarts |
| `DELETE /listener/key` | Forgets the network key that the listener found |
| `DELETE /apps/7` | Removes an app |
| `POST /apps/window`, `DELETE /apps/window` | Lets one more app be added, or stops that. The first needs the button |
| `POST /key`, `DELETE /key` | Makes a key, `{"key":"..."}`, in place of the one before, or removes it. Both need the button |

- **One setting in each `PATCH`.** The framework saves each by itself, so with two the first could be saved and the second refused. With one, a change is made or not **[I]**.
- **The same again is no change.** Setting a week today always writes the flash (`bridge/coordinator/schedule.c`, `schedule_set()`) **[D]**. The API first compares it with the one that is there, so a program that sends it every minute does not wear the flash.
- **The latest change wins,** also between the page and a program. A program that wants to know first asks with the `ETag`.
- **`/bridge` then says** `"can":["read","change"]`. A program looks there and not at the firmware's version.
- **While it listens** to another bridge only `PATCH /bridge` with `listening` and `DELETE /listener/key` work, beside `GET /bridge`.

### A week

```json
{"ends":"next",
 "week":[
  {"days":["mon","tue","wed","thu","fri"],"blocks":[
    {"from":"00:00","on":true,"target":1700},
    {"from":"06:30","on":true,"target":2050},
    {"from":"22:30","on":false}]},
  {"days":["sat","sun"],"blocks":[{"from":"00:00","on":true,"target":1900}]}]}
```

- **Readable,** and not the hexadecimal form that the page had until 2026-12-30. The rules are the framework's: every day once, the first block at 00:00, then in order, 12 at most (`bridge/include/bridge.h`, "Configure: schedules").
- **Any grouping of the days is taken.** The page shows one that it has no choice for as seven days, and loses nothing (`config.html`, `unpack()`) **[D]**. The API gives back what was set.
- **What was read can be sent back as it is.** So a block that is off may have a `target`, which is not looked at.
- **Hot water that is only on or off** has no `target`. The bridge puts in the 55 °C that the page put in before.
- **`ends` can be left out** of a `PUT`, and then stays. With a new week and another `ends` the bridge writes twice, one after the other. If the power fails in between, the week is new and `ends` is as before.
- **After a `PUT`** the bridge writes for a moment. Until then a `GET` says 503 with `Retry-After: 1`.

### When it is refused

| Answer | When |
| :--- | :--- |
| 400 `{"error":"not_json"}` | It cannot be read as JSON |
| 400 `{"error":"invalid"}` | A field that there is not, a wrong value, or none. A wrong name is refused and not passed over, or a typing mistake would seem to have worked |
| 403 `{"error":"needs_button"}` | Only the unlocked page may ("What needs the button") |
| 404, 405 | As for reading. `Allow` names what the path takes |
| 409 `{"error":"no_time_zone"}` and so on | The framework refused it. There is a word for each reason, such as `no_zone`, `not_in_zone`, `needs_zone` or `full` (`config_change.c`) |
| 411 `{"error":"no_length"}` | It comes in pieces of no known length (`Transfer-Encoding`), which the bridge does not read |
| 413 `{"error":"too_long"}` | Over 8 KB. The longest week is about 4 KB |
| 503 `{"error":"busy"}`, with `Retry-After: 1` | The flash is at work. The program asks again |

### How it is built

- **A small JSON reader of our own,** in the framework (`bridge/config/config_json.c`), that takes the text letter by letter and keeps only where it is. The text never has to fit in memory: a week becomes its 266 bytes at most as it comes in. The IB01 has no JSON library outside HomeKit's, and that one wants the whole text at once.
- **Names with `\u00fc`** and the like have to be read, as Python writes every letter beyond English like that by default.
- **One table says what each path takes** (`bridge/config/config_edit.c`, `FIELDS`): the method, the field, the kind of value and the change. `Allow` comes from it too. The changes themselves are in `bridge/config/config_change.c`.
- **Nothing is changed before the whole body is there** and read without a mistake.
- **Nothing is read before it is known who asks.** The headers come first, so the bridge knows by then. The rest of a refused request is taken and dropped, or the program might see a broken connection in place of the answer. That can still happen with one of 64 KB or more, or of no known length.
- **Protection stays the same.** A website cannot send any of this: the browser asks first with `OPTIONS`, and the bridge does not agree. The known gap stays too: someone who can alter traffic on the home network could alter a change on its way ("Protection").
- **Cost [V build]:** 4.9 KB of flash and 8 bytes of memory ("Memory").
- **The network task's stack:** the answer to the proof, the path and the body are now handled as they arrive, inside lwIP's callback, where the proof was checked before. That adds up to about 1.6 KB of the task's 6 KB [V build] for our part, estimated [I] for lwIP's. A Matter pairing takes 2.7 KB of the same stack ([`matter.md`](matter.md)). Not measured on a bridge.
- **Checked against [V host]:** Python's own JSON reader over 400,000 good and damaged texts, with no difference, and a fuzzer that looks for new paths by itself (`tests/host/fuzz_config_edit.c`), 6.8 million runs with no finding. `curl` changes a name and sets a week, and puts it back as it was read (`tests/host/test_config_api.sh`).

**In three parts,** each tested and pushed by itself:

| Part | Content | State |
| :--- | :--- | :--- |
| 1 | The answers have all that the page shows, schedules can be read, and the unlocked page may ask too | Built 2026-12-30, host-tested |
| 2 | The JSON reader and all changes, for both. A review, and a fuzzer over the reader | Built 2026-12-30, host-tested |
| 3 | The page makes these requests, and its old ones go away: `/api/home`, `/api/change`, `/api/schedules`, `/api/schedule` | Built 2026-12-30, host-tested, and tried in a browser over the real framework |

**What reaches devices:** an offset is sent in every build. Schedules are sent only in a build with `BRIDGE_SEND=1`, as when the page sets them. None of it has run on hardware.

## Step 4: targets and modes

**Built (2026-12-30) and host-tested, not on hardware.** A program and the config page can set a temperature or turn a zone and the hot water on or off, and a manual change can end in three ways. The framework has a timer for one of them, and Matter's boost uses it. All of it sends commands to devices, which a default build does not do (`BRIDGE_SEND=0`, `bridge/command.c`) and which never ran on hardware.

### How a manual change ends

**Three ends, as in the tado app** (fork owner, 2026-12-30):

| End | In the API | The page says |
| :--- | :--- | :--- |
| At the schedule's next change | `"ends":"next"` | Until the next scheduled change |
| After a duration | `"ends":3600`, in seconds | For 1 hour |
| Not by itself | `"ends":"indefinite"` | Indefinitely |

- **Each zone has a default.** It counts for every change that does not say how it ends: at a dial, from HomeKit, Matter or the API. A new schedule starts with `next`.
- **A change can bring its own,** which then counts in place of the default. The API can name all three. Matter's boost names a duration.
- **The default is set with the schedule:** `PATCH /zones/3/schedule` with `{"ends":3600}`, or in a `PUT` of the week. A zone without a schedule has no default, and a change there is indefinite, unless it brings a duration.
- **Off is a change too.** With a duration as the default, a zone that is turned off by hand comes on again after it. To turn the heating off for the summer it takes `indefinite`. The API and the page can say that with the change. A dial, HomeKit and Matter cannot, so the default has to be changed first. The page says so beside the choice.

What others can name **[D]**:

| End | tado's API | Matter, thermostat | Matter, boost of the hot water |
| :--- | :--- | :--- | :--- |
| Next scheduled change | Yes | No | No |
| A duration | Yes | Yes, 1 to 1440 minutes | Yes, always |
| Indefinite | Yes | Yes | No |
| Once the water is hot | No | No | Yes, may be left out. Here it is taken and does nothing |

Matter's are `TemperatureSetpointHold` and `TemperatureSetpointHoldDuration`, both optional (`Thermostat.xml`, 0x0023 and 0x0024), and `Duration` and `OneShot` (`WaterHeaterManagement.xml`), in the data model 1.6.1 of the official SDK.

### Requests

| Request | Does |
| :--- | :--- |
| `PUT /zones/3/manual` with `{"on":true,"target":2100}` | Holds the zone at 21 °C, and ends by the zone's default |
| The same with `"ends":3600`, `"next"` or `"indefinite"` in it | Ends as it says |
| The same with `{"on":false}` | Off by hand. It can have `ends` too |
| `PUT /hot_water/manual` | The same for the hot water |
| `DELETE` to both | Ends the manual change. With no schedule it ends one with a duration, back to what was before |
| `PATCH /zones/3/schedule` with `{"ends":3600}` | The default is a duration |

- **`PUT`, as the manual change is one thing** that is there or not, and `DELETE` removes it. The whole of it comes at once, so a target never goes out without its end.
- **The names and values are those of a reading.** `target` is needed with `"on":true` where the reading has `min` and `max`, and has to be within them. It is refused for hot water that is only on or off, and with `"on":false`.
- **A duration is 60 to 86,400 seconds,** a minute to a day, in whole minutes.
- **A change by hand is always taken as one,** also with the target that the zone has now. That is how a person holds a zone, and Matter does the same ([`matter.md`](matter.md)).

**A reading then also has:**

| Name | Is |
| :--- | :--- |
| `ends` | `next`, `indefinite`, or the whole duration in seconds. Of the change that stands, so its own end if it has one |
| `left_s` | With a duration, the seconds that are left. 0 while its end is on its way to the device. Not in the `ETag`, like the other times that run by themselves |
| `command` | What became of the last command: `sending`, `arrived` or `given_up` (`bridge_command_state_get()`). Left out while not known |

**204 means that the bridge has taken the change,** not that the device has it. A TRV can take seconds, and the bridge tries for about 4 minutes (`bridge/include/bridge.h`, `BRIDGE_COMMAND_SENDING`) **[D]**. Until then `on` and `target` give what was sent, and `command` says how far it is. A change with a duration or an end of its own goes out after a short wait, as it is written to the flash first ("In the flash").

| Refused with | When |
| :--- | :--- |
| 400 `invalid` | A wrong value, a target that is missing or not allowed |
| 409 `no_schedule` | `"ends":"next"` for a zone without a schedule |
| 409 `not_here` | The build sends no commands, which is the default |
| 409 `not_known` | The zone's devices have not reported yet, so nothing can be sent. The reading has no `on` then |
| 503 `busy` | The radio's queue is full |

### The timer

One for each zone and one for the hot water, in the framework (`bridge/coordinator/manual.h`), beside the schedules. The devices do not know when a manual change ends (`docs/schedules.md`, "Manual changes") **[D]**.

```mermaid
flowchart TD
  C["A manual change: dial, app, page or API"] --> Q{"Does it say how it ends?"}
  Q -->|"yes"| E["Its own end"]
  Q -->|"no"| D["The zone's default"]
  E --> W{"Which end?"}
  D --> W
  W -->|"next"| N["Ends at the schedule's next change"]
  W -->|"a duration"| T["Ends when that is over"]
  W -->|"indefinite"| U["Stays"]
  N --> S["Follows the schedule"]
  T --> B["Follows the schedule, or is as before"]
```

- **A block of the schedule does not end a change with a duration:** an hour is an hour. The schedule goes on underneath, so afterwards the zone is on what it says by then.
- **The latest change wins.** A newer change takes the place of the one before, with its own end or the default. The framework counts manual changes wherever they were made (`bridge/messaging/exchange.h`, `struct exchange_program`, `changes`) **[D]**, and a timer belongs to one of them. So with a duration as the default, each turn of a dial starts it anew.
- **What it goes back to:**

  | Before the change | Afterwards |
  | :--- | :--- |
  | It followed its schedule | The schedule |
  | A target by hand, with a schedule | The schedule |
  | Off by hand indefinitely, with a schedule | Off by hand indefinitely |
  | Off by hand until the next change, with a schedule | Off by hand. If that change came meanwhile, the schedule |
  | Another change with a duration | What that one would have gone back to |
  | No schedule | On or off, and the target, as it was |

  So heating or hot water that is off for the summer does not start its schedule again after one hour of use. With a schedule that was deleted meanwhile, a heating zone goes back to the target from before, and hot water goes off.
- **A restart does not end it** (fork owner, 2026-12-30). The flash has the moment of its end. If that has passed when the bridge is back, the end is sent once the device has spoken. Until the bridge knows the time, the duration counts anew. Then it is over at the right moment. It goes on only if the device is still on it, or on one with a duration that it was to replace ("In the flash").
- **A change that the bridge finds after a restart and knows nothing of** gets the zone's default if it is from a dial. If that is a duration, all of it from then on. One from an app that ends by itself ends at once, or at the schedule's next change if that is the default ("In the flash").
- **A default build sends nothing,** so there no end reaches a device, neither a block's nor one after a duration. The reading then stays at `left_s` 0.
- **The end arrives also if it is late.** With a schedule it is the message that a block sends to end a manual change, and the framework repeats that until the device has it (`bridge/coordinator/schedule.c`, `owed`) **[D]**. The other two ends, off and a target, get the same repeats, every 10 minutes at most. A device out of reach is asked every hour, so the end can be that late.
- **A second change that gets lost** leaves the device on the first one. That is over at the end of the second one, and does not count as somebody at the dial.

### In the flash

- **The default:** a duration takes two more bytes in the zone's schedule record, for its minutes, and a flag. Records with the other two stay as they are. An image from before takes a record with a duration for damaged, so going back to one loses that zone's schedule.
- **Every change with a duration, and one with another end chosen for it:** what it set, how it ends, the moment of that end, and what was there before. 14 bytes each (`bridge/coordinator/manual.c`, `save()`).
- **It is written first, and then sent** (fork owner, 2026-12-30), whether from the page, a program or a Matter app. So a device is never on a change whose end the bridge would not know after a power cut. The first message waits for the write: about a quarter of a second in which more changes can join it (`bridge/coordinator/manual.h`, `MANUAL_GATHER_MS`), and the write itself, of which the erase takes 58 to 240 ms. If the flash is slow or fails, the change is sent after one second all the same (`MANUAL_WAIT_MS`). Changes with neither a duration nor an end of their own are sent at once, as before.
- **If the power fails between the two,** the device never got the change. The bridge finds it on what was there before. A change by hand that was there is kept with the end that it had, so "off for the summer" stays off.
- **Its device is told whether a change ends by itself,** not when (fork owner, 2026-12-30: as tado does it). `freedo/docs/PROTOCOL.md:287-302` has this from captures of tado's cloud **[D]**, and the bridge does the same (`bridge/messaging/exchange.h`, `EXCHANGE_TIMED`):

  | Change | `6240` |
  | :--- | :--- |
  | After a duration, or at the schedule's next change | 3 |
  | Until it is cancelled | 2 |
  | At the dial, whatever the zone's default | 2, as the device sets it |
  | None: the schedule | 0 |

  A change with the zone's default gets the number of what that default is. No capture shows what tado sends for one **[I]**. If the default changes to "until cancelled" in the middle of one, the bridge sends the 2 then.
- **Sources conflict on the numbers:** a table of tanoclo's has 1 for manual and 2 for a timer (`tanoclo/tanoclo/docs/coap_tlv.md:457`), but its code sends 2 and 3 as here, and 1 for a room that is off (`tanoclo/tanoclo/ws-server/lib/overlay-codes.js:21`). freedo's captures have 1 for `TADO_MODE`, which ends at the next block or the next switch between home and away (`:298-310`). The bridge sends no 1.
- **So after a restart:**

  | The device is on | The bridge |
  | :--- | :--- |
  | What the flash has, with the same number | Goes on with it, to the end that is in the flash |
  | What the flash has as the one before | The new one never arrived. The one before stands, with its end |
  | 3, and something else than the flash has, which ends by itself too | A first one, whose second never arrived. It ends when the second would have |
  | 3, and the flash has no end for it | Until the schedule's next change if that is the zone's default, as such a change is not in the flash. Else it ends at once, as nobody knows its end |
  | 2, and the flash has none, or one that ends by itself | Somebody was at the dial. It gets the zone's default end |

  That a device keeps the 3 over the bridge's restart and says it when asked is from freedo's captures and not tried with this bridge **[I]**, and neither is that devices know nothing of a zone's default (`open-questions.md`, rows 53 and 54).
- **What is in the flash, and how often it is written:**

  | Change | Kept | Writes |
  | :--- | :--- | :--- |
  | With a duration, its own or the default's | Before it is sent | 1 |
  | With one of the other two ends, chosen for it | Before it is sent | 2, also once it is over |
  | With one of the other two ends, as the default | No | 0 |
  | At the dial, with a duration as the default | About half a second after the device's report, which the bridge looks at as it comes (`exchange_reports_get()`) | 2 |
  | At the dial, with another default | No | 0 |

- **One that ends by itself and is not kept, but takes the place of one of that kind that is,** also waits, until that is out of the flash. Else its device would be on a 3 that a restart takes for the old one. That is the write of the old one's end, so there is none more. In the place of one until it is cancelled it goes at once, as the two numbers tell them apart.
- **A command that never arrives** leaves the device on what it was on. Once it says so, that stands again: a change until it is cancelled or until the next one is written again if it is not the default, and under one of those a duration at the dial counts anew. One from an app under a change until it is cancelled ends at once, or at the schedule's next change if that is the default. If the lost command has a duration itself, the first one ends with it ("The timer").
- **After a power cut before a dial's change is written,** the bridge knows nothing of it, and it gets the zone's default anew.
- **That a duration is over is not written,** as the flash has the moment of its end. The old entry goes with the next change of its zone, or with any other write. It is written if one is stopped early, if its device does not hear the end within a minute, or if the bridge never knew the time. A dial's is written, as its device has it as a 2, and the same temperature chosen later looks the same.
- **Wear:** changes that come together share one write, also those of different zones, and so do all that come during a write. Setting all zones at once is one write. After 60 such writes in a row there is one every 10 minutes (`MANUAL_IN_A_ROW`). The changes between work too and are sent at once, but the flash does not know them, so a restart ends those with a duration, or leaves them until the schedule's next change if that is the default.
- **How long the flash lasts [I]:** it is good for 100,000 erases (`design.md:25`), and two sectors take turns, so for 200,000 writes. This is from its data sheet, not measured. 50 changes with a duration each day, each alone, reach that after about 11 years, and 50 with two writes each after 5.5. A program at the limit of one every 10 minutes that also stops each one early writes up to three times for each, and gets there after about 1.3 years. Other settings share these sectors.
- **Not built: an append log** (fork owner, 2026-12-30: noted for later). Today each write erases a sector and writes the whole store. A log would add each change as a short entry behind the last one, and erase only when the sector is full. A sector of 4,096 bytes takes about 200 entries of 20 bytes, so it would last some 200 times longer for these changes **[I]**. It would also spare the erase before most changes go out, 58 to 240 ms. It needs a sector pair of its own, a check for an entry that was cut short, and a start that reads the log. Worth it if many changes each day turn out to be normal.
- **Room:** at most 243 bytes for 16 zones and the hot water, so the store grew by 208 bytes of memory, to 2,768 (`bridge/storage/kvs.h`, `KVS_ARENA_MAX`). An older image refuses a store that is larger than its own, which only a home with nearly everything in use would have.

### Matter and HomeKit

- **Matter's boost is the hot water on with a duration of its own.** Its own clock, its mark in the flash and its repeats are gone (`matter/mt_water.c`). Its duration is Matter's, without the API's limits, and the zone's default does not count.
- **Hot water that the API or the page turns on with a duration of its own shows as a boost** in Matter, and "stop boost" ends it. One that is on by hand with the default's duration does not: an app that picks "Manual" has to see "Manual".
- **What an app sees stays as it is:** the mode and the target from before, the events, and "Off" and "Schedule" as an end.
- **Two things changed:** a block of the schedule no longer ends a boost, and neither does a restart.
- **Zones:** a change from an app ends by the zone's default. Matter's hold would let an app say indefinite, or a duration. That can come later on top of this. Whether Home Assistant or other apps show it was not checked.
- **HomeKit** has no end for a change here. The zone's default counts.

### The config page

- **Each zone and the hot water have "Set temperature"** ("Turn on or off" for a relay's hot water). It asks for the temperature or off, and for the duration, which starts at the zone's default.
- **The card says how a manual change ends,** with a duration "until 15:40", and whether the device has the latest change. "Resume schedule" ends it, and "End now" where there is no schedule.
- **"Manual changes last"** in the schedule is one menu with the three ends, from 15 minutes to 24 hours.

### Cost and what is left

- **Cost [V build]:** see "Memory".
- **On hardware first:** whether a zone's owner takes the bridge's command at all is still open ([`bridge.md`](bridge.md), "Commands"). Nothing here can be relied on before that was seen on the bench, on channel 16.

### Decided

All by the fork owner, 2026-12-30.

| # | Question | Answer |
| :--- | :--- | :--- |
| 1 | Which ends can a manual change have? | The next scheduled change, a duration, or indefinite, as the zone's default and for each change |
| 2 | Does a block of the schedule end a change with a duration? | No, an hour is an hour. This changed Matter's boost |
| 3 | What comes after it? | The schedule. But what was off by hand is off again, and a zone with no schedule is as it was |
| 4 | Does a restart end it? | No, as it does not end the other two. The proposal was yes |
| 5 | Does the page get controls for temperatures? | Yes, through the same requests. The proposal was no |

## Beside `companion.md`

That draft has schedules entered from Home Assistant over its HomeKit connection ([`companion.md`](history/companion.md)).

| | Over HomeKit | This API |
| :--- | :--- | :--- |
| Encrypted | Yes | No |
| Images | HomeKit's alone, so not the ESP32-S3 | All with no server |
| Programs | Home Assistant alone | Any |
| Stands on | An inner part of Home Assistant that is not a public interface | HTTP |
| Set-up | Nothing to type in | A key to copy |
| Readings, set-up, diagnostics | Would each need more messages | The same way in |

**This one replaced the draft** (fork owner, 2026-12-30), as one way in is enough. Its ideas for the integration itself, such as the Schedule helper as an editor, stay of use.

## Memory

Measured on 2026-12-30 with GCC 13.2.1 and the default options **[V build]**, in bytes. Steps 1 and 2 cost about 0.1 KB of memory and 7.9 KB of program flash, 1.6 KB of it on the page. That is more than the 3 to 5 KB that was expected.

| IB01 image | Program flash free, of 458,752 | Before |
| :--- | ---: | ---: |
| `SERVER_MODE=none` | 161,004 | 168,932 |
| `SERVER_MODE=none HOMEKIT=1` | 5,216 | 13,136 |
| `SERVER_MODE=none MATTER=1` | 69,144 | 77,116 |

**The page was then compressed,** the same day, as HomeKit with no server had too little left for steps 3 and 4. It takes 20 KB in place of 60 KB, which leaves 201,112, 45,320 and 109,248 bytes free in the three images above.

**Part 1 of step 3** takes about 2 KB of program flash and no more memory: 199,224, 43,428 and 107,096 bytes are left. The old requests of the page are still in that, and go with part 3.

**Part 2** takes 4.9 KB and 8 bytes of memory: 194,364, 38,576 and 102,164 bytes are left. The text of a change takes the place that the page's requests already had.

**Part 3** gives 4.4 KB back, as the page's old requests are gone: 198,776, 43,056 and 106,812 bytes are left. So all of step 3 costs 2.3 to 2.4 KB.

**Step 4** takes 4.0 to 5.0 KB of program flash and 1.0 KB of memory: 193,732, 38,140 and 102,856 bytes are left. With Matter it is the least, as the boost's own clock and its repeats are gone. The three images use 106,640, 121,388 and 116,700 of the 131,072 bytes of memory.

**Writing first and then sending,** and telling a device whether a change ends by itself, take about 1.5 KB more and about 150 bytes of memory: 192,324, 36,796 and 101,576 bytes are left.

## Steps

| Step | Content | State |
| :--- | :--- | :--- |
| 1 | The key: made, replaced and removed on the page | Built 2026-12-30, host-tested |
| 2 | Reading: the paths above, the `ETag`, and the next client waits on the IB01 | Built 2026-12-30, host-tested. Its time on the IB01 is not measured |
| 3 | One API for the page and programs, with all changes of the set-up and schedules ("Step 3: changes") | Built 2026-12-30, host-tested |
| 4 | Targets and modes, with a manual change that may end after a duration, and `DELETE /zones/3/manual` to follow the schedule again. The latest change wins, beside Matter and HomeKit | Built 2026-12-30, host-tested ("Step 4: targets and modes"). Sending targets is off in a default build and never ran on hardware |
| Later | Home and away, as above | Host tests, a review as storage and what devices are sent change, and a run on a real bridge |
| Later | A Home Assistant integration, in a repository of its own | A design of its own |

Each step is for both boards. Step 3 lets a program change what devices are told, also in a build that sends no targets: `BRIDGE_SEND` holds back commands and schedules alone (`bridge/command.c`) **[D]**.

## Decided

By the fork owner on 2026-12-30.

| # | Question | Decision |
| :--- | :--- | :--- |
| 1 | What is it for? | Readings, set-up, schedules and diagnostics, and also daily control, as people may build an integration of their own |
| 2 | Read only, to begin with? | Yes, until changes were built the same day. The page then said that keys would allow changes later, and now that they do |
| 3 | How is it protected? | One key that is never sent, with HTTP Digest. This replaced two kinds of key and a signature of our own, which were too complicated |
| 4 | Is the key made on the page and copied by hand? | Yes |
| 5 | Does the IB01 get it too? | Yes |
| 6 | Does it replace the draft in `companion.md`? | Yes, since changes work |
| 7 | Do images with a server get the readings? | Not now |
| 8 | Does it take the form of tado's own server API? | No |
| 9 | How many keys? | One for the whole home, so the store need not grow |
| 10 | May a manual change end after a duration? | Yes, with one timer in the framework for Matter and this API (step 4) |
| 10a | Which ends, and does the zone's default have them all? | The next scheduled change, a duration, or indefinite, as in the tado app. Both as the zone's default and for one change |
| 11 | Does the model get "open window detected" for each zone? | Yes, as a job of its own |
| 12 | Does the framework get home and away, for each zone and with one action for the whole home? | Yes, later |
| 13 | Is it RESTful? | Yes |
| 14 | Is some of the set-up for the page alone? | No. The page uses this API too, and its own requests for the home go away. Only the key and adding an app need the button. Until then decision 13 kept the page's requests |
| 15 | Does one request give all of the home at once? | No. The page and programs ask for the lists that they need |
| 16 | One setting in each `PATCH`, and a week in readable JSON? | Yes |
