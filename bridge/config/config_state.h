#ifndef CONFIG_STATE_H
#define CONFIG_STATE_H

/* The home as the API gives it (docs/integration-api.md "The requests"), as JSON, in pieces.
 * What the bridge does not know is left out. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum state_kind {
    STATE_BRIDGE,
    STATE_ZONES,
    STATE_ZONE,
    STATE_DEVICES,
    STATE_DEVICE,
    STATE_HOT_WATER,
    STATE_SCHEDULE,       /* a zone's: config_schedule.h */
    STATE_WATER_SCHEDULE, /* the hot water's */
    STATE_APPS,
};
struct state_of {
    uint8_t  kind;     /* enum state_kind */
    uint8_t  one;      /* a zone's number, or a device's slot */
    bool     is_owner; /* it is for the unlocked page, not for a program with the key */
    uint32_t now_ms;
};
/* What the path after "/api/v1/" names. False if there is no such thing now. */
bool config_state_find(const char *path, struct state_of *of);
/* The next piece into out, PAGE_PIECE_MAX bytes with its NUL. *at starts as 0. Returns its length,
 * 0 at the end. *sum goes on from the pieces before: a checksum of all but what changes by
 * itself, such as heard_s. */
#define STATE_SUM_START 2166136261u
size_t config_state_next(const struct state_of *of, unsigned *at, char *out, uint32_t *sum);
/* It goes on over n bytes more (FNV-1a). */
uint32_t config_state_sum(uint32_t sum, const char *s, size_t n);

#endif
