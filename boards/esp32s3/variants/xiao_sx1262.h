#ifndef XIAO_SX1262_H
#define XIAO_SX1262_H

/* Seeed's XIAO ESP32S3 with the Wio-SX1262. */

/* Settings of another board, left in the build's folder. */
#ifdef CONFIG_SPIRAM_MODE_QUAD
#error "the XIAO has octal PSRAM: build in a new folder, with sdkconfig.octal_psram"
#endif

#define BOARD_NAME "XIAO with the Wio-SX1262"

#define BOARD_CS    41
#define BOARD_MOSI  9
#define BOARD_SCK   7
#define BOARD_MISO  8
#define BOARD_RESET 42
#define BOARD_BUSY  40
#define BOARD_DIO1  39

#define BOARD_STRONG_DBM (-70) /* from here on frames should be without errors */

#endif
