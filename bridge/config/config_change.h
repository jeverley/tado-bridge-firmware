#ifndef CONFIG_CHANGE_H
#define CONFIG_CHANGE_H

/* One change of the home, as the API asks for it (docs/integration-api.md "Step 3: changes"). The
 * framework says whether it is valid. */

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
    SCHEDULE_ENDS,
    MANUAL_SET,
    MANUAL_END,
    TIME_ZONE,
    LISTENER_SWITCH,
    LISTENER_FORGET,
    ACCESS_NEW,
    ACCESS_REMOVE,
};
struct change_with {
    uint8_t        dev;
    bool           yes;
    bool           has_target;
    uint32_t       ends; /* a manual change, BRIDGE_ENDS_ */
    int32_t        v;    /* the zone, the app or the number */
    int32_t        target;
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

/* The word for the framework's answer. */
const char *config_change_word(enum bridge_rc rc);

#endif
