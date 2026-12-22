/* How the home is set up (framework/include/local.h "Configure"): the coordinator's
 * calls with no server, and beside one the answer that it is not done here. */
#include "local.h"

#if LOCAL_CONFIGURABLE

#include "coordinator/schedule.h"
#include "coordinator/time_zone.h"
#include "coordinator/utc_clock.h"
#include "coordinator/zone_config.h"

_Static_assert(LOCAL_TIME_ZONE_MAX == TIME_ZONE_MAX, "a rule fits");

static enum local_rc schedule_rc(enum schedule_rc rc) {
    switch (rc) {
        case SCHEDULE_OK:
            return LOCAL_OK;
        case SCHEDULE_NO_ZONE:
            return LOCAL_NO_ZONE;
        case SCHEDULE_NO_SCHEDULE:
            return LOCAL_NO_SCHEDULE;
        case SCHEDULE_INVALID:
            return LOCAL_INVALID;
        case SCHEDULE_NO_TIME_ZONE:
            return LOCAL_NO_TIME_ZONE;
        case SCHEDULE_BUSY:
        case SCHEDULE_NOT_SENT: /* a resume's alone, which is not called here */
            return LOCAL_BUSY;
        case SCHEDULE_NOT_KEPT:
            break;
    }
    return LOCAL_NOT_KEPT;
}

static enum local_rc zones_rc(enum zone_config_rc rc) {
    switch (rc) {
        case ZONE_CONFIG_OK:
            return LOCAL_OK;
        case ZONE_CONFIG_NO_ZONE:
            return LOCAL_NO_ZONE;
        case ZONE_CONFIG_NO_DEVICE:
            return LOCAL_NO_DEVICE;
        case ZONE_CONFIG_NOT_IN_ZONE:
            return LOCAL_NOT_IN_ZONE;
        case ZONE_CONFIG_FULL:
            return LOCAL_FULL;
        case ZONE_CONFIG_HAS_DEVICES:
            return LOCAL_HAS_DEVICES;
        case ZONE_CONFIG_WALL:
            return LOCAL_WALL;
        case ZONE_CONFIG_UNKNOWN_KIND:
            return LOCAL_UNKNOWN_KIND;
        case ZONE_CONFIG_NOT_LEARNED:
            return LOCAL_NOT_LEARNED;
        case ZONE_CONFIG_NAME:
        case ZONE_CONFIG_OFFSET:
            break;
    }
    return LOCAL_INVALID;
}

enum local_rc local_schedule_set(uint8_t zone, const uint8_t *schedule, size_t n) {
    return schedule_rc(schedule_set(zone, schedule, n));
}
enum local_rc local_schedule_get(uint8_t zone, uint8_t out[LOCAL_SCHEDULE_MAX], size_t *n) {
    return schedule_rc(schedule_get(zone, out, n));
}
enum local_rc local_schedule_clear(uint8_t zone) {
    return schedule_rc(schedule_clear(zone));
}
enum local_rc local_schedule_until_changed_set(uint8_t zone, bool on) {
    return schedule_rc(schedule_until_changed_set(zone, on));
}
enum local_rc local_schedule_until_changed_get(uint8_t zone, bool *on) {
    return schedule_rc(schedule_until_changed_get(zone, on));
}
bool local_schedule_changes_take(uint8_t zone) {
    return schedule_changes_take(zone);
}
unsigned local_schedule_count_get(void) {
    return schedule_counts().schedules;
}

enum local_rc local_time_zone_set(const char *rule, uint32_t now_ms) {
    return schedule_rc(schedule_time_zone_set(rule, now_ms));
}
enum local_rc local_time_zone_get(char out[LOCAL_TIME_ZONE_MAX]) {
    return schedule_rc(schedule_time_zone_get(out));
}
bool local_time_zone_changes_take(void) {
    return schedule_time_zone_changes_take();
}
bool local_time_is_known(void) {
    return utc_clock_is_known();
}

enum local_rc local_zones_check(void) {
    return zones_rc(zone_config_check());
}
enum local_rc local_zone_create(const char *name, uint8_t *zone) {
    return zones_rc(zone_config_create(name, zone));
}
enum local_rc local_zone_name_set(uint8_t zone, const char *name) {
    return zones_rc(zone_config_name_set(zone, name));
}
enum local_rc local_zone_delete(uint8_t zone) {
    return zones_rc(zone_config_delete(zone));
}
enum local_rc local_device_zone_set(uint8_t dev, uint8_t zone) {
    return zones_rc(zone_config_device_set(dev, zone));
}
enum local_rc local_zone_measuring_set(uint8_t zone, uint8_t dev) {
    return zones_rc(zone_config_measuring_set(zone, dev));
}
enum local_rc local_device_offset_set(uint8_t dev, int16_t c100) {
    return zones_rc(zone_config_offset_set(dev, c100));
}

#else /* a server decides */

enum local_rc local_schedule_set(uint8_t zone, const uint8_t *schedule, size_t n) {
    (void)zone;
    (void)schedule;
    (void)n;
    return LOCAL_NOT_HERE;
}
enum local_rc local_schedule_get(uint8_t zone, uint8_t out[LOCAL_SCHEDULE_MAX], size_t *n) {
    (void)zone;
    (void)out;
    *n = 0;
    return LOCAL_NOT_KNOWN;
}
enum local_rc local_schedule_clear(uint8_t zone) {
    (void)zone;
    return LOCAL_NOT_HERE;
}
enum local_rc local_schedule_until_changed_set(uint8_t zone, bool on) {
    (void)zone;
    (void)on;
    return LOCAL_NOT_HERE;
}
enum local_rc local_schedule_until_changed_get(uint8_t zone, bool *on) {
    (void)zone;
    *on = false;
    return LOCAL_NOT_KNOWN;
}
bool local_schedule_changes_take(uint8_t zone) {
    (void)zone;
    return false;
}
unsigned local_schedule_count_get(void) {
    return 0;
}

enum local_rc local_time_zone_set(const char *rule, uint32_t now_ms) {
    (void)rule;
    (void)now_ms;
    return LOCAL_NOT_HERE;
}
enum local_rc local_time_zone_get(char out[LOCAL_TIME_ZONE_MAX]) {
    out[0] = '\0';
    return LOCAL_NOT_KNOWN;
}
bool local_time_zone_changes_take(void) {
    return false;
}
bool local_time_is_known(void) {
    return false;
}

enum local_rc local_zones_check(void) {
    return LOCAL_NOT_HERE;
}
enum local_rc local_zone_create(const char *name, uint8_t *zone) {
    (void)name;
    (void)zone;
    return LOCAL_NOT_HERE;
}
enum local_rc local_zone_name_set(uint8_t zone, const char *name) {
    (void)zone;
    (void)name;
    return LOCAL_NOT_HERE;
}
enum local_rc local_zone_delete(uint8_t zone) {
    (void)zone;
    return LOCAL_NOT_HERE;
}
enum local_rc local_device_zone_set(uint8_t dev, uint8_t zone) {
    (void)dev;
    (void)zone;
    return LOCAL_NOT_HERE;
}
enum local_rc local_zone_measuring_set(uint8_t zone, uint8_t dev) {
    (void)zone;
    (void)dev;
    return LOCAL_NOT_HERE;
}
enum local_rc local_device_offset_set(uint8_t dev, int16_t c100) {
    (void)dev;
    (void)c100;
    return LOCAL_NOT_HERE;
}

#endif
