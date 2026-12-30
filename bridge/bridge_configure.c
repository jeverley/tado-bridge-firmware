/* How the home is set up (bridge/include/bridge.h "Configure"): the coordinator's
 * calls with no server, and beside one the answer that it is not done here. */
#include "bridge.h"

#if BRIDGE_CONFIGURABLE

#include "board_interface.h"

#include "coordinator/manual.h"
#include "coordinator/schedule.h"
#include "coordinator/time_zone.h"
#include "coordinator/utc_clock.h"
#include "coordinator/zone_config.h"
#include "model/device_slot.h"

_Static_assert(BRIDGE_TIME_ZONE_MAX == TIME_ZONE_MAX, "a rule fits");

static enum bridge_rc schedule_rc(enum schedule_rc rc) {
    switch (rc) {
        case SCHEDULE_OK:
            return BRIDGE_OK;
        case SCHEDULE_NO_ZONE:
            return BRIDGE_NO_ZONE;
        case SCHEDULE_NO_SCHEDULE:
            return BRIDGE_NO_SCHEDULE;
        case SCHEDULE_INVALID:
            return BRIDGE_INVALID;
        case SCHEDULE_NO_TIME_ZONE:
            return BRIDGE_NO_TIME_ZONE;
        case SCHEDULE_BUSY:
        case SCHEDULE_NOT_SENT: /* a resume's alone, which is not called here */
            return BRIDGE_BUSY;
        case SCHEDULE_NOT_KEPT:
            break;
    }
    return BRIDGE_NOT_KEPT;
}

static enum bridge_rc zones_rc(enum zone_config_rc rc) {
    switch (rc) {
        case ZONE_CONFIG_OK:
            return BRIDGE_OK;
        case ZONE_CONFIG_NO_ZONE:
            return BRIDGE_NO_ZONE;
        case ZONE_CONFIG_NO_DEVICE:
            return BRIDGE_NO_DEVICE;
        case ZONE_CONFIG_NOT_IN_ZONE:
            return BRIDGE_NOT_IN_ZONE;
        case ZONE_CONFIG_FULL:
            return BRIDGE_FULL;
        case ZONE_CONFIG_HAS_DEVICES:
            return BRIDGE_HAS_DEVICES;
        case ZONE_CONFIG_CONTROLLERS_FULL:
            return BRIDGE_CONTROLLERS_FULL;
        case ZONE_CONFIG_HAS_THERMOSTAT:
            return BRIDGE_HAS_THERMOSTAT;
        case ZONE_CONFIG_NEEDS_ZONE:
            return BRIDGE_NEEDS_ZONE;
        case ZONE_CONFIG_UNKNOWN_KIND:
            return BRIDGE_UNKNOWN_KIND;
        case ZONE_CONFIG_NO_NETWORK:
            return BRIDGE_NO_NETWORK;
        case ZONE_CONFIG_NOT_FOR_ZONE:
            return BRIDGE_NOT_FOR_ZONE;
        case ZONE_CONFIG_CONTROLLER_NOT_KNOWN:
            return BRIDGE_CONTROLLER_NOT_KNOWN;
        case ZONE_CONFIG_CONTROLLER_NOT_READY:
            return BRIDGE_CONTROLLER_NOT_READY;
        case ZONE_CONFIG_INVALID:
        case ZONE_CONFIG_NAME:
        case ZONE_CONFIG_OFFSET:
        case ZONE_CONFIG_CONTROLLER:
            break;
    }
    return BRIDGE_INVALID;
}

enum bridge_rc bridge_schedule_set(uint8_t zone, const uint8_t *schedule, size_t n) {
    return schedule_rc(schedule_set(zone, schedule, n));
}
enum bridge_rc bridge_schedule_get(uint8_t zone, uint8_t out[BRIDGE_SCHEDULE_MAX], size_t *n) {
    return schedule_rc(schedule_get(zone, out, n));
}
enum bridge_rc bridge_schedule_clear(uint8_t zone) {
    return schedule_rc(schedule_clear(zone));
}
enum bridge_rc bridge_schedule_ends_set(uint8_t zone, uint32_t ends) {
    return schedule_rc(schedule_ends_set(zone, ends));
}
enum bridge_rc bridge_schedule_ends_get(uint8_t zone, uint32_t *ends) {
    return schedule_rc(schedule_ends_get(zone, ends));
}
bool bridge_manual_get(uint8_t zone, struct bridge_manual *m) {
    return manual_get(zone, m);
}
bool bridge_schedule_changes_take(uint8_t zone) {
    return schedule_changes_take(zone);
}
unsigned bridge_schedule_count_get(void) {
    return schedule_counts().schedules;
}

enum bridge_rc bridge_time_zone_set(const char *rule, uint32_t now_ms) {
    return schedule_rc(schedule_time_zone_set(rule, now_ms));
}
enum bridge_rc bridge_time_zone_get(char out[BRIDGE_TIME_ZONE_MAX]) {
    return schedule_rc(schedule_time_zone_get(out));
}
bool bridge_time_zone_changes_take(void) {
    return schedule_time_zone_changes_take();
}
bool bridge_time_is_known(void) {
    return utc_clock_is_known();
}
bool bridge_time_local_get(uint32_t now_ms, uint8_t *day, uint16_t *minute) {
    uint32_t unix_s;
    return utc_clock_get(now_ms, &unix_s) && schedule_local_get(unix_s, day, minute);
}

enum bridge_rc bridge_zones_check(void) {
    return zones_rc(zone_config_check());
}
enum bridge_rc bridge_zone_create(const char *name, uint8_t dev, uint8_t *zone) {
    return zones_rc(zone_config_create(name, dev, zone));
}
enum bridge_rc bridge_zone_name_set(uint8_t zone, const char *name) {
    return zones_rc(zone_config_name_set(zone, name));
}
enum bridge_rc bridge_zone_delete(uint8_t zone) {
    return zones_rc(zone_config_delete(zone));
}
enum bridge_rc bridge_device_zone_set(uint8_t dev, uint8_t zone) {
    return zones_rc(zone_config_device_set(dev, zone));
}
enum bridge_rc bridge_zone_measuring_set(uint8_t zone, uint8_t dev) {
    return zones_rc(zone_config_measuring_set(zone, dev));
}
enum bridge_rc bridge_zone_controller_set(uint8_t zone, uint8_t dev) {
    return zones_rc(zone_config_controller_set(zone, dev));
}
enum bridge_rc bridge_zone_controller_get(uint8_t zone, uint8_t *dev) {
    return zones_rc(zone_config_controller_get(zone, dev));
}
uint16_t bridge_controller_question_get(uint8_t *dev) {
    return zone_config_question_get(dev);
}
enum bridge_rc bridge_controller_question_answer(uint8_t dev, bool yes) {
    return zones_rc(zone_config_question_answer(dev, yes));
}
enum bridge_wait bridge_device_wait_get(uint8_t dev) {
    return zone_config_device_wait_get(dev);
}
bool bridge_device_is_unplaced(uint8_t dev) {
    return zone_config_is_unplaced(dev);
}
bool bridge_zone_is_new(uint8_t zone) {
    return zone_config_is_new(zone);
}
enum bridge_rc bridge_zone_new_clear(uint8_t zone) {
    return zones_rc(zone_config_new_clear(zone));
}
enum bridge_rc bridge_device_offset_set(uint8_t dev, int16_t c100) {
    return zones_rc(zone_config_offset_set(dev, c100));
}

enum bridge_rc bridge_device_controls_set(uint8_t dev, bool controls) {
    return zones_rc(zone_config_controls_set(dev, controls));
}
enum bridge_rc bridge_device_controls_get(uint8_t dev, bool *controls) {
    return zones_rc(zone_config_controls_get(dev, controls));
}
enum bridge_rc bridge_controller_interface_set(uint8_t dev, uint16_t id) {
    return zones_rc(zone_config_interface_set(dev, id));
}
enum bridge_rc bridge_controller_interface_get(uint8_t dev, uint16_t *id) {
    return zone_config_interface_get(dev, id) ? BRIDGE_OK : BRIDGE_NOT_KNOWN;
}
enum bridge_rc bridge_controller_water_max_set(uint8_t dev, uint8_t c) {
    return zones_rc(zone_config_water_max_set(dev, c));
}
enum bridge_rc bridge_controller_water_max_get(uint8_t dev, uint8_t *c) {
    return zone_config_water_max_get(dev, c) ? BRIDGE_OK : BRIDGE_NOT_KNOWN;
}
enum bridge_rc bridge_device_needs_get(uint8_t dev, uint8_t *needs) {
    *needs = zone_config_device_needs_get(dev);
    return BRIDGE_OK;
}
enum bridge_rc bridge_hot_water_device_set(uint8_t dev) {
    return zones_rc(zone_config_hot_water_set(dev));
}
enum bridge_rc bridge_hot_water_device_get(uint8_t *dev) {
    return zone_config_hot_water_get(dev) ? BRIDGE_OK : BRIDGE_NOT_KNOWN;
}
enum bridge_rc bridge_hot_water_control_set(uint8_t dev) {
    return zones_rc(zone_config_hot_water_control_set(dev));
}
enum bridge_rc bridge_hot_water_control_get(uint8_t *dev) {
    *dev = zone_config_hot_water_control_get();
    return BRIDGE_OK;
}
enum bridge_rc bridge_hot_water_name_set(const char *name) {
    return zones_rc(zone_config_hot_water_name_set(name));
}
const char *bridge_hot_water_name_get(void) {
    return zone_config_hot_water_name_get();
}

bool bridge_device_is_due(uint8_t dev) {
    return dev < BRIDGE_DEVICES_MAX && (zone_config_due_get() >> dev & 1u);
}

/* What follows from it: bridge/bridge_network.c, once the slot reads as
 * removed, so that a power cut on the way leaves nothing half done. */
enum bridge_rc bridge_device_remove(uint8_t dev) {
    uint8_t              iid[8];
    const enum bridge_rc rc = bridge_zones_check();
    if (rc != BRIDGE_OK) {
        return rc;
    }
    if (!device_slot_iid_get(dev, iid)) {
        return BRIDGE_NO_DEVICE;
    }
    return board_device_remove(iid) ? BRIDGE_OK : BRIDGE_BUSY;
}

#else /* a server decides */

enum bridge_rc bridge_schedule_set(uint8_t zone, const uint8_t *schedule, size_t n) {
    (void)zone;
    (void)schedule;
    (void)n;
    return BRIDGE_NOT_HERE;
}
enum bridge_rc bridge_schedule_get(uint8_t zone, uint8_t out[BRIDGE_SCHEDULE_MAX], size_t *n) {
    (void)zone;
    (void)out;
    *n = 0;
    return BRIDGE_NOT_KNOWN;
}
enum bridge_rc bridge_schedule_clear(uint8_t zone) {
    (void)zone;
    return BRIDGE_NOT_HERE;
}
enum bridge_rc bridge_schedule_ends_set(uint8_t zone, uint32_t ends) {
    (void)zone;
    (void)ends;
    return BRIDGE_NOT_HERE;
}
enum bridge_rc bridge_schedule_ends_get(uint8_t zone, uint32_t *ends) {
    (void)zone;
    *ends = BRIDGE_ENDS_NEXT;
    return BRIDGE_NOT_KNOWN;
}
bool bridge_manual_get(uint8_t zone, struct bridge_manual *m) {
    (void)zone;
    *m = (struct bridge_manual){0};
    return false;
}
bool bridge_schedule_changes_take(uint8_t zone) {
    (void)zone;
    return false;
}
unsigned bridge_schedule_count_get(void) {
    return 0;
}

enum bridge_rc bridge_time_zone_set(const char *rule, uint32_t now_ms) {
    (void)rule;
    (void)now_ms;
    return BRIDGE_NOT_HERE;
}
enum bridge_rc bridge_time_zone_get(char out[BRIDGE_TIME_ZONE_MAX]) {
    out[0] = '\0';
    return BRIDGE_NOT_KNOWN;
}
bool bridge_time_zone_changes_take(void) {
    return false;
}
bool bridge_time_is_known(void) {
    return false;
}
bool bridge_time_local_get(uint32_t now_ms, uint8_t *day, uint16_t *minute) {
    (void)now_ms;
    *day    = 0;
    *minute = 0;
    return false;
}

enum bridge_rc bridge_zones_check(void) {
    return BRIDGE_NOT_HERE;
}
enum bridge_rc bridge_zone_create(const char *name, uint8_t dev, uint8_t *zone) {
    (void)name;
    (void)dev;
    (void)zone;
    return BRIDGE_NOT_HERE;
}
enum bridge_rc bridge_zone_name_set(uint8_t zone, const char *name) {
    (void)zone;
    (void)name;
    return BRIDGE_NOT_HERE;
}
enum bridge_rc bridge_zone_delete(uint8_t zone) {
    (void)zone;
    return BRIDGE_NOT_HERE;
}
enum bridge_rc bridge_device_zone_set(uint8_t dev, uint8_t zone) {
    (void)dev;
    (void)zone;
    return BRIDGE_NOT_HERE;
}
enum bridge_rc bridge_zone_measuring_set(uint8_t zone, uint8_t dev) {
    (void)zone;
    (void)dev;
    return BRIDGE_NOT_HERE;
}
enum bridge_rc bridge_zone_controller_set(uint8_t zone, uint8_t dev) {
    (void)zone;
    (void)dev;
    return BRIDGE_NOT_HERE;
}
enum bridge_rc bridge_zone_controller_get(uint8_t zone, uint8_t *dev) {
    (void)zone;
    *dev = BRIDGE_DEVICE_NONE;
    return BRIDGE_NOT_KNOWN;
}
uint16_t bridge_controller_question_get(uint8_t *dev) {
    *dev = BRIDGE_DEVICE_NONE;
    return 0;
}
enum bridge_rc bridge_controller_question_answer(uint8_t dev, bool yes) {
    (void)dev;
    (void)yes;
    return BRIDGE_NOT_HERE;
}
enum bridge_wait bridge_device_wait_get(uint8_t dev) {
    (void)dev;
    return BRIDGE_WAIT_NONE;
}
bool bridge_device_is_unplaced(uint8_t dev) {
    (void)dev;
    return false;
}
bool bridge_zone_is_new(uint8_t zone) {
    (void)zone;
    return false;
}
enum bridge_rc bridge_zone_new_clear(uint8_t zone) {
    (void)zone;
    return BRIDGE_NOT_HERE;
}
enum bridge_rc bridge_device_offset_set(uint8_t dev, int16_t c100) {
    (void)dev;
    (void)c100;
    return BRIDGE_NOT_HERE;
}
enum bridge_rc bridge_device_controls_set(uint8_t dev, bool controls) {
    (void)dev;
    (void)controls;
    return BRIDGE_NOT_HERE;
}
enum bridge_rc bridge_controller_interface_set(uint8_t dev, uint16_t id) {
    (void)dev;
    (void)id;
    return BRIDGE_NOT_HERE;
}
enum bridge_rc bridge_controller_water_max_set(uint8_t dev, uint8_t c) {
    (void)dev;
    (void)c;
    return BRIDGE_NOT_HERE;
}
enum bridge_rc bridge_hot_water_device_set(uint8_t dev) {
    (void)dev;
    return BRIDGE_NOT_HERE;
}
enum bridge_rc bridge_hot_water_control_set(uint8_t dev) {
    (void)dev;
    return BRIDGE_NOT_HERE;
}
enum bridge_rc bridge_hot_water_name_set(const char *name) {
    (void)name;
    return BRIDGE_NOT_HERE;
}
const char *bridge_hot_water_name_get(void) {
    return "Hot water";
}
enum bridge_rc bridge_device_controls_get(uint8_t dev, bool *controls) {
    (void)dev;
    *controls = false;
    return BRIDGE_NOT_KNOWN;
}
enum bridge_rc bridge_controller_interface_get(uint8_t dev, uint16_t *id) {
    (void)dev;
    *id = 0;
    return BRIDGE_NOT_KNOWN;
}
enum bridge_rc bridge_controller_water_max_get(uint8_t dev, uint8_t *c) {
    (void)dev;
    *c = 0;
    return BRIDGE_NOT_KNOWN;
}
enum bridge_rc bridge_hot_water_device_get(uint8_t *dev) {
    *dev = BRIDGE_DEVICE_NONE;
    return BRIDGE_NOT_KNOWN;
}
enum bridge_rc bridge_hot_water_control_get(uint8_t *dev) {
    *dev = BRIDGE_DEVICE_NONE;
    return BRIDGE_NOT_KNOWN;
}
enum bridge_rc bridge_device_needs_get(uint8_t dev, uint8_t *needs) {
    (void)dev;
    *needs = 0;
    return BRIDGE_NOT_HERE;
}
bool bridge_device_is_due(uint8_t dev) {
    (void)dev;
    return false;
}
enum bridge_rc bridge_device_remove(uint8_t dev) {
    (void)dev;
    return BRIDGE_NOT_HERE;
}

#endif
