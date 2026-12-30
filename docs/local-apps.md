# What a local protocol gets from the framework

Design, 2026-12-25, approved by the fork owner the same day. **All of it is built,** on the framework's side. Matter's side is on its own branch. Matter needs three things that the framework did not have (`matter.md` on the branch `matter`, "What Matter asks of the framework"). None of them knows of Matter, so another protocol can use them too.

Marks as in the other notes: **[D]** read in this repository's source, **[I]** our own inference or choice.

## In short

| | What | What the owner notices |
| :--- | :--- | :--- |
| A | Records that stay over a restart | The apps are still paired after a power cut |
| B | Apps on the config page | "Add an app" gives a code, and a paired app can be removed |
| C | One rule for a quiet device | A TRV with an empty battery shows as unavailable in every app |

```mermaid
flowchart LR
  P["A local protocol"] -->|"keeps its records"| A["A. Record store"]
  G["Config page"] -->|"shows and removes apps"| P
  P -->|"asks if a device is quiet"| C["C. Model"]
```

**Order:** C, then A, then B. Each is a commit of its own with its tests. Matter's next step waits for C, which is the smallest.

## A. Records that stay

The schedules already have what is needed: two copies of each record, of which a write replaces the older, and a check that it was written whole. After a power cut the bridge finds the old record or the new one (`bridge/storage/schedule_store.h`) **[D]**. The new store works in the same way, in flash that nothing uses.

| | |
| :--- | :--- |
| Records | 16, of up to 1,024 bytes each |
| Place on the IB01 | `0x132000` to `0x151FFF`, 32 sectors after the schedules. It is a writable area of its own, so a fault here cannot reach another record |
| Place on the ESP32 | The framework's partition grows by 32 units, and the radio's moves up behind it |
| Which images | Only one whose protocol asks for it, by the build setting `BRIDGE_RECORDS=1`. Other images only erase the area, for a factory reset |
| Memory | About 200 bytes **[I]**. The data stays with the caller and is never copied |

**One store for both.** The schedules and these records share the code that writes and checks. So the schedules' tests cover both, and there is no second copy of it.

**How a protocol uses it.** `bridge/include/bridge_records.h` has three calls: read, write and remove. It asks for one and looks again at a later pass. The answer is "done", "not yet" or "failed". The radio task does the work at a quiet moment.

**How long it takes.** Usually about 0.1 s. While the bridge is reaching a TRV it can take about 2 s more (`schedule_store.h`) **[D]**. Matter asked for reads under 1 s, so it has to cope with a slow one now and then. It must keep the app waiting then, and not give up.

**Removing erases both copies at once,** the older first, as they hold private keys. When a record is replaced, the copy before it stays until the next write.

**One place for every protocol.** An image has one protocol at most, so all of them use this area. Matter has its records there, and HomeKit has its key-value store in the first two sectors (`bridge/storage/kvs.h`). The build refuses an image with both.

**Resets.** "Forget the apps" and a factory reset both erase all 16. The first takes effect in an image whose protocol answers the button (`src/local_protocol.h`). If the power goes in the middle, holding the button again finishes it, as with the schedules today.

- **A factory reset clears the area in every image,** also in one with no protocol or another one (`bridge/storage/flash_wipe.h`). A sector that is blank already is skipped. So the keys of apps go, whichever image kept them. Only a HomeKit image keeps something, its own setup code (`homekit.md`, "Reset").
- **A change from one protocol to another clears the area too.** Each sector in use begins with a mark, one for Matter and one for HomeKit. An image with a protocol erases every sector that is neither blank nor has its own mark, and says so in the log (`bridge/bridge_network.c`, `claim_run()`). So Matter's keys go when HomeKit's image takes over, and the other way round. After a power cut the next start goes on with it. A sector goes only if two reads say so, so a passing read error costs nothing.
- **It waits until the update is confirmed.** A new image is on trial until the bridge has been healthy for a minute, and one that is not is replaced by the image before it after three tries of up to 10 minutes (`src/fwupd.h`). The old protocol's data is not touched while the bridge may still go back, or while it cannot tell (`fwupd_info()`, `settled`). So its apps are still paired after a failed update (fork owner, 2026-12-25).
- **Until then the new protocol keeps nothing in the flash.** HomeKit has what is new in RAM alone, so a restart in the trial loses an app paired in it and makes a new setup code. Records answer "not yet", so Matter cannot take an app.
- **A reset in the trial clears the old protocol's data too,** as the owner asked for it. If the update then fails, the old image has no apps.
- **Known limits [I].** Clearing holds back commands to the devices for about 2 s, 8 s at worst, once. If the boot state is damaged so that it cannot be read, the bridge cannot tell and keeps waiting: at the next restart it looks again, and the next update or a factory reset ends it. Nothing of the old protocol is lost meanwhile, but apps paired with HomeKit then are gone after a restart.
- **An image with no protocol clears nothing at the start.** You can go from HomeKit to a plain image and back, and the apps are still paired.
- **If the power goes in the middle of a removal,** a part of a key can stay in the flash, where it no longer counts. Removing again or a reset clears it.
- **If a sector can no longer be erased,** the reset says so in the log, and an app may still be paired.

**What it does not protect against.** The flash is not encrypted. Someone who opens the bridge and reads the chip can get the keys, as is true of the bridge's network key today **[I]**.

**It needs the safety review,** as the bridge writes to a new area and the schedules' code changes.

## B. Apps on the config page

A new part of the Bridge tab, shown once the page is unlocked and only in an image whose protocol has apps. There is no fifth tab.

| The owner | The page |
| :--- | :--- |
| Presses "Add an app" | Shows the code of 11 digits within about a second, and the time left of 15 minutes |
| Types the code into the app | The app appears in the list. The code goes, as it works once |
| Presses "Stop" | The code no longer works |
| Presses "Remove" beside an app | Asks "Are you sure?", as the app has to be paired again to come back |

**No QR code at first.** The digits do the same, and drawing one would make the page larger. It can be added later.

**The code's window goes on if the page locks.** The page locks after 10 minutes without a change, and the owner may still be typing the code. Unlocking the page again shows it again.

**How the page gets it.** The protocol gives the framework a small table of functions at its start: its name, the state of the window, open, close, the list, and remove (`bridge/include/bridge_apps.h`). With no table the page shows nothing of this.

| Request | New |
| :--- | :--- |
| `GET /api/v1/apps` | 404 without such a protocol. Else `name`, `open_s` and `code` while a window is open, and a `list` of `id` and `name` |
| `POST` and `DELETE /api/v1/apps/window` | Lets one more app be added, or stops that. Only the unlocked page can do the first, and sees the `code` |
| `DELETE /api/v1/apps/7` | Removes an app, by its `id` |

- **All of it needs the key.** `GET /api/status` says nothing of apps.
- **An app's name is shown as text,** as an app chooses it. One without a name shows as "App 2", by its number.
- **The code shows as the protocol gives it,** so it can have dashes where its apps show them.
- **An app's number is not used again until a restart,** so that a late "Remove" cannot reach another app. This is the protocol's to keep.
- **The gap that is left:** the page is not encrypted, so someone who listens on the home network could read the code and pair first. The owner would see an unknown app in the list and can remove it.

## C. Is a device quiet?

| `reach` of a device | When |
| :--- | :--- |
| Heard | The bridge had a message from it in the last 90 minutes |
| Quiet | It had none for 90 minutes |
| Not known yet | The bridge started, or the device came, less than 90 minutes ago, and it has not spoken since |

**Why 90 minutes.** A device reports about every half hour and looks for changes every hour (`bridge.h`) **[D]**. So a quiet device has missed about three reports and one look. A limit of 60 minutes would call a device quiet when its hourly look is only a little late **[I]**. The number is in one place and can be changed once a real home shows how regular they are.

**A zone** is quiet only if all its devices are. Otherwise one empty battery would stop the owner from changing a zone that still works. It is "not known yet" if none was heard and one is not known yet.

**The hot water** goes by the device that switches it, such as the receiver at the tank. If that has no power, a switch in an app would do nothing, so it is unavailable. The device that the hot water is only controlled from does not count.

**What an app shows.** A quiet device is unavailable. "Not known yet" shows as available, or all would be unavailable after each restart.

**Being told of it.** The framework notes the moment that a device, a zone or the hot water becomes quiet or is heard again, and gives it with the other changes (`BRIDGE_CHANGE_REACH`). It looks once a minute, so a device can show as available for a minute longer.

**On the config page nothing changes.** It already says when each device was last heard.

## Two small things from Matter's zones

| | Decision |
| :--- | :--- |
| The limits of 5 and 25 °C have no name in `bridge.h`, so Matter and HomeKit each have their own copy | They have one: `BRIDGE_TARGET_C100_MIN` and `BRIDGE_TARGET_C100_MAX` |
| `bridge.h` does not tell when a zone is renamed | Leave it. Matter compares the names itself, and that works |

## Steps

| Step | Content | Tests |
| :--- | :--- | :--- |
| P1, built | C and the names for the limits | Every answer for a device and a zone, the change by the clock alone, and a restart |
| P2, built | A, on both boards | Power cuts at every step of a write and an erase, a full store, a sector that fails, both resets, and the schedules' tests as they are. Then the safety review |
| P3, built | B | The requests against a made-up protocol, refusals without the key, and the page in a browser |

Nothing here can be tried on hardware yet.

## The owner's answers

| # | Question | Answer |
| :--- | :--- | :--- |
| Q1 | Is a device quiet after 90 minutes? | Yes (2026-12-25). Look again once it has run in a real home |
| Q2 | Is a code of digits enough for now, without a QR code? | Yes (2026-12-25) |
