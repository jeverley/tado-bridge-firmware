# The config page: zones and devices in a browser

Design, 2026-12-24. **Built: steps S1 to S3, and the schedules** ([`schedule-page.md`](schedule-page.md)). Every image with no server (`SERVER_MODE=none`) has it, at `http://<the bridge's address>/`, in place of the status page (fork owner, 2026-12-24). It has run in a browser on a computer, not on hardware. With tado or tanoclo the server decides how the home is set up, so those images have the status page and not this one. The framework makes all of these changes (`bridge.h`, "Configure").

Marks as in the other notes: **[D]** read in this repository's source, **[I]** our own inference or choice.

## In short

- A page on the bridge itself, so it works with any app or none.
- It is locked until someone presses the bridge's pair button.
- The page uses the same interface as HomeKit and Matter, so what is valid is decided in one place.
- The same code runs on the IB01 and the ESP32. Each board gives it a network connection and a button.

```mermaid
flowchart LR
  B["Browser"] --> P["Config page"]
  K["Button on the bridge"] --> P
  P --> F["Bridge framework"]
  F --> D["Devices"]
```

## What it offers

| Place | The owner can |
| :--- | :--- |
| Zones | See a zone that is new, and put its device in with another. See why a device that has paired has no zone yet, and give it one. Rename a zone. Choose its measuring device, if it has more than one, and its Zone Controller. Give each zone and the hot water a weekly schedule ([`schedule-page.md`](schedule-page.md)). Go from a zone to one of its devices or to its controller's settings. With no app paired, add one |
| Devices | Put a device in a zone or in a new one, set its temperature offset, remove it |
| Heating | Say what each wall thermostat switches, whether there is a hot water tank (with a Zone Controller on OpenTherm: hot water control) and what switches it, and for each Zone Controller how it is connected and, for OpenTherm, the highest water temperature or none ([`boiler-connection.md`](boiler-connection.md)) |
| Bridge | See how the bridge is doing: its firmware, how long it has run, how many devices need something, whether schedules run and whether all changes are saved. Set the time zone. With a local protocol that has apps, such as Matter: add one with a code, see them and remove one ([`local-apps.md`](local-apps.md)) |

**The firmware, the running time and the count of devices also show before it is unlocked,** so that the owner can look without going to the bridge. They name no zone and no device.

**A question after a Zone Controller is replaced** (fork owner, 2026-12-29). Built and host-tested, and tried in a browser over the real framework, not on hardware **[V host]**. When one is removed, its zones cannot turn on the boiler from then on. Zones that are made later call the new one, so without a word the old ones would stay cold unnoticed. So the first tab asks once, "Use Wireless Receiver BP... for these zones?", and names the zones, up to the 10 that tado allows for one ([`coordinator.md`](coordinator.md), "Each zone's controller"). Each zone with no Zone Controller also says "This zone cannot turn on the boiler".

**The zone's card** (fork owner, 2026-12-29). Built, and tried in a browser over the real framework for five kinds of home, at the widths of a phone and a computer, not on hardware **[V host]**. The controller's menu is fixed if there is nothing to choose: the zone's own thermostat controls it, or the home has no controller. The menu of zones under Devices leaves out those that cannot take the device.

**What follows a pairing** (fork owner, 2026-12-29). Built, and tried in a browser over the real framework, at the widths of a phone and a computer, not on hardware **[V host]**. The rules are in [`pairing-journey.md`](pairing-journey.md).

| On the first tab | It has |
| :--- | :--- |
| A new zone, first in the list and marked | The card of any zone, with "Same room as another device?", a word if its controller lacks a setting, and "Done". Putting the device in another zone deletes the new one, and the page says so first |
| A device with no zone yet | Why, a menu to add it to a zone, and one for a new zone by its controller. The name "Zone 5" is filled in. While other devices hold it up, it names them, and each leads to its card under Devices. One that has not said what it is can be removed there but not assigned, as the bridge takes no unknown device into a zone (`device_check()` in `zone_config.c`). The same goes for a wall thermostat beyond the 25 thermostats and receivers that the bridge keeps, and there the page says so |
| A device that has not said what it is | That it gets a zone once it does. Nothing to choose, and it does not count as one to look at |
| The number in the tab, "Zones (2)" | New zones, devices that wait for the owner, and the question about a Zone Controller |

**The heating is separate from zones and devices** (fork owner, 2026-12-24). It is mostly set up once and rarely changed after that, so adding or moving a device never leads through it. While something is missing, the device says so and links here. [`heating-setup.md`](heating-setup.md) has the model behind it, the zone rules, and what of it is built.

**Zones follow tado's rooms** (fork owner, 2026-12-24): a zone is made with its first device and goes with its last. So there is no empty zone, and no button to delete one.

**Each device says what is open,** which can be more than one of these. One that is up to date says nothing.

| State | Meaning |
| :--- | :--- |
| Updating | It has not read the last change yet (`bridge_device_is_due()`). This clears by itself, within minutes or at its next hourly look |
| Needs something | What is missing, and who gives it (`bridge_device_needs_get()`): "Boiler connection not set" |
| Not heard for some hours | The bridge has heard nothing from it for 90 minutes, or since it started (`BRIDGE_REACH_QUIET`). It says what to check: the batteries, or the power of a receiver. The hot water's card says so too if it is what switches the tank |
| Battery low | It said so itself |

Targets and modes stay with HomeKit and Matter.

## A change

One request, answered with "saved" or with why it was refused. A valid change is always saved, also if a device cannot be told yet (`zone-controller-flows.md`, flow 2). One that breaks a zone rule is not valid: an eighth device in a zone, or a second wall thermostat or sensor. There is no preview, as the states above and the list of zones show what follows. The page warns only before an 11th zone on one Zone Controller, as tado allows 10.

**The page asks before four changes,** as they cannot be undone by changing them back. The text is the page's own:

| Change | It says |
| :--- | :--- |
| Remove a device | It has to be paired to use it again. For a Zone Controller also: reset it or switch it off, or the boiler may stay on |
| Move or remove the last device of a zone | The zone goes, and its schedule too |
| Say that there is no hot water tank any more | Its schedule goes too |
| Remove an app | It has to be paired to use it again |

The framework has no function for this. The page knows it from what it lists: the controllers, and how many devices a zone has.

## The requests

The page is one user of these. A script or Home Assistant could be another.

| Request | Does | Needs the key |
| :--- | :--- | :--- |
| `GET /` | The page itself, with nothing of the home in it | No |
| `GET /api/status` | How the bridge is doing, as counts and with no names | No |
| `POST /api/unlock` | Asks for access. The answer is the key, which counts from the press | No |
| `GET /api/unlock` | Waiting, unlocked, or locked | Yes |
| `POST /api/lock` | Locks again | Yes |
| `GET /api/home` | All zones and devices with their settings and states | Yes |
| `GET /api/schedules`, `GET /api/schedule/3` | The schedules, and one zone's week ([`schedule-page.md`](schedule-page.md)) | Yes |
| `POST /api/change` | One change from the list below | Yes |
| `GET /api/listener`, `GET /api/log`, `GET /api/log/1234` | The state of the listener, the last lines of its log, and its lines from a place on. The header `X-Log-At` says where the text begins, which is another place if that one is gone. 404 unless the board listens ([`debug-log.md`](debug-log.md)) | No |

| Change | With | Function |
| :--- | :--- | :--- |
| `zone_new` | Device, name. The answer has the zone's number | `bridge_zone_create()` |
| `zone_done` | Zone: the owner is done with a new one | `bridge_zone_new_clear()` |
| `zone_name` | Zone, name | `bridge_zone_name_set()`, or `bridge_hot_water_name_set()` for zone 0 |
| `zone_measuring` | Zone, device | `bridge_zone_measuring_set()` |
| `zone_controller` | Zone, device or none | `bridge_zone_controller_set()` |
| `controller_question` | The Zone Controller that the question is about, `yes` or `no` | `bridge_controller_question_answer()` |
| `device_zone` | Device, zone | `bridge_device_zone_set()` |
| `device_offset` | Device, offset | `bridge_device_offset_set()` |
| `device_remove` | Device | `bridge_device_remove()` |
| `device_controls` | Wall thermostat: switches the heating, or nothing | `bridge_device_controls_set()` |
| `boiler_interface` | Zone Controller, how it is wired: the page asks whether that is by OpenTherm ([`boiler-connection.md`](boiler-connection.md), "For the config page") | `bridge_controller_interface_set()` |
| `boiler_water_max` | Zone Controller, 30 to 75 degrees C, or none | `bridge_controller_water_max_set()` |
| `hot_water_device` | Zone Controller or none | `bridge_hot_water_device_set()` |
| `hot_water_control` | Sensor or wall thermostat that controls no heating, in its zone, or none | `bridge_hot_water_control_set()` |
| `app_window` | `open`, for a new code, or `close` | The protocol's (`bridge_apps.h`) |
| `access_new`, `access_remove` | Nothing | The integrations' key (`config_access.h`). A new one ends the one before |
| `app_remove` | The app's `id` | The protocol's |
| `listen` | `yes` or `no`: listens to another tado bridge in place of running a home, after a restart. Only on a board that can | The board's (`bridge_listener.h`) |
| `listen_forget` | Nothing. Forgets the key of the network it listens to | The board's |
| `schedule_set` and others, `time_zone` | [`schedule-page.md`](schedule-page.md) has them | |

- **Answers are JSON,** made in small pieces as they are sent. A change is sent as a few lines of text, which are easy to read in little memory.
- **A refusal is a word and not a sentence,** one for each of the framework's reasons (`enum bridge_rc`). The page has the text.
- **After a lost answer** the page reads the home again before it repeats anything, as moving a device to a new zone twice would give two zones, the first of which goes again with its schedule.

### How to ask

Each request that needs the key, and those to unlock, have the header `X-Config-Key`, with the key or, to ask for one, `none`.

| Answer | Code | When |
| :--- | :--- | :--- |
| `{"state":"waiting","key":"..."}` | 200 | It may wait for the press. Only this answer has the key |
| `{"state":"in_use"}`, `"clash"` or `"rest"` | 409 | Another browser has it, two asked at once, or ask again in half a minute |
| `{"state":"waiting"}`, `"unlocked"`, `"clash"` or `"locked"` | 200 | To `GET /api/unlock` |
| `{"state":"locked"}` | 200 | To `POST /api/lock` |
| `{"state":...}` | 403 | The home was asked for with a key that is not unlocked |
| Nothing | 403 | No such header, or not called by an address |

### How the bridge is doing

`{"firmware":"1a2b3c4","up_s":90061,"devices":9,"incomplete":1,"due":2,"schedules":"running","saved":true}`

| Name | Is |
| :--- | :--- |
| `up_s` | Seconds since the bridge started |
| `incomplete` | Devices that miss something, or are in no zone and should be |
| `due` | Devices that have not read the last change yet |
| `schedules` | `none`, `no_time_zone`, `no_time` or `running` |
| `saved` | All changes are in flash |
| `listening` | Only on a board that can listen: whether it does. Every change but the two for it is then refused, with `listening` |

### The home

`{"ready":true,"zones":[...],"devices":[...],"hot_water":{...},"apps":{...}}`. What is not known is left out, unless the table says otherwise. `question` is there only while the page is to ask about a new Zone Controller: its `device` and the `zones` that call none. `ready` is false while no change could be made (`bridge_zones_check()`).

| Of | Has |
| :--- | :--- |
| A zone | `id`, `name`, `measuring`: a device or null, `controller`: a device, null for none, `"unknown"` or `"lost"`, `new`: true until the owner is done with one that the bridge made as a device paired |
| A device | `id`, `kind`: `valve`, `thermostat`, `sensor`, `receiver` or `unknown`, `serial`, `zone`, `offset` in 0.01 °C, `heard_s`: seconds since its last message, `quiet`: it is missed (`BRIDGE_QUIET_S`), `low`: its battery, `due`: it has not read the last change yet, `needs`: a list of `interface`, `water_max`, `hot_water`, `reports`, `controller`, `place` and `circuit` (more than 10 control the heating). `wait`: why one that paired has no zone yet, `kind`, `controller_full`, `controllers`, `no_zone` or `home`. `unplaced`: true for one that `home` waits for |
| A thermostat or receiver | Also `controls`: it switches the heating, `interface`, `water_max` in °C, 0 for none |
| The hot water | `name`, `device` that switches it and `control`, each a device or null |
| `access` | The key for integrations: null if there is none, else `used_s`: seconds since it was last used, left out if it was not since the bridge started |
| The apps, only with a protocol that has them | `name`: the protocol's, `list` of `id` and `name`, as the app chose it or empty. While one can be added also `open_s`: seconds left, and `code`, which is empty for a moment while it is made |

A device's `id` is its place in the bridge's list. Another device can get it once the first is removed, so a change names the device by its serial too **[I]**.

### How to send a change

The body of `POST /api/change` is a line for the change's name and one for each thing it is made with, in the order of the table above. It is at most 559 bytes, as a week needs most of that, with its `Content-Length` and no line end after the last line.

```
boiler_interface
5 VA0123456789
71
```

- **A device** is its `id`, a space and its serial, or the `id` alone while its serial is not known. `none` stands for none where the table allows it.
- **Numbers:** an offset in 0.01 °C, a temperature in °C.
- **`device_controls`** takes `yes` or `no`.

| Answer | Code | When |
| :--- | :--- | :--- |
| `{"result":"ok"}`, for a new zone also `"zone":12`, for a new key also `"key":"..."` | 200 | It is saved |
| `{"result":"not_a_change"}` | 409 | It could not be read. Nothing was done |
| `{"result":"no_device"}` | 409 | The device is gone, or another one has its place |
| `{"result":"full"}` and so on | 409 | The framework refused it, a word for each reason, such as `no_zone`, `not_in_zone`, `needs_zone` or `not_for_zone` (`config_change.c`) |
| `{"state":...}` | 403 | The key is not unlocked |

## Unlocking

```mermaid
stateDiagram-v2
  [*] --> Locked
  Locked --> Waiting: a browser asks
  Waiting --> Unlocked: short press
  Waiting --> Rest: 2 minutes, or a second browser asks
  Rest --> Locked: 30 s
  Unlocked --> Locked: Done, 10 minutes without a change, 1 hour, or a restart
```

- **Only the browser that asked is unlocked.** The bridge gives it a random key of 128 bits, which starts to count with the press. The key is kept in RAM alone.
- **If a second browser asks while one waits, neither is unlocked,** and both are told. So a device on the network cannot wait for the owner's press in secret.
- **Then nobody can ask for 30 seconds, and a press does nothing.** The same goes after a wait that nobody answered, or that the browser ended itself. Without this rest, a stranger's browser that asks twice would wait alone, and get the press that the owner meant for their own.
- **While one is unlocked,** others are told that the page is in use.
- **A press with nobody waiting does nothing.**
- **A short press alone unlocks.** Holding the same button for 1 s opens the pairing window (`src/app.c`) **[D]**, and that must not unlock anything, as somebody else may be waiting. In an image with a server a short press does nothing **[D]**.
- **The pairing LED shows that a browser waits,** with two short flashes every 2 seconds, so that the owner does not press for a stranger.

## What protects it

| Against | How |
| :--- | :--- |
| Anyone on the home network | The home and each change need the key. The bridge checks it, not only the page |
| A website open in the owner's browser | All requests but the page itself, `GET /api/status` and the listener's three need a header of our own, which a browser lets another site send only if the bridge agrees. It never does. The listener's can be sent, but the browser does not let the site read the answer |
| A website that points its own name at the bridge | The bridge gives the home and the listener's log, and takes changes, only if it is called by an IPv4 address and not by a name. A name is what such a website needs. So the page is opened as `http://192.168.1.20` and never by a name from the router |
| A zone name with code in it | Names are shown as text, never as part of the page |
| Being kept busy | One connection at a time with a time limit, at the lowest priority. On the ESP32 that is 20 s without progress and 300 s in all, for the listener's log |

**Other programs** have a key of their own, which opens none of the page's requests. The page may use theirs, `/api/v1/...`, with its own key while it is unlocked, and is to use nothing else for the home ([`integration-api.md`](integration-api.md), "Step 3: changes").

**The gap that is left:** the page is not encrypted. Someone who can listen on the home network while it is unlocked could use the key until it locks.

**What the button cannot tell** is which browser it is pressed for. The page says when to press, and that is the only time to do it.

**Names stay private.** Zone names and serials show only once the page is unlocked. What shows before that has none, as anyone on the network can read it. **The one exception is the listener's log,** which is open to all of the home network while the board listens (fork owner, 2026-12-27).

## How it is built

| Part | Where |
| :--- | :--- |
| The page, its requests and the lock | The framework, `bridge/config/`. It knows no board. It needs `bridge.h`, and random numbers and SHA-256 from the board |
| The connection on port 80 | Each board: `src/web/web_tcp.c` on the IB01, which images with a server use for the status page, and `web_socket.c` on the ESP32 |
| The button and the light | Each board |

- **It is no option.** An image with no server always has it, as nothing else there sets up zones. `STATUS_PAGE=1` is refused in one. The ESP32 image has no server, so it has it too.
- **The page is one fixed file in flash,** `bridge/config/config.html`. The build compresses it with `gzip`, and `config_html.S` puts it in the image so. It goes out as it is there: every browser unpacks it, and `curl` does with `--compressed`. It loads nothing from anywhere else, and no other website can show it in a frame.
- **The colours are tado's** (fork owner, 2026-12-27): the yellow `#FFBE00` of its help centre, the charcoal `#2C2E2E` of its website and the greys and warning colour of both (`support.tado.com/en`, `www.tado.com/gb-en`, read on 2026-12-27) **[D]**. Yellow is never the colour of text on white, which nobody could read. No tado logo or name is used as the page's own.
- **The words are plain and formal:** short statements such as "Battery low." and "Update pending.", with what to do next. No chat, and one name for each thing (fork owner, 2026-12-27).
- **To try it on a computer:** `make -C tests/host config-serve`, then `build/host-tests-psa/config_serve` from `tests/host`. It runs the real framework with a made-up home, and Enter is the button. Its Matter apps are made up. `tests/host/matter/build.sh` builds it with the real ones, for which it needs a tap interface (`build.md`).
- **The page's own script** is tested for zones and devices with no browser (`tests/host/test_page_zones.js`): what it offers, and what it says when the second of two requests fails.
- **One connection at a time, and the next one waits** while it asks or is answered ([`integration-api.md`](integration-api.md), "One connection"). One that has said nothing yet gives way to the next, as browsers open some to spare.
- **What the page reads again and again goes over one connection** (fork owner, 2026-12-27): the state, the home, and the listener's state and log. It gives way to the next browser whenever nothing is on its way, is not kept after an answer if another browser waits, and is closed after 6 seconds without a request. The browser is told 4, so that it stops using it first.
- **All other answers close it,** and so does a request with a body, without the page's own header, or with anything behind it. Another website can make a browser send a body here, but not that header. If the connection went on after such a request, the bridge could take its body for a request of the page (`may_keep()` in `config_page.c`).
- **Names are UTF-8,** and the framework refuses any other, as HomeKit stops the bridge for one.
- **In memory it is never whole.** What it shows comes in small pieces, made as they are sent. A request has a fixed largest size, and a longer one is refused.
- **Cost:** about 46 KB of flash when it was made, 38 KB of it the page. That is 60 KB now, and 20 KB in the flash since it is compressed (2026-12-30), and 0.7 KB of memory more than the image had with the status page. The network task goes at most 2.8 KB deep of the 6 KB it has, counted from the image. The image with no server has about 20 KB of memory left, and 7.5 KB with HomeKit, 4 KB of it a reserve.

### On each board

| | IB01 | ESP32-S3 |
| :--- | :--- | :--- |
| Button | The pair button | The BOOT button that most development boards have, on GPIO0 **[I]**. It is a setting (`BRIDGE_CONFIG_BUTTON`), as a board may have none |
| Light | The pairing LED | A pin that is set (`BRIDGE_CONFIG_LIGHT`), or none. Without one the page alone shows that somebody waits |

The BOOT button can be used like any other once the board runs. Held while the power comes on, it starts the board's loader instead of the bridge **[I]**.

A board with no button cannot unlock the page. There is no other way in until one is decided on.

## Schedules

They are entered here, on the card of their zone ([`schedule-page.md`](schedule-page.md)). An early draft has them entered from Home Assistant over HomeKit ([`companion.md`](companion.md)). It is not a decision, and nothing here depends on it.

## Steps

| Step | Content | Exit |
| :--- | :--- | :--- |
| S1, built | The lock and `GET /api/home`, with the button and the light on both boards | Host tests of every way in and out of the lock |
| S2, built | The changes, all of them | Host tests of each change and each refusal. Memory measured |
| S3, built | The page | Tried in a browser against the framework on a computer |
| P1 and P2, built | Schedules, first on a tab of their own | [`schedule-page.md`](schedule-page.md) |

S2 lets the owner start changes that are sent to the devices, so it needs a safety review before a flash. Nothing in it changes what is sent or how it is stored. The zone rules do, and come before it as a change of their own.

## For the owner to decide

| # | Question | Recommendation |
| :--- | :--- | :--- |
| Q1 | Where are schedules entered? | On this page first, as it needs no integration. Home Assistant could use the same functions later |
| Q2 | A second way to unlock, by a password of the owner's own? | Not until the button turns out to be a nuisance |
