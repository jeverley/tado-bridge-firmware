#ifndef HOME_H
#define HOME_H

/* A made-up home behind bridge.h: the framework's own tables of zones and
 * devices (bridge/model/), with each room's sensor, target and schedule set
 * from here in place of the radio's messages. */

#include <stdbool.h>
#include <stdint.h>

/* No rooms. */
void home_reset(void);
/* One line of these; N is the zone's number, 1 to 63. False if it is none.
 *   room N name    makes it, or gives it another name
 *   gone N         removes it
 *   quiet N        its device leaves, and the room is no longer shown
 *   temp N 1950    0.01 C        humidity N 4500   0.01 %
 *   demand N 40    %             target N 2100     as if set on the device
 *   plan N 1800    its schedule's target, 0 for no schedule */
bool home_do(const char *line);

extern bool     home_refuse; /* nothing can be sent to the devices */
extern unsigned home_sent;   /* commands so far */

#endif
