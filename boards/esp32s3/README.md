# The bridge on an ESP32-S3

A first step: the bridge framework (`bridge/`) runs on an ESP32-S3, so far only in Espressif's emulator. There is **no radio yet**, so it cannot reach a tado device. Nothing here has run on a real board.

| Part | State |
| :--- | :--- |
| Zones, devices, schedules | The same files as on the IB01, unchanged |
| Storage | Works: a partition of its own, 144 KB, not encrypted (`partitions.csv`) |
| Log, random numbers, locks, memory, restart | Written. Random numbers and locks are not proven by an emulator |
| Radio and devices | None. `main/no_radio.c` is what a driver replaces. The plan: [`docs/esp32-radio.md`](../../docs/esp32-radio.md) |
| Pairing | Ends with "no radio" (`main/no_pairing.c`) |
| Network | Wi-Fi by default (`main/network_wifi.c`). It is only built so far, as the emulator has no Wi-Fi: there an Ethernet of its own takes the place (`main/network_emulator.c`) |
| The time | Works: from the time server the router names, or a public one. The IB01's own checks of each answer (`src/board/coord_sntp.c`) |
| Status page | Works: `http://<address>/`, as on the IB01. The log has the address |
| Updates | Refused. The partitions have room for two images |
| Bridge identity | None |
| Server | None: the framework runs the home itself |

`main/` provides `bridge/include/board_interface.h`, and one task calls all of the framework (`main/main.c`). `BRIDGE_SEND` is 0, as on the IB01.

The likely hardware is an ESP32-S3 with 8 MB of flash and PSRAM, and a CC1101 module for 868 MHz, not one tuned for 433 MHz. Wi-Fi is on 2.4 GHz and the CC1101 is a chip of its own, so they do not share a radio. What Wi-Fi does to the timing of the answers to devices has to be measured. The network therefore keeps to the first core, and the second is for the radio. None of it is tried.

Without a network the bridge goes on running its devices, and it keeps the time once it has it.

## Build

Needs [ESP-IDF](https://github.com/espressif/esp-idf) v5.5.7 for the target `esp32s3`, with its environment loaded. Version 6 has another mbedTLS than this repository's code is written for.

```sh
cd boards/esp32s3
idf.py set-target esp32s3
idf.py menuconfig   # "Bridge": the Wi-Fi name and password
idf.py build
```

The password is then in `sdkconfig`, which git ignores, and in the image in `build/`. Share neither. Setting it from a phone is still to come. Without a name the bridge runs with no network.

## Test in the emulator

Needs ESP-IDF's `qemu-xtensa` tool as well (`python $IDF_PATH/tools/idf_tools.py install qemu-xtensa`). It takes about a minute and a half once built, and uses the ports 12180 and 12123 of the computer.

```sh
./test_emulator.sh
```

1. `framework_test/` runs the framework's own test, `tests/host/test_bridge.c`, on the ESP32-S3's processor, with a server and without.
2. The board runs with a made-up valve in place of the radio (`main/pretend_devices.c`). It asks for the time, reports its zone and temperature, and gets a schedule. The time comes from `emulator_time.py`, which sends wrong answers before the right one, and the status page is fetched, also after a client that says nothing. Then the board starts again on the same flash, and the value, the zone and the schedule must still be there.

What an emulator cannot show: Wi-Fi, the radio's timing, flash that wears or loses power, and real random numbers.
