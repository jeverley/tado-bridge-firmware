/* What the bridge must know to run its network with no server
 * (src/local/model/local_learn.h). */
#include "local_learn.h"

#include "coap.h"
#include "devices.h"
#include "zone_feed.h"

#include <stdio.h>
#include <string.h>

#define TAG_FIRST     0x0143u /* opens every device document (PROTOCOL.md:596-616) */
#define TAG_OFFSET    0x0140u
#define TAG_HOME_ID   0x015Cu
#define TAG_INTERFACE 0x015Du
#define SLOT_NONE     0xFFu
#define TAG_ZONE_REC  0x015Eu
#define NOTHING       0xFEu /* nothing drives the hot water */

#define HOME_KNOWN    0x01u
#define HOME_DOCUMENT 0x02u

static struct {
    uint32_t home;
    uint8_t  home_flags;
    uint8_t  circuit, circuit_len;
    uint8_t  circuit_doc[LOCAL_LEARN_CIRCUIT_MAX];
    struct {
        uint8_t  slot;
        uint16_t id;
    } wall[LOCAL_LEARN_WALLS_MAX];
    uint64_t offset_known;
    int16_t  offset[ZONE_DEVICES_MAX];
    uint8_t  source, hot; /* slots */
} got;
static uint64_t blank;
/* The last offset a device's readings gave, 0.1 C, and how often in a row. */
static struct {
    int8_t  tenths;
    uint8_t n;
} seen[ZONE_DEVICES_MAX];
#define SEEN_ENOUGH 3u
#define RESIDUAL    4    /* 0.01 C; 1 to 3 on the air (PROTOCOL.md:2507) */
static uint32_t cycle_s; /* the heat source's first read of its document */
static bool     cycle_timed;

static bool circuit_long;

static struct local_learn_missing logged;
static uint32_t                   look_due;
static unsigned                   looks; /* since the last log; 0: none yet */
static bool                       look_timed;

void local_learn_reset(void) {
    memset(&got, 0, sizeof got);
    for (unsigned i = 0; i < LOCAL_LEARN_WALLS_MAX; i++) {
        got.wall[i].slot = SLOT_NONE;
    }
    got.source = got.hot = SLOT_NONE;
    blank                = 0;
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

void local_learn_home(const char *path) {
    uint32_t v = 0;
    if (got.home_flags != 0 || *path == 0) {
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
        got.home       = v;
        got.home_flags = HOME_KNOWN;
    }
}

static bool usable(uint32_t id) {
    return id != 0 && id != 112u && id != 200u && id < 0x7FFFu;
}

static void interface_is(uint8_t dev, const uint8_t *tlv, size_t n) {
    uint32_t id;
    unsigned at = LOCAL_LEARN_WALLS_MAX;
    if (!find_uint(tlv, n, TAG_INTERFACE, &id) || !usable(id)) {
        return;
    }
    for (unsigned i = LOCAL_LEARN_WALLS_MAX; i-- > 0;) {
        if (got.wall[i].slot == dev) {
            at = i;
            break;
        }
        if (got.wall[i].slot == SLOT_NONE) {
            at = i;
        }
    }
    if (at < LOCAL_LEARN_WALLS_MAX) {
        got.wall[at].slot = dev;
        got.wall[at].id   = (uint16_t)id;
    }
}

void local_learn_document(uint8_t dev, const uint8_t *tlv, size_t n) {
    uint32_t       v;
    const uint8_t *p;
    size_t         l;
    /* An empty write only asks the device to read again. */
    if (dev >= ZONE_DEVICES_MAX || !find_uint(tlv, n, TAG_FIRST, &v)) {
        return;
    }
    if (find_uint(tlv, n, TAG_HOME_ID, &v) && v != 0) {
        got.home       = v;
        got.home_flags = HOME_KNOWN | HOME_DOCUMENT;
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
        local_learn_offset_set(dev, c100);
    }
    blank &= ~((uint64_t)1 << dev);
    interface_is(dev, tlv, n);
    bool zones = false, hot = false;
    for (size_t i = 0; i + 3u <= n && i + 3u + tlv[i + 2] <= n; i += 3u + tlv[i + 2]) {
        if ((uint16_t)(tlv[i] << 8 | tlv[i + 1]) == TAG_ZONE_REC && tlv[i + 2] == 2u) {
            zones = true;
            hot   = hot || tlv[i + 4] == 0;
        }
    }
    if (hot) {
        got.hot = dev;
    } else if (zones && (got.hot == dev || (got.hot == SLOT_NONE && got.source == dev))) {
        got.hot = NOTHING;
    }
}

void local_learn_offset_set(uint8_t dev, int16_t c100) {
    if (dev < ZONE_DEVICES_MAX) {
        got.offset[dev] = c100;
        got.offset_known |= (uint64_t)1 << dev;
        seen[dev].n = 0;
    }
}

void local_learn_blank(uint8_t dev) {
    if (dev < ZONE_DEVICES_MAX) {
        blank |= (uint64_t)1 << dev;
        if (!(got.offset_known >> dev & 1u)) {
            local_learn_offset_set(dev, 0);
        }
    }
}

bool local_learn_is_blank(uint8_t dev) {
    return dev < ZONE_DEVICES_MAX && (blank >> dev & 1u);
}

void local_learn_readings(uint8_t dev, int16_t with_c100, int16_t without_c100) {
    int d = with_c100 - without_c100;
    int t = (d + (d < 0 ? -5 : 5)) / 10;
    if (dev >= ZONE_DEVICES_MAX || t < -100 || t > 100 || d - 10 * t > RESIDUAL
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
        if (!local_learn_offset(dev, &held) || held - o > 9 || o - held > 9) {
            got.offset[dev] = (int16_t)o;
            got.offset_known |= (uint64_t)1 << dev;
        }
    }
}

void local_learn_source(uint8_t dev) {
    if (dev < ZONE_DEVICES_MAX && got.source != dev) {
        got.source  = dev;
        cycle_timed = false;
    }
}

void local_learn_hot_water(uint8_t dev) {
    if (dev < ZONE_DEVICES_MAX) {
        got.hot = dev;
    }
}

void local_learn_cycle(uint8_t dev, uint32_t now_s) {
    if (dev != got.source || got.hot != SLOT_NONE) {
        return;
    }
    if (!cycle_timed) {
        cycle_timed = true;
        cycle_s     = now_s;
    } else if (now_s - cycle_s >= LOCAL_LEARN_CYCLE_S) {
        got.hot = NOTHING;
    }
}

void local_learn_codes(uint8_t dev, const uint8_t *tlv, size_t n) {
    if (dev < ZONE_DEVICES_MAX) {
        interface_is(dev, tlv, n);
    }
}

void local_learn_circuit(uint8_t circuit, const uint8_t *tlv, size_t n, bool more) {
    if (circuit == 0 || tlv == NULL || n == 0 || (got.circuit != 0 && circuit > got.circuit)) {
        return;
    }
    circuit_long = more || n > LOCAL_LEARN_CIRCUIT_MAX;
    /* The document kept is out of date once a longer one was seen. */
    memset(got.circuit_doc, 0, sizeof got.circuit_doc);
    got.circuit     = circuit_long ? 0 : circuit;
    got.circuit_len = circuit_long ? 0 : (uint8_t)n;
    memcpy(got.circuit_doc, tlv, got.circuit_len);
}

void local_learn_device_clear(uint8_t dev) {
    if (dev >= ZONE_DEVICES_MAX) {
        return;
    }
    got.offset_known &= ~((uint64_t)1 << dev);
    got.offset[dev] = 0;
    blank &= ~((uint64_t)1 << dev);
    seen[dev].n = 0;
    if (got.source == dev) {
        got.source  = SLOT_NONE;
        cycle_timed = false;
    }
    got.hot = got.hot == dev ? SLOT_NONE : got.hot;
    for (unsigned i = 0; i < LOCAL_LEARN_WALLS_MAX; i++) {
        if (got.wall[i].slot == dev) {
            got.wall[i].slot = SLOT_NONE;
            got.wall[i].id   = 0;
        }
    }
}

bool local_learn_home_get(uint32_t *home) {
    if (home) {
        *home = got.home;
    }
    return got.home_flags != 0;
}

bool local_learn_offset(uint8_t dev, int16_t *c100) {
    if (dev >= ZONE_DEVICES_MAX || !(got.offset_known >> dev & 1u)) {
        return false;
    }
    *c100 = got.offset[dev];
    return true;
}

uint8_t local_learn_source_get(void) {
    return got.source;
}

bool local_learn_hot_water_get(uint8_t *dev) {
    *dev = got.hot == NOTHING ? ZONE_DEV_NONE : got.hot;
    return got.hot != SLOT_NONE;
}

uint8_t local_learn_circuit_get(const uint8_t **doc, size_t *n) {
    *doc = got.circuit_doc;
    *n   = got.circuit_len;
    return got.circuit;
}

bool local_learn_interface(uint8_t dev, uint16_t *id) {
    for (unsigned i = 0; dev < ZONE_DEVICES_MAX && i < LOCAL_LEARN_WALLS_MAX; i++) {
        if (got.wall[i].slot == dev) {
            *id = got.wall[i].id;
            return true;
        }
    }
    return false;
}

bool local_learn_missing(struct local_learn_missing *out) {
    bool wall = false;
    memset(out, 0, sizeof *out);
    uint32_t rooms = 0; /* with a device in them */
    for (uint8_t i = 0; i < ZONE_DEVICES_MAX; i++) {
        const struct zone_device *d   = zone_model_device(i);
        uint64_t                  bit = (uint64_t)1 << i;
        uint8_t                   iid[8];
        int16_t                   c100;
        uint16_t                  id;
        if (d->kind == ZONE_KIND_NONE || !device_iid(i, iid)) {
            continue;
        }
        out->devices++;
        if (d->zone == 0 && d->kind != ZONE_KIND_WALL && !local_learn_is_blank(i)) {
            out->zone |= bit;
        }
        if (!local_learn_offset(i, &c100)) {
            out->offset |= bit;
        }
        if (d->kind == ZONE_KIND_WALL) {
            wall = true;
            if (!local_learn_interface(i, &id)) {
                out->interface |= bit;
            }
        }
        for (unsigned r = 0; r < ZONE_ROOMS_MAX && d->zone != 0; r++) {
            const struct zone_room *room = zone_model_slot(r);
            if (room->used && room->zone == d->zone) {
                rooms |= (uint32_t)1 << r;
            }
        }
    }
    for (unsigned r = 0; r < ZONE_ROOMS_MAX; r++) {
        if ((rooms >> r & 1u) && zone_model_slot(r)->measuring == ZONE_DEV_NONE) {
            out->measuring |= (uint32_t)1 << r;
        }
    }
    out->home         = got.home_flags == 0;
    out->circuit      = wall && got.circuit == 0;
    out->circuit_long = out->circuit && circuit_long;
    out->source       = wall && got.source == SLOT_NONE;
    out->hot_water    = wall && got.hot == SLOT_NONE;
    return out->source || out->hot_water || out->devices == 0 || out->home || out->circuit
           || out->zone || out->offset || out->interface || out->measuring;
}

static bool same(const struct local_learn_missing *a, const struct local_learn_missing *b) {
    return a->devices == b->devices && a->home == b->home && a->circuit == b->circuit
           && a->circuit_long == b->circuit_long && a->source == b->source
           && a->hot_water == b->hot_water && a->zone == b->zone && a->offset == b->offset
           && a->interface == b->interface && a->measuring == b->measuring;
}

bool local_learn_due(uint32_t now_ms, struct local_learn_missing *out) {
    if (!look_timed) {
        look_timed = true;
        look_due   = now_ms + LOCAL_LEARN_LOOK_MS;
    }
    if ((int32_t)(now_ms - look_due) < 0) {
        return false;
    }
    look_due = now_ms + LOCAL_LEARN_LOOK_MS;
    (void)local_learn_missing(out);
    if (looks != 0 && looks < LOCAL_LEARN_LOOKS && same(out, &logged)) {
        looks++;
        return false;
    }
    looks  = 1;
    logged = *out;
    return true;
}

void local_learn_list(uint64_t bits, char *out, size_t n) {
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
void local_learn_save(uint8_t out[LOCAL_LEARN_SAVE_LEN]) {
    uint8_t *p = out;
    *p++       = LOCAL_LEARN_SAVE_VERSION;
    *p++       = got.home_flags;
    for (unsigned i = 0; i < 4u; i++) {
        *p++ = (uint8_t)(got.home >> (8u * i));
    }
    *p++ = got.circuit;
    *p++ = got.circuit_len;
    memcpy(p, got.circuit_doc, LOCAL_LEARN_CIRCUIT_MAX);
    p += LOCAL_LEARN_CIRCUIT_MAX;
    for (unsigned i = 0; i < LOCAL_LEARN_WALLS_MAX; i++) {
        *p++ = got.wall[i].slot;
        *p++ = (uint8_t)got.wall[i].id;
        *p++ = (uint8_t)(got.wall[i].id >> 8);
    }
    for (unsigned i = 0; i < 8u; i++) {
        *p++ = (uint8_t)(got.offset_known >> (8u * i));
    }
    for (unsigned i = 0; i < ZONE_DEVICES_MAX; i++) {
        uint16_t v = (uint16_t)got.offset[i];
        *p++       = (uint8_t)v;
        *p++       = (uint8_t)(v >> 8);
    }
    *p++ = got.source;
    *p   = got.hot;
}

bool local_learn_load(const uint8_t *in, size_t len) {
    const uint8_t *w = in + 8u + LOCAL_LEARN_CIRCUIT_MAX;
    if (len != LOCAL_LEARN_SAVE_LEN || in[0] != LOCAL_LEARN_SAVE_VERSION
        || in[1] > (HOME_KNOWN | HOME_DOCUMENT) || in[7] > LOCAL_LEARN_CIRCUIT_MAX
        || (in[6] == 0) != (in[7] == 0)) {
        return false;
    }
    for (unsigned i = 0; i < LOCAL_LEARN_WALLS_MAX; i++) {
        uint32_t id = (uint32_t)w[3u * i + 1u] | (uint32_t)w[3u * i + 2u] << 8;
        if (w[3u * i] != SLOT_NONE && (w[3u * i] >= ZONE_DEVICES_MAX || !usable(id))) {
            return false;
        }
    }
    const uint8_t source = in[len - 2u], hot = in[len - 1u];
    if ((source != SLOT_NONE && source >= ZONE_DEVICES_MAX)
        || (hot < NOTHING && hot >= ZONE_DEVICES_MAX)) {
        return false;
    }
    local_learn_reset();
    got.source     = source;
    got.hot        = hot;
    got.home_flags = in[1];
    for (unsigned i = 0; i < 4u; i++) {
        got.home |= (uint32_t)in[2u + i] << (8u * i);
    }
    got.circuit     = in[6];
    got.circuit_len = in[7];
    memcpy(got.circuit_doc, in + 8, LOCAL_LEARN_CIRCUIT_MAX);
    for (unsigned i = 0; i < LOCAL_LEARN_WALLS_MAX; i++) {
        got.wall[i].slot = w[3u * i];
        got.wall[i].id   = (uint16_t)(w[3u * i + 1u] | w[3u * i + 2u] << 8);
    }
    const uint8_t *o = w + 3u * LOCAL_LEARN_WALLS_MAX;
    for (unsigned i = 0; i < 8u; i++) {
        got.offset_known |= (uint64_t)o[i] << (8u * i);
    }
    o += 8;
    for (unsigned i = 0; i < ZONE_DEVICES_MAX; i++) {
        got.offset[i] = (int16_t)(uint16_t)(o[2u * i] | o[2u * i + 1u] << 8);
    }
    return true;
}
