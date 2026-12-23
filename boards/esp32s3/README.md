# The bridge on an ESP32-S3

A first step: the bridge framework (`bridge/`) runs on an ESP32-S3, so far only in Espressif's emulator. There is **no radio yet**, so it cannot reach a tado device, and there is no network. Nothing here has run on a real board.

| Part | State |
| :--- | :--- |
| Zones, devices, schedules, status page text | The same files as on the IB01, unchanged |
| Storage | Works: a partition of its own, 144 KB, not encrypted (`partitions.csv`) |
| Log, random numbers, locks, memory, restart | Written. Random numbers and locks are not proven by an emulator |
| Radio and devices | None. `main/no_radio.c` is what a driver replaces |
| Pairing | Ends with "no radio" (`main/no_pairing.c`) |
| Network, the time, serving the status page | None |
| Updates | Refused. The partitions have room for two images |
| Bridge identity | None |
| Server | None: the framework runs the home itself |

`main/` provides `bridge/include/board_interface.h`, and one task calls all of the framework (`main/main.c`). `BRIDGE_SEND` is 0, as on the IB01.

The likely hardware is an ESP32-S3 with 8 MB of flash, a CC1101 module for 868 MHz and a W5500 for Ethernet. None of it is tried.

## Build

Needs [ESP-IDF](https://github.com/espressif/esp-idf) v5.5.7 for the target `esp32s3`, with its environment loaded. Version 6 has another mbedTLS than this repository's code is written for.

```sh
cd boards/esp32s3
idf.py build
```

## Test in the emulator

Needs ESP-IDF's `qemu-xtensa` tool as well (`python $IDF_PATH/tools/idf_tools.py install qemu-xtensa`). It takes about a minute once built.

```sh
./test_emulator.sh
```

1. `framework_test/` runs the framework's own test, `tests/host/test_bridge.c`, on the ESP32-S3's processor, with a server and without.
2. The board runs with a made-up valve in place of the radio (`main/pretend_devices.c`). It asks for the time, reports its zone and temperature, and gets a schedule. Then the board starts again on the same flash, and the value, the zone and the schedule must still be there.

What an emulator cannot show: the radio's timing, flash that wears or loses power, and real random numbers.
