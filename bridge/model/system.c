/* What the bridge must know to run its network with no server
 * (bridge/model/system.h). */
#include "model/system.h"

#include "coap.h"
#include "messaging/exchange.h"
#include "model/device_slot.h"

#include <stdio.h>
#include <string.h>

#define TAG_FIRST           0x0143u /* opens every device document (PROTOCOL.md:596-616) */
#define TAG_OFFSET          0x0140u
#define TAG_HOME_ID         0x015Cu
#define TAG_INTERFACE       0x015Du
#define SLOT_NONE           0xFFu
#define TAG_ZONE_REC        0x015Eu
#define TAG_TANK            0x046Cu
#define TAG_WATER_MAX       0x0471u
#define INTERFACE_OPENTHERM 71u   /* PROTOCOL.md:670 */
#define ROLE_HEATS          0x02u /* a role's bit: it drives the boiler for the zone */
#define NOTHING             0xFEu /* nothing drives the hot water */

/* What was seen of a wall thermostat or a wireless receiver. */
#define SEEN_DRIVES  0x01u /* it spoke of a circuit */
#define SEEN_RECORDS 0x02u /* its document's zone records */
#define SEEN_HEATS   0x04u /* one of them heats a zone */
#define SEEN_ZONES   0x08u /* zones[] has all of those */
#define SEEN_NO_HOT  0x10u /* it switches no hot water */
#define SEEN_TANK    0x20u /* its boiler has a hot water tank */
#define SEEN_ALL     0x3Fu

#define HOME_KNOWN    0x01u
#define HOME_DOCUMENT 0x02u

struct relay {
    uint8_t  slot;      /* SLOT_NONE: unused */
    uint16_t interface; /* 0 not seen */
    uint16_t water_max; /* 0.01 C, 0 not seen */
    uint8_t  seen;
    uint8_t  zones[SYSTEM_HEATED_MAX]; /* the numbers of those it heats: they can come before the
                                        * model has the zones */
    uint8_t circuit, circuit_len;
    uint8_t circuit_doc[SYSTEM_CIRCUIT_MAX];
};
static struct {
    uint32_t     home;
    uint8_t      home_flags;
    uint64_t     offset_known;
    int16_t      offset[BRIDGE_DEVICES_MAX];
    uint8_t      hot, control; /* slots */
    struct relay relay[SYSTEM_RELAYS_MAX];
} got;
static uint64_t blank;
static uint64_t measures_only;
/* The last offset a device's readings gave, 0.1 C, and how often in a row. */
static struct {
    int8_t  tenths;
    uint8_t n;
} seen[BRIDGE_DEVICES_MAX];
#define SEEN_ENOUGH 3u
#define RESIDUAL    4 /* 0.01 C; 1 to 3 on the air (PROTOCOL.md:2507) */
/* Of each relay: its first read of its document, and a circuit's document too long to keep. */
static struct {
    uint32_t cycle_s;
    bool     cycle_timed, circuit_long;
} now[SYSTEM_RELAYS_MAX];

static struct bridge_system_missing logged;
static uint32_t                     look_due;
static unsigned                     looks; /* since the last log; 0: none yet */
static bool                         look_timed;

static void relay_clear(unsigned i) {
    memset(&got.relay[i], 0, sizeof got.relay[i]);
    memset(&now[i], 0, sizeof now[i]);
    got.relay[i].slot = SLOT_NONE;
}

/* The device's, or SYSTEM_RELAYS_MAX. */
static unsigned relay_at(uint8_t dev) {
    unsigned i = 0;
    while (i < SYSTEM_RELAYS_MAX && (dev == SLOT_NONE || got.relay[i].slot != dev)) {
        i++;
    }
    return i;
}

static const struct relay *relay_get(uint8_t dev) {
    const unsigned i = relay_at(dev);
    return i < SYSTEM_RELAYS_MAX ? &got.relay[i] : NULL;
}

/* The device's, taken for it if it has none yet. NULL if all are taken. */
static struct relay *relay_take(uint8_t dev) {
    unsigned i = relay_at(dev);
    if (i < SYSTEM_RELAYS_MAX || dev >= BRIDGE_DEVICES_MAX) {
        return i < SYSTEM_RELAYS_MAX ? &got.relay[i] : NULL;
    }
    for (i = 0; i < SYSTEM_RELAYS_MAX; i++) {
        if (got.relay[i].slot == SLOT_NONE) {
            got.relay[i].slot = dev;
            return &got.relay[i];
        }
    }
    return NULL;
}

void system_reset(void) {
    memset(&got, 0, sizeof got);
    for (unsigned i = 0; i < SYSTEM_RELAYS_MAX; i++) {
        relay_clear(i);
    }
    got.hot = got.control = SLOT_NONE;
    blank                 = 0;
    measures_only         = 0;
    memset(seen, 0, sizeof seen);
    look_timed = false;
    looks      = 0;
}

static bool find_uint(const uint8_t *tlv, size_t n, uint16_t tag, uint32_t *v) {
    const uint8_t *p;
    size_t         l;
    if (tlv == NULL || !tlv_find(tlv, n, tag, &p, &l) || l == 0 || l > 4u) {
        return false;
    }
    *v = 0;
    for (size_t i = 0; i < l; i++) {
        *v = *v << 8 | p[i];
    }
    return true;
}

void system_home_read(const char *path) {
    uint32_t v = 0;
    if ((got.home_flags & HOME_KNOWN) || *path == 0) {
        return;
    }
    for (; *path; path++) {
        uint32_t d = (uint32_t)(*path - '0');
        if (d > 9u || v > (UINT32_MAX - d) / 10u) {
            return;
        }
        v = v * 10u + d;
    }
    if (v != 0) {
        got.home = v;
        got.home_flags |= HOME_KNOWN;
    }
}

static uint8_t kind(uint8_t dev) {
    return dev < BRIDGE_DEVICES_MAX ? bridge_device_get(dev)->kind : (uint8_t)BRIDGE_KIND_NONE;
}

static bool is_relay(uint8_t dev) {
    return kind(dev) == BRIDGE_KIND_WALL || kind(dev) == BRIDGE_KIND_RECEIVER;
}

static bool is_interface(uint32_t id) {
    return id != 0 && id < 0x7FFFu;
}

/* 112 is no thermostat's. 200 is what one has that controls nothing: it is handed back, as what a
 * receiver has is, whatever it was seen to be. */
static bool usable(uint8_t dev, uint32_t id) {
    return is_interface(id) && (kind(dev) == BRIDGE_KIND_RECEIVER || id != 112u);
}

static void interface_is(uint8_t dev, const uint8_t *tlv, size_t n) {
    uint32_t id;
    if (!find_uint(tlv, n, TAG_INTERFACE, &id) || !usable(dev, id)) {
        return;
    }
    struct relay *r = relay_take(dev);
    if (r != NULL) {
        r->interface = (uint16_t)id;
    }
}

/* The records of its document: one for each zone it heats, and one that heats none may say so. */
static void heated_read(struct relay *r, const uint8_t *tlv, size_t n, bool drives) {
    uint8_t  zones[SYSTEM_HEATED_MAX] = {0};
    unsigned heats                    = 0;
    bool     records                  = false;
    for (size_t i = 0; i + 3u <= n && i + 3u + tlv[i + 2] <= n; i += 3u + tlv[i + 2]) {
        if ((uint16_t)(tlv[i] << 8 | tlv[i + 1]) != TAG_ZONE_REC || tlv[i + 2] != 2u) {
            continue;
        }
        records = true;
        if (tlv[i + 4] != 0 && (tlv[i + 3] & ROLE_HEATS) && drives && heats++ < SYSTEM_HEATED_MAX) {
            zones[heats - 1u] = tlv[i + 4];
        }
    }
    if (records) {
        memcpy(r->zones, zones, sizeof zones);
        r->seen = (uint8_t)((r->seen & ~SEEN_ZONES) | SEEN_RECORDS | (heats != 0 ? SEEN_HEATS : 0u)
                            | (heats <= SYSTEM_HEATED_MAX ? SEEN_ZONES : 0u));
    }
}

void system_document_read(uint8_t dev, const uint8_t *tlv, size_t n) {
    uint32_t       v;
    const uint8_t *p;
    size_t         l;
    /* An empty write only asks the device to read again. */
    if (dev >= BRIDGE_DEVICES_MAX || !find_uint(tlv, n, TAG_FIRST, &v)) {
        return;
    }
    if (find_uint(tlv, n, TAG_HOME_ID, &v) && v != 0) {
        got.home = v;
        got.home_flags |= HOME_KNOWN | HOME_DOCUMENT;
    }
    int16_t c100 = 0;
    bool    good = true;
    if (tlv_find(tlv, n, TAG_OFFSET, &p, &l)) {
        good = l == 1u || l == 2u;
        /* One byte is 0, as captured; an offset has two, signed. */
        if (l == 2u) {
            c100 = (int16_t)(uint16_t)(p[0] << 8 | p[1]);
        }
        good = good && (l == 2u || p[0] == 0);
    }
    if (good) {
        system_offset_set(dev, c100);
    }
    blank &= ~((uint64_t)1 << dev);
    interface_is(dev, tlv, n);
    struct relay *r = is_relay(dev) ? relay_take(dev) : NULL;
    if (r != NULL) {
        /* A thermostat with 200 drives nothing, whatever its role. */
        heated_read(r, tlv, n, kind(dev) != BRIDGE_KIND_WALL || r->interface != 200u);
    }
    bool zones = false, hot = false;
    for (size_t i = 0; i + 3u <= n && i + 3u + tlv[i + 2] <= n; i += 3u + tlv[i + 2]) {
        if ((uint16_t)(tlv[i] << 8 | tlv[i + 1]) == TAG_ZONE_REC && tlv[i + 2] == 2u) {
            zones = true;
            hot   = hot || tlv[i + 4] == 0;
        }
    }
    if (hot) {
        system_hot_water_device_set(dev);
        return;
    }
    if (zones && got.control == dev) {
        got.control = SLOT_NONE;
    }
    if (zones && got.hot == dev) {
        got.hot = SLOT_NONE;
    }
    if (zones && r != NULL) {
        r->seen |= SEEN_NO_HOT;
    }
}

void system_offset_set(uint8_t dev, int16_t c100) {
    if (dev < BRIDGE_DEVICES_MAX) {
        got.offset[dev] = c100;
        got.offset_known |= (uint64_t)1 << dev;
        seen[dev].n = 0;
    }
}

void system_blank_set(uint8_t dev) {
    if (dev < BRIDGE_DEVICES_MAX) {
        blank |= (uint64_t)1 << dev;
        if (!(got.offset_known >> dev & 1u)) {
            system_offset_set(dev, 0);
        }
    }
}

void system_measures_only_set(uint8_t dev, bool is) {
    if (dev < BRIDGE_DEVICES_MAX) {
        const uint64_t b = (uint64_t)1 << dev;
        measures_only    = is ? measures_only | b : measures_only & ~b;
    }
}

bool system_is_blank(uint8_t dev) {
    return dev < BRIDGE_DEVICES_MAX && (blank >> dev & 1u);
}

void system_readings_read(uint8_t dev, int16_t with_c100, int16_t without_c100) {
    int d = with_c100 - without_c100;
    int t = (d + (d < 0 ? -5 : 5)) / 10;
    if (dev >= BRIDGE_DEVICES_MAX || t < -100 || t > 100 || d - 10 * t > RESIDUAL
        || 10 * t - d > RESIDUAL) {
        return; /* 10 C either way is the most the app sets */
    }
    if (seen[dev].n == 0 || seen[dev].tenths != t) {
        seen[dev].tenths = (int8_t)t;
        seen[dev].n      = 1;
    } else if (seen[dev].n < SEEN_ENOUGH && ++seen[dev].n == SEEN_ENOUGH) {
        /* The document's own value may be finer: it stays if they agree. */
        int16_t held;
        int     o = 10 * t;
        if (!bridge_device_offset_get(dev, &held) || held - o > 9 || o - held > 9) {
            got.offset[dev] = (int16_t)o;
            got.offset_known |= (uint64_t)1 << dev;
        }
    }
}

void system_heats_set(uint8_t dev, uint8_t circuit) {
    struct relay *r = relay_take(dev);
    if (r == NULL) {
        return;
    }
    r->seen |= SEEN_DRIVES;
    if (circuit != 0 && r->circuit != circuit) {
        r->circuit     = circuit;
        r->circuit_len = 0; /* the document kept was of another */
        memset(r->circuit_doc, 0, sizeof r->circuit_doc);
    }
}

void system_hot_water_device_set(uint8_t dev) {
    const uint8_t  k = kind(dev);
    const unsigned i = relay_at(dev);
    if (i < SYSTEM_RELAYS_MAX) {
        got.relay[i].seen &= (uint8_t)~SEEN_NO_HOT;
    }
    if (k == BRIDGE_KIND_SENSOR
        || (k == BRIDGE_KIND_WALL
            && (kind(got.hot) == BRIDGE_KIND_RECEIVER || (measures_only >> dev & 1u)))) {
        got.control = dev;
        got.hot     = got.hot == dev ? SLOT_NONE : got.hot;
    } else if (k == BRIDGE_KIND_WALL || k == BRIDGE_KIND_RECEIVER) {
        if (k == BRIDGE_KIND_RECEIVER && kind(got.hot) == BRIDGE_KIND_WALL) {
            got.control = got.hot;
        }
        got.hot     = dev;
        got.control = got.control == dev ? SLOT_NONE : got.control;
    } /* any other: its kind is not known yet, and it asks again */
}

void system_hot_water_none(void) {
    got.hot     = NOTHING;
    got.control = SLOT_NONE;
}

bool bridge_device_zones_heated_get(uint8_t dev, uint32_t *zone_slots) {
    const struct relay *r = relay_get(dev);
    *zone_slots           = 0;
    for (unsigned i = 0; r != NULL && i < BRIDGE_ZONES_MAX; i++) {
        const struct bridge_zone *z = bridge_zone_slot_get(i);
        if (z->used && memchr(r->zones, z->zone, sizeof r->zones) != NULL) {
            *zone_slots |= (uint32_t)1 << i;
        }
    }
    return r != NULL && (r->seen & SEEN_ZONES);
}

bool system_heats_zone(uint8_t dev, uint8_t zone) {
    const struct relay *r = relay_get(dev);
    return r != NULL && zone != 0 && memchr(r->zones, zone, sizeof r->zones) != NULL;
}

void system_zone_forget(uint8_t zone) {
    for (unsigned i = 0; i < SYSTEM_RELAYS_MAX; i++) {
        for (unsigned k = 0; k < SYSTEM_HEATED_MAX; k++) {
            uint8_t *at = &got.relay[i].zones[k];
            *at         = *at == zone ? 0 : *at;
        }
    }
}

void system_cycle_read(uint8_t dev, uint32_t now_s) {
    const unsigned i = relay_at(dev);
    if (i == SYSTEM_RELAYS_MAX || !(got.relay[i].seen & SEEN_DRIVES) || got.hot == dev) {
        return;
    }
    if (!now[i].cycle_timed) {
        now[i].cycle_timed = true;
        now[i].cycle_s     = now_s;
    } else if (now_s - now[i].cycle_s >= SYSTEM_CYCLE_S) {
        got.relay[i].seen |= SEEN_NO_HOT;
    }
}

void system_codes_read(uint8_t dev, const uint8_t *tlv, size_t n) {
    if (dev < BRIDGE_DEVICES_MAX) {
        interface_is(dev, tlv, n);
    }
}

void system_boiler_read(uint8_t dev, const uint8_t *tlv, size_t n) {
    uint32_t      v;
    struct relay *r = is_relay(dev) ? relay_take(dev) : NULL;
    if (r == NULL) {
        return;
    }
    /* Less than what the hot water can be set to is no limit but a boiler that does not say. */
    if (find_uint(tlv, n, TAG_WATER_MAX, &v) && v >= BRIDGE_HOT_WATER_C100_MIN && v <= 10000u) {
        r->water_max = (uint16_t)v;
    }
    if (find_uint(tlv, n, TAG_TANK, &v)) {
        r->seen = (uint8_t)(v != 0 ? r->seen | SEEN_TANK : r->seen & ~SEEN_TANK);
    }
}

int16_t system_hot_water_max_get(uint8_t dev) {
    const struct relay *r = relay_get(dev);
    if (r == NULL || r->interface != INTERFACE_OPENTHERM) {
        return 0;
    }
    return r->water_max != 0 && r->water_max < BRIDGE_HOT_WATER_C100_MAX
               ? (int16_t)r->water_max
               : BRIDGE_HOT_WATER_C100_MAX;
}

bool bridge_device_has_tank(uint8_t dev) {
    const struct relay *r = relay_get(dev);
    return r != NULL && (r->seen & SEEN_TANK);
}

void system_circuit_read(uint8_t dev, uint8_t circuit, const uint8_t *tlv, size_t n, bool more) {
    if (circuit == 0 || tlv == NULL || n == 0) {
        return;
    }
    system_heats_set(dev, circuit);
    const unsigned i = relay_at(dev);
    if (i == SYSTEM_RELAYS_MAX) {
        return;
    }
    struct relay *r     = &got.relay[i];
    now[i].circuit_long = more || n > SYSTEM_CIRCUIT_MAX;
    /* The document kept is out of date once a longer one was seen. */
    memset(r->circuit_doc, 0, sizeof r->circuit_doc);
    r->circuit_len = now[i].circuit_long ? 0 : (uint8_t)n;
    memcpy(r->circuit_doc, tlv, r->circuit_len);
}

void system_device_clear(uint8_t dev) {
    if (dev >= BRIDGE_DEVICES_MAX) {
        return;
    }
    got.offset_known &= ~((uint64_t)1 << dev);
    got.offset[dev] = 0;
    blank &= ~((uint64_t)1 << dev);
    measures_only &= ~((uint64_t)1 << dev);
    seen[dev].n      = 0;
    got.hot          = got.hot == dev ? SLOT_NONE : got.hot;
    got.control      = got.control == dev ? SLOT_NONE : got.control;
    const unsigned i = relay_at(dev);
    if (i < SYSTEM_RELAYS_MAX) {
        relay_clear(i);
    }
}

bool system_home_get(uint32_t *home) {
    if (home) {
        *home = got.home;
    }
    return got.home_flags & HOME_KNOWN;
}

bool bridge_device_offset_get(uint8_t dev, int16_t *c100) {
    if (dev >= BRIDGE_DEVICES_MAX || !(got.offset_known >> dev & 1u)) {
        return false;
    }
    *c100 = got.offset[dev];
    return true;
}

bool bridge_device_drives_get(uint8_t dev) {
    const struct relay *r = relay_get(dev);
    return r != NULL && (r->seen & SEEN_DRIVES);
}

bool system_controls_get(uint8_t dev, bool *controls) {
    const struct relay *r = relay_get(dev);
    *controls = kind(dev) == BRIDGE_KIND_RECEIVER || (dev != SLOT_NONE && got.hot == dev)
                || (r != NULL && (r->seen & (SEEN_DRIVES | SEEN_HEATS)));
    return *controls || (r != NULL && (r->seen & SEEN_RECORDS));
}

bool system_has_no_hot_water(uint8_t dev) {
    const struct relay *r = relay_get(dev);
    return r != NULL && (r->seen & SEEN_NO_HOT);
}

/* The device controls the heating, or may: a wall thermostat of which nothing was seen, in a home
 * with no receiver. */
static bool may_drive(uint8_t dev) {
    uint8_t iid[8];
    bool    controls, receiver = false;
    if (!is_relay(dev) || dev == got.control || (measures_only >> dev & 1u)
        || !device_slot_iid_get(dev, iid)) {
        return false;
    }
    if (system_controls_get(dev, &controls)) {
        return controls;
    }
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        receiver = receiver || (kind(i) == BRIDGE_KIND_RECEIVER && device_slot_iid_get(i, iid));
    }
    return !receiver;
}

bool bridge_system_hot_water_device_get(uint8_t *dev) {
    *dev = got.hot == NOTHING ? BRIDGE_DEVICE_NONE : got.hot;
    if (got.hot != SLOT_NONE) {
        return true;
    }
    bool drives = false;
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        if (may_drive(i) && !system_has_no_hot_water(i)) {
            return false;
        }
        drives = drives || (may_drive(i) && bridge_device_drives_get(i));
    }
    return drives;
}

uint8_t bridge_system_hot_water_control_get(void) {
    return got.control;
}

uint8_t bridge_device_circuit_get(uint8_t dev, const uint8_t **doc, size_t *n) {
    const struct relay *r = relay_get(dev);
    *doc                  = r != NULL ? r->circuit_doc : NULL;
    *n                    = r != NULL ? r->circuit_len : 0u;
    return *n != 0 ? r->circuit : 0;
}

uint8_t system_circuit_number_get(uint8_t dev) {
    const struct relay *r = relay_get(dev);
    return r != NULL ? r->circuit : 0u;
}

bool bridge_device_interface_get(uint8_t dev, uint16_t *id) {
    const struct relay *r = relay_get(dev);
    if (r == NULL || r->interface == 0) {
        return false;
    }
    *id = r->interface;
    return true;
}

bool bridge_system_missing_get(struct bridge_system_missing *out) {
    bool relay = false, drives = false;
    memset(out, 0, sizeof *out);
    uint32_t zones = 0; /* with a device in them */
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        const struct bridge_device *d   = bridge_device_get(i);
        uint64_t                    bit = (uint64_t)1 << i;
        uint8_t                     iid[8];
        int16_t                     c100;
        uint16_t                    id;
        const uint8_t              *doc;
        size_t                      n;
        if (d->kind == BRIDGE_KIND_NONE || !device_slot_iid_get(i, iid)) {
            continue;
        }
        out->devices++;
        if (may_drive(i)) {
            const unsigned at = relay_at(i);
            relay             = true;
            drives            = drives || bridge_device_drives_get(i);
            out->interface |= bridge_device_interface_get(i, &id)
                                      && (id != 200u || d->kind == BRIDGE_KIND_RECEIVER)
                                  ? 0u
                                  : bit;
            out->circuit |= bridge_device_circuit_get(i, &doc, &n) != 0 ? 0u : bit;
            out->circuit_long |= at < SYSTEM_RELAYS_MAX && now[at].circuit_long ? bit : 0u;
        }
        if (d->kind == BRIDGE_KIND_RECEIVER) {
            continue; /* it measures nothing, and is in no zone */
        }
        if (d->zone == 0 && d->kind != BRIDGE_KIND_WALL && !system_is_blank(i)
            && got.control != i) {
            out->zone |= bit;
        }
        if (!bridge_device_offset_get(i, &c100)) {
            out->offset |= bit;
        }
        for (unsigned r = 0; r < BRIDGE_ZONES_MAX && d->zone != 0; r++) {
            const struct bridge_zone *zone = bridge_zone_slot_get(r);
            if (zone->used && zone->zone == d->zone) {
                zones |= (uint32_t)1 << r;
            }
        }
    }
    for (unsigned r = 0; r < BRIDGE_ZONES_MAX; r++) {
        if ((zones >> r & 1u) && bridge_zone_slot_get(r)->measuring == BRIDGE_DEVICE_NONE) {
            out->measuring |= (uint32_t)1 << r;
        }
    }
    uint8_t hot;
    out->home      = !(got.home_flags & HOME_KNOWN);
    out->source    = relay && !drives;
    out->hot_water = relay && !bridge_system_hot_water_device_get(&hot);
    return out->source || out->hot_water || out->devices == 0 || out->home || out->circuit != 0
           || out->zone || out->offset || out->interface || out->measuring;
}

static bool same(const struct bridge_system_missing *a, const struct bridge_system_missing *b) {
    return a->devices == b->devices && a->home == b->home && a->circuit == b->circuit
           && a->circuit_long == b->circuit_long && a->source == b->source
           && a->hot_water == b->hot_water && a->zone == b->zone && a->offset == b->offset
           && a->interface == b->interface && a->measuring == b->measuring;
}

bool system_missing_is_due(uint32_t now_ms, struct bridge_system_missing *out) {
    if (!look_timed) {
        look_timed = true;
        look_due   = now_ms + SYSTEM_LOOK_MS;
    }
    if ((int32_t)(now_ms - look_due) < 0) {
        return false;
    }
    look_due = now_ms + SYSTEM_LOOK_MS;
    (void)bridge_system_missing_get(out);
    if (looks != 0 && looks < SYSTEM_LOOKS && same(out, &logged)) {
        looks++;
        return false;
    }
    looks  = 1;
    logged = *out;
    return true;
}

void system_slots_format(uint64_t bits, char *out, size_t n) {
    size_t at = 0;
    if (n < 8u) {
        if (n) {
            out[0] = 0;
        }
        return;
    }
    if (bits == 0) {
        memcpy(out, "none", 5);
        return;
    }
    out[0] = 0;
    for (unsigned i = 0; i < 64u; i++) {
        if (!(bits >> i & 1u)) {
            continue;
        }
        if (n - at < 8u) { /* " 63" and " ..." and the end */
            memcpy(out + at, " ...", 5);
            return;
        }
        at += (size_t)snprintf(out + at, n - at, "%s%u", at ? " " : "", i);
    }
}

/* --- Kept over a restart ------------------------------------------------------ */
static uint8_t *put16(uint8_t *p, uint16_t v) {
    *p++ = (uint8_t)v;
    *p++ = (uint8_t)(v >> 8);
    return p;
}

static uint16_t get16(const uint8_t *p) {
    return (uint16_t)(p[0] | p[1] << 8);
}

void system_save(uint8_t out[SYSTEM_SAVE_LEN]) {
    uint8_t *p = out;
    *p++       = SYSTEM_SAVE_VERSION;
    *p++       = got.home_flags;
    for (unsigned i = 0; i < 4u; i++) {
        *p++ = (uint8_t)(got.home >> (8u * i));
    }
    *p++ = got.hot;
    *p++ = got.control;
    for (unsigned i = 0; i < 8u; i++) {
        *p++ = (uint8_t)(got.offset_known >> (8u * i));
    }
    for (unsigned i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        p = put16(p, (uint16_t)got.offset[i]);
    }
    for (unsigned i = 0; i < SYSTEM_RELAYS_MAX; i++) {
        const struct relay *r = &got.relay[i];
        *p++                  = r->slot;
        p                     = put16(p, r->interface);
        p                     = put16(p, r->water_max);
        *p++                  = r->seen;
        memcpy(p, r->zones, SYSTEM_HEATED_MAX);
        p += SYSTEM_HEATED_MAX;
        *p++ = r->circuit;
        *p++ = r->circuit_len;
        memcpy(p, r->circuit_doc, SYSTEM_CIRCUIT_MAX);
        p += SYSTEM_CIRCUIT_MAX;
    }
}

#define SAVED_CIRCUIT (6u + SYSTEM_HEATED_MAX) /* where a relay's has its circuit */
bool system_load(const uint8_t *in, size_t len) {
    if (len != SYSTEM_SAVE_LEN || in[0] != SYSTEM_SAVE_VERSION
        || in[1] > (HOME_KNOWN | HOME_DOCUMENT) || (in[6] < NOTHING && in[6] >= BRIDGE_DEVICES_MAX)
        || (in[7] != SLOT_NONE && in[7] >= BRIDGE_DEVICES_MAX)) {
        return false;
    }
    for (unsigned i = 0; i < SYSTEM_RELAYS_MAX; i++) {
        const uint8_t *r = in + SYSTEM_SAVE_HEAD + i * SYSTEM_SAVE_RELAY;
        if (r[0] != SLOT_NONE
            && (r[0] >= BRIDGE_DEVICES_MAX || get16(r + 1) >= 0x7FFFu || get16(r + 3) > 10000u
                || r[5] > SEEN_ALL || r[SAVED_CIRCUIT + 1u] > SYSTEM_CIRCUIT_MAX
                || (r[SAVED_CIRCUIT] == 0 && r[SAVED_CIRCUIT + 1u] != 0))) {
            return false;
        }
    }
    system_reset();
    got.home_flags = in[1];
    for (unsigned i = 0; i < 4u; i++) {
        got.home |= (uint32_t)in[2u + i] << (8u * i);
    }
    got.hot     = in[6];
    got.control = in[7];
    for (unsigned i = 0; i < 8u; i++) {
        got.offset_known |= (uint64_t)in[8u + i] << (8u * i);
    }
    for (unsigned i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        got.offset[i] = (int16_t)get16(in + 16u + 2u * i);
    }
    for (unsigned i = 0; i < SYSTEM_RELAYS_MAX; i++) {
        const uint8_t *p = in + SYSTEM_SAVE_HEAD + i * SYSTEM_SAVE_RELAY;
        struct relay  *r = &got.relay[i];
        if (p[0] == SLOT_NONE) {
            continue;
        }
        r->slot        = p[0];
        r->interface   = get16(p + 1);
        r->water_max   = get16(p + 3);
        r->seen        = p[5];
        r->circuit     = p[SAVED_CIRCUIT];
        r->circuit_len = p[SAVED_CIRCUIT + 1u];
        memcpy(r->zones, p + 6, SYSTEM_HEATED_MAX);
        memcpy(r->circuit_doc, p + SAVED_CIRCUIT + 2u, SYSTEM_CIRCUIT_MAX);
    }
    return true;
}
