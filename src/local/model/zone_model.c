/* The rooms, their devices and the hot water (src/local/model/zone_model.h).
 *
 * The battery level and low battery rules are ported from freedo:
 * tado/battery.go and tado/config.go:298-349 (noteBattery, batteryLevel,
 * evalLowBattery, motorLowVoltage, BatteryPct; freedo 2f598cc).
 * Copyright 2026 The freedo contributors. Licensed under the Apache License,
 * Version 2.0; see https://www.apache.org/licenses/LICENSE-2.0. Changes for
 * this project: C, no allocation; the highest reading of this 3 h period
 * and the last in place of the last 3 h, in 20 mV steps; a device not
 * heard keeps its level; the thresholds are fixed, not options. */
#include "zone_model.h"
#include "devices.h"
#include "local/framework_internal.h"
#include "zone_internal.h"
#include "zone_view.h"

#include <stdio.h>
#include <string.h>

struct zone_room      zone_rooms[ZONE_ROOMS_MAX];
struct zone_device    zone_devs[ZONE_DEVICES_MAX];
struct zone_hot_water zone_hw;
static uint32_t       period; /* now_s / ZONE_BATTERY_PERIOD_S of the last tick */
static bool           ticked;
_Static_assert(sizeof zone_devs == 12u * ZONE_DEVICES_MAX, "12 bytes a device");

void zone_model_reset(void) {
    memset(zone_rooms, 0, sizeof zone_rooms);
    memset(zone_devs, 0, sizeof zone_devs);
    for (size_t i = 0; i < ZONE_DEVICES_MAX; i++) {
        zone_devs[i].demand = ZONE_DEMAND_NONE;
    }
    memset(&zone_hw, 0, sizeof zone_hw);
    period = 0;
    ticked = false;
}

/* --- Rooms ------------------------------------------------------------------------ */
struct zone_room *zone_find(uint8_t zone) {
    for (size_t i = 0; zone != 0 && i < ZONE_ROOMS_MAX; i++) {
        if (zone_rooms[i].used && zone_rooms[i].zone == zone) {
            return &zone_rooms[i];
        }
    }
    return NULL;
}

static bool has_devices(uint8_t zone) {
    for (size_t i = 0; i < ZONE_DEVICES_MAX; i++) {
        if (zone_devs[i].zone == zone) {
            return true;
        }
    }
    return false;
}

/* The slot for a new room: a free one that last held this zone, so it
 * keeps its generation; else a free one never used; else any free one;
 * else a room with no device, given up. */
static struct zone_room *slot_for(uint8_t zone) {
    struct zone_room *never = NULL, *any = NULL;
    for (size_t i = 0; i < ZONE_ROOMS_MAX; i++) {
        struct zone_room *r = &zone_rooms[i];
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
    for (size_t i = 0; i < ZONE_ROOMS_MAX; i++) {
        if (!has_devices(zone_rooms[i].zone)) {
            return &zone_rooms[i];
        }
    }
    return NULL;
}

void zone_take_slot(struct zone_room *r, uint8_t zone, uint8_t gen) {
    memset(r, 0, sizeof *r);
    r->used          = true;
    r->zone          = zone;
    r->gen           = gen;
    r->heat          = true;
    r->setpoint_c100 = 2000; /* until the first report */
    r->measuring     = ZONE_DEV_NONE;
}

void zone_set_name(struct zone_room *r, const char *name) {
    size_t n = strlen(name);
    n        = n < ZONE_NAME_MAX - 1u ? n : ZONE_NAME_MAX - 1u;
    memset(r->name, 0, sizeof r->name);
    memcpy(r->name, name, n);
}

struct zone_room *zone_model_room_add(uint8_t zone, const char *name) {
    if (zone == 0 || zone > ZONE_NUM_MAX) {
        return NULL;
    }
    struct zone_room *r = zone_find(zone);
    if (r == NULL) {
        r = slot_for(zone);
        if (r == NULL) {
            return NULL;
        }
        /* Another zone's slot: the local protocol must not give this room
         * the old one's identity. */
        uint8_t gen = (r->zone != 0 && r->zone != zone) ? (uint8_t)(r->gen ^ 1u) : r->gen;
        zone_take_slot(r, zone, gen);
        zone_set_name(r, name);
        zone_view_refresh(r); /* devices may have reported the zone before its room came */
        return r;
    }
    zone_set_name(r, name);
    return r;
}

void zone_model_room_remove(uint8_t zone) {
    struct zone_room *r = zone_find(zone);
    if (r) {
        r->used = false;
        r->gen ^= 1u;
    }
}

const struct zone_room *zone_model_room(uint8_t zone) {
    return zone_find(zone);
}

const struct zone_room *zone_model_slot(size_t i) {
    return i < ZONE_ROOMS_MAX ? &zone_rooms[i] : NULL;
}

#define SET(zone, field, v, bit)                \
    do {                                        \
        struct zone_room *r_ = zone_find(zone); \
        if (r_ == NULL) {                       \
            return false;                       \
        }                                       \
        if (r_->field != (v)) {                 \
            r_->field = (v);                    \
            r_->changed |= (bit);               \
        }                                       \
        return true;                            \
    } while (0)

bool zone_model_set_setpoint(uint8_t zone, int16_t c100) {
    SET(zone, setpoint_c100, c100, ZONE_CH_SETPOINT);
}

bool zone_model_set_mode(uint8_t zone, bool heat) {
    SET(zone, heat, heat, ZONE_CH_MODE);
}

bool zone_model_set_follows(uint8_t zone, bool follows) {
    SET(zone, follows, follows, ZONE_CH_MODE);
}

bool zone_model_set_measuring(uint8_t zone, uint8_t dev) {
    struct zone_room *r = zone_find(zone);
    if (r == NULL) {
        return false;
    }
    r->measuring = dev < ZONE_DEVICES_MAX ? dev : ZONE_DEV_NONE;
    zone_view_refresh(r);
    return true;
}

bool zone_model_set_zone_temp(uint8_t zone, int16_t c100) {
    struct zone_room *r = zone_find(zone);
    if (r == NULL) {
        return false;
    }
    r->zone_temp_c100 = c100;
    r->flags |= ZONE_ROOM_HAS_ZONE_TEMP;
    zone_view_refresh(r);
    return true;
}

uint8_t zone_model_take(size_t i) {
    if (i >= ZONE_ROOMS_MAX || !zone_rooms[i].used) {
        return 0;
    }
    uint8_t c             = zone_rooms[i].changed;
    zone_rooms[i].changed = 0;
    return c;
}

/* --- Devices ---------------------------------------------------------------------- */
static void fold(uint8_t zone) {
    zone_view_refresh(zone_find(zone));
}

static void battery_eval(struct zone_device *d, uint8_t before);

bool zone_model_device_set(uint8_t dev, uint8_t zone, enum zone_kind kind) {
    if (dev >= ZONE_DEVICES_MAX) {
        return false;
    }
    uint8_t was         = zone_devs[dev].zone;
    uint8_t before      = zone_model_device_battery_pct(dev);
    zone_devs[dev].zone = zone;
    zone_devs[dev].kind = (uint8_t)kind;
    battery_eval(&zone_devs[dev], before); /* the kind gives the cells */
    fold(was);
    fold(zone);
    return true;
}

bool zone_model_device_clear(uint8_t dev) {
    if (dev >= ZONE_DEVICES_MAX) {
        return false;
    }
    uint8_t was = zone_devs[dev].zone;
    memset(&zone_devs[dev], 0, sizeof zone_devs[dev]);
    zone_devs[dev].demand = ZONE_DEMAND_NONE;
    fold(was);
    return true;
}

const struct zone_device *zone_model_device(uint8_t dev) {
    return dev < ZONE_DEVICES_MAX ? &zone_devs[dev] : NULL;
}

/* A reading that changes, or the first, which counts as a change even when
 * it reads 0: it has read 0 until then. */
#define READING(dev, field, v, has, bit)                \
    do {                                                \
        if ((dev) >= ZONE_DEVICES_MAX) {                \
            return false;                               \
        }                                               \
        struct zone_device *d_ = &zone_devs[dev];       \
        if (d_->field != (v) || !(d_->flags & (has))) { \
            d_->field = (v);                            \
            d_->flags |= (has);                         \
            d_->changed |= (bit);                       \
            fold(d_->zone);                             \
        }                                               \
        return true;                                    \
    } while (0)

bool zone_model_device_temp(uint8_t dev, int16_t c100) {
    READING(dev, temp_c100, c100, ZONE_DEV_HAS_TEMP, ZONE_CH_TEMP);
}

bool zone_model_device_humidity(uint8_t dev, uint16_t p100) {
    READING(dev, humidity_p100, p100, ZONE_DEV_HAS_HUMIDITY, ZONE_CH_HUMIDITY);
}

/* --- Battery (src/local/model/zone_model.h) --- */
static unsigned cells(uint8_t kind) {
    return kind == ZONE_KIND_VALVE                                ? 2u
           : (kind == ZONE_KIND_WALL || kind == ZONE_KIND_SENSOR) ? 3u
                                                                  : 0u;
}

static unsigned level_mv(const struct zone_device *d) {
    unsigned u = d->battery[0] > d->battery[1] ? d->battery[0] : d->battery[1];
    return u * ZONE_BATTERY_UNIT_MV;
}

uint8_t zone_model_device_battery_pct(uint8_t dev) {
    if (dev >= ZONE_DEVICES_MAX) {
        return 0;
    }
    const struct zone_device *d = &zone_devs[dev];
    unsigned                  c = cells(d->kind), mv = level_mv(d);
    if (c == 0u || mv == 0u) {
        return (d->flags & ZONE_DEV_LOW) ? 0u : 100u;
    }
    unsigned empty = c * ZONE_BATTERY_EMPTY_MV,
             span  = c * (ZONE_BATTERY_FULL_MV - ZONE_BATTERY_EMPTY_MV);
    if (mv <= empty) {
        return 0;
    }
    unsigned pct = (mv - empty) * 100u / span;
    return (uint8_t)(pct < 100u ? pct : 100u);
}

/* The low mark from the level, with its hysteresis, and the change bit if
 * what is read changes. `before` is the percentage before. */
static void battery_eval(struct zone_device *d, uint8_t before) {
    unsigned c = cells(d->kind), mv = level_mv(d);
    uint8_t  f = d->flags;
    if (c == 0u || mv == 0u) {
        f &= (uint8_t)~ZONE_DEV_VOLT_LOW;
    } else if (f & ZONE_DEV_VOLT_LOW) {
        if (mv >= c * (ZONE_BATTERY_EMPTY_MV + ZONE_BATTERY_HYST_MV)) {
            f &= (uint8_t)~ZONE_DEV_VOLT_LOW;
        }
    } else if (mv < c * ZONE_BATTERY_EMPTY_MV) {
        f |= ZONE_DEV_VOLT_LOW;
    }
    f = (uint8_t)((f & (ZONE_DEV_VOLT_LOW | ZONE_DEV_MOTOR_LOW)) ? f | ZONE_DEV_LOW
                                                                 : f & ~ZONE_DEV_LOW);
    bool low_changed = (f ^ d->flags) & ZONE_DEV_LOW;
    d->flags         = f;
    if (low_changed || zone_model_device_battery_pct((uint8_t)(d - zone_devs)) != before) {
        d->changed |= ZONE_CH_BATTERY;
    }
}

void zone_model_battery_tick(uint32_t now_s) {
    uint32_t p = now_s / ZONE_BATTERY_PERIOD_S;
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
    for (uint8_t i = 0; i < ZONE_DEVICES_MAX; i++) {
        struct zone_device *d = &zone_devs[i];
        if (d->battery[0] != 0u) {
            uint8_t before = zone_model_device_battery_pct(i);
            d->battery[1]  = d->battery[0];
            d->battery[0]  = 0;
            battery_eval(d, before);
        }
    }
}

bool zone_model_device_battery_mv(uint8_t dev, uint16_t mv, uint32_t now_s) {
    if (dev >= ZONE_DEVICES_MAX) {
        return false;
    }
    zone_model_battery_tick(now_s);
    unsigned u = mv / ZONE_BATTERY_UNIT_MV;
    if (u == 0u) {
        return true; /* no reading (freedo tado/battery.go:17) */
    }
    struct zone_device *d      = &zone_devs[dev];
    uint8_t             before = zone_model_device_battery_pct(dev);
    u                          = u < 255u ? u : 255u;
    if (u > d->battery[0]) {
        d->battery[0] = (uint8_t)u;
    }
    battery_eval(d, before);
    return true;
}

bool zone_model_device_fault_word(uint8_t dev, uint32_t word) {
    if (dev >= ZONE_DEVICES_MAX) {
        return false;
    }
    struct zone_device *d      = &zone_devs[dev];
    uint8_t             before = zone_model_device_battery_pct(dev);
    switch ((word & 0xF800u) >> 11) {
        case 13: /* the voltage under motor load read 2149 mV or less twice */
        case 5:
            d->flags |= ZONE_DEV_MOTOR_LOW;
            break;
        case 7: /* a move refused: keeps the mark, sets none (also a driver not ready) */
            break;
        default:
            d->flags &= (uint8_t)~ZONE_DEV_MOTOR_LOW;
            break;
    }
    battery_eval(d, before);
    return true;
}

bool zone_model_device_demand(uint8_t dev, uint8_t pct) {
    if (dev >= ZONE_DEVICES_MAX) {
        return false;
    }
    zone_devs[dev].demand = pct < 100u ? pct : 100u;
    fold(zone_devs[dev].zone);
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

bool zone_model_device_set_serial(uint8_t dev, const char *serial) {
    size_t n = serial ? strlen(serial) : 0u;
    if (dev >= ZONE_DEVICES_MAX || n < 11u || n > 13u) {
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
    device_serial_get(dev, kept);
    if (memcmp(kept, packed, 8) == 0) {
        return false;
    }
    device_serial_set(dev, packed);
    return true;
}

bool zone_model_device_serial(uint8_t dev, char *buf, size_t n) {
    if (n == 0) {
        return false;
    }
    buf[0] = '\0';
    if (dev >= ZONE_DEVICES_MAX) {
        return false;
    }
    uint8_t  packed[8];
    uint64_t v = 0;
    device_serial_get(dev, packed);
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

uint8_t zone_model_device_take(uint8_t dev) {
    if (!zone_view_device_shown(dev)) {
        return 0;
    }
    uint8_t c              = zone_devs[dev].changed;
    zone_devs[dev].changed = 0;
    return c;
}

/* --- Hot water -------------------------------------------------------------------- */
void zone_model_hot_water_add(void) {
    zone_hw.used = true;
}

/* --- Layout ----------------------------------------------------------------------- */
struct zone_room *zone_model_room_ensure(uint8_t zone) {
    struct zone_room *r = zone_find(zone);
    if (r == NULL && zone != 0 && zone <= ZONE_NUM_MAX) {
        char name[ZONE_NAME_MAX];
        snprintf(name, sizeof name, "Room %u", (unsigned)zone);
        r = zone_model_room_add(zone, name);
    }
    return r;
}

const struct zone_hot_water *zone_model_hot_water(void) {
    return zone_hw.used ? &zone_hw : NULL;
}

bool zone_model_set_hot_water(bool on) {
    if (!zone_hw.used) {
        return false;
    }
    if (zone_hw.on != on) {
        zone_hw.on = on;
        zone_hw.changed |= ZONE_CH_ON;
    }
    return true;
}

uint8_t zone_model_hot_water_take(void) {
    uint8_t c       = zone_hw.changed;
    zone_hw.changed = 0;
    return c;
}

/* --- Commands --------------------------------------------------------------------- */
bool zone_model_command(uint8_t zone, enum zone_command what, int32_t value) {
    /* The value before, put back if the framework cannot send the command, so
     * that a read gives what the devices still have. */
    const struct zone_room *r     = zone_model_room(zone);
    int16_t                 old_c = r ? r->setpoint_c100 : 0;
    bool                    old_h = r ? r->heat : false;
    bool                    old_f = r ? r->follows : false;
    bool                    old_w = zone_hw.on;
    bool                    ok;
    switch (what) {
        case ZONE_CMD_SETPOINT:
            ok = zone_model_set_setpoint(zone, (int16_t)value)
                 && zone_model_set_follows(zone, false);
            break;
        case ZONE_CMD_MODE:
            ok = zone_model_set_mode(zone, value != 0) && zone_model_set_follows(zone, false);
            break;
        case ZONE_CMD_HOT_WATER:
            ok = zone == 0 && zone_model_set_hot_water(value != 0);
            break;
        case ZONE_CMD_RESUME:
            ok = zone_model_set_follows(zone, true);
            break;
        default:
            ok = false;
            break;
    }
    if (!ok || framework_command(zone, what, value)) {
        return ok;
    }
    switch (what) {
        case ZONE_CMD_SETPOINT:
            zone_model_set_setpoint(zone, old_c);
            zone_model_set_follows(zone, old_f);
            break;
        case ZONE_CMD_MODE:
            zone_model_set_mode(zone, old_h);
            zone_model_set_follows(zone, old_f);
            break;
        case ZONE_CMD_RESUME:
            zone_model_set_follows(zone, old_f);
            break;
        default:
            zone_model_set_hot_water(old_w);
            break;
    }
    return false;
}
