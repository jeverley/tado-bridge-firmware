/* The zone view of the local model (framework/model/zone.h): what the
 * zone_list show, worked out from the facts (framework/model/device.h). */
#include "model/zone.h"
#include "model/devices.h"
#include "model/model_internal.h"

#include "framework_crc32.h"

#include <stdio.h>
#include <string.h>

/* The room's measuring device, if it is still in the room. */
static const struct local_device *measuring_of(const struct local_zone *r) {
    return r->measuring < LOCAL_DEVICES_MAX && device_list[r->measuring].zone == r->zone
               ? &device_list[r->measuring]
               : NULL;
}

/* The first device of the zone, in slot order, with the flag; NULL if none. */
static const struct local_device *first_with(uint8_t zone, uint8_t flag) {
    for (size_t i = 0; i < LOCAL_DEVICES_MAX; i++) {
        if (device_list[i].zone == zone && (device_list[i].flags & flag)) {
            return &device_list[i];
        }
    }
    return NULL;
}

static const struct local_device *first_demand(uint8_t zone) {
    for (size_t i = 0; i < LOCAL_DEVICES_MAX; i++) {
        if (device_list[i].zone == zone && device_list[i].demand != LOCAL_DEMAND_NONE) {
            return &device_list[i];
        }
    }
    return NULL;
}

enum local_temp_source local_zone_temp_source_get(uint8_t zone) {
    const struct local_zone *r = zone_find(zone);
    if (r == NULL) {
        return LOCAL_TEMP_FROM_NONE;
    }
    const struct local_device *m = measuring_of(r);
    if (m && (m->flags & LOCAL_DEVICE_HAS_TEMP)) {
        return LOCAL_TEMP_FROM_MEASURING;
    }
    if (r->flags & LOCAL_ZONE_HAS_ZONE_TEMP) {
        return LOCAL_TEMP_FROM_ZONE;
    }
    return first_with(zone, LOCAL_DEVICE_HAS_TEMP) ? LOCAL_TEMP_FROM_MEMBER : LOCAL_TEMP_FROM_NONE;
}

/* The room's values from its devices (framework/model/zone.h, "Where a
 * room's temperature comes from"). A value whose source goes away keeps
 * its last reading. */
void zone_climate_update(struct local_zone *r) {
    if (r == NULL || !r->used) {
        return;
    }
    const struct local_device *m  = measuring_of(r);
    uint8_t                    ch = 0;

    const struct local_device *t     = (m && (m->flags & LOCAL_DEVICE_HAS_TEMP)) ? m : NULL;
    bool                       has_t = true;
    int16_t                    temp  = 0;
    if (t) {
        temp = t->temp_c100;
    } else if (r->flags & LOCAL_ZONE_HAS_ZONE_TEMP) {
        temp = r->zone_temp_c100;
    } else if ((t = first_with(r->zone, LOCAL_DEVICE_HAS_TEMP)) != NULL) {
        temp = t->temp_c100;
    } else {
        has_t = false;
    }
    if (has_t && (!(r->flags & LOCAL_ZONE_HAS_TEMP) || r->temp_c100 != temp)) {
        r->temp_c100 = temp;
        r->flags |= LOCAL_ZONE_HAS_TEMP;
        ch |= LOCAL_CHANGE_TEMP;
    }

    const struct local_device *h = (m && (m->flags & LOCAL_DEVICE_HAS_HUMIDITY))
                                       ? m
                                       : first_with(r->zone, LOCAL_DEVICE_HAS_HUMIDITY);
    if (h && (!(r->flags & LOCAL_ZONE_HAS_HUMIDITY) || r->humidity_p100 != h->humidity_p100)) {
        r->humidity_p100 = h->humidity_p100;
        r->flags |= LOCAL_ZONE_HAS_HUMIDITY;
        ch |= LOCAL_CHANGE_HUMIDITY;
    }

    /* The zone's demand is its owner's (freedo docs/PROTOCOL.md:1409-1411);
     * with no owner known, any device's, as each repeats the zone's. */
    const struct local_device *d =
        m ? (m->demand != LOCAL_DEMAND_NONE ? m : NULL) : first_demand(r->zone);
    if (d && d->demand != r->demand) {
        r->demand = d->demand;
        ch |= LOCAL_CHANGE_DEMAND;
    }
    bool heating = r->demand > 0u;
    if (heating != r->heating) {
        r->heating = heating;
        ch |= LOCAL_CHANGE_HEATING;
    }
    r->changed |= ch;
}

bool local_zone_is_shown(size_t i) {
    if (i >= LOCAL_ZONES_MAX || !zone_list[i].used) {
        return false;
    }
    for (uint8_t d = 0; d < LOCAL_DEVICES_MAX; d++) {
        if (device_list[d].zone == zone_list[i].zone && device_list[d].kind != LOCAL_KIND_NONE) {
            return true;
        }
    }
    return false;
}

bool local_device_is_shown(uint8_t dev) {
    return dev < LOCAL_DEVICES_MAX && device_list[dev].kind != LOCAL_KIND_NONE
           && zone_find(device_list[dev].zone) != NULL;
}

static const char *label(uint8_t kind) {
    switch (kind) {
        case LOCAL_KIND_VALVE:
            return "valve";
        case LOCAL_KIND_WALL:
            return "wall thermostat";
        case LOCAL_KIND_SENSOR:
            return "sensor";
        default:
            return "";
    }
}

void local_device_name_get(uint8_t dev, char *buf, size_t n) {
    if (n == 0) {
        return;
    }
    buf[0] = '\0';
    if (!local_device_is_shown(dev)) {
        return;
    }
    /* Devices of one kind in one room are numbered in slot order, which
     * never changes (src/devlist.h): the first has no number. */
    unsigned same = 1;
    for (uint8_t i = 0; i < dev; i++) {
        same += device_list[i].zone == device_list[dev].zone
                && device_list[i].kind == device_list[dev].kind;
    }
    char sn[LOCAL_SERIAL_MAX];
    if (local_device_serial_get(dev, sn, sizeof sn)) {
        snprintf(buf, n, "tado %s %s", local_device_model_get(dev), sn);
        return;
    }
    const char *room = zone_find(device_list[dev].zone)->name;
    if (same == 1) {
        snprintf(buf, n, "%s %s", room, label(device_list[dev].kind));
    } else {
        snprintf(buf, n, "%s %s %u", room, label(device_list[dev].kind), same);
    }
}

const char *local_device_model_get(uint8_t dev) {
    switch (dev < LOCAL_DEVICES_MAX ? device_list[dev].kind : LOCAL_KIND_NONE) {
        case LOCAL_KIND_VALVE:
            return "Smart Radiator Thermostat";
        case LOCAL_KIND_WALL:
            return "Smart Thermostat";
        case LOCAL_KIND_SENSOR:
            return "Wireless Temperature Sensor";
        default:
            return "Device";
    }
}

#define LAYOUT_DEVS (2u + 2u * LOCAL_ZONES_MAX)

void zone_layout_save(uint8_t out[ZONE_LAYOUT_LEN]) {
    out[0] = ZONE_LAYOUT_VERSION;
    out[1] = hot_water.used ? 1u : 0u;
    for (size_t i = 0; i < LOCAL_ZONES_MAX; i++) {
        out[2u + 2u * i] = zone_list[i].zone;
        out[3u + 2u * i] = (uint8_t)((zone_list[i].gen & 1u) | (zone_list[i].used ? 2u : 0u));
    }
    for (size_t i = 0; i < LOCAL_DEVICES_MAX; i++) {
        out[LAYOUT_DEVS + 2u * i]      = device_list[i].zone;
        out[LAYOUT_DEVS + 1u + 2u * i] = device_list[i].kind;
    }
}

bool zone_layout_load(const uint8_t *in, size_t len) {
    if (len != ZONE_LAYOUT_LEN || in[0] != ZONE_LAYOUT_VERSION || in[1] > 1u) {
        return false;
    }
    for (size_t i = 0; i < LOCAL_ZONES_MAX; i++) {
        uint8_t z = in[2u + 2u * i], f = in[3u + 2u * i];
        if (z > LOCAL_ZONE_NUMBER_MAX || f > 3u || ((f & 2u) && z == 0)) {
            return false;
        }
        for (size_t j = 0; j < i; j++) { /* a zone in one slot only */
            if (z != 0 && in[2u + 2u * j] == z) {
                return false;
            }
        }
    }
    for (size_t i = 0; i < LOCAL_DEVICES_MAX; i++) {
        if (in[LAYOUT_DEVS + 2u * i] > LOCAL_ZONE_NUMBER_MAX
            || in[LAYOUT_DEVS + 1u + 2u * i] > LOCAL_KIND_SENSOR) {
            return false;
        }
    }
    if (in[1]) {
        zone_hot_water_add();
    }
    for (size_t i = 0; i < LOCAL_ZONES_MAX; i++) {
        uint8_t z = in[2u + 2u * i], f = in[3u + 2u * i];
        if (f & 2u) {
            char name[LOCAL_ZONE_NAME_MAX];
            snprintf(name, sizeof name, "Room %u", (unsigned)z);
            zone_slot_init(&zone_list[i], z, f & 1u);
            zone_name_set(&zone_list[i], name);
        } else {
            zone_list[i].zone = z; /* remembered for the slot's generation */
            zone_list[i].gen  = f & 1u;
        }
    }
    for (uint8_t i = 0; i < LOCAL_DEVICES_MAX; i++) {
        uint8_t z = in[LAYOUT_DEVS + 2u * i];
        if (z != 0 && zone_ensure(z) == NULL) {
            z = 0;
        }
        device_zone_set(i, z, (enum local_device_kind)in[LAYOUT_DEVS + 1u + 2u * i]);
    }
    return true;
}

uint32_t local_layout_hash_get(void) {
    /* Each room shown, by slot: its slot, zone, generation and name; then
     * each device shown, by slot: its slot, kind, name (which holds its
     * room's name and its number in the room) and serial; then the hot
     * water. One at a time, each record starting with the hash so far, so
     * no buffer holds them all. */
    uint8_t  rec[4u + 2u + LOCAL_DEVICE_NAME_MAX + 8u];
    uint32_t h = 0;
    for (uint8_t i = 0; i < LOCAL_ZONES_MAX; i++) {
        if (local_zone_is_shown(i)) {
            memset(rec, 0, sizeof rec);
            memcpy(rec, &h, 4);
            rec[4] = i;
            rec[5] = zone_list[i].zone;
            rec[6] = zone_list[i].gen;
            memcpy(rec + 7, zone_list[i].name, LOCAL_ZONE_NAME_MAX);
            h = framework_crc32(rec, sizeof rec);
        }
    }
    for (uint8_t i = 0; i < LOCAL_DEVICES_MAX; i++) {
        if (local_device_is_shown(i)) {
            memset(rec, 0, sizeof rec);
            memcpy(rec, &h, 4);
            rec[4] = i;
            rec[5] = device_list[i].kind;
            local_device_name_get(i, (char *)rec + 6, LOCAL_DEVICE_NAME_MAX);
            device_packed_serial_get(i, rec + 6 + LOCAL_DEVICE_NAME_MAX);
            h = framework_crc32(rec, sizeof rec);
        }
    }
    memcpy(rec, &h, 4);
    rec[4] = hot_water.used;
    return framework_crc32(rec, 5);
}
