#ifndef BRIDGE_NETWORK_H
#define BRIDGE_NETWORK_H

/* What the firmware calls on the bridge framework (docs/bridge-framework.md).
 * What shows the home, such as HomeKit, uses bridge.h, a server's connection
 * bridge_server.h; what the board provides is board_interface.h.
 *
 * Three settings of the build:
 *   BRIDGE_COORDINATOR  1: there is no server, and the framework runs the
 *                          home; 0: it follows what a server does;
 *   BRIDGE_SEND         0: commands are refused, and the schedules only
 *                          log what they would send;
 *   BRIDGE_RECORDS      1: a local protocol has records of its own, only with
 *                          no server (bridge_records.h).
 *
 * now_ms is the uptime in ms. It may start again from 0, as 32 bits do after
 * 49.7 days, and be a little older than one the other task has given, as
 * each reads it for itself. ipv6 is a device's link-local address, coap a
 * CoAP message. */

#include "bridge.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* --- The framework's task (net on the bridge) ---------------------------------- */
/* Once, when bridge_flash_boot() has run (bridge_kvs_is_ready()) and before
 * any message. */
void bridge_boot(void);
/* Takes the devices' messages from the board, oldest first. Each is read, if
 * the model is built, and goes on to the server (bridge_server.h), or with none
 * is answered. Once a pass. With a server its connection calls it, after its
 * own report of a new device, and not while that report could not go: no
 * message of a new device then reaches the server before the report. */
void bridge_uplink_poll(uint32_t now_ms);
/* What a device pushes to its zone and to the bridge. */
void bridge_push_receive(const uint8_t ipv6[16], const uint8_t *coap, size_t len, uint32_t now_ms);
/* At least every second, once the device list can be read: before that every
 * device would look gone. */
void bridge_poll(uint32_t now_ms);
/* Logs what the last minute brought. */
void bridge_minute_log(void);
#if BRIDGE_COORDINATOR
/* The time, UTC, each time the board learns it. False, changing nothing, if
 * it cannot be right. */
bool bridge_clock_set(uint32_t unix_s, uint32_t now_ms);
/* The time carried on since; false until it was set. */
bool bridge_clock_get(uint32_t now_ms, uint32_t *unix_s);
#endif

/* --- The flash's task (radio on the bridge, or the same one) -------------------- */
/* Once, when the flash can be read, or cannot (flash_ok false: what is
 * learned is then lost at the next restart). Reads only. */
void bridge_flash_boot(bool flash_ok);
/* There is something to read or write. */
bool bridge_flash_is_due(uint32_t now_ms);
/* One job of it, at a moment when an erase may take its time. */
void bridge_flash_run(uint32_t now_ms);
/* The last step of a reset: the framework's task has dropped what was asked
 * for (bridge_kvs_reset_is_applied()), or does not answer, and this does it.
 * A local protocol's records (bridge_records.h) go in either case, with
 * everything the schedules too. The bridge restarts next. False if
 * something could not be erased. */
bool bridge_reset(bool everything, uint32_t now_ms);

#endif
