/* How the home is set up (bridge/include/bridge.h "Configure"): the coordinator's
 * calls with no server, and beside one the answer that it is not done here. */
#include "bridge.h"

#if BRIDGE_CONFIGURABLE

#include "board_interface.h"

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
        case ZONE_CONFIG_WALL:
            return BRIDGE_WALL;
        case ZONE_CONFIG_UNKNOWN_KIND:
            return BRIDGE_UNKNOWN_KIND;
        case ZONE_CONFIG_NOT_LEARNED:
            return BRIDGE_NOT_LEARNED;
        case ZONE_CONFIG_NO_NETWORK:
            return BRIDGE_NO_NETWORK;
        case ZONE_CONFIG_NOT_FOR_ZONE:
            return BRIDGE_NOT_FOR_ZONE;
        case ZONE_CONFIG_CONTROLLER_NOT_KNOWN:
            return BRIDGE_CONTROLLER_NOT_KNOWN;
        case ZONE_CONFIG_CONTROLLER_NOT_READY:
            return BRIDGE_CONTROLLER_NOT_READY;
        case ZONE_CONFIG_CONTROLLER_IN_USE:
            return BRIDGE_CONTROLLER_IN_USE;
        case ZONE_CONFIG_CONTROLLER_FULL:
            return BRIDGE_CONTROLLER_FULL;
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
enum bridge_rc bridge_schedule_until_changed_set(uint8_t zone, bool on) {
    return schedule_rc(schedule_until_changed_set(zone, on));
}
enum bridge_rc bridge_schedule_until_changed_get(uint8_t zone, bool *on) {
    return schedule_rc(schedule_until_changed_get(zone, on));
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

enum bridge_rc bridge_zones_check(void) {
    return zones_rc(zone_config_check());
}
enum bridge_rc bridge_zone_create(const char *name, uint8_t *zone) {
    return zones_rc(zone_config_create(name, zone));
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
enum bridge_rc bridge_device_offset_set(uint8_t dev, int16_t c100) {
    return zones_rc(zone_config_offset_set(dev, c100));
}

enum bridge_rc bridge_device_wired_set(uint8_t dev, bool wired) {
    return zones_rc(zone_config_wired_set(dev, wired));
}
enum bridge_rc bridge_device_wired_get(uint8_t dev, bool *wired) {
    return zones_rc(zone_config_wired_get(dev, wired));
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
enum bridge_rc bridge_controller_needs_get(uint8_t dev, uint8_t *needs) {
    *needs = zone_config_controller_needs_get(dev);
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

bool bridge_device_is_due(uint8_t dev) {
    return dev < BRIDGE_DEVICES_MAX && (zone_config_due_get() >> dev & 1u);
}

enum bridge_rc bridge_device_wired_effects_get(uint8_t dev, bool wired, uint8_t *effects) {
    return zones_rc(zone_config_wired_effects_get(dev, wired, effects));
}
enum bridge_rc bridge_zone_controller_effects_get(uint8_t zone, uint8_t dev, uint8_t *effects) {
    return zones_rc(zone_config_controller_effects_get(zone, dev, effects));
}
enum bridge_rc bridge_zone_measuring_effects_get(uint8_t zone, uint8_t *effects) {
    return zones_rc(zone_config_measuring_effects_get(zone, effects));
}
enum bridge_rc bridge_device_removal_effects_get(uint8_t dev, uint8_t *effects) {
    return zones_rc(zone_config_removal_effects_get(dev, effects));
}

/* What follows from it: bridge/bridge_network.c, once the slot reads as
 * removed, so that a power cut on the way leaves nothing half done. */
enum bridge_rc bridge_device_remove(uint8_t dev) {
    uint8_t              iid[8], effects;
    const enum bridge_rc rc = bridge_device_removal_effects_get(dev, &effects);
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
enum bridge_rc bridge_schedule_until_changed_set(uint8_t zone, bool on) {
    (void)zone;
    (void)on;
    return BRIDGE_NOT_HERE;
}
enum bridge_rc bridge_schedule_until_changed_get(uint8_t zone, bool *on) {
    (void)zone;
    *on = false;
    return BRIDGE_NOT_KNOWN;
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

enum bridge_rc bridge_zones_check(void) {
    return BRIDGE_NOT_HERE;
}
enum bridge_rc bridge_zone_create(const char *name, uint8_t *zone) {
    (void)name;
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
enum bridge_rc bridge_device_offset_set(uint8_t dev, int16_t c100) {
    (void)dev;
    (void)c100;
    return BRIDGE_NOT_HERE;
}
enum bridge_rc bridge_device_wired_set(uint8_t dev, bool wired) {
    (void)dev;
    (void)wired;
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
enum bridge_rc bridge_device_wired_get(uint8_t dev, bool *wired) {
    (void)dev;
    *wired = false;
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
enum bridge_rc bridge_controller_needs_get(uint8_t dev, uint8_t *needs) {
    (void)dev;
    *needs = 0;
    return BRIDGE_NOT_HERE;
}
bool bridge_device_is_due(uint8_t dev) {
    (void)dev;
    return false;
}
enum bridge_rc bridge_device_wired_effects_get(uint8_t dev, bool wired, uint8_t *effects) {
    (void)dev;
    (void)wired;
    *effects = 0;
    return BRIDGE_NOT_HERE;
}
enum bridge_rc bridge_zone_controller_effects_get(uint8_t zone, uint8_t dev, uint8_t *effects) {
    (void)zone;
    (void)dev;
    *effects = 0;
    return BRIDGE_NOT_HERE;
}
enum bridge_rc bridge_zone_measuring_effects_get(uint8_t zone, uint8_t *effects) {
    (void)zone;
    *effects = 0;
    return BRIDGE_NOT_HERE;
}
enum bridge_rc bridge_device_removal_effects_get(uint8_t dev, uint8_t *effects) {
    (void)dev;
    *effects = 0;
    return BRIDGE_NOT_HERE;
}
enum bridge_rc bridge_device_remove(uint8_t dev) {
    (void)dev;
    return BRIDGE_NOT_HERE;
}

#endif
