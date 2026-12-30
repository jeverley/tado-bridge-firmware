/* The zones and the hot water (bridge/model/zone.h). */
#include "model/zone.h"

#include "bridge_crc32.h"
#include "bridge_internal.h"
#include "model/device.h"
#include "model/device_slot.h"

#include <stdio.h>
#include <string.h>

static struct bridge_zone      zone_list[BRIDGE_ZONES_MAX];
static struct bridge_hot_water hot_water;
static int16_t                 water_last, water_program; /* 0.01 C, 0 for none */

void zone_reset(void) {
    memset(zone_list, 0, sizeof zone_list);
    memset(&hot_water, 0, sizeof hot_water);
    water_last = water_program = 0;
}

static struct bridge_zone *zone_find(uint8_t zone) {
    for (size_t i = 0; zone != 0 && i < BRIDGE_ZONES_MAX; i++) {
        if (zone_list[i].used && zone_list[i].zone == zone) {
            return &zone_list[i];
        }
    }
    return NULL;
}

const struct bridge_zone *bridge_zone_get(uint8_t zone) {
    return zone_find(zone);
}

const struct bridge_zone *bridge_zone_slot_get(size_t i) {
    return i < BRIDGE_ZONES_MAX ? &zone_list[i] : NULL;
}

static bool has_devices(uint8_t zone) {
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        if (bridge_device_get(i)->zone == zone) {
            return true;
        }
    }
    return false;
}

/* The slot for a new zone: a free one that last held this zone, so it
 * keeps its generation; else a free one never used; else any free one;
 * else a zone with no device, given up. */
static struct bridge_zone *slot_for(uint8_t zone) {
    struct bridge_zone *never = NULL, *any = NULL;
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        struct bridge_zone *r = &zone_list[i];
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
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        if (!has_devices(zone_list[i].zone)) {
            return &zone_list[i];
        }
    }
    return NULL;
}

static void zone_slot_init(struct bridge_zone *r, uint8_t zone, uint8_t gen) {
    memset(r, 0, sizeof *r);
    r->used        = true;
    r->zone        = zone;
    r->gen         = gen;
    r->heat        = true;
    r->target_c100 = 2000; /* until the first report */
    r->measuring   = BRIDGE_DEVICE_NONE;
}

static void zone_name_set(struct bridge_zone *r, const char *name) {
    size_t n = strlen(name);
    n        = n < BRIDGE_ZONE_NAME_MAX - 1u ? n : BRIDGE_ZONE_NAME_MAX - 1u;
    memset(r->name, 0, sizeof r->name);
    memcpy(r->name, name, n);
}

struct bridge_zone *zone_add(uint8_t zone, const char *name) {
    if (zone == 0 || zone > BRIDGE_ZONE_NUMBER_MAX) {
        return NULL;
    }
    struct bridge_zone *r = zone_find(zone);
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

struct bridge_zone *zone_ensure(uint8_t zone) {
    struct bridge_zone *r = zone_find(zone);
    if (r == NULL && zone != 0 && zone <= BRIDGE_ZONE_NUMBER_MAX) {
        char name[BRIDGE_ZONE_NAME_MAX];
        snprintf(name, sizeof name, "Zone %u", (unsigned)zone);
        r = zone_add(zone, name);
    }
    return r;
}

void zone_remove(uint8_t zone) {
    struct bridge_zone *r = zone_find(zone);
    if (r) {
        r->used = false;
        r->gen ^= 1u;
    }
}

/* --- Target and mode ------------------------------------------------------------ */
#define SET(zone, field, v, bit)                  \
    do {                                          \
        struct bridge_zone *r_ = zone_find(zone); \
        if (r_ == NULL) {                         \
            return false;                         \
        }                                         \
        if (r_->field != (v)) {                   \
            r_->field = (v);                      \
            r_->changed |= (bit);                 \
        }                                         \
        return true;                              \
    } while (0)

bool zone_target_set(uint8_t zone, int16_t c100) {
    SET(zone, target_c100, c100, BRIDGE_CHANGE_TARGET);
}

bool zone_mode_set(uint8_t zone, bool heat) {
    SET(zone, heat, heat, BRIDGE_CHANGE_MODE);
}

bool zone_follows_set(uint8_t zone, bool follows) {
    SET(zone, follows, follows, BRIDGE_CHANGE_MODE);
}

bool zone_measuring_set(uint8_t zone, uint8_t dev) {
    struct bridge_zone *r = zone_find(zone);
    if (r == NULL) {
        return false;
    }
    r->measuring = dev < BRIDGE_DEVICES_MAX ? dev : BRIDGE_DEVICE_NONE;
    zone_climate_update(zone);
    return true;
}

bool zone_temp_set(uint8_t zone, int16_t c100) {
    struct bridge_zone *r = zone_find(zone);
    if (r == NULL) {
        return false;
    }
    r->zone_temp_c100 = c100;
    r->flags |= BRIDGE_ZONE_HAS_ZONE_TEMP;
    zone_climate_update(zone);
    return true;
}

uint8_t bridge_zone_changes_take(size_t i) {
    if (i >= BRIDGE_ZONES_MAX || !zone_list[i].used) {
        return 0;
    }
    uint8_t c            = zone_list[i].changed;
    zone_list[i].changed = 0;
    return c;
}

/* --- Climate -------------------------------------------------------------------- */
/* The zone's measuring device, if it is still in the zone. */
static const struct bridge_device *measuring_of(const struct bridge_zone *r) {
    return r->measuring < BRIDGE_DEVICES_MAX && bridge_device_get(r->measuring)->zone == r->zone
               ? bridge_device_get(r->measuring)
               : NULL;
}

/* The first device of the zone, in slot order, with the flag; NULL if none. */
static const struct bridge_device *first_with(uint8_t zone, uint8_t flag) {
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        if (bridge_device_get(i)->zone == zone && (bridge_device_get(i)->flags & flag)) {
            return bridge_device_get(i);
        }
    }
    return NULL;
}

static const struct bridge_device *first_demand(uint8_t zone) {
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        if (bridge_device_get(i)->zone == zone
            && bridge_device_get(i)->demand != BRIDGE_DEMAND_NONE) {
            return bridge_device_get(i);
        }
    }
    return NULL;
}

enum bridge_temp_source bridge_zone_temp_source_get(uint8_t zone) {
    const struct bridge_zone *r = zone_find(zone);
    if (r == NULL) {
        return BRIDGE_TEMP_FROM_NONE;
    }
    const struct bridge_device *m = measuring_of(r);
    if (m && (m->flags & BRIDGE_DEVICE_HAS_TEMP)) {
        return BRIDGE_TEMP_FROM_MEASURING;
    }
    if (r->flags & BRIDGE_ZONE_HAS_ZONE_TEMP) {
        return BRIDGE_TEMP_FROM_ZONE;
    }
    return first_with(zone, BRIDGE_DEVICE_HAS_TEMP) ? BRIDGE_TEMP_FROM_MEMBER
                                                    : BRIDGE_TEMP_FROM_NONE;
}

/* One device that speaks is enough: with a flat battery in one valve the others still take a
 * change. */
static enum bridge_reach reach_of(uint8_t zone) {
    bool quiet = false, unknown = false;
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        const struct bridge_device *d = bridge_device_get(i);
        if (d->zone == zone) {
            if (d->reach == BRIDGE_REACH_HEARD) {
                return BRIDGE_REACH_HEARD;
            }
            quiet   = quiet || d->reach == BRIDGE_REACH_QUIET;
            unknown = unknown || d->reach == BRIDGE_REACH_UNKNOWN;
        }
    }
    return quiet && !unknown ? BRIDGE_REACH_QUIET : BRIDGE_REACH_UNKNOWN;
}

/* The zone's values from its devices (bridge/include/bridge.h, "Where a
 * zone's temperature comes from"). A value whose source goes away keeps
 * its last reading. */
void zone_climate_update(uint8_t zone) {
    struct bridge_zone *r = zone_find(zone);
    if (r == NULL) {
        return;
    }
    const struct bridge_device *m  = measuring_of(r);
    uint8_t                     ch = 0;

    const struct bridge_device *t     = (m && (m->flags & BRIDGE_DEVICE_HAS_TEMP)) ? m : NULL;
    bool                        has_t = true;
    int16_t                     temp  = 0;
    if (t) {
        temp = t->temp_c100;
    } else if (r->flags & BRIDGE_ZONE_HAS_ZONE_TEMP) {
        temp = r->zone_temp_c100;
    } else if ((t = first_with(r->zone, BRIDGE_DEVICE_HAS_TEMP)) != NULL) {
        temp = t->temp_c100;
    } else {
        has_t = false;
    }
    if (has_t && (!(r->flags & BRIDGE_ZONE_HAS_TEMP) || r->temp_c100 != temp)) {
        r->temp_c100 = temp;
        r->flags |= BRIDGE_ZONE_HAS_TEMP;
        ch |= BRIDGE_CHANGE_TEMP;
    }

    const struct bridge_device *h = (m && (m->flags & BRIDGE_DEVICE_HAS_HUMIDITY))
                                        ? m
                                        : first_with(r->zone, BRIDGE_DEVICE_HAS_HUMIDITY);
    if (h && (!(r->flags & BRIDGE_ZONE_HAS_HUMIDITY) || r->humidity_p100 != h->humidity_p100)) {
        r->humidity_p100 = h->humidity_p100;
        r->flags |= BRIDGE_ZONE_HAS_HUMIDITY;
        ch |= BRIDGE_CHANGE_HUMIDITY;
    }

    /* The zone's demand is its owner's (freedo docs/PROTOCOL.md:1409-1411);
     * with no owner known, any device's, as each repeats the zone's. */
    const struct bridge_device *d =
        m ? (m->demand != BRIDGE_DEMAND_NONE ? m : NULL) : first_demand(r->zone);
    if (d && d->demand != r->demand) {
        r->demand = d->demand;
        ch |= BRIDGE_CHANGE_DEMAND;
    }
    bool heating = r->demand > 0u;
    if (heating != r->heating) {
        r->heating = heating;
        ch |= BRIDGE_CHANGE_HEATING;
    }
    const uint8_t reach = (uint8_t)reach_of(r->zone);
    if (reach != r->reach) {
        r->reach = reach;
        ch |= BRIDGE_CHANGE_REACH;
    }
    r->changed |= ch;
}

/* --- Hot water ------------------------------------------------------------------ */
void zone_hot_water_add(void) {
    hot_water.used = true;
}

void zone_hot_water_remove(void) {
    memset(&hot_water, 0, sizeof hot_water);
    water_last = water_program = 0;
}

const struct bridge_hot_water *bridge_hot_water_get(void) {
    return hot_water.used ? &hot_water : NULL;
}

bool zone_hot_water_set(bool on) {
    if (!hot_water.used) {
        return false;
    }
    if (hot_water.on != on) {
        hot_water.on = on;
        hot_water.changed |= BRIDGE_CHANGE_ON;
    }
    return true;
}

#define WATER_USUAL 5500 /* the cloud's, in a capture (freedo docs/PROTOCOL.md:206-210) */
static void water_target_update(void) {
    int16_t c100 = water_last != 0 ? water_last : water_program != 0 ? water_program : WATER_USUAL;
    c100         = c100 < BRIDGE_HOT_WATER_C100_MIN ? BRIDGE_HOT_WATER_C100_MIN : c100;
    c100         = c100 > hot_water.max_c100 ? hot_water.max_c100 : c100; /* 0 for a relay */
    if (hot_water.used && hot_water.target_c100 != c100) {
        hot_water.target_c100 = c100;
        hot_water.changed |= BRIDGE_CHANGE_TARGET;
    }
}

void zone_hot_water_max_set(int16_t c100) {
    if (hot_water.used && hot_water.max_c100 != c100) {
        hot_water.max_c100 = c100;
        hot_water.changed |= BRIDGE_CHANGE_TARGET;
        water_target_update();
    }
}

void zone_hot_water_target_set(int16_t c100) {
    water_last = c100;
    water_target_update();
}

void zone_hot_water_program_set(int16_t c100) {
    water_program = c100;
    water_target_update();
}

void zone_hot_water_temp_set(bool known, int16_t c100) {
    if (hot_water.used && (hot_water.has_temp != known || hot_water.temp_c100 != c100)) {
        hot_water.has_temp  = known;
        hot_water.temp_c100 = c100;
        hot_water.changed |= BRIDGE_CHANGE_TEMP;
    }
}

void zone_hot_water_reach_update(uint8_t dev) {
    const uint8_t reach =
        dev < BRIDGE_DEVICES_MAX ? bridge_device_get(dev)->reach : (uint8_t)BRIDGE_REACH_UNKNOWN;
    if (hot_water.used && hot_water.reach != reach) {
        hot_water.reach = reach;
        hot_water.changed |= BRIDGE_CHANGE_REACH;
    }
}

void zone_hot_water_command_changed(void) {
    if (hot_water.used) {
        hot_water.changed |= BRIDGE_CHANGE_COMMAND;
    }
}

uint8_t bridge_hot_water_changes_take(void) {
    uint8_t c         = hot_water.changed;
    hot_water.changed = 0;
    return c;
}

/* --- Commands ------------------------------------------------------------------- */
bool bridge_command_send(uint8_t zone, enum bridge_command what, int32_t value) {
    /* The value before, put back if the framework cannot send the command, so
     * that a read gives what the devices still have. */
    const struct bridge_zone *r     = bridge_zone_get(zone);
    int16_t                   old_c = r ? r->target_c100 : 0;
    bool                      old_h = r ? r->heat : false;
    bool                      old_f = r ? r->follows : false;
    bool                      old_w = hot_water.on;
    int16_t                   old_l = water_last;
    bool                      ok;
    switch (what) {
        case BRIDGE_COMMAND_TARGET:
            if (zone == 0) {
                ok = hot_water.max_c100 != 0 && value >= BRIDGE_HOT_WATER_C100_MIN
                     && value <= hot_water.max_c100 && zone_hot_water_set(true);
                if (ok) {
                    zone_hot_water_target_set((int16_t)value);
                }
                break;
            }
            /* It turns the zone on, as in the tado app (messaging/exchange.c). */
            ok = zone_target_set(zone, (int16_t)value) && zone_mode_set(zone, true)
                 && zone_follows_set(zone, false);
            break;
        case BRIDGE_COMMAND_MODE:
            ok = zone_mode_set(zone, value != 0) && zone_follows_set(zone, false);
            break;
        case BRIDGE_COMMAND_HOT_WATER:
            ok = zone == 0 && zone_hot_water_set(value != 0);
            if (ok && value != 0 && hot_water.max_c100 != 0) {
                water_last = hot_water.target_c100; /* it counts from now on */
            }
            break;
        case BRIDGE_COMMAND_RESUME:
            /* The hot water has no such mark: its device says when it is back. */
            ok = zone == 0 ? hot_water.used : zone_follows_set(zone, true);
            break;
        default:
            ok = false;
            break;
    }
    if (!ok || command_send(zone, what, value)) {
        return ok;
    }
    if (zone == 0) {
        zone_hot_water_set(old_w);
        zone_hot_water_target_set(old_l);
        return false;
    }
    switch (what) {
        case BRIDGE_COMMAND_TARGET:
            zone_target_set(zone, old_c);
            zone_mode_set(zone, old_h);
            zone_follows_set(zone, old_f);
            break;
        case BRIDGE_COMMAND_MODE:
            zone_mode_set(zone, old_h);
            zone_follows_set(zone, old_f);
            break;
        case BRIDGE_COMMAND_RESUME:
            zone_follows_set(zone, old_f);
            break;
        default:
            break;
    }
    return false;
}

/* --- What is shown, and its layout ---------------------------------------------- */
bool bridge_zone_is_shown(size_t i) {
    if (i >= BRIDGE_ZONES_MAX || !zone_list[i].used) {
        return false;
    }
    for (uint8_t d = 0; d < BRIDGE_DEVICES_MAX; d++) {
        if (bridge_device_get(d)->zone == zone_list[i].zone
            && bridge_device_get(d)->kind != BRIDGE_KIND_NONE) {
            return true;
        }
    }
    return false;
}

#define LAYOUT_DEVS (2u + 2u * BRIDGE_ZONES_MAX)

void zone_layout_save(uint8_t out[ZONE_LAYOUT_LEN]) {
    out[0] = ZONE_LAYOUT_VERSION;
    out[1] = hot_water.used ? 1u : 0u;
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        out[2u + 2u * i] = zone_list[i].zone;
        out[3u + 2u * i] = (uint8_t)((zone_list[i].gen & 1u) | (zone_list[i].used ? 2u : 0u));
    }
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        out[LAYOUT_DEVS + 2u * i]      = bridge_device_get(i)->zone;
        out[LAYOUT_DEVS + 1u + 2u * i] = bridge_device_get(i)->kind;
    }
}

bool zone_layout_load(const uint8_t *in, size_t len) {
    if (len != ZONE_LAYOUT_LEN || in[0] != ZONE_LAYOUT_VERSION || in[1] > 1u) {
        return false;
    }
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        uint8_t z = in[2u + 2u * i], f = in[3u + 2u * i];
        if (z > BRIDGE_ZONE_NUMBER_MAX || f > 3u || ((f & 2u) && z == 0)) {
            return false;
        }
        for (size_t j = 0; j < i; j++) { /* a zone in one slot only */
            if (z != 0 && in[2u + 2u * j] == z) {
                return false;
            }
        }
    }
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        if (in[LAYOUT_DEVS + 2u * i] > BRIDGE_ZONE_NUMBER_MAX
            || in[LAYOUT_DEVS + 1u + 2u * i] > BRIDGE_KIND_RECEIVER) {
            return false;
        }
    }
    if (in[1]) {
        zone_hot_water_add();
    }
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        uint8_t z = in[2u + 2u * i], f = in[3u + 2u * i];
        if (f & 2u) {
            char name[BRIDGE_ZONE_NAME_MAX];
            snprintf(name, sizeof name, "Zone %u", (unsigned)z);
            zone_slot_init(&zone_list[i], z, f & 1u);
            zone_name_set(&zone_list[i], name);
        } else {
            zone_list[i].zone = z; /* remembered for the slot's generation */
            zone_list[i].gen  = f & 1u;
        }
    }
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        uint8_t z = in[LAYOUT_DEVS + 2u * i];
        if (z != 0 && zone_ensure(z) == NULL) {
            z = 0;
        }
        device_zone_set(i, z, (enum bridge_device_kind)in[LAYOUT_DEVS + 1u + 2u * i]);
    }
    return true;
}

uint32_t bridge_layout_hash_get(void) {
    /* Each zone shown, by slot: its slot, zone, generation and name; then
     * each device shown, by slot: its slot, kind, name (which holds its
     * zone's name and its number in the zone) and serial; then the hot
     * water. One at a time, each record starting with the hash so far, so
     * no buffer holds them all. */
    uint8_t  rec[4u + 2u + BRIDGE_DEVICE_NAME_MAX + 8u];
    uint32_t h = 0;
    for (uint8_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        if (bridge_zone_is_shown(i)) {
            memset(rec, 0, sizeof rec);
            memcpy(rec, &h, 4);
            rec[4] = i;
            rec[5] = zone_list[i].zone;
            rec[6] = zone_list[i].gen;
            memcpy(rec + 7, zone_list[i].name, BRIDGE_ZONE_NAME_MAX);
            h = bridge_crc32(rec, sizeof rec);
        }
    }
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        if (bridge_device_is_shown(i)) {
            memset(rec, 0, sizeof rec);
            memcpy(rec, &h, 4);
            rec[4] = i;
            rec[5] = bridge_device_get(i)->kind;
            bridge_device_name_get(i, (char *)rec + 6, BRIDGE_DEVICE_NAME_MAX);
            device_slot_serial_get(i, rec + 6 + BRIDGE_DEVICE_NAME_MAX);
            h = bridge_crc32(rec, sizeof rec);
        }
    }
    memcpy(rec, &h, 4);
    rec[4] = hot_water.used;
    return bridge_crc32(rec, 5);
}
