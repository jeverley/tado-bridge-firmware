#include "home.h"

#include "bridge_internal.h"
#include "model/device.h"
#include "model/device_slot.h"
#include "model/zone.h"

#include <stdlib.h>
#include <string.h>

bool           home_refuse;
unsigned       home_sent;
static int16_t plans[BRIDGE_ZONE_NUMBER_MAX + 1u];

/* --- What the framework's other parts do for the tables ------------------------ */
void device_slot_serial_get(uint8_t dev, uint8_t packed[8]) {
    (void)dev;
    memset(packed, 0, 8);
}
void device_slot_serial_set(uint8_t dev, const uint8_t packed[8]) {
    (void)dev;
    (void)packed;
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

enum bridge_rc bridge_zone_name_set(uint8_t zone, const char *name) {
    if (name[0] == '\0' || strlen(name) >= BRIDGE_ZONE_NAME_MAX) {
        return BRIDGE_INVALID;
    }
    return bridge_zone_get(zone) != NULL && zone_add(zone, name) != NULL ? BRIDGE_OK
                                                                         : BRIDGE_NO_ZONE;
}

/* --- The home ------------------------------------------------------------------- */
void home_reset(void) {
    zone_reset();
    device_reset();
    memset(plans, 0, sizeof plans);
    home_refuse = false;
    home_sent   = 0;
}

static bool is(const char **line, const char *word) {
    size_t n = strlen(word);
    if (strncmp(*line, word, n) != 0 || (*line)[n] != ' ') {
        return false;
    }
    *line += n + 1u;
    return true;
}

bool home_do(const char *line) {
    static const char *const words[] = {
        "room", "gone", "quiet", "temp", "humidity", "demand", "target", "plan"};
    unsigned k = 0;
    while (k < 8u && !is(&line, words[k])) {
        k++;
    }
    char   *rest;
    long    zone = strtol(line, &rest, 10);
    uint8_t z    = (uint8_t)zone;
    if (k == 8u || zone < 1 || zone >= (long)BRIDGE_DEVICES_MAX) {
        return false;
    }
    rest += *rest == ' ';
    int16_t v = (int16_t)strtol(rest, NULL, 10);
    switch (k) {
        case 0: /* its sensor is the device of the same number */
            return zone_add(z, rest) != NULL && device_zone_set(z, z, BRIDGE_KIND_SENSOR)
                   && zone_measuring_set(z, z);
        case 1:
            (void)device_clear(z);
            zone_remove(z);
            plans[z] = 0;
            return true;
        case 2:
            return device_clear(z);
        case 3:
            return device_temp_set(z, v);
        case 4:
            return device_humidity_set(z, (uint16_t)v);
        case 5:
            return device_demand_set(z, (uint8_t)v);
        case 6:
            return zone_target_set(z, v) && zone_follows_set(z, false);
        default:
            plans[z] = v;
            return v == 0 ? zone_follows_set(z, false)
                          : zone_target_set(z, v) && zone_follows_set(z, true);
    }
}
