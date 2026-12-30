#ifndef HELTEC_V4_H
#define HELTEC_V4_H

/* Heltec's WiFi LoRa 32 V4, version 4.2 or 4.3. */

/* Settings of another board, left in the build's folder. */
#ifdef CONFIG_SPIRAM_MODE_OCT
#error "Heltec's V4 has quad PSRAM: build in a new folder, without sdkconfig.octal_psram"
#endif

#define BOARD_NAME "Heltec's V4"

#define BOARD_CS    8
#define BOARD_MOSI  10
#define BOARD_SCK   9
#define BOARD_MISO  11
#define BOARD_RESET 12
#define BOARD_BUSY  13
#define BOARD_DIO1  14

/* From here on frames should be without errors. About -70 at the antenna, as the amplifier adds
 * about 20. */
#define BOARD_STRONG_DBM (-50)

/* Its screen (main/screen.c), whose power is on while the pin is low. */
#define BOARD_SCREEN_POWER 36
#define BOARD_SCREEN_RESET 21
#define BOARD_SCREEN_SDA   17
#define BOARD_SCREEN_SCL   18

#endif
