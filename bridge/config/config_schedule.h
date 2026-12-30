#ifndef CONFIG_SCHEDULE_H
#define CONFIG_SCHEDULE_H

/* A week as the API gives it, in pieces of PAGE_PIECE_MAX bytes with their NUL. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* docs/integration-api.md "A week". ends: a manual change, BRIDGE_ENDS_. */
size_t config_week_next(
    unsigned *at, uint8_t zone, const uint8_t *week, size_t n, uint32_t ends, char *out);
/* As JSON has it: a word in quotes, or the duration's seconds. */
#define CONFIG_ENDS_MAX 13u
const char *config_ends_get(uint32_t ends, char out[CONFIG_ENDS_MAX]);

#endif
