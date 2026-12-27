/* The devices (bridge/model/device.h).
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

#include "bridge_internal.h"
#include "model/device_slot.h"
#include "model/zone.h"

#include <stdio.h>
#include <string.h>

static struct bridge_device device_list[BRIDGE_DEVICES_MAX];
static uint32_t             period; /* now_s / DEVICE_BATTERY_PERIOD_S of the last tick */
static bool                 ticked;
/* Seconds and 1 of the last message; of a device that has not spoken, of when it was first missed;
 * 0 for neither. */
static uint32_t heard[BRIDGE_DEVICES_MAX];
static uint64_t spoke;  /* a bit for each that has spoken since the start */
static uint32_t minute; /* of the last look for quiet ones, and 1 */
_Static_assert(sizeof device_list == 12u * BRIDGE_DEVICES_MAX, "12 bytes a device");

void device_reset(void) {
    memset(device_list, 0, sizeof device_list);
    memset(heard, 0, sizeof heard);
    spoke  = 0;
    minute = 0;
    for (size_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        device_list[i].demand = BRIDGE_DEMAND_NONE;
    }
    period = 0;
    ticked = false;
}

const struct bridge_device *bridge_device_get(uint8_t dev) {
    return dev < BRIDGE_DEVICES_MAX ? &device_list[dev] : NULL;
}

static void battery_eval(struct bridge_device *d, uint8_t before);

bool device_zone_set(uint8_t dev, uint8_t zone, enum bridge_device_kind kind) {
    if (dev >= BRIDGE_DEVICES_MAX) {
        return false;
    }
    uint8_t was           = device_list[dev].zone;
    uint8_t before        = bridge_device_battery_get(dev);
    device_list[dev].zone = zone;
    device_list[dev].kind = (uint8_t)kind;
    battery_eval(&device_list[dev], before); /* the kind gives the cells */
    zone_climate_update(was);
    zone_climate_update(zone);
    return true;
}

bool device_clear(uint8_t dev) {
    if (dev >= BRIDGE_DEVICES_MAX) {
        return false;
    }
    uint8_t was = device_list[dev].zone;
    memset(&device_list[dev], 0, sizeof device_list[dev]);
    device_list[dev].demand = BRIDGE_DEMAND_NONE;
    heard[dev]              = 0;
    spoke &= ~(1ull << dev);
    zone_climate_update(was);
    return true;
}

static void reach_set(uint8_t dev, enum bridge_reach reach) {
    struct bridge_device *d = &device_list[dev];
    if (d->reach != (uint8_t)reach) {
        d->reach = (uint8_t)reach;
        d->changed |= BRIDGE_CHANGE_REACH;
        zone_climate_update(d->zone);
    }
}

void device_heard(uint8_t dev, uint32_t now_s) {
    if (dev < BRIDGE_DEVICES_MAX) {
        heard[dev] = now_s + 1u;
        spoke |= 1ull << dev;
        reach_set(dev, BRIDGE_REACH_HEARD);
    }
}

void device_reach_update(uint32_t now_s) {
    if (minute == now_s / 60u + 1u) {
        return;
    }
    minute = now_s / 60u + 1u;
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        const bool has_spoken = (spoke >> i & 1u) != 0;
        if (!has_spoken && device_list[i].kind == BRIDGE_KIND_NONE) {
            heard[i] = 0; /* no device, or nothing known of it: none is missed */
        } else if (heard[i] == 0) {
            heard[i] = now_s + 1u;
        } else if (now_s + 1u - heard[i] >= BRIDGE_QUIET_S) {
            reach_set(i, BRIDGE_REACH_QUIET);
        }
    }
}

bool device_heard_get(uint8_t dev, uint32_t now_s, uint32_t *ago_s) {
    const bool known = dev < BRIDGE_DEVICES_MAX && (spoke >> dev & 1u) != 0;
    *ago_s           = known ? now_s + 1u - heard[dev] : 0u;
    return known;
}

/* --- Readings ------------------------------------------------------------------- */
/* A reading that changes, or the first, which counts as a change even when
 * it reads 0: it has read 0 until then. */
#define READING(dev, field, v, has, bit)                \
    do {                                                \
        if ((dev) >= BRIDGE_DEVICES_MAX) {              \
            return false;                               \
        }                                               \
        struct bridge_device *d_ = &device_list[dev];   \
        if (d_->field != (v) || !(d_->flags & (has))) { \
            d_->field = (v);                            \
            d_->flags |= (has);                         \
            d_->changed |= (bit);                       \
            zone_climate_update(d_->zone);              \
        }                                               \
        return true;                                    \
    } while (0)

bool device_temp_set(uint8_t dev, int16_t c100) {
    READING(dev, temp_c100, c100, BRIDGE_DEVICE_HAS_TEMP, BRIDGE_CHANGE_TEMP);
}

bool device_humidity_set(uint8_t dev, uint16_t p100) {
    READING(dev, humidity_p100, p100, BRIDGE_DEVICE_HAS_HUMIDITY, BRIDGE_CHANGE_HUMIDITY);
}

bool device_demand_set(uint8_t dev, uint8_t pct) {
    if (dev >= BRIDGE_DEVICES_MAX) {
        return false;
    }
    device_list[dev].demand = pct < 100u ? pct : 100u;
    zone_climate_update(device_list[dev].zone);
    return true;
}

/* --- Battery -------------------------------------------------------------------- */
static unsigned cells(uint8_t kind) {
    return kind == BRIDGE_KIND_VALVE                                  ? 2u
           : (kind == BRIDGE_KIND_WALL || kind == BRIDGE_KIND_SENSOR) ? 3u
                                                                      : 0u;
}

static unsigned level_mv(const struct bridge_device *d) {
    unsigned u = d->battery[0] > d->battery[1] ? d->battery[0] : d->battery[1];
    return u * DEVICE_BATTERY_UNIT_MV;
}

uint8_t bridge_device_battery_get(uint8_t dev) {
    if (dev >= BRIDGE_DEVICES_MAX) {
        return 0;
    }
    const struct bridge_device *d = &device_list[dev];
    unsigned                    c = cells(d->kind), mv = level_mv(d);
    if (c == 0u || mv == 0u) {
        return (d->flags & BRIDGE_DEVICE_LOW) ? 0u : 100u;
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
static void battery_eval(struct bridge_device *d, uint8_t before) {
    unsigned c = cells(d->kind), mv = level_mv(d);
    uint8_t  f = d->flags;
    if (c == 0u || mv == 0u) {
        f &= (uint8_t)~BRIDGE_DEVICE_VOLT_LOW;
    } else if (f & BRIDGE_DEVICE_VOLT_LOW) {
        if (mv >= c * (DEVICE_BATTERY_EMPTY_MV + DEVICE_BATTERY_HYST_MV)) {
            f &= (uint8_t)~BRIDGE_DEVICE_VOLT_LOW;
        }
    } else if (mv < c * DEVICE_BATTERY_EMPTY_MV) {
        f |= BRIDGE_DEVICE_VOLT_LOW;
    }
    f                = (uint8_t)((f & (BRIDGE_DEVICE_VOLT_LOW | BRIDGE_DEVICE_MOTOR_LOW))
                                     ? f | BRIDGE_DEVICE_LOW
                                     : f & ~BRIDGE_DEVICE_LOW);
    bool low_changed = (f ^ d->flags) & BRIDGE_DEVICE_LOW;
    d->flags         = f;
    if (low_changed || bridge_device_battery_get((uint8_t)(d - device_list)) != before) {
        d->changed |= BRIDGE_CHANGE_BATTERY;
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
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        struct bridge_device *d = &device_list[i];
        if (d->battery[0] != 0u) {
            uint8_t before = bridge_device_battery_get(i);
            d->battery[1]  = d->battery[0];
            d->battery[0]  = 0;
            battery_eval(d, before);
        }
    }
}

bool device_battery_set(uint8_t dev, uint16_t mv, uint32_t now_s) {
    if (dev >= BRIDGE_DEVICES_MAX) {
        return false;
    }
    device_battery_update(now_s);
    unsigned u = mv / DEVICE_BATTERY_UNIT_MV;
    if (u == 0u) {
        return true; /* no reading (freedo tado/battery.go:17) */
    }
    struct bridge_device *d      = &device_list[dev];
    uint8_t               before = bridge_device_battery_get(dev);
    u                            = u < 255u ? u : 255u;
    if (u > d->battery[0]) {
        d->battery[0] = (uint8_t)u;
    }
    battery_eval(d, before);
    return true;
}

bool device_fault_set(uint8_t dev, uint32_t word) {
    if (dev >= BRIDGE_DEVICES_MAX) {
        return false;
    }
    struct bridge_device *d      = &device_list[dev];
    uint8_t               before = bridge_device_battery_get(dev);
    switch ((word & 0xF800u) >> 11) {
        case 13: /* the voltage under motor load read 2149 mV or less twice */
        case 5:
            d->flags |= BRIDGE_DEVICE_MOTOR_LOW;
            break;
        case 7: /* a move refused: keeps the mark, sets none (also a driver not ready) */
            break;
        default:
            d->flags &= (uint8_t)~BRIDGE_DEVICE_MOTOR_LOW;
            break;
    }
    battery_eval(d, before);
    return true;
}

/* --- Serial --------------------------------------------------------------------- */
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
    if (dev >= BRIDGE_DEVICES_MAX || n < 11u || n > 13u) {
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
    device_slot_serial_get(dev, kept);
    if (memcmp(kept, packed, 8) == 0) {
        return false;
    }
    device_slot_serial_set(dev, packed);
    return true;
}

bool bridge_device_serial_get(uint8_t dev, char *buf, size_t n) {
    if (n == 0) {
        return false;
    }
    buf[0] = '\0';
    if (dev >= BRIDGE_DEVICES_MAX) {
        return false;
    }
    uint8_t  packed[8];
    uint64_t v = 0;
    device_slot_serial_get(dev, packed);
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

/* --- What is shown -------------------------------------------------------------- */
bool bridge_device_is_shown(uint8_t dev) {
    return dev < BRIDGE_DEVICES_MAX && device_list[dev].kind != BRIDGE_KIND_NONE
           && bridge_zone_get(device_list[dev].zone) != NULL;
}

uint8_t bridge_device_changes_take(uint8_t dev) {
    if (!bridge_device_is_shown(dev)) {
        return 0;
    }
    uint8_t c                = device_list[dev].changed;
    device_list[dev].changed = 0;
    return c;
}

static const char *label(uint8_t kind) {
    switch (kind) {
        case BRIDGE_KIND_VALVE:
            return "valve";
        case BRIDGE_KIND_WALL:
            return "wall thermostat";
        case BRIDGE_KIND_SENSOR:
            return "sensor";
        case BRIDGE_KIND_RECEIVER:
            return "wireless receiver";
        default:
            return "";
    }
}

const char *bridge_device_model_get(uint8_t dev) {
    switch (dev < BRIDGE_DEVICES_MAX ? device_list[dev].kind : BRIDGE_KIND_NONE) {
        case BRIDGE_KIND_VALVE:
            return "Smart Radiator Thermostat";
        case BRIDGE_KIND_WALL:
            return "Smart Thermostat";
        case BRIDGE_KIND_SENSOR:
            return "Wireless Temperature Sensor";
        case BRIDGE_KIND_RECEIVER:
            return "Wireless Receiver";
        default:
            return "Device";
    }
}

void bridge_device_name_get(uint8_t dev, char *buf, size_t n) {
    if (n == 0) {
        return;
    }
    buf[0] = '\0';
    if (!bridge_device_is_shown(dev)) {
        return;
    }
    /* Devices of one kind in one zone are numbered in slot order, which
     * never changes (src/devlist.h): the first has no number. */
    unsigned same = 1;
    for (uint8_t i = 0; i < dev; i++) {
        same += device_list[i].zone == device_list[dev].zone
                && device_list[i].kind == device_list[dev].kind;
    }
    char sn[BRIDGE_SERIAL_MAX];
    if (bridge_device_serial_get(dev, sn, sizeof sn)) {
        snprintf(buf, n, "tado %s %s", bridge_device_model_get(dev), sn);
        return;
    }
    const char *zone_name = bridge_zone_get(device_list[dev].zone)->name;
    if (same == 1) {
        snprintf(buf, n, "%s %s", zone_name, label(device_list[dev].kind));
    } else {
        snprintf(buf, n, "%s %s %u", zone_name, label(device_list[dev].kind), same);
    }
}
