#ifndef CONFIG_CHANGE_H
#define CONFIG_CHANGE_H

/* One change of the home, as the config page asks for it (docs/config-page.md "A change"): its name
 * and what it is made with, a line each. The framework says whether it is valid. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bridge.h"

/* All that can be changed. */
enum change_what {
    ZONE_NAME, /* of zone 0, the hot water */
    ZONE_MEASURING,
    ZONE_CONTROLLER,
    ZONE_NEW,
    ZONE_DONE,
    CONTROLLER_QUESTION,
    DEVICE_ZONE,
    DEVICE_OFFSET,
    DEVICE_REMOVE,
    DEVICE_CONTROLS,
    BOILER_INTERFACE,
    BOILER_WATER_MAX,
    HOT_WATER_DEVICE,
    HOT_WATER_CONTROL,
    APP_WINDOW,
    APP_REMOVE,
    SCHEDULE_SET,
    SCHEDULE_CLEAR,
    SCHEDULE_UNTIL_CHANGED,
    SCHEDULE_FOLLOW,
    TIME_ZONE,
    LISTENER_SWITCH,
    LISTENER_FORGET,
    ACCESS_NEW,
    ACCESS_REMOVE,
};
struct change_with {
    uint8_t        dev;
    bool           yes;
    int32_t        v; /* the zone, the app or the number */
    const char    *name;
    const uint8_t *week;
    size_t         week_n;
};
/* zone is a new one's number. */
enum bridge_rc config_change_do(enum change_what          what,
                                const struct change_with *w,
                                uint32_t                  now_ms,
                                uint8_t                  *zone);
/* While the board listens it runs no home, so nothing of one can be changed. */
bool config_change_is_off(enum change_what what);

#define CHANGE_TEXT_MAX 560u /* the longest, with its NUL */

struct config_result {
    const char *word;     /* "ok", or why not */
    uint8_t     zone;     /* a new one's number, else 0 */
    bool        made_key; /* the integrations' (config_access.h) */
};
/* text is taken apart. False if it is no change of ours: then nothing was done. */
bool config_change_make(char *text, uint32_t now_ms, struct config_result *out);
/* The word for the framework's answer. */
const char *config_change_word(enum bridge_rc rc);

#endif
