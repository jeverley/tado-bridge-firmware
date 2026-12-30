#include "config/config_status.h"

#include "bridge.h"
#include "bridge_listener.h"
#include "bridge_manage.h"
#include "config_page.h"

#include <stdio.h>

/* Whether the bridge can run the zones' schedules. */
static const char *schedules(void) {
    char rule[BRIDGE_TIME_ZONE_MAX];
    return bridge_schedule_count_get() == 0          ? "none"
           : bridge_time_zone_get(rule) != BRIDGE_OK ? "no_time_zone"
           : !bridge_time_is_known()                 ? "no_time"
                                                     : "running";
}

/* Something is missing that the owner can give, or that it has yet to report. */
static bool is_incomplete(uint8_t dev) {
    const struct bridge_device *d     = bridge_device_get(dev);
    uint8_t                     needs = 0;
    (void)bridge_device_needs_get(dev, &needs);
    return needs != 0 || (d->kind != BRIDGE_KIND_RECEIVER && bridge_zone_get(d->zone) == NULL);
}

size_t config_status_text(char *out) {
    struct bridge_info            info;
    unsigned                      devices = 0, incomplete = 0, due = 0;
    const struct bridge_listener *listener = bridge_listener_get();
    bridge_info_get(&info);
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        if (bridge_device_is_present(i)) {
            devices++;
            incomplete += is_incomplete(i);
            due += bridge_device_is_due(i);
        }
    }
    const int n = snprintf(out,
                           PAGE_PIECE_MAX,
                           "{\"firmware\":\"%.*s\",\"up_s\":%lu,\"devices\":%u,\"incomplete\":%u,"
                           "\"due\":%u,\"schedules\":\"%s\",\"saved\":%s%s%s%s}\n",
                           (int)sizeof info.build,
                           info.build,
                           (unsigned long)info.up_s,
                           devices,
                           incomplete,
                           due,
                           schedules(),
                           bridge_is_saved() ? "true" : "false",
                           info.takes_updates ? ",\"updates\":true" : "",
                           info.on_trial ? ",\"trial\":true" : "",
                           listener == NULL    ? ""
                           : listener->is_on() ? ",\"listening\":true"
                                               : ",\"listening\":false");
    return (size_t)n;
}

size_t config_listener_text(char *out) {
    static const char *const KEYS[] = {
        [BRIDGE_LISTENER_KEY_NONE]    = "none",
        [BRIDGE_LISTENER_KEY_WRAPPED] = "wrapped",
        [BRIDGE_LISTENER_KEY_FOUND]   = "found",
        [BRIDGE_LISTENER_KEY_IN_USE]  = "in_use",
    };
    struct bridge_listener_status s;
    bridge_listener_get()->status_get(&s);
    int n = snprintf(out,
                     PAGE_PIECE_MAX,
                     "{\"key\":\"%s\",\"receiving\":%s,\"messages\":%lu,\"repeats\":%lu,"
                     "\"damaged\":%lu,\"foreign\":%lu,\"incomplete\":%lu,\"lost\":%lu",
                     KEYS[s.key],
                     s.is_receiving ? "true" : "false",
                     (unsigned long)s.messages,
                     (unsigned long)s.repeats,
                     (unsigned long)s.damaged,
                     (unsigned long)s.foreign,
                     (unsigned long)s.incomplete,
                     (unsigned long)s.lost);
    if (s.has_heard) {
        n += snprintf(
            out + n, PAGE_PIECE_MAX - (size_t)n, ",\"heard_s\":%lu", (unsigned long)s.heard_s);
    }
    n += snprintf(out + n, PAGE_PIECE_MAX - (size_t)n, "}\n");
    return (size_t)n;
}
