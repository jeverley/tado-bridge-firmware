#ifndef HOME_H
#define HOME_H

/* A made-up home behind bridge.h: the framework's own tables of zones and
 * devices (bridge/model/), with each room's sensor, target and schedule set
 * from here in place of the radio's messages. */

#include <stdbool.h>
#include <stdint.h>

/* No rooms. */
void home_reset(void);
/* One line of these. False if it is none. N is a room's number or a device's, 1
 * to 63. A room's own readings are of the device of the same number, which an
 * app is not shown until a line makes it a valve, a wall thermostat or a sensor.
 *   room N name    makes it, or gives it another name
 *   gone N         removes it and its devices
 *   target N 2100  0.01 C, as if set on the device
 *   plan N 1800    its schedule's target, 0 for no schedule
 *   valve N 1      a device, new or moved, in room 1; also wall N 1, sensor N 1
 *   loose N        in no room         leave N   removed from the home
 *   serial N VA0123456789
 *   temp N 1950    0.01 C             humidity N 4500   0.01 %
 *   demand N 40    %                  battery N 2900    mV
 *   fault N 13     what a valve says of its motor
 *   quiet N        nothing of it for hours, while the others speak
 *   heard N        it speaks again
 *   water on       also off, and none for a home without hot water
 *   tank N         the receiver that switches the hot water */
bool home_do(const char *line);

extern bool     home_refuse;  /* nothing can be sent to the devices */
extern bool     home_unknown; /* a start: the bridge does not know its devices yet */
extern unsigned home_sent;    /* commands so far */

#endif
