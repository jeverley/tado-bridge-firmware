/* The rooms, their devices and the hot water (framework/model/device.h).
 *
 * The battery level and low battery rules are ported from freedo:
 * tado/battery.go and tado/config.go:298-349 (noteBattery, batteryLevel,
 * evalLowBattery, motorLowVoltage, BatteryPct; freedo 2f598cc).
 * Copyright 2026 The freedo contributors. Licensed under the Apache License,
 * Version 2.0; see https://www.apache.org/licenses/LICENSE-2.0. Changes for
 * this project: C, no allocation; the highest reading of this 3 h period
 * and the last in place of the last 3 h, in 20 mV steps; a device not
 * heard keeps its level; the thresholds are fixed, not options. */
#include "model/device.h"
#include "framework_internal.h"
#include "model/devices.h"
#include "model/model_internal.h"
#include "model/zone.h"

#include <stdio.h>
#include <string.h>

struct local_zone      zone_list[LOCAL_ZONES_MAX];
struct local_device    device_list[LOCAL_DEVICES_MAX];
struct local_hot_water hot_water;
static uint32_t        period; /* now_s / DEVICE_BATTERY_PERIOD_S of the last tick */
static bool            ticked;
_Static_assert(sizeof device_list == 12u * LOCAL_DEVICES_MAX, "12 bytes a device");

void model_reset(void) {
    memset(zone_list, 0, sizeof zone_list);
    memset(device_list, 0, sizeof device_list);
    for (size_t i = 0; i < LOCAL_DEVICES_MAX; i++) {
        device_list[i].demand = LOCAL_DEMAND_NONE;
    }
    memset(&hot_water, 0, sizeof hot_water);
    period = 0;
    ticked = false;
}

/* --- Rooms ------------------------------------------------------------------------ */
struct local_zone *zone_find(uint8_t zone) {
    for (size_t i = 0; zone != 0 && i < LOCAL_ZONES_MAX; i++) {
        if (zone_list[i].used && zone_list[i].zone == zone) {
            return &zone_list[i];
        }
    }
    return NULL;
}

static bool has_devices(uint8_t zone) {
    for (size_t i = 0; i < LOCAL_DEVICES_MAX; i++) {
        if (device_list[i].zone == zone) {
            return true;
        }
    }
    return false;
}

/* The slot for a new room: a free one that last held this zone, so it
 * keeps its generation; else a free one never used; else any free one;
 * else a room with no device, given up. */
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

void zone_slot_init(struct local_zone *r, uint8_t zone, uint8_t gen) {
    memset(r, 0, sizeof *r);
    r->used        = true;
    r->zone        = zone;
    r->gen         = gen;
    r->heat        = true;
    r->target_c100 = 2000; /* until the first report */
    r->measuring   = LOCAL_DEVICE_NONE;
}

void zone_name_set(struct local_zone *r, const char *name) {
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
        /* Another zone's slot: the local protocol must not give this room
         * the old one's identity. */
        uint8_t gen = (r->zone != 0 && r->zone != zone) ? (uint8_t)(r->gen ^ 1u) : r->gen;
        zone_slot_init(r, zone, gen);
        zone_name_set(r, name);
        zone_climate_update(r); /* devices may have reported the zone before its room came */
        return r;
    }
    zone_name_set(r, name);
    return r;
}

void zone_remove(uint8_t zone) {
    struct local_zone *r = zone_find(zone);
    if (r) {
        r->used = false;
        r->gen ^= 1u;
    }
}

const struct local_zone *local_zone_get(uint8_t zone) {
    return zone_find(zone);
}

const struct local_zone *local_zone_slot_get(size_t i) {
    return i < LOCAL_ZONES_MAX ? &zone_list[i] : NULL;
}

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
    zone_climate_update(r);
    return true;
}

bool zone_temp_set(uint8_t zone, int16_t c100) {
    struct local_zone *r = zone_find(zone);
    if (r == NULL) {
        return false;
    }
    r->zone_temp_c100 = c100;
    r->flags |= LOCAL_ZONE_HAS_ZONE_TEMP;
    zone_climate_update(r);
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

/* --- Devices ---------------------------------------------------------------------- */
static void fold(uint8_t zone) {
    zone_climate_update(zone_find(zone));
}

static void battery_eval(struct local_device *d, uint8_t before);

bool device_zone_set(uint8_t dev, uint8_t zone, enum local_device_kind kind) {
    if (dev >= LOCAL_DEVICES_MAX) {
        return false;
    }
    uint8_t was           = device_list[dev].zone;
    uint8_t before        = local_device_battery_get(dev);
    device_list[dev].zone = zone;
    device_list[dev].kind = (uint8_t)kind;
    battery_eval(&device_list[dev], before); /* the kind gives the cells */
    fold(was);
    fold(zone);
    return true;
}

bool device_clear(uint8_t dev) {
    if (dev >= LOCAL_DEVICES_MAX) {
        return false;
    }
    uint8_t was = device_list[dev].zone;
    memset(&device_list[dev], 0, sizeof device_list[dev]);
    device_list[dev].demand = LOCAL_DEMAND_NONE;
    fold(was);
    return true;
}

const struct local_device *local_device_get(uint8_t dev) {
    return dev < LOCAL_DEVICES_MAX ? &device_list[dev] : NULL;
}

/* A reading that changes, or the first, which counts as a change even when
 * it reads 0: it has read 0 until then. */
#define READING(dev, field, v, has, bit)                \
    do {                                                \
        if ((dev) >= LOCAL_DEVICES_MAX) {               \
            return false;                               \
        }                                               \
        struct local_device *d_ = &device_list[dev];    \
        if (d_->field != (v) || !(d_->flags & (has))) { \
            d_->field = (v);                            \
            d_->flags |= (has);                         \
            d_->changed |= (bit);                       \
            fold(d_->zone);                             \
        }                                               \
        return true;                                    \
    } while (0)

bool device_temp_set(uint8_t dev, int16_t c100) {
    READING(dev, temp_c100, c100, LOCAL_DEVICE_HAS_TEMP, LOCAL_CHANGE_TEMP);
}

bool device_humidity_set(uint8_t dev, uint16_t p100) {
    READING(dev, humidity_p100, p100, LOCAL_DEVICE_HAS_HUMIDITY, LOCAL_CHANGE_HUMIDITY);
}

/* --- Battery (framework/model/device.h) --- */
static unsigned cells(uint8_t kind) {
    return kind == LOCAL_KIND_VALVE                                 ? 2u
           : (kind == LOCAL_KIND_WALL || kind == LOCAL_KIND_SENSOR) ? 3u
                                                                    : 0u;
}

static unsigned level_mv(const struct local_device *d) {
    unsigned u = d->battery[0] > d->battery[1] ? d->battery[0] : d->battery[1];
    return u * DEVICE_BATTERY_UNIT_MV;
}

uint8_t local_device_battery_get(uint8_t dev) {
    if (dev >= LOCAL_DEVICES_MAX) {
        return 0;
    }
    const struct local_device *d = &device_list[dev];
    unsigned                   c = cells(d->kind), mv = level_mv(d);
    if (c == 0u || mv == 0u) {
        return (d->flags & LOCAL_DEVICE_LOW) ? 0u : 100u;
    }
    unsigned empty = c * DEVICE_BATTERY_EMPTY_MV,
             span  = c * (DEVICE_BATTERY_FULL_MV - DEVICE_BATTERY_EMPTY_MV);
    if (mv <= empty) {
        return 0;
    }
    unsigned pct = (mv - empty) * 100u / span;
    return (uint8_t)(pct < 100u ? pct : 100u);
}

/* The low mark from the level, with its hysteresis, and the change bit if
 * what is read changes. `before` is the percentage before. */
static void battery_eval(struct local_device *d, uint8_t before) {
    unsigned c = cells(d->kind), mv = level_mv(d);
    uint8_t  f = d->flags;
    if (c == 0u || mv == 0u) {
        f &= (uint8_t)~LOCAL_DEVICE_VOLT_LOW;
    } else if (f & LOCAL_DEVICE_VOLT_LOW) {
        if (mv >= c * (DEVICE_BATTERY_EMPTY_MV + DEVICE_BATTERY_HYST_MV)) {
            f &= (uint8_t)~LOCAL_DEVICE_VOLT_LOW;
        }
    } else if (mv < c * DEVICE_BATTERY_EMPTY_MV) {
        f |= LOCAL_DEVICE_VOLT_LOW;
    }
    f = (uint8_t)((f & (LOCAL_DEVICE_VOLT_LOW | LOCAL_DEVICE_MOTOR_LOW)) ? f | LOCAL_DEVICE_LOW
                                                                         : f & ~LOCAL_DEVICE_LOW);
    bool low_changed = (f ^ d->flags) & LOCAL_DEVICE_LOW;
    d->flags         = f;
    if (low_changed || local_device_battery_get((uint8_t)(d - device_list)) != before) {
        d->changed |= LOCAL_CHANGE_BATTERY;
    }
}

void device_battery_update(uint32_t now_s) {
    uint32_t p = now_s / DEVICE_BATTERY_PERIOD_S;
    if (!ticked) {
        ticked = true;
        period = p;
        return;
    }
    if (p == period) {
        return;
    }
    period = p;
    /* A device heard in the period ending keeps its peak as the last
     * period's; one not heard keeps what it had, so a level never goes
     * blank. */
    for (uint8_t i = 0; i < LOCAL_DEVICES_MAX; i++) {
        struct local_device *d = &device_list[i];
        if (d->battery[0] != 0u) {
            uint8_t before = local_device_battery_get(i);
            d->battery[1]  = d->battery[0];
            d->battery[0]  = 0;
            battery_eval(d, before);
        }
    }
}

bool device_battery_set(uint8_t dev, uint16_t mv, uint32_t now_s) {
    if (dev >= LOCAL_DEVICES_MAX) {
        return false;
    }
    device_battery_update(now_s);
    unsigned u = mv / DEVICE_BATTERY_UNIT_MV;
    if (u == 0u) {
        return true; /* no reading (freedo tado/battery.go:17) */
    }
    struct local_device *d      = &device_list[dev];
    uint8_t              before = local_device_battery_get(dev);
    u                           = u < 255u ? u : 255u;
    if (u > d->battery[0]) {
        d->battery[0] = (uint8_t)u;
    }
    battery_eval(d, before);
    return true;
}

bool device_fault_set(uint8_t dev, uint32_t word) {
    if (dev >= LOCAL_DEVICES_MAX) {
        return false;
    }
    struct local_device *d      = &device_list[dev];
    uint8_t              before = local_device_battery_get(dev);
    switch ((word & 0xF800u) >> 11) {
        case 13: /* the voltage under motor load read 2149 mV or less twice */
        case 5:
            d->flags |= LOCAL_DEVICE_MOTOR_LOW;
            break;
        case 7: /* a move refused: keeps the mark, sets none (also a driver not ready) */
            break;
        default:
            d->flags &= (uint8_t)~LOCAL_DEVICE_MOTOR_LOW;
            break;
    }
    battery_eval(d, before);
    return true;
}

bool device_demand_set(uint8_t dev, uint8_t pct) {
    if (dev >= LOCAL_DEVICES_MAX) {
        return false;
    }
    device_list[dev].demand = pct < 100u ? pct : 100u;
    fold(device_list[dev].zone);
    return true;
}

/* --- Serial --- */
/* Packed in 62 bits, little endian: the prefix in 3 bits (1 VA, 2 RU,
 * 3 SU, 4 BP; 5 to 7 left for others), the length after it less 9 in 2,
 * then the rest in base 36, which 11 places fill to under 2^57. 0 is no
 * serial. */
static const char prefixes[4][3] = {"VA", "RU", "SU", "BP"};
#define PREFIXES (sizeof prefixes / sizeof prefixes[0])

static int digit36(char c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'Z' ? c - 'A' + 10 : -1;
}

bool device_serial_set(uint8_t dev, const char *serial) {
    size_t n = serial ? strlen(serial) : 0u;
    if (dev >= LOCAL_DEVICES_MAX || n < 11u || n > 13u) {
        return false;
    }
    uint64_t prefix = 0;
    for (unsigned i = 0; i < PREFIXES; i++) {
        prefix = strncmp(serial, prefixes[i], 2) == 0 ? i + 1u : prefix;
    }
    if (prefix == 0) {
        return false;
    }
    uint64_t body = 0;
    for (size_t i = n; i-- > 2u;) {
        int d = digit36(serial[i]);
        if (d < 0) {
            return false;
        }
        body = body * 36u + (uint64_t)d;
    }
    uint64_t v = prefix | (uint64_t)(n - 11u) << 3 | body << 5;
    uint8_t  packed[8], kept[8];
    for (size_t i = 0; i < 8u; i++) {
        packed[i] = (uint8_t)(v >> (8u * i));
    }
    device_packed_serial_get(dev, kept);
    if (memcmp(kept, packed, 8) == 0) {
        return false;
    }
    device_packed_serial_set(dev, packed);
    return true;
}

bool local_device_serial_get(uint8_t dev, char *buf, size_t n) {
    if (n == 0) {
        return false;
    }
    buf[0] = '\0';
    if (dev >= LOCAL_DEVICES_MAX) {
        return false;
    }
    uint8_t  packed[8];
    uint64_t v = 0;
    device_packed_serial_get(dev, packed);
    for (size_t i = 0; i < 8u; i++) {
        v |= (uint64_t)packed[i] << (8u * i);
    }
    unsigned prefix = (unsigned)(v & 7u), len = 9u + (unsigned)(v >> 3 & 3u);
    if (prefix == 0 || prefix > PREFIXES || len > 11u || n < 2u + len + 1u) {
        return false;
    }
    memcpy(buf, prefixes[prefix - 1u], 2);
    uint64_t body = v >> 5;
    for (unsigned i = 0; i < len; i++) {
        unsigned d  = (unsigned)(body % 36u);
        buf[2u + i] = (char)(d < 10u ? '0' + d : 'A' + d - 10u);
        body /= 36u;
    }
    buf[2u + len] = '\0';
    return true;
}

uint8_t local_device_changes_take(uint8_t dev) {
    if (!local_device_is_shown(dev)) {
        return 0;
    }
    uint8_t c                = device_list[dev].changed;
    device_list[dev].changed = 0;
    return c;
}

/* --- Hot water -------------------------------------------------------------------- */
void zone_hot_water_add(void) {
    hot_water.used = true;
}

/* --- Layout ----------------------------------------------------------------------- */
struct local_zone *zone_ensure(uint8_t zone) {
    struct local_zone *r = zone_find(zone);
    if (r == NULL && zone != 0 && zone <= LOCAL_ZONE_NUMBER_MAX) {
        char name[LOCAL_ZONE_NAME_MAX];
        snprintf(name, sizeof name, "Room %u", (unsigned)zone);
        r = zone_add(zone, name);
    }
    return r;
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

/* --- Commands --------------------------------------------------------------------- */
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
