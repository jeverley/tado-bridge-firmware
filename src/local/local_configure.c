/* How the home is set up (src/local/local.h "Configure"): beside a
 * server, the answer that it is not done here. */
#include "local/local.h"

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
