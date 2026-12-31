# The bridge on an ESP32-S3

A first step: the bridge framework (`bridge/`) runs on an ESP32-S3, so far only in Espressif's emulator. Every image has Wi-Fi and a radio, a CC1101 or an SX1262, which **only listens**, so no tado device can use it yet. Nothing here has run on a real board.

| Part | State |
| :--- | :--- |
| Zones, devices, schedules | The same files as on the IB01, unchanged |
| Storage | Works: a partition of its own, 272 KB, not encrypted (`partitions.csv`) |
| Log, random numbers, locks, memory, restart | Written. Random numbers and locks are not proven by an emulator |
| Radio | See "With a CC1101" and "With an SX1262". The CC1101's radio code is the IB01's own from `src/`, with this board's pins, clock and storage under it (`devices/radio/`). It receives in the emulator, on a pretend chip. The plan: [`docs/boards/esp32s3/esp32-radio.md`](../../docs/boards/esp32s3/esp32-radio.md) |
| Pairing | Refused, as it would have to send |
| Listener | On the config page the board can be set to listen to a home's own tado bridge instead, and to log what it hears. It sends nothing ([`docs/debug-log.md`](../../docs/debug-log.md)) |
| Network | Wi-Fi by default (`main/network_wifi.c`), with its details from a phone. It is only built so far, as the emulator has no Wi-Fi: there an Ethernet of its own takes the place (`main/network_emulator.c`) |
| The time | Works: from the time server the router names, or a public one. The IB01's own checks of each answer (`src/board/coord_sntp.c`) |
| Config page | Works: `http://<address>/`, as on the IB01. The log has the address |
| Updates | From the config page, with the old image back if the new one fails. In the emulator only so far |
| Bridge identity and network | Read from the partition `radio`, if they are there. Nothing puts them there yet, except in the emulator |
| Server | None: the framework runs the home itself |

`main/` and `devices/` provide `bridge/include/board_interface.h`, and one task calls all of the framework (`main/main.c`). `BRIDGE_SEND` is 0, as on the IB01.

The network keeps to the first core, and the second is for the radio. What Wi-Fi does to the timing of the answers to devices has to be measured.

Without a network the bridge goes on running its devices, and it keeps the time once it has it.

## Build

Needs [ESP-IDF](https://github.com/espressif/esp-idf) v5.5.7 for the target `esp32s3`, with its environment loaded. Version 6 has another mbedTLS than this repository's code is written for.

Work in `boards/esp32s3`. There are two images, one for each radio, and both have Wi-Fi: "With a CC1101" and "With an SX1262" have the commands. A plain `idf.py build` makes the CC1101's for a board without PSRAM.

### Wi-Fi

1. With no Wi-Fi details the board opens a network of its own, `bridge-setup`. The log over USB (`idf.py -B build/<folder> monitor`) has its password, which is made up at the first start and stays. Heltec's V4 has it on its screen. Write it down if the board goes somewhere else.
2. Join it with a phone and open `http://192.168.4.1/`. Choose your Wi-Fi, which has to be a 2.4 GHz one, and give its password.
3. The board restarts and joins it. Your router lists it as `bridge`, with its address.

- **To change it:** hold the board's button for 5 s and let go. It opens its own network again, for 10 minutes. It never does so by itself once it has details, also when the Wi-Fi is lost.
- **The details are not encrypted** in the board's flash. Erase it before you give the board away (`idf.py erase-flash`), which also removes the bridge's rooms and the listener's key.
- **They can be built in** with `idf.py menuconfig`, "Bridge". The password is then in `sdkconfig`, which git ignores, and in the image in `build/`. Share neither. What a phone gave goes first.

### The first flash

**Name the folder in every command.** A bare `idf.py flash` builds and flashes the CC1101's image, whose pins are wrong for the SX1262 boards. `PORT` is the board's USB port, such as `/dev/ttyACM0` or `COM5`.

1. Build in a new folder, so that the version in the log is the commit you built.
2. Remove any battery and attach the antenna. On the V4, the 868 MHz one goes on the socket at the end away from USB.
3. **Hold the boot button (PRG on the V4) while you plug in USB,** and let go after 2 s. The program that the board was sold with then does not start. On a LoRa board it may send, so this matters near a home with tado **[I]**.
4. Erase what is on it, then flash:

```sh
idf.py -B build/heltec_v4 -p PORT erase-flash
idf.py -B build/heltec_v4 -p PORT flash monitor
```

If nothing starts, press reset (RST on the V4).

**Or in place of step 4, from a browser,** with [Espressif's web flasher](https://espressif.github.io/esptool-js/) in Chrome or Edge on a computer. It needs one file for the whole flash, made in the build's folder:

```sh
(cd build/heltec_v4 && python -m esptool --chip esp32s3 merge_bin -o full.bin @flash_args)
```

Connect, set the address to `0x0`, choose `full.bin`, leave the flash settings on "keep", tick "Erase all" and select Program. That file is for the first flash only: later it would put back the first of the two places for an image and clear the settings, also without "Erase all". The config page takes the `.update` file and not this one.

**The V4's log should have:**

| Line | Meaning |
| :--- | :--- |
| `heltec_v4 runs from ota_0` | The right image |
| `amplifier KCT8103L, version 4.3` | On a 4.3. If it names the GC1109 there, stop |
| `frequency set to 36452d.., reads back ...` | 868.32 MHz. Note the second number |
| `receives on channel 26, and has no way to send` | It listens |
| `screen: answers, power pin low` or `high` | Note which |

- **Unplug it at once** if the log says `in mode 6, sending`, if anything gets hot, or if tado devices lose their connection.
- **If it restarts for ever or crashes,** hold the boot button, press and release reset, let go, and flash again. That loader is in the chip's ROM, so no image can remove it.
- **Leave the network key for another day.** To learn it, a device has to pair again, and it is not known whether that keeps its settings ([`docs/debug-log.md`](../../docs/debug-log.md)).
- **Before you share the log over USB,** remove the set-up password and the name of your Wi-Fi.

### Updates

The first image goes on over USB ("The first flash"). After that each build also makes `bridge-<board>.update` in its folder, which the config page takes under Bridge, Firmware update ([`docs/coordinator.md`](../../docs/coordinator.md#on-the-esp32-s3)). A file for another board is refused. A Wi-Fi password that you built in is in that file too. If the details are only built in, build them into the next image as well: without them it has no network, and the old image is back after 10 minutes.

Until the new image is kept, about a minute, any restart brings the old one back. Turning the monitoring on or off and the Wi-Fi setup are restarts too. The page says when it is over.

### With a CC1101

The parts and the wiring are in [`docs/boards/esp32s3/esp32-radio.md`](../../docs/boards/esp32s3/esp32-radio.md#parts-and-wiring). Any ESP32-S3 with 8 MB of flash will do. The files to name depend on its PSRAM, by the letters in the board's name:

| Board | Files after `sdkconfig.defaults` |
| :--- | :--- |
| "R8", such as N16R8 | `sdkconfig.cc1101;sdkconfig.psram;sdkconfig.octal_psram` |
| "R2", such as N8R2 | `sdkconfig.cc1101;sdkconfig.psram` |
| No "R", such as N8 | `sdkconfig.cc1101` |

```sh
idf.py -B build/cc1101 -DSDKCONFIG=build/cc1101.sdkconfig \
    "-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.cc1101;sdkconfig.psram;sdkconfig.octal_psram" build
```

Delete `build/cc1101` and `build/cc1101.sdkconfig` before you change the files. **Without PSRAM** the listener's log is 32 KB instead of up to 4 MB, so keep the page open, and a frame can be lost while the board saves something. It is for listening only: an image that may send does not build without PSRAM.

**With the wrong files** the board restarts for ever with "Failed to init external RAM!" in its log: an image with PSRAM on a board without it, or for the other type. Flash the right image over USB. When in doubt take the one without PSRAM, which should run on all of these boards **[I]**.

It receives on its network's channel, or without one on 26, a new network's. As a listener it receives on 26, tado's own (`BRIDGE_LISTEN_CHANNEL`).

### With an SX1262

For two boards ([`docs/boards/esp32s3/sx1262.md`](../../docs/boards/esp32s3/sx1262.md#hardware)): Heltec's WiFi LoRa 32 V4, version 4.2 or 4.3, and Seeed's XIAO ESP32S3 & Wio-SX1262 kit, which nobody here has. **Attach the antenna before power.** **It is the listener alone,** on tado's channel 26, and cannot send. It has not run on a real board or in the emulator, only the driver on a simulated chip (`tests/host/test_listen_sx1262.c`). Update the submodules first, as Semtech's driver is one.

```sh
# Heltec's V4
idf.py -B build/heltec_v4 -DSDKCONFIG=build/heltec_v4.sdkconfig \
    "-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.heltec_v4;sdkconfig.psram" build
# Seeed's XIAO kit
idf.py -B build/xiao_sx1262 -DSDKCONFIG=build/xiao_sx1262.sdkconfig \
    "-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.xiao_sx1262;sdkconfig.psram;sdkconfig.octal_psram" build
```

Delete that folder and its `.sdkconfig` first if they are from an older version, as the old settings would win. The log names the board that the image is for (`board: this image is for ...`).

It listens from the first start. Turned off on the page, the radio is held in reset.

| | Heltec's V4 | XIAO |
| :--- | :--- | :--- |
| The page's button | Marked PRG (GPIO0) | The kit's own (GPIO21) |
| Its light | The board's LED (GPIO35) | GPIO48 |
| Screen | Yes | None |

The V4's screen has the set-up's password, the board's address and what it hears, for a minute after a start or a press of PRG ([`docs/config-page.md`](../../docs/config-page.md#the-screen)).

## Test in the emulator

Needs ESP-IDF's `qemu-xtensa` tool as well (`python $IDF_PATH/tools/idf_tools.py install qemu-xtensa`). It takes about a minute once built, as the time in which the board only waits is skipped, and uses the ports 12180 to 12184 and 12123 of the computer.

```sh
./test_emulator.sh
```

1. `framework_test/` runs the framework's own test, `tests/host/test_bridge.c`, on the ESP32-S3's processor, with a server and without.
2. The board runs with a made-up valve in place of the radio (`devices/pretend_devices.c`). It asks for the time, reports its zone and temperature, and gets a schedule. The time comes from `emulator_time.py`, which sends wrong answers before the right one, and the config page is fetched, also after a client that says nothing. Then the board starts again on the same flash, and the value, the zone and the schedule must still be there.
3. The radio code runs on the chip of the host tests (`devices/radio/pretend_chip.c`), with an identity and a network made up for it. Frames arrive: two good ones, one of them twice, one spoilt, one for another bridge, one with a wrong key, and ten that wake a device. Each must be counted as what it is, the framework must know the valve, and nothing may be sent. Before that, it asks for Wi-Fi details, on the emulator's Ethernet, and keeps them.
4. The board is updated as the config page does it (`emulator_update.py`). Files that are no image, for another board, with a gap or damaged are refused. A new image whose power goes, or that finds no network for 10 minutes, gives way to the old one, and one with its network is kept. A board that listens is updated as well.
5. The board listens to a made-up network (`devices/radio/pretend_network.c`). It learns the key from a pairing, shows the messages on the page, still has the key after a restart, and is then turned off.

What an emulator cannot show: Wi-Fi, the radio's timing, flash that wears or loses power, and real random numbers.
