#ifndef DEVICES_H
#define DEVICES_H

/* The radio's side of the board interface is in no_radio.c, or for the emulator
 * in pretend_devices.c. */

#include <stdint.h>

/* Called once a pass from the bridge's task. */
void devices_poll(uint32_t now_ms);

#endif
