# Matter: runs with real apps, and the fuzzer

The bridge's Matter stack runs as a program on a computer, and real controllers pair with it: the official SDK's Python controller 2025.7.0 and Home Assistant's Matter server 1.6.2. The home behind it is a pretend one, and all names, serial numbers and group keys in it are made up. The certificates are the SDK's public test ones.

## Starting them

```sh
bash tests/host/matter/apps/setup.sh ~/matter-apps          # once for a machine
bash tests/host/matter/apps/run.sh ~/matter-apps all        # all nine, side by side
bash tests/host/matter/apps/run.sh ~/matter-apps devices_ha # one, or several by name
```

- **The set-up** is for Ubuntu 24.04 on x86-64 as root, with node 22 or later. It needs the submodules and gcc for the programs, and Playwright with Chromium for `page`, `pairing` and `schedules`. It takes about three minutes, most of it to get and build the kernel, and 3 GB of space until that is done. `APT=0` leaves out Ubuntu's packages.
- **Nothing it downloads or builds belongs in the repository.** The folder has about 450 MB: the kernel, both controllers and the two test certificates.
- **Each run has a Linux of its own,** as the cloud machine has no IPv6. It is user-mode Linux, a kernel that runs as a normal program, so nothing is emulated and it needs no `/dev/kvm`. It reads the disk of the host and writes to its own memory, and `apps/init` is its first program.
- **As many run at once as there are processors,** the longest first. `JOBS=1` runs one after the other.
- **What a run leaves** is in `<folder>/out/<run>`: `pair.txt` with each check and its second, `node.txt` from the bridge, `server.txt`, `net.pcap`, and `record`, which `replay.c` plays again step by step. That is how the cause of a failed run is found. `page`, `pairing` and `schedules` leave pictures and no record.
- **A run is ok** if its script came to the end and nothing in it is `MISSING` or `WRONG`. Some lines, such as `WRITE`, only show what came back.

## The runs

| Run | What it checks | Run it after a change of |
| :--- | :--- | :--- |
| `devices_sdk` | The official controller watches devices, batteries, quiet devices and events, sets the hot water in every way, writes its week, and connects again | `mt_home.c`, `mt_zone.c`, `mt_device.c`, `mt_water.c`, `mt_week.c`, `mt_event.c`, `mt_sub.c` |
| `devices_ha` | Nearly the same through Home Assistant's server, with the messages that its water heater sends | The same files |
| `groups` | Keys, a group, and one message to two zones and the hot water over real multicast | `mt_group.c`, `src/matter/matter_lwip.c` |
| `full_home` | 16 zones, 63 devices and hot water: Home Assistant's server reads all of it, and a change arrives | `mt_im.c`, `mt_home.c`, the limits in `mt.h` |
| `five_apps` | Five apps at once, their rules, windows, a new zone, removing, and the bridge ended twice in the middle of a write | `mt_keep.c`, `mt_app.c`, `mt_rules.c`, `mt_root.c`, `mt_sub.c`, `mt_msg.c` |
| `five_weeks` | Five apps write and read 16 full weeks at the same time | `mt_msg.c`, `mt_im.c`, `mt_week.c`, `mt_sub.c` |
| `page` | A browser on the config page adds, names, stops and removes apps | `mt_page.c`, the config page's part for apps |
| `pairing` | A browser on the config page, with Home Assistant's server and the official controller, from an empty home on: zones that appear with their devices, renaming from both sides, two zones joined, a device that waits, and one removed | `mt_home.c`, `mt_zone.c`, `mt_device.c`, the coordinator's zones at pairing, the config page |
| `schedules` | A browser with the page of Home Assistant's server and the config page, which change one week in turn | `mt_week.c`, the config page's schedules |

A change of `mt_msg.c`, `mt_im.c`, `mt_pase.c`, `mt_case.c`, `mt_cert.c`, `mt_crypto.c`, `mt_tlv.c` or `mt_mdns.c` can touch every run. Which files belong to which run is my reading of them, not a measurement.

## Where the time goes

All but `pairing`, on 26 December 2026, on 4 cores, in seconds. The bridge's own time is the same in both columns: what went is the emulation of each instruction, by QEMU, in which the runs could only go one after the other.

| Run | Before, in QEMU | Now, side by side | Delay added to each step |
| :--- | ---: | ---: | ---: |
| `five_apps` | 476 | 387 | 100 ms |
| `schedules` | 345 | 166 | 350 ms |
| `devices_ha` | 221 | 139 | 350 ms |
| `devices_sdk` | 197 | 136 | 350 ms |
| `page` | 165 | 112 | 350 ms |
| `groups` | 133 | 100 | 350 ms |
| `five_weeks` | 322 | 110 | 40 ms, was 20 |
| `full_home` | 144 | 59 | 20 ms |
| **All** | **33 minutes** | **6 min 40 s** | |

- **`five_apps` sets the time of all.** More than 200 of its seconds pass until all five apps are back after two restarts, and much of that is the official controller noticing that the bridge was gone.
- **The delays have a reason.** With 350 ms a step is slower than most on the bridge, which showed that acknowledgements were lost while it worked. With 100 ms an app could lose a write, which was before two fixes and has not been tried again.
- **`five_weeks` has 40 ms instead of 20,** as the emulator itself made each step slower. With 20 it no longer found two of the faults below. With 40 the right code passed 5 times of 5, the lost "go on" was found 4 times of 4 (the emulator missed it in the one try), and the longer head 2 times of 4 (the emulator found it in the one try). With 100 the right code fails too: five apps then ask for more than the bridge can do.

## Side by side

- **Nothing in two different runs is shared,** as each has its own Linux, network and folder. But `run.sh` builds the programs first, so two calls of it at once would change them under each other, and the same run cannot go twice.
- **They count seconds.** The scripts wait 8 to 40 seconds for each change, and 130 for the server to start. So do not start more at once than there are processors (`JOBS`).

## Runs that failed for no real reason

- **`devices_ha`, once:** `NO SERVER`. Home Assistant's server took more than 130 seconds to start while other checks ran beside it. Passed when it was run again.
- **A fault in the pretend home, once:** `pairing` could not remove a device that had paired during the run, as the test program let go only of those it starts with. Corrected.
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
| `groups`, at full speed | Messages to a group were lost while the bridge was busy, as it kept only one. This run finds it by chance: with 350 ms added to a step the fault passed 3 times of 3 on one machine and failed most times on another, and with 600 ms it failed 1 time of 2 | Yes, tried: `test_matter_group`, each time |
| `five_weeks` | One of five apps could find no place for its "go on" each time | Yes, tried |
| Fuzzer | One byte read beyond a message that is too short | **No.** The normal compiler leaves that read out, so only the build with clang shows it |
| Fuzzer, by looking into a false alarm | An app that was paired already could take steps in another one's pairing | `test_matter_attacks`. The reviewer found it too |
| `test_matter_random` | A wrong address was worked out and never used | Not tried. `test_matter_random` runs with every round of host tests |
| `test_matter_attacks` | None that I have a record of. It was written from the reviewer's findings and keeps them fixed | It is that test |

Five faults were put back again when the runs moved from the emulator to user-mode Linux, the same day. `five_weeks` failed with lost acknowledgements, `full_home` with a root certificate of number 0 refused, `page` with a removal that did nothing, and `five_weeks` with the other two as said above. `test_matter`, `test_matter_group` or `test_matter_attacks` failed with each of the five, so finding them does not depend on the real apps.

`pairing` was tried with two faults on 29 December 2026. It failed when a new name was not passed on to the apps. It passed when a new zone could get the number of one that had gone, probably as the next zone took another place in the bridge's list. `test_matter` stops on that one.

The targets that were done out of order came from the reviewer, and are tried too. The fuzzer and `test_matter_random` also stopped several times for faults of the test itself, the last time on 26 December 2026: it took bytes that an app had sent for a leaked key.
