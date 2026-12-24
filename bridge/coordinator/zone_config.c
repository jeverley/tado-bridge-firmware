/* Setting up zones with no server. See coordinator/zone_config.h. */
#include "coordinator/zone_config.h"

#include "coordinator/schedule.h"

#include "board_interface.h"
#include "core/core.h"
#include "messaging/exchange.h"
#include "model/device_slot.h"
#include "model/system.h"
#include "storage/kvs.h"
#include "storage/snapshot.h"

#include <stdio.h>
#include <string.h>

#define BLOCK_SZX 3u /* 128 bytes, as the cloud's */
/* A wireless sensor's: 64. It asks for 128 each time, and counts in the size
 * it was served (PROTOCOL.md:2640-2662). */
#define SENSOR_SZX    2u
#define ETAG_LEN      8u
#define TAG_WATER_MAX 0x2040u /* of the circuit's document, 0.01 C */
#define VALVE_ID      0x0070u /* 015d of every valve; no other value works (PROTOCOL.md:626) */
#define ROLE_OWNER    0x0Du
#define ROLE_MEMBER   0x05u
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

_Static_assert(ZONE_CONFIG_SAVE_MAX <= KVS_VALUE_MAX, "the store takes it");
_Static_assert(ZONE_CONFIG_SAVE_HEAD == 1u + 8u + 8u + 8u + 2u + 1u + 1u + DEVICE_SLOT_ID_LEN + 1u,
               "zone_config.h");
_Static_assert(1184u + 420u + 60u + 751u + 51u + 4u + ZONE_CONFIG_SAVE_MAX <= KVS_ARENA,
               "beside all else it holds (storage/kvs.h)");
_Static_assert(BRIDGE_DEVICES_MAX == 64u && BRIDGE_ZONES_MAX <= 16u, "a bit per slot");

static uint64_t ours;   /* devices whose documents are this file's */
static uint16_t untold; /* zone slots whose devices are to be told, once they can be */
static uint16_t alone;  /* zone slots whose controller is none */
static uint8_t  slot_zone[BRIDGE_ZONES_MAX]; /* the zones these two are of */
static uint64_t due;                         /* devices that have not read the newest yet ... */
static uint64_t own_read;                    /* ... but for the documents that follow their own */
static uint32_t to_follow; /* and those the boiler's still has to read: zone slots, HOT_BIT */
#define HOT_BIT ((uint32_t)1 << BRIDGE_ZONES_MAX)
static uint64_t served; /* devices reading ours: a later block is ours too */
static uint64_t fresh;  /* told their zone, and it has not run yet: they need its state */
static uint8_t  told[BRIDGE_DEVICES_MAX];
static uint32_t tell_ms;
static bool     tell_timed, dirty;
static uint8_t  tell_next;

/* How the home is set up: the owner's, with first values from what was seen. */
enum hot_water { HOT_NOT_SET, HOT_NONE, HOT_BOILER };
#define ID_NOT_SET 0xFFu /* every byte; 0 for no device */
static struct {
    uint8_t  boiler[8]; /* the interface identifier of the device that drives it */
    uint16_t interface; /* 015d, 0 not known */
    uint8_t  water_c;   /* 0 not set */
    uint8_t  hot;       /* enum hot_water */
    uint8_t  control[DEVICE_SLOT_ID_LEN];
} home;
static uint8_t boiler_at, control_at; /* the slots they were last in */
static bool    due_unsaved;           /* one has read all, and the record does not say so */
static bool    boiler_owed;           /* a change it is to hear of once it is back */

static uint64_t bit(uint8_t dev) {
    return (uint64_t)1 << dev;
}

/* --- What the devices reported ----------------------------------------------------- */
static uint8_t leaving = BRIDGE_DEVICE_NONE; /* zone_config_removal_effects_get(): as if it had */

static bool live(uint8_t dev, uint8_t iid[8]) {
    return dev < BRIDGE_DEVICES_MAX && dev != leaving && device_slot_iid_get(dev, iid);
}

static bool in_zone(uint8_t dev, uint8_t zone) {
    uint8_t iid[8];
    return zone != 0 && dev < BRIDGE_DEVICES_MAX && bridge_device_get(dev)->zone == zone
           && live(dev, iid);
}

static bool is_kind(uint8_t dev, enum bridge_device_kind kind) {
    return dev < BRIDGE_DEVICES_MAX && bridge_device_get(dev)->kind == (uint8_t)kind;
}

/* A wall thermostat and a wireless receiver do the same job: they switch the boiler
 * when a zone calls for heat. */
static bool is_relay(uint8_t dev) {
    return is_kind(dev, BRIDGE_KIND_WALL) || is_kind(dev, BRIDGE_KIND_RECEIVER);
}

static bool all_are(const uint8_t *p, size_t n, uint8_t v) {
    size_t i = 0;
    while (i < n && p[i] == v) {
        i++;
    }
    return i == n;
}

static bool boiler_is_unset(void) {
    return all_are(home.boiler, sizeof home.boiler, ID_NOT_SET);
}

/* A device is set to drive the boiler, there or not. */
static bool has_boiler(void) {
    return !boiler_is_unset() && !all_are(home.boiler, sizeof home.boiler, 0)
           && (leaving == BRIDGE_DEVICE_NONE || leaving != boiler_at);
}

/* The device that drives the boiler, or BRIDGE_DEVICE_NONE: none is set, or it is
 * not in the network now. */
static uint8_t source_dev(void) {
    uint8_t iid[8];
    if (!has_boiler()) {
        return BRIDGE_DEVICE_NONE;
    }
    if (live(boiler_at, iid) && memcmp(iid, home.boiler, sizeof iid) == 0) {
        return boiler_at;
    }
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        if (live(i, iid) && memcmp(iid, home.boiler, sizeof iid) == 0) {
            return boiler_at = i;
        }
    }
    return BRIDGE_DEVICE_NONE;
}

static bool control_is_set(void) {
    return !all_are(home.control, sizeof home.control, ID_NOT_SET)
           && !all_are(home.control, sizeof home.control, 0);
}

/* The device to control the hot water from, or BRIDGE_DEVICE_NONE. */
static uint8_t control_dev(void) {
    uint8_t iid[8], id[DEVICE_SLOT_ID_LEN];
    for (uint8_t i = 0; control_is_set() && i < BRIDGE_DEVICES_MAX; i++) {
        device_slot_id_get(i, id);
        if (live(i, iid) && memcmp(id, home.control, sizeof id) == 0) {
            return control_at = i;
        }
    }
    return BRIDGE_DEVICE_NONE;
}

/* Whether the slot's device is, or was before it left, the one of this id. Its slot
 * can be another's already, and then only the slot tells. */
static bool was_device(uint8_t dev, const uint8_t want[DEVICE_SLOT_ID_LEN], uint8_t at) {
    uint8_t id[DEVICE_SLOT_ID_LEN];
    device_slot_id_get(dev, id);
    return memcmp(id, want, sizeof id) == 0 || (at == dev && all_are(id, sizeof id, 0));
}

static bool is_boiler(uint8_t dev) {
    return has_boiler() && was_device(dev, home.boiler + 8u - DEVICE_SLOT_ID_LEN, boiler_at);
}

static bool is_control(uint8_t dev) {
    return control_is_set() && was_device(dev, home.control, control_at);
}

/* Whether a device of this kind can turn out to drive the boiler. */
static bool may_be_boiler(uint8_t kind) {
    return kind == BRIDGE_KIND_WALL || kind == BRIDGE_KIND_RECEIVER || kind == BRIDGE_KIND_NONE;
}

/* The slot's zone goes, so what is held of it does. */
static void slot_clear(size_t slot) {
    const uint16_t keep = (uint16_t)~(1u << slot);
    alone &= keep;
    untold &= keep;
}

/* The model gives a zone that is new on the air the slot of one with no devices. */
static void slots_check(void) {
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        const struct bridge_zone *r    = bridge_zone_slot_get(i);
        const uint8_t             zone = r->used ? r->zone : 0;
        if (slot_zone[i] != zone) {
            slot_zone[i] = zone;
            dirty        = dirty || ((untold | alone) >> i & 1u);
            slot_clear(i);
        }
    }
}

/* The seen heat source is what drives the boiler: a zone that a server's document did not have
 * it heat has no controller. Not one set up here: that document is older. */
static void controllers_take(void) {
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        const struct bridge_zone *r = bridge_zone_slot_get(i);
        bool                      heated, there = false, here = false;
        for (uint8_t d = 0; r->used && d < BRIDGE_DEVICES_MAX; d++) {
            const bool in = in_zone(d, r->zone);
            there         = there || in;
            here          = here || (in && (ours & bit(d)));
        }
        if (there && !here && bridge_system_zone_heated_get(r->zone, &heated) && !heated) {
            alone |= (uint16_t)(1u << i);
            dirty = true;
        }
    }
}

/* Whether no other device could drive the boiler: else the owner is to say which does. */
static bool is_only_relay(uint8_t dev) {
    uint8_t iid[8];
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        if (i != dev && live(i, iid) && may_be_boiler(bridge_device_get(i)->kind)) {
            return false;
        }
    }
    return true;
}

/* What was seen gives a setting its first value. */
static void first_values_take(void) {
    uint8_t       iid[8], dev;
    uint16_t      id;
    const uint8_t seen = bridge_system_heat_source_get();
    if (boiler_is_unset() && live(seen, iid) && is_relay(seen) && is_only_relay(seen)) {
        memcpy(home.boiler, iid, sizeof home.boiler);
        dirty = true;
        slots_check();
        controllers_take();
    }
    const uint8_t source = source_dev();
    if (source == BRIDGE_DEVICE_NONE) {
        return;
    }
    if (home.interface == 0 && bridge_device_interface_get(source, &id)) {
        home.interface = id;
        dirty          = true;
    }
    if (home.hot == HOT_NOT_SET && bridge_system_hot_water_device_get(&dev)
        && (dev == BRIDGE_DEVICE_NONE || dev == source)) {
        home.hot = dev == source ? HOT_BOILER : HOT_NONE;
        dirty    = true;
    }
    dev = bridge_system_hot_water_control_get();
    if (all_are(home.control, sizeof home.control, ID_NOT_SET) && live(dev, iid)) {
        device_slot_id_get(dev, home.control);
        dirty = true;
    }
}

static size_t slot_of(uint8_t zone) {
    size_t i = 0;
    while (i < BRIDGE_ZONES_MAX
           && !(bridge_zone_slot_get(i)->used && bridge_zone_slot_get(i)->zone == zone)) {
        i++;
    }
    return i;
}

/* The device that drives the boiler is the zone's controller. */
static bool is_heated(uint8_t zone) {
    const size_t i = slot_of(zone);
    return i < BRIDGE_ZONES_MAX && has_boiler() && !(alone >> i & 1u);
}

static void choose(size_t slot, bool none) {
    const uint16_t b = (uint16_t)(1u << slot);
    alone            = (uint16_t)(none ? alone | b : alone & ~b);
    dirty            = true;
}

static bool drives_hot_water(uint8_t dev) {
    return home.hot == HOT_BOILER && dev == source_dev();
}

static unsigned members(uint8_t zone) {
    unsigned n = 0;
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        n += in_zone(i, zone);
    }
    return n;
}

static bool offset_known(uint8_t dev) {
    int16_t c100;
    return is_kind(dev, BRIDGE_KIND_RECEIVER)  /* it measures nothing */
           || is_kind(dev, BRIDGE_KIND_SENSOR) /* taken as 0: its readings do not tell it */
           || bridge_device_offset_get(dev, &c100);
}

/* The circuit's document as it was seen, with the owner's water temperature. */
static bool water_is_known(void) {
    const uint8_t *doc;
    size_t         n;
    return home.water_c != 0 || bridge_system_circuit_get(&doc, &n) != 0;
}

/* What is missing for the documents of the device that drives the boiler: a record for
 * each zone names its owner too. */
static uint8_t needs(void) {
    const uint8_t dev = source_dev();
    uint8_t       n   = 0;
    if (!has_boiler()) {
        return 0;
    }
    if (dev == BRIDGE_DEVICE_NONE) {
        return BRIDGE_BOILER_NEEDS_DEVICE;
    }
    n |= home.interface == 0 ? BRIDGE_BOILER_NEEDS_INTERFACE : 0u;
    n |= !water_is_known() ? BRIDGE_BOILER_NEEDS_WATER_MAX : 0u;
    n |= home.hot == HOT_NOT_SET ? BRIDGE_BOILER_NEEDS_HOT_WATER : 0u;
    n |= !system_home_get(NULL) || !offset_known(dev) ? BRIDGE_BOILER_NEEDS_REPORTS : 0u;
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        const struct bridge_zone *r = bridge_zone_slot_get(i);
        if (r->used && members(r->zone) != 0 && is_heated(r->zone)
            && !in_zone(r->measuring, r->zone)
            && (leaving == BRIDGE_DEVICE_NONE || r->measuring != leaving)) {
            n |= BRIDGE_BOILER_NEEDS_REPORTS;
        }
    }
    return n;
}

uint8_t zone_config_boiler_needs_get(void) {
    if (snapshot_is_checked()) {
        first_values_take();
    }
    return needs();
}

/* Whether documents can be made for this network (coordinator/zone_config.h). */
/* Before the devices are known an edit could not be kept whole (save()), and a
 * zone with devices would look empty. */
static enum zone_config_rc network(void) {
    if (!snapshot_is_checked()) {
        return ZONE_CONFIG_NO_NETWORK;
    }
    slots_check();
    first_values_take();
    bool relay = false;
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        uint8_t iid[8];
        if (live(i, iid)) {
            relay = relay || may_be_boiler(bridge_device_get(i)->kind);
        }
    }
    if (boiler_is_unset() && relay) {
        return ZONE_CONFIG_BOILER_NOT_SET;
    }
    /* Both soon tell themselves, and only while they have a server's documents. */
    const uint8_t source = source_dev();
    return source != BRIDGE_DEVICE_NONE
                   && (!offset_known(source)
                       || (!system_home_get(NULL) && !system_is_blank(source)))
               ? ZONE_CONFIG_NOT_LEARNED
               : ZONE_CONFIG_OK;
}

/* Whether the device can be told and answered: also one that has this bridge's documents
 * when a device came that could drive a boiler, and is not said to. */
static bool can_serve(uint8_t dev) {
    const enum zone_config_rc rc = network();
    return rc == ZONE_CONFIG_OK || (rc == ZONE_CONFIG_BOILER_NOT_SET && (ours & bit(dev)));
}

enum zone_config_rc zone_config_check(void) {
    return network();
}

/* The same, and that no device of the zones an edit touches would lose its
 * offset. */
static bool offsets_known(uint8_t zone, uint8_t other, uint8_t dev) {
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        if ((i == dev || in_zone(i, zone) || in_zone(i, other)) && !offset_known(i)) {
            return false;
        }
    }
    return true;
}

static enum zone_config_rc editable(uint8_t zone, uint8_t other, uint8_t dev) {
    const enum zone_config_rc rc     = network();
    const uint8_t             source = source_dev();
    if (rc != ZONE_CONFIG_OK) {
        return rc;
    }
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        uint8_t iid[8];
        if (live(i, iid) && bridge_device_get(i)->kind == BRIDGE_KIND_NONE
            && (i == dev || in_zone(i, zone) || in_zone(i, other))) {
            return ZONE_CONFIG_UNKNOWN_KIND;
        }
    }
    /* What a wall thermostat that only measures is to be sent was never seen. */
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        if (is_kind(i, BRIDGE_KIND_WALL) && i != source
            && (i == dev || in_zone(i, zone) || in_zone(i, other))) {
            return ZONE_CONFIG_WALL;
        }
    }
    return offsets_known(zone, other, dev) ? ZONE_CONFIG_OK : ZONE_CONFIG_NOT_LEARNED;
}

/* The zone's last call for heat may be this device's: it measures there, or nobody
 * else is left who does. */
static bool measures(uint8_t zone, uint8_t dev) {
    const struct bridge_zone *r = bridge_zone_get(zone);
    return r != NULL && in_zone(dev, zone)
           && (members(zone) == 1u || r->measuring == dev || !in_zone(r->measuring, zone));
}

/* What drives the boiler would follow the zone's measuring device no more, and could not
 * be told of the next one. */
static bool strands(uint8_t zone, uint8_t dev) {
    return is_heated(zone) && measures(zone, dev) && needs() != 0;
}

/* The device that measures the zone: the one that does now, else the first.
 * One must: no device takes it over by itself. */
static uint8_t elect(uint8_t zone) {
    const struct bridge_zone *r = bridge_zone_get(zone);
    if (r == NULL) {
        return BRIDGE_DEVICE_NONE;
    }
    if (in_zone(r->measuring, zone)) {
        return r->measuring;
    }
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        if (in_zone(i, zone)) {
            return i;
        }
    }
    return BRIDGE_DEVICE_NONE;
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

static void put_iid_uri(struct sink *s, uint16_t tag, const uint8_t d[8], const char *what) {
    char t[56];
    int  n = snprintf(t,
                      sizeof t,
                      "coap://[fe80:0:0:0:%x:%x:%x:%x]/z/%s",
                      (unsigned)(d[0] << 8 | d[1]),
                      (unsigned)(d[2] << 8 | d[3]),
                      (unsigned)(d[4] << 8 | d[5]),
                      (unsigned)(d[6] << 8 | d[7]),
                      what);
    put_tlv(s, tag, t, (size_t)n);
}

static void put_uri(struct sink *s, uint16_t tag, uint8_t dev, const char *what) {
    uint8_t d[8] = {0};
    (void)live(dev, d);
    put_iid_uri(s, tag, d, what);
}

static void put_record(struct sink *s, uint8_t role, uint8_t zone) {
    const uint8_t rec[2] = {role, zone};
    put_tlv(s, 0x015E, rec, sizeof rec);
}

/* The device that the hot water of dev is controlled from, or BRIDGE_DEVICE_NONE. */
static uint8_t hot_water_control(uint8_t dev) {
    return drives_hot_water(dev) ? control_dev() : BRIDGE_DEVICE_NONE;
}

/* A record for each zone that the thermostat that drives the boiler heats; the
 * hot water's is first, as the cloud's. */
static void put_source_records(struct sink *s, uint8_t dev) {
    if (drives_hot_water(dev)) {
        put_record(s, ROLE_OWNER, 0);
    }
    for (uint8_t z = 1; z <= BRIDGE_ZONE_NUMBER_MAX; z++) {
        const struct bridge_zone *r = bridge_zone_get(z);
        if (r != NULL && members(z) != 0 && is_heated(z)) {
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
    const struct bridge_device *d      = bridge_device_get(dev);
    const struct bridge_zone   *r      = bridge_zone_get(d->zone);
    const bool                  valve  = d->kind == BRIDGE_KIND_VALVE;
    const bool                  source = dev == source_dev();
    uint32_t                    number = 0;
    int16_t                     offset;
    (void)system_home_get(&number);
    put_u8(s, 0x0143, 0);
    if (d->kind != BRIDGE_KIND_RECEIVER) {
        put_u16(s, 0x0140, bridge_device_offset_get(dev, &offset) ? (uint16_t)offset : 0u);
    }
    if (valve || source) {
        put_u16(s, 0x015D, valve ? VALVE_ID : home.interface);
    }
    const uint8_t h[4] = {
        (uint8_t)(number >> 24), (uint8_t)(number >> 16), (uint8_t)(number >> 8), (uint8_t)number};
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

/* As it was seen, as not all its tags are known, with the owner's 2040 for its own. */
static void circuit_document(struct sink *s) {
    const uint8_t *doc;
    size_t         n;
    (void)bridge_system_circuit_get(&doc, &n);
    if (home.water_c == 0) {
        put(s, doc, n);
        return;
    }
    put_u16(s, TAG_WATER_MAX, (uint16_t)(home.water_c * 100u));
    for (size_t i = 0; i + 3u <= n && i + 3u + doc[i + 2] <= n; i += 3u + doc[i + 2]) {
        if ((doc[i] << 8 | doc[i + 1]) != TAG_WATER_MAX) {
            put(s, doc + i, 3u + (size_t)doc[i + 2]);
        }
    }
}

/* What else the ETag of the thermostat that drives the boiler stands for.
 * It reads the circuit's document, and follows another owner of a zone,
 * only after a new document of its own (emu.go flowETagInput(),
 * measureETagInput()). */
static void put_source_etag(struct sink *s, uint8_t dev) {
    const uint8_t c = system_circuit_number_get();
    put(s, &c, 1);
    circuit_document(s);
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        const struct bridge_zone *r = bridge_zone_slot_get(i);
        if (r->used && members(r->zone) != 0 && is_heated(r->zone)) {
            put(s, &r->zone, 1);
            put_uri(s, 0x6040, r->measuring, "p");
        }
    }
    const uint8_t control = hot_water_control(dev);
    if (control != BRIDGE_DEVICE_NONE) {
        put_uri(s, 0x8000, control, "s");
    }
}

/* One entry for each device of the zone, its owner first. */
static void put_members(struct sink *s, uint16_t tag, uint8_t zone, const char *what, bool valves) {
    uint8_t owner = bridge_zone_get(zone)->measuring;
    for (unsigned i = 0; i <= BRIDGE_DEVICES_MAX; i++) {
        uint8_t dev = i == 0 ? owner : (uint8_t)(i - 1u);
        if (!in_zone(dev, zone) || (i != 0 && dev == owner)
            || (valves && bridge_device_get(dev)->kind != BRIDGE_KIND_VALVE)) {
            continue;
        }
        put_uri(s, tag, dev, what);
    }
}

/* The zone's document. */
static void zone_document(struct sink *s, uint8_t zone) {
    const uint8_t owner  = bridge_zone_get(zone)->measuring;
    const bool    heated = is_heated(zone);
    put_u8(s, 0x6020, 1);
    put_u8(s, 0x63E0, 1);
    put_uri(s, 0x63A0, owner, "s");
    put_members(s, 0x8200, zone, "cpe", true);
    put_members(s, 0x8400, zone, "p", false);
    if (heated && !in_zone(source_dev(), zone)) {
        put_iid_uri(s, 0x8000, home.boiler, "s"); /* also while it is not in the network */
    }
    put_members(s, 0x8000, zone, "s", false);
    if (heated) {
        put_u8(s, 0x6060, system_circuit_number_get());
    }
    put_uri(s, 0x6040, owner, "p");
    put_u16(s, 0x6080, GAIN_P);
    put_u16(s, 0x60A0, GAIN_I);
    put_u16(s, 0x60C0, GAIN_D);
    put_u8(s, 0x60E0, 1);
    put_u16(s, 0x62C0, WINDOW_S);
    put_u16(s, 0x6380, REFRESH_S);
}

/* The hot water's, which dev switches (the cloud names it twice). With a second
 * device to control it from no document was captured: that one is named as the
 * member of a zone is, and keeps its own documents. */
static void hot_water_document(struct sink *s, uint8_t dev) {
    put_u8(s, 0x6020, 2);
    put_u8(s, 0x63E0, 1);
    put_uri(s, 0x63A0, dev, "s");
    put_uri(s, 0x8400, dev, "p");
    put_uri(s, 0x8400, dev, "p");
    put_uri(s, 0x8000, dev, "s");
    const uint8_t control = hot_water_control(dev);
    if (control != BRIDGE_DEVICE_NONE) {
        put_uri(s, 0x8400, control, "p");
        put_uri(s, 0x8000, control, "s");
    }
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
                put_source_etag(&s, dev);
            }
            for (unsigned i = 0; i < ETAG_LEN; i++) {
                etag[i] = (uint8_t)(s.hash >> (56u - 8u * i));
            }
            s = (struct sink){.from = from, .cap = cap, .out = out};
        }
        if (what == DOC_CIRCUIT) {
            circuit_document(&s);
        } else if (what == EXCHANGE_HOT_WATER) {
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

/* N in h/<home>/<z or c>/<N>/<what>, EXCHANGE_HOT_WATER for zone 0, or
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
    return n != 5u ? NO_ZONE : (uint8_t)(z == 0 ? EXCHANGE_HOT_WATER : z);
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

/* Whether the device has a record for the zone: its own, and for the
 * thermostat that drives the boiler every zone it heats. */
static bool has_zone(uint8_t dev, uint8_t z) {
    if (z == NO_ZONE) {
        return false;
    }
    if (z == EXCHANGE_HOT_WATER) {
        return drives_hot_water(dev);
    }
    return in_zone(dev, z)
           || (dev == source_dev() && bridge_zone_get(z) != NULL && members(z) != 0
               && is_heated(z));
}

static void due_add(uint8_t dev) {
    due |= bit(dev);
    own_read &= ~bit(dev);
    told[dev] = 0;
    dirty     = true;
}

/* The device has read one of its documents to the end, or holds the newest. It is done
 * once it has read its own and then the others that one names. */
static void read_done(uint8_t dev, uint8_t what) {
    const bool source = dev == source_dev();
    if (!(due & bit(dev))) {
        return;
    }
    if (what == DOC_DEVICE) {
        own_read |= bit(dev);
        if (source) {
            to_follow = drives_hot_water(dev) ? HOT_BIT : 0u;
            for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
                const struct bridge_zone *r = bridge_zone_slot_get(i);
                to_follow |= r->used && has_zone(dev, r->zone) ? (uint32_t)1 << i : 0u;
            }
        }
        return;
    }
    if (!(own_read & bit(dev))) {
        return;
    }
    if (source && what != DOC_CIRCUIT) {
        to_follow &= ~(what == EXCHANGE_HOT_WATER ? HOT_BIT : (uint32_t)1 << slot_of(what));
    }
    if (!source || to_follow == 0) {
        due &= ~bit(dev);
        told[dev]   = 0;
        due_unsaved = true;
    }
}

static bool
answer_document(uint8_t dev, uint8_t what, const struct coap_msg *m, uint8_t *out, size_t *len) {
    const uint8_t     *tag;
    size_t             tl  = 0;
    uint32_t           num = 0;
    bool               more;
    const bool         sensor = bridge_device_get(dev)->kind == BRIDGE_KIND_SENSOR;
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
               ZONE_CONFIG_ANSWER_MAX,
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
    if (same || !more) {
        read_done(dev, what);
    }
    *len = w.overflow ? 0u : w.len;
    return *len != 0;
}

bool zone_config_document_answer(uint8_t                dev,
                                 const struct coap_msg *m,
                                 uint8_t                out[ZONE_CONFIG_ANSWER_MAX],
                                 size_t                *len) {
    *len = 0;
    if (dev >= BRIDGE_DEVICES_MAX || m->type != COAP_CON) {
        return false;
    }
    const struct bridge_device *d      = bridge_device_get(dev);
    const uint8_t               source = source_dev();
    if (m->code == COAP_PUT) {
        const uint8_t own = d->zone != 0 ? d->zone : EXCHANGE_HOT_WATER;
        if (zone_path(m, "act") == own || zone_path(m, "overlay") == own) {
            fresh &= ~bit(dev); /* its zone runs */
        }
        return false;
    }
    if (m->code != COAP_GET || d->kind == BRIDGE_KIND_NONE) {
        return false;
    }
    if (dev == source) {
        /* Its boiler interface starts only once it has this one, whoever
         * its own document came from (PROTOCOL.md:639-645). */
        if (water_is_known() && number_path(m, 'c', "config") == system_circuit_number_get()) {
            return answer_document(dev, DOC_CIRCUIT, m, out, len);
        }
    }
    if ((d->zone == 0 && dev != source) || !system_home_get(NULL) || !can_serve(dev)
        || !offset_known(dev) || (dev == source ? needs() != 0 : is_relay(dev))) {
        return false;
    }
    const struct bridge_zone *r = bridge_zone_get(d->zone);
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
        uint8_t            b[EXCHANGE_BLOCK_MAX];
        size_t             n = exchange_state_get(z, b);
        struct coap_writer w;
        if (n == 0) {
            return false;
        }
        coap_begin(
            &w, out, ZONE_CONFIG_ANSWER_MAX, COAP_ACK, COAP_CONTENT, m->mid, m->token, m->tkl);
        coap_payload(&w, b, n);
        *len = w.overflow ? 0u : w.len;
        return *len != 0;
    }
    return false;
}

/* --- Commands --------------------------------------------------------------------- */
static bool name_good(const char *s) {
    size_t n = s ? strlen(s) : 0;
    if (n == 0 || n >= BRIDGE_ZONE_NAME_MAX) {
        return false;
    }
    for (; *s; s++) {
        if ((unsigned char)*s < 0x20u || *s == 0x7F) {
            return false;
        }
    }
    return true;
}

/* The exchange takes these devices' zones from here, not from their reports. Not while an
 * offset is still to be learned, as it is learned only from a device that is not placed. */
static void placed_tell(void) {
    uint64_t devs = ours;
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        devs &= offset_known(i) ? ~(uint64_t)0 : ~bit(i);
    }
    exchange_zones_read(devs);
}

/* What drives the boiler is to read again, once it can. */
static void boiler_edited(void) {
    const uint8_t source = source_dev();
    boiler_owed          = source == BRIDGE_DEVICE_NONE && has_boiler();
    dirty                = true;
    if (source != BRIDGE_DEVICE_NONE) {
        ours |= bit(source);
        due_add(source);
    }
    placed_tell();
}

/* The zone was edited: its owner is settled, and its devices' documents are
 * this file's from now on, as is that of the thermostat that drives the
 * boiler. */
static void edited(uint8_t zone) {
    (void)zone_measuring_set(zone, elect(zone));
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        if (in_zone(i, zone)) {
            ours |= bit(i);
            due_add(i);
        }
    }
    boiler_edited();
    dirty = true;
}

enum zone_config_rc zone_config_create(const char *name, uint8_t *zone) {
    if (!name_good(name)) {
        return ZONE_CONFIG_NAME;
    }
    enum zone_config_rc rc = network();
    if (rc != ZONE_CONFIG_OK) {
        return rc;
    }
    unsigned used = 0;
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        used += bridge_zone_slot_get(i)->used;
    }
    if (used == BRIDGE_ZONES_MAX) {
        return ZONE_CONFIG_FULL;
    }
    for (uint8_t z = 1; z <= BRIDGE_ZONE_NUMBER_MAX; z++) {
        if (bridge_zone_get(z) == NULL && exchange_state_create(z)) {
            if (zone_add(z, name) == NULL) {
                return ZONE_CONFIG_FULL;
            }
            slots_check();
            (void)schedule_clear(z); /* another zone had this number */
            *zone = z;
            dirty = true;
            return ZONE_CONFIG_OK;
        }
    }
    return ZONE_CONFIG_FULL;
}

enum zone_config_rc zone_config_name_set(uint8_t zone, const char *name) {
    if (!snapshot_is_checked()) {
        return ZONE_CONFIG_NO_NETWORK;
    }
    if (bridge_zone_get(zone) == NULL) {
        return ZONE_CONFIG_NO_ZONE;
    }
    if (!name_good(name)) {
        return ZONE_CONFIG_NAME;
    }
    (void)zone_add(zone, name);
    dirty = true;
    return ZONE_CONFIG_OK;
}

enum zone_config_rc zone_config_delete(uint8_t zone) {
    if (!snapshot_is_checked()) {
        return ZONE_CONFIG_NO_NETWORK;
    }
    if (bridge_zone_get(zone) == NULL) {
        return ZONE_CONFIG_NO_ZONE;
    }
    if (members(zone) != 0) {
        return ZONE_CONFIG_HAS_DEVICES;
    }
    slot_clear(slot_of(zone));
    zone_remove(zone);
    exchange_state_delete(zone);
    (void)schedule_clear(zone);
    dirty = true;
    return ZONE_CONFIG_OK;
}

enum zone_config_rc zone_config_device_set(uint8_t dev, uint8_t zone) {
    uint8_t iid[8];
    if (!snapshot_is_checked()) {
        return ZONE_CONFIG_NO_NETWORK;
    }
    if (bridge_zone_get(zone) == NULL) {
        return ZONE_CONFIG_NO_ZONE;
    }
    if (!live(dev, iid)) {
        return ZONE_CONFIG_NO_DEVICE;
    }
    const struct bridge_device *d   = bridge_device_get(dev);
    const uint8_t               was = d->zone;
    enum zone_config_rc         rc  = editable(zone, was, dev); /* first values too */
    if (d->kind == BRIDGE_KIND_RECEIVER || dev == control_dev()) {
        return ZONE_CONFIG_NOT_FOR_ZONE;
    }
    if (rc != ZONE_CONFIG_OK) {
        return rc;
    }
    if (was == zone) {
        return ZONE_CONFIG_OK;
    }
    if (members(zone) >= ZONE_CONFIG_MEMBERS_MAX) {
        return ZONE_CONFIG_FULL;
    }
    /* Nor may another be taken for the one that measures, while that is not heard. */
    if (strands(was, dev)
        || (is_heated(zone) && members(zone) != 0
            && !in_zone(bridge_zone_get(zone)->measuring, zone))) {
        return ZONE_CONFIG_BOILER_NOT_READY;
    }
    if (!system_home_get(NULL)) {
        /* A network that never had a server: any number other than 0. */
        char     t[12];
        uint32_t r;
        board_random_get((uint8_t *)&r, sizeof r);
        snprintf(t, sizeof t, "%lu", (unsigned long)(1u + r % 9999999u));
        system_home_read(t);
    }
    device_zone_set(dev, zone, (enum bridge_device_kind)d->kind);
    if (dev == source_dev()) {
        choose(slot_of(zone), false);
    }
    if (was != 0) {
        edited(was);
    }
    edited(zone);
    return ZONE_CONFIG_OK;
}

enum zone_config_rc zone_config_measuring_set(uint8_t zone, uint8_t dev) {
    enum zone_config_rc       rc = editable(zone, 0, dev);
    const struct bridge_zone *r  = bridge_zone_get(zone);
    if (rc == ZONE_CONFIG_NO_NETWORK) {
        return rc;
    }
    if (r == NULL) {
        return ZONE_CONFIG_NO_ZONE;
    }
    if (!in_zone(dev, zone)) {
        return ZONE_CONFIG_NOT_IN_ZONE;
    }
    if (rc != ZONE_CONFIG_OK) {
        return rc;
    }
    if (r->measuring != dev && strands(zone, r->measuring)) {
        return ZONE_CONFIG_BOILER_NOT_READY;
    }
    /* Also if it does already, but by a server's documents: they may not say so. */
    if (r->measuring != dev || !(ours & bit(dev))) {
        (void)zone_measuring_set(zone, dev);
        edited(zone);
    }
    return ZONE_CONFIG_OK;
}

enum zone_config_rc zone_config_measuring_effects_get(uint8_t zone, uint8_t *effects) {
    const struct bridge_zone *r = bridge_zone_get(zone);
    *effects                    = 0;
    if (!snapshot_is_checked()) {
        return ZONE_CONFIG_NO_NETWORK;
    }
    if (r == NULL) {
        return ZONE_CONFIG_NO_ZONE;
    }
    slots_check();
    first_values_take();
    if (is_heated(zone) && members(zone) != 0 && !in_zone(r->measuring, zone) && needs() != 0) {
        *effects = BRIDGE_EFFECT_HEAT_STAYS;
    }
    return ZONE_CONFIG_OK;
}

enum zone_config_rc zone_config_controller_get(uint8_t zone, uint8_t *dev) {
    const size_t slot = slot_of(zone);
    *dev              = BRIDGE_DEVICE_NONE;
    if (!snapshot_is_checked()) {
        return ZONE_CONFIG_NO_NETWORK;
    }
    if (slot == BRIDGE_ZONES_MAX) {
        return ZONE_CONFIG_NO_ZONE;
    }
    slots_check();
    first_values_take();
    return alone >> slot & 1u ? ZONE_CONFIG_OK : zone_config_boiler_get(dev);
}

enum zone_config_rc zone_config_controller_set(uint8_t zone, uint8_t dev) {
    uint8_t             now, iid[8];
    const size_t        slot = slot_of(zone);
    const bool          none = dev == BRIDGE_DEVICE_NONE;
    enum zone_config_rc rc   = zone_config_controller_get(zone, &now);
    if (rc != ZONE_CONFIG_OK && rc != ZONE_CONFIG_BOILER_NOT_READY) {
        return rc;
    }
    if (!none && !live(dev, iid)) {
        return ZONE_CONFIG_NO_DEVICE;
    }
    if ((!none && dev != source_dev()) || (none && in_zone(source_dev(), zone))) {
        return ZONE_CONFIG_CONTROLLER;
    }
    if (none == (alone >> slot & 1u)) {
        return ZONE_CONFIG_OK;
    }
    if (members(zone) == 0 || !has_boiler()) { /* no document says so yet */
        choose(slot, none);
        return ZONE_CONFIG_OK;
    }
    rc = editable(zone, 0, BRIDGE_DEVICE_NONE);
    if (rc != ZONE_CONFIG_OK) {
        return rc;
    }
    if (needs() != 0) {
        return ZONE_CONFIG_BOILER_NOT_READY;
    }
    choose(slot, none);
    edited(zone);
    return ZONE_CONFIG_OK;
}

/* --- The boiler and the hot water ------------------------------------------------- */
enum zone_config_rc zone_config_boiler_get(uint8_t *dev) {
    uint8_t iid[8];
    *dev = BRIDGE_DEVICE_NONE;
    if (!snapshot_is_checked()) {
        return ZONE_CONFIG_NO_NETWORK;
    }
    first_values_take();
    *dev = source_dev();
    if (has_boiler()) {
        return *dev != BRIDGE_DEVICE_NONE ? ZONE_CONFIG_OK : ZONE_CONFIG_BOILER_NOT_READY;
    }
    for (uint8_t i = 0; boiler_is_unset() && i < BRIDGE_DEVICES_MAX; i++) {
        if (live(i, iid) && may_be_boiler(bridge_device_get(i)->kind)) {
            return ZONE_CONFIG_BOILER_NOT_SET;
        }
    }
    return ZONE_CONFIG_OK;
}

/* Another device drives the boiler, or none does: the zones' documents name it. The
 * home's first is taken as what they name already, but for those made here. */
static void boiler_change(const uint8_t iid[8], bool first) {
    for (size_t k = 0; k < BRIDGE_ZONES_MAX; k++) {
        const struct bridge_zone *r    = bridge_zone_slot_get(k);
        bool                      tell = false;
        for (uint8_t i = 0; r->used && !(alone >> k & 1u) && i < BRIDGE_DEVICES_MAX; i++) {
            tell = tell || (in_zone(i, r->zone) && (!first || (ours & bit(i))));
        }
        untold |= (uint16_t)(tell ? 1u << k : 0u);
    }
    memcpy(home.boiler, iid, sizeof home.boiler);
    home.interface = 0;
    home.hot       = HOT_NOT_SET;
    memset(home.control, ID_NOT_SET, sizeof home.control);
    boiler_at = control_at = BRIDGE_DEVICE_NONE;
    boiler_owed            = !first;
    dirty                  = true;
}

enum zone_config_rc zone_config_boiler_set(uint8_t dev) {
    uint8_t                   iid[8] = {0}, now;
    const enum zone_config_rc rc     = zone_config_boiler_get(&now);
    if (rc == ZONE_CONFIG_NO_NETWORK) {
        return rc;
    }
    if (dev != BRIDGE_DEVICE_NONE) {
        if (!live(dev, iid)) {
            return ZONE_CONFIG_NO_DEVICE;
        }
        if (!is_relay(dev)) {
            return ZONE_CONFIG_INVALID;
        }
    }
    if (memcmp(iid, home.boiler, sizeof iid) == 0) {
        return ZONE_CONFIG_OK;
    }
    /* With this bridge's documents it goes on driving it, and none takes that back. */
    if (now != BRIDGE_DEVICE_NONE && (ours & bit(now))) {
        return ZONE_CONFIG_BOILER_IN_USE;
    }
    if (now != BRIDGE_DEVICE_NONE) {
        alone = 0; /* a first value too, from the document of the wrong one */
    }
    const bool first = boiler_is_unset();
    boiler_change(iid, first);
    if (first && dev != BRIDGE_DEVICE_NONE && dev == bridge_system_heat_source_get()) {
        slots_check();
        controllers_take();
    }
    system_hot_water_forget(); /* what was seen was of the one before */
    const size_t own =
        dev != BRIDGE_DEVICE_NONE ? slot_of(bridge_device_get(dev)->zone) : BRIDGE_ZONES_MAX;
    if (own < BRIDGE_ZONES_MAX) {
        choose(own, false); /* a thermostat's own zone has it */
    }
    first_values_take();
    return ZONE_CONFIG_OK;
}

enum zone_config_rc zone_config_boiler_effects_get(uint8_t dev, uint8_t *effects) {
    uint8_t                   iid[8] = {0}, other[8], now;
    const enum zone_config_rc rc     = zone_config_boiler_get(&now);
    const uint8_t             seen   = bridge_system_heat_source_get();
    *effects                         = 0;
    if (rc == ZONE_CONFIG_NO_NETWORK) {
        return rc;
    }
    if (dev != BRIDGE_DEVICE_NONE && !live(dev, iid)) {
        return ZONE_CONFIG_NO_DEVICE;
    }
    /* One with no documents drives nothing. */
    bool stays = has_boiler() && memcmp(iid, home.boiler, sizeof iid) != 0
                 && (now == BRIDGE_DEVICE_NONE || !system_is_blank(now) || (ours & bit(now)));
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        stays =
            stays
            || (i != dev && live(i, other) && !system_is_blank(i)
                && (i == seen
                    || (dev == BRIDGE_DEVICE_NONE && may_be_boiler(bridge_device_get(i)->kind))));
    }
    *effects = stays ? BRIDGE_EFFECT_HEAT_STAYS : 0u;
    return ZONE_CONFIG_OK;
}

/* The interfaces that drive a boiler (PROTOCOL.md, "The ids and what they select"). */
static bool is_interface(uint16_t id) {
    static const uint8_t ids[] = {1,  3,  4,  5,  6,   7,   9,   10,  11,  12,  20, 22,
                                  23, 24, 30, 31, 32,  40,  41,  42,  43,  44,  50, 60,
                                  61, 71, 80, 83, 100, 110, 111, 120, 121, 122, 123};
    return id < 256u && memchr(ids, (int)id, sizeof ids) != NULL;
}

enum zone_config_rc zone_config_interface_set(uint16_t id) {
    uint8_t                   dev;
    uint16_t                  seen;
    const enum zone_config_rc rc = zone_config_boiler_get(&dev);
    if (rc != ZONE_CONFIG_OK) {
        return rc;
    }
    if (dev == BRIDGE_DEVICE_NONE) {
        return ZONE_CONFIG_BOILER_NOT_SET;
    }
    if (!is_interface(id) && !(bridge_device_interface_get(dev, &seen) && seen == id)) {
        return ZONE_CONFIG_INVALID;
    }
    if (home.interface != id) {
        const bool first = home.interface == 0;
        home.interface   = id;
        dirty            = true;
        if (!first) { /* else what it has already */
            boiler_edited();
        }
    }
    return ZONE_CONFIG_OK;
}

bool zone_config_interface_get(uint16_t *id) {
    *id = has_boiler() ? home.interface : 0u;
    return *id != 0;
}

enum zone_config_rc zone_config_water_max_set(uint8_t c) {
    uint8_t now;
    if (!snapshot_is_checked()) {
        return ZONE_CONFIG_NO_NETWORK;
    }
    if (c < BRIDGE_WATER_MAX_C_MIN || c > BRIDGE_WATER_MAX_C_MAX) {
        return ZONE_CONFIG_INVALID;
    }
    if (!zone_config_water_max_get(&now) || now != c) {
        home.water_c = c;
        dirty        = true;
        first_values_take();
        boiler_edited();
    }
    return ZONE_CONFIG_OK;
}

bool zone_config_water_max_get(uint8_t *c) {
    const uint8_t *doc, *v;
    size_t         n, vl;
    *c = home.water_c;
    if (*c == 0 && bridge_system_circuit_get(&doc, &n) != 0
        && tlv_find(doc, n, TAG_WATER_MAX, &v, &vl) && vl == 2u) {
        const unsigned whole = (unsigned)(v[0] << 8 | v[1]) / 100u;
        *c                   = (uint8_t)(whole < 100u ? whole : 100u);
    }
    return *c != 0;
}

enum zone_config_rc zone_config_hot_water_set(uint8_t dev) {
    uint8_t                   boiler;
    const enum zone_config_rc rc   = zone_config_boiler_get(&boiler);
    const uint8_t             want = dev == BRIDGE_DEVICE_NONE ? HOT_NONE : HOT_BOILER;
    if (rc != ZONE_CONFIG_OK) {
        return rc;
    }
    if (dev != BRIDGE_DEVICE_NONE && dev != boiler) {
        return ZONE_CONFIG_INVALID;
    }
    if (boiler == BRIDGE_DEVICE_NONE || home.hot == want) {
        return ZONE_CONFIG_OK;
    }
    const bool first = home.hot == HOT_NOT_SET;
    if (want == HOT_NONE && !first && needs() != 0) {
        return ZONE_CONFIG_BOILER_NOT_READY; /* it would go on with it */
    }
    home.hot = want;
    dirty    = true;
    if (want == HOT_NONE) {
        exchange_hot_water_drop();
        system_hot_water_none();
    }
    if (!first) { /* else what it has already */
        boiler_edited();
    }
    return ZONE_CONFIG_OK;
}

bool zone_config_hot_water_get(uint8_t *dev) {
    if (snapshot_is_checked()) {
        first_values_take();
    }
    *dev = home.hot == HOT_BOILER ? source_dev() : BRIDGE_DEVICE_NONE;
    return !has_boiler() || home.hot != HOT_NOT_SET;
}

enum zone_config_rc zone_config_hot_water_control_set(uint8_t dev) {
    uint8_t iid[8], id[DEVICE_SLOT_ID_LEN] = {0}, boiler;
    if (zone_config_boiler_get(&boiler) == ZONE_CONFIG_NO_NETWORK) {
        return ZONE_CONFIG_NO_NETWORK;
    }
    if (dev != BRIDGE_DEVICE_NONE) {
        if (!live(dev, iid)) {
            return ZONE_CONFIG_NO_DEVICE;
        }
        if (home.hot != HOT_BOILER || dev == boiler || bridge_device_get(dev)->zone != 0
            || !(is_kind(dev, BRIDGE_KIND_SENSOR) || is_kind(dev, BRIDGE_KIND_WALL))) {
            return ZONE_CONFIG_INVALID;
        }
        device_slot_id_get(dev, id);
    }
    if (memcmp(id, home.control, sizeof id) != 0) {
        const bool named = control_is_set() || dev != BRIDGE_DEVICE_NONE;
        memcpy(home.control, id, sizeof id);
        control_at = dev;
        dirty      = true;
        if (named) {
            boiler_edited();
        }
    }
    return ZONE_CONFIG_OK;
}

uint8_t zone_config_hot_water_control_get(void) {
    if (snapshot_is_checked()) {
        first_values_take();
    }
    return has_boiler() ? control_dev() : BRIDGE_DEVICE_NONE;
}

enum zone_config_rc zone_config_offset_set(uint8_t dev, int16_t c100) {
    uint8_t iid[8];
    int16_t was = 0;
    if (!snapshot_is_checked()) {
        return ZONE_CONFIG_NO_NETWORK;
    }
    if (!live(dev, iid)) {
        return ZONE_CONFIG_NO_DEVICE;
    }
    if (is_kind(dev, BRIDGE_KIND_RECEIVER)) {
        return ZONE_CONFIG_NOT_FOR_ZONE; /* it measures nothing */
    }
    if (c100 < -OFFSET_MAX || c100 > OFFSET_MAX) {
        return ZONE_CONFIG_OFFSET;
    }
    const bool same = bridge_device_offset_get(dev, &was) && was == c100;
    system_offset_set(dev, c100);
    if (!same && (ours & bit(dev))) {
        due_add(dev);
    }
    return ZONE_CONFIG_OK;
}

uint64_t zone_config_due_get(void) {
    return due;
}

/* --- Kept over a restart ---------------------------------------------------------- */
static uint8_t record[ZONE_CONFIG_SAVE_MAX];

#define SAVE_HEAD ZONE_CONFIG_SAVE_HEAD
/* A zone's flags. */
#define SAVE_UNTOLD 0x01u
#define SAVE_ALONE  0x02u

static void save_bits(size_t *n, uint64_t v) {
    for (unsigned i = 0; i < 8u; i++) {
        record[(*n)++] = (uint8_t)(v >> (8u * i));
    }
}

static uint64_t saved_bits(size_t at) {
    uint64_t v = 0;
    for (unsigned i = 0; i < 8u; i++) {
        v |= (uint64_t)record[at + i] << (8u * i);
    }
    return v;
}

static void save(uint32_t now_ms) {
    due_unsaved = false;
    size_t n    = 0;
    record[n++] = ZONE_CONFIG_SAVE_VERSION;
    save_bits(&n, ours);
    save_bits(&n, due);
    memcpy(record + n, home.boiler, sizeof home.boiler);
    n += sizeof home.boiler;
    record[n++] = (uint8_t)home.interface;
    record[n++] = (uint8_t)(home.interface >> 8);
    record[n++] = home.water_c;
    record[n++] = home.hot;
    memcpy(record + n, home.control, sizeof home.control);
    n += sizeof home.control;
    record[n++] = boiler_owed;
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        const struct bridge_zone *r = bridge_zone_slot_get(i);
        if (!r->used) {
            continue;
        }
        size_t nl   = strlen(r->name);
        record[n++] = r->zone;
        record[n++] = r->measuring;
        record[n++] =
            (uint8_t)((untold >> i & 1u ? SAVE_UNTOLD : 0u) | (alone >> i & 1u ? SAVE_ALONE : 0u));
        record[n++] = (uint8_t)nl;
        memcpy(record + n, r->name, nl);
        n += nl;
    }
    snapshot_save(now_ms); /* the devices' zones: one without the other is wrong */
    (void)bridge_kvs_set(BRIDGE_KVS_DOMAIN_FRAMEWORK, ZONE_CONFIG_KEY, record, n, now_ms);
}

void zone_config_boot(void) {
    size_t len   = 0;
    bool   found = false;
    ours = due = served = fresh = own_read = 0;
    untold = alone = 0;
    to_follow      = 0;
    memset(&home, 0, sizeof home);
    memset(home.boiler, ID_NOT_SET, sizeof home.boiler);
    memset(home.control, ID_NOT_SET, sizeof home.control);
    boiler_at = control_at = BRIDGE_DEVICE_NONE;
    boiler_owed = due_unsaved = false;
    memset(slot_zone, 0, sizeof slot_zone);
    memset(told, 0, sizeof told);
    tell_timed = dirty = false;
    tell_next          = 0;
    if (!bridge_kvs_get(
            BRIDGE_KVS_DOMAIN_FRAMEWORK, ZONE_CONFIG_KEY, record, sizeof record, &len, &found)
        || !found || len < SAVE_HEAD || len > sizeof record || record[0] != ZONE_CONFIG_SAVE_VERSION
        || record[28] > HOT_BOILER || record[27] > BRIDGE_WATER_MAX_C_MAX || record[34] > 1u) {
        return;
    }
    for (size_t at = SAVE_HEAD; at < len;
         at += 4u + record[at + 3u]) { /* whole, or nothing of it */
        if (len - at < 4u || record[at] == 0 || record[at] > BRIDGE_ZONE_NUMBER_MAX
            || record[at + 2u] > (SAVE_UNTOLD | SAVE_ALONE) || record[at + 3u] == 0
            || record[at + 3u] >= BRIDGE_ZONE_NAME_MAX || record[at + 3u] > len - at - 4u) {
            return;
        }
    }
    ours = saved_bits(1);
    due  = saved_bits(9);
    memcpy(home.boiler, record + 17, sizeof home.boiler);
    home.interface = (uint16_t)(record[25] | record[26] << 8);
    home.water_c   = record[27];
    home.hot       = record[28];
    memcpy(home.control, record + 29, sizeof home.control);
    boiler_owed = record[34] != 0;
    for (size_t at = SAVE_HEAD; at < len; at += 4u + record[at + 3u]) {
        char          name[BRIDGE_ZONE_NAME_MAX] = {0};
        const uint8_t zone = record[at], dev = record[at + 1u], flags = record[at + 2u];
        memcpy(name, record + at + 4u, record[at + 3u]);
        if (zone_add(zone, name) == NULL) {
            continue;
        }
        if (dev < BRIDGE_DEVICES_MAX && bridge_device_get(dev)->zone == zone) {
            (void)zone_measuring_set(zone, dev);
        }
        const size_t   slot = slot_of(zone);
        const uint16_t b    = (uint16_t)(1u << slot);
        slot_zone[slot]     = zone;
        untold |= flags & SAVE_UNTOLD ? b : 0u;
        alone |= flags & SAVE_ALONE ? b : 0u;
    }
    placed_tell();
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
    const bool           valve = bridge_device_get(dev)->kind == BRIDGE_KIND_VALVE;
    if (!live(dev, iid) || !offset_known(dev)) {
        return false;
    }
    if (valve) {
        if (document(dev, DOC_DEVICE, etag, 0, body, sizeof body, &n) != n
            || !tlv_put(body, sizeof body, &n, 0x015A, etag, ETAG_LEN)) {
            return false;
        }
    }
    board_random_get(rnd, sizeof rnd);
    coap_begin(&w, b, sizeof b, COAP_CON, COAP_PUT, (uint16_t)(rnd[4] << 8 | rnd[5]), rnd, 4);
    coap_option(&w, 7u, port, sizeof port);
    coap_option(&w, COAP_OPT_URI_PATH, "d", 1);
    coap_option(&w, COAP_OPT_URI_PATH, "config", 6);
    if (valve) {
        coap_option(&w, 12u, &cf, 1);
        coap_payload(&w, body, n);
    }
    return !w.overflow && core_message_send(iid, 0, b, w.len);
}

/* A device that left the network: its zone needs another owner, and the
 * others' documents no longer name it. */
static void look_for_gone(void) {
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        uint8_t iid[8];
        if (!(ours & bit(i))
            || (live(i, iid) && (bridge_device_get(i)->zone != 0 || i == source_dev()))) {
            continue;
        }
        uint8_t zone = bridge_device_get(i)->zone;
        boiler_owed  = boiler_owed || is_boiler(i); /* it may not have read the newest */
        ours &= ~bit(i);
        due &= ~bit(i);
        own_read &= ~bit(i);
        served &= ~bit(i);
        fresh &= ~bit(i);
        dirty = true;
        for (size_t k = 0; k < BRIDGE_ZONES_MAX; k++) { /* its slot may be another's already */
            const struct bridge_zone *r = bridge_zone_slot_get(k);
            if (r->used && (r->zone == zone || r->measuring == i)) {
                untold |= (uint16_t)(1u << k);
            }
        }
    }
    /* Not made this bridge's before, as an offset is learned only from a device
     * that is not (messaging/exchange.c). */
    const bool can = untold != 0 && network() == ZONE_CONFIG_OK;
    for (size_t k = 0; untold != 0 && k < BRIDGE_ZONES_MAX; k++) {
        const struct bridge_zone *r = bridge_zone_slot_get(k);
        if (!(untold >> k & 1u)
            || (r->used && !(can && editable(r->zone, 0, BRIDGE_DEVICE_NONE) == ZONE_CONFIG_OK))) {
            continue;
        }
        untold &= (uint16_t)~(1u << k);
        dirty = true;
        if (r->used) {
            edited(r->zone);
        }
    }
}

/* Whether a boiler may be called for a zone that has not been set to none, by a device
 * other than this one: which drives it may not be set yet. */
static bool may_have_boiler(uint8_t but) {
    uint8_t iid[8];
    for (uint8_t i = 0; boiler_is_unset() && i < BRIDGE_DEVICES_MAX; i++) {
        if (i != but && live(i, iid) && may_be_boiler(bridge_device_get(i)->kind)) {
            return true;
        }
    }
    return has_boiler() && !is_boiler(but);
}

enum zone_config_rc zone_config_removal_effects_get(uint8_t dev, uint8_t *effects) {
    uint8_t iid[8], hot;
    *effects = 0;
    if (!snapshot_is_checked()) {
        return ZONE_CONFIG_NO_NETWORK;
    }
    if (!live(dev, iid)) {
        return ZONE_CONFIG_NO_DEVICE;
    }
    slots_check();
    first_values_take();
    const uint8_t zone = bridge_device_get(dev)->zone;
    const size_t  slot = slot_of(zone);
    /* One that drove it before another was set may do so still. */
    const bool boiler = is_boiler(dev) || bridge_system_heat_source_get() == dev
                        || (boiler_is_unset() && may_be_boiler(bridge_device_get(dev)->kind));
    const bool switches =
        drives_hot_water(dev)
        || (boiler_is_unset() && bridge_system_hot_water_device_get(&hot) && hot == dev);
    const bool heated = slot < BRIDGE_ZONES_MAX && !(alone >> slot & 1u) && may_have_boiler(dev);
    const bool calls  = heated && measures(zone, dev);
    const bool unseen = zone == 0 && !system_is_blank(dev) && !is_control(dev)
                        && !is_kind(dev, BRIDGE_KIND_RECEIVER) && may_have_boiler(dev);
    const bool names  = is_control(dev) && home.hot == HOT_BOILER;
    *effects =
        (uint8_t)((boiler ? BRIDGE_EFFECT_BOILER : 0u) | (switches ? BRIDGE_EFFECT_HOT_WATER : 0u)
                  | (boiler || unseen ? BRIDGE_EFFECT_HEAT_STAYS : 0u)
                  | (members(zone) == 1u ? BRIDGE_EFFECT_ZONE_EMPTY : 0u));
    leaving           = dev;
    const bool cannot = needs() != 0; /* what drives the boiler hears of it later */
    *effects |= names && cannot ? BRIDGE_EFFECT_TOLD_LATER : 0u;
    for (size_t k = 0; k < BRIDGE_ZONES_MAX; k++) {
        const struct bridge_zone *r    = bridge_zone_slot_get(k);
        const bool                here = k == slot;
        /* What drives the boiler hears of a zone that has nobody left too. */
        if (!r->used || !(here || (boiler && !(alone >> k & 1u)))
            || !(members(r->zone) != 0 || (here && heated))) {
            continue;
        }
        if (editable(r->zone, 0, BRIDGE_DEVICE_NONE) != ZONE_CONFIG_OK
            || (here && heated && cannot)) {
            *effects |= BRIDGE_EFFECT_TOLD_LATER;
            *effects |= here && calls ? BRIDGE_EFFECT_HEAT_STAYS : 0u;
        }
    }
    leaving = BRIDGE_DEVICE_NONE;
    return ZONE_CONFIG_OK;
}

void zone_config_device_drop(uint8_t dev, bool by_owner) {
    static const uint8_t none[8] = {0};
    const uint8_t        zone    = bridge_device_get(dev)->zone;
    slots_check();
    /* Also before its first value was taken: no other takes its place by itself. */
    if (by_owner
        && (is_boiler(dev) || (boiler_is_unset() && bridge_system_heat_source_get() == dev))) {
        boiler_change(none, false);
    } else if (by_owner && is_control(dev)) {
        memset(home.control, 0, sizeof home.control);
        control_at = BRIDGE_DEVICE_NONE;
        dirty      = true;
        boiler_edited(); /* its documents named it */
    }
    for (size_t k = 0; k < BRIDGE_ZONES_MAX; k++) {
        const struct bridge_zone *r = bridge_zone_slot_get(k);
        if (!r->used || r->zone != zone) {
            continue;
        }
        if (by_owner && r->measuring == dev) {
            (void)zone_measuring_set(r->zone, elect(r->zone));
        }
        /* Not at once, though its own documents may be this bridge's: those of
         * the thermostat that drives the boiler can be so alone in its zone. */
        if (by_owner || (ours & bit(dev))) {
            untold |= (uint16_t)(1u << k);
            dirty = true;
        }
    }
}

/* What drives the boiler is back in the network, or came to it: it is to have this
 * bridge's documents once any device of the home has. */
static void look_for_source(void) {
    const uint8_t source = source_dev();
    if (source != BRIDGE_DEVICE_NONE && !(ours & bit(source)) && (ours != 0 || boiler_owed)) {
        boiler_edited();
    }
}

void zone_config_poll(uint32_t now_ms) {
    if (snapshot_is_checked()) { /* with no network nobody is there, but nobody left */
        slots_check();
        first_values_take();
        look_for_gone();
        look_for_source();
        placed_tell();
        /* Another device that takes the slot of a lost one is not that one. */
        boiler_at  = source_dev();
        control_at = control_dev();
    }
    if (dirty) {
        dirty = false;
        save(now_ms);
    }
    if (due == 0 && due_unsaved) {
        save(now_ms);
    }
    if (due == 0 || (tell_timed && now_ms - tell_ms < ZONE_CONFIG_TELL_MS)) {
        return;
    }
    /* The thermostat that drives the boiler first: a zone it no longer heats must
     * not leave it with the zone's last call for heat. */
    const uint8_t source = source_dev();
    const bool    held   = needs() != 0; /* it keeps what it has */
    if (source != BRIDGE_DEVICE_NONE && !held && (due & bit(source)) && told[source] == 0) {
        tell_next = source;
    }
    for (unsigned i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        uint8_t dev = (uint8_t)((tell_next + i) % BRIDGE_DEVICES_MAX);
        if (!(due & bit(dev)) || told[dev] >= ZONE_CONFIG_TELL_MAX || (held && dev == source)
            || !can_serve(dev)) {
            continue;
        }
        tell_timed = true;
        tell_ms    = now_ms;
        tell_next  = (uint8_t)((dev + 1u) % BRIDGE_DEVICES_MAX);
        if (tell(dev)) {
            told[dev]++;
        }
        return;
    }
    if (due_unsaved) { /* nobody is left to tell: the others may stay silent for good */
        save(now_ms);
    }
}
