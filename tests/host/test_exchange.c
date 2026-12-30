/* Host test for bridge/messaging/exchange.c: the model fed from the relayed
 * traffic. The messages are built in the shapes freedo documents
 * (docs/PROTOCOL.md "Setpoint write path", "Zone read path", "Heat demand
 * chain"; tado/tlv.go:260-380, freedo 2f598cc). */
#include "coap.h"
#include "bridge_internal.h"
#include "board_interface.h"
#include "core/core.h"
#include "model/device_slot.h"
#include "storage/snapshot.h"
#include "storage/kvs.h"
#include "model/system.h"
#include "messaging/exchange.h"
#include "model/device.h"
#include "model/zone.h"
#include "bridge_manage.h"
#include "status_page.h"

#include "test.h"

static uint32_t uptime_s;
uint32_t        bridge_seconds_get(void) {
    return uptime_s;
}

#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* --- Ports ------------------------------------------------------------------------ */
/* Devices are fe80::021b:c5ff:fe00:00<slot>; slot 63 stands for a device
 * the list removed, 62 for none. */
int device_slot_find(const uint8_t iid[8]) {
    static const uint8_t pre[7] = {0x02, 0x1B, 0xC5, 0xFF, 0xFE, 0x00, 0x00};
    if (memcmp(iid, pre, 7) != 0 || iid[7] >= 62u) {
        return -1;
    }
    return iid[7];
}

/* The last offline schedule enable the exchange saw, and how many it saw. */
static struct {
    unsigned n;
    uint8_t  dev;
    bool     on;
} offline;
void device_slot_offline_set(uint8_t dev, bool on) {
    offline.n++;
    offline.dev = dev;
    offline.on  = on;
}

/* The device list's serials (bridge/model/device_slot.c): kept
 * here across fresh(), as the device list keeps them across a restart. */
static uint8_t port_serials[BRIDGE_DEVICES_MAX][8];
void           device_slot_serial_get(uint8_t dev, uint8_t packed[8]) {
    memcpy(packed, port_serials[dev < BRIDGE_DEVICES_MAX ? dev : 0], 8);
    if (dev >= BRIDGE_DEVICES_MAX) {
        memset(packed, 0, 8);
    }
}
void device_slot_serial_set(uint8_t dev, const uint8_t packed[8]) {
    if (dev < BRIDGE_DEVICES_MAX) {
        memcpy(port_serials[dev], packed, 8);
    }
}

static bool commands_go; /* else they only count as sent */
#ifndef COMMAND_IS_REAL  /* tests/host/test_manual.c */
bool        command_send(uint8_t zone, enum bridge_command what, int32_t value) {
    return !commands_go || exchange_command_send(zone, what, value, 0, 10);
}
bool bridge_command_ends_send(uint8_t             zone,
                              enum bridge_command what,
                              int32_t             value,
                              uint32_t            ends) {
    (void)ends;
    return bridge_command_send(zone, what, value);
}
uint32_t bridge_ms_get(void) {
    return bridge_seconds_get() * 1000u;
}
#endif

/* Slot 61's device was removed after the exchange heard it: no address to
 * send to. */
static uint64_t port_gone; /* other slots with no device */
static uint8_t  alt[BRIDGE_DEVICES_MAX]; /* not 0: another device is in the slot */
bool            device_slot_iid_get(uint8_t slot, uint8_t iid[8]) {
    static const uint8_t pre[7] = {0x02, 0x1B, 0xC5, 0xFF, 0xFE, 0x00, 0x00};
    if (slot >= 61u || (port_gone >> slot & 1u)) {
        return false;
    }
    memcpy(iid, pre, 7);
    iid[6] = alt[slot];
    iid[7] = slot;
    return true;
}

/* The key-value store (bridge/storage/kvs.h) for bridge/storage/snapshot.c:
 * a few entries, and a count of writes. */
#define KVS_MAX 8u
static struct {
    struct {
        bool    used;
        uint8_t domain, key;
        uint8_t b[KVS_VALUE_MAX];
        size_t  len;
    } e[KVS_MAX];
    unsigned sets;
} kvs;

static unsigned kvs_find(uint8_t domain, uint8_t key) {
    for (unsigned i = 0; i < KVS_MAX; i++) {
        if (kvs.e[i].used && kvs.e[i].domain == domain && kvs.e[i].key == key) {
            return i;
        }
    }
    return KVS_MAX;
}

bool bridge_kvs_get(uint8_t domain, uint8_t key, void *out, size_t max, size_t *len, bool *found) {
    unsigned i = kvs_find(domain, key);
    *found     = i < KVS_MAX;
    *len       = *found ? kvs.e[i].len : 0;
    if (*found) {
        memcpy(out, kvs.e[i].b, kvs.e[i].len < max ? kvs.e[i].len : max);
    }
    return true;
}

bool bridge_kvs_set(uint8_t domain, uint8_t key, const void *val, size_t len, uint32_t now_ms) {
    (void)now_ms;
    unsigned i = kvs_find(domain, key);
    for (unsigned k = 0; i == KVS_MAX && k < KVS_MAX; k++) {
        i = kvs.e[k].used ? KVS_MAX : k;
    }
    CHECK(i < KVS_MAX && len <= sizeof kvs.e[0].b);
    kvs.e[i].used   = true;
    kvs.e[i].domain = domain;
    kvs.e[i].key    = key;
    memcpy(kvs.e[i].b, val, len);
    kvs.e[i].len = len;
    kvs.sets++;
    return true;
}

bool kvs_is_same(uint8_t domain, uint8_t key, size_t len, size_t off, const void *val, size_t n) {
    const unsigned i = kvs_find(domain, key);
    return i < KVS_MAX && kvs.e[i].len == len && off + n <= len
           && memcmp(kvs.e[i].b + off, val, n) == 0;
}

bool kvs_is_saved(void) {
    return true;
}

static unsigned kvs_removes;
bool            bridge_kvs_remove(uint8_t domain, uint8_t key, uint32_t now_ms) {
    (void)now_ms;
    const unsigned i = kvs_find(domain, key);
    if (i < KVS_MAX) {
        kvs.e[i].used = false;
        kvs_removes++;
    }
    return true;
}

uint32_t bridge_kvs_writes_get(void) {
    return kvs.sets;
}

/* What the flash has: written halfway through the kvs_slow times that it is asked for in vain. */
static unsigned kvs_slow, kvs_asked, kvs_hurries;
static uint8_t  kvs_flash[sizeof kvs];
uint32_t        kvs_hurry(enum kvs_store s) {
    CHECK_EQ(s, KVS_FRAMEWORK);
    kvs_hurries++;
    kvs_asked = 0;
    return kvs.sets;
}
bool kvs_is_written(enum kvs_store s, uint32_t state) {
    CHECK(s == KVS_FRAMEWORK && state <= kvs.sets);
    kvs_asked++;
    if (kvs_asked > kvs_slow / 2u) {
        memcpy(kvs_flash, &kvs, sizeof kvs);
    }
    return kvs_asked > kvs_slow;
}

/* What the bridge says of itself (bridge/core/manage.c). */
static uint32_t info_up_s = 183960u;
static bool     info_takes_updates;
void            bridge_info_get(struct bridge_info *out) {
    *out = (struct bridge_info){
        .build = "abc1234", .server = "beside its own server", .up_s = info_up_s, .takes_updates = info_takes_updates};
}

/* The ids of the slots' devices (bridge/model/device_slot.c). */
static uint8_t  slot_ids[BRIDGE_DEVICES_MAX][DEVICE_SLOT_ID_LEN];
static uint64_t slots_cleared;
static bool     list_is_ready = true;
void            device_slot_id_get(uint8_t dev, uint8_t id[DEVICE_SLOT_ID_LEN]) {
    memcpy(id, slot_ids[dev], DEVICE_SLOT_ID_LEN);
}
bool board_device_remove(const uint8_t iid[8]) {
    (void)iid;
    return true;
}
void device_slot_watch(uint8_t dev) {
    (void)dev;
}
void device_slot_clear(uint8_t dev) {
    slots_cleared |= (uint64_t)1 << dev;
    device_clear(dev);
    system_device_clear(dev);
}
bool board_devices_is_ready(void) {
    return list_is_ready;
}
static bool network_is_active = true;
bool        board_network_is_active(void) {
    return network_is_active;
}
/* As bridge_network.c does. */
static void check_devices(void) {
    const uint64_t other = snapshot_devices_check();
    for (uint8_t i = 0; i < BRIDGE_DEVICES_MAX; i++) {
        if (other >> i & 1u) {
            device_slot_clear(i);
        }
    }
}

/* What the exchange sent, the last of it kept. */
static struct {
    unsigned n;
    bool     refuse;
    uint8_t  iid[8];
    uint8_t  b[128];
    size_t   len;
} sent;

bool core_message_send(const uint8_t iid[8], uint16_t udp_port, const uint8_t *coap, size_t len) {
    CHECK_EQ(udp_port, 0); /* the framework's own go to the usual port */
    if (sent.refuse) {
        return false;
    }
    CHECK(len <= sizeof sent.b);
    sent.n++;
    memcpy(sent.iid, iid, 8);
    memcpy(sent.b, coap, len);
    sent.len = len;
    return true;
}

static uint8_t rnd_next;
void           board_random_get(uint8_t *out, size_t n) {
    for (size_t i = 0; i < n; i++) {
        out[i] = (uint8_t)(0xA0u + rnd_next++);
    }
}

static void addr(uint8_t a[16], uint8_t slot) {
    static const uint8_t ll[16] = {
        0xFE, 0x80, 0, 0, 0, 0, 0, 0, 0x02, 0x1B, 0xC5, 0xFF, 0xFE, 0x00, 0x00, 0x00};
    memcpy(a, ll, 16);
    a[15] = slot;
}

/* --- Messages --------------------------------------------------------------------- */
struct msg {
    uint8_t b[256];
    size_t  len;
    uint8_t tlv[96];
    size_t  tl;
    uint8_t block_opt, block; /* a Block1 or Block2 option of one byte, if not 0 */
};

static void opt(struct msg *m, uint8_t num, uint8_t v) {
    m->block_opt = num;
    m->block     = v;
}

static void tlv(struct msg *m, uint16_t tag, uint32_t v, size_t n) {
    uint8_t b[4];
    for (size_t i = 0; i < n; i++) {
        b[i] = (uint8_t)(v >> (8u * (n - 1u - i)));
    }
    CHECK(tlv_put(m->tlv, sizeof m->tlv, &m->tl, tag, b, n));
}

/* A CON request with Uri-Path segments from "a/b/c", an optional query,
 * the TLVs gathered so far as its payload. */
static void request(struct msg    *m,
                    uint8_t        code,
                    const char    *path,
                    const char    *query,
                    const uint8_t *token,
                    size_t         tkl) {
    struct coap_writer w;
    coap_begin(&w, m->b, sizeof m->b, 0, code, 0x1234, token ? token : (const uint8_t *)"", tkl);
    if (m->block_opt == 4u) { /* an ETag comes before the path */
        coap_option(&w, 4, &m->block, 1);
    }
    char p[64];
    snprintf(p, sizeof p, "%s", path);
    for (char *s = strtok(p, "/"); s; s = strtok(NULL, "/")) {
        coap_option(&w, 11, s, strlen(s));
    }
    coap_option(&w, 12, (const uint8_t[]){42}, 1);
    if (query) {
        coap_option(&w, 15, query, strlen(query));
    }
    if (m->block_opt > 4u) {
        coap_option(&w, m->block_opt, &m->block, 1);
    }
    if (m->tl) {
        coap_payload(&w, m->tlv, m->tl);
    }
    CHECK(!w.overflow);
    m->len = w.len;
}

/* A piggybacked 2.05 with the TLVs. */
static void answer(struct msg *m, const uint8_t *token, size_t tkl) {
    struct coap_writer w;
    coap_begin(&w, m->b, sizeof m->b, 2, 0x45, 0x1234, token ? token : (const uint8_t *)"", tkl);
    if (m->block_opt) {
        coap_option(&w, m->block_opt, &m->block, 1);
    }
    coap_payload(&w, m->tlv, m->tl);
    m->len = w.len;
}

static void up(uint8_t slot, struct msg *m, uint32_t t) {
    uint8_t a[16];
    addr(a, slot);
    exchange_uplink_receive(a, m->b, m->len, t);
    memset(m, 0, sizeof *m);
}

static void down(uint8_t slot, struct msg *m) {
    uint8_t a[16];
    addr(a, slot);
    exchange_downlink_receive(a, m->b, m->len);
    memset(m, 0, sizeof *m);
}

static void fresh(void) {
    zone_reset();
    device_reset();
    exchange_reset();
    system_reset();
    memset(&sent, 0, sizeof sent);
    rnd_next = 0;
}

/* --- Tests ------------------------------------------------------------------------ */
static void test_reports(void) {
    fresh();
    struct msg m = {0};
    /* d/<serial>/sen: kind from the serial; temperature, humidity,
     * battery. Not shown until its zone is known. */
    tlv(&m, 0x012D, 2153, 2);
    tlv(&m, 0x0135, 584, 2);
    tlv(&m, 0x0162, 2600, 2);
    request(&m, 0x03, "d/VA1234567890/sen", NULL, NULL, 0);
    up(3, &m, 100);
    const struct bridge_device *d = bridge_device_get(3);
    CHECK_EQ(d->kind, BRIDGE_KIND_VALVE);
    CHECK_EQ(d->temp_c100, 2153);
    CHECK_EQ(d->humidity_p100, 5840);
    CHECK_EQ(bridge_device_battery_get(3), 50);
    /* The exchange's poll ends the battery's period: its peak becomes the last
     * period's, and the level stays. */
    CHECK(d->battery[0] == 2600u / DEVICE_BATTERY_UNIT_MV && d->battery[1] == 0);
    exchange_poll(100u + DEVICE_BATTERY_PERIOD_S, false);
    CHECK(d->battery[0] == 0 && d->battery[1] == 2600u / DEVICE_BATTERY_UNIT_MV);
    CHECK_EQ(bridge_device_battery_get(3), 50);
    CHECK(!bridge_device_is_shown(3));
    /* ... and the serial it names itself by. */
    char sn[BRIDGE_SERIAL_MAX];
    CHECK(bridge_device_serial_get(3, sn, sizeof sn) && strcmp(sn, "VA1234567890") == 0);
    /* h/<home>/z/<N>/act: its zone, its zone made, the device the zone's
     * owner and so its measuring device, the zone's demand and its own
     * temperature (4060). */
    tlv(&m, 0x40A0, 37, 1);
    tlv(&m, 0x4060, 2140, 2);
    request(&m, 0x03, "h/123456/z/4/act", NULL, NULL, 0);
    up(3, &m, 101);
    CHECK(bridge_device_is_shown(3));
    CHECK_EQ(d->zone, 4);
    const struct bridge_zone *r = bridge_zone_get(4);
    CHECK(r && strcmp(r->name, "Zone 4") == 0);
    CHECK_EQ(r->measuring, 3);
    CHECK(d->demand == 37 && r->demand == 37 && r->heating);
    CHECK(r->zone_temp_c100 == 2140 && (r->flags & BRIDGE_ZONE_HAS_ZONE_TEMP));
    /* The measuring device's own reading comes first. */
    CHECK_EQ(r->temp_c100, 2153);
    CHECK_EQ(bridge_zone_temp_source_get(4), BRIDGE_TEMP_FROM_MEASURING);
    CHECK_EQ(r->humidity_p100, 5840);
    tlv(&m, 0x40A0, 0, 1);
    request(&m, 0x03, "h/123456/z/4/act", NULL, NULL, 0);
    up(3, &m, 102);
    CHECK(r->demand == 0 && !r->heating);
    /* A demand over 100 % is taken as 100. */
    tlv(&m, 0x40A0, 180, 1);
    request(&m, 0x03, "h/123456/z/4/act", NULL, NULL, 0);
    up(3, &m, 102);
    CHECK(d->demand == 100 && r->demand == 100);
    tlv(&m, 0x40A0, 0, 1);
    request(&m, 0x03, "h/123456/z/4/act", NULL, NULL, 0);
    up(3, &m, 102);
    /* A delta report: only what changed. */
    tlv(&m, 0x012D, 2160, 2);
    request(&m, 0x03, "d/VA1234567890/sen", NULL, NULL, 0);
    up(3, &m, 103);
    CHECK(d->temp_c100 == 2160 && d->humidity_p100 == 5840);
    /* A negative temperature. */
    tlv(&m, 0x012D, (uint16_t)-150, 2);
    request(&m, 0x03, "d/VA1234567890/sen", NULL, NULL, 0);
    up(3, &m, 104);
    CHECK_EQ(d->temp_c100, -150);
    /* d/<serial>/err: the fault word. */
    tlv(&m, 0x01A3, 13u << 11, 4);
    request(&m, 0x03, "d/VA1234567890/err", NULL, NULL, 0);
    up(3, &m, 105);
    CHECK(d->flags & BRIDGE_DEVICE_LOW);
    /* The other kinds. */
    request(&m, 0x03, "d/RU0123456789/sen", NULL, NULL, 0);
    up(5, &m, 106);
    CHECK_EQ(bridge_device_get(5)->kind, BRIDGE_KIND_WALL);
    request(&m, 0x03, "d/SU0123456789A/sen", NULL, NULL, 0);
    up(6, &m, 106);
    CHECK_EQ(bridge_device_get(6)->kind, BRIDGE_KIND_SENSOR);
    /* Not a serial of a known kind, or not one: nothing. */
    tlv(&m, 0x012D, 1000, 2);
    request(&m, 0x03, "d/IB0123456789/sen", NULL, NULL, 0);
    up(7, &m, 107);
    tlv(&m, 0x012D, 1000, 2);
    request(&m, 0x03, "d/VA12/sen", NULL, NULL, 0);
    up(7, &m, 107);
    tlv(&m, 0x012D, 1000, 2);
    request(&m, 0x03, "d/va1234567890/sen", NULL, NULL, 0);
    up(7, &m, 107);
    CHECK(bridge_device_get(7)->kind == BRIDGE_KIND_NONE && bridge_device_get(7)->temp_c100 == 0);
    /* A device without a slot, or removed: nothing. */
    tlv(&m, 0x012D, 1000, 2);
    request(&m, 0x03, "d/VA1234567899/sen", NULL, NULL, 0);
    up(63, &m, 108);
    CHECK_EQ(bridge_device_get(63)->kind, BRIDGE_KIND_NONE);
    /* An answer, not a request: nothing. */
    tlv(&m, 0x012D, 1111, 2);
    answer(&m, NULL, 0);
    up(3, &m, 109);
    CHECK_EQ(d->temp_c100, -150);
    /* Garbage: nothing, no crash. */
    for (size_t n = 0; n < 40; n++) {
        uint8_t junk[40], a[16];
        for (size_t i = 0; i < sizeof junk; i++) {
            junk[i] = (uint8_t)(i * 37u + n * 11u);
        }
        addr(a, 3);
        exchange_uplink_receive(a, junk, n, 110);
        exchange_downlink_receive(a, junk, n);
    }
}

static void test_zone_state(void) {
    fresh();
    struct msg m = {0};
    request(&m, 0x03, "d/VA1234567890/sen", NULL, NULL, 0);
    up(1, &m, 1);
    request(&m, 0x03, "d/VA1234567891/sen", NULL, NULL, 0);
    up(2, &m, 1);
    /* The cloud writes z/s?id=2 to the zone's owner: following the
     * schedule at 19.00 C. The device joins zone 2. */
    tlv(&m, 0x6160, 1, 1);
    tlv(&m, 0x6180, 0, 1);
    tlv(&m, 0x6020, 1, 1);
    tlv(&m, 0x61E0, 1, 1);
    tlv(&m, 0x6200, 1900, 2);
    tlv(&m, 0x6240, 0, 1);
    tlv(&m, 0x62E0, 0, 1);
    request(&m, 0x03, "z/s", "id=2", (const uint8_t[]){1, 2, 3}, 3);
    down(1, &m);
    const struct bridge_zone *r = bridge_zone_get(2);
    CHECK(r && r->target_c100 == 1900 && r->heat);
    CHECK_EQ(bridge_device_get(1)->zone, 2);
    /* A manual overlay at 22.50 C, with 6440. */
    tlv(&m, 0x6160, 1, 1);
    tlv(&m, 0x6180, 0, 1);
    tlv(&m, 0x6020, 1, 1);
    tlv(&m, 0x61E0, 1, 1);
    tlv(&m, 0x6200, 1900, 2);
    tlv(&m, 0x6240, 2, 1);
    tlv(&m, 0x6260, 1, 1);
    tlv(&m, 0x6280, 2250, 2);
    tlv(&m, 0x62E0, 0, 1);
    tlv(&m, 0x6440, 1, 2);
    request(&m, 0x03, "z/s", "id=2", NULL, 0);
    down(1, &m);
    CHECK(r->target_c100 == 2250 && r->heat);
    /* Off until the next block: 6260 = 0, no 6280; the target stays. */
    tlv(&m, 0x61E0, 1, 1);
    tlv(&m, 0x6200, 2000, 2);
    tlv(&m, 0x6240, 3, 1);
    tlv(&m, 0x6260, 0, 1);
    request(&m, 0x03, "z/s", "id=2", NULL, 0);
    down(1, &m);
    CHECK(!r->heat && r->target_c100 == 2250);
    /* Away at the default away temperature: schedule, 61e0 = 0, no 6200. */
    tlv(&m, 0x6160, 2, 1);
    tlv(&m, 0x61E0, 0, 1);
    tlv(&m, 0x6240, 0, 1);
    request(&m, 0x03, "z/s", "id=2", NULL, 0);
    down(1, &m);
    CHECK(!r->heat);
    /* Back home, the program at 20.00 C. */
    tlv(&m, 0x6160, 1, 1);
    tlv(&m, 0x61E0, 1, 1);
    tlv(&m, 0x6200, 2000, 2);
    tlv(&m, 0x6240, 0, 1);
    request(&m, 0x03, "z/s", "id=2", NULL, 0);
    down(1, &m);
    CHECK(r->heat && r->target_c100 == 2000);

    /* The wheel: the device's PUT h/<home>/z/2/overlay. */
    tlv(&m, 0x6240, 2, 1);
    tlv(&m, 0x6260, 1, 1);
    tlv(&m, 0x6280, 2350, 2);
    request(&m, 0x03, "h/123456/z/2/overlay", NULL, NULL, 0);
    up(2, &m, 2);
    CHECK(r->target_c100 == 2350 && r->heat);
    CHECK_EQ(bridge_device_get(2)->zone, 2);
    /* DELETE: nothing until the cloud's next write. */
    request(&m, 0x04, "h/123456/z/2/overlay", NULL, NULL, 0);
    up(2, &m, 3);
    CHECK_EQ(r->target_c100, 2350);

    /* GET h/<home>/z/2/s, and its 2.05 by token. */
    static const uint8_t tok[4] = {9, 8, 7, 6};
    request(&m, 0x01, "h/123456/z/2/s", NULL, tok, 4);
    up(1, &m, 4);
    tlv(&m, 0x6160, 1, 1);
    tlv(&m, 0x61E0, 1, 1);
    tlv(&m, 0x6200, 1750, 2);
    tlv(&m, 0x6240, 0, 1);
    answer(&m, (const uint8_t[]){9, 8, 7, 5}, 4); /* another token: nothing */
    down(1, &m);
    CHECK_EQ(r->target_c100, 2350);
    tlv(&m, 0x6160, 1, 1);
    tlv(&m, 0x61E0, 1, 1);
    tlv(&m, 0x6200, 1750, 2);
    tlv(&m, 0x6240, 0, 1);
    answer(&m, tok, 4);
    down(2, &m); /* the right token, another device: nothing */
    CHECK_EQ(r->target_c100, 2350);
    tlv(&m, 0x6160, 1, 1);
    tlv(&m, 0x61E0, 1, 1);
    tlv(&m, 0x6200, 1750, 2);
    tlv(&m, 0x6240, 0, 1);
    answer(&m, tok, 4);
    down(1, &m);
    CHECK_EQ(r->target_c100, 1750);
    tlv(&m, 0x6200, 1600, 2);
    tlv(&m, 0x6240, 0, 1);
    answer(&m, tok, 4); /* taken once */
    down(1, &m);
    CHECK_EQ(r->target_c100, 1750);
    /* More GETs than the table holds: the oldest gives way. */
    for (uint8_t i = 0; i < 5; i++) {
        uint8_t t1[1] = {i};
        request(&m, 0x01, "h/123456/z/2/s", NULL, t1, 1);
        up(1, &m, 5);
    }
    tlv(&m, 0x6200, 1500, 2);
    tlv(&m, 0x6240, 0, 1);
    answer(&m, (const uint8_t[]){0}, 1);
    down(1, &m);
    CHECK_EQ(r->target_c100, 1750);
    tlv(&m, 0x6200, 1500, 2);
    tlv(&m, 0x6240, 0, 1);
    answer(&m, (const uint8_t[]){4}, 1);
    down(1, &m);
    CHECK_EQ(r->target_c100, 1500);

    /* Zone numbers out of range, bad paths: nothing. */
    tlv(&m, 0x6200, 1000, 2);
    tlv(&m, 0x6240, 0, 1);
    request(&m, 0x03, "z/s", "id=0", NULL, 0);
    down(1, &m);
    tlv(&m, 0x6200, 1000, 2);
    tlv(&m, 0x6240, 0, 1);
    request(&m, 0x03, "z/s", "id=100", NULL, 0);
    down(1, &m);
    tlv(&m, 0x6200, 1000, 2);
    tlv(&m, 0x6240, 0, 1);
    request(&m, 0x03, "z/s", "lid=2", NULL, 0);
    down(1, &m);
    tlv(&m, 0x6200, 1000, 2);
    tlv(&m, 0x6240, 0, 1);
    request(&m, 0x03, "h/123456/z/x2/act", NULL, NULL, 0);
    up(1, &m, 6);
    CHECK_EQ(r->target_c100, 1500);
    CHECK(bridge_zone_get(100) == NULL);
}

static void test_hot_water(void) {
    fresh();
    struct msg m = {0};
    request(&m, 0x03, "d/RU0123456789/sen", NULL, NULL, 0);
    up(5, &m, 1);
    /* A wall thermostat is placed by its document, not by its own reports,
     * as it may own the hot water's zone too. */
    tlv(&m, 0x40A0, 50, 1);
    request(&m, 0x03, "h/123456/z/1/act", NULL, NULL, 0);
    up(5, &m, 1);
    CHECK_EQ(bridge_device_get(5)->zone, 0);
    tlv(&m, 0x015E, 0x0101, 2);
    request(&m, 0x03, "d/config", NULL, NULL, 0);
    down(5, &m);
    CHECK_EQ(bridge_device_get(5)->zone, 1);
    /* The hot water zone's write to the wall thermostat: the hot water,
     * not its zone. */
    CHECK(bridge_hot_water_get() == NULL);
    tlv(&m, 0x6160, 1, 1);
    tlv(&m, 0x6020, 2, 1);
    tlv(&m, 0x61E0, 1, 1);
    tlv(&m, 0x6200, 5500, 2);
    tlv(&m, 0x6240, 0, 1);
    request(&m, 0x03, "z/s", "id=9", NULL, 0);
    down(5, &m);
    CHECK(bridge_hot_water_get() && bridge_hot_water_get()->on);
    CHECK_EQ(bridge_device_get(5)->zone, 1);
    CHECK(bridge_zone_get(9) == NULL);
    tlv(&m, 0x6020, 2, 1);
    tlv(&m, 0x6240, 2, 1);
    tlv(&m, 0x6260, 0, 1);
    request(&m, 0x03, "z/s", "id=9", NULL, 0);
    down(5, &m);
    CHECK(!bridge_hot_water_get()->on);
}

static void test_zones_full(void) {
    fresh();
    struct msg m = {0};
    for (uint8_t i = 0; i < BRIDGE_ZONES_MAX + 2u; i++) {
        char p[32];
        request(&m, 0x03, "d/VA1234567890/sen", NULL, NULL, 0);
        up(i, &m, 1);
        snprintf(p, sizeof p, "h/1/z/%u/act", (unsigned)(i + 1u));
        tlv(&m, 0x40A0, 0, 1);
        request(&m, 0x03, p, NULL, NULL, 0);
        up(i, &m, 1);
    }
    CHECK(bridge_zone_get(BRIDGE_ZONES_MAX) != NULL);
    CHECK(bridge_zone_get(BRIDGE_ZONES_MAX + 1u) == NULL);
    CHECK(bridge_device_is_shown(BRIDGE_ZONES_MAX - 1u));
    CHECK(!bridge_device_is_shown(BRIDGE_ZONES_MAX));
    CHECK_EQ(bridge_device_get(BRIDGE_ZONES_MAX)->zone, 0);
}

static void test_layout(void) {
    fresh();
    struct msg m = {0};
    request(&m, 0x03, "d/VA1234567890/sen", NULL, NULL, 0);
    up(1, &m, 1);
    tlv(&m, 0x40A0, 0, 1);
    request(&m, 0x03, "h/1/z/3/act", NULL, NULL, 0);
    up(1, &m, 1);
    request(&m, 0x03, "d/RU0123456789/sen", NULL, NULL, 0);
    up(40, &m, 1);
    tlv(&m, 0x015E, 0x0107, 2); /* the wall thermostat's document: zone 7 */
    request(&m, 0x03, "d/config", NULL, NULL, 0);
    down(40, &m);
    tlv(&m, 0x40A0, 0, 1);
    request(&m, 0x03, "h/1/z/7/act", NULL, NULL, 0);
    up(40, &m, 1);
    zone_hot_water_add();
    uint8_t  b[ZONE_LAYOUT_LEN];
    uint32_t h = bridge_layout_hash_get();
    zone_layout_save(b);
    const size_t devs = 2u + 2u * BRIDGE_ZONES_MAX;
    CHECK_EQ(b[0], ZONE_LAYOUT_VERSION);
    CHECK_EQ(b[1], 1);
    /* Zones by slot: the zone, then used (2) and the generation (1). */
    CHECK(b[2] == 3 && b[3] == 2u && b[4] == 7 && b[5] == 2u && b[6] == 0 && b[7] == 0);
    CHECK(b[devs + 2 * 1] == 3 && b[devs + 1 + 2 * 1] == BRIDGE_KIND_VALVE);
    CHECK(b[devs + 2 * 40] == 7 && b[devs + 1 + 2 * 40] == BRIDGE_KIND_WALL);
    /* A boot: the same layout, readings to come. */
    fresh();
    CHECK(zone_layout_load(b, sizeof b));
    /* The serials are the device list's, which keeps them too. */
    CHECK_EQ(bridge_layout_hash_get(), h);
    CHECK(bridge_device_is_shown(1) && bridge_device_is_shown(40));
    CHECK(bridge_hot_water_get() != NULL);
    CHECK(strcmp(bridge_zone_get(7)->name, "Zone 7") == 0);
    CHECK(bridge_zone_slot_get(0)->zone == 3 && bridge_zone_slot_get(1)->zone == 7);
    CHECK(bridge_zone_is_shown(0) && bridge_zone_is_shown(1) && !bridge_zone_is_shown(2));
    /* A slot's generation and a freed slot's zone come back too. */
    b[3] = 3u;          /* slot 0: used, generation 1 */
    b[6] = 9, b[7] = 1; /* slot 2: free, last held zone 9 under generation 1 */
    fresh();
    CHECK(zone_layout_load(b, sizeof b));
    CHECK(bridge_zone_slot_get(0)->gen == 1 && bridge_zone_slot_get(1)->gen == 0);
    CHECK(!bridge_zone_slot_get(2)->used && bridge_zone_slot_get(2)->zone == 9
          && bridge_zone_slot_get(2)->gen == 1);
    CHECK(bridge_layout_hash_get() != h); /* the generation is part of the configuration */
    /* Zone 9 again gets its own slot back under its generation; zone 11
     * takes a slot never used. */
    CHECK(zone_add(9, "Study") == bridge_zone_slot_get(2) && bridge_zone_slot_get(2)->gen == 1);
    CHECK(zone_add(11, "Loft") == bridge_zone_slot_get(3) && bridge_zone_slot_get(3)->gen == 0);
    b[3] = 2u, b[6] = 0, b[7] = 0;
    /* Refused: another version, length, a zone or kind out of range. */
    fresh();
    uint8_t c[ZONE_LAYOUT_LEN];
    memcpy(c, b, sizeof c);
    c[0] = 1; /* the first layout, devices only */
    CHECK(!zone_layout_load(c, sizeof c));
    CHECK(!zone_layout_load(c, 2u + 2u * BRIDGE_DEVICES_MAX));
    memcpy(c, b, sizeof c);
    c[0] = 3;
    CHECK(!zone_layout_load(c, sizeof c));
    CHECK(!zone_layout_load(b, sizeof b - 1u));
    memcpy(c, b, sizeof c);
    c[devs + 2 * 5] = BRIDGE_ZONE_NUMBER_MAX + 1u;
    CHECK(!zone_layout_load(c, sizeof c));
    memcpy(c, b, sizeof c);
    c[devs + 1 + 2 * 5] = BRIDGE_KIND_RECEIVER + 1u;
    CHECK(!zone_layout_load(c, sizeof c));
    /* ... a zone's zone out of range, a flag unknown, a used slot of zone
     * 0, a zone in two slots. */
    memcpy(c, b, sizeof c);
    c[2] = BRIDGE_ZONE_NUMBER_MAX + 1u;
    CHECK(!zone_layout_load(c, sizeof c));
    memcpy(c, b, sizeof c);
    c[3] = 4u;
    CHECK(!zone_layout_load(c, sizeof c));
    memcpy(c, b, sizeof c);
    c[6] = 0, c[7] = 2u;
    CHECK(!zone_layout_load(c, sizeof c));
    memcpy(c, b, sizeof c);
    c[6] = 3;
    CHECK(!zone_layout_load(c, sizeof c));
    memcpy(c, b, sizeof c);
    c[1] = 2;
    CHECK(!zone_layout_load(c, sizeof c));
    CHECK(!bridge_device_is_shown(1) && bridge_hot_water_get() == NULL);
}

/* d/config: every device of a zone, not only its owner (PROTOCOL.md:
 * 1674-1700): a plain member 0505, the owner 0d05, the thermostat 0b01
 * with the hot water's 0d00. */
static void test_config_doc(void) {
    fresh();
    struct msg m = {0};
    request(&m, 0x03, "d/VA1234567890/sen", NULL, NULL, 0);
    up(10, &m, 1);
    /* The member's GET d/<serial>/config and the cloud's 2.05, block 0. */
    static const uint8_t tok[6] = {1, 1, 2, 3, 5, 8};
    request(&m, 0x01, "d/VA1234567890/config", NULL, tok, 6);
    up(10, &m, 2);
    CHECK_EQ(bridge_device_get(10)->zone, 0);
    tlv(&m, 0x0143, 0, 1);
    tlv(&m, 0x0140, 0, 1);
    tlv(&m, 0x015D, 112, 2);
    tlv(&m, 0x015C, 0, 1);
    tlv(&m, 0x02B3, 1, 1);
    tlv(&m, 0x021A, 0, 2);
    tlv(&m, 0x0149, 0, 1);
    tlv(&m, 0x015E, 0x0505, 2);
    tlv(&m, 0x0158, 0x0200, 2);
    answer(&m, tok, 6);
    down(10, &m);
    CHECK_EQ(bridge_device_get(10)->zone, 5);
    CHECK(bridge_device_is_shown(10));
    /* A 2.03 (no body) changes nothing. */
    request(&m, 0x01, "d/VA1234567890/config", NULL, tok, 6);
    up(10, &m, 3);
    answer(&m, tok, 6);
    down(10, &m);
    CHECK_EQ(bridge_device_get(10)->zone, 5);
    /* The thermostat: the hot water's record (zone 0) is skipped, in
     * either order. */
    request(&m, 0x03, "d/RU0123456789/sen", NULL, NULL, 0);
    up(11, &m, 1);
    tlv(&m, 0x0143, 0, 1);
    tlv(&m, 0x015E, 0x0D00, 2);
    tlv(&m, 0x015E, 0x0B01, 2);
    tlv(&m, 0x0158, 0, 2);
    request(&m, 0x03, "d/config", NULL, NULL, 0); /* the cloud's write */
    down(11, &m);
    CHECK_EQ(bridge_device_get(11)->zone, 1);
    /* No record, or a broken TLV run: nothing. */
    tlv(&m, 0x0143, 0, 1);
    request(&m, 0x03, "d/config", NULL, NULL, 0);
    down(11, &m);
    CHECK_EQ(bridge_device_get(11)->zone, 1);
    m.tlv[0] = 0x01;
    m.tlv[1] = 0x5E;
    m.tlv[2] = 40; /* longer than the payload */
    m.tl     = 5;
    request(&m, 0x03, "d/config", NULL, NULL, 0);
    down(11, &m);
    CHECK_EQ(bridge_device_get(11)->zone, 1);
}

/* Whether offline schedules are on for a device: 02b3 of its document,
 * first block only, or its own GET of the week. */
static void test_offline_schedule(void) {
    fresh();
    memset(&offline, 0, sizeof offline);
    struct msg m = {0};
    request(&m, 0x03, "d/VA1234567890/sen", NULL, NULL, 0);
    up(10, &m, 1);
    static const uint8_t tok[4] = {9, 8, 7, 6};
    request(&m, 0x01, "d/VA1234567890/config", NULL, tok, 4);
    up(10, &m, 2);
    CHECK_EQ(offline.n, 0);
    tlv(&m, 0x02B3, 0, 1);
    tlv(&m, 0x015E, 0x0505, 2);
    answer(&m, tok, 4);
    down(10, &m);
    CHECK(offline.n == 1 && offline.dev == 10 && !offline.on);
    CHECK_EQ(bridge_device_get(10)->zone, 5); /* the zone is still read */
    /* The cloud's write turns it on. */
    tlv(&m, 0x02B3, 1, 1);
    tlv(&m, 0x015E, 0x0505, 2);
    request(&m, 0x03, "d/config", NULL, NULL, 0);
    down(10, &m);
    CHECK(offline.n == 2 && offline.on);
    /* A document without the tag, or with it in another length: nothing. */
    tlv(&m, 0x02B3, 1, 2);
    tlv(&m, 0x015E, 0x0505, 2);
    request(&m, 0x03, "d/config", NULL, NULL, 0);
    down(10, &m);
    tlv(&m, 0x015E, 0x0505, 2);
    request(&m, 0x03, "d/config", NULL, NULL, 0);
    down(10, &m);
    CHECK_EQ(offline.n, 2);
    /* The device's GET of its week says so by itself. */
    offline.on = false;
    request(&m, 0x01, "h/1/z/5/sched", NULL, tok, 4);
    up(10, &m, 3);
    CHECK(offline.n == 3 && offline.dev == 10 && offline.on);
}

/* --- Commands (H3 step B) ---------------------------------------------------------- */
/* The cloud's write of a zone block to its owner (PROTOCOL.md:197-201). */
static void cloud_zone_write(uint8_t slot, uint8_t zone, uint8_t overlay) {
    struct msg m = {0};
    char       q[8];
    snprintf(q, sizeof q, "id=%u", (unsigned)zone);
    tlv(&m, 0x6160, 1, 1);
    tlv(&m, 0x6180, 0, 1);
    tlv(&m, 0x6020, 1, 1);
    tlv(&m, 0x61E0, 1, 1);
    tlv(&m, 0x6200, 2000, 2);
    tlv(&m, 0x6240, overlay, 1);
    if (overlay) {
        tlv(&m, 0x6260, 1, 1);
        tlv(&m, 0x6280, 1900, 2);
    }
    tlv(&m, 0x62E0, 0, 1);
    tlv(&m, 0x6440, 1, 2);
    request(&m, 0x03, "z/s", q, (const uint8_t *)"\x11\x22", 2);
    down(slot, &m);
}

/* The push the exchange sent: CON PUT z/s?lid=<zone> to the slot, Uri-Port
 * ffff and Content-Format 42 as the cloud's writes, a 4-byte token, and
 * its body. */
static bool push_is(uint8_t slot, const char *query, const uint8_t *body, size_t bl) {
    struct coap_msg m;
    uint8_t         iid[8];
    if (!coap_parse(sent.b, sent.len, &m) || !device_slot_iid_get(slot, iid)
        || memcmp(sent.iid, iid, 8) != 0) {
        return false;
    }
    size_t         pos = 0;
    unsigned       num = 0, k = 0;
    const uint8_t *v;
    size_t         vl;
    static const struct {
        unsigned    num;
        const char *val;
        size_t      len;
    } want[] = {{7, "\xff\xff", 2}, {11, "z", 1}, {11, "s", 1}, {12, "\x2a", 1}, {15, NULL, 0}};
    while (coap_next_option(&m, &pos, &num, &v, &vl)) {
        if (k >= 5u || num != want[k].num) {
            return false;
        }
        const char *wv = want[k].val ? want[k].val : query;
        size_t      wl = want[k].val ? want[k].len : strlen(query);
        if (vl != wl || memcmp(v, wv, wl) != 0) {
            return false;
        }
        k++;
    }
    return k == 5u && m.type == 0u && m.code == 0x03u && m.tkl == 4u && m.payload
           && m.payload_len == bl && memcmp(m.payload, body, bl) == 0;
}

static void test_command_zone(void) {
    fresh();
    zone_add(3, "Lounge");
    /* Nothing known of the zone yet: nothing is sent. */
    CHECK(!exchange_command_send(3, BRIDGE_COMMAND_TARGET, 2150, 0, 10) && sent.n == 0);
    cloud_zone_write(5, 3, 0);
    CHECK(exchange_command_send(3, BRIDGE_COMMAND_TARGET, 2150, 0, 10) && sent.n == 1);
    /* 6160 6180 6020 61e0 6200 6240=2 6260=1 6280=21.50 62e0, no 6440. */
    static const uint8_t set[] = {0x61, 0x60, 1,    1,    0x61, 0x80, 1,    0,    0x60, 0x20,
                                  1,    1,    0x61, 0xE0, 1,    1,    0x62, 0x00, 2,    0x07,
                                  0xD0, 0x62, 0x40, 1,    2,    0x62, 0x60, 1,    1,    0x62,
                                  0x80, 2,    0x08, 0x66, 0x62, 0xE0, 1,    0};
    CHECK(push_is(5, "lid=3", set, sizeof set));
    /* Off: 6260=0 and no 6280 (PROTOCOL.md:348-357). */
    CHECK(exchange_command_send(3, BRIDGE_COMMAND_MODE, 0, 0, 11) && sent.n == 2);
    static const uint8_t off[] = {0x61, 0x60, 1,    1,    0x61, 0x80, 1,    0,    0x60, 0x20, 1,
                                  1,    0x61, 0xE0, 1,    1,    0x62, 0x00, 2,    0x07, 0xD0, 0x62,
                                  0x40, 1,    2,    0x62, 0x60, 1,    0,    0x62, 0xE0, 1,    0};
    CHECK(push_is(5, "lid=3", off, sizeof off));
    /* On again at the zone's setpoint, as the model holds it. */
    zone_target_set(3, 2050);
    CHECK(exchange_command_send(3, BRIDGE_COMMAND_MODE, 1, 0, 12) && sent.n == 3);
    static const uint8_t on[] = {0x61, 0x60, 1,    1,    0x61, 0x80, 1,    0,    0x60, 0x20,
                                 1,    1,    0x61, 0xE0, 1,    1,    0x62, 0x00, 2,    0x07,
                                 0xD0, 0x62, 0x40, 1,    2,    0x62, 0x60, 1,    1,    0x62,
                                 0x80, 2,    0x08, 0x02, 0x62, 0xE0, 1,    0};
    CHECK(push_is(5, "lid=3", on, sizeof on));
    /* Out of tado's range; and a zone of two digits. */
    CHECK(!exchange_command_send(3, BRIDGE_COMMAND_TARGET, 499, 0, 13) && sent.n == 3);
    CHECK(!exchange_command_send(3, BRIDGE_COMMAND_TARGET, 2501, 0, 13) && sent.n == 3);
    zone_add(12, "Study");
    cloud_zone_write(6, 12, 2);
    CHECK(exchange_command_send(12, BRIDGE_COMMAND_TARGET, 1800, 0, 14) && sent.n == 4);
    static const uint8_t study[] = {0x61, 0x60, 1,    1,    0x61, 0x80, 1,    0,    0x60, 0x20,
                                    1,    1,    0x61, 0xE0, 1,    1,    0x62, 0x00, 2,    0x07,
                                    0xD0, 0x62, 0x40, 1,    2,    0x62, 0x60, 1,    1,    0x62,
                                    0x80, 2,    0x07, 0x08, 0x62, 0xE0, 1,    0};
    CHECK(push_is(6, "lid=12", study, sizeof study));
    /* The radio queue full: false, and the block is not taken as sent. */
    sent.refuse = true;
    CHECK(!exchange_command_send(3, BRIDGE_COMMAND_TARGET, 2200, 0, 15));
    sent.refuse = false;
    CHECK(exchange_command_send(3, BRIDGE_COMMAND_MODE, 1, 0, 16));
    CHECK(push_is(5, "lid=3", on, sizeof on));
}

static void test_command_owner(void) {
    fresh();
    zone_add(4, "Hall");
    struct msg m = {0};
    /* The owner's read of its zone: its answer is the block, and the
     * reader is the owner. */
    request(&m, 0x01, "h/1234/z/4/s", NULL, (const uint8_t *)"\x01\x02\x03", 3);
    up(8, &m, 20);
    tlv(&m, 0x6160, 1, 1);
    tlv(&m, 0x6180, 0, 1);
    tlv(&m, 0x6020, 1, 1);
    tlv(&m, 0x61E0, 1, 1);
    tlv(&m, 0x6200, 1700, 2);
    tlv(&m, 0x6240, 0, 1);
    tlv(&m, 0x62E0, 0, 1);
    answer(&m, (const uint8_t *)"\x01\x02\x03", 3);
    down(8, &m);
    CHECK(exchange_command_send(4, BRIDGE_COMMAND_TARGET, 1900, 0, 21) && sent.n == 1);
    uint8_t iid[8];
    CHECK(device_slot_iid_get(8, iid) && memcmp(sent.iid, iid, 8) == 0);
    /* Its wheel: an overlay changes those tags only; a later command keeps
     * the rest. */
    tlv(&m, 0x6280, 2300, 2);
    tlv(&m, 0x6240, 2, 1);
    tlv(&m, 0x6260, 1, 1);
    request(&m, 0x03, "h/1234/z/4/overlay", NULL, NULL, 0);
    up(8, &m, 22);
    CHECK_EQ(bridge_zone_get(4)->target_c100, 2300);
    CHECK(exchange_command_send(4, BRIDGE_COMMAND_MODE, 1, 0, 23) && sent.n == 2);
    static const uint8_t on[] = {0x61, 0x60, 1,    1,    0x61, 0x80, 1,    0,    0x60, 0x20,
                                 1,    1,    0x61, 0xE0, 1,    1,    0x62, 0x00, 2,    0x06,
                                 0xA4, 0x62, 0x40, 1,    2,    0x62, 0x60, 1,    1,    0x62,
                                 0x80, 2,    0x08, 0xFC, 0x62, 0xE0, 1,    0};
    CHECK(push_is(8, "lid=4", on, sizeof on));
    /* Another device reports the zone on the home plane: it is the owner
     * now (the election moved). */
    tlv(&m, 0x40A0, 0, 1);
    request(&m, 0x03, "h/1234/z/4/act", NULL, NULL, 0);
    up(9, &m, 24);
    CHECK(exchange_command_send(4, BRIDGE_COMMAND_TARGET, 2000, 0, 25) && sent.n == 3);
    CHECK(device_slot_iid_get(9, iid) && memcmp(sent.iid, iid, 8) == 0);
    /* An owner whose device was removed since has no address. */
    cloud_zone_write(61, 4, 0);
    CHECK(!exchange_command_send(4, BRIDGE_COMMAND_TARGET, 2000, 0, 27) && sent.n == 3);
}

static void test_command_hot_water(void) {
    fresh();
    CHECK(!exchange_command_send(0, BRIDGE_COMMAND_HOT_WATER, 1, 0, 30) && sent.n == 0);
    struct msg m = {0};
    tlv(&m, 0x6160, 1, 1);
    tlv(&m, 0x6180, 0, 1);
    tlv(&m, 0x6020, 2, 1);
    tlv(&m, 0x61E0, 0, 1);
    tlv(&m, 0x6240, 0, 1);
    tlv(&m, 0x62E0, 0, 1);
    request(&m, 0x03, "z/s", "id=7", (const uint8_t *)"\x05", 1);
    down(2, &m);
    CHECK(exchange_command_send(0, BRIDGE_COMMAND_HOT_WATER, 1, 0, 31) && sent.n == 1);
    static const uint8_t hw[] = {0x61, 0x60, 1,    1,    0x61, 0x80, 1,    0,    0x60, 0x20,
                                 1,    2,    0x61, 0xE0, 1,    0,    0x62, 0x40, 1,    2,
                                 0x62, 0x60, 1,    1,    0x62, 0xE0, 1,    0};
    CHECK(push_is(2, "lid=7", hw, sizeof hw));
}

/* The owner's answer to a push is the bridge's: matched by Message ID
 * (an ACK) or token (a separate response), from the device pushed to. */
static void test_command_answer(void) {
    fresh();
    zone_add(3, "Lounge");
    cloud_zone_write(5, 3, 0);
    CHECK(exchange_command_send(3, BRIDGE_COMMAND_TARGET, 2150, 0, 100));
    struct coap_msg p;
    CHECK(coap_parse(sent.b, sent.len, &p));
    uint16_t mid = p.mid;
    uint8_t  tok[4];
    memcpy(tok, p.token, 4);
    uint8_t a5[16], a6[16];
    addr(a5, 5);
    addr(a6, 6);
    uint8_t ack[4] = {0x60, 0x44, (uint8_t)(mid >> 8), (uint8_t)mid};
    /* Another device, a request, or another Message ID: not ours. */
    CHECK(!exchange_reply_receive(a6, ack, sizeof ack, 101));
    uint8_t other[4] = {0x60, 0x44, (uint8_t)(mid >> 8), (uint8_t)(mid + 1u)};
    CHECK(!exchange_reply_receive(a5, other, sizeof other, 101));
    struct msg r = {0};
    request(&r, 0x03, "d/VA1234567890/sen", NULL, NULL, 0);
    CHECK(!exchange_reply_receive(a5, r.b, r.len, 101));
    /* The piggybacked 2.04: ours once. */
    CHECK(exchange_reply_receive(a5, ack, sizeof ack, 101));
    CHECK(!exchange_reply_receive(a5, ack, sizeof ack, 102));

    /* An empty ACK, then the separate response by token, which gets the
     * bridge's own empty ACK. */
    CHECK(exchange_command_send(3, BRIDGE_COMMAND_MODE, 0, 0, 200));
    CHECK(coap_parse(sent.b, sent.len, &p));
    mid = p.mid;
    memcpy(tok, p.token, 4);
    unsigned n        = sent.n;
    uint8_t  empty[4] = {0x60, 0x00, (uint8_t)(mid >> 8), (uint8_t)mid};
    CHECK(exchange_reply_receive(a5, empty, sizeof empty, 201) && sent.n == n);
    uint8_t sep[8] = {0x44, 0x44, 0x77, 0x01, tok[0], tok[1], tok[2], tok[3]};
    CHECK(exchange_reply_receive(a5, sep, sizeof sep, 230) && sent.n == n + 1u);
    static const uint8_t back[4] = {0x60, 0x00, 0x77, 0x01};
    CHECK(sent.len == 4u && memcmp(sent.b, back, 4) == 0);
    /* The same separate response again, our ACK lost: still ours, ACKed
     * again, never relayed (review finding, 2026-12-21). */
    CHECK(exchange_reply_receive(a5, sep, sizeof sep, 231) && sent.n == n + 2u);
    CHECK(sent.len == 4u && memcmp(sent.b, back, 4) == 0);
    /* Once acked, the push's Message ID is the cloud's to reuse: a
     * device's ACK to a cloud downlink with that ID goes on to the cloud
     * (review finding, 2026-12-21). */
    uint8_t cloud_ack[4] = {0x60, 0x44, (uint8_t)(mid >> 8), (uint8_t)mid};
    CHECK(!exchange_reply_receive(a5, cloud_ack, sizeof cloud_ack, 240));
    /* ... also while the push still waits for its separate response. */
    CHECK(exchange_command_send(3, BRIDGE_COMMAND_MODE, 1, 0, 250));
    CHECK(coap_parse(sent.b, sent.len, &p));
    uint8_t wait_empty[4] = {0x60, 0x00, (uint8_t)(p.mid >> 8), (uint8_t)p.mid};
    CHECK(exchange_reply_receive(a5, wait_empty, sizeof wait_empty, 251));
    uint8_t reuse[4] = {0x60, 0x44, (uint8_t)(p.mid >> 8), (uint8_t)p.mid};
    CHECK(!exchange_reply_receive(a5, reuse, sizeof reuse, 260));

    /* Kept 480 s at most. */
    CHECK(exchange_command_send(3, BRIDGE_COMMAND_MODE, 1, 0, 300));
    CHECK(coap_parse(sent.b, sent.len, &p));
    uint8_t late[4] = {0x60, 0x44, (uint8_t)(p.mid >> 8), (uint8_t)p.mid};
    CHECK(!exchange_reply_receive(a5, late, sizeof late, 781));
    /* Message IDs follow each other from a random start. */
    CHECK(exchange_command_send(3, BRIDGE_COMMAND_MODE, 0, 0, 800));
    struct coap_msg q;
    CHECK(coap_parse(sent.b, sent.len, &q) && q.mid == (uint16_t)(p.mid + 1u));
}

/* The wall thermostat owns the hot water's zone too: its reports for it
 * neither move it into a zone of that zone nor give its zone the hot
 * water's demand (review finding, 2026-12-21). */
static void test_hot_water_owner(void) {
    fresh();
    struct msg m = {0};
    request(&m, 0x03, "d/RU0123456789/sen", NULL, NULL, 0);
    up(40, &m, 1);
    tlv(&m, 0x015E, 0x0107, 2);
    request(&m, 0x03, "d/config", NULL, NULL, 0);
    down(40, &m);
    CHECK_EQ(bridge_device_get(40)->zone, 7);
    /* Its report for a zone of no known kind: it stays where it is. */
    tlv(&m, 0x40A0, 55, 1);
    request(&m, 0x03, "h/1/z/2/act", NULL, NULL, 0);
    up(40, &m, 2);
    CHECK(bridge_device_get(40)->zone == 7 && bridge_zone_get(2) == NULL);
    CHECK(bridge_device_get(40)->demand != 55);
    /* The cloud names zone 2 the hot water. */
    tlv(&m, 0x6160, 1, 1);
    tlv(&m, 0x6180, 0, 1);
    tlv(&m, 0x6020, 2, 1);
    tlv(&m, 0x61E0, 0, 1);
    tlv(&m, 0x6240, 0, 1);
    tlv(&m, 0x62E0, 0, 1);
    request(&m, 0x03, "z/s", "id=2", (const uint8_t *)"\x05", 1);
    down(40, &m);
    /* Its reports for it: no zone, no demand for its own zone. */
    tlv(&m, 0x40A0, 80, 1);
    tlv(&m, 0x4060, 5500, 2);
    request(&m, 0x03, "h/1/z/2/act", NULL, NULL, 0);
    up(40, &m, 3);
    request(&m, 0x01, "h/1/z/2/s", NULL, (const uint8_t *)"\x09", 1);
    up(40, &m, 3);
    CHECK(bridge_device_get(40)->zone == 7 && bridge_zone_get(2) == NULL);
    CHECK(bridge_device_get(40)->demand != 80);
    /* Its overlay for the hot water, without 6020: the hot water's state. */
    tlv(&m, 0x6240, 2, 1);
    tlv(&m, 0x6260, 1, 1);
    request(&m, 0x03, "h/1/z/2/overlay", NULL, NULL, 0);
    up(40, &m, 4);
    CHECK(bridge_hot_water_get() && bridge_hot_water_get()->on && bridge_zone_get(2) == NULL);
    /* A heating zone it owns, once known as one: it joins. */
    tlv(&m, 0x6160, 1, 1);
    tlv(&m, 0x6180, 0, 1);
    tlv(&m, 0x6020, 1, 1);
    tlv(&m, 0x61E0, 1, 1);
    tlv(&m, 0x6240, 0, 1);
    tlv(&m, 0x62E0, 0, 1);
    request(&m, 0x03, "z/s", "id=9", (const uint8_t *)"\x06", 1);
    down(41, &m); /* the zone's write went to another device */
    tlv(&m, 0x40A0, 20, 1);
    request(&m, 0x03, "h/1/z/9/act", NULL, NULL, 0);
    up(40, &m, 5);
    CHECK(bridge_device_get(40)->zone == 9 && bridge_device_get(40)->demand == 20);
}

/* The cloud's whole hot water write to the device in this slot. */
static void cloud_hot_water_write(uint8_t slot, uint8_t z) {
    struct msg m = {0};
    char       q[8];
    snprintf(q, sizeof q, "id=%u", (unsigned)z);
    tlv(&m, 0x6160, 1, 1);
    tlv(&m, 0x6180, 0, 1);
    tlv(&m, 0x6020, 2, 1);
    tlv(&m, 0x61E0, 1, 1);
    tlv(&m, 0x6240, 0, 1);
    tlv(&m, 0x62E0, 0, 1);
    request(&m, 0x03, "z/s", q, (const uint8_t *)"\x07", 1);
    down(slot, &m);
}

/* A wireless receiver (BP) drives the hot water: it is never shown, and
 * its reports for a zone of no known kind take it into no zone. */
static void test_receiver_hot_water(void) {
    fresh();
    struct msg m = {0};
    tlv(&m, 0x0162, 3000, 2);
    request(&m, 0x03, "d/BP0123456789/sen", NULL, NULL, 0);
    up(42, &m, 1);
    CHECK(bridge_device_get(42)->kind == BRIDGE_KIND_RECEIVER && !bridge_device_is_shown(42));
    tlv(&m, 0x40A0, 70, 1);
    request(&m, 0x03, "h/1/z/4/act", NULL, NULL, 0);
    up(42, &m, 2);
    CHECK(bridge_device_get(42)->zone == 0 && bridge_zone_get(4) == NULL);
    CHECK(bridge_hot_water_get() == NULL);
    /* The cloud names zone 4 the hot water, written to the receiver. */
    cloud_hot_water_write(42, 4);
    CHECK(bridge_hot_water_get() && bridge_hot_water_get()->on && bridge_zone_get(4) == NULL);
    CHECK(exchange_command_send(0, BRIDGE_COMMAND_HOT_WATER, 0, 0, 40) && sent.n == 1);
    CHECK(sent.iid[7] == 42);
}

/* The zones' kinds and the hot water's zone are kept over a restart. */
static void test_saved_kinds(void) {
    fresh();
    uint8_t b[EXCHANGE_SAVE_LEN], e[EXCHANGE_SAVE_LEN] = {0};
    exchange_save(b);
    e[0] = EXCHANGE_SAVE_VERSION;
    CHECK(memcmp(b, e, sizeof b) == 0);
    cloud_hot_water_write(40, 2);
    cloud_zone_write(5, 3, 0);
    exchange_save(b);
    CHECK(b[1] == 2 && b[2] == 2 && b[3] == 2 && b[4] == 3 && b[5] == 1 && b[6] == 0);

    /* After a restart, before the cloud writes again. */
    fresh();
    CHECK(exchange_load(b, sizeof b));
    struct msg m = {0};
    request(&m, 0x03, "d/RU0123456789/sen", NULL, NULL, 0);
    up(40, &m, 1);
    tlv(&m, 0x40A0, 30, 1);
    request(&m, 0x03, "h/1/z/2/act", NULL, NULL, 0);
    up(40, &m, 2);
    CHECK(bridge_device_get(40)->zone == 0 && bridge_zone_get(2) == NULL);
    /* Its overlay for the hot water, without 6020: the switch follows. */
    tlv(&m, 0x6240, 2, 1);
    tlv(&m, 0x6260, 0, 1);
    request(&m, 0x03, "h/1/z/2/overlay", NULL, NULL, 0);
    up(40, &m, 3);
    CHECK(bridge_hot_water_get() && !bridge_hot_water_get()->on);
    /* A heating zone known from before: the wall thermostat joins it. */
    tlv(&m, 0x40A0, 30, 1);
    request(&m, 0x03, "h/1/z/3/act", NULL, NULL, 0);
    up(40, &m, 4);
    CHECK(bridge_device_get(40)->zone == 3 && bridge_device_get(40)->demand == 30);
    /* No block came with the kinds: no push until the cloud writes. */
    CHECK(!exchange_command_send(0, BRIDGE_COMMAND_HOT_WATER, 1, 0, 50) && sent.n == 0);

    /* A kind heard before the record is read stays. */
    fresh();
    cloud_zone_write(5, 2, 0);
    CHECK(exchange_load(b, sizeof b));
    uint8_t c[EXCHANGE_SAVE_LEN];
    exchange_save(c);
    CHECK(c[1] == 0 && c[2] == 2 && c[3] == 1 && c[4] == 3 && c[5] == 1);

    /* Records that do not hold together load nothing. */
    uint8_t bad[EXCHANGE_SAVE_LEN];
    fresh();
    memcpy(bad, b, sizeof bad);
    bad[0] = 2; /* another version */
    CHECK(!exchange_load(bad, sizeof bad));
    CHECK(!exchange_load(b, sizeof b - 1u));
    memcpy(bad, b, sizeof bad);
    bad[3] = 1; /* the hot water's zone is a zone */
    CHECK(!exchange_load(bad, sizeof bad));
    memcpy(bad, b, sizeof bad);
    bad[4] = 2; /* a zone twice */
    CHECK(!exchange_load(bad, sizeof bad));
    memcpy(bad, b, sizeof bad);
    bad[7] = 1; /* a kind without a zone */
    CHECK(!exchange_load(bad, sizeof bad));
    memcpy(bad, b, sizeof bad);
    bad[1] = 9; /* the hot water's zone not listed */
    CHECK(!exchange_load(bad, sizeof bad));
    memcpy(bad, b, sizeof bad);
    bad[4] = EXCHANGE_HOT_WATER + 1u;
    CHECK(!exchange_load(bad, sizeof bad));
    exchange_save(c);
    CHECK(memcmp(c, e, sizeof c) == 0);
}

/* Looks at what is kept once more. */
static uint32_t keep_now;
static void     look(void) {
    keep_now += SNAPSHOT_LOOK_MS;
    snapshot_poll(keep_now);
}

/* The bridge framework keeps the zones' kinds, the layout with the slots'
 * ids and what was learned, once two looks in a row found the same;
 * a start loads them. */
static void test_keep(void) {
    fresh();
    memset(&kvs, 0, sizeof kvs);
    memset(slot_ids, 0, sizeof slot_ids);
    keep_now = 1;
    CHECK(snapshot_load() == 0);
    check_devices();
    snapshot_poll(keep_now);
    cloud_hot_water_write(40, 2);
    struct msg m = {0};
    tlv(&m, 0x40A0, 10, 1);
    request(&m, 0x03, "d/VA1234567890/sen", NULL, NULL, 0);
    up(3, &m, 1);
    snapshot_poll(keep_now + SNAPSHOT_LOOK_MS - 1u);
    look();
    CHECK(kvs.sets == 0 && !snapshot_is_saved());
    /* Still changing at the second look: it waits for another. */
    request(&m, 0x03, "h/1/z/5/act", NULL, NULL, 0);
    up(3, &m, 2);
    CHECK(bridge_device_get(3)->zone == 5);
    slot_ids[3][4] = 0x33; /* the board has slot 3's device */
    look();
    CHECK(kvs.sets == 0);
    look();
    unsigned z = kvs_find(BRIDGE_KVS_DOMAIN_FRAMEWORK, SNAPSHOT_KEY_ZONES);
    unsigned l = kvs_find(BRIDGE_KVS_DOMAIN_FRAMEWORK, SNAPSHOT_KEY_LAYOUT);
    CHECK(kvs.sets == 3 && z < KVS_MAX && l < KVS_MAX && snapshot_is_saved());
    CHECK(kvs.e[z].len == EXCHANGE_SAVE_LEN && kvs.e[z].b[1] == 2);
    CHECK(kvs.e[l].len == SNAPSHOT_LAYOUT_LEN && kvs.e[l].b[ZONE_LAYOUT_LEN + 19u] == 0x33);
    /* Nothing new, or a change that is undone by the next look: no write. */
    look();
    look();
    slot_ids[3][4] = 0x00;
    look();
    slot_ids[3][4] = 0x33;
    look();
    look();
    CHECK(kvs.sets == 3);

    /* A restart: all loaded, and nothing written until it was compared with
     * the board's list, where slot 3 holds the same device. */
    fresh();
    CHECK(snapshot_load()
          == (SNAPSHOT_LOADED_ZONES | SNAPSHOT_LOADED_LAYOUT | SNAPSHOT_LOADED_SYSTEM));
    list_is_ready = false;
    slots_cleared = 0;
    check_devices();
    snapshot_save(keep_now);
    CHECK(kvs.sets == 3 && slots_cleared == 0);
    list_is_ready     = true;
    network_is_active = false; /* the list is empty, which says nothing */
    check_devices();
    snapshot_save(keep_now);
    CHECK(kvs.sets == 3 && slots_cleared == 0 && !snapshot_is_checked());
    network_is_active = true;
    check_devices();
    CHECK(snapshot_is_checked());
    CHECK(slots_cleared == ~((uint64_t)1 << 3));
    CHECK(bridge_device_get(3)->zone == 5 && bridge_device_get(3)->kind == BRIDGE_KIND_VALVE);
    CHECK(bridge_zone_get(5) != NULL && bridge_hot_water_get() != NULL);
    cloud_hot_water_write(40, 2);
    look();
    look();
    look();
    CHECK(kvs.sets == 3);

    /* A restart with another device in slot 3, or none: its zone goes. */
    for (uint8_t other = 0; other < 2u; other++) {
        fresh();
        slot_ids[3][4] = other ? 0x44 : 0x00;
        (void)snapshot_load();
        CHECK(bridge_device_get(3)->zone == 5);
        check_devices();
        CHECK(slots_cleared == ~(uint64_t)0 && bridge_device_get(3)->zone == 0);
    }

    /* Records of another version load nothing. */
    fresh();
    kvs.e[z].b[0] = 9;
    kvs.e[l].b[0] = 9;
    CHECK(snapshot_load() == 0 && bridge_zone_get(5) == NULL);
}

/* A start with nothing kept knows nothing: device 0 is a device like any
 * other. What is learned then loads again after a restart. */
static void test_first_start(void) {
    struct bridge_system_missing w;
    uint8_t                    hot;
    memset(&kvs, 0, sizeof kvs);
    system_heats_set(0, 0);
    system_hot_water_device_set(0);
    device_demand_set(0, 0);
    CHECK_EQ(snapshot_load(), 0);
    check_devices();
    CHECK(!bridge_device_drives_get(0) && !bridge_system_hot_water_device_get(&hot));
    CHECK_EQ(bridge_device_get(0)->demand, BRIDGE_DEMAND_NONE);
    CHECK(bridge_system_missing_get(&w) && w.home && w.devices == 0);
    snapshot_save(1);
    CHECK_EQ(snapshot_load(),
             SNAPSHOT_LOADED_ZONES | SNAPSHOT_LOADED_LAYOUT | SNAPSHOT_LOADED_SYSTEM);
    check_devices();
}

/* A value that never stops changing costs the first writes, then one an
 * hour. An edit does not wait for either. */
static void test_keep_wear(void) {
    fresh();
    memset(&kvs, 0, sizeof kvs);
    memset(slot_ids, 0, sizeof slot_ids);
    keep_now = 0xFFFFFFFFu - 3600000u; /* the tick count starts again on the way */
    (void)snapshot_load();
    check_devices();
    snapshot_poll(keep_now);
    look();
    look();
    CHECK(kvs.sets == 3); /* the first write, all three */
    const unsigned looks = 24u * (3600000u / SNAPSHOT_LOOK_MS);
    for (unsigned i = 0; i < looks; i++) {
        slot_ids[1][0] = (uint8_t)(i / 2u); /* another value every minute */
        look();
    }
    CHECK(kvs.sets > 3u + SNAPSHOT_WRITES);
    CHECK(kvs.sets <= 2u + SNAPSHOT_WRITES + 24u + 1u);
    slot_ids[2][0]  = 1;
    unsigned before = kvs.sets;
    snapshot_save(keep_now);
    CHECK(kvs.sets == before + 1u && snapshot_is_saved());
    snapshot_save(keep_now);
    CHECK(kvs.sets == before + 1u);
}

/* The status page: every line whole, and nothing private on it. */
static size_t page_text(char *out, size_t max) {
    unsigned at = 0;
    size_t   n  = 0, k;
    char     b[STATUS_PAGE_LINE_MAX];
    while ((k = status_page_next(&at, b)) != 0) {
        CHECK(k == strlen(b) && b[k - 1u] == '\n' && k < sizeof b - 1u && n + k < max);
        memcpy(out + n, b, k + 1u);
        n += k;
    }
    return n;
}

static void test_status(void) {
    static char text[16384];
    fresh();
    memset(&kvs, 0, sizeof kvs);
    CHECK(page_text(text, sizeof text) > 0);
    CHECK(strstr(text, "Firmware: abc1234, beside its own server\n"));
    CHECK(strstr(text, "not the latest changes yet") || strstr(text, "flash: everything"));
    CHECK(strstr(text, "Running for: 2 days 3 h 6 min\n"));
    CHECK(strstr(text, "no device has reported yet"));
    struct msg m = {0};
    tlv(&m, 0x40A0, 10, 1);
    request(&m, 0x03, "d/VA1234567890/sen", NULL, NULL, 0);
    up(3, &m, 1);
    request(&m, 0x03, "h/424242/z/5/act", NULL, NULL, 0);
    up(3, &m, 2);
    (void)zone_add(5, "Nursery");
    (void)zone_measuring_set(5, 3);
    system_offset_set(3, -50);
    system_heats_set(7, 0);
    request(&m, 0x03, "d/RU1234567890/sen", NULL, NULL, 0);
    up(7, &m, 2);
    system_hot_water_device_set(7);
    (void)page_text(text, sizeof text);
    CHECK(strstr(text, "  3: valve, zone 5 (measures it), offset -0.50 C, not heard since the bridge started\n"));
    device_heard(3, 1000);
    uptime_s = 1000 + 3600 + 125;
    (void)page_text(text, sizeof text);
    CHECK(strstr(text, "  3: valve, zone 5 (measures it), offset -0.50 C, heard 1 h 2 min ago\n"));
    CHECK(strstr(text, "  7: wall thermostat, no zone"));
    CHECK(strstr(text, "Drives the boiler: device 7\n"));
    CHECK(strstr(text, "Drives the hot water: device 7\n"));
    CHECK(strstr(text, "Home number: known\n"));
    CHECK(!strstr(text, "424242") && !strstr(text, "VA12") && !strstr(text, "Nursery"));

    /* The request, in pieces; only GET / gets the page. */
    static const char          ask[] = "GET / HTTP/1.1\r\nHost: b\r\n\r\n";
    struct status_page_request r     = {0};
    for (size_t i = 0; i < sizeof ask - 1u; i++) {
        CHECK(status_page_input(&r, (const uint8_t *)ask + i, 1) == (i == sizeof ask - 2u));
    }
    CHECK(!r.other && strstr(status_page_header(&r), "200 OK"));
    static const char *const other[] = {
        "GET /favicon.ico HTTP/1.1\r\n\r\n", "POST / HTTP/1.1\r\n\r\n", "\r\n\r\n"};
    for (size_t i = 0; i < 3u; i++) {
        r = (struct status_page_request){0};
        CHECK(status_page_input(&r, (const uint8_t *)other[i], strlen(other[i])));
        CHECK(r.other && strstr(status_page_header(&r), "404"));
    }
}

/* What running with no server needs (bridge/model/system.h). */
static const uint8_t learn_tok[4] = {4, 3, 2, 1};

static void device_document(uint8_t slot, const char *path, struct msg *m) {
    struct msg q = {0};
    request(&q, 0x01, path, NULL, learn_tok, 4);
    up(slot, &q, 7);
    answer(m, learn_tok, 4);
    down(slot, m);
}

static void test_learn(void) {
    struct bridge_system_missing w;
    int16_t                    c100;
    uint16_t                   id;
    struct msg                 m = {0};
    fresh();
    CHECK(bridge_system_missing_get(&w) && w.devices == 0 && w.home && !w.circuit);

    /* A valve and a wall thermostat in zone 5, heard by their reports. */
    request(&m, 0x03, "d/VA1234567890/sen", NULL, NULL, 0);
    up(3, &m, 1);
    request(&m, 0x03, "d/RU1234567890/sen", NULL, NULL, 0);
    up(4, &m, 1);
    CHECK(bridge_system_missing_get(&w) && w.devices == 2 && w.home && w.circuit && !w.circuit_long);
    CHECK(w.zone == 1u << 3 && w.offset == (1u << 3 | 1u << 4) && w.interface == 1u << 4);
    CHECK(w.measuring == 0);

    /* The home from a path; a document's replaces it, and stays. */
    request(&m, 0x03, "h/77/z/5/act", NULL, NULL, 0);
    up(3, &m, 2);
    CHECK(bridge_system_missing_get(&w) && !w.home && w.zone == 0);
    uint8_t s[SYSTEM_SAVE_LEN];
    system_save(s);
    CHECK(s[1] == 1 && s[2] == 77);

    /* The valve's document: its offset is signed. Its 015d, 112, is not a
     * boiler's. */
    tlv(&m, 0x0143, 0, 1);
    tlv(&m, 0x0140, 0xFFBA, 2);
    tlv(&m, 0x015D, 112, 2);
    tlv(&m, 0x015C, 1234, 4);
    tlv(&m, 0x015E, 0x0505, 2);
    device_document(3, "d/VA1234567890/config", &m);
    CHECK(bridge_device_offset_get(3, &c100) && c100 == -70 && !bridge_device_interface_get(3, &id));
    request(&m, 0x03, "h/77/z/5/act", NULL, NULL, 0);
    up(3, &m, 3);
    system_save(s);
    CHECK(s[1] == 3 && s[2] == (1234 & 0xFF) && s[3] == 1234 >> 8);

    /* An empty write, a 2.03 and a later block teach nothing. */
    request(&m, 0x03, "d/config", NULL, NULL, 0);
    down(4, &m);
    tlv(&m, 0x0143, 0, 1);
    opt(&m, 27, 0x12); /* Block1 NUM 1 */
    request(&m, 0x03, "d/config", NULL, NULL, 0);
    down(4, &m);
    CHECK(!bridge_device_offset_get(4, &c100));

    /* The thermostat's: no offset set, and its interface. */
    tlv(&m, 0x0143, 0, 1);
    tlv(&m, 0x0140, 0, 1);
    tlv(&m, 0x015D, 71, 2);
    tlv(&m, 0x015E, 0x0305, 2);
    request(&m, 0x03, "d/config", NULL, NULL, 0);
    down(4, &m);
    CHECK(bridge_device_offset_get(4, &c100) && c100 == 0);
    CHECK(bridge_device_interface_get(4, &id) && id == 71);

    /* Its report changes the interface, but not to one that is none. 200 is one that drives nothing,
     * and is kept, to be handed back. */
    static const uint16_t none[] = {0, 112, 0x7FFF};
    for (unsigned i = 0; i < 3u; i++) {
        tlv(&m, 0x015D, none[i], 2);
        request(&m, 0x03, "h/1234/hvac/codes", NULL, NULL, 0);
        up(4, &m, 4);
        CHECK(bridge_device_interface_get(4, &id) && id == 71);
    }
    tlv(&m, 0x015D, 200, 2);
    request(&m, 0x03, "h/1234/hvac/codes", NULL, NULL, 0);
    up(4, &m, 4);
    CHECK(bridge_device_interface_get(4, &id) && id == 200);
    tlv(&m, 0x015D, 80, 1);
    request(&m, 0x03, "h/1234/hvac/codes", NULL, NULL, 0);
    up(4, &m, 5);
    CHECK(bridge_device_interface_get(4, &id) && id == 80);

    /* The circuit: one that goes on in more blocks is not kept. */
    CHECK(bridge_system_missing_get(&w) && w.circuit);
    tlv(&m, 0x2040, 4800, 2);
    opt(&m, 23, 0x0B); /* Block2 NUM 0, more, 128 */
    device_document(4, "h/1234/c/1/config", &m);
    CHECK(bridge_system_missing_get(&w) && w.circuit && w.circuit_long);
    tlv(&m, 0x2040, 4800, 2);
    opt(&m, 23, 0x03);
    device_document(4, "h/1234/c/1/config", &m);
    /* Reading it, the thermostat drives a boiler. Its document had no record of the
     * hot water, so it switches none. */
    CHECK(!bridge_system_missing_get(&w) && w.devices == 2 && !w.circuit && !w.circuit_long);
    CHECK(!w.source && !w.hot_water && bridge_device_drives_get(4));
    tlv(&m, 0x0143, 0, 1);
    tlv(&m, 0x015D, 80, 2);
    tlv(&m, 0x015E, 0x0305, 2);
    request(&m, 0x03, "d/config", NULL, NULL, 0);
    down(4, &m);
    uint8_t hot = 0;
    CHECK(bridge_system_hot_water_device_get(&hot) && hot == BRIDGE_DEVICE_NONE);
    CHECK(!bridge_system_missing_get(&w));
    system_save(s);
    const uint8_t *r = s + SYSTEM_SAVE_HEAD; /* the thermostat's */
    CHECK(r[0] == 4 && r[1] == 80 && r[6] == 5 && r[22] == 1 && r[23] == 5 && r[24] == 0x20
          && r[27] == 0x12);

    /* A record that does not hold together changes nothing. */
    uint8_t s2[SYSTEM_SAVE_LEN];
    static const struct {
        size_t  at;
        uint8_t v;
    } bad[] = {{7, BRIDGE_DEVICES_MAX}, /* controls the hot water */
               {SYSTEM_SAVE_HEAD, BRIDGE_DEVICES_MAX},
               {SYSTEM_SAVE_HEAD + 2u, 0x7F + 1}, /* the interface */
               {SYSTEM_SAVE_HEAD + 4u, 0xFF}, /* the hot water's limit */
               {SYSTEM_SAVE_HEAD + 5u, 0xFF},
               {SYSTEM_SAVE_HEAD + 22u, 0}, /* a document of no circuit */
               {SYSTEM_SAVE_HEAD + 23u, SYSTEM_CIRCUIT_MAX + 1u}};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        memcpy(s2, s, sizeof s);
        s2[bad[i].at] = bad[i].v;
        CHECK(!system_load(s2, sizeof s2));
    }
    CHECK(!system_load(s, sizeof s - 1u));
    CHECK(bridge_device_interface_get(4, &id) && id == 80);

    /* The slot goes to another device. */
    system_device_clear(3);
    system_device_clear(4);
    CHECK(!bridge_device_offset_get(3, &c100) && !bridge_device_interface_get(4, &id));
    CHECK(system_load(s, sizeof s) && bridge_device_offset_get(3, &c100) && c100 == -70);
    CHECK(bridge_device_interface_get(4, &id) && id == 80);
    system_save(s2);
    CHECK(memcmp(s, s2, sizeof s) == 0);

    /* A removed device is not missed. */
    device_zone_set(61, 0, BRIDGE_KIND_VALVE);
    CHECK(!bridge_system_missing_get(&w) && w.devices == 2);
}

/* A report with the temperature and the one before the offset. */
static void reads(uint8_t slot, const char *path, unsigned with, unsigned without) {
    struct msg m = {0};
    tlv(&m, 0x012D, with, 2);
    tlv(&m, 0x012E, without, 2);
    request(&m, 0x03, path, NULL, NULL, 0);
    up(slot, &m, 1);
}

/* The offset from the device's own readings. */
static void test_learn_offset(void) {
    int16_t    c100;
    struct msg m = {0};
    fresh();
    /* Three that agree on a tenth, each 0.01 to 0.03 C off. */
    reads(3, "d/VA1234567890/sen", 2000, 2157);
    reads(3, "d/VA1234567890/sen", 2010, 2172);
    CHECK(!bridge_device_offset_get(3, &c100));
    reads(3, "d/VA1234567890/sen", 2020, 2180);
    CHECK(bridge_device_offset_get(3, &c100) && c100 == -160);
    /* One that does not fit a tenth counts for nothing; one that differs
     * starts again. */
    reads(4, "d/VA1234567891/sen", 2180, 2000);
    reads(4, "d/VA1234567891/sen", 2185, 2000);
    reads(4, "d/VA1234567891/sen", 2180, 2000);
    reads(4, "d/VA1234567891/sen", 2000, 2000);
    reads(4, "d/VA1234567891/sen", 2000, 2001);
    CHECK(!bridge_device_offset_get(4, &c100));
    reads(4, "d/VA1234567891/sen", 2003, 2000);
    CHECK(bridge_device_offset_get(4, &c100) && c100 == 0);
    /* The document's, and a change of it in the readings. */
    tlv(&m, 0x0143, 0, 1);
    tlv(&m, 0x0140, 0x00B4, 2);
    request(&m, 0x03, "d/config", NULL, NULL, 0);
    down(4, &m);
    CHECK(bridge_device_offset_get(4, &c100) && c100 == 180);
    for (unsigned i = 0; i < 3u; i++) {
        reads(4, "d/VA1234567891/sen", 2100, 2000);
    }
    CHECK(bridge_device_offset_get(4, &c100) && c100 == 100);
    /* A sensor's do not tell it. */
    for (unsigned i = 0; i < 5u; i++) {
        reads(5, "d/SU1234567892/sen", 2000, 2000);
    }
    CHECK(!bridge_device_offset_get(5, &c100));
    /* A device that holds no document has none, unless it is known. */
    request(&m, 0x01, "d/SU1234567892/config", NULL, NULL, 0);
    up(5, &m, 2);
    CHECK(bridge_device_offset_get(5, &c100) && c100 == 0 && system_is_blank(5));
    request(&m, 0x01, "d/VA1234567891/config", NULL, NULL, 0);
    up(4, &m, 2);
    CHECK(bridge_device_offset_get(4, &c100) && c100 == 100);
}

/* The hot water is zone 0 on the air (PROTOCOL.md:376). */
static void test_learn_hot_water(void) {
    struct msg m = {0};
    uint8_t    hot;
    fresh();
    /* The thermostat that drives the boiler reads its own document each
     * hour, and nothing is asked for zone 0: there is none. */
    request(&m, 0x03, "d/RU1234567890/sen", NULL, NULL, 0);
    up(4, &m, 1);
    request(&m, 0x03, "h/7/c/1/act", NULL, NULL, 0);
    up(4, &m, 1);
    CHECK(bridge_device_drives_get(4) && bridge_device_get(4)->zone == 0);
    opt(&m, 4, 1);
    request(&m, 0x01, "d/RU1234567890/config", NULL, NULL, 0);
    up(4, &m, 10);
    CHECK(!bridge_system_hot_water_device_get(&hot));
    opt(&m, 4, 1);
    request(&m, 0x01, "d/RU1234567890/config", NULL, NULL, 0);
    up(4, &m, 10u + SYSTEM_CYCLE_S);
    CHECK(bridge_system_hot_water_device_get(&hot) && hot == BRIDGE_DEVICE_NONE);
    /* A request for it tells otherwise, and no zone of its number is made. */
    request(&m, 0x03, "h/7/z/0/act", NULL, NULL, 0);
    up(4, &m, 5000);
    CHECK(bridge_system_hot_water_device_get(&hot) && hot == 4);
    CHECK(bridge_device_get(4)->zone == 0 && bridge_zone_get(EXCHANGE_HOT_WATER) == NULL);
    /* The cloud's write, then a command to its device as lid=0. */
    cloud_hot_water_write(4, 0);
    CHECK(bridge_hot_water_get() && bridge_hot_water_get()->on);
    CHECK(exchange_command_send(0, BRIDGE_COMMAND_HOT_WATER, 0, 0, 5001) && sent.n == 1);
    CHECK(memmem(sent.b, sent.len, "lid=0", 5) != NULL);
    /* A zone it only heats, role 02, is not the one it is in. */
    tlv(&m, 0x0143, 0, 1);
    tlv(&m, 0x015E, 0x0D00, 2);
    tlv(&m, 0x015E, 0x0202, 2);
    tlv(&m, 0x015E, 0x0B03, 2);
    request(&m, 0x03, "d/config", NULL, NULL, 0);
    down(4, &m);
    CHECK_EQ(bridge_device_get(4)->zone, 3);
}

static void hot_water_report(uint8_t slot, uint32_t t) {
    struct msg m = {0};
    request(&m, 0x03, "h/7/z/0/act", NULL, NULL, 0);
    up(slot, &m, t);
}

/* One device switches the hot water, and another may be there to control it
 * from, in whichever order they are heard. */
static void test_hot_water_roles(void) {
    static const char *const other[] = {"d/SU1234567891/sen", "d/RU1234567891/sen"};
    struct msg               m       = {0};
    uint8_t                  hot;
    for (unsigned i = 0; i < 4u; i++) {
        const uint8_t first = i & 1u ? 4 : 5;
        fresh();
        request(&m, 0x03, "d/BP1234567890/sen", NULL, NULL, 0);
        up(4, &m, 1);
        request(&m, 0x03, other[i / 2u], NULL, NULL, 0);
        up(5, &m, 1);
        hot_water_report(first, 1);
        hot_water_report((uint8_t)(9u - first), 1);
        CHECK(bridge_system_hot_water_device_get(&hot) && hot == 4);
        CHECK_EQ(bridge_system_hot_water_control_get(), 5);
        hot_water_report(5, 2);
        CHECK(bridge_system_hot_water_device_get(&hot) && hot == 4);
        /* A command goes to the one that switches it. */
        cloud_hot_water_write(4, 0);
        CHECK(exchange_command_send(0, BRIDGE_COMMAND_HOT_WATER, 0, 0, 3) && sent.iid[7] == 4);
        /* The one to control it from leaves: the hot water stays. */
        system_device_clear(5);
        CHECK_EQ(bridge_system_hot_water_control_get(), BRIDGE_DEVICE_NONE);
        CHECK(bridge_system_hot_water_device_get(&hot) && hot == 4);
    }
    /* A sensor alone switches nothing: what does is not known. */
    fresh();
    request(&m, 0x03, other[0], NULL, NULL, 0);
    up(5, &m, 1);
    hot_water_report(5, 1);
    CHECK(!bridge_system_hot_water_device_get(&hot));
    CHECK_EQ(bridge_system_hot_water_control_get(), 5);
    /* Its document puts it in a zone: it is no longer that one. */
    tlv(&m, 0x0143, 0, 1);
    tlv(&m, 0x015E, 0x0503, 2);
    request(&m, 0x03, "d/config", NULL, NULL, 0);
    down(5, &m);
    CHECK(bridge_system_hot_water_control_get() == BRIDGE_DEVICE_NONE
          && bridge_device_get(5)->zone == 3);
}

/* Whether its document says that it heats the zone. False if not all of that is known. */
static bool heated_by(uint8_t dev, uint8_t zone, bool *heated) {
    uint32_t   slots;
    const bool known = bridge_device_zones_heated_get(dev, &slots);
    size_t     i     = 0;
    while (i < BRIDGE_ZONES_MAX
           && (!bridge_zone_slot_get(i)->used || bridge_zone_slot_get(i)->zone != zone)) {
        i++;
    }
    CHECK(i < BRIDGE_ZONES_MAX);
    *heated = slots >> i & 1u;
    return known || *heated;
}

/* A document of a heat source: a record for each zone: its role, then its number. */
static void source_document(uint8_t slot, const uint8_t *roles, size_t n) {
    struct msg m = {0};
    tlv(&m, 0x0143, 0, 1);
    for (size_t i = 0; i + 1u < n; i += 2u) {
        tlv(&m, 0x015E, (uint32_t)(roles[i] << 8 | roles[i + 1u]), 2);
    }
    request(&m, 0x03, "d/config", NULL, NULL, 0);
    down(slot, &m);
}
#define SOURCE_DOCUMENT(slot, ...) \
    source_document(slot, (const uint8_t[]){__VA_ARGS__}, sizeof(const uint8_t[]){__VA_ARGS__})

/* Which zones a receiver heats: its document has a record for each. */
static void test_learn_heated(void) {
    struct bridge_system_missing w;
    struct msg                   m = {0};
    bool                         heated;
    uint8_t                      s[SYSTEM_SAVE_LEN], s2[SYSTEM_SAVE_LEN];
    fresh();
    request(&m, 0x03, "d/BP1234567890/sen", NULL, NULL, 0);
    up(4, &m, 1);
    CHECK(bridge_system_missing_get(&w) && w.source && !w.zone && !w.offset && w.circuit
          && w.interface == 0x10u);
    cloud_zone_write(1, 2, 0);
    cloud_zone_write(2, 3, 0);
    request(&m, 0x03, "h/7/c/1/act", NULL, NULL, 0);
    up(4, &m, 1);
    CHECK(bridge_system_missing_get(&w) && !w.source);
    CHECK(!heated_by(4, 2, &heated) && !heated);
    SOURCE_DOCUMENT(4, 0x0D, 0, 0x02, 2);
    CHECK(heated_by(4, 2, &heated) && heated);
    CHECK(heated_by(4, 3, &heated) && !heated);
    CHECK_EQ(bridge_device_get(4)->zone, 0);
    system_save(s);
    /* A valve's says nothing of it. */
    SOURCE_DOCUMENT(2, 0x0D, 3);
    CHECK(heated_by(4, 2, &heated) && heated);
    /* The server has it heat none now, and that is known. */
    SOURCE_DOCUMENT(4, 0x0D, 0);
    CHECK(heated_by(4, 2, &heated) && !heated);
    /* The server has it heat the other one instead. */
    SOURCE_DOCUMENT(4, 0x02, 3);
    CHECK(heated_by(4, 3, &heated) && heated);
    CHECK(heated_by(4, 2, &heated) && !heated);
    /* A second thermostat heats its own zone: that says nothing of the first one's. */
    request(&m, 0x03, "d/RU1234567895/sen", NULL, NULL, 0);
    up(5, &m, 2);
    SOURCE_DOCUMENT(5, 0x03, 2);
    CHECK(heated_by(4, 3, &heated) && heated);
    CHECK(heated_by(4, 2, &heated) && !heated);
    /* A zone that the model gets later. */
    SOURCE_DOCUMENT(4, 0x02, 3, 0x02, 9);
    CHECK(heated_by(4, 2, &heated) && !heated);
    CHECK(heated_by(4, 3, &heated) && heated);
    zone_add(9, "Attic");
    CHECK(heated_by(4, 9, &heated) && heated);
    /* More than can be kept: what it does not heat is not known. */
    uint8_t many[2u * (SYSTEM_HEATED_MAX + 1u)];
    for (unsigned i = 0; i < sizeof many; i++) {
        many[i] = i & 1u ? (uint8_t)(20u + i / 2u) : 0x02;
    }
    many[1] = 3;
    source_document(4, many, sizeof many);
    CHECK(heated_by(4, 3, &heated) && heated && !heated_by(4, 2, &heated));
    /* What it asks and tells of a zone it heats puts it in none. */
    request(&m, 0x01, "h/7/z/2/s", NULL, NULL, 0);
    up(4, &m, 2);
    request(&m, 0x03, "h/7/z/2/act", NULL, NULL, 0);
    up(4, &m, 2);
    CHECK(bridge_device_get(4)->zone == 0 && bridge_zone_get(2)->measuring != 4);
    /* Kept over a restart, and gone with the device. */
    CHECK(system_load(s, sizeof s) && heated_by(4, 2, &heated) && heated
          && heated_by(4, 3, &heated) && !heated);
    system_save(s2);
    CHECK(memcmp(s, s2, sizeof s) == 0);
    /* Another drives a boiler too, with a circuit of its own. */
    request(&m, 0x03, "d/RU1234567895/sen", NULL, NULL, 0);
    up(5, &m, 3);
    request(&m, 0x03, "h/7/c/2/act", NULL, NULL, 0);
    up(5, &m, 3);
    CHECK(bridge_device_drives_get(4) && bridge_device_drives_get(5));
    system_device_clear(4);
    CHECK(!heated_by(4, 2, &heated) && !heated);
    up(5, &m, 4);
    request(&m, 0x03, "h/7/c/2/act", NULL, NULL, 0);
    up(5, &m, 4);
    CHECK(bridge_device_drives_get(5) && system_circuit_number_get(5) == 2);
}

/* Its zones are learned also from a document seen before it spoke of a circuit, and apart from
 * another's. */
static void test_learn_heated_order(void) {
    struct msg m = {0};
    bool       heated;
    for (uint8_t last = 4; last <= 5; last++) {
        fresh();
        cloud_zone_write(1, 2, 0);
        cloud_zone_write(2, 3, 0);
        request(&m, 0x03, "d/BP1234567890/sen", NULL, NULL, 0);
        up(4, &m, 1);
        request(&m, 0x03, "d/RU1234567895/sen", NULL, NULL, 0);
        up(5, &m, 1);
        SOURCE_DOCUMENT(last == 5 ? 4 : 5, 0x02, last == 5 ? 2 : 3);
        SOURCE_DOCUMENT(last, 0x02, last == 5 ? 3 : 2);
        request(&m, 0x03, "h/7/c/1/act", NULL, NULL, 0);
        up(4, &m, 2);
        CHECK(heated_by(4, 2, &heated) && heated && heated_by(4, 3, &heated) && !heated);
        CHECK(heated_by(5, 3, &heated) && heated && heated_by(5, 2, &heated) && !heated);
    }
}

/* The circuit's number, before its document was seen. */
static void test_learn_circuit(void) {
    const uint8_t *doc;
    size_t         n;
    uint8_t        s[SYSTEM_SAVE_LEN];
    struct msg     m = {0};
    fresh();
    CHECK_EQ(system_circuit_number_get(4), 0);
    request(&m, 0x03, "h/7/c/3/act", NULL, NULL, 0);
    up(4, &m, 1);
    CHECK(system_circuit_number_get(4) == 3 && bridge_device_circuit_get(4, &doc, &n) == 0 && n == 0);
    system_save(s);
    CHECK(system_load(s, sizeof s) && system_circuit_number_get(4) == 3);
    tlv(&m, 0x2040, 4800, 2);
    device_document(4, "h/7/c/3/config", &m);
    CHECK(bridge_device_circuit_get(4, &doc, &n) == 3 && n == 5u);
    request(&m, 0x03, "h/7/c/2/act", NULL, NULL, 0); /* a lower one: the document is not its */
    up(4, &m, 2);
    CHECK(system_circuit_number_get(4) == 2 && bridge_device_circuit_get(4, &doc, &n) == 0);
}

/* When it is logged, and the lists in it. */
static void test_learn_log(void) {
    struct bridge_system_missing w;
    struct msg                 m = {0};
    fresh();
    uint32_t t = 0xFFFFFF00u; /* the clock wraps on the way */
    CHECK(!system_missing_is_due(t, &w) && !system_missing_is_due(t + SYSTEM_LOOK_MS - 1u, &w));
    CHECK(system_missing_is_due(t += SYSTEM_LOOK_MS, &w) && w.devices == 0);
    CHECK(!system_missing_is_due(t += SYSTEM_LOOK_MS, &w));
    request(&m, 0x03, "d/VA1234567890/sen", NULL, NULL, 0);
    up(3, &m, 1);
    CHECK(!system_missing_is_due(t + 1u, &w));
    CHECK(system_missing_is_due(t += SYSTEM_LOOK_MS, &w) && w.devices == 1);
    unsigned quiet = 0;
    while (!system_missing_is_due(t += SYSTEM_LOOK_MS, &w) && quiet < 100u) {
        quiet++;
    }
    CHECK_EQ(quiet, SYSTEM_LOOKS - 1u);

    char l[16];
    system_slots_format(0, l, sizeof l);
    CHECK(strcmp(l, "none") == 0);
    system_slots_format(1u << 3 | (uint64_t)1 << 63, l, sizeof l);
    CHECK(strcmp(l, "3 63") == 0);
    system_slots_format(~(uint64_t)0, l, sizeof l);
    CHECK(strcmp(l, "0 1 2 3 4 ...") == 0);
}

/* Only the first block of a device's document is read: a later one starts
 * in the middle of a record (review finding, 2026-12-21). */
static void test_config_blocks(void) {
    fresh();
    struct msg m = {0};
    request(&m, 0x03, "d/VA1234567890/sen", NULL, NULL, 0);
    up(3, &m, 1);
    tlv(&m, 0x015E, 0x0104, 2);
    request(&m, 0x03, "d/config", NULL, NULL, 0);
    down(3, &m);
    CHECK_EQ(bridge_device_get(3)->zone, 4);
    /* The cloud's write, block 3 (Block1 NUM 3), holding bytes that read as
     * a zone record for zone 5: not taken. */
    struct coap_writer w;
    uint8_t            body[] = {0x01, 0x5E, 0x02, 0x01, 0x05};
    uint8_t            blk[1] = {(uint8_t)(3u << 4 | 0x08u | 0x03u)}; /* NUM 3, more, 128 B */
    coap_begin(&w, m.b, sizeof m.b, 0, 0x03, 0x2222, (const uint8_t *)"", 0);
    coap_option(&w, 11, "d", 1);
    coap_option(&w, 11, "config", 6);
    coap_option(&w, 27, blk, 1);
    coap_payload(&w, body, sizeof body);
    CHECK(!w.overflow);
    m.len = w.len;
    down(3, &m);
    CHECK_EQ(bridge_device_get(3)->zone, 4);
    /* The answer to its own read, block 2 (Block2 NUM 2): not taken. */
    request(&m, 0x01, "d/VA1234567890/config", NULL, (const uint8_t *)"\x0A\x0B", 2);
    up(3, &m, 2);
    uint8_t b2[1] = {(uint8_t)(2u << 4 | 0x08u | 0x03u)};
    coap_begin(&w, m.b, sizeof m.b, 2, 0x45, 0x3333, (const uint8_t *)"\x0A\x0B", 2);
    coap_option(&w, 23, b2, 1);
    coap_payload(&w, body, sizeof body);
    m.len = w.len;
    down(3, &m);
    CHECK_EQ(bridge_device_get(3)->zone, 4);
    /* Block 0 with the record: taken. */
    request(&m, 0x01, "d/VA1234567890/config", NULL, (const uint8_t *)"\x0C", 1);
    up(3, &m, 3);
    uint8_t b0[1] = {0x08u | 0x03u};
    coap_begin(&w, m.b, sizeof m.b, 2, 0x45, 0x3334, (const uint8_t *)"\x0C", 1);
    coap_option(&w, 23, b0, 1);
    coap_payload(&w, body, sizeof body);
    m.len = w.len;
    down(3, &m);
    CHECK_EQ(bridge_device_get(3)->zone, 5);
}

/* A zone push to the bridge, in the order the devices write it
 * (freedo docs/PROTOCOL.md:2670). */
static void push_s(uint8_t slot, uint8_t zone, uint8_t overlay, int16_t c100, uint32_t t) {
    struct msg m = {0};
    char       q[8];
    uint8_t    a[16];
    snprintf(q, sizeof q, "lid=%u", (unsigned)zone);
    if (overlay) {
        tlv(&m, 0x6280, (uint16_t)c100, 2);
    }
    tlv(&m, 0x6240, overlay, 1);
    if (overlay) {
        tlv(&m, 0x6260, 1, 1);
    }
    tlv(&m, 0x6200, 1700, 2);
    tlv(&m, 0x61E0, 1, 1);
    tlv(&m, 0x6160, 1, 1);
    tlv(&m, 0x6180, 0, 1);
    tlv(&m, 0x6020, 1, 1);
    tlv(&m, 0x62E0, 0, 1);
    request(&m, 0x03, "z/s", q, NULL, 0);
    addr(a, slot);
    exchange_push_receive(a, m.b, m.len, t);
}

static void acts(uint8_t slot, const char *path, uint32_t t) {
    struct msg m = {0};
    tlv(&m, 0x40A0, 0, 1);
    request(&m, 0x03, path, NULL, NULL, 0);
    up(slot, &m, t);
}

/* What the zone's owner pushes to the bridge fills the model. */
static void test_push(void) {
    fresh();
    struct msg m = {0};
    request(&m, 0x03, "d/VA1234567890/sen", NULL, NULL, 0);
    up(4, &m, 1);
    acts(4, "h/1234/z/6/act", 1);
    push_s(4, 6, 2, 2150, 2);
    const struct bridge_zone *r = bridge_zone_get(6);
    CHECK(r && r->target_c100 == 2150);
    CHECK(exchange_command_send(6, BRIDGE_COMMAND_TARGET, 2200, 0, 3)); /* the block is known */
    /* Another device of the zone, or one the list does not have: not read. */
    fresh();
    acts(4, "h/1234/z/6/act", 1);
    push_s(5, 6, 2, 2300, 4);
    push_s(62, 6, 2, 2300, 4);
    CHECK(!exchange_command_send(6, BRIDGE_COMMAND_TARGET, 2200, 0, 5) && exchange_counts()->pushes == 0);
    /* The measures. */
    request(&m, 0x03, "d/VA1234567890/sen", NULL, NULL, 0);
    up(4, &m, 6);
    acts(4, "h/1234/z/6/act", 6);
    uint8_t a[16];
    addr(a, 4);
    tlv(&m, 0x4060, 1985, 2);
    tlv(&m, 0x40A0, 42, 1);
    tlv(&m, 0x0135, 500, 2);
    request(&m, 0x03, "z/p", "lid=6", NULL, 0);
    exchange_push_receive(a, m.b, m.len, 7);
    r = bridge_zone_get(6);
    CHECK(r && r->zone_temp_c100 == 1985 && r->demand == 42);
    /* Bad zones. */
    push_s(4, 0, 2, 2300, 8);
    memset(&m, 0, sizeof m);
    request(&m, 0x03, "z/s", "id=6", NULL, 0);
    exchange_push_receive(a, m.b, m.len, 8);
    CHECK_EQ(exchange_counts()->pushes, 1);
}

/* The bridge's empty answer to an owner's read with no server changes
 * nothing, in the device or here. */
static void test_empty_state(void) {
    fresh();
    cloud_zone_write(5, 3, 0);
    struct msg m = {0};
    request(&m, 0x01, "h/1234/z/3/s", NULL, (const uint8_t *)"\x01\x02", 2);
    up(5, &m, 10);
    struct coap_writer w;
    coap_begin(&w, m.b, sizeof m.b, 2, 0x45, 0x1234, (const uint8_t *)"\x01\x02", 2);
    m.len = w.len;
    down(5, &m);
    CHECK(exchange_command_send(3, BRIDGE_COMMAND_TARGET, 2150, 0, 11) && sent.n == 1);
}

static void sent_ids(uint16_t *mid, uint8_t tok[4]) {
    struct coap_msg m;
    CHECK(coap_parse(sent.b, sent.len, &m) && m.tkl == 4u);
    *mid = m.mid;
    memcpy(tok, m.token, 4);
}

static bool answer_code(uint8_t slot, uint16_t mid, uint8_t code, uint32_t t) {
    uint8_t a[16], b[4] = {0x60, code, (uint8_t)(mid >> 8), (uint8_t)mid};
    addr(a, slot);
    return exchange_reply_receive(a, b, sizeof b, t);
}

static void test_resend(void) {
    fresh();
    cloud_zone_write(5, 3, 0);
    CHECK(exchange_command_send(3, BRIDGE_COMMAND_TARGET, 2150, 0, 100) && sent.n == 1);
    uint8_t  first[128];
    size_t   fl = sent.len;
    uint16_t mid, mid2;
    uint8_t  tok[4];
    memcpy(first, sent.b, fl);
    /* The same message at 10, 30, 70 and 150 s, then no more. */
    static const uint16_t at[] = {110, 130, 170, 250};
    for (unsigned t = 101, n = 0; t < 600; t++) {
        exchange_poll(t, false);
        n += n < 4u && t == at[n];
        CHECK_EQ(sent.n, 1u + n);
        CHECK(sent.len == fl && memcmp(sent.b, first, fl) == 0);
        CHECK_EQ(exchange_counts()->given_up, t >= 330u);
    }
    /* An answer ends it, also one to a repeat. */
    CHECK(exchange_command_send(3, BRIDGE_COMMAND_TARGET, 2200, 0, 700) && sent.n == 6);
    exchange_poll(710, false);
    CHECK_EQ(sent.n, 7);
    sent_ids(&mid, tok);
    CHECK(answer_code(5, mid, 0x44, 711));
    exchange_poll(900, false);
    CHECK_EQ(sent.n, 7);
    /* Only the newest goes again; the first one's late answer does not end
     * it. */
    CHECK(exchange_command_send(3, BRIDGE_COMMAND_TARGET, 1800, 0, 1000));
    sent_ids(&mid, tok);
    CHECK(exchange_command_send(3, BRIDGE_COMMAND_TARGET, 1900, 0, 1001) && sent.n == 9);
    sent_ids(&mid2, tok);
    CHECK(answer_code(5, mid, 0x44, 1002));
    exchange_poll(1011, false);
    CHECK_EQ(sent.n, 10);
    sent_ids(&mid, tok);
    CHECK_EQ(mid, mid2);
    /* 5.03, reading its configuration: a new message at the next turn. */
    CHECK(answer_code(5, mid, 0xA3, 1012));
    exchange_poll(1031, false);
    CHECK_EQ(sent.n, 11);
    sent_ids(&mid2, tok);
    CHECK(mid2 != mid);
    /* The owner's older block meanwhile is not taken; its dial is. */
    push_s(5, 3, 2, 1800, 1032);
    CHECK_EQ(bridge_zone_get(3)->target_c100, 2000);
    exchange_poll(1071, false);
    CHECK_EQ(sent.n, 12);
    struct msg m = {0};
    tlv(&m, 0x6280, 2300, 2);
    tlv(&m, 0x6240, 2, 1);
    request(&m, 0x03, "h/1234/z/3/overlay", NULL, NULL, 0);
    up(5, &m, 1072);
    CHECK_EQ(bridge_zone_get(3)->target_c100, 2300);
    exchange_poll(1500, false);
    CHECK_EQ(sent.n, 12);
    /* So does the server's own write. */
    CHECK(exchange_command_send(3, BRIDGE_COMMAND_TARGET, 1900, 0, 1600) && sent.n == 13);
    cloud_zone_write(5, 3, 0);
    exchange_poll(1700, false);
    CHECK_EQ(sent.n, 13);
    /* A refusal gives it up at once; a full radio queue only waits. */
    CHECK(exchange_command_send(3, BRIDGE_COMMAND_TARGET, 1900, 0, 1800) && sent.n == 14);
    sent.refuse = true;
    exchange_poll(1810, false);
    sent.refuse = false;
    exchange_poll(1820, false);
    CHECK_EQ(sent.n, 15);
    sent_ids(&mid, tok);
    CHECK(answer_code(5, mid, 0x80, 1821) && exchange_counts()->given_up == 2u);
    exchange_poll(3000, false);
    CHECK_EQ(sent.n, 15);
}

/* The state of the hot water's last command, and whether its changes tell of it. */
static bool hot_state(enum bridge_command_state state, bool told) {
    CHECK_EQ(bridge_command_state_get(0), state);
    CHECK_EQ(bridge_command_state_get(0), exchange_command_state_get(0));
    return ((bridge_hot_water_changes_take() & BRIDGE_CHANGE_COMMAND) != 0) == told;
}

/* What became of a command, each way it can end. */
static void test_command_state(void) {
    struct msg m = {0};
    uint16_t   mid;
    uint8_t    tok[4];
    fresh();
    zone_hot_water_add();
    CHECK(hot_state(BRIDGE_COMMAND_NOT_KNOWN, false));
    CHECK_EQ(bridge_command_state_get(3), BRIDGE_COMMAND_NOT_KNOWN); /* no such zone */
    cloud_hot_water_write(0, 2);
    cloud_zone_write(1, 3, 0);
    CHECK(hot_state(BRIDGE_COMMAND_NOT_KNOWN, false));

    /* It arrives. An answer to the one before it says nothing. */
    CHECK(exchange_command_send(0, BRIDGE_COMMAND_HOT_WATER, 1, 0, 100));
    sent_ids(&mid, tok);
    CHECK(hot_state(BRIDGE_COMMAND_SENDING, true) && hot_state(BRIDGE_COMMAND_SENDING, false));
    CHECK(exchange_command_send(0, BRIDGE_COMMAND_HOT_WATER, 0, 0, 110));
    uint16_t mid2;
    sent_ids(&mid2, tok);
    CHECK(answer_code(0, mid, 0x44, 111));
    CHECK(hot_state(BRIDGE_COMMAND_SENDING, false));
    CHECK(answer_code(0, mid2, 0x44, 112) && hot_state(BRIDGE_COMMAND_ARRIVED, true));
    exchange_poll(2000, false);
    CHECK(hot_state(BRIDGE_COMMAND_ARRIVED, false));

    /* An empty answer says only that its answer follows. */
    CHECK(exchange_command_send(0, BRIDGE_COMMAND_HOT_WATER, 1, 0, 1000));
    sent_ids(&mid, tok);
    CHECK(answer_code(0, mid, 0, 1001) && hot_state(BRIDGE_COMMAND_SENDING, true));
    uint8_t sep[8] = {0x44, 0x44, 0x77, 0x01, tok[0], tok[1], tok[2], tok[3]}, from[16];
    addr(from, 0);
    CHECK(exchange_reply_receive(from, sep, sizeof sep, 1005));
    CHECK(hot_state(BRIDGE_COMMAND_ARRIVED, true));

    /* One that cannot be sent leaves the answer as it is. */
    sent.refuse = true;
    CHECK(!exchange_command_send(0, BRIDGE_COMMAND_HOT_WATER, 1, 0, 2001));
    sent.refuse = false;
    CHECK(hot_state(BRIDGE_COMMAND_ARRIVED, false));

    /* No answer. What the device says it is on then does not change that. */
    CHECK(exchange_command_send(0, BRIDGE_COMMAND_HOT_WATER, 0, 0, 3000));
    for (uint32_t t = 3000; t < 3230; t++) {
        exchange_poll(t, false);
        CHECK_EQ(bridge_command_state_get(0), BRIDGE_COMMAND_SENDING);
    }
    CHECK(hot_state(BRIDGE_COMMAND_SENDING, true));
    exchange_poll(3230, false);
    CHECK(hot_state(BRIDGE_COMMAND_GIVEN_UP, true) && hot_state(BRIDGE_COMMAND_GIVEN_UP, false));

    /* Refused; the hot water's changes do not tell of a zone's. */
    CHECK(exchange_command_send(0, BRIDGE_COMMAND_HOT_WATER, 0, 0, 4000));
    sent_ids(&mid, tok);
    CHECK(hot_state(BRIDGE_COMMAND_SENDING, true));
    CHECK(answer_code(0, mid, 0x84, 4001) && hot_state(BRIDGE_COMMAND_GIVEN_UP, true));
    CHECK(exchange_command_send(3, BRIDGE_COMMAND_TARGET, 2150, 0, 4002));
    CHECK_EQ(bridge_command_state_get(3), BRIDGE_COMMAND_SENDING);
    CHECK(hot_state(BRIDGE_COMMAND_GIVEN_UP, false));

    /* Back to its schedule: the schedule's own message counts too. */
    CHECK(exchange_program_set(0, true, 5500, true, 4100));
    sent_ids(&mid, tok);
    CHECK(hot_state(BRIDGE_COMMAND_SENDING, true));
    CHECK(answer_code(0, mid, 0x44, 4101) && hot_state(BRIDGE_COMMAND_ARRIVED, true));

    /* Somebody switches it at its device, while a command waits and after one was lost. */
    for (unsigned lost = 0; lost < 2u; lost++) {
        CHECK(exchange_command_send(0, BRIDGE_COMMAND_HOT_WATER, 0, 0, 5000));
        sent_ids(&mid, tok);
        if (lost != 0) {
            CHECK(answer_code(0, mid, 0x84, 5001));
        }
        (void)bridge_hot_water_changes_take();
        request(&m, 0x03, "h/1234/z/2/overlay", NULL, NULL, 0);
        tlv(&m, 0x6240, 2, 1);
        tlv(&m, 0x6260, 1, 1);
        up(0, &m, 5002);
        CHECK(hot_state(BRIDGE_COMMAND_NOT_KNOWN, true));
    }

    /* The hot water goes, and a restart. */
    CHECK(exchange_command_send(0, BRIDGE_COMMAND_HOT_WATER, 0, 0, 6000));
    CHECK(hot_state(BRIDGE_COMMAND_SENDING, true));
    exchange_hot_water_drop();
    CHECK(hot_state(BRIDGE_COMMAND_NOT_KNOWN, false));
    exchange_reset();
    CHECK_EQ(bridge_command_state_get(3), BRIDGE_COMMAND_NOT_KNOWN);
}

/* The device in this slot reports what a zone is on, as it does unasked: 0 its schedule, 1 on by
 * hand, 2 off by hand. */
enum { HOT_SCHEDULE, HOT_ON, HOT_OFF };
static void hot_says(unsigned what, uint32_t t) {
    struct msg m = {0};
    if (what != HOT_SCHEDULE) {
        tlv(&m, 0x6240, 2, 1);
        tlv(&m, 0x6260, what == HOT_ON, 1);
    }
    request(&m, what == HOT_SCHEDULE ? 0x04 : 0x03, "h/1234/z/2/overlay", NULL, NULL, 0);
    up(0, &m, t);
}
/* The same as its whole state, which it pushes and gives when asked. */
static void hot_holds(unsigned what, uint32_t t) {
    struct msg m = {0};
    uint8_t    a[16];
    tlv(&m, 0x6160, 1, 1);
    tlv(&m, 0x6180, 0, 1);
    tlv(&m, 0x6020, 2, 1);
    tlv(&m, 0x61E0, 0, 1);
    tlv(&m, 0x6240, what == HOT_SCHEDULE ? 0u : 2u, 1);
    if (what != HOT_SCHEDULE) {
        tlv(&m, 0x6260, what == HOT_ON, 1);
    }
    tlv(&m, 0x62E0, 0, 1);
    request(&m, 0x03, "z/s", "lid=2", NULL, 0);
    addr(a, 0);
    exchange_push_receive(a, m.b, m.len, t);
}
/* The hot water is on by hand, and its device has said so. */
static void hot_on(void) {
    uint16_t mid;
    uint8_t  tok[4];
    fresh();
    zone_hot_water_add();
    cloud_hot_water_write(0, 2);
    CHECK(exchange_command_send(0, BRIDGE_COMMAND_HOT_WATER, 1, 0, 10));
    sent_ids(&mid, tok);
    CHECK(answer_code(0, mid, 0x44, 11));
    (void)bridge_hot_water_changes_take();
}
/* "Off", or back to its schedule, which is off. */
static uint16_t hot_end(bool resume, uint32_t t) {
    uint16_t mid;
    uint8_t  tok[4];
    CHECK(resume ? exchange_program_set(0, false, 0, true, t)
                 : exchange_command_send(0, BRIDGE_COMMAND_HOT_WATER, 0, 0, t) && zone_hot_water_set(false));
    sent_ids(&mid, tok);
    return mid;
}

/* A device says what it is on more often than somebody changes it. */
static void test_command_kept_back(void) {
    uint16_t mid;
    uint8_t  tok[4];
    fresh();
    zone_hot_water_add();
    /* Its device is not known: refused as ever. */
    CHECK(!exchange_command_send(0, BRIDGE_COMMAND_HOT_WATER, 1, EXCHANGE_KEEP_BACK, 100));
    cloud_hot_water_write(0, 2);
    unsigned n = sent.n;
    CHECK(exchange_command_send(0, BRIDGE_COMMAND_HOT_WATER, 1, EXCHANGE_KEEP_BACK, 100) && sent.n == n);
    CHECK(hot_state(BRIDGE_COMMAND_SENDING, true));
    exchange_poll(105, false);
    CHECK(sent.n == n);
    exchange_command_go(0, 105);
    CHECK(sent.n == n + 1u);
    sent_ids(&mid, tok);
    exchange_command_go(0, 106); /* once only */
    exchange_poll(114, false);
    CHECK(sent.n == n + 1u);
    exchange_poll(116, false); /* and again as any other */
    CHECK(sent.n == n + 2u);
    CHECK(answer_code(0, mid, 0x44, 117) && hot_state(BRIDGE_COMMAND_ARRIVED, true));
    /* With a duration it is another kind to its device, and none is named. */
    struct exchange_program p;
    CHECK(exchange_program_get(0, &p) && p.manual && !p.timed);
    CHECK(exchange_command_send(0, BRIDGE_COMMAND_HOT_WATER, 1, EXCHANGE_TIMED, 118));
    static const uint8_t THREE[] = {0x62, 0x40, 0x01, 0x03};
    CHECK(memmem(sent.b, sent.len, THREE, sizeof THREE) != NULL);
    CHECK(exchange_program_get(0, &p) && p.manual && p.timed);
    /* A device that says it is on, but not for a time, does not have it yet. */
    CHECK(exchange_command_send(0, BRIDGE_COMMAND_HOT_WATER, 0, 0, 140));
    sent_ids(&mid, tok);
    CHECK(answer_code(0, mid, 0x44, 141));
    CHECK(exchange_command_send(0, BRIDGE_COMMAND_HOT_WATER, 1, 0, 150));
    CHECK(exchange_command_send(
        0, BRIDGE_COMMAND_HOT_WATER, 1, EXCHANGE_TIMED | EXCHANGE_KEEP_BACK, 151));
    struct msg r = {0};
    tlv(&r, 0x6240, 2, 1);
    tlv(&r, 0x6260, 1, 1);
    request(&r, 0x03, "h/1/z/2/overlay", NULL, NULL, 0);
    up(0, &r, 152);
    CHECK_EQ(exchange_command_state_get(0), BRIDGE_COMMAND_SENDING);
    n = sent.n;
    exchange_command_go(0, 152);
    CHECK(sent.n == n + 1u && memmem(sent.b, sent.len, THREE, sizeof THREE) != NULL);
    sent_ids(&mid, tok);
    CHECK(answer_code(0, mid, 0x44, 153));
    CHECK_EQ(exchange_command_state_get(0), BRIDGE_COMMAND_ARRIVED);
    CHECK(exchange_program_get(0, &p) && p.timed);
    exchange_command_go(0, 118);
    /* Nothing lets it go: it goes by itself, and is not sent twice then. */
    n = sent.n;
    CHECK(exchange_command_send(0, BRIDGE_COMMAND_HOT_WATER, 0, EXCHANGE_KEEP_BACK, 200));
    exchange_poll(211, false);
    CHECK(sent.n == n + 1u);
    exchange_command_go(0, 211);
    CHECK(sent.n == n + 1u);
    /* A newer one takes its place, and is not one that waits. */
    CHECK(exchange_command_send(0, BRIDGE_COMMAND_HOT_WATER, 1, EXCHANGE_KEEP_BACK, 300));
    n = sent.n;
    CHECK(exchange_command_send(0, BRIDGE_COMMAND_HOT_WATER, 0, 0, 301) && sent.n == n + 1u);
    exchange_command_go(0, 302);
    CHECK(sent.n == n + 1u);
}

static void test_command_repeated(void) {
    /* It has the command, and says so itself a moment later. */
    struct exchange_program had, has;
    hot_on();
    CHECK(exchange_program_get(0, &had));
    hot_says(HOT_ON, 16);
    hot_holds(HOT_ON, 17);
    CHECK(exchange_program_get(0, &has) && has.changes == had.changes);
    CHECK(hot_state(BRIDGE_COMMAND_ARRIVED, false) && bridge_hot_water_get()->on);
    /* Its answer got lost, so its report is the answer. */
    (void)hot_end(false, 20);
    CHECK(exchange_program_get(0, &had));
    hot_says(HOT_OFF, 25);
    CHECK(exchange_program_get(0, &has) && has.changes == had.changes);
    CHECK(hot_state(BRIDGE_COMMAND_ARRIVED, true) && !bridge_hot_water_get()->on);
    const unsigned n = sent.n;
    exchange_poll(200, false);
    CHECK_EQ(sent.n, n);

    for (int resume = 0; resume < 2; resume++) {
        struct exchange_program p, q;
        /* It says again what it was on before: the command goes on, and arrives. */
        hot_on();
        uint16_t mid = hot_end(resume != 0, 100);
        CHECK(exchange_program_get(0, &p));
        hot_says(HOT_ON, 105);
        hot_holds(HOT_ON, 106);
        CHECK(hot_state(BRIDGE_COMMAND_SENDING, true) && !bridge_hot_water_get()->on);
        CHECK(exchange_program_get(0, &q) && q.changes == p.changes && !q.settled);
        const unsigned before = sent.n;
        exchange_poll(110, false);
        CHECK_EQ(sent.n, before + 1u);
        CHECK(answer_code(0, mid, 0x44, 111) && hot_state(BRIDGE_COMMAND_ARRIVED, true));

        /* The same once it was given up, by no answer or a refusal. What it says is taken. */
        for (int refused = 0; refused < 2; refused++) {
            hot_on();
            mid = hot_end(resume != 0, 100);
            if (refused != 0) {
                CHECK(answer_code(0, mid, 0x84, 101));
            } else {
                for (uint32_t t = 101; t <= 330; t++) {
                    exchange_poll(t, false);
                }
            }
            CHECK(hot_state(BRIDGE_COMMAND_GIVEN_UP, true));
            hot_says(HOT_ON, 4000);
            CHECK(hot_state(BRIDGE_COMMAND_GIVEN_UP, false) && bridge_hot_water_get()->on);
            hot_holds(HOT_ON, 4001);
            hot_says(HOT_ON, 4002);
            CHECK(hot_state(BRIDGE_COMMAND_GIVEN_UP, false) && bridge_hot_water_get()->on);
            CHECK(exchange_program_get(0, &q) && q.settled && q.manual);
            /* Now somebody changes it. */
            if (resume != 0) {
                hot_says(HOT_OFF, 4003);
            } else {
                hot_says(HOT_SCHEDULE, 4003);
            }
            CHECK(hot_state(BRIDGE_COMMAND_NOT_KNOWN, true));
        }

        /* It was given up, and turns out to have arrived; or is on something else. */
        hot_on();
        (void)answer_code(0, hot_end(resume != 0, 100), 0x84, 101);
        hot_holds(resume != 0 ? HOT_SCHEDULE : HOT_OFF, 200);
        CHECK(hot_state(BRIDGE_COMMAND_ARRIVED, true));
        hot_on();
        (void)answer_code(0, hot_end(resume != 0, 100), 0x84, 101);
        hot_holds(resume != 0 ? HOT_OFF : HOT_SCHEDULE, 200);
        CHECK(hot_state(BRIDGE_COMMAND_NOT_KNOWN, true));

        /* Somebody changes it while the command waits: that ends it. */
        hot_on();
        (void)hot_end(resume != 0, 100);
        hot_says(resume != 0 ? HOT_OFF : HOT_SCHEDULE, 105);
        CHECK(hot_state(BRIDGE_COMMAND_NOT_KNOWN, true));
        const unsigned last = sent.n;
        exchange_poll(200, false);
        CHECK_EQ(sent.n, last);
    }

    /* A zone, by its target: 20 again is old, and 21 is somebody's. */
    for (int new = 0; new < 2; new++) {
        struct msg m = {0};
        uint16_t   mid;
        uint8_t    tok[4];
        fresh();
        cloud_zone_write(1, 3, 0);
        CHECK(exchange_command_send(3, BRIDGE_COMMAND_TARGET, 2000, 0, 10));
        sent_ids(&mid, tok);
        CHECK(answer_code(1, mid, 0x44, 11));
        CHECK(exchange_command_send(3, BRIDGE_COMMAND_TARGET, 2200, 0, 100));
        tlv(&m, 0x6280, new ? 2100 : 2000, 2);
        tlv(&m, 0x6240, 2, 1);
        tlv(&m, 0x6260, 1, 1);
        request(&m, 0x03, "h/1234/z/3/overlay", NULL, NULL, 0);
        up(1, &m, 105);
        CHECK_EQ(bridge_command_state_get(3),
                 new ? BRIDGE_COMMAND_NOT_KNOWN : BRIDGE_COMMAND_SENDING);
    }
}

/* The owner in this slot reports a zone's target, 0 for none named. */
static void zone_says(uint8_t slot, uint16_t c100, uint32_t t) {
    struct msg m = {0};
    if (c100 != 0) {
        tlv(&m, 0x6280, c100, 2);
    }
    tlv(&m, 0x6240, 2, 1);
    tlv(&m, 0x6260, 1, 1);
    request(&m, 0x03, "h/1234/z/3/overlay", NULL, NULL, 0);
    up(slot, &m, t);
}

/* Reports that could be taken for the wrong thing. */
static void test_command_mistaken(void) {
    uint16_t mid;
    uint8_t  tok[4];
    /* "On" arrives and its answer is lost, then "off" follows, at once or once "on" was given
     * up. The device says "on": that is not somebody's, and "off" goes on. */
    for (int lost = 0; lost < 2; lost++) {
        fresh();
        zone_hot_water_add();
        cloud_hot_water_write(0, 2);
        CHECK(exchange_command_send(0, BRIDGE_COMMAND_HOT_WATER, 1, 0, 10));
        sent_ids(&mid, tok);
        if (lost != 0) {
            CHECK(answer_code(0, mid, 0x84, 12));
        }
        mid = hot_end(false, 13);
        hot_says(HOT_ON, 15);
        CHECK(hot_state(BRIDGE_COMMAND_SENDING, true));
        const unsigned n = sent.n;
        exchange_poll(23, false);
        CHECK_EQ(sent.n, n + 1u);
        /* The same once "off" is given up too, and by the device's whole state. */
        CHECK(answer_code(0, mid, 0x84, 24) && hot_state(BRIDGE_COMMAND_GIVEN_UP, true));
        hot_holds(HOT_ON, 25);
        CHECK(hot_state(BRIDGE_COMMAND_GIVEN_UP, false));
        /* It had "on", so its schedule, as before "on", is a change now. */
        hot_says(HOT_SCHEDULE, 26);
        CHECK(hot_state(BRIDGE_COMMAND_NOT_KNOWN, true));
    }

    for (int waits = 0; waits < 2; waits++) {
        fresh();
        zone_hot_water_add();
        cloud_hot_water_write(0, 2);
        CHECK(exchange_command_send(0, BRIDGE_COMMAND_HOT_WATER, 1, 0, 10));
        mid = hot_end(false, 13);
        if (waits != 0) {
            /* It said "on", so its schedule, a moment later, is somebody's. */
            hot_says(HOT_ON, 15);
            hot_says(HOT_SCHEDULE, 16);
            CHECK(hot_state(BRIDGE_COMMAND_NOT_KNOWN, true));
        } else {
            /* The first that is heard is its whole state, once "off" is given up. */
            CHECK(answer_code(0, mid, 0x84, 14) && hot_state(BRIDGE_COMMAND_GIVEN_UP, true));
            hot_holds(HOT_ON, 25);
            CHECK(hot_state(BRIDGE_COMMAND_GIVEN_UP, false) && bridge_hot_water_get()->on);
        }
    }

    /* "Off" arrives, and somebody turns it on before that is heard of. It looks like a repeat,
     * so the device is asked once it answers. */
    hot_on();
    exchange_poll(20, true);
    mid = hot_end(false, 100);
    hot_says(HOT_ON, 105);
    CHECK(answer_code(0, mid, 0x44, 111) && hot_state(BRIDGE_COMMAND_ARRIVED, true));
    const unsigned asked = exchange_counts()->asked;
    exchange_poll(120, true); /* not at once: it may not have taken it yet */
    CHECK_EQ(exchange_counts()->asked, asked);
    exchange_poll(121, true);
    CHECK_EQ(exchange_counts()->asked, asked + 1u);
    hot_holds(HOT_ON, 113);
    CHECK(hot_state(BRIDGE_COMMAND_NOT_KNOWN, true) && bridge_hot_water_get()->on);

    /* It is off, "on" has no answer, and "off" follows. An "off" from before "on" is no answer to
     * that, as "on" may still arrive. */
    for (int whole = 0; whole < 2; whole++) {
        hot_on();
        mid = hot_end(false, 100);
        CHECK(answer_code(0, mid, 0x44, 101));
        CHECK(exchange_command_send(0, BRIDGE_COMMAND_HOT_WATER, 1, 0, 110));
        mid = hot_end(false, 113);
        if (whole != 0) {
            hot_holds(HOT_OFF, 114);
        } else {
            hot_says(HOT_OFF, 114);
        }
        CHECK(hot_state(BRIDGE_COMMAND_SENDING, true));
        hot_says(HOT_ON, 115);
        CHECK(hot_state(BRIDGE_COMMAND_SENDING, false));
        CHECK(answer_code(0, mid, 0x44, 116) && hot_state(BRIDGE_COMMAND_ARRIVED, true));
    }

    /* With no such report nobody is asked. */
    hot_on();
    mid = hot_end(false, 100);
    CHECK(answer_code(0, mid, 0x44, 111));
    exchange_poll(130, true);
    CHECK_EQ(exchange_counts()->asked, 0);

    /* It says itself that it is on what the command asked for: no answer is needed. */
    hot_on();
    (void)hot_end(false, 100);
    hot_holds(HOT_OFF, 105);
    CHECK(hot_state(BRIDGE_COMMAND_ARRIVED, true));
    const unsigned n = sent.n;
    exchange_poll(200, false);
    CHECK_EQ(sent.n, n);
    /* Also after it was given up. */
    hot_on();
    struct exchange_program a, b;
    CHECK(answer_code(0, hot_end(false, 100), 0x84, 101) && exchange_program_get(0, &a));
    hot_says(HOT_OFF, 105);
    CHECK(hot_state(BRIDGE_COMMAND_ARRIVED, true));
    CHECK(exchange_program_get(0, &b) && a.changes == b.changes);

    /* A scheduled target under a manual change: the report does not say whether it has it. */
    hot_on();
    CHECK(exchange_program_set(0, true, 5500, false, 100));
    hot_says(HOT_ON, 105);
    CHECK(hot_state(BRIDGE_COMMAND_SENDING, true));

    /* The same if the manual change is a command with no answer yet. */
    fresh();
    zone_hot_water_add();
    cloud_hot_water_write(0, 2);
    CHECK(exchange_command_send(0, BRIDGE_COMMAND_HOT_WATER, 1, 0, 10));
    CHECK(exchange_program_set(0, true, 5500, false, 13));
    hot_says(HOT_ON, 15);
    CHECK(hot_state(BRIDGE_COMMAND_SENDING, true));

    /* Turned at the device, then a command, then that turn again. */
    hot_on();
    hot_says(HOT_OFF, 50);
    (void)bridge_hot_water_changes_take();
    CHECK(exchange_command_send(0, BRIDGE_COMMAND_HOT_WATER, 1, 0, 100));
    hot_says(HOT_OFF, 105);
    CHECK(hot_state(BRIDGE_COMMAND_SENDING, true));
    /* The same after the server's write, and after a whole state from the device. */
    for (int whole = 0; whole < 2; whole++) {
        hot_on();
        if (whole != 0) {
            hot_holds(HOT_SCHEDULE, 50);
        } else {
            cloud_hot_water_write(0, 2);
        }
        (void)bridge_hot_water_changes_take();
        CHECK(exchange_command_send(0, BRIDGE_COMMAND_HOT_WATER, 0, 0, 100));
        hot_says(HOT_SCHEDULE, 105);
        CHECK(hot_state(BRIDGE_COMMAND_SENDING, true));
    }

    /* A zone whose target was not named before: any that is named now is new. */
    fresh();
    cloud_zone_write(1, 3, 0);
    zone_says(1, 0, 10);
    CHECK(exchange_command_send(3, BRIDGE_COMMAND_TARGET, 2200, 0, 100));
    zone_says(1, 2500, 105);
    CHECK_EQ(bridge_command_state_get(3), BRIDGE_COMMAND_NOT_KNOWN);

    /* Another device measures the zone now: what the one before it had says nothing. */
    fresh();
    cloud_zone_write(1, 3, 0);
    zone_says(1, 2000, 10);
    CHECK(exchange_command_send(3, BRIDGE_COMMAND_TARGET, 2200, 0, 100));
    zone_says(2, 2000, 105);
    CHECK_EQ(bridge_command_state_get(3), BRIDGE_COMMAND_NOT_KNOWN);
    /* Also if that one was removed. */
    CHECK(exchange_command_send(3, BRIDGE_COMMAND_TARGET, 2200, 0, 200));
    exchange_device_drop(2);
    zone_says(1, 2000, 205);
    CHECK_EQ(bridge_command_state_get(3), BRIDGE_COMMAND_NOT_KNOWN);
}

/* A wall thermostat in this slot that switches the hot water, connected in this way. */
static void hot_device(uint8_t slot, unsigned interface) {
    struct msg m = {0};
    tlv(&m, 0x012D, 2100, 2);
    request(&m, 0x03, "d/RU1234567890/sen", NULL, NULL, 0);
    up(slot, &m, 1);
    system_hot_water_device_set(slot);
    cloud_hot_water_write(slot, 0);
    tlv(&m, 0x015D, interface, 1);
    request(&m, 0x03, "h/1234/hvac/codes", NULL, NULL, 0);
    up(slot, &m, 2);
    exchange_poll(3, false);
}
/* One value of the boiler's, as the device reports it. */
static void boiler_says(uint8_t slot, const char *path, uint16_t tag, uint32_t v, unsigned n) {
    struct msg m = {0};
    tlv(&m, tag, v, n);
    request(&m, 0x03, path, NULL, NULL, 0);
    up(slot, &m, 4);
    exchange_poll(5, false);
}
static bool tag_of(const struct coap_msg *m, uint16_t tag, uint32_t *v) {
    const uint8_t *p;
    size_t         l;
    if (!tlv_find(m->payload, m->payload_len, tag, &p, &l) || l == 0 || l > 2u) {
        return false;
    }
    *v = l == 1u ? p[0] : (uint32_t)(p[0] << 8 | p[1]);
    return true;
}
/* What the last message sets by hand: 0 off, 1 on with no temperature, else that. */
static int hot_sent(void) {
    struct coap_msg p;
    uint32_t        v;
    int16_t         c100;
    CHECK(coap_parse(sent.b, sent.len, &p) && tag_of(&p, 0x6240, &v) && v == 2);
    CHECK(tag_of(&p, 0x6260, &v));
    const bool has = tag_of(&p, 0x6280, &v);
    c100           = has ? (int16_t)v : 1;
    CHECK(tag_of(&p, 0x6260, &v) && (v != 0 || !has));
    return v != 0 ? c100 : 0;
}
static bool hot_send(enum bridge_command what, int32_t v) {
    return bridge_command_send(0, what, v);
}

/* The hot water's temperature, with a device that is connected to the boiler by OpenTherm. */
static void test_hot_water_temperature(void) {
    const struct bridge_hot_water *h;
    commands_go = true;
    /* A relay: on and off, as before. */
    fresh();
    hot_device(2, 1);
    h = bridge_hot_water_get();
    CHECK(h != NULL && h->max_c100 == 0 && h->target_c100 == 0 && !h->has_temp);
    unsigned n = sent.n;
    CHECK(!hot_send(BRIDGE_COMMAND_TARGET, 5000) && sent.n == n);
    CHECK(!exchange_command_send(0, BRIDGE_COMMAND_TARGET, 5000, 0, 10) && sent.n == n);
    CHECK(hot_send(BRIDGE_COMMAND_HOT_WATER, 1) && hot_sent() == 1 && h->target_c100 == 0);

    /* OpenTherm. Nothing is known: 55. */
    fresh();
    hot_device(2, 71);
    h = bridge_hot_water_get();
    CHECK(h->max_c100 == 6500 && h->target_c100 == 5500);
    CHECK(bridge_hot_water_changes_take() & BRIDGE_CHANGE_TARGET);
    CHECK(hot_send(BRIDGE_COMMAND_HOT_WATER, 0) && hot_sent() == 0 && !h->on);
    CHECK(hot_send(BRIDGE_COMMAND_HOT_WATER, 1) && hot_sent() == 5500 && h->on);
    CHECK_EQ(bridge_hot_water_changes_take() & BRIDGE_CHANGE_TARGET, 0);
    /* Only one inside the limits. */
    n = sent.n;
    static const int32_t wrong[] = {2999, 6501, 0, -5000, 5000 + 65536};
    for (unsigned i = 0; i < sizeof wrong / sizeof wrong[0]; i++) {
        CHECK(!hot_send(BRIDGE_COMMAND_TARGET, wrong[i]));
        CHECK(!exchange_command_send(0, BRIDGE_COMMAND_TARGET, wrong[i], 0, 10));
    }
    CHECK(sent.n == n && h->target_c100 == 5500);
    CHECK(!exchange_command_send(0, BRIDGE_COMMAND_MODE, 0, 0, 10) && sent.n == n);
    /* On at a temperature, from off too; the last one is what "on" takes. */
    CHECK(hot_send(BRIDGE_COMMAND_HOT_WATER, 0) && h->target_c100 == 5500);
    CHECK(hot_send(BRIDGE_COMMAND_TARGET, 6000) && hot_sent() == 6000);
    CHECK(h->on && h->target_c100 == 6000);
    CHECK_EQ(bridge_hot_water_changes_take() & (BRIDGE_CHANGE_TARGET | BRIDGE_CHANGE_TEMP),
             BRIDGE_CHANGE_TARGET);
    CHECK(hot_send(BRIDGE_COMMAND_HOT_WATER, 0) && hot_send(BRIDGE_COMMAND_HOT_WATER, 1));
    CHECK(hot_sent() == 6000 && h->target_c100 == 6000);
    CHECK(hot_send(BRIDGE_COMMAND_TARGET, 3000) && hot_sent() == 3000);
    CHECK(hot_send(BRIDGE_COMMAND_TARGET, 6500) && hot_sent() == 6500);
    /* One that cannot be sent changes nothing. */
    CHECK(hot_send(BRIDGE_COMMAND_TARGET, 5000) && hot_send(BRIDGE_COMMAND_HOT_WATER, 0));
    sent.refuse = true;
    CHECK(!hot_send(BRIDGE_COMMAND_TARGET, 4000) && !h->on && h->target_c100 == 5000);
    CHECK(!hot_send(BRIDGE_COMMAND_HOT_WATER, 1) && !h->on && h->target_c100 == 5000);
    sent.refuse = false;

    /* The schedule's counts while it is followed, and then is the last one. */
    CHECK(exchange_program_set(0, true, 4800, false, 20) && h->target_c100 == 5000);
    CHECK(exchange_program_set(0, true, 4800, true, 30) && h->on && h->target_c100 == 4800);
    CHECK(exchange_program_set(0, false, 0, true, 40) && !h->on && h->target_c100 == 4800);
    CHECK(hot_send(BRIDGE_COMMAND_HOT_WATER, 1) && hot_sent() == 4800);
    /* What it is set to at the device, in its report, and back by its whole state. */
    uint16_t mid;
    uint8_t  tok[4];
    sent_ids(&mid, tok);
    CHECK(answer_code(2, mid, 0x44, 41));
    struct msg m = {0};
    tlv(&m, 0x6280, 5700, 2);
    tlv(&m, 0x6240, 2, 1);
    tlv(&m, 0x6260, 1, 1);
    request(&m, 0x03, "h/1234/z/0/overlay", NULL, NULL, 0);
    up(2, &m, 50);
    CHECK(h->on && h->target_c100 == 5700);
    CHECK_EQ(bridge_command_state_get(0), BRIDGE_COMMAND_NOT_KNOWN);

    /* The schedule's, if nothing else is known: it was off by hand when the bridge started. */
    fresh();
    hot_device(2, 71);
    h = bridge_hot_water_get();
    tlv(&m, 0x6160, 1, 1);
    tlv(&m, 0x6180, 0, 1);
    tlv(&m, 0x6020, 2, 1);
    tlv(&m, 0x61E0, 1, 1);
    tlv(&m, 0x6200, 5200, 2);
    tlv(&m, 0x6240, 2, 1);
    tlv(&m, 0x6260, 0, 1);
    tlv(&m, 0x62E0, 0, 1);
    request(&m, 0x03, "z/s", "id=0", NULL, 0);
    down(2, &m);
    CHECK(!h->on && h->target_c100 == 5200);
    CHECK(hot_send(BRIDGE_COMMAND_HOT_WATER, 1) && hot_sent() == 5200);
    /* It is on at that by hand, so another schedule changes nothing. */
    CHECK(exchange_program_set(0, true, 4000, false, 20) && h->target_c100 == 5200);

    /* The boiler takes less: what it was set to goes down with it. */
    (void)bridge_hot_water_changes_take();
    CHECK(hot_send(BRIDGE_COMMAND_TARGET, 6200));
    boiler_says(2, "h/1234/hvac/config", 0x0471, 6000, 2);
    CHECK(h->max_c100 == 6000 && h->target_c100 == 6000);
    CHECK(bridge_hot_water_changes_take() & BRIDGE_CHANGE_TARGET);
    CHECK(!hot_send(BRIDGE_COMMAND_TARGET, 6001) && hot_send(BRIDGE_COMMAND_HOT_WATER, 1));
    CHECK_EQ(hot_sent(), 6000);
    /* Values that are no limit, and one above what tado sets. */
    boiler_says(2, "h/1234/hvac/config", 0x0471, 0, 2);
    boiler_says(2, "h/1234/hvac/config", 0x0471, 2999, 2);
    boiler_says(2, "h/1234/hvac/config", 0x0471, 10001, 2);
    CHECK_EQ(h->max_c100, 6000);
    boiler_says(2, "h/1234/hvac/config", 0x0471, 8000, 2);
    CHECK_EQ(h->max_c100, 6500);
    boiler_says(2, "h/1234/hvac/config", 0x0471, 5000, 2);
    CHECK(h->max_c100 == 5000 && h->target_c100 == 5000);
    /* A tank, and both over a restart. */
    CHECK(!bridge_device_has_tank(2));
    boiler_says(2, "h/1234/hvac/config", 0x046C, 1, 1);
    CHECK(bridge_device_has_tank(2) && !bridge_device_has_tank(3));
    uint8_t s[SYSTEM_SAVE_LEN];
    system_save(s);
    system_reset();
    CHECK(system_hot_water_max_get(2) == 0 && system_load(s, sizeof s));
    CHECK(system_hot_water_max_get(2) == 5000 && bridge_device_has_tank(2));
    boiler_says(2, "h/1234/hvac/config", 0x046C, 0, 1);
    CHECK(!bridge_device_has_tank(2));

    /* The water, as measured: from the device that switches it alone. */
    (void)bridge_hot_water_changes_take();
    tlv(&m, 0x012D, 2100, 2);
    request(&m, 0x03, "d/RU1234567891/sen", NULL, NULL, 0);
    up(3, &m, 4);
    boiler_says(3, "h/1234/hvac/mon", 0x045A, 4400, 2);
    boiler_says(2, "h/1234/hvac/mon", 0x045A, 0x7FFF, 2);
    CHECK(!h->has_temp && bridge_hot_water_changes_take() == 0);
    boiler_says(2, "h/1234/hvac/mon", 0x045A, 4850, 2);
    CHECK(h->has_temp && h->temp_c100 == 4850);
    CHECK_EQ(bridge_hot_water_changes_take(), BRIDGE_CHANGE_TEMP);
    boiler_says(2, "h/1234/hvac/mon", 0x045A, 4850, 2);
    CHECK_EQ(bridge_hot_water_changes_take(), 0);
    /* What it was set to is above the limit now, so no message carries it any more. */
    boiler_says(2, "h/1234/hvac/config", 0x0471, 6500, 2);
    CHECK(hot_send(BRIDGE_COMMAND_TARGET, 6200) && hot_sent() == 6200);
    boiler_says(2, "h/1234/hvac/config", 0x0471, 5000, 2);
    CHECK(exchange_program_set(0, true, 4000, false, 55) && hot_sent() == 5000);
    /* One that the device was given elsewhere, below 30. */
    tlv(&m, 0x6280, 1000, 2);
    tlv(&m, 0x6240, 2, 1);
    tlv(&m, 0x6260, 1, 1);
    request(&m, 0x03, "h/1234/z/0/overlay", NULL, NULL, 0);
    up(2, &m, 56);
    CHECK(exchange_program_set(0, true, 4000, false, 57) && hot_sent() == 3000);
    /* Another device switches it: that was the other one's reading. */
    (void)bridge_hot_water_changes_take();
    tlv(&m, 0x015D, 71, 1);
    request(&m, 0x03, "h/1234/hvac/codes", NULL, NULL, 0);
    up(3, &m, 58);
    system_hot_water_device_set(3);
    exchange_poll(58, false);
    CHECK(!h->has_temp && (bridge_hot_water_changes_take() & BRIDGE_CHANGE_TEMP));
    system_hot_water_device_set(2);
    exchange_poll(58, false);
    boiler_says(2, "h/1234/hvac/mon", 0x045A, 4850, 2);
    (void)bridge_hot_water_changes_take();
    /* Another digital connection: no temperature to set here, and the server's one stays. */
    CHECK(hot_send(BRIDGE_COMMAND_TARGET, 4500));
    tlv(&m, 0x015D, 80, 1);
    request(&m, 0x03, "h/1234/hvac/codes", NULL, NULL, 0);
    up(2, &m, 59);
    exchange_poll(59, false);
    CHECK(h->max_c100 == 0 && !hot_send(BRIDGE_COMMAND_TARGET, 5000));
    CHECK(hot_send(BRIDGE_COMMAND_HOT_WATER, 1) && hot_sent() == 4500);
    tlv(&m, 0x015D, 71, 1);
    request(&m, 0x03, "h/1234/hvac/codes", NULL, NULL, 0);
    up(2, &m, 59);
    exchange_poll(59, false);
    boiler_says(2, "h/1234/hvac/mon", 0x045A, 4850, 2);
    (void)bridge_hot_water_changes_take();
    /* It is a relay from now on. */
    tlv(&m, 0x015D, 5, 1);
    request(&m, 0x03, "h/1234/hvac/codes", NULL, NULL, 0);
    up(2, &m, 60);
    exchange_poll(61, false);
    CHECK(h->max_c100 == 0 && h->target_c100 == 0 && !h->has_temp);
    CHECK_EQ(bridge_hot_water_changes_take(), BRIDGE_CHANGE_TARGET | BRIDGE_CHANGE_TEMP);
    CHECK(exchange_program_set(0, true, 5500, false, 62) && hot_sent() == 1);
    CHECK(hot_send(BRIDGE_COMMAND_HOT_WATER, 0) && hot_send(BRIDGE_COMMAND_HOT_WATER, 1));
    CHECK_EQ(hot_sent(), 1);
    (void)bridge_hot_water_changes_take();
    boiler_says(2, "h/1234/hvac/mon", 0x045A, 4850, 2);
    CHECK(!h->has_temp && bridge_hot_water_changes_take() == 0);
    commands_go = false;
}

/* With no server: what is not known is read from the owner. */
static void test_ask(void) {
    fresh();
    acts(5, "h/1234/z/3/act", 1);
    exchange_poll(60, false);
    exchange_poll(19, true); /* not in the first seconds */
    CHECK_EQ(sent.n, 0);
    exchange_poll(20, true);
    CHECK_EQ(sent.n, 1);
    struct coap_msg c;
    uint8_t         iid[8], a[16], tok[4];
    uint16_t        mid;
    CHECK(coap_parse(sent.b, sent.len, &c) && c.type == 0 && c.code == 0x01 && c.payload_len == 0);
    CHECK(device_slot_iid_get(5, iid) && memcmp(sent.iid, iid, 8) == 0);
    static const uint8_t opts[] = {
        0x72, 0xFF, 0xFF, 0x41, 'z', 0x01, 's', 0x45, 'l', 'i', 'd', '=', '3'};
    CHECK(sent.len == 8u + sizeof opts && memcmp(sent.b + 8, opts, sizeof opts) == 0);
    /* No answer: twice more, a minute apart, then hourly. */
    for (uint32_t t = 21; t < 4000; t++) {
        exchange_poll(t, true);
        CHECK_EQ(sent.n, 1u + (t >= 80u) + (t >= 140u) + (t >= 3740u));
    }
    sent_ids(&mid, tok);
    struct msg m = {0};
    tlv(&m, 0x6160, 1, 1);
    tlv(&m, 0x6180, 0, 1);
    tlv(&m, 0x6020, 1, 1);
    tlv(&m, 0x61E0, 1, 1);
    tlv(&m, 0x6200, 1850, 2);
    tlv(&m, 0x6240, 0, 1);
    tlv(&m, 0x62E0, 0, 1);
    answer(&m, tok, 4);
    addr(a, 5);
    CHECK(exchange_reply_receive(a, m.b, m.len, 4001));
    CHECK_EQ(exchange_counts()->told, 1);
    exchange_poll(20000, true);
    CHECK_EQ(sent.n, 4);
    CHECK(bridge_zone_get(3) && bridge_zone_get(3)->target_c100 == 1850);
    /* A command given up leaves the zone unknown: it is read again. */
    CHECK(exchange_command_send(3, BRIDGE_COMMAND_TARGET, 2100, 0, 20001) && sent.n == 5);
    sent_ids(&mid, tok);
    CHECK(answer_code(5, mid, 0x84, 20002));
    exchange_poll(20010, true);
    CHECK(sent.n == 6 && coap_parse(sent.b, sent.len, &c) && c.code == 0x01);
    /* Two zones: one at a time. */
    fresh();
    acts(5, "h/1234/z/3/act", 1);
    acts(6, "h/1234/z/4/act", 1);
    exchange_poll(20, true);
    exchange_poll(24, true);
    CHECK_EQ(sent.n, 1);
    exchange_poll(25, true);
    CHECK_EQ(sent.n, 2);
    CHECK(device_slot_iid_get(6, iid) && memcmp(sent.iid, iid, 8) == 0);
}

/* The hot water goes by the device that switches it, and not by the sensor that it is
 * controlled from. */
static void test_hot_water_reach(void) {
    const uint32_t t = 1000;
    struct msg     m = {0};
    fresh();
    request(&m, 0x03, "d/RU0123456789/sen", NULL, NULL, 0);
    up(4, &m, t);
    request(&m, 0x03, "d/SU0123456789/sen", NULL, NULL, 0);
    up(5, &m, t);
    device_heard(4, t);
    device_heard(5, t);
    exchange_poll(t, false); /* no hot water: nothing to tell */
    CHECK_EQ(bridge_hot_water_changes_take(), 0);
    zone_hot_water_add();
    const struct bridge_hot_water *h = bridge_hot_water_get();
    system_hot_water_device_set(5); /* only what it is controlled from is known */
    exchange_poll(t + 1u, false);
    CHECK(h->reach == BRIDGE_REACH_UNKNOWN && bridge_hot_water_changes_take() == 0);
    system_hot_water_device_set(4);
    exchange_poll(t + 2u, false);
    CHECK_EQ(h->reach, BRIDGE_REACH_HEARD);
    CHECK_EQ(bridge_hot_water_changes_take(), BRIDGE_CHANGE_REACH);
    exchange_poll(t + 3u, false);
    CHECK_EQ(bridge_hot_water_changes_take(), 0);
    /* The one that switches it loses its power, and the sensor speaks on. */
    device_heard(5, t + BRIDGE_QUIET_S);
    exchange_poll(t + BRIDGE_QUIET_S + 60u, false);
    CHECK_EQ(h->reach, BRIDGE_REACH_QUIET);
    CHECK(zone_hot_water_set(true));
    CHECK_EQ(bridge_hot_water_changes_take(), BRIDGE_CHANGE_REACH | BRIDGE_CHANGE_ON);
    /* Its power is back. */
    device_heard(4, t + 2u * BRIDGE_QUIET_S);
    exchange_poll(t + 2u * BRIDGE_QUIET_S, false);
    CHECK(h->reach == BRIDGE_REACH_HEARD && h->on);
    /* It is gone, and nothing is known of another. */
    system_hot_water_none();
    exchange_poll(t + 2u * BRIDGE_QUIET_S + 1u, false);
    CHECK_EQ(h->reach, BRIDGE_REACH_UNKNOWN);
}

int main(void) {
    test_push();
    test_empty_state();
    test_resend();
    test_ask();
    test_hot_water_owner();
    test_receiver_hot_water();
    test_saved_kinds();
    test_keep();
    test_keep_wear();
    test_first_start();
    test_status();
    test_learn();
    test_learn_offset();
    test_learn_hot_water();
    test_hot_water_roles();
    test_learn_heated();
    test_learn_heated_order();
    test_learn_circuit();
    test_learn_log();
    test_config_blocks();
    test_config_doc();
    test_offline_schedule();
    test_reports();
    test_zone_state();
    test_hot_water();
    test_hot_water_reach();
    test_zones_full();
    test_layout();
    test_command_zone();
    test_command_owner();
    test_command_hot_water();
    test_command_answer();
    test_command_state();
    test_command_kept_back();
    test_command_repeated();
    test_command_mistaken();
    test_hot_water_temperature();
    return TEST_REPORT("test_exchange");
}
