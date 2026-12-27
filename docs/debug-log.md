# Listening to a tado network, and a debug log to share

Two designs, **neither built**:

1. **The listener** (2026-12-27): an ESP32-S3 that records what a home's own tado bridge and devices say to each other. It comes first.
2. **The debug log** (2026-12-25): a log that an owner of this bridge can attach to an issue. It waits.

Marks as in the other notes: **[D]** read in this repository's source or in the notes named, **[I]** our own inference or choice.

# 1. The listener

## In short

- **It is for confirming message types:** what devices and tado's server really send, to compare with what this firmware does.
- **It decrypts and writes down, and explains nothing.** The meaning is worked out afterwards from the log, so a mistake of ours does not spoil a recording.
- **It cannot send.** The transmitter is left out of the image.
- **It is a small program of its own** for the ESP32-S3, with a CC1101. It has no rooms, no schedules and no config page.

```mermaid
flowchart LR
  T["tado bridge"] <-->|"radio, channel 26"| D["tado devices"]
  T -.-> R
  D -.-> R
  subgraph E["ESP32-S3, listens only"]
    R["Receive"] --> K["Decrypt,<br/>join parts,<br/>drop repeats"] --> H["Hide keys"] --> L["Log in memory"] --> P["Web page"]
  end
  P -->|"home network, Tailscale"| O["Owner"]
```

## What it settles

The live home has a wireless receiver and a sensor beside the hot water, and none of our sources has a capture of a receiver (`coordinator.md`, "The wireless receiver") **[D]**.

| Do this in the tado app | Shows |
| :--- | :--- |
| Change a room's temperature, then go back to its schedule | How a command arrives, and how the receiver hears of the demand |
| Change a device's offset and back | The document that tado sends that device (`heating-setup.md`, H4, for the sensor) |
| Boost or switch the hot water | What the receiver and the sensor are told |
| Edit a schedule | How it reaches the devices |
| Change a room's Zone Controller and back, last as it affects the heating | What both sides are told (`zone-controller-flows.md`) |

**It does not show what the bridge and tado's server say to each other alone,** such as the sign-in. That was captured in P8.2 (`stock-capture-results.md`) **[D]**.

## The log

One line for each message (made-up values):

```
2026-12-27 14:02:11.40  valve-3f21 > bridge     CON PUT d/*/sen  mid=1a2b tok=07  0162=0b3a 0135=0200
2026-12-27 14:02:11.52  bridge > valve-3f21     ACK 2.04  mid=1a2b tok=07
2026-12-27 14:02:15.80  valve-3f21 > receiver-90c4 (by the bridge)  NON 2.05  mid=0c11 tok=5e o6=02  4060=23
```

| Part | |
| :--- | :--- |
| Time | UTC, or the time since the start until the clock is known |
| Who | By the address inside the message. "By the bridge" if it was passed on, so such a message has two lines, one for each way |
| Name | The kind, by the letters of its serial once one was heard, else `device`, and four digits of its radio address. So it stays the same over a restart |
| Type, code, path | As sent. A serial in a path is `*` |
| `mid`, `tok` | Which answer belongs to which request. Later news of a subscription has only the token in common |
| `o6=` and the like | Every other option, by its number |
| `0162=` and the like | Each tag with its raw value. A payload that is not a list of tags, or is one part of several, is shown whole |

- **Parts of a message are joined first.** The code for it has room for three at once and goes by the sender alone (`src/lowpan.h`) **[D]**. The listener has one for each receiver.
- **Repeats are dropped and counted:** the same message on the same way within a minute.
- **Messages with nothing for us,** such as wake-up signals and advertisements, are only counted.
- **It holds the newest 4 MB,** in PSRAM, some 40,000 lines **[I]**. A restart empties it, so download it before you leave a test.

### What is hidden

| | |
| :--- | :--- |
| Tags `0003`, `0007`, `0012`, `025e`, `0261`, `0262`, and the session option 2048 | Their length only |
| All that is sent for a sign-in or a pairing: paths with `auth` or `pair`, and every message under the pairing key | Type, code, path and length |
| The network key, wherever it appears | The whole payload is left out |

**All other values show, known or not,** as unknown ones are the point. One may hold a serial, the home's number or something private. **So the log is not for posting and never goes in this repository.** Only findings do, without addresses or serials.

## The page

`http://<address>/`: the state at the top, the last 200 lines below, and a link to the whole log as text.

The state is: listening or not, the key (none, found, or found and in use), how long it has run, and counts of messages, repeats, damaged frames, frames that the key does not open, messages with a missing part, and frames lost because the board was too slow.

- **There is no lock** (fork owner, 2026-12-27, to be confirmed with this design). The config page's lock is opened with a button on the board, which nobody can press from afar. Anyone in the home network, or a tailnet that reaches it, can read the log while the board runs.
- **The page changes nothing,** and never shows the key.
- **From afar** it needs something in the home that shares its network over Tailscale. The board has no Tailscale of its own.

## It never sends

| | |
| :--- | :--- |
| Transmitter | `RADIO_TX_ALLOWED=0`: the driver then has no way to turn it on (`src/cc110l.c`) **[D]**. The board's start code refuses any other build (`boards/esp32s3/devices/radio/start.c`) **[D]** |
| No answers | Frames go to the listener in place of the link layer, which is what answers, pairs and wakes devices |
| Channel | A build setting, 26 by default. Such a build also needs `RADIO_ALLOW_CH26=1`, `RADIO_PSA=0` and `RADIO_FP_COALESCE=0`, or it is refused (`src/txgate.h`, `src/psa.h`, `src/csl.h`) **[D]** |
| Before a real board | The `fw-reviewer` verdict that every channel-26 image needs (`README.md`, "P7.1 closed") |

**The one change to shared code** is where a finished frame is handed over (`frame_done()`, `src/radio_rx.c`), behind a build option that no IB01 image sets. `tools/ack-path-diff.sh` shows that the IB01's answer path stays the same.

## The key

The board learns it by listening, and nobody sees it:

1. The page says "No key". Unplug the tado bridge's **Ethernet**, not its power.
2. Open the bridge's pairing window with its button, and pair one valve again.
3. The bridge sends the valve the key. That message is under the pairing key, which is the same for all of tado's devices, so the board can read it.
4. The page says "Key found", and "in use" once it has opened a message. Plug the Ethernet in again.

| | State |
| :--- | :--- |
| With no Ethernet, the bridge sends the key readable (tag `12`) | By `tanoclo/docs/pairing.md` **[D]**. Not tried by us |
| With a connection, it can send it wrapped for that one device (tag `07`) | **[D]**. The page then says that it cannot read it |
| A device that still knows the network is not sent the key readably | `freedo/docs/PROTOCOL.md`, "Pairing" **[D]**. So it most likely has to be reset first **[I]** |
| What the valve loses: its room, offset or schedule | **Not known.** Never do it with the thermostat or receiver that switches the boiler |

- **It is kept in the board's settings storage** (NVS), so a restart does not lose it. It is not put with this firmware's own network (`src/store.h`), so that no other image on this board can take the home's network for its own.
- **It is learned only while there is none,** so a neighbour's pairing cannot replace it. Erasing that storage over USB forgets it. **Do that before the board is given away.**
- **Only messages that open with it are logged,** so a neighbour's are not.
- **If this does not work,** the key has to come from the bridge itself, with a debug probe. That is not part of this design.

## Limits

- **It can miss messages.** A device repeats what the bridge missed, not what the listener did. So it should stand near the bridge, and a test is repeated if the counts show a loss.
- **A message with a missing part cannot be read,** and is only counted.
- **Messages under a former key** cannot be read.

## Tests

- **On a computer:** made-up messages in both directions, in parts, out of order, twice, damaged, under another key, and passed on by the bridge. Random bytes as frames and as messages, with the checks for reading past the end on.
- **What is hidden:** a known secret in every place of the table above. It is in no line, whole or in part.
- **The key:** a made-up pairing gives it, a wrapped one is refused and said so, and a second one does not replace it.
- **In the emulator:** the pretend chip plays a made-up network with a pairing, and the page shows the expected lines. It sees no transmit command, and the key is still there after a restart.

## Steps

| Step | Content | Done when |
| :--- | :--- | :--- |
| L1 | Decrypt, join, drop repeats, hide, write the line: `boards/esp32s3/listener/core/` | The tests on a computer pass (`tests/host/test_listen.c`). Built, and not yet part of any image |
| L2 | Learn the key | The same. Built, but keeping it over a restart is part of L3 |
| L3 | The program for the ESP32-S3, with Wi-Fi, the clock and the page | The emulator test passes |
| L4 | Review, then a real board | The page fills beside a tado bridge. First the counts of `esp32-radio.md`, step 2, that show how well it receives |

L1 to L3 need no hardware. L4 needs the board, the CC1101 and an antenna.

## Left out, to keep it simple

Explaining values, marking differences, notes on the page, the encrypted originals, sending the log elsewhere (syslog), and updates over Wi-Fi: a new version goes on over USB.

# 2. A debug log to share

## In short

- **An owner downloads what their own bridge heard** and attaches it to an issue.
- **It is safe to post by default.** The bridge takes the private details out before a line is kept, so there is no raw log to share by mistake.
- **It is kept in memory only,** starts when the owner says so, and goes with a restart.

```mermaid
flowchart LR
  subgraph FI["Firmware"]
    R["Radio: this bridge's messages"]
  end
  subgraph FW["Bridge framework"]
    C["Core"]
    H["Hides private details"]
    D["Debug log<br/>in memory"]
  end
  P["Config page"]
  O["Owner"]
  R -->|messages| C
  R -->|"what devices tell each other"| H
  C --> H
  H --> D
  D --> P
  P -->|"looks at it, then downloads"| O
```

## What is recorded

| Entry | Holds |
| :--- | :--- |
| A message | Time, the device, to or from it, request or answer, path, code, message ID, tags with their values |
| An event | Time and one of a fixed list: start, a device joined or left, a message sent again, given up or refused, a full queue |
| A gap | How many entries were lost |

- **Times count from the start of the log,** to 10 ms. The first line has the date if the bridge knows it.
- **An event is a number and not a text.** The bridge's own log lines (`bridge_log()`) are free text, so they are not taken over.
- **A message in several parts is one entry,** put together as the radio code does already.

### Where it is taken

| Messages | Where | Today |
| :--- | :--- | :--- |
| From a device to the bridge | The core, `bridge_uplink_poll()` | All pass here **[D]** |
| From the bridge or a server to a device | The core, `core_message_send()` | All pass here but the radio code's own few, such as pairing **[D]** |
| **From one device to another,** which the bridge passes on | The radio code, `zone_forward()` in `src/link.c` | **The framework never sees them** **[D]** |

Pairing shows as an event. The third row matters most for a receiver, as a room's heat demand can reach its Zone Controller that way (`zone-controller-flows.md`). So the board interface needs a queue for copies of them. The radio task puts one in after the answer has gone out, and never waits: if the queue is full, it counts a loss.

## Private details

**What is not known to be harmless is hidden.** A list of what may show is safer than a list of what may not, as a new kind of message is then hidden and not shown.

| Detail | In the log |
| :--- | :--- |
| Network key, pairing keys, sign-ins, tokens (`0007`, `0012`, `0261`, `025e`, `0262` and the like), the token and options of a message | Never. A pairing message shows its path, code and tags with no value |
| Serials, radio and IP addresses, the network's number | `valve 1`, `thermostat 1`, `receiver 1`, `bridge` |
| Home id, room numbers, room names | `home`, `room 1`. Names are never recorded |
| Known tags with a harmless value, such as a temperature or a demand | Shown |
| A known tag that can hold any of the above | The label |
| Unknown tags | The tag and its length |
| A part of a path that is not known | `?` |

- **It happens before a line is kept.** The memory never holds what is hidden.
- **A label stays the same within one log,** and the next log starts again. So two logs of a home cannot be matched by their labels.
- **HomeKit and Matter are not recorded at all.**

**Unknown values can be included,** as they can matter for finding a fault. It is chosen before the log starts and is off each time. Such a log says "May hold private details. Do not post it" in its first line, and the page says it too. The keys and tokens above stay hidden there as well, but an unknown tag could hold one that nobody knows of yet.

**What still shows:** temperatures, times and when somebody turned a dial. These can tell when a home is empty. The page says so before the download.

## The download

On the Bridge tab of the config page, once it is unlocked: Start, Stop, Clear, and the log itself, with a button to download it. **The owner sees the log before it leaves the page.**

| Request | Does |
| :--- | :--- |
| `GET /api/log` | The log as text, in small pieces |
| `POST /api/change` with `log_start` | Starts a new one, `known` or `all` for unknown values |
| `log_stop`, `log_clear` | Stops it, empties it |

All need the key ([`config-page.md`](config-page.md), "The requests"). The log stays on the bridge if the page locks. The first lines have the firmware version, the board, the build options and the running time.

```
tado-bridge log 1, firmware 1a2b3c4, IB01, SERVER_MODE=none, up 1 d 2 h
0.00     log started, unknown values hidden
12.41    valve 1 > bridge       PUT d/valve 1/sen  0162=2874 0135=512 ?0199[2]
12.43    bridge > valve 1       2.04
15.80    thermostat 1 > receiver 1   PUT z/p?lid=room 1  4060=35
         3 entries lost
```

The values are made up. Which images have it:

- **Images with no server first,** as they have the config page.
- **With a server** the status page is open to anyone at home, so a log there needs the lock first. Later.

## Memory

| Image | Left today | Log |
| :--- | ---: | :--- |
| IB01, no server | about 20 KB, 4 KB of it a reserve **[D]** | 8 KB as a start **[I]** |
| IB01, no server, HomeKit | about 7.5 KB, 4 KB of it a reserve **[D]** | None at first |
| ESP32-S3 | PSRAM | 1 MB **[I]** |

- **The oldest entries go first,** and the page says how far back the log goes.
- **Entries are kept short,** as numbers, and become text when they are read. 8 KB may hold some 150 messages **[I]**. To be counted with the messages of the tests before the size is settled.
- **If the image with HomeKit has no room,** the page does not show the log there.

## Tests

- **Private details:** a known secret in every tag, path part, option and token, in both directions, in parts and cut short. None may come out, in both kinds of log. The unknown-values log is allowed only what it is meant to add.
- **Random messages:** the text never has a run of a secret's bytes, in hex or as they are.
- **The radio's answer** does not change: `tools/ack-path-diff.sh`, and no wait with a full queue.

## Steps

| Step | Content | Done when |
| :--- | :--- | :--- |
| D1 | The recorder and the hiding of private details | Host tests above, memory counted |
| D2 | The copies of what devices tell each other | The radio's answer path is unchanged, and it is reviewed |
| D3 | The page: start, look, download | Tried in a browser on a computer |
| D4 | The issue form and `SECURITY.md` | They ask for this log, and still for no captures or keys |

## For the owner to decide

| # | Question | Recommendation |
| :--- | :--- | :--- |
| Q1 | Is a log with unknown values allowed at all? | Yes, chosen each time and marked as not to be posted |
| Q2 | No log at first in the IB01 image with HomeKit? | Yes, until the size is known |
