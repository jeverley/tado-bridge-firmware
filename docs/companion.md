# Entering schedules from Home Assistant

**An early draft, not a decision** (fork owner, 2026-12-24). The API for other programs replaces it once that can make changes (fork owner, 2026-12-30, [`integration-api.md`](integration-api.md)). Setting up zones is now planned as a page on the bridge ([`config-page.md`](config-page.md)), and schedules may follow it there.

Design, 2026-12-22, step H7c of `schedules.md`. **Nothing here is built.** It answers question Q6 of `homekit.md`: a companion integration can share the pairing Home Assistant already has. It is for `SERVER_MODE=none` alone, as only then does the bridge own the weeks.

Marks as in the other notes: **[D]** read in the source of Home Assistant (`dev`, 2027.1), aiohomekit 4.0.1 or our vendored HomeKit ADK, **[V host]** tried on a computer, **[I]** our own inference or choice. Nothing has been tried with a bridge and Home Assistant together.

## In short

- The bridge stays paired once, with Home Assistant's own HomeKit integration. The companion sends its messages over that connection, so there is no second pairing, no second session and no login.
- The bridge gets one small HomeKit service with three characteristics: a request, its answer, and a number that says something changed.
- This replaces the earlier plan of one custom characteristic for each zone.
- The messages belong to the bridge framework. HomeKit only carries them, and Matter could carry the same ones.

```mermaid
flowchart LR
  subgraph ha["Home Assistant"]
    U["Actions, a zone's options"] --> C["Companion integration"]
    C --> K["HomeKit Device integration"]
    T["Climate entities"] --> K
  end
  subgraph br["Bridge, no server"]
    S["HomeKit: three characteristics"] --> M["Bridge framework: messages"]
    M --> W["Weeks and time zone"]
    M -. "a later step" .-> Z["Zone set-up"]
  end
  K -- "the one paired connection" --> S
```

## Sharing the pairing

| Finding | Evidence |
| :--- | :--- |
| Home Assistant keeps each live connection in `hass.data["homekit_controller-devices"]`, by the accessory's HomeKit ID. Its own climate and sensor platforms send through that object | `homekit_controller/const.py`, `connection.py` **[D]** |
| Another integration in the same Home Assistant can reach the same object to read, write, subscribe, and hear when the accessory goes away or changes | `get_characteristics()`, `put_characteristics()`, `add_watchable_characteristics()`, `async_subscribe()`, `async_subscribe_availability()`, `async_subscribe_config_changed()` **[D]** |
| Requests from several callers go out one at a time | One request at once for each connection (`controller/ip/connection.py`) **[D]** |
| Characteristics with unknown types are kept, and their values pass through unchanged | aiohomekit's model, given a service like the one below **[V host]** |
| Home Assistant makes no sensor for an unknown type | `sensor.py` takes only the types in its table **[D]** |
| Others do this already | Public custom integrations use the same object, one of them for metering over "its existing HomeKit connection" **[D]** |
| **It is not a public interface**, so a release may change it | The name was the same in 2021.1, 2024.1 and today **[D]** |

A second pairing is possible but worse. A paired bridge refuses pair setup (`HAPPairingPairSetup.c:161`) **[D]**, so the first controller would have to add the second. The two would then compete for the one session, or a second one would cost about 3.5 KB of RAM. Tado CE pairs by itself (`homekit_client.py`) **[D]**, so it and Home Assistant's HomeKit integration cannot both pair with a bridge in the usual way.

**What the owner needs:** the bridge paired with Home Assistant, not with the Home app. Zones can still be shown in the Home app through Home Assistant's own HomeKit Bridge.

## Why not one characteristic for each zone

- **Answers would get lost.** Home Assistant's `put_characteristics()` drops the result of each write **[D]**, so the companion would never learn that a week was refused, or why.
- **Every start would read every week.** Home Assistant polls each readable characteristic when it starts **[D]**. That is up to 17 flash reads, most of which would answer "busy".
- **It does not grow.** Zone set-up would need another handful for each zone and device.

## The service

On the bridge's own accessory (aid 1), only in the image with no server. The types are random UUIDs of our own, chosen when it is built. The companion finds them by type, never by number.

| Characteristic | Format | Access | Content |
| :--- | :--- | :--- | :--- |
| Request | data, 288 bytes at most | Write, admin only | One message |
| Answer | data, 288 bytes at most | Read, admin only | The answer to the last request. Empty after a start |
| Revision | uint32 | Read, notify | Goes up when a week, a rule or the time zone changes, whoever changed it |

A controller that pairs directly is an admin **[D]**, so Home Assistant can use them. The Home app does not show services it does not know **[I]**.

**Request:** `version u8 | sequence u8 | command u8 | zone u8 | content`
**Answer:** `version u8 | sequence u8 | command u8 | zone u8 | result u8 | content`

| Command | Content | Answer's content |
| :--- | :--- | :--- |
| Describe | None | Which commands this image has, which zones exist, which have a week, which hold a manual change until it is changed, the time zone rule, the revision |
| Read a week | None | The rule for manual changes and the week |
| Set a week | The week | None |
| Clear a week | None | None |
| Choose when a manual change ends | At the next block, or when changed | None |
| Set the time zone | The rule as text | None |

Results are those of `bridge_schedule_set()` (no such zone, no week, not valid, no time zone, busy, not kept, not sent), and "unknown command" and "unknown version". The week is in the bridge's own format, 266 bytes at most. Resuming the schedule needs no command, as Auto on the zone's thermostat does it.

**One exchange:**

1. The companion writes the request, then reads the answer. It takes only an answer with its own sequence number.
2. "Busy" means that the flash is being read or written. The companion repeats the request, each half second at first, for up to 10 seconds.
3. After setting a week it reads it back, as a write can still fail after the request was taken. Only then does it tell the user that the week is set.
4. If the connection drops in between, it asks again. All six commands can be repeated with no harm.

**Size.** The largest request, 274 bytes, is 420 bytes of JSON **[V host]**. With its headers it fits the 1088 byte receive buffer with room to spare. The answer fits the 1024 byte scratch buffer in the same way **[I]**.

## The bridge's side

- **The messages:** `bridge/protocol_command.[ch]`, plain bytes in and out, on the net task like the other schedule calls. It calls the configure part of `bridge.h` (built 2026-12-22) and knows no HomeKit.
- **HomeKit:** the service, and two callbacks that pass bytes on.
- **Learning of the service:** Home Assistant caches the accessory's services until the configuration number rises. `config_hash_of()` in `hk_app.c` covers zones and devices, not our own services, so it must change with this step.
- **Cost:** about 0.6 KB of RAM (one 288 byte buffer, four more HomeKit attributes) and 2 to 3 KB of code **[I]**. The image with no server has 7.0 KB above its reserve. To be measured.
- **Nothing new is sent by radio and no stored format changes.** A week that is set does lead to writes to the devices, which is H7a's code and still needs its `fw-reviewer` verdict before a flash.

## The companion integration

A custom integration in its own repository, installed through HACS or by hand, that depends on `homekit_controller`.

- **Set-up:** it looks for a paired accessory with our service and offers it. There is nothing to type in.
- **Zones:** an accessory's serial number ends in `-Z` and the zone's number, which ties each climate entity to its zone.
- **Time zone:** it takes Home Assistant's own setting and sends the rule at set-up and when it changes. The rule is the last line of the zone's file in the `tzdata` package. **All 598 places in it pass the bridge's parser**, the longest rule being 44 of 47 characters **[V host]**.
- **Actions:** set, get and clear a zone's schedule, aimed at the climate entity. Days and blocks are written as times and temperatures, and a refused week names the block that is wrong where the companion can tell.
- **A switch for each zone:** hold a manual change until it is changed.
- **Editing by hand:** a zone's options can name one of Home Assistant's Schedule helpers, which has a weekly editor. Each period's target comes from its additional data and the time between periods gets a set temperature. The companion copies it to the bridge whenever it is edited, and the bridge runs it from then on.

**The bridge owns the week.** The companion keeps no copy of its own, and Home Assistant may be off for as long as it likes. Where a zone follows a helper, the helper is the original and the companion sends it again if the bridge's differs.

**When Home Assistant changes its internals:** all of the access sits in one small file, with a test against the current and the beta release. If it breaks, the companion says that it cannot reach the bridge, the weeks keep running, and the climate entities keep working.

## Tests

- **Bridge, on the host:** each command and result, short and overlong messages, a wrong version, an answer asked for before any request, busy and then done, the revision, and that no other image has the service.
- **Companion:** a simulated accessory with the same service, run through Home Assistant's real HomeKit integration: set-up, a week set and read back, a refused week, a dropped connection, a reload, and a restart of either side.
- **Together, on the host if it can be done:** the bridge's own HomeKit code against aiohomekit, which would try the whole path without hardware.

Only hardware can show how long a request takes beside the radio.

## Steps

| Step | Content | Exit |
| :--- | :--- | :--- |
| H7c.1 | The messages, the service, the configuration number | Host tests, all four images, RAM measured |
| H7c.2 | The companion: set-up, time zone, actions, the switch | A week set and read back against the simulated accessory |
| H7c.3 | The Schedule helper as an editor | An edit reaches the simulated accessory |
| Later | Zone set-up and a backup over the same messages (`coordinator.md`). Creating a zone is the one command that must not simply be repeated, so the companion looks at the list first | Its own design |

## For the owner to decide

| # | Question | Recommendation |
| :--- | :--- | :--- |
| C1 | One request and answer for the bridge, or a characteristic for each zone? | Request and answer |
| C2 | Edit weeks with the Schedule helper, or a card of our own? | The helper. A card is far more work and can come later |
| C3 | Where does the companion live? | Its own repository, as HACS expects, with a name of its own |
