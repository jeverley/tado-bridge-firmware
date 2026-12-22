/* The zones and the hot water (framework/model/zone.h). */
#include "model/zone.h"

#include "framework_crc32.h"
#include "framework_internal.h"
#include "model/device.h"
#include "model/device_slot.h"

#include <stdio.h>
#include <string.h>

static struct local_zone      zone_list[LOCAL_ZONES_MAX];
static struct local_hot_water hot_water;

void zone_reset(void) {
    memset(zone_list, 0, sizeof zone_list);
    memset(&hot_water, 0, sizeof hot_water);
}

static struct local_zone *zone_find(uint8_t zone) {
    for (size_t i = 0; zone != 0 && i < LOCAL_ZONES_MAX; i++) {
        if (zone_list[i].used && zone_list[i].zone == zone) {
            return &zone_list[i];
        }
    }
    return NULL;
}

const struct local_zone *local_zone_get(uint8_t zone) {
    return zone_find(zone);
}

const struct local_zone *local_zone_slot_get(size_t i) {
    return i < LOCAL_ZONES_MAX ? &zone_list[i] : NULL;
}

static bool has_devices(uint8_t zone) {
    for (uint8_t i = 0; i < LOCAL_DEVICES_MAX; i++) {
        if (local_device_get(i)->zone == zone) {
            return true;
        }
    }
    return false;
}

/* The slot for a new zone: a free one that last held this zone, so it
 * keeps its generation; else a free one never used; else any free one;
 * else a zone with no device, given up. */
static struct local_zone *slot_for(uint8_t zone) {
    struct local_zone *never = NULL, *any = NULL;
    for (size_t i = 0; i < LOCAL_ZONES_MAX; i++) {
        struct local_zone *r = &zone_list[i];
        if (r->used) {
            continue;
        }
        if (r->zone == zone) {
            return r;
        }
        never = never ? never : (r->zone == 0 ? r : NULL);
        any   = any ? any : r;
    }
    if (never || any) {
        return never ? never : any;
    }
    for (size_t i = 0; i < LOCAL_ZONES_MAX; i++) {
        if (!has_devices(zone_list[i].zone)) {
            return &zone_list[i];
        }
    }
    return NULL;
}

static void zone_slot_init(struct local_zone *r, uint8_t zone, uint8_t gen) {
    memset(r, 0, sizeof *r);
    r->used        = true;
    r->zone        = zone;
    r->gen         = gen;
    r->heat        = true;
    r->target_c100 = 2000; /* until the first report */
    r->measuring   = LOCAL_DEVICE_NONE;
}

static void zone_name_set(struct local_zone *r, const char *name) {
    size_t n = strlen(name);
    n        = n < LOCAL_ZONE_NAME_MAX - 1u ? n : LOCAL_ZONE_NAME_MAX - 1u;
    memset(r->name, 0, sizeof r->name);
    memcpy(r->name, name, n);
}

struct local_zone *zone_add(uint8_t zone, const char *name) {
    if (zone == 0 || zone > LOCAL_ZONE_NUMBER_MAX) {
        return NULL;
    }
    struct local_zone *r = zone_find(zone);
    if (r == NULL) {
        r = slot_for(zone);
        if (r == NULL) {
            return NULL;
        }
        /* Another zone's slot: the local protocol must not give this zone
         * the old one's identity. */
        uint8_t gen = (r->zone != 0 && r->zone != zone) ? (uint8_t)(r->gen ^ 1u) : r->gen;
        zone_slot_init(r, zone, gen);
        zone_name_set(r, name);
        zone_climate_update(zone); /* devices may have reported the zone before its zone came */
        return r;
    }
    zone_name_set(r, name);
    return r;
}

struct local_zone *zone_ensure(uint8_t zone) {
    struct local_zone *r = zone_find(zone);
    if (r == NULL && zone != 0 && zone <= LOCAL_ZONE_NUMBER_MAX) {
        char name[LOCAL_ZONE_NAME_MAX];
        snprintf(name, sizeof name, "Room %u", (unsigned)zone);
        r = zone_add(zone, name);
    }
    return r;
}

void zone_remove(uint8_t zone) {
    struct local_zone *r = zone_find(zone);
    if (r) {
        r->used = false;
        r->gen ^= 1u;
    }
}

/* --- Target and mode ------------------------------------------------------------ */
#define SET(zone, field, v, bit)                 \
    do {                                         \
        struct local_zone *r_ = zone_find(zone); \
        if (r_ == NULL) {                        \
            return false;                        \
        }                                        \
        if (r_->field != (v)) {                  \
            r_->field = (v);                     \
            r_->changed |= (bit);                \
        }                                        \
        return true;                             \
    } while (0)

bool zone_target_set(uint8_t zone, int16_t c100) {
    SET(zone, target_c100, c100, LOCAL_CHANGE_TARGET);
}

bool zone_mode_set(uint8_t zone, bool heat) {
    SET(zone, heat, heat, LOCAL_CHANGE_MODE);
}

bool zone_follows_set(uint8_t zone, bool follows) {
    SET(zone, follows, follows, LOCAL_CHANGE_MODE);
}

bool zone_measuring_set(uint8_t zone, uint8_t dev) {
    struct local_zone *r = zone_find(zone);
    if (r == NULL) {
        return false;
    }
    r->measuring = dev < LOCAL_DEVICES_MAX ? dev : LOCAL_DEVICE_NONE;
    zone_climate_update(zone);
    return true;
}

bool zone_temp_set(uint8_t zone, int16_t c100) {
    struct local_zone *r = zone_find(zone);
    if (r == NULL) {
        return false;
    }
    r->zone_temp_c100 = c100;
    r->flags |= LOCAL_ZONE_HAS_ZONE_TEMP;
    zone_climate_update(zone);
    return true;
}

uint8_t local_zone_changes_take(size_t i) {
    if (i >= LOCAL_ZONES_MAX || !zone_list[i].used) {
        return 0;
    }
    uint8_t c            = zone_list[i].changed;
    zone_list[i].changed = 0;
    return c;
}

/* --- Climate -------------------------------------------------------------------- */
/* The zone's measuring device, if it is still in the zone. */
static const struct local_device *measuring_of(const struct local_zone *r) {
    return r->measuring < LOCAL_DEVICES_MAX && local_device_get(r->measuring)->zone == r->zone
               ? local_device_get(r->measuring)
               : NULL;
}

/* The first device of the zone, in slot order, with the flag; NULL if none. */
static const struct local_device *first_with(uint8_t zone, uint8_t flag) {
    for (uint8_t i = 0; i < LOCAL_DEVICES_MAX; i++) {
        if (local_device_get(i)->zone == zone && (local_device_get(i)->flags & flag)) {
            return local_device_get(i);
        }
    }
    return NULL;
}

static const struct local_device *first_demand(uint8_t zone) {
    for (uint8_t i = 0; i < LOCAL_DEVICES_MAX; i++) {
        if (local_device_get(i)->zone == zone && local_device_get(i)->demand != LOCAL_DEMAND_NONE) {
            return local_device_get(i);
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

/* The zone's values from its devices (framework/include/local.h, "Where a
 * zone's temperature comes from"). A value whose source goes away keeps
 * its last reading. */
void zone_climate_update(uint8_t zone) {
    struct local_zone *r = zone_find(zone);
    if (r == NULL) {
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

/* --- Hot water ------------------------------------------------------------------ */
void zone_hot_water_add(void) {
    hot_water.used = true;
}

const struct local_hot_water *local_hot_water_get(void) {
    return hot_water.used ? &hot_water : NULL;
}

bool zone_hot_water_set(bool on) {
    if (!hot_water.used) {
        return false;
    }
    if (hot_water.on != on) {
        hot_water.on = on;
        hot_water.changed |= LOCAL_CHANGE_ON;
    }
    return true;
}

uint8_t local_hot_water_changes_take(void) {
    uint8_t c         = hot_water.changed;
    hot_water.changed = 0;
    return c;
}

/* --- Commands ------------------------------------------------------------------- */
bool local_command_send(uint8_t zone, enum local_command what, int32_t value) {
    /* The value before, put back if the framework cannot send the command, so
     * that a read gives what the devices still have. */
    const struct local_zone *r     = local_zone_get(zone);
    int16_t                  old_c = r ? r->target_c100 : 0;
    bool                     old_h = r ? r->heat : false;
    bool                     old_f = r ? r->follows : false;
    bool                     old_w = hot_water.on;
    bool                     ok;
    switch (what) {
        case LOCAL_COMMAND_TARGET:
            ok = zone_target_set(zone, (int16_t)value) && zone_follows_set(zone, false);
            break;
        case LOCAL_COMMAND_MODE:
            ok = zone_mode_set(zone, value != 0) && zone_follows_set(zone, false);
            break;
        case LOCAL_COMMAND_HOT_WATER:
            ok = zone == 0 && zone_hot_water_set(value != 0);
            break;
        case LOCAL_COMMAND_RESUME:
            ok = zone_follows_set(zone, true);
            break;
        default:
            ok = false;
            break;
    }
    if (!ok || framework_command_send(zone, what, value)) {
        return ok;
    }
    switch (what) {
        case LOCAL_COMMAND_TARGET:
            zone_target_set(zone, old_c);
            zone_follows_set(zone, old_f);
            break;
        case LOCAL_COMMAND_MODE:
            zone_mode_set(zone, old_h);
            zone_follows_set(zone, old_f);
            break;
        case LOCAL_COMMAND_RESUME:
            zone_follows_set(zone, old_f);
            break;
        default:
            zone_hot_water_set(old_w);
            break;
    }
    return false;
}

/* --- What is shown, and its layout ---------------------------------------------- */
bool local_zone_is_shown(size_t i) {
    if (i >= LOCAL_ZONES_MAX || !zone_list[i].used) {
        return false;
    }
    for (uint8_t d = 0; d < LOCAL_DEVICES_MAX; d++) {
        if (local_device_get(d)->zone == zone_list[i].zone
            && local_device_get(d)->kind != LOCAL_KIND_NONE) {
            return true;
        }
    }
    return false;
}

#define LAYOUT_DEVS (2u + 2u * LOCAL_ZONES_MAX)

void zone_layout_save(uint8_t out[ZONE_LAYOUT_LEN]) {
    out[0] = ZONE_LAYOUT_VERSION;
    out[1] = hot_water.used ? 1u : 0u;
    for (size_t i = 0; i < LOCAL_ZONES_MAX; i++) {
        out[2u + 2u * i] = zone_list[i].zone;
        out[3u + 2u * i] = (uint8_t)((zone_list[i].gen & 1u) | (zone_list[i].used ? 2u : 0u));
    }
    for (uint8_t i = 0; i < LOCAL_DEVICES_MAX; i++) {
        out[LAYOUT_DEVS + 2u * i]      = local_device_get(i)->zone;
        out[LAYOUT_DEVS + 1u + 2u * i] = local_device_get(i)->kind;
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
    for (uint8_t i = 0; i < LOCAL_DEVICES_MAX; i++) {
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
    /* Each zone shown, by slot: its slot, zone, generation and name; then
     * each device shown, by slot: its slot, kind, name (which holds its
     * zone's name and its number in the zone) and serial; then the hot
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
            rec[5] = local_device_get(i)->kind;
            local_device_name_get(i, (char *)rec + 6, LOCAL_DEVICE_NAME_MAX);
            device_slot_serial_get(i, rec + 6 + LOCAL_DEVICE_NAME_MAX);
            h = framework_crc32(rec, sizeof rec);
        }
    }
    memcpy(rec, &h, 4);
    rec[4] = hot_water.used;
    return framework_crc32(rec, 5);
}
