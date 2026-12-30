#ifndef CONFIG_STATE_H
#define CONFIG_STATE_H

/* The home as an integration reads it (docs/integration-api.md "The home"), as JSON, in pieces.
 * What the bridge does not know is left out. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum state_kind {
    STATE_BRIDGE,
    STATE_HOME, /* all below at once */
    STATE_ZONES,
    STATE_ZONE,
    STATE_DEVICES,
    STATE_DEVICE,
    STATE_HOT_WATER,
};
struct state_of {
    uint8_t kind; /* enum state_kind */
    uint8_t one;  /* a zone's number, or a device's slot */
};
/* What the path after "/api/v1/" names. False if there is no such thing now. */
bool config_state_find(const char *path, struct state_of *of);
/* The next piece into out, PAGE_PIECE_MAX bytes with its NUL. *at starts as 0. Returns its length,
 * 0 at the end. *sum goes on from the pieces before: a checksum of all but heard_s, which always
 * changes. */
#define STATE_SUM_START 2166136261u
size_t config_state_next(const struct state_of *of, unsigned *at, char *out, uint32_t *sum);
/* That of all of it as it is now. */
uint32_t config_state_sum(const struct state_of *of);

#endif
