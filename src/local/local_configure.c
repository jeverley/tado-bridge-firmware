/* How the home is set up (src/local/local.h "Configure"): the coordinator's
 * calls with no server, and beside one the answer that it is not done here. */
#include "local/local.h"

#if LOCAL_CONFIGURABLE

#include "local/coordinator/coord_clock.h"
#include "local/coordinator/coord_schedule.h"
#include "local/coordinator/coord_tz.h"
#include "local/coordinator/coord_zones.h"

_Static_assert(LOCAL_TIME_ZONE_MAX == COORD_TZ_MAX, "a rule fits");

static enum local_rc schedule_rc(enum coord_schedule_rc rc) {
    switch (rc) {
        case COORD_SCHEDULE_OK:
            return LOCAL_OK;
        case COORD_SCHEDULE_NO_ZONE:
            return LOCAL_NO_ZONE;
        case COORD_SCHEDULE_NO_SCHEDULE:
            return LOCAL_NO_SCHEDULE;
        case COORD_SCHEDULE_INVALID:
            return LOCAL_INVALID;
        case COORD_SCHEDULE_NO_TIME_ZONE:
            return LOCAL_NO_TIME_ZONE;
        case COORD_SCHEDULE_BUSY:
        case COORD_SCHEDULE_NOT_SENT: /* a resume's alone, which is not called here */
            return LOCAL_BUSY;
        case COORD_SCHEDULE_NOT_KEPT:
            break;
    }
    return LOCAL_NOT_KEPT;
}

static enum local_rc zones_rc(enum coord_zones_rc rc) {
    switch (rc) {
        case COORD_ZONES_OK:
            return LOCAL_OK;
        case COORD_ZONES_NO_ZONE:
            return LOCAL_NO_ZONE;
        case COORD_ZONES_NO_DEVICE:
            return LOCAL_NO_DEVICE;
        case COORD_ZONES_NOT_IN_ZONE:
            return LOCAL_NOT_IN_ZONE;
        case COORD_ZONES_FULL:
            return LOCAL_FULL;
        case COORD_ZONES_HAS_DEVICES:
            return LOCAL_HAS_DEVICES;
        case COORD_ZONES_WALL:
            return LOCAL_WALL;
        case COORD_ZONES_UNKNOWN_KIND:
            return LOCAL_UNKNOWN_KIND;
        case COORD_ZONES_NOT_LEARNED:
            return LOCAL_NOT_LEARNED;
        case COORD_ZONES_NAME:
        case COORD_ZONES_OFFSET:
            break;
    }
    return LOCAL_INVALID;
}

enum local_rc local_schedule_set(uint8_t zone, const uint8_t *schedule, size_t n) {
    return schedule_rc(coord_schedule_set(zone, schedule, n));
}
enum local_rc local_schedule_get(uint8_t zone, uint8_t out[LOCAL_SCHEDULE_MAX], size_t *n) {
    return schedule_rc(coord_schedule_get(zone, out, n));
}
enum local_rc local_schedule_clear(uint8_t zone) {
    return schedule_rc(coord_schedule_clear(zone));
}
enum local_rc local_schedule_until_changed_set(uint8_t zone, bool on) {
    return schedule_rc(coord_schedule_until_changed(zone, on));
}
enum local_rc local_schedule_until_changed_get(uint8_t zone, bool *on) {
    return schedule_rc(coord_schedule_until_changed_get(zone, on));
}
bool local_schedule_take(uint8_t zone) {
    return coord_schedule_take(zone);
}
unsigned local_schedule_count(void) {
    return coord_schedule_counts().schedules;
}

enum local_rc local_time_zone_set(const char *rule, uint32_t now_ms) {
    return schedule_rc(coord_schedule_time_zone(rule, now_ms));
}
enum local_rc local_time_zone_get(char out[LOCAL_TIME_ZONE_MAX]) {
    return schedule_rc(coord_schedule_time_zone_get(out));
}
bool local_time_zone_take(void) {
    return coord_schedule_time_zone_take();
}
bool local_time_known(void) {
    return coord_clock_known();
}

enum local_rc local_zones_ready(void) {
    return zones_rc(coord_zones_ready());
}
enum local_rc local_zone_create(const char *name, uint8_t *zone) {
    return zones_rc(coord_zones_create(name, zone));
}
enum local_rc local_zone_rename(uint8_t zone, const char *name) {
    return zones_rc(coord_zones_rename(zone, name));
}
enum local_rc local_zone_delete(uint8_t zone) {
    return zones_rc(coord_zones_delete(zone));
}
enum local_rc local_zone_assign(uint8_t dev, uint8_t zone) {
    return zones_rc(coord_zones_assign(dev, zone));
}
enum local_rc local_zone_measuring(uint8_t zone, uint8_t dev) {
    return zones_rc(coord_zones_measuring(zone, dev));
}
enum local_rc local_device_offset(uint8_t dev, int16_t c100) {
    return zones_rc(coord_zones_offset(dev, c100));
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
bool local_schedule_take(uint8_t zone) {
    (void)zone;
    return false;
}
unsigned local_schedule_count(void) {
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
bool local_time_zone_take(void) {
    return false;
}
bool local_time_known(void) {
    return false;
}

enum local_rc local_zones_ready(void) {
    return LOCAL_NOT_HERE;
}
enum local_rc local_zone_create(const char *name, uint8_t *zone) {
    (void)name;
    (void)zone;
    return LOCAL_NOT_HERE;
}
enum local_rc local_zone_rename(uint8_t zone, const char *name) {
    (void)zone;
    (void)name;
    return LOCAL_NOT_HERE;
}
enum local_rc local_zone_delete(uint8_t zone) {
    (void)zone;
    return LOCAL_NOT_HERE;
}
enum local_rc local_zone_assign(uint8_t dev, uint8_t zone) {
    (void)dev;
    (void)zone;
    return LOCAL_NOT_HERE;
}
enum local_rc local_zone_measuring(uint8_t zone, uint8_t dev) {
    (void)zone;
    (void)dev;
    return LOCAL_NOT_HERE;
}
enum local_rc local_device_offset(uint8_t dev, int16_t c100) {
    (void)dev;
    (void)c100;
    return LOCAL_NOT_HERE;
}

#endif
