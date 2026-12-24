/* What the bridge must know to run its network with no server
 * (bridge/model/system.h). */
#include "model/system.h"

#include "coap.h"
#include "messaging/exchange.h"
#include "model/device_slot.h"

#include <stdio.h>
#include <string.h>

#define TAG_FIRST     0x0143u /* opens every device document (PROTOCOL.md:596-616) */
#define TAG_OFFSET    0x0140u
#define TAG_HOME_ID   0x015Cu
#define TAG_INTERFACE 0x015Du
#define SLOT_NONE     0xFFu
#define TAG_ZONE_REC  0x015Eu
#define ROLE_HEATS    0x02u /* a role's bit: it drives the boiler for the zone */
#define NOTHING       0xFEu /* nothing drives the hot water */

#define HOME_KNOWN    0x01u
#define HOME_DOCUMENT 0x02u
#define ZONES_KNOWN   0x04u /* in the same byte: heated tells what is not heated too */

static struct {
    uint32_t home;
    uint8_t  home_flags;
    uint8_t  circuit, circuit_len;
    uint8_t  circuit_doc[SYSTEM_CIRCUIT_MAX];
    struct {
        uint8_t  slot;
        uint16_t id;
    } wall[SYSTEM_WALLS_MAX];
    uint64_t offset_known;
    int16_t  offset[BRIDGE_DEVICES_MAX];
    uint8_t  source, hot, control; /* slots */
    uint16_t heated;               /* zone slots */
} got;
static uint64_t blank;
/* The last offset a device's readings gave, 0.1 C, and how often in a row. */
static struct {
    int8_t  tenths;
    uint8_t n;
} seen[BRIDGE_DEVICES_MAX];
#define SEEN_ENOUGH 3u
#define RESIDUAL    4    /* 0.01 C; 1 to 3 on the air (PROTOCOL.md:2507) */
static uint32_t cycle_s; /* the heat source's first read of its document */
static bool     cycle_timed;
static bool     circuit_long;

static struct bridge_system_missing logged;
static uint32_t                     look_due;
static unsigned                     looks; /* since the last log; 0: none yet */
static bool                         look_timed;

/* Whose document heated is from: only the heat source's counts, and a home can have a
 * second thermostat with the same records. */
static uint8_t heated_by;

static void heated_forget(void) {
    heated_by  = SLOT_NONE;
    got.heated = 0;
    got.home_flags &= (uint8_t)~ZONES_KNOWN;
}

void system_reset(void) {
    memset(&got, 0, sizeof got);
    for (unsigned i = 0; i < SYSTEM_WALLS_MAX; i++) {
        got.wall[i].slot = SLOT_NONE;
    }
    got.source = got.hot = got.control = SLOT_NONE;
    blank                              = 0;
    memset(seen, 0, sizeof seen);
    cycle_timed  = false;
    circuit_long = false;
    look_timed   = false;
    looks        = 0;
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

/* 112 and 200 name no boiler with a wall thermostat. What a receiver has is not
 * known, so it is handed back whatever it was seen to be. */
static bool usable(uint8_t dev, uint32_t id) {
    return is_interface(id) && (kind(dev) == BRIDGE_KIND_RECEIVER || (id != 112u && id != 200u));
}

static void interface_is(uint8_t dev, const uint8_t *tlv, size_t n) {
    uint32_t id;
    unsigned at = SYSTEM_WALLS_MAX;
    if (!find_uint(tlv, n, TAG_INTERFACE, &id) || !usable(dev, id)) {
        return;
    }
    for (unsigned i = SYSTEM_WALLS_MAX; i-- > 0;) {
        if (got.wall[i].slot == dev) {
            at = i;
            break;
        }
        if (got.wall[i].slot == SLOT_NONE) {
            at = i;
        }
    }
    if (at < SYSTEM_WALLS_MAX) {
        got.wall[at].slot = dev;
        got.wall[at].id   = (uint16_t)id;
    }
}

void system_hot_water_forget(void) {
    got.hot     = got.hot == NOTHING ? SLOT_NONE : got.hot;
    cycle_timed = false;
}

static unsigned zone_slot(uint8_t zone) {
    unsigned i = 0;
    while (i < BRIDGE_ZONES_MAX
           && !(bridge_zone_slot_get(i)->used && bridge_zone_slot_get(i)->zone == zone)) {
        i++;
    }
    return i;
}

/* The records of the heat source's document: one for each zone it heats. */
static void heated_read(uint8_t dev, const uint8_t *tlv, size_t n) {
    uint16_t heated = 0;
    bool     all    = true;
    for (size_t i = 0; i + 3u <= n && i + 3u + tlv[i + 2] <= n; i += 3u + tlv[i + 2]) {
        if ((uint16_t)(tlv[i] << 8 | tlv[i + 1]) != TAG_ZONE_REC || tlv[i + 2] != 2u
            || tlv[i + 4] == 0 || !(tlv[i + 3] & ROLE_HEATS)) {
            continue;
        }
        const unsigned slot = zone_slot(tlv[i + 4]);
        all                 = all && slot < BRIDGE_ZONES_MAX;
        if (slot < BRIDGE_ZONES_MAX) {
            heated |= (uint16_t)(1u << slot);
        }
    }
    if (heated != 0) {
        heated_by  = dev;
        got.heated = heated;
        got.home_flags =
            (uint8_t)(all ? got.home_flags | ZONES_KNOWN : got.home_flags & ~ZONES_KNOWN);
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
    /* It gets its document before it first speaks of the boiler. */
    if (is_relay(dev) && (dev == got.source || !is_relay(got.source))) {
        heated_read(dev, tlv, n);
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
    if (zones && (got.hot == dev || (got.hot == SLOT_NONE && got.source == dev))) {
        got.hot = NOTHING;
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

void system_heat_source_set(uint8_t dev) {
    /* Any other kind was taken for it by mistake. */
    if (dev < BRIDGE_DEVICES_MAX && !is_relay(got.source) && got.source != dev) {
        if (heated_by != dev) {
            heated_forget();
        }
        got.source  = dev;
        cycle_timed = false;
    }
}

void system_hot_water_device_set(uint8_t dev) {
    const uint8_t k = kind(dev);
    if (k == BRIDGE_KIND_SENSOR
        || (k == BRIDGE_KIND_WALL && kind(got.hot) == BRIDGE_KIND_RECEIVER)) {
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

bool bridge_system_zone_heated_get(uint8_t zone, bool *heated) {
    const unsigned i = zone_slot(zone);
    *heated          = i < BRIDGE_ZONES_MAX && (got.heated >> i & 1u);
    return *heated || (got.home_flags & ZONES_KNOWN);
}

void system_cycle_read(uint8_t dev, uint32_t now_s) {
    if (dev != got.source) {
        return;
    }
    if (got.hot != SLOT_NONE) {
        return;
    }
    if (!cycle_timed) {
        cycle_timed = true;
        cycle_s     = now_s;
    } else if (now_s - cycle_s >= SYSTEM_CYCLE_S) {
        got.hot = NOTHING;
    }
}

void system_codes_read(uint8_t dev, const uint8_t *tlv, size_t n) {
    if (dev < BRIDGE_DEVICES_MAX) {
        interface_is(dev, tlv, n);
    }
}

void system_circuit_seen(uint8_t circuit) {
    if (circuit != 0 && (got.circuit == 0 || circuit < got.circuit)) {
        got.circuit     = circuit;
        got.circuit_len = 0; /* the document kept was of another */
        memset(got.circuit_doc, 0, sizeof got.circuit_doc);
    }
}

void system_circuit_read(uint8_t circuit, const uint8_t *tlv, size_t n, bool more) {
    if (circuit == 0 || tlv == NULL || n == 0 || (got.circuit != 0 && circuit > got.circuit)) {
        return;
    }
    circuit_long = more || n > SYSTEM_CIRCUIT_MAX;
    /* The document kept is out of date once a longer one was seen. */
    memset(got.circuit_doc, 0, sizeof got.circuit_doc);
    got.circuit     = circuit;
    got.circuit_len = circuit_long ? 0 : (uint8_t)n;
    memcpy(got.circuit_doc, tlv, got.circuit_len);
}

void system_device_clear(uint8_t dev) {
    if (dev >= BRIDGE_DEVICES_MAX) {
        return;
    }
    got.offset_known &= ~((uint64_t)1 << dev);
    got.offset[dev] = 0;
    blank &= ~((uint64_t)1 << dev);
    seen[dev].n = 0;
    if (got.source == dev) {
        got.source  = SLOT_NONE;
        cycle_timed = false;
        heated_forget();
    }
    got.hot     = got.hot == dev ? SLOT_NONE : got.hot;
    got.control = got.control == dev ? SLOT_NONE : got.control;
    for (unsigned i = 0; i < SYSTEM_WALLS_MAX; i++) {
        if (got.wall[i].slot == dev) {
            got.wall[i].slot = SLOT_NONE;
            got.wall[i].id   = 0;
        }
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

uint8_t bridge_system_heat_source_get(void) {
    return got.source;
}

bool bridge_system_hot_water_device_get(uint8_t *dev) {
    *dev = got.hot == NOTHING ? BRIDGE_DEVICE_NONE : got.hot;
    return got.hot != SLOT_NONE;
}

uint8_t bridge_system_hot_water_control_get(void) {
    return got.control;
}

uint8_t bridge_system_circuit_get(const uint8_t **doc, size_t *n) {
    *doc = got.circuit_doc;
    *n   = got.circuit_len;
    return got.circuit_len != 0 ? got.circuit : 0;
}

uint8_t system_circuit_number_get(void) {
    return got.circuit != 0 ? got.circuit : 1u;
}

bool bridge_device_interface_get(uint8_t dev, uint16_t *id) {
    for (unsigned i = 0; dev < BRIDGE_DEVICES_MAX && i < SYSTEM_WALLS_MAX; i++) {
        if (got.wall[i].slot == dev) {
            *id = got.wall[i].id;
            return true;
        }
    }
    return false;
}

bool bridge_system_missing_get(struct bridge_system_missing *out) {
    bool wall = false, receiver = false;
    memset(out, 0, sizeof *out);
    uint32_t zones = 0; /* with a device in them */
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        const struct bridge_device *d   = bridge_device_get(i);
        uint64_t                    bit = (uint64_t)1 << i;
        uint8_t                     iid[8];
        int16_t                     c100;
        uint16_t                    id;
        if (d->kind == BRIDGE_KIND_NONE || !device_slot_iid_get(i, iid)) {
            continue;
        }
        out->devices++;
        if (d->kind == BRIDGE_KIND_RECEIVER) {
            receiver = true; /* it measures nothing, and is in no zone */
            out->interface |= bridge_device_interface_get(i, &id) ? 0u : bit;
            continue;
        }
        if (d->zone == 0 && d->kind != BRIDGE_KIND_WALL && !system_is_blank(i)
            && got.control != i) {
            out->zone |= bit;
        }
        if (!bridge_device_offset_get(i, &c100)) {
            out->offset |= bit;
        }
        if (d->kind == BRIDGE_KIND_WALL) {
            wall = true;
            if (!bridge_device_interface_get(i, &id)) {
                out->interface |= bit;
            }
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
    out->home         = !(got.home_flags & HOME_KNOWN);
    out->circuit      = (wall || receiver) && got.circuit_len == 0;
    out->circuit_long = out->circuit && circuit_long;
    out->source       = (wall || receiver) && got.source == SLOT_NONE;
    out->hot_water    = (wall || receiver) && got.hot == SLOT_NONE;
    return out->source || out->hot_water || out->devices == 0 || out->home || out->circuit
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
void system_save(uint8_t out[SYSTEM_SAVE_LEN]) {
    uint8_t *p = out;
    *p++       = SYSTEM_SAVE_VERSION;
    *p++       = got.home_flags;
    for (unsigned i = 0; i < 4u; i++) {
        *p++ = (uint8_t)(got.home >> (8u * i));
    }
    *p++ = got.circuit;
    *p++ = got.circuit_len;
    memcpy(p, got.circuit_doc, SYSTEM_CIRCUIT_MAX);
    p += SYSTEM_CIRCUIT_MAX;
    for (unsigned i = 0; i < SYSTEM_WALLS_MAX; i++) {
        *p++ = got.wall[i].slot;
        *p++ = (uint8_t)got.wall[i].id;
        *p++ = (uint8_t)(got.wall[i].id >> 8);
    }
    for (unsigned i = 0; i < 8u; i++) {
        *p++ = (uint8_t)(got.offset_known >> (8u * i));
    }
    for (unsigned i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        uint16_t v = (uint16_t)got.offset[i];
        *p++       = (uint8_t)v;
        *p++       = (uint8_t)(v >> 8);
    }
    *p++ = got.source;
    *p++ = got.hot;
    *p++ = got.control;
    *p++ = (uint8_t)got.heated;
    *p   = (uint8_t)(got.heated >> 8);
}

bool system_load(const uint8_t *in, size_t len) {
    const uint8_t *w = in + 8u + SYSTEM_CIRCUIT_MAX;
    if (len != SYSTEM_SAVE_LEN || in[0] != SYSTEM_SAVE_VERSION
        || in[1] > (HOME_KNOWN | HOME_DOCUMENT | ZONES_KNOWN) || in[7] > SYSTEM_CIRCUIT_MAX
        || (in[6] == 0 && in[7] != 0)) {
        return false;
    }
    for (unsigned i = 0; i < SYSTEM_WALLS_MAX; i++) {
        uint32_t id = (uint32_t)w[3u * i + 1u] | (uint32_t)w[3u * i + 2u] << 8;
        if (w[3u * i] != SLOT_NONE && (w[3u * i] >= BRIDGE_DEVICES_MAX || !is_interface(id))) {
            return false;
        }
    }
    const uint8_t source = in[len - 5u], hot = in[len - 4u], control = in[len - 3u];
    if ((source != SLOT_NONE && source >= BRIDGE_DEVICES_MAX)
        || (hot < NOTHING && hot >= BRIDGE_DEVICES_MAX)
        || (control != SLOT_NONE && control >= BRIDGE_DEVICES_MAX)) {
        return false;
    }
    system_reset();
    got.source     = source;
    heated_by      = source;
    got.hot        = hot;
    got.control    = control;
    got.heated     = (uint16_t)(in[len - 2u] | in[len - 1u] << 8);
    got.home_flags = in[1];
    for (unsigned i = 0; i < 4u; i++) {
        got.home |= (uint32_t)in[2u + i] << (8u * i);
    }
    got.circuit     = in[6];
    got.circuit_len = in[7];
    memcpy(got.circuit_doc, in + 8, SYSTEM_CIRCUIT_MAX);
    for (unsigned i = 0; i < SYSTEM_WALLS_MAX; i++) {
        got.wall[i].slot = w[3u * i];
        got.wall[i].id   = (uint16_t)(w[3u * i + 1u] | w[3u * i + 2u] << 8);
    }
    const uint8_t *o = w + 3u * SYSTEM_WALLS_MAX;
    for (unsigned i = 0; i < 8u; i++) {
        got.offset_known |= (uint64_t)o[i] << (8u * i);
    }
    o += 8;
    for (unsigned i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        got.offset[i] = (int16_t)(uint16_t)(o[2u * i] | o[2u * i + 1u] << 8);
    }
    return true;
}
