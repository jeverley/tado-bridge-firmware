/* Host stand-in for the board's radio_pins.h (src/board/radio_pins.h): the pin
 * read of src/radio_csl.c, which the test program defines. */
#ifndef RADIO_PINS_H
#define RADIO_PINS_H

#include <stdbool.h>

bool radio_gdo0_is_high(void);

#endif
