#include "config/config_state.h"

#include "bridge.h"
#include "bridge_manage.h"
#include "config_page.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

struct text {
    char  *at;
    size_t n;
    size_t age_at, age_n; /* heard_s in it */
};

static void add(struct text *t, const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    const int k = vsnprintf(t->at + t->n, PAGE_PIECE_MAX - t->n, fmt, args);
    va_end(args);
    if (k > 0) {
        t->n += (size_t)k;
        t->n = t->n < PAGE_PIECE_MAX ? t->n : PAGE_PIECE_MAX - 1u;
    }
}

/* A name has no control characters (bridge_zone_name_set()), but one from a server may. */
static void add_text(struct text *t, const char *name, const char *s) {
    add(t, "\"%s\":\"", name);
    for (; *s; s++) {
        const unsigned char c = (unsigned char)*s;
        add(t, c == '"' || c == '\\' ? "\\%c" : "%c", c < 0x20u || c == 0x7Fu ? ' ' : c);
    }
    add(t, "\"");
}

static const char *yes_no(bool is) {
    return is ? "true" : "false";
}

static void add_reach(struct text *t, uint8_t reach) {
    add(t,
        "\"reach\":\"%s\"",
        reach == BRIDGE_REACH_HEARD   ? "heard"
        : reach == BRIDGE_REACH_QUIET ? "quiet"
                                      : "unknown");
}

/* --- What is set ------------------------------------------------------------------- */
/* on and target. A heating zone that is off has its frost protection as target. Hot water has none
 * while it is off, nor if it is a relay. */
static void add_set(struct text *t, uint8_t zone, bool on, bool has_target, int16_t target) {
    add(t, "\"on\":%s", yes_no(on));
    if (!on && zone != 0) {
        add(t, ",\"target\":%d", BRIDGE_TARGET_C100_MIN);
    } else if (on && has_target) {
        add(t, ",\"target\":%d", target);
    }
}

/* The schedule under it, and how a manual change ends. */
static void add_schedule(struct text *t, uint8_t zone, const struct bridge_schedule_now *now) {
    bool                 until = false;
    const enum bridge_rc has   = bridge_schedule_until_changed_get(zone, &until);
    if (has != BRIDGE_OK && has != BRIDGE_BUSY) {
        add(t, ",\"follows\":false");
        return;
    }
    add(t, ",\"follows\":%s,\"scheduled\":{", yes_no(!now->manual));
    add_set(t, zone, now->on, now->c100_known, now->c100);
    add(t, "}");
    if (now->manual && has == BRIDGE_OK) {
        add(t, ",\"ends\":\"%s\"", until ? "changed" : "next");
    }
}

/* --- Each of them -------------------------------------------------------------------- */
/* The zone's is its measuring device's, or any device's if that is not known (model/zone.c). */
static bool has_demand(const struct bridge_zone *z) {
    const struct bridge_device *m =
        z->measuring < BRIDGE_DEVICES_MAX ? bridge_device_get(z->measuring) : NULL;
    if (m != NULL && m->zone == z->zone) {
        return m->demand != BRIDGE_DEMAND_NONE;
    }
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        const struct bridge_device *d = bridge_device_get(i);
        if (d->zone == z->zone && d->demand != BRIDGE_DEMAND_NONE && bridge_device_is_present(i)) {
            return true;
        }
    }
    return false;
}

static void zone(struct text *t, const struct bridge_zone *z) {
    struct bridge_schedule_now now;
    add(t, "{\"id\":%u,", z->zone);
    add_text(t, "name", z->name);
    if (z->flags & BRIDGE_ZONE_HAS_TEMP) {
        add(t, ",\"temp\":%d", z->temp_c100);
    }
    if (z->flags & BRIDGE_ZONE_HAS_HUMIDITY) {
        add(t, ",\"humidity\":%u", z->humidity_p100);
    }
    if (bridge_schedule_now_get(z->zone, &now) == BRIDGE_OK) { /* else it did not report yet */
        add(t, ",");
        add_set(t, z->zone, z->heat, true, z->target_c100);
        add_schedule(t, z->zone, &now);
    }
    add(t, ",\"min\":%d,\"max\":%d", BRIDGE_TARGET_C100_MIN, BRIDGE_TARGET_C100_MAX);
    if (has_demand(z)) {
        add(t, ",\"demand\":%u", z->demand);
    }
    add(t, ",");
    add_reach(t, z->reach);
    add(t, "}");
}

static void device(struct text *t, uint8_t dev, const char *serial) {
    static const char *const KINDS[] = {
        [BRIDGE_KIND_NONE]     = "unknown",
        [BRIDGE_KIND_VALVE]    = "valve",
        [BRIDGE_KIND_WALL]     = "thermostat",
        [BRIDGE_KIND_SENSOR]   = "sensor",
        [BRIDGE_KIND_RECEIVER] = "receiver",
    };
    const struct bridge_device *d = bridge_device_get(dev);
    uint32_t                    ago_s;
    add(t, "{");
    add_text(t, "serial", serial);
    add(t, ",\"kind\":\"%s\"", KINDS[d->kind]);
    if (d->kind != BRIDGE_KIND_RECEIVER && bridge_zone_get(d->zone) != NULL) {
        add(t, ",\"zone\":%u", d->zone);
    }
    if (d->flags & BRIDGE_DEVICE_HAS_TEMP) {
        add(t, ",\"temp\":%d", d->temp_c100);
    }
    if (d->flags & BRIDGE_DEVICE_HAS_HUMIDITY) {
        add(t, ",\"humidity\":%u", d->humidity_p100);
    }
    if (d->demand != BRIDGE_DEMAND_NONE) {
        add(t, ",\"demand\":%u", d->demand);
    }
    /* Before the first reading the framework says 100 %. */
    if (d->battery[0] != 0 || d->battery[1] != 0 || (d->flags & BRIDGE_DEVICE_LOW)) {
        add(t,
            ",\"battery\":%u,\"low\":%s",
            bridge_device_battery_get(dev),
            yes_no(d->flags & BRIDGE_DEVICE_LOW));
    }
    add(t, ",");
    add_reach(t, d->reach);
    if (bridge_device_heard_get(dev, &ago_s)) {
        t->age_at = t->n;
        add(t, ",\"heard_s\":%lu", (unsigned long)ago_s);
        t->age_n = t->n - t->age_at;
    }
    add(t, "}");
}

static void hot_water(struct text *t, const struct bridge_hot_water *h) {
    struct bridge_schedule_now now;
    const bool                 is_digital = h->max_c100 != 0;
    add(t, "{");
    add_reach(t, h->reach);
    if (is_digital) {
        add(t, ",\"min\":%d,\"max\":%d", BRIDGE_HOT_WATER_C100_MIN, h->max_c100);
    }
    if (h->has_temp) {
        add(t, ",\"temp\":%d", h->temp_c100);
    }
    if (bridge_schedule_now_get(0, &now) == BRIDGE_OK) {
        now.c100_known = now.c100_known && is_digital;
        add(t, ",");
        add_set(t, 0, h->on, is_digital, h->target_c100);
        add_schedule(t, 0, &now);
    }
    add(t, "}");
}

static void bridge(struct text *t) {
    struct bridge_info info;
    bridge_info_get(&info);
    add(t, "{\"api\":1,\"firmware\":\"%.*s\"", (int)sizeof info.build, info.build);
    if (info.serial[0] != '\0') {
        add(t, ",");
        add_text(t, "serial", info.serial);
    }
    add(t, ",\"can\":[\"read\"]}");
}

/* --- All of it ---------------------------------------------------------------------- */
/* The pieces of a list: its start, each zone, each device and the end. */
#define ZONES   1u
#define DEVICES (ZONES + BRIDGE_ZONES_MAX)
#define LAST    (DEVICES + BRIDGE_DEVICES_MAX)
#define MORE    0x8000u /* in *at: the list has something already */

static void end(struct text *t, uint8_t kind) {
    char     serial[BRIDGE_SERIAL_MAX];
    unsigned unnamed = 0;
    if (kind == STATE_ZONES) {
        add(t, "]}\n");
        return;
    }
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        unnamed +=
            bridge_device_is_present(i) && !bridge_device_serial_get(i, serial, sizeof serial);
    }
    add(t, "],\"unnamed\":%u", unnamed);
    const struct bridge_hot_water *h = bridge_hot_water_get();
    if (kind == STATE_HOME && h != NULL) {
        add(t, ",\"hot_water\":");
        hot_water(t, h);
    }
    add(t, "}\n");
}

static void list(struct text *t, uint8_t kind, unsigned i, bool *more) {
    char serial[BRIDGE_SERIAL_MAX];
    if (i == 0) {
        add(t, kind == STATE_DEVICES ? "{\"devices\":[" : "{\"zones\":[");
    } else if (i < DEVICES) {
        const struct bridge_zone *z = bridge_zone_slot_get(i - ZONES);
        if (kind != STATE_DEVICES && z != NULL && z->used) {
            add(t, *more ? "," : "");
            zone(t, z);
            *more = true;
        }
        if (kind == STATE_HOME && i + 1u == DEVICES) {
            add(t, "],\"devices\":[");
            *more = false;
        }
    } else if (i < LAST) {
        const uint8_t dev = (uint8_t)(i - DEVICES);
        if (kind != STATE_ZONES && bridge_device_is_present(dev)
            && bridge_device_serial_get(dev, serial, sizeof serial)) {
            add(t, *more ? "," : "");
            device(t, dev, serial);
            *more = true;
        }
    } else {
        end(t, kind);
    }
}

/* What is asked for by itself can go before it is read: then there is nothing. */
static void one(struct text *t, const struct state_of *of) {
    char serial[BRIDGE_SERIAL_MAX];
    if (of->kind == STATE_BRIDGE) {
        bridge(t);
    } else if (of->kind == STATE_ZONE && bridge_zone_get(of->one) != NULL) {
        zone(t, bridge_zone_get(of->one));
    } else if (of->kind == STATE_DEVICE
               && bridge_device_serial_get(of->one, serial, sizeof serial)) {
        device(t, of->one, serial);
    } else if (of->kind == STATE_HOT_WATER && bridge_hot_water_get() != NULL) {
        hot_water(t, bridge_hot_water_get());
    }
    add(t, "\n");
}

static uint32_t sum_on(uint32_t sum, const char *s, size_t n) { /* FNV-1a */
    for (size_t i = 0; i < n; i++) {
        sum = (sum ^ (uint8_t)s[i]) * 16777619u;
    }
    return sum;
}

size_t config_state_next(const struct state_of *of, unsigned *at, char *out, uint32_t *sum) {
    const bool is_list =
        of->kind == STATE_HOME || of->kind == STATE_ZONES || of->kind == STATE_DEVICES;
    while ((*at & ~MORE) <= (is_list ? LAST : 0u)) {
        const unsigned i    = *at & ~MORE;
        bool           more = (*at & MORE) != 0;
        struct text    t    = {out, 0, 0, 0};
        if (is_list) {
            list(&t, of->kind, i, &more);
        } else {
            one(&t, of);
        }
        *at = (i + 1u) | (more ? MORE : 0u);
        if (t.n != 0) {
            const size_t after = t.age_at + t.age_n;
            *sum               = sum_on(sum_on(*sum, out, t.age_at), out + after, t.n - after);
            return t.n;
        }
    }
    return 0;
}

uint32_t config_state_sum(const struct state_of *of) {
    char     piece[PAGE_PIECE_MAX];
    uint32_t sum = STATE_SUM_START;
    unsigned at  = 0;
    while (config_state_next(of, &at, piece, &sum) != 0) {
    }
    return sum;
}

/* "3", as a list gives it: no zeros before it. */
static bool zone_find(const char *s, uint8_t *zone) {
    char text[4];
    for (unsigned i = 0; i < BRIDGE_ZONES_MAX; i++) {
        const struct bridge_zone *z = bridge_zone_slot_get(i);
        if (z != NULL && z->used) {
            snprintf(text, sizeof text, "%u", z->zone);
            if (strcmp(s, text) == 0) {
                *zone = z->zone;
                return true;
            }
        }
    }
    return false;
}

static bool device_find(const char *s, uint8_t *dev) {
    char serial[BRIDGE_SERIAL_MAX];
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        if (bridge_device_is_present(i) && bridge_device_serial_get(i, serial, sizeof serial)
            && strcmp(s, serial) == 0) {
            *dev = i;
            return true;
        }
    }
    return false;
}

bool config_state_find(const char *path, struct state_of *of) {
    static const char *const NAMES[] = {
        [STATE_BRIDGE]    = "bridge",
        [STATE_HOME]      = "home",
        [STATE_ZONES]     = "zones",
        [STATE_DEVICES]   = "devices",
        [STATE_HOT_WATER] = "hot_water",
    };
    static const char ZONE[] = "zones/", DEVICE[] = "devices/";
    of->one = 0;
    for (uint8_t i = 0; i < sizeof NAMES / sizeof NAMES[0]; i++) {
        if (NAMES[i] != NULL && strcmp(path, NAMES[i]) == 0) {
            of->kind = i;
            return i != STATE_HOT_WATER || bridge_hot_water_get() != NULL;
        }
    }
    if (strncmp(path, ZONE, sizeof ZONE - 1u) == 0) {
        of->kind = STATE_ZONE;
        return zone_find(path + sizeof ZONE - 1u, &of->one);
    }
    of->kind = STATE_DEVICE;
    return strncmp(path, DEVICE, sizeof DEVICE - 1u) == 0
           && device_find(path + sizeof DEVICE - 1u, &of->one);
}
