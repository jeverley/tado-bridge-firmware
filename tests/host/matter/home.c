#include "home.h"

#include "bridge_apps.h"
#include "bridge_internal.h"
#include "model/device.h"
#include "model/device_slot.h"
#include "model/zone.h"

#include <stdlib.h>
#include <string.h>

bool            home_refuse, home_unknown;
unsigned        home_sent;
static int16_t  plans[BRIDGE_ZONE_NUMBER_MAX + 1u];
static bool     present[BRIDGE_DEVICES_MAX];
static uint8_t  serials[BRIDGE_DEVICES_MAX][8];
static char     water_name[BRIDGE_ZONE_NAME_MAX] = "Hot water";
static uint8_t  tank = 0xFF; /* the device that switches the hot water */
static uint32_t seconds;     /* the home's own clock, for devices that are quiet */

/* --- What the framework's other parts do for the tables ------------------------ */
static const struct bridge_apps *protocol;
void                             bridge_apps_set(const struct bridge_apps *apps) {
    protocol = apps;
}
const struct bridge_apps *bridge_apps_get(void) {
    return protocol;
}
void device_slot_serial_get(uint8_t dev, uint8_t packed[8]) {
    memcpy(packed, serials[dev], 8);
}
void device_slot_serial_set(uint8_t dev, const uint8_t packed[8]) {
    memcpy(serials[dev], packed, 8);
}
bool bridge_device_is_present(uint8_t dev) {
    return dev < BRIDGE_DEVICES_MAX && present[dev] && !home_unknown;
}

bool command_send(uint8_t zone, enum bridge_command what, int32_t value) {
    (void)value;
    if (home_refuse || (what == BRIDGE_COMMAND_RESUME && plans[zone] == 0)) {
        return false;
    }
    home_sent++;
    if (what == BRIDGE_COMMAND_RESUME) {
        (void)zone_mode_set(zone, true);
        (void)zone_target_set(zone, plans[zone]);
        (void)zone_follows_set(zone, true);
    }
    return true;
}

enum bridge_rc bridge_schedule_until_changed_get(uint8_t zone, bool *on) {
    *on = false;
    return plans[zone] == 0 ? BRIDGE_NO_SCHEDULE : BRIDGE_OK;
}

enum bridge_rc bridge_schedule_now_get(uint8_t zone, struct bridge_schedule_now *s) {
    *s = (struct bridge_schedule_now){.on = true, .c100_known = true, .c100 = plans[zone]};
    return BRIDGE_OK;
}

enum bridge_rc bridge_zones_check(void) {
    return home_unknown ? BRIDGE_NO_NETWORK : BRIDGE_OK;
}

static bool name_is_right(const char *name) {
    return name[0] != '\0' && strlen(name) < BRIDGE_ZONE_NAME_MAX;
}

enum bridge_rc bridge_zone_name_set(uint8_t zone, const char *name) {
    if (!name_is_right(name)) {
        return BRIDGE_INVALID;
    }
    return bridge_zone_get(zone) != NULL && zone_add(zone, name) != NULL ? BRIDGE_OK
                                                                         : BRIDGE_NO_ZONE;
}

const char *bridge_hot_water_name_get(void) {
    return water_name;
}
enum bridge_rc bridge_hot_water_name_set(const char *name) {
    if (!name_is_right(name)) {
        return BRIDGE_INVALID;
    }
    strcpy(water_name, name);
    return BRIDGE_OK;
}

/* --- The home ------------------------------------------------------------------- */
void home_reset(void) {
    zone_reset();
    device_reset();
    memset(plans, 0, sizeof plans);
    memset(present, 0, sizeof present);
    memset(serials, 0, sizeof serials);
    strcpy(water_name, "Hot water");
    tank        = 0xFF;
    seconds     = 0;
    home_refuse = home_unknown = false;
    home_sent                  = 0;
}

static bool is(const char **line, const char *word) {
    size_t n = strlen(word);
    if (strncmp(*line, word, n) != 0 || (*line)[n] != ' ') {
        return false;
    }
    *line += n + 1u;
    return true;
}

/* The device has left the home, and its slot can be another's. */
static bool leave(uint8_t dev) {
    present[dev] = false;
    memset(serials[dev], 0, sizeof serials[dev]);
    return device_clear(dev);
}

static bool put(uint8_t dev, uint8_t zone, enum bridge_device_kind kind) {
    present[dev] = true;
    return device_zone_set(dev, zone, kind);
}

/* Two hours go by in which all the others speak. */
static bool quiet(uint8_t dev) {
    for (unsigned k = 0; k < 2u; k++) {
        seconds += 7200;
        for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
            if (i != dev && bridge_device_get(i)->reach != BRIDGE_REACH_QUIET && present[i]) {
                device_heard(i, seconds);
            }
        }
        device_reach_update(seconds);
    }
    return bridge_device_get(dev)->reach == BRIDGE_REACH_QUIET;
}

static bool do_line(const char *line) {
    static const char *const words[] = {"room",
                                        "gone",
                                        "leave",
                                        "temp",
                                        "humidity",
                                        "demand",
                                        "target",
                                        "plan",
                                        "valve",
                                        "wall",
                                        "sensor",
                                        "serial",
                                        "battery",
                                        "fault",
                                        "quiet",
                                        "heard",
                                        "loose",
                                        "tank"};
    enum { WORDS = sizeof words / sizeof words[0] };
    if (is(&line, "water")) {
        bool on = strcmp(line, "on") == 0;
        if (strcmp(line, "none") == 0) {
            zone_hot_water_remove();
            return true;
        }
        zone_hot_water_add();
        return (on || strcmp(line, "off") == 0) && zone_hot_water_set(on);
    }
    unsigned k = 0;
    while (k < WORDS && !is(&line, words[k])) {
        k++;
    }
    char   *rest;
    long    number = strtol(line, &rest, 10);
    uint8_t z      = (uint8_t)number;
    if (k == WORDS || number < 1 || number >= (long)BRIDGE_DEVICES_MAX) {
        return false;
    }
    rest += *rest == ' ';
    long    whole = strtol(rest, NULL, 10);
    int16_t v     = (int16_t)whole;
    switch (k) {
        case 0: /* its readings come from the device of the same number */
            return zone_add(z, rest) != NULL
                   && put(z,
                          z,
                          bridge_device_get(z)->kind != BRIDGE_KIND_NONE
                              ? (enum bridge_device_kind)bridge_device_get(z)->kind
                              : BRIDGE_KIND_RECEIVER)
                   && zone_measuring_set(z, z);
        case 1:
            for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
                if (present[i] && bridge_device_get(i)->zone == z) {
                    (void)leave(i);
                }
            }
            zone_remove(z);
            plans[z] = 0;
            return true;
        case 2:
            return leave(z);
        case 3:
            return device_temp_set(z, v);
        case 4:
            return device_humidity_set(z, (uint16_t)v);
        case 5:
            return device_demand_set(z, (uint8_t)v);
        case 6:
            return zone_target_set(z, v) && zone_follows_set(z, false);
        case 7:
            plans[z] = v;
            return v == 0 ? zone_follows_set(z, false)
                          : zone_target_set(z, v) && zone_follows_set(z, true);
        case 8:
            return put(z, (uint8_t)v, BRIDGE_KIND_VALVE);
        case 9:
            return put(z, (uint8_t)v, BRIDGE_KIND_WALL);
        case 10:
            return put(z, (uint8_t)v, BRIDGE_KIND_SENSOR);
        case 11:
            return device_serial_set(z, rest);
        case 12:
            return device_battery_set(z, (uint16_t)v, seconds);
        case 13:
            return device_fault_set(z, (uint32_t)whole << 11);
        case 14:
            return quiet(z);
        case 15:
            device_heard(z, seconds);
            return true;
        case 17: /* a receiver, in no room */
            tank = z;
            return put(z, 0, BRIDGE_KIND_RECEIVER);
        default: /* in no room, but still the home's */
            return device_zone_set(z, 0, (enum bridge_device_kind)bridge_device_get(z)->kind);
    }
}

bool home_do(const char *line) {
    bool ok = do_line(line);
    zone_hot_water_reach_update(tank); /* as the framework does at every pass */
    return ok;
}
