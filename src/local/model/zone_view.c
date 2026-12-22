/* The zone view of the local model (src/local/model/zone_view.h): what the
 * zone_rooms show, worked out from the facts (src/local/model/zone_model.h). */
#include "zone_view.h"
#include "devices.h"
#include "zone_internal.h"

#include "local/framework_crc32.h"

#include <stdio.h>
#include <string.h>

/* The room's measuring device, if it is still in the room. */
static const struct zone_device *measuring_of(const struct zone_room *r) {
    return r->measuring < ZONE_DEVICES_MAX && zone_devs[r->measuring].zone == r->zone
               ? &zone_devs[r->measuring]
               : NULL;
}

/* The first device of the zone, in slot order, with the flag; NULL if none. */
static const struct zone_device *first_with(uint8_t zone, uint8_t flag) {
    for (size_t i = 0; i < ZONE_DEVICES_MAX; i++) {
        if (zone_devs[i].zone == zone && (zone_devs[i].flags & flag)) {
            return &zone_devs[i];
        }
    }
    return NULL;
}

static const struct zone_device *first_demand(uint8_t zone) {
    for (size_t i = 0; i < ZONE_DEVICES_MAX; i++) {
        if (zone_devs[i].zone == zone && zone_devs[i].demand != ZONE_DEMAND_NONE) {
            return &zone_devs[i];
        }
    }
    return NULL;
}

enum zone_temp_from zone_view_room_temp_from(uint8_t zone) {
    const struct zone_room *r = zone_find(zone);
    if (r == NULL) {
        return ZONE_FROM_NONE;
    }
    const struct zone_device *m = measuring_of(r);
    if (m && (m->flags & ZONE_DEV_HAS_TEMP)) {
        return ZONE_FROM_MEASURING;
    }
    if (r->flags & ZONE_ROOM_HAS_ZONE_TEMP) {
        return ZONE_FROM_ZONE;
    }
    return first_with(zone, ZONE_DEV_HAS_TEMP) ? ZONE_FROM_MEMBER : ZONE_FROM_NONE;
}

/* The room's values from its devices (src/local/model/zone_view.h, "Where a
 * room's temperature comes from"). A value whose source goes away keeps
 * its last reading. */
void zone_view_refresh(struct zone_room *r) {
    if (r == NULL || !r->used) {
        return;
    }
    const struct zone_device *m  = measuring_of(r);
    uint8_t                   ch = 0;

    const struct zone_device *t     = (m && (m->flags & ZONE_DEV_HAS_TEMP)) ? m : NULL;
    bool                      has_t = true;
    int16_t                   temp  = 0;
    if (t) {
        temp = t->temp_c100;
    } else if (r->flags & ZONE_ROOM_HAS_ZONE_TEMP) {
        temp = r->zone_temp_c100;
    } else if ((t = first_with(r->zone, ZONE_DEV_HAS_TEMP)) != NULL) {
        temp = t->temp_c100;
    } else {
        has_t = false;
    }
    if (has_t && (!(r->flags & ZONE_ROOM_HAS_TEMP) || r->temp_c100 != temp)) {
        r->temp_c100 = temp;
        r->flags |= ZONE_ROOM_HAS_TEMP;
        ch |= ZONE_CH_TEMP;
    }

    const struct zone_device *h =
        (m && (m->flags & ZONE_DEV_HAS_HUMIDITY)) ? m : first_with(r->zone, ZONE_DEV_HAS_HUMIDITY);
    if (h && (!(r->flags & ZONE_ROOM_HAS_HUMIDITY) || r->humidity_p100 != h->humidity_p100)) {
        r->humidity_p100 = h->humidity_p100;
        r->flags |= ZONE_ROOM_HAS_HUMIDITY;
        ch |= ZONE_CH_HUMIDITY;
    }

    /* The zone's demand is its owner's (freedo docs/PROTOCOL.md:1409-1411);
     * with no owner known, any device's, as each repeats the zone's. */
    const struct zone_device *d =
        m ? (m->demand != ZONE_DEMAND_NONE ? m : NULL) : first_demand(r->zone);
    if (d && d->demand != r->demand) {
        r->demand = d->demand;
        ch |= ZONE_CH_DEMAND;
    }
    bool heating = r->demand > 0u;
    if (heating != r->heating) {
        r->heating = heating;
        ch |= ZONE_CH_HEATING;
    }
    r->changed |= ch;
}

bool zone_view_room_shown(size_t i) {
    if (i >= ZONE_ROOMS_MAX || !zone_rooms[i].used) {
        return false;
    }
    for (uint8_t d = 0; d < ZONE_DEVICES_MAX; d++) {
        if (zone_devs[d].zone == zone_rooms[i].zone && zone_devs[d].kind != ZONE_KIND_NONE) {
            return true;
        }
    }
    return false;
}

bool zone_view_device_shown(uint8_t dev) {
    return dev < ZONE_DEVICES_MAX && zone_devs[dev].kind != ZONE_KIND_NONE
           && zone_find(zone_devs[dev].zone) != NULL;
}

static const char *label(uint8_t kind) {
    switch (kind) {
        case ZONE_KIND_VALVE:
            return "valve";
        case ZONE_KIND_WALL:
            return "wall thermostat";
        case ZONE_KIND_SENSOR:
            return "sensor";
        default:
            return "";
    }
}

void zone_view_device_name(uint8_t dev, char *buf, size_t n) {
    if (n == 0) {
        return;
    }
    buf[0] = '\0';
    if (!zone_view_device_shown(dev)) {
        return;
    }
    /* Devices of one kind in one room are numbered in slot order, which
     * never changes (src/devlist.h): the first has no number. */
    unsigned same = 1;
    for (uint8_t i = 0; i < dev; i++) {
        same +=
            zone_devs[i].zone == zone_devs[dev].zone && zone_devs[i].kind == zone_devs[dev].kind;
    }
    char sn[ZONE_SERIAL_MAX];
    if (zone_model_device_serial(dev, sn, sizeof sn)) {
        snprintf(buf, n, "tado %s %s", zone_view_device_model(dev), sn);
        return;
    }
    const char *room = zone_find(zone_devs[dev].zone)->name;
    if (same == 1) {
        snprintf(buf, n, "%s %s", room, label(zone_devs[dev].kind));
    } else {
        snprintf(buf, n, "%s %s %u", room, label(zone_devs[dev].kind), same);
    }
}

const char *zone_view_device_model(uint8_t dev) {
    switch (dev < ZONE_DEVICES_MAX ? zone_devs[dev].kind : ZONE_KIND_NONE) {
        case ZONE_KIND_VALVE:
            return "Smart Radiator Thermostat";
        case ZONE_KIND_WALL:
            return "Smart Thermostat";
        case ZONE_KIND_SENSOR:
            return "Wireless Temperature Sensor";
        default:
            return "Device";
    }
}

#define LAYOUT_DEVS (2u + 2u * ZONE_ROOMS_MAX)

void zone_view_layout_save(uint8_t out[ZONE_VIEW_LAYOUT_LEN]) {
    out[0] = ZONE_VIEW_LAYOUT_VERSION;
    out[1] = zone_hw.used ? 1u : 0u;
    for (size_t i = 0; i < ZONE_ROOMS_MAX; i++) {
        out[2u + 2u * i] = zone_rooms[i].zone;
        out[3u + 2u * i] = (uint8_t)((zone_rooms[i].gen & 1u) | (zone_rooms[i].used ? 2u : 0u));
    }
    for (size_t i = 0; i < ZONE_DEVICES_MAX; i++) {
        out[LAYOUT_DEVS + 2u * i]      = zone_devs[i].zone;
        out[LAYOUT_DEVS + 1u + 2u * i] = zone_devs[i].kind;
    }
}

bool zone_view_layout_load(const uint8_t *in, size_t len) {
    if (len != ZONE_VIEW_LAYOUT_LEN || in[0] != ZONE_VIEW_LAYOUT_VERSION || in[1] > 1u) {
        return false;
    }
    for (size_t i = 0; i < ZONE_ROOMS_MAX; i++) {
        uint8_t z = in[2u + 2u * i], f = in[3u + 2u * i];
        if (z > ZONE_NUM_MAX || f > 3u || ((f & 2u) && z == 0)) {
            return false;
        }
        for (size_t j = 0; j < i; j++) { /* a zone in one slot only */
            if (z != 0 && in[2u + 2u * j] == z) {
                return false;
            }
        }
    }
    for (size_t i = 0; i < ZONE_DEVICES_MAX; i++) {
        if (in[LAYOUT_DEVS + 2u * i] > ZONE_NUM_MAX
            || in[LAYOUT_DEVS + 1u + 2u * i] > ZONE_KIND_SENSOR) {
            return false;
        }
    }
    if (in[1]) {
        zone_model_hot_water_add();
    }
    for (size_t i = 0; i < ZONE_ROOMS_MAX; i++) {
        uint8_t z = in[2u + 2u * i], f = in[3u + 2u * i];
        if (f & 2u) {
            char name[ZONE_NAME_MAX];
            snprintf(name, sizeof name, "Room %u", (unsigned)z);
            zone_take_slot(&zone_rooms[i], z, f & 1u);
            zone_set_name(&zone_rooms[i], name);
        } else {
            zone_rooms[i].zone = z; /* remembered for the slot's generation */
            zone_rooms[i].gen  = f & 1u;
        }
    }
    for (uint8_t i = 0; i < ZONE_DEVICES_MAX; i++) {
        uint8_t z = in[LAYOUT_DEVS + 2u * i];
        if (z != 0 && zone_model_room_ensure(z) == NULL) {
            z = 0;
        }
        zone_model_device_set(i, z, (enum zone_kind)in[LAYOUT_DEVS + 1u + 2u * i]);
    }
    return true;
}

uint32_t zone_view_config_hash(void) {
    /* Each room shown, by slot: its slot, zone, generation and name; then
     * each device shown, by slot: its slot, kind, name (which holds its
     * room's name and its number in the room) and serial; then the hot
     * water. One at a time, each record starting with the hash so far, so
     * no buffer holds them all. */
    uint8_t  rec[4u + 2u + ZONE_DEVICE_NAME_MAX + 8u];
    uint32_t h = 0;
    for (uint8_t i = 0; i < ZONE_ROOMS_MAX; i++) {
        if (zone_view_room_shown(i)) {
            memset(rec, 0, sizeof rec);
            memcpy(rec, &h, 4);
            rec[4] = i;
            rec[5] = zone_rooms[i].zone;
            rec[6] = zone_rooms[i].gen;
            memcpy(rec + 7, zone_rooms[i].name, ZONE_NAME_MAX);
            h = framework_crc32(rec, sizeof rec);
        }
    }
    for (uint8_t i = 0; i < ZONE_DEVICES_MAX; i++) {
        if (zone_view_device_shown(i)) {
            memset(rec, 0, sizeof rec);
            memcpy(rec, &h, 4);
            rec[4] = i;
            rec[5] = zone_devs[i].kind;
            zone_view_device_name(i, (char *)rec + 6, ZONE_DEVICE_NAME_MAX);
            device_serial_get(i, rec + 6 + ZONE_DEVICE_NAME_MAX);
            h = framework_crc32(rec, sizeof rec);
        }
    }
    memcpy(rec, &h, 4);
    rec[4] = zone_hw.used;
    return framework_crc32(rec, 5);
}
