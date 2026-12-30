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
    STATE_SCHEDULE, /* of a zone or the hot water: config_schedule.h */
    STATE_APPS,
    STATE_READABLE, /* what follows can only be changed (config_edit.h) */
    STATE_MANUAL,   /* a manual change of a zone or the hot water */
    STATE_APP,
    STATE_APP_WINDOW,
    STATE_LISTENER_KEY,
    STATE_KEY,
};
struct state_of {
    uint8_t  kind;     /* enum state_kind */
    uint16_t one;      /* a zone's number, 0 for the hot water, a device's slot or an app */
    bool     is_owner; /* it is for the unlocked page, not for a program with the key */
    uint32_t now_ms;
};
/* What the path after "/api/v1/" names. False if there is no such thing now. */
bool config_state_find(const char *path, struct state_of *of);
/* A device by its id, "VA0123456789" or "slot5". */
bool config_state_device_find(const char *id, uint8_t *dev);
/* The next piece into out, PAGE_PIECE_MAX bytes with its NUL. *at starts as 0. Returns its length,
 * 0 at the end. *sum goes on from the pieces before: a checksum of all but what changes by
 * itself, such as heard_s. */
#define STATE_SUM_START 2166136261u
size_t config_state_next(const struct state_of *of, unsigned *at, char *out, uint32_t *sum);
/* It goes on over n bytes more (FNV-1a). */
uint32_t config_state_sum(uint32_t sum, const char *s, size_t n);

#endif
