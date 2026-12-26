# A debug log to share, and listening to another network

Design, 2026-12-25. **Nothing here is built.** What the fork owner has to decide is at the end.

Marks as in the other notes: **[D]** read in this repository's source or in the notes named, **[I]** our own inference or choice.

## In short

- **One recorder in the normal image, for two uses.** An owner downloads what their bridge heard and attaches it to an issue. An ESP32-S3 can also listen to a tado network that another bridge runs.
- **It is safe to post by default.** The bridge takes the private details out before a line is kept, so there is no raw log to share by mistake.
- **It is kept in memory only,** starts when the owner says so, and goes with a restart.
- **Listening never sends.** That is enforced where the transmitter is switched on.

```mermaid
flowchart LR
  subgraph FI["Firmware"]
    R["Radio: this bridge's messages"]
    L["Listener<br/>another network, ESP32-S3,<br/>transmit guard closed"]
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
  L --> H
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

**Unknown values can be included,** as finding out what they mean is the reason to listen. It is chosen before the log starts and is off each time. Such a log says "May hold private details. Do not post it" in its first line, and the page says it too. The keys and tokens above stay hidden there as well, but an unknown tag could hold one that nobody knows of yet.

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

## Listening to another network

For questions that only a real tado home can answer, such as what a receiver is told ([`heating-setup.md`](heating-setup.md)). ESP32-S3 first.

**The radio code cannot do this yet.** It drops a message to any other address before it is decrypted (`on_data()`, `src/link.c`) **[D]**. A listener is needed that:

- takes messages of both directions with the other network's key, and answers none;
- puts parts together for more pairs of devices at once than the three that `lowpan.h` has room for **[D]**;
- drops repeats, so that a message sent three times is one entry with a count;
- gives the framework the same copies as in "Where it is taken".

It has a folder of its own beside `link.c`, which stays as it is.

### It never sends

| | |
| :--- | :--- |
| Transmit guard | A switch in `cc110l.c`, at the two places that turn the transmitter on. Closed while listening, and closed from the start until the mode is known |
| Everything above it | The coordinator, pairing, updates of devices and commands are not started |
| After a restart | It listens again. The mode is a record in flash |
| To leave | "Stop listening" on the page, which erases the other network's key and restarts |
| This bridge's own home | Not read and not changed |
| The first images for real hardware | Also built with `RADIO_TX_ALLOWED=0`, so there is no transmitter to switch on |

The guard's change needs a safety review before any flash.

### The other network's key

**The key should never go through the page [I].** The page is not encrypted (`config-page.md`, "What protects it"), and the key opens everything in the home. So the bridge learns it by listening, and nobody sees it:

1. The owner chooses "Listen to another tado bridge" on the page and picks the channel. tado's own bridge uses 26.
2. They unplug the tado bridge's Ethernet, open its pairing window and pair one of their devices again.
3. The tado bridge sends the key to that device. The message is under the pairing key, which is the same for all of tado's devices, so the listener can read it.
4. The page says "Key found". The owner plugs the Ethernet in again.

| | State |
| :--- | :--- |
| With its Ethernet unplugged, the bridge sends the key readable (tag `12`) | By `tanoclo/docs/pairing.md` **[D]**. Not tried by us |
| With a connection, it can send it wrapped for that one device (tag `07`) | **[D]**. The listener then says that it cannot read it |
| A device that still knows the network is not sent the key readably | `freedo/docs/PROTOCOL.md`, "Pairing" **[D]**. So it most likely has to be reset first **[I]** |
| What the device loses: its room, offset or schedule | **Not known.** Best tried with a valve, and never with the thermostat or receiver that switches the boiler |

**If that does not work,** the key can be given over the USB cable. How to get it then is a question of its own. Posing as a new device would send on channel 26, so it needs the owner's explicit permission, and is not part of this design.

**It is the owner's own home only.** Nothing is recorded with no key, and only messages that open with that key are kept, so a neighbour's are not.

## Tests

- **Private details:** a known secret in every tag, path part, option and token, in both directions, in parts and cut short. None may come out, in both kinds of log. The unknown-values log is allowed only what it is meant to add.
- **Random messages:** the text never has a run of a secret's bytes, in hex or as they are.
- **The radio's answer** does not change: `tools/ack-path-diff.sh`, and no wait with a full queue.
- **Listening:** every way to send is tried while it is on, over a restart too, and the pretend chip sees nothing sent.
- **The key:** a pairing made up as in the notes gives it, a wrapped one is refused, and it is in no answer, log line or flash area once listening has ended.

## Steps

| Step | Content | Done when |
| :--- | :--- | :--- |
| D1 | The recorder and the hiding of private details | Host tests above, memory counted |
| D2 | The copies of what devices tell each other | The radio's answer path is unchanged, and it is reviewed |
| D3 | The page: start, look, download | Tried in a browser on a computer |
| D4 | The issue form and `SECURITY.md` | They ask for this log, and still for no captures or keys |
| D5 | The listener and the closed guard | The emulator hears a made-up network and sends nothing. Reviewed |
| D6 | Learning the key | The emulator learns it from a made-up pairing |
| D7 | On a real board, with `RADIO_TX_ALLOWED=0` | It hears the owner's home |

D1 to D4 are useful with no new hardware. Parts are bought after D6.

## For the owner to decide

| # | Question | Recommendation |
| :--- | :--- | :--- |
| Q1 | Is the key learned by listening only, and never typed into the page? | Yes. The page is not encrypted |
| Q2 | Is a log with unknown values allowed at all? | Yes, chosen each time and marked as not to be posted |
| Q3 | No log at first in the IB01 image with HomeKit? | Yes, until the size is known |
| Q4 | Does listening go in the normal ESP32-S3 image once that image can send? | Yes, behind the closed guard and its review. Until then `RADIO_TX_ALLOWED=0` |
