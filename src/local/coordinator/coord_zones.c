/* Setting up zones with no server. See coord_zones.h. */
#include "coord_zones.h"

#include "coord_schedule.h"

#include "local/framework_port.h"
#include "local/model/devices.h"
#include "local/model/local_keep.h"
#include "local/model/local_kvs.h"
#include "local/model/local_learn.h"
#include "local/model/zone_feed.h"

#include <stdio.h>
#include <string.h>

#define BLOCK_SZX 3u /* 128 bytes, as the cloud's */
/* A wireless sensor's: 64. It asks for 128 each time, and counts in the size
 * it was served (PROTOCOL.md:2640-2662). */
#define SENSOR_SZX  2u
#define ETAG_LEN    8u
#define VALVE_ID    0x0070u /* 015d of every valve; no other value works (PROTOCOL.md:626) */
#define ROLE_OWNER  0x0Du
#define ROLE_MEMBER 0x05u
/* The device that drives the boiler, in its own zone, as its owner or not,
 * and in any other (PROTOCOL.md:1670-1725; emu.go initialNodeTable()). */
#define ROLE_SOURCE_OWNER  0x0Bu
#define ROLE_SOURCE_MEMBER 0x03u
#define ROLE_SOURCE        0x02u
/* A document other than a zone's by its number. */
#define DOC_DEVICE  0u
#define DOC_CIRCUIT 0xFFu
#define NO_ZONE     0xFFu
#define OFFSET_MAX  1000 /* the app's range */
/* The cloud's defaults: detection on, 15 minutes; the controller's gains. */
#define WINDOW_S  900u
#define REFRESH_S 900u
#define GAIN_P    1000u
#define GAIN_I    500u
#define GAIN_D    1500u

_Static_assert(COORD_ZONES_SAVE_MAX <= LOCAL_KVS_VALUE_MAX, "the store takes it");
_Static_assert(1184u + 420u + 60u + 436u + 4u + COORD_ZONES_SAVE_MAX <= LOCAL_KVS_ARENA,
               "beside all else it holds (local_kvs.h)");
_Static_assert(ZONE_DEVICES_MAX == 64u, "a bit per slot");

static uint64_t ours;   /* devices whose documents are this file's */
static uint64_t due;    /* ... that have not read the newest yet */
static uint64_t served; /* devices reading ours: a later block is ours too */
static uint64_t fresh;  /* told their zone, and it has not run yet: they need its state */
static uint8_t  told[ZONE_DEVICES_MAX];
static uint32_t tell_ms;
static bool     tell_timed, dirty;
static uint8_t  tell_next;
static uint8_t  source_was; /* what the zones' documents name as driving the boiler */
static bool     source_seen;

static uint64_t bit(uint8_t dev) {
    return (uint64_t)1 << dev;
}

/* --- Facts ------------------------------------------------------------------------ */
static bool live(uint8_t dev, uint8_t iid[8]) {
    return dev < ZONE_DEVICES_MAX && device_iid(dev, iid);
}

static bool in_zone(uint8_t dev, uint8_t zone) {
    uint8_t iid[8];
    return zone != 0 && dev < ZONE_DEVICES_MAX && zone_model_device(dev)->zone == zone
           && live(dev, iid);
}

/* The wall thermostat that drives the boiler, or ZONE_DEV_NONE. */
static uint8_t source_dev(void) {
    uint8_t dev = local_learn_source_get(), iid[8];
    return live(dev, iid) && zone_model_device(dev)->kind == ZONE_KIND_WALL ? dev : ZONE_DEV_NONE;
}

static bool drives_hot_water(uint8_t dev) {
    uint8_t hot;
    return local_learn_hot_water_get(&hot) && hot == dev;
}

static unsigned members(uint8_t zone) {
    unsigned n = 0;
    for (uint8_t i = 0; i < ZONE_DEVICES_MAX; i++) {
        n += in_zone(i, zone);
    }
    return n;
}

static bool offset_known(uint8_t dev) {
    int16_t c100;
    return local_learn_offset(dev, &c100);
}

/* What the document of the thermostat that drives the boiler takes: a
 * record for each zone names its owner too. */
static bool source_known(uint8_t dev) {
    const uint8_t *doc;
    size_t         n;
    uint16_t       id;
    uint8_t        hot, iid[8];
    if (!local_learn_home_get(NULL) || !local_learn_interface(dev, &id)
        || local_learn_circuit_get(&doc, &n) == 0 || !offset_known(dev)
        || !local_learn_hot_water_get(&hot) || (hot != dev && live(hot, iid))) {
        return false;
    }
    for (size_t i = 0; i < ZONE_ROOMS_MAX; i++) {
        const struct zone_room *r = zone_model_slot(i);
        if (r->used && members(r->zone) != 0 && !in_zone(r->measuring, r->zone)) {
            return false;
        }
    }
    return true;
}

/* Whether documents can be made for this network (coord_zones.h). */
static enum coord_zones_rc network(void) {
    enum coord_zones_rc rc     = COORD_ZONES_OK;
    const uint8_t       source = source_dev();
    uint8_t             iid[8];
    for (uint8_t i = 0; i < ZONE_DEVICES_MAX; i++) {
        if (!live(i, iid)) {
            continue;
        }
        if (zone_model_device(i)->kind == ZONE_KIND_NONE) {
            return COORD_ZONES_UNKNOWN_KIND;
        }
        if (zone_model_device(i)->kind == ZONE_KIND_WALL && i != source) {
            rc = source == ZONE_DEV_NONE ? COORD_ZONES_NOT_LEARNED : COORD_ZONES_WALL;
        }
    }
    if (rc == COORD_ZONES_OK && source != ZONE_DEV_NONE && !source_known(source)) {
        rc = COORD_ZONES_NOT_LEARNED;
    }
    return rc;
}

enum coord_zones_rc coord_zones_ready(void) {
    return network();
}

/* The same, and that no device of the zones an edit touches would lose its
 * offset. */
static enum coord_zones_rc editable(uint8_t zone, uint8_t other, uint8_t dev) {
    enum coord_zones_rc rc = network();
    for (uint8_t i = 0; rc == COORD_ZONES_OK && i < ZONE_DEVICES_MAX; i++) {
        if ((i == dev || in_zone(i, zone) || in_zone(i, other)) && !offset_known(i)) {
            rc = COORD_ZONES_NOT_LEARNED;
        }
    }
    return rc;
}

/* The device that measures the zone: the one that does now, else the first.
 * One must: no device takes it over by itself. */
static uint8_t elect(uint8_t zone) {
    const struct zone_room *r = zone_model_room(zone);
    if (r == NULL) {
        return ZONE_DEV_NONE;
    }
    if (in_zone(r->measuring, zone)) {
        return r->measuring;
    }
    for (uint8_t i = 0; i < ZONE_DEVICES_MAX; i++) {
        if (in_zone(i, zone)) {
            return i;
        }
    }
    return ZONE_DEV_NONE;
}

/* --- Documents -------------------------------------------------------------------- */
/* A document is made twice, never held: first for its length and its ETag
 * (FNV-1a, 64 bits, as freedo's), then for the block that was asked for. */
struct sink {
    size_t   at;
    uint64_t hash;
    size_t   from, cap, n;
    uint8_t *out; /* NULL: only the length and the hash */
};

static void put(struct sink *s, const void *b, size_t n) {
    const uint8_t *p = b;
    for (size_t i = 0; i < n; i++, s->at++) {
        s->hash = (s->hash ^ p[i]) * 0x100000001B3u;
        if (s->out && s->at >= s->from && s->n < s->cap) {
            s->out[s->n++] = p[i];
        }
    }
}

static void put_tlv(struct sink *s, uint16_t tag, const void *v, size_t n) {
    const uint8_t h[3] = {(uint8_t)(tag >> 8), (uint8_t)tag, (uint8_t)n};
    put(s, h, sizeof h);
    put(s, v, n);
}

static void put_u8(struct sink *s, uint16_t tag, uint8_t v) {
    put_tlv(s, tag, &v, 1);
}

static void put_u16(struct sink *s, uint16_t tag, uint16_t v) {
    const uint8_t b[2] = {(uint8_t)(v >> 8), (uint8_t)v};
    put_tlv(s, tag, b, 2);
}

static void put_uri(struct sink *s, uint16_t tag, uint8_t dev, const char *what) {
    char    t[56];
    uint8_t d[8] = {0};
    (void)live(dev, d);
    int n = snprintf(t,
                     sizeof t,
                     "coap://[fe80:0:0:0:%x:%x:%x:%x]/z/%s",
                     (unsigned)(d[0] << 8 | d[1]),
                     (unsigned)(d[2] << 8 | d[3]),
                     (unsigned)(d[4] << 8 | d[5]),
                     (unsigned)(d[6] << 8 | d[7]),
                     what);
    put_tlv(s, tag, t, (size_t)n);
}

static void put_record(struct sink *s, uint8_t role, uint8_t zone) {
    const uint8_t rec[2] = {role, zone};
    put_tlv(s, 0x015E, rec, sizeof rec);
}

/* A record for each zone, as the thermostat that drives the boiler heats
 * them all; the hot water's is first, as the cloud's. */
static void put_source_records(struct sink *s, uint8_t dev) {
    if (drives_hot_water(dev)) {
        put_record(s, ROLE_OWNER, 0);
    }
    for (uint8_t z = 1; z <= ZONE_NUM_MAX; z++) {
        const struct zone_room *r = zone_model_room(z);
        if (r != NULL && members(z) != 0) {
            put_record(s,
                       !in_zone(dev, z)      ? ROLE_SOURCE
                       : r->measuring == dev ? ROLE_SOURCE_OWNER
                                             : ROLE_SOURCE_MEMBER,
                       z);
        }
    }
}

/* The device's own document, in the cloud's order (build_resources.go
 * configDocDefaults()). */
static void device_document(struct sink *s, uint8_t dev) {
    const struct zone_device *d      = zone_model_device(dev);
    const struct zone_room   *r      = zone_model_room(d->zone);
    const bool                valve  = d->kind == ZONE_KIND_VALVE;
    const bool                source = dev == source_dev();
    uint32_t                  home   = 0;
    uint16_t                  id     = VALVE_ID;
    int16_t                   offset;
    (void)local_learn_home_get(&home);
    put_u8(s, 0x0143, 0);
    if (local_learn_offset(dev, &offset)) {
        put_u16(s, 0x0140, (uint16_t)offset);
    }
    if (valve || (source && local_learn_interface(dev, &id))) {
        put_u16(s, 0x015D, id);
    }
    const uint8_t h[4] = {
        (uint8_t)(home >> 24), (uint8_t)(home >> 16), (uint8_t)(home >> 8), (uint8_t)home};
    put_tlv(s, 0x015C, h, sizeof h);
    put_u8(s, 0x02B3, 0);
    if (valve) {
        put_u16(s, 0x021A, 0);
        put_u8(s, 0x0149, 0);
    }
    if (source) {
        put_source_records(s, dev);
    } else {
        put_record(s, r && r->measuring == dev ? ROLE_OWNER : ROLE_MEMBER, d->zone);
    }
    put_u16(s, 0x0158, source ? 0u : 0x0200u);
}

/* What else the ETag of the thermostat that drives the boiler stands for.
 * It reads the circuit's document, and follows another owner of a zone,
 * only after a new document of its own (emu.go flowETagInput(),
 * measureETagInput()). */
static void put_source_etag(struct sink *s) {
    const uint8_t *doc;
    size_t         n;
    const uint8_t  c = local_learn_circuit_get(&doc, &n);
    put(s, &c, 1);
    put(s, doc, n);
    for (size_t i = 0; i < ZONE_ROOMS_MAX; i++) {
        const struct zone_room *r = zone_model_slot(i);
        if (r->used && members(r->zone) != 0) {
            put(s, &r->zone, 1);
            put_uri(s, 0x6040, r->measuring, "p");
        }
    }
}

/* One entry for each device of the zone, its owner first. */
static void put_members(struct sink *s, uint16_t tag, uint8_t zone, const char *what, bool valves) {
    uint8_t owner = zone_model_room(zone)->measuring;
    for (unsigned i = 0; i <= ZONE_DEVICES_MAX; i++) {
        uint8_t dev = i == 0 ? owner : (uint8_t)(i - 1u);
        if (!in_zone(dev, zone) || (i != 0 && dev == owner)
            || (valves && zone_model_device(dev)->kind != ZONE_KIND_VALVE)) {
            continue;
        }
        put_uri(s, tag, dev, what);
    }
}

/* The zone's document. */
static void zone_document(struct sink *s, uint8_t zone) {
    const uint8_t owner = zone_model_room(zone)->measuring, source = source_dev();
    put_u8(s, 0x6020, 1);
    put_u8(s, 0x63E0, 1);
    put_uri(s, 0x63A0, owner, "s");
    put_members(s, 0x8200, zone, "cpe", true);
    put_members(s, 0x8400, zone, "p", false);
    if (source != ZONE_DEV_NONE && !in_zone(source, zone)) {
        put_uri(s, 0x8000, source, "s");
    }
    put_members(s, 0x8000, zone, "s", false);
    if (source != ZONE_DEV_NONE) {
        const uint8_t *doc;
        size_t         n;
        put_u8(s, 0x6060, local_learn_circuit_get(&doc, &n));
    }
    put_uri(s, 0x6040, owner, "p");
    put_u16(s, 0x6080, GAIN_P);
    put_u16(s, 0x60A0, GAIN_I);
    put_u16(s, 0x60C0, GAIN_D);
    put_u8(s, 0x60E0, 1);
    put_u16(s, 0x62C0, WINDOW_S);
    put_u16(s, 0x6380, REFRESH_S);
}

/* The hot water's, whose only device is dev (the cloud names it twice). */
static void hot_water_document(struct sink *s, uint8_t dev) {
    put_u8(s, 0x6020, 2);
    put_u8(s, 0x63E0, 1);
    put_uri(s, 0x63A0, dev, "s");
    put_uri(s, 0x8400, dev, "p");
    put_uri(s, 0x8400, dev, "p");
    put_uri(s, 0x8000, dev, "s");
}

/* what: DOC_DEVICE the device's own, DOC_CIRCUIT, or a zone's number.
 * Returns the whole length; n bytes of it from from on are in out. */
static size_t document(uint8_t  dev,
                       uint8_t  what,
                       uint8_t  etag[ETAG_LEN],
                       size_t   from,
                       uint8_t *out,
                       size_t   cap,
                       size_t  *n) {
    struct sink s = {.hash = 0xCBF29CE484222325u};
    for (unsigned pass = 0; pass < 2u; pass++) {
        if (pass == 1u) {
            if (what == DOC_DEVICE && dev == source_dev()) {
                put_source_etag(&s);
            }
            for (unsigned i = 0; i < ETAG_LEN; i++) {
                etag[i] = (uint8_t)(s.hash >> (56u - 8u * i));
            }
            s = (struct sink){.from = from, .cap = cap, .out = out};
        }
        if (what == DOC_CIRCUIT) {
            const uint8_t *doc;
            size_t         dl;
            (void)local_learn_circuit_get(&doc, &dl);
            put(&s, doc, dl);
        } else if (what == ZONE_FEED_HOT_WATER) {
            hot_water_document(&s, dev);
        } else if (what != DOC_DEVICE) {
            zone_document(&s, what);
        } else {
            device_document(&s, dev);
        }
    }
    *n = s.n;
    return s.at;
}

/* --- Requests --------------------------------------------------------------------- */
static bool option(const struct coap_msg *m, unsigned want, const uint8_t **v, size_t *vl) {
    size_t   pos = 0;
    unsigned num = 0;
    while (coap_next_option(m, &pos, &num, v, vl)) {
        if (num == want) {
            return true;
        }
    }
    return false;
}

/* N in h/<home>/<z or c>/<N>/<what>, ZONE_FEED_HOT_WATER for zone 0, or
 * NO_ZONE. */
static uint8_t number_path(const struct coap_msg *m, char plane, const char *what) {
    size_t         pos = 0, vl;
    unsigned       num = 0, n = 0, z = 0;
    const uint8_t *v;
    while (coap_next_option(m, &pos, &num, &v, &vl)) {
        if (num != COAP_OPT_URI_PATH) {
            continue;
        }
        bool ok = true;
        if (n == 0) {
            ok = vl == 1u && v[0] == 'h';
        } else if (n == 2u) {
            ok = vl == 1u && v[0] == (uint8_t)plane;
        } else if (n == 3u) {
            ok = vl >= 1u && vl <= 2u;
            for (size_t i = 0; ok && i < vl; i++) {
                ok = v[i] >= '0' && v[i] <= '9';
                z  = z * 10u + (unsigned)(v[i] - '0');
            }
        } else if (n == 4u) {
            ok = vl == strlen(what) && memcmp(v, what, vl) == 0;
        } else {
            ok = n == 1u;
        }
        if (!ok) {
            return NO_ZONE;
        }
        n++;
    }
    return n != 5u ? NO_ZONE : (uint8_t)(z == 0 ? ZONE_FEED_HOT_WATER : z);
}

static uint8_t zone_path(const struct coap_msg *m, const char *what) {
    return number_path(m, 'z', what);
}

/* d/<serial>/config */
static bool device_path(const struct coap_msg *m) {
    size_t         pos = 0, vl;
    unsigned       num = 0, n = 0;
    const uint8_t *v;
    while (coap_next_option(m, &pos, &num, &v, &vl)) {
        if (num == COAP_OPT_URI_PATH) {
            if ((n == 0 && !(vl == 1u && v[0] == 'd'))
                || (n == 2u && !(vl == 6u && memcmp(v, "config", 6) == 0))) {
                return false;
            }
            n++;
        }
    }
    return n == 3u;
}

static bool
answer_document(uint8_t dev, uint8_t what, const struct coap_msg *m, uint8_t *out, size_t *len) {
    const uint8_t     *tag;
    size_t             tl  = 0;
    uint32_t           num = 0;
    bool               more;
    const bool         sensor = zone_model_device(dev)->kind == ZONE_KIND_SENSOR;
    const unsigned     max    = sensor ? SENSOR_SZX : BLOCK_SZX;
    unsigned           szx    = max;
    enum coap_block_rc b      = coap_block(m, COAP_OPT_BLOCK2, &num, &more, &szx);
    const bool         held   = option(m, COAP_OPT_ETAG, &tag, &tl) && tl != 0;
    /* A device that holds a document keeps it unless it is one of ours to
     * change; one that holds none was reset or is new. */
    if (b == COAP_BLOCK_BAD || (!(ours & bit(dev)) && (num != 0 ? !(served & bit(dev)) : held))) {
        return false;
    }
    uint8_t body[128], etag[ETAG_LEN];
    size_t  n;
    if (b == COAP_BLOCK_NONE) {
        num = 0;
        szx = max;
    } else if (szx > max) {
        num = sensor ? num : num << (szx - max);
        szx = max;
    }
    const size_t size = (size_t)16u << szx, from = (size_t)num * size;
    const size_t whole = document(dev, what, etag, from, body, size, &n);
    const bool   same  = num == 0 && held && tl == ETAG_LEN && memcmp(tag, etag, ETAG_LEN) == 0;
    struct coap_writer w;
    if (!same && num != 0 && from >= whole) {
        return false;
    }
    coap_begin(&w,
               out,
               COORD_ZONES_ANSWER_MAX,
               COAP_ACK,
               same ? COAP_VALID : COAP_CONTENT,
               m->mid,
               m->token,
               m->tkl);
    coap_option(&w, COAP_OPT_ETAG, etag, ETAG_LEN);
    more = from + n < whole;
    if (b != COAP_BLOCK_NONE || more) {
        uint8_t v[3];
        size_t  vl = coap_block1_put(num, more && !same, szx, v); /* the same form in Block2 */
        coap_option(&w, COAP_OPT_BLOCK2, v, vl);
    }
    if (!same) {
        coap_payload(&w, body, n);
        served |= bit(dev);
        if (what == DOC_DEVICE) {
            fresh |= bit(dev);
        }
    }
    if (what != DOC_DEVICE && (same || !more)) {
        due &= ~bit(dev); /* it reads its own first, then the zone's */
        told[dev] = 0;
    }
    *len = w.overflow ? 0u : w.len;
    return *len != 0;
}

/* Whether the device has a record for the zone: its own, and for the
 * thermostat that drives the boiler every zone. */
static bool has_zone(uint8_t dev, uint8_t z) {
    if (z == NO_ZONE) {
        return false;
    }
    if (z == ZONE_FEED_HOT_WATER) {
        return dev == source_dev() && drives_hot_water(dev);
    }
    return in_zone(dev, z)
           || (dev == source_dev() && zone_model_room(z) != NULL && members(z) != 0);
}

bool coord_zones_answer(uint8_t                dev,
                        const struct coap_msg *m,
                        uint8_t                out[COORD_ZONES_ANSWER_MAX],
                        size_t                *len) {
    *len = 0;
    if (dev >= ZONE_DEVICES_MAX || m->type != COAP_CON) {
        return false;
    }
    const struct zone_device *d      = zone_model_device(dev);
    const uint8_t             source = source_dev();
    if (m->code == COAP_PUT) {
        const uint8_t own = d->zone != 0 ? d->zone : ZONE_FEED_HOT_WATER;
        if (zone_path(m, "act") == own || zone_path(m, "overlay") == own) {
            fresh &= ~bit(dev); /* its zone runs */
        }
        return false;
    }
    if (m->code != COAP_GET || d->kind == ZONE_KIND_NONE) {
        return false;
    }
    if (dev == source) {
        /* Its boiler interface starts only once it has this one, whoever
         * its own document came from (PROTOCOL.md:639-645). */
        const uint8_t *doc;
        size_t         n;
        const uint8_t  c = local_learn_circuit_get(&doc, &n);
        if (c != 0 && number_path(m, 'c', "config") == c) {
            return answer_document(dev, DOC_CIRCUIT, m, out, len);
        }
    }
    if ((d->zone == 0 && dev != source) || !local_learn_home_get(NULL)
        || network() != COORD_ZONES_OK || !offset_known(dev)) {
        return false;
    }
    const struct zone_room *r = zone_model_room(d->zone);
    if (d->zone != 0 && (r == NULL || !in_zone(r->measuring, d->zone))) {
        return false;
    }
    if (device_path(m)) {
        return answer_document(dev, DOC_DEVICE, m, out, len);
    }
    uint8_t z = zone_path(m, "config");
    if (has_zone(dev, z)) {
        return answer_document(dev, z, m, out, len);
    }
    z = zone_path(m, "s");
    if ((fresh & bit(dev)) && has_zone(dev, z)) {
        /* A device in a new zone has no state for it, and one that moved
         * has its old zone's. */
        uint8_t            b[ZONE_FEED_BLOCK_MAX];
        size_t             n = zone_feed_block(z, b);
        struct coap_writer w;
        if (n == 0) {
            return false;
        }
        coap_begin(
            &w, out, COORD_ZONES_ANSWER_MAX, COAP_ACK, COAP_CONTENT, m->mid, m->token, m->tkl);
        coap_payload(&w, b, n);
        *len = w.overflow ? 0u : w.len;
        return *len != 0;
    }
    return false;
}

/* --- Commands --------------------------------------------------------------------- */
static bool name_good(const char *s) {
    size_t n = s ? strlen(s) : 0;
    if (n == 0 || n >= ZONE_NAME_MAX) {
        return false;
    }
    for (; *s; s++) {
        if ((unsigned char)*s < 0x20u || *s == 0x7F) {
            return false;
        }
    }
    return true;
}

/* The zone was edited: its owner is settled, and its devices' documents are
 * this file's from now on, as is that of the thermostat that drives the
 * boiler. */
static void edited(uint8_t zone) {
    const uint8_t source = source_dev();
    (void)zone_model_set_measuring(zone, elect(zone));
    for (uint8_t i = 0; i < ZONE_DEVICES_MAX; i++) {
        if (in_zone(i, zone) || i == source) {
            ours |= bit(i);
            due |= bit(i);
            told[i] = 0;
        }
    }
    zone_feed_placed(ours);
    dirty = true;
}

enum coord_zones_rc coord_zones_create(const char *name, uint8_t *zone) {
    if (!name_good(name)) {
        return COORD_ZONES_NAME;
    }
    enum coord_zones_rc rc = network();
    if (rc != COORD_ZONES_OK) {
        return rc;
    }
    unsigned used = 0;
    for (size_t i = 0; i < ZONE_ROOMS_MAX; i++) {
        used += zone_model_slot(i)->used;
    }
    if (used == ZONE_ROOMS_MAX) {
        return COORD_ZONES_FULL;
    }
    for (uint8_t z = 1; z <= ZONE_NUM_MAX; z++) {
        if (zone_model_room(z) == NULL && zone_feed_block_new(z)) {
            if (zone_model_room_add(z, name) == NULL) {
                return COORD_ZONES_FULL;
            }
            (void)coord_schedule_clear(z); /* another zone had this number */
            *zone = z;
            dirty = true;
            return COORD_ZONES_OK;
        }
    }
    return COORD_ZONES_FULL;
}

enum coord_zones_rc coord_zones_rename(uint8_t zone, const char *name) {
    if (zone_model_room(zone) == NULL) {
        return COORD_ZONES_NO_ZONE;
    }
    if (!name_good(name)) {
        return COORD_ZONES_NAME;
    }
    (void)zone_model_room_add(zone, name);
    dirty = true;
    return COORD_ZONES_OK;
}

enum coord_zones_rc coord_zones_delete(uint8_t zone) {
    if (zone_model_room(zone) == NULL) {
        return COORD_ZONES_NO_ZONE;
    }
    if (members(zone) != 0) {
        return COORD_ZONES_HAS_DEVICES;
    }
    zone_model_room_remove(zone);
    zone_feed_block_drop(zone);
    (void)coord_schedule_clear(zone);
    dirty = true;
    return COORD_ZONES_OK;
}

enum coord_zones_rc coord_zones_assign(uint8_t dev, uint8_t zone) {
    uint8_t iid[8];
    if (zone_model_room(zone) == NULL) {
        return COORD_ZONES_NO_ZONE;
    }
    if (!live(dev, iid)) {
        return COORD_ZONES_NO_DEVICE;
    }
    const struct zone_device *d   = zone_model_device(dev);
    const uint8_t             was = d->zone;
    enum coord_zones_rc       rc  = editable(zone, was, dev);
    if (rc != COORD_ZONES_OK) {
        return rc;
    }
    if (was == zone) {
        return COORD_ZONES_OK;
    }
    if (members(zone) >= COORD_ZONE_MEMBERS_MAX) {
        return COORD_ZONES_FULL;
    }
    if (!local_learn_home_get(NULL)) {
        /* A network that never had a server: any number other than 0. */
        char     t[12];
        uint32_t r;
        port_random((uint8_t *)&r, sizeof r);
        snprintf(t, sizeof t, "%lu", (unsigned long)(1u + r % 9999999u));
        local_learn_home(t);
    }
    zone_model_device_set(dev, zone, (enum zone_kind)d->kind);
    if (was != 0) {
        edited(was);
    }
    edited(zone);
    return COORD_ZONES_OK;
}

enum coord_zones_rc coord_zones_measuring(uint8_t zone, uint8_t dev) {
    enum coord_zones_rc     rc = editable(zone, 0, dev);
    const struct zone_room *r  = zone_model_room(zone);
    if (r == NULL) {
        return COORD_ZONES_NO_ZONE;
    }
    if (!in_zone(dev, zone)) {
        return COORD_ZONES_NOT_IN_ZONE;
    }
    if (rc != COORD_ZONES_OK) {
        return rc;
    }
    if (r->measuring != dev) {
        (void)zone_model_set_measuring(zone, dev);
        edited(zone);
    }
    return COORD_ZONES_OK;
}

enum coord_zones_rc coord_zones_offset(uint8_t dev, int16_t c100) {
    uint8_t iid[8];
    int16_t was = 0;
    if (!live(dev, iid)) {
        return COORD_ZONES_NO_DEVICE;
    }
    if (c100 < -OFFSET_MAX || c100 > OFFSET_MAX) {
        return COORD_ZONES_OFFSET;
    }
    const bool same = local_learn_offset(dev, &was) && was == c100;
    local_learn_offset_set(dev, c100);
    if (!same && (ours & bit(dev))) {
        due |= bit(dev);
        told[dev] = 0;
    }
    return COORD_ZONES_OK;
}

uint64_t coord_zones_due(void) {
    return due;
}

/* --- Kept over a restart ---------------------------------------------------------- */
static uint8_t record[COORD_ZONES_SAVE_MAX];

static void save(uint32_t now_ms) {
    size_t n    = 0;
    record[n++] = COORD_ZONES_SAVE_VERSION;
    for (unsigned i = 0; i < 8u; i++) {
        record[n++] = (uint8_t)(ours >> (8u * i));
    }
    for (size_t i = 0; i < ZONE_ROOMS_MAX; i++) {
        const struct zone_room *r = zone_model_slot(i);
        if (!r->used) {
            continue;
        }
        size_t nl   = strlen(r->name);
        record[n++] = r->zone;
        record[n++] = r->measuring;
        record[n++] = (uint8_t)nl;
        memcpy(record + n, r->name, nl);
        n += nl;
    }
    local_keep_now(now_ms); /* the devices' zones: one without the other is wrong */
    (void)local_kvs_set(LOCAL_KEEP_DOMAIN, COORD_ZONES_KEY, record, n, now_ms);
}

void coord_zones_boot(void) {
    size_t len   = 0;
    bool   found = false;
    ours = due = served = fresh = 0;
    memset(told, 0, sizeof told);
    tell_timed = dirty = false;
    tell_next          = 0;
    source_seen        = false;
    if (!local_kvs_get(LOCAL_KEEP_DOMAIN, COORD_ZONES_KEY, record, sizeof record, &len, &found)
        || !found || len < 9u || len > sizeof record || record[0] != COORD_ZONES_SAVE_VERSION) {
        return;
    }
    for (size_t at = 9u; at < len; at += 3u + record[at + 2u]) { /* whole, or nothing of it */
        if (len - at < 3u || record[at] == 0 || record[at] > ZONE_NUM_MAX || record[at + 2u] == 0
            || record[at + 2u] >= ZONE_NAME_MAX || record[at + 2u] > len - at - 3u) {
            return;
        }
    }
    for (unsigned i = 0; i < 8u; i++) {
        ours |= (uint64_t)record[1u + i] << (8u * i);
    }
    for (size_t at = 9u; at < len; at += 3u + record[at + 2u]) {
        char    name[ZONE_NAME_MAX] = {0};
        uint8_t dev                 = record[at + 1u];
        memcpy(name, record + at + 3u, record[at + 2u]);
        if (zone_model_room_add(record[at], name) == NULL) {
            continue;
        }
        if (dev < ZONE_DEVICES_MAX && zone_model_device(dev)->zone == record[at]) {
            (void)zone_model_set_measuring(record[at], dev);
        }
    }
    zone_feed_placed(ours);
}

/* --- Telling the devices ---------------------------------------------------------- */
/* A PUT d/config makes a device of any kind read its documents again
 * (PROTOCOL.md:1748-1760). To a valve it carries the whole new document and
 * its ETag, as the cloud's; a wall thermostat and a wireless sensor take one
 * only as the answer to their own read, so theirs is empty. The answer is
 * of no use: what counts is the read. */
static bool tell(uint8_t dev) {
    static const uint8_t port[2] = {0xFF, 0xFF}, cf = 42;
    uint8_t              iid[8], b[112], body[72], etag[ETAG_LEN], rnd[6];
    size_t               n = 0;
    struct coap_writer   w;
    const bool           valve = zone_model_device(dev)->kind == ZONE_KIND_VALVE;
    if (!live(dev, iid) || !offset_known(dev)) {
        return false;
    }
    if (valve) {
        if (document(dev, DOC_DEVICE, etag, 0, body, sizeof body, &n) != n
            || !tlv_put(body, sizeof body, &n, 0x015A, etag, ETAG_LEN)) {
            return false;
        }
    }
    port_random(rnd, sizeof rnd);
    coap_begin(&w, b, sizeof b, COAP_CON, COAP_PUT, (uint16_t)(rnd[4] << 8 | rnd[5]), rnd, 4);
    coap_option(&w, 7u, port, sizeof port);
    coap_option(&w, COAP_OPT_URI_PATH, "d", 1);
    coap_option(&w, COAP_OPT_URI_PATH, "config", 6);
    if (valve) {
        coap_option(&w, 12u, &cf, 1);
        coap_payload(&w, body, n);
    }
    return !w.overflow && port_send(iid, b, w.len);
}

/* A device that left the network: its zone needs another owner, and the
 * others' documents no longer name it. */
static void look_for_gone(void) {
    for (uint8_t i = 0; i < ZONE_DEVICES_MAX; i++) {
        uint8_t iid[8];
        if (!(ours & bit(i))
            || (live(i, iid) && (zone_model_device(i)->zone != 0 || i == source_dev()))) {
            continue;
        }
        uint8_t zone = zone_model_device(i)->zone;
        ours &= ~bit(i);
        due &= ~bit(i);
        served &= ~bit(i);
        fresh &= ~bit(i);
        zone_feed_placed(ours);
        dirty = true;
        for (size_t k = 0; k < ZONE_ROOMS_MAX; k++) { /* its slot may be another's already */
            const struct zone_room *r = zone_model_slot(k);
            if (r->used && (r->zone == zone || r->measuring == i)) {
                edited(r->zone);
            }
        }
    }
}

/* Another thermostat drives the boiler, or none does any more: the zones'
 * documents name it. */
static void look_for_source(void) {
    const uint8_t source = source_dev();
    if (source_seen && source != source_was) {
        for (size_t k = 0; k < ZONE_ROOMS_MAX; k++) {
            const struct zone_room *r   = zone_model_slot(k);
            bool                    any = false;
            for (uint8_t i = 0; r->used && i < ZONE_DEVICES_MAX; i++) {
                any = any || ((ours & bit(i)) && in_zone(i, r->zone));
            }
            if (any) {
                edited(r->zone);
            }
        }
    }
    source_was  = source;
    source_seen = true;
}

void coord_zones_poll(uint32_t now_ms) {
    look_for_gone();
    look_for_source();
    if (dirty) {
        dirty = false;
        save(now_ms);
    }
    if (due == 0 || (tell_timed && now_ms - tell_ms < COORD_ZONES_TELL_MS)
        || network() != COORD_ZONES_OK) {
        return;
    }
    for (unsigned i = 0; i < ZONE_DEVICES_MAX; i++) {
        uint8_t dev = (uint8_t)((tell_next + i) % ZONE_DEVICES_MAX);
        if (!(due & bit(dev)) || told[dev] >= COORD_ZONES_TELL_MAX) {
            continue;
        }
        tell_timed = true;
        tell_ms    = now_ms;
        tell_next  = (uint8_t)((dev + 1u) % ZONE_DEVICES_MAX);
        if (tell(dev)) {
            told[dev]++;
        }
        return;
    }
}
