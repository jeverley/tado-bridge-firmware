#ifndef HOME_H
#define HOME_H

/* A made-up home behind bridge.h: the framework's own tables of zones and
 * devices (bridge/model/), with each zone's sensor, target and schedule set
 * from here in place of the radio's messages. */

#include <stdbool.h>
#include <stdint.h>

/* No zones. */
void home_reset(void);
/* The bridge starts anew, and has of its manual changes what the flash has. */
void home_restart(void);
/* One line of these. False if it is none. N is a zone's number or a device's, 1
 * to 63. A zone's own readings are of the device of the same number, which an
 * app is not shown until a line makes it a valve, a wall thermostat or a sensor.
 *   zone N name    makes it, or gives it another name
 *   gone N         removes it and its devices
 *   target N 2100  0.01 C, as if set on the device
 *   plan N 1800    its schedule's target, 0 for no schedule
 *   valve N 1      a device, new or moved, in zone 1; also wall N 1, sensor N 1
 *   loose N        in no zone         leave N   removed from the home
 *   serial N VA0123456789
 *   temp N 1950    0.01 C             humidity N 4500   0.01 %
 *   demand N 40    %                  battery N 2900    mV
 *   fault N 13     what a valve says of its motor
 *   quiet N        nothing of it for hours, while the others speak
 *   heard N        it speaks again
 *   water on       also off, as if at its device, and none for a home without hot water
 *   water seems off  as the framework has it, and on; after a start it is off until its device
 *                    has spoken
 *   water gets nothing  no command arrives, until: water gets all
 *   water says     its device says what it is on, unasked by anyone
 *   water plan 5500  its schedule's target all week, off for off, 0 for no schedule
 *   water wired 71   by OpenTherm, 1 by a relay
 *   tank N         the receiver that switches the hot water
 *   clock none     no time zone is set; clock set   it is */
bool home_do(const char *line);

extern bool     home_refuse;  /* nothing can be sent to the devices */
extern bool     home_unknown; /* a start: the bridge does not know its devices yet */
extern unsigned home_sent;    /* commands so far */

/* The schedules are the framework's own (bridge/coordinator/schedule.c). It is Wednesday noon
 * when the clock of the test is 0. */
void            home_run(uint32_t now_ms); /* in every pass, before Matter's */
extern bool     home_flash_broken;         /* no read or write of a schedule is done */
bool            home_time_get(uint8_t *day, uint16_t *minute); /* its clock */
extern unsigned home_flash_slow; /* so many passes go by before one is */
extern unsigned home_flash_jobs; /* so far */

#endif
