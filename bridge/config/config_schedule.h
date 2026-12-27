#ifndef CONFIG_SCHEDULE_H
#define CONFIG_SCHEDULE_H

/* The schedules as the config page shows them (docs/schedule-page.md "The requests"), as JSON, in
 * pieces of PAGE_PIECE_MAX bytes with their NUL. */

#include <stddef.h>
#include <stdint.h>

/* The time zone, and how it stands with each room and the hot water. As config_home_next(). */
size_t config_schedules_next(unsigned *at, uint32_t now_ms, char *out);

/* A room's week, 0 for the hot water, into week (BRIDGE_SCHEDULE_MAX bytes). Returns "ok" or why
 * not: "busy" while it comes from the flash. */
const char *config_schedule_read(uint8_t room, uint8_t *week, size_t *n);
/* The same as text. */
size_t config_schedule_next(unsigned *at, const uint8_t *week, size_t n, char *out);

#endif
