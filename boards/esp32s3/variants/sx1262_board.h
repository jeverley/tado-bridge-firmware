#ifndef SX1262_BOARD_H
#define SX1262_BOARD_H

/* The board that the SX1262 is on (docs/boards/esp32s3/sx1262.md, "Hardware"): its pins, and what
 * is between the chip and the antenna. One header and one file for each, picked by the project's
 * configuration. What they share is in devices/radio/sx1262_pins.c. */

#include "sdkconfig.h"

#include <stdbool.h>

#if CONFIG_BRIDGE_BOARD_HELTEC_V4
#include "heltec_v4.h"
#elif CONFIG_BRIDGE_BOARD_XIAO_SX1262
#include "xiao_sx1262.h"
#else
#error "no board with an SX1262 is chosen"
#endif

/* In the board's file, in internal RAM. The first comes once, before the other, while the chip is
 * in reset, and leaves the receiver without the antenna. The other joins it while the chip is out
 * of reset. Neither may let a transmission out. */
void board_antenna_start(void);
void board_antenna_receives(bool on);

#endif
