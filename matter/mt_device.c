/* A device as an app sees it, with its own readings and its battery, and the hot
 * water, which is a switch: the framework knows only whether it is on. */
#include "mt_home.h"

#include <string.h>

static const struct bridge_device *device_of(const struct mt_ask *a) {
    return bridge_device_get((uint8_t)(a->spot - MT_DEVICES_AT));
}

/* --- Temperature ---------------------------------------------------------------- */
static const uint16_t temperature_a[] = {0 | MT_TELLS(MT_C_TEMP), 1, 2};
static enum mt_status temperature(const struct mt_ask *a, uint16_t id, int tag, unsigned i) {
    const struct bridge_device *d = device_of(a);
    (void)i;
    if (id == 0u && (d->flags & BRIDGE_DEVICE_HAS_TEMP) != 0u) {
        mt_put_int(a->w, tag, d->temp_c100);
    } else {
        mt_put_null(a->w, tag); /* and nothing says how far its sensor goes */
    }
    return MT_S_OK;
}

/* --- Battery ----------------------------------------------------------------------- */
bool mt_battery_is_known(const struct bridge_device *d) {
    return (d->battery[0] | d->battery[1]) != 0 || (d->flags & BRIDGE_DEVICE_LOW) != 0u;
}

#define HAS_BATTERY 0x2u
static const uint16_t power_a[] = {0,
                                   1,
                                   2,
                                   0x0C | MT_TELLS(MT_C_BATTERY),
                                   0x0E | MT_TELLS(MT_C_BATTERY),
                                   0x0F | MT_TELLS(MT_C_BATTERY),
                                   0x10,
                                   0x1F | MT_IS_LIST};
static enum mt_status power(const struct mt_ask *a, uint16_t id, int tag, unsigned i) {
    const struct bridge_device *d   = device_of(a);
    bool                        low = (d->flags & BRIDGE_DEVICE_LOW) != 0u;
    struct mt_writer           *w   = a->w;
    switch (id) {
        case 0:
            mt_put_uint(w, tag, 1); /* in use */
            break;
        case 1:
            mt_put_uint(w, tag, 0);
            break;
        case 2:
            mt_put_string(w, tag, "Battery");
            break;
        case 0x0C: /* in halves of a percent */
            if (mt_battery_is_known(d)) {
                mt_put_uint(
                    w, tag, 2u * bridge_device_battery_get((uint8_t)(a->spot - MT_DEVICES_AT)));
            } else {
                mt_put_null(w, tag);
            }
            break;
        case 0x0E:
            mt_put_uint(w, tag, low ? 2u : 0u); /* critical: a TRV may no longer move */
            break;
        case 0x0F:
            mt_put_bool(w, tag, low);
            break;
        case 0x10:
            mt_put_uint(w, tag, 2); /* the owner can change it */
            break;
        default: /* what it feeds: this one */
            if (i != 0u) {
                return MT_S_END;
            }
            mt_put_uint(w, tag, mt_endpoint_at(a->spot));
            break;
    }
    return MT_S_OK;
}

/* Its name follows its room's, so that an app cannot set it. */
static const uint16_t about_a[] = {
    3, 5 | MT_TELLS(MT_C_ABOUT), 0x0F | MT_TELLS(MT_C_ABOUT), MT_ABOUT_REST};

const struct mt_cluster mt_device[] = {
    MT_HOME_FIRST,
    MT_ABOUT(about_a, NULL),
    MT_ONLY_READ(0x0402, 4, 0, temperature_a, temperature),
    MT_HUMIDITY,
    MT_ONLY_READ(0x002F, 3, HAS_BATTERY, power_a, power),
};
const uint8_t mt_device_n = MT_N(mt_device);

/* --- Hot water ----------------------------------------------------------------------- */
static const uint16_t water_about_a[] = {
    3, 5 | MT_WRITE(MT_MANAGE) | MT_TELLS(MT_C_ABOUT), MT_ABOUT_REST};
static const uint16_t switch_a[] = {0 | MT_TELLS(MT_C_ON)};
static const uint8_t  switch_c[] = {0, 1, 2}; /* off, on, the other one */

static enum mt_status is_on(const struct mt_ask *a, uint16_t id, int tag, unsigned i) {
    (void)id;
    (void)i;
    mt_put_bool(a->w, tag, bridge_hot_water_get()->on);
    return MT_S_OK;
}

static enum mt_status turn(struct mt_command *c, uint8_t command) {
    bool was = bridge_hot_water_get()->on, on = command == 2u ? !was : command == 1u;
    (void)c;
    /* As with a room, what it already is does not end its schedule. */
    return on == was || bridge_command_send(0, BRIDGE_COMMAND_HOT_WATER, on ? 1 : 0) ? MT_S_OK
                                                                                     : MT_S_FAILURE;
}

const struct mt_cluster mt_water[] = {
    MT_HOME_FIRST,
    MT_IN_GROUPS,
    MT_ABOUT(water_about_a, mt_about_write),
    {0x0006,
     0,
     6,
     MT_OPERATE,
     switch_a,
     switch_c,
     NULL,
     MT_N(switch_a),
     sizeof switch_c,
     0,
     is_on,
     turn,
     NULL},
};
const uint8_t mt_water_n = MT_N(mt_water);
