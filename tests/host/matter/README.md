# Matter: runs with real apps, and the fuzzer

The bridge's Matter stack runs as a program on a computer, and real controllers pair with it: the official SDK's Python controller 2025.7.0 and Home Assistant's Matter server 1.6.2. The home behind it is a pretend one, and all names, serial numbers and group keys in it are made up. The certificates are the SDK's public test ones.

## Starting them

```sh
bash tests/host/matter/apps/setup.sh ~/matter-apps          # once for a machine
bash tests/host/matter/apps/run.sh ~/matter-apps all        # all eight, one after the other
bash tests/host/matter/apps/run.sh ~/matter-apps devices_ha # one, or several by name
```

- **The set-up** is for Ubuntu 24.04 as root, with node 22 or later. It needs the submodules and gcc for the programs, and Playwright with Chromium for `page` and `schedules`. It took 28 seconds with Ubuntu's packages there already. `APT=0` leaves those out.
- **Nothing it downloads belongs in the repository.** The folder has about 450 MB: Ubuntu's kernel, both controllers and the two test certificates. There is no image of a virtual machine to keep. The machine reads the disk of the host and writes to its own memory, and `apps/init` is its first program.
- **Why a virtual machine:** the cloud machine has no IPv6. It has no `/dev/kvm` either, so every instruction is emulated.
- **What a run leaves** is in `<folder>/out/<run>`: `pair.txt` with each check and its second, `node.txt` from the bridge, `server.txt`, `net.pcap`, and `record`, which `replay.c` plays again step by step. That is how the cause of a failed run is found. `page` and `schedules` leave pictures and no record.
- **A run is ok** if its script came to the end and nothing in it is `MISSING` or `WRONG`. Some lines, such as `WRITE`, only show what came back.

## The runs

| Run | What it checks | Run it after a change of |
| :--- | :--- | :--- |
| `devices_sdk` | The official controller watches devices, batteries, quiet devices and events, sets the hot water in every way, writes its week, and connects again | `mt_home.c`, `mt_room.c`, `mt_device.c`, `mt_water.c`, `mt_week.c`, `mt_event.c`, `mt_sub.c` |
| `devices_ha` | Nearly the same through Home Assistant's server, with the messages that its water heater sends | The same files |
| `groups` | Keys, a group, and one message to two rooms and the hot water over real multicast | `mt_group.c`, `src/matter/matter_lwip.c` |
| `full_home` | 16 rooms, 63 devices and hot water: Home Assistant's server reads all of it, and a change arrives | `mt_im.c`, `mt_home.c`, the limits in `mt.h` |
| `five_apps` | Five apps at once, their rules, windows, a new room, removing, and the bridge ended twice in the middle of a write | `mt_keep.c`, `mt_app.c`, `mt_rules.c`, `mt_root.c`, `mt_sub.c`, `mt_msg.c` |
| `five_weeks` | Five apps write and read 16 full weeks at the same time | `mt_msg.c`, `mt_im.c`, `mt_week.c`, `mt_sub.c` |
| `page` | A browser on the config page adds, names, stops and removes apps | `mt_page.c`, the config page's part for apps |
| `schedules` | A browser with the page of Home Assistant's server and the config page, which change one week in turn | `mt_week.c`, the config page's schedules |

A change of `mt_msg.c`, `mt_im.c`, `mt_pase.c`, `mt_case.c`, `mt_cert.c`, `mt_crypto.c`, `mt_tlv.c` or `mt_mdns.c` can touch every run. Which files belong to which run is my reading of them, not a measurement.

## Where the time goes

One round on 26 December 2026, on 4 cores with nothing beside it: **33 minutes**. All times are in seconds.

| Run | All | Start and end | Server starts | Pairing | Delay added | Waiting on purpose |
| :--- | ---: | ---: | ---: | ---: | ---: | ---: |
| `devices_sdk` | 197 | 48 | | 22 | 135 (350 ms) | 7 |
| `groups` | 133 | 50 | | 22 | 85 (350 ms) | 8 |
| `devices_ha` | 221 | 21 | 77 | 42 | 113 (350 ms) | 28 |
| `full_home` | 144 | 16 | 66 | 34 | 45 (20 ms) | 26 |
| `five_apps` | 476 | 41 | 100 | about 70 | 359 (100 ms) | about 190 |
| `five_weeks` | 322 | 58 | 81 | 43 | 107 (20 ms) | 5 |
| `page` | 165 | 18 | | about 42 | not recorded (350 ms) | about 26 |
| `schedules` | 345 | 18 | 80 | up to 57, with the browser | not recorded (350 ms) | about 5 |

- **The columns overlap,** so they do not add up to the first one. The delay runs while an app pairs or waits, and in `five_apps` and `five_weeks` the server starts while the others pair.
- **Start and end** is all that the script's own clock does not see: the machine, the bridge, loading the controller, and stopping.
- **Delay added** is the number of delayed steps in the record, times the delay. It is what the bridge slept, so the most that could be saved, not what would be.
- **Waiting on purpose** is an estimate from the scripts: pauses, boosts that run out, and time limits that have to pass. In `five_apps` 172 of it were measured. That is how long it takes until all five apps are back after two restarts, and much of it is the official controller noticing that the bridge was gone.

The delays have a reason. With 350 ms a step is slower than most on the bridge, which showed that acknowledgements were lost while it worked. `five_weeks` has 20 ms, as a step for a week takes the bridge an estimated 5 to 10. With 100 ms an app could lose a write, which was before two fixes and has not been tried again.

## Side by side

- **Nothing in two different runs is shared,** as each has its own machine, network and folder. But `run.sh` builds the programs first, so two calls of it at once would change them under each other, and the same run cannot go twice.
- **They count seconds.** The scripts wait 8 to 40 seconds for each change, and 130 for the server to start. Each machine has 4 emulated cores, so on 4 real ones they slow each other down.
- **`five_weeks` and `five_apps` need the machine to themselves,** as they show who loses when the bridge is busy.
- **The others were not tried in pairs** with the finished code.

## Runs that failed for no real reason

- **`devices_ha`, once:** `NO SERVER`. Home Assistant's server took more than 130 seconds to start while other checks ran beside it. Passed when it was run again.
- **A fault in a script, three times:** `groups` waited for a change of hot water that was off already, `devices_sdk` read the wrong one of two answers, and the first time limit of `schedules` was too short. All corrected.
- **Be careful with `five_weeks`:** its failures looked like a slow machine at first, and were three real faults.

## The fuzzer

`fuzz.sh` says how to build and start it. It needs clang with its compiler-rt.

- **How long:** two to five minutes before a push that changes how messages are taken in, with 4 workers. In M7 it ran for 40 minutes. Five minutes are 77,000 to 92,000 inputs.
- **What it starts from:** the messages that the tests really send, 709 now. They can be made again at any time (`SEEDS`).
- **What it finds is not kept.** The inputs that reach new code, 1,057 files and about 4 MB, were only on the cloud machine and go with it. Each new machine starts from the tests' messages again.

## What the slow tests caught

Faults in the bridge's code only. For those marked "tried", the fault was put back on 26 December 2026, and `test_matter` or `test_matter_group` failed.

| Found by | Fault | Does a quicker test catch it now? |
| :--- | :--- | :--- |
| Real apps, M1 | Acknowledgements were lost while a long step ran, so pairing stopped | Yes, tried |
| Real apps, M1 | Home Assistant's root certificate has the number 0, which was refused | Yes, tried |
| Real apps, M1 or M2, not certain | An app that went away in a long read kept its place for good | `test_matter` has a test, not tried |
| `five_apps` | While one app paired, another lost its connection | Yes, tried: the lines are those of the first fault |
| `five_apps` | Two apps waited for each other, a lost message held up a pairing for a minute, and a third long read was refused | `test_matter` has tests, not tried |
| Runs for M6 | An app was not told how long to wait, and gave up on a long message | Yes, tried |
| `five_weeks` | Home Assistant's short answers were dropped, as their head is longer | Yes, tried |
| `five_weeks` | Its request was one byte too long to be kept | Yes, tried |
| `five_weeks` | One of five apps could find no place for its "go on" each time | Yes, tried |
| Fuzzer | One byte read beyond a message that is too short | **No.** The normal compiler leaves that read out, so only the build with clang shows it |
| Fuzzer, by looking into a false alarm | An app that was paired already could take steps in another one's pairing | `test_matter_attacks`. The reviewer found it too |
| `test_matter_random` | A wrong address was worked out and never used | Not tried. `test_matter_random` runs with every round of host tests |
| `test_matter_attacks` | None that I have a record of. It was written from the reviewer's findings and keeps them fixed | It is that test |

The targets that were done out of order came from the reviewer, and are tried too. The fuzzer and `test_matter_random` also stopped several times for faults of the test itself, the last time on 26 December 2026: it took bytes that an app had sent for a leaked key.
