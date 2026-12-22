#ifndef COORD_CLOCK_H
#define COORD_CLOCK_H

/* The time with no server (docs/coordinator.md "The clock"): UTC, set from
 * a time server and carried on by the uptime between its answers. Local
 * time is coord_tz.h's. Net task only.
 *
 * Hardware independent; host test tests/host/test_coord.c. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void coord_clock_reset(void);
/* False, changing nothing, for a time before this was written. */
#define COORD_CLOCK_MIN 1796083200u /* 2026-12-01 */
bool coord_clock_set(uint32_t unix_s, uint32_t now_ms);
/* False until it was set. To be called at least every 49 days, when the
 * uptime in ms wraps; the net task does each minute. */
bool coord_clock_get(uint32_t now_ms, uint32_t *unix_s);
/* It was set. */
bool coord_clock_known(void);

#endif
