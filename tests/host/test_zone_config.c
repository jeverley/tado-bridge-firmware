/* Host test for bridge/coordinator/zone_config.c: zones set up with no server.
 * The device's document is the cloud's, from freedo
 * (tado/build_resources_test.go captureConfigBody, with made-up numbers);
 * the zones' follow tado/build_zone_config_test.go, which pins them to the
 * cloud's. The ports are the exchange test's. */
#define main feed_main
int feed_main(void);
#include "test_exchange.c"
#undef main

#include "config/config_home.h"
#include "config_page.h"
#include "coordinator/schedule.h"
#include "coordinator/zone_config.h"
#include "storage/schedule_store.h"

bool command_schedule_write(uint8_t zone, bool on, int16_t c100, bool resume) {
    return exchange_program_set(zone, on, c100, resume, 0);
}

/* The weeks' records in RAM, enough of each sector for the longest week. */
#define WEEK_MAX (6u * BOARD_FLASH_XFER)
static uint8_t schedule_flash[BOARD_SCHEDULES_UNITS][WEEK_MAX];
void           board_flash_open(enum board_area a) {
    CHECK(a == BOARD_AREA_SCHEDULES);
}
void board_flash_close(enum board_area a) {
    CHECK(a == BOARD_AREA_SCHEDULES);
}
bool board_flash_read(enum board_area a, uint32_t at, uint8_t *dst, size_t n) {
    const uint32_t off = at % BOARD_FLASH_UNIT;
    CHECK(a == BOARD_AREA_SCHEDULES);
    memset(dst, 0xFF, n);
    if (off + n <= WEEK_MAX) {
        memcpy(dst, &schedule_flash[at / BOARD_FLASH_UNIT][off], n);
    }
    return true;
}
bool board_flash_program(enum board_area a, uint32_t at, const uint8_t *src, size_t n) {
    const uint32_t off = at % BOARD_FLASH_UNIT;
    CHECK(a == BOARD_AREA_SCHEDULES && off + n <= WEEK_MAX);
    memcpy(&schedule_flash[at / BOARD_FLASH_UNIT][off], src, n);
    return true;
}
bool board_flash_erase(enum board_area a, unsigned unit) {
    CHECK(a == BOARD_AREA_SCHEDULES);
    memset(schedule_flash[unit], 0xFF, WEEK_MAX);
    return true;
}

#define LIVE(...) (port_gone = ~(uint64_t)0 & ~bits((const int[]){__VA_ARGS__, -1}))
static uint64_t bits(const int *s) {
    uint64_t b = 0;
    for (; *s >= 0; s++) {
        b |= (uint64_t)1 << *s;
    }
    return b;
}

static void is_a(uint8_t slot, const char *serial) {
    struct msg m = {0};
    char       p[40];
    snprintf(p, sizeof p, "d/%s/sen", serial);
    request(&m, 0x03, p, NULL, NULL, 0);
    up(slot, &m, 1);
}

/* A device that holds no document, as after a reset: it asks with no ETag. */
static void is_new(uint8_t slot, const char *serial) {
    struct msg m = {0};
    char       p[40];
    is_a(slot, serial);
    snprintf(p, sizeof p, "d/%s/config", serial);
    request(&m, 0x01, p, NULL, NULL, 0);
    up(slot, &m, 1);
}

static void start(void) {
    fresh();
    memset(&kvs, 0, sizeof kvs);
    for (uint8_t d = 0; d < BRIDGE_DEVICES_MAX; d++) { /* the end of its address, as the bridge's */
        const uint8_t id[DEVICE_SLOT_ID_LEN] = {0xFF, 0xFE, 0, 0, d};
        memcpy(slot_ids[d], id, sizeof id);
    }
    zone_config_boot();
    LIVE(1, 2, 3);
    is_new(1, "VA1234567891");
    is_new(2, "VA1234567892");
    is_new(3, "SU1234567893");
}

/* A device leaves its slot, in the order of bridge/bridge_network.c: the board no longer
 * has it when the coordinator hears of it. */
static void leaves(uint8_t dev, bool by_owner) {
    uint8_t hot;
    (void)zone_config_device_needs_get(0); /* it was seen, as by the poll of each pass */
    port_gone |= (uint64_t)1 << dev;
    zone_config_device_drop(dev, by_owner);
    const bool drove = by_owner && bridge_system_hot_water_device_get(&hot) && hot == dev;
    exchange_device_drop(dev);
    device_slot_clear(dev);
    if (drove) {
        exchange_hot_water_drop();
        system_hot_water_none();
    }
}

/* A restart, with what was saved. */
static void restart(void) {
    const uint64_t gone = port_gone;
    snapshot_poll(100000);
    zone_config_poll(100000);
    fresh();
    (void)snapshot_load();
    zone_config_boot();
    check_devices();
    port_gone = gone;
}

/* One GET, with an ETag and a Block2 value if given. */
static uint8_t         out[ZONE_CONFIG_ANSWER_MAX];
static struct coap_msg ans;
static bool            relayed; /* the model sees what is asked and answered, as on the bridge */
static bool            get(uint8_t slot, const char *path, const uint8_t *tag, int block) {
    uint8_t            b[128], v = (uint8_t)block;
    struct coap_writer w;
    struct coap_msg    m;
    char               p[64];
    size_t             len;
    coap_begin(&w, b, sizeof b, 0, 0x01, 0x4321, (const uint8_t *)"\x01\x02", 2);
    if (tag) {
        coap_option(&w, 4, tag, 8);
    }
    snprintf(p, sizeof p, "%s", path);
    for (char *s = strtok(p, "/"); s; s = strtok(NULL, "/")) {
        coap_option(&w, 11, s, strlen(s));
    }
    if (block >= 0) {
        coap_option(&w, 23, &v, 1);
    }
    CHECK(!w.overflow && coap_parse(b, w.len, &m));
    uint8_t ip[16] = {0xFE, 0x80};
    if (relayed && device_slot_iid_get(slot, ip + 8)) {
        exchange_uplink_receive(ip, b, w.len, 100);
    }
    if (!zone_config_document_answer(slot, &m, out, &len)) {
        CHECK(len == 0);
        return false;
    }
    CHECK(len <= sizeof out && coap_parse(out, len, &ans));
    if (relayed) {
        exchange_downlink_receive(ip, out, len);
    }
    CHECK(ans.type == 2 && ans.mid == 0x4321 && ans.tkl == 2
          && memcmp(ans.token, "\x01\x02", 2) == 0);
    return true;
}

/* The whole document, read as a device does, block by block. A sensor asks
 * for 128 bytes each time, and counts in the 64 it gets (PROTOCOL.md:
 * 2640-2662). */
static uint8_t doc[2048], etag[8];
static size_t  doc_len;
static bool    read_doc(uint8_t slot, const char *path, const uint8_t *tag) {
    const bool     sensor = bridge_device_get(slot)->kind == BRIDGE_KIND_SENSOR;
    const unsigned size   = sensor ? 64u : 128u;
    doc_len               = 0;
    for (unsigned n = 0; n < 16u; n++) {
        uint32_t       num;
        bool           more;
        unsigned       szx;
        size_t         pos = 0, vl;
        unsigned       o   = 0;
        const uint8_t *v;
        if (!get(slot, path, n == 0 ? tag : NULL, (int)(n << 4 | 3u))) {
            return false;
        }
        bool found = false;
        while (!found && coap_next_option(&ans, &pos, &o, &v, &vl)) {
            found = o == 4u;
        }
        CHECK(found && vl == 8u && (n == 0 || memcmp(etag, v, 8) == 0));
        memcpy(etag, v, 8);
        CHECK(coap_block(&ans, 23, &num, &more, &szx) == COAP_BLOCK_OK && num == n
              && szx == (sensor ? 2u : 3u));
        if (ans.code == 0x43) {
            CHECK(ans.payload_len == 0);
            return true;
        }
        CHECK(ans.code == 0x45 && (more ? ans.payload_len == size : ans.payload_len != 0 || n == 0));
        memcpy(doc + doc_len, ans.payload_len != 0 ? ans.payload : doc, ans.payload_len);
        doc_len += ans.payload_len;
        if (!more) {
            return true;
        }
    }
    return false;
}

static uint8_t want_b[2048];
static size_t  want_n;
static void    w_raw(uint16_t tag, const void *v, size_t n) {
    CHECK(tlv_put(want_b, sizeof want_b, &want_n, tag, v, n));
}
static void w_uri(uint16_t tag, unsigned slot, const char *what) {
    char t[64];
    int  n = snprintf(t, sizeof t, "coap://[fe80:0:0:0:21b:c5ff:fe00:%x]/z/%s", slot, what);
    w_raw(tag, t, (size_t)n);
}
static void w_num(uint16_t tag, unsigned v, size_t n) {
    uint8_t b[2] = {(uint8_t)(v >> 8), (uint8_t)v};
    w_raw(tag, n == 2u ? b : b + 1, n);
}
/* The zone's document for these devices, the owner first, with the slot of
 * the thermostat that drives the boiler, or -1. */
static void w_heated(const int *slots, const int *valves, int source) {
    bool in = false;
    want_n  = 0;
    w_num(0x6020, 1, 1);
    w_num(0x63E0, 1, 1);
    w_uri(0x63A0, (unsigned)slots[0], "s");
    for (const int *s = valves; *s >= 0; s++) {
        w_uri(0x8200, (unsigned)*s, "cpe");
    }
    for (const int *s = slots; *s >= 0; s++) {
        w_uri(0x8400, (unsigned)*s, "p");
    }
    for (const int *s = slots; *s >= 0; s++) {
        in = in || *s == source;
    }
    if (source >= 0 && !in) {
        w_uri(0x8000, (unsigned)source, "s");
    }
    for (const int *s = slots; *s >= 0; s++) {
        w_uri(0x8000, (unsigned)*s, "s");
    }
    if (source >= 0) {
        w_num(0x6060, 1, 1);
    }
    w_uri(0x6040, (unsigned)slots[0], "p");
    w_num(0x6080, 1000, 2);
    w_num(0x60A0, 500, 2);
    w_num(0x60C0, 1500, 2);
    w_num(0x60E0, 1, 1);
    w_num(0x62C0, 900, 2);
    w_num(0x6380, 900, 2);
}
static void w_zone(const int *slots, const int *valves) {
    w_heated(slots, valves, -1);
}
#define DOC_IS_WANT() CHECK(doc_len == want_n && memcmp(doc, want_b, want_n) == 0)
#define L(...)        ((const int[]){__VA_ARGS__, -1})

/* Its zone and role, from its document. */
static unsigned role(uint8_t slot) {
    const uint8_t       *v;
    size_t               n;
    static const uint8_t ff[8] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    CHECK(read_doc(slot, "d/VA1234567890/config", ff));
    const bool found = tlv_find(doc, doc_len, 0x015E, &v, &n) && n == 2u;
    CHECK(found);
    if (!found) {
        return 0;
    }
    return (unsigned)(v[0] << 8 | v[1]);
}

/* Zones of one valve each until no more are taken, by devices from slot 20 on. The last one's. */
static uint8_t zones_fill(void) {
    char    serial[16];
    uint8_t z = 0, d = 20;
    for (;; d++) {
        port_gone &= ~((uint64_t)1 << d);
        snprintf(serial, sizeof serial, "VA12345678%02u", d);
        is_new(d, serial);
        const enum zone_config_rc rc = zone_config_create("More", d, &z);
        if (rc != ZONE_CONFIG_OK) {
            CHECK_EQ(rc, ZONE_CONFIG_FULL);
            CHECK_EQ(bridge_device_get(d)->zone, 0);
            return (uint8_t)(d - 1u);
        }
    }
}

static void test_from_nothing(void) {
    start();
    uint8_t a = 0, b = 0;
    /* A new device: no document before it has a zone. */
    CHECK(!get(1, "d/VA1234567891/config", NULL, 3));
    CHECK(!system_home_get(NULL));
    CHECK_EQ(zone_config_create("Lounge", 1, &a), ZONE_CONFIG_OK);
    CHECK(a == 1 && strcmp(bridge_zone_get(1)->name, "Lounge") == 0);
    CHECK(bridge_device_get(1)->zone == 1 && bridge_zone_get(1)->measuring == 1);
    CHECK_EQ(role(1), 0x0D01);
    CHECK(system_home_get(NULL)); /* a home's number was made up */
    w_zone(L(1), L(1));
    CHECK(read_doc(1, "h/9/z/1/config", NULL));
    DOC_IS_WANT();
    /* It asks again with what it holds: unchanged. */
    uint8_t held[8];
    memcpy(held, etag, 8);
    CHECK(get(1, "h/9/z/1/config", held, 3) && ans.code == 0x43 && ans.payload_len == 0);
    /* Its zone has no state yet: on at 20 C, no overlay. */
    static const uint8_t st[] = {0x61, 0x60, 1,    1,    0x61, 0x80, 1,    0,    0x60, 0x20,
                                 1,    1,    0x61, 0xE0, 1,    1,    0x62, 0x00, 2,    0x07,
                                 0xD0, 0x62, 0x40, 1,    0,    0x62, 0xE0, 1,    0};
    CHECK(get(1, "h/9/z/1/s", NULL, 3) && ans.code == 0x45 && ans.payload_len == sizeof st
          && memcmp(ans.payload, st, sizeof st) == 0);
    /* Once the zone runs, a read changes nothing again. */
    struct msg      m = {0};
    struct coap_msg c;
    size_t          len;
    tlv(&m, 0x40A0, 0, 1);
    request(&m, 0x03, "h/9/z/1/act", NULL, NULL, 0);
    CHECK(coap_parse(m.b, m.len, &c) && !zone_config_document_answer(1, &c, out, &len));
    CHECK(!get(1, "h/9/z/1/s", NULL, 3));
    /* Not its zone's, or not a document. */
    CHECK(!get(1, "h/9/z/2/config", NULL, 3) && !get(1, "h/9/c/1/config", NULL, 3));
    CHECK(!get(1, "d/VA1234567891/lock", NULL, 3) && !get(63, "d/VA1/config", NULL, 3));
    /* A second valve: a member, and both documents name it. */
    CHECK_EQ(zone_config_device_set(2, a), ZONE_CONFIG_OK);
    CHECK(role(1) == 0x0D01 && role(2) == 0x0501);
    w_zone(L(1, 2), L(1, 2));
    CHECK(read_doc(1, "h/9/z/1/config", held));
    DOC_IS_WANT();
    CHECK(doc_len > 256u && read_doc(2, "h/9/z/1/config", NULL));
    DOC_IS_WANT();
    /* A sensor that joins is a member, until it is chosen. */
    CHECK_EQ(zone_config_device_set(3, a), ZONE_CONFIG_OK);
    CHECK(role(3) == 0x0501 && role(1) == 0x0D01);
    w_zone(L(1, 2, 3), L(1, 2));
    CHECK(read_doc(2, "h/9/z/1/config", NULL));
    DOC_IS_WANT();
    CHECK(doc_len > 5u * 64u && read_doc(3, "h/9/z/1/config", NULL));
    DOC_IS_WANT();
    CHECK_EQ(zone_config_measuring_set(a, 3), ZONE_CONFIG_OK);
    CHECK(role(3) == 0x0D01 && role(1) == 0x0501 && role(2) == 0x0501);
    w_zone(L(3, 1, 2), L(1, 2));
    CHECK(read_doc(1, "h/9/z/1/config", NULL));
    DOC_IS_WANT();
    /* It holds that one: 2.03, with the block size it is served in. */
    CHECK(read_doc(3, "h/9/z/1/config", NULL));
    memcpy(held, etag, 8);
    CHECK(read_doc(3, "h/9/z/1/config", held) && ans.code == 0x43);
    /* A smaller block than it is given is as it asks. */
    CHECK(get(3, "h/9/z/1/config", NULL, 0x11) && ans.payload_len == 32u
          && memcmp(ans.payload, want_b + 32, 32) == 0);
    /* The chosen one moves away: another valve, the first that is left. */
    CHECK(zone_config_create("Study", 3, &b) == ZONE_CONFIG_OK && b == 2);
    CHECK(role(3) == 0x0D02 && role(1) == 0x0D01 && role(2) == 0x0501);
    CHECK_EQ(bridge_zone_get(1)->measuring, 1);
}

static bool told_is(uint8_t slot, const uint8_t *body, size_t n) {
    static const uint8_t opts[] = {0x72, 0xFF, 0xFF, 0x41, 'd', 0x06, 'c', 'o', 'n', 'f', 'i', 'g'};
    static const uint8_t cf[]   = {0x11, 0x2A, 0xFF};
    uint8_t              iid[8];
    const uint8_t       *b = sent.b + 8u + sizeof opts;
    return device_slot_iid_get(slot, iid) && memcmp(sent.iid, iid, 8) == 0 && sent.b[0] == 0x44
           && sent.b[1] == 0x03 && memcmp(sent.b + 8, opts, sizeof opts) == 0
           && sent.len == 8u + sizeof opts + (n != 0 ? sizeof cf + n : 0u)
           && (n == 0 || (memcmp(b, cf, sizeof cf) == 0 && memcmp(b + sizeof cf, body, n) == 0));
}

/* The write a valve gets: its document as it reads it, and its ETag. */
static bool told_valve(uint8_t slot) {
    static const uint8_t ff[8] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    CHECK(read_doc(slot, "d/VA1234567890/config", ff));
    memcpy(doc + doc_len, "\x01\x5A\x08", 3);
    memcpy(doc + doc_len + 3u, etag, 8);
    return told_is(slot, doc, doc_len + 11u);
}

/* The valve's document as the cloud writes it (freedo captureConfigBody).
 * The write ends with its ETag; the answer to a read has it as an option
 * alone. */
static void test_device_document(void) {
    start();
    struct msg m = {0};
    tlv(&m, 0x0143, 0, 1);
    tlv(&m, 0x0140, 0x00B4, 2);
    tlv(&m, 0x015C, 0x0074CBB1, 4);
    tlv(&m, 0x015E, 0x0D03, 2);
    request(&m, 0x03, "d/config", NULL, NULL, 0);
    down(1, &m);
    /* An adopted device that holds a document keeps it, and one that was
     * reset gets it again. */
    static const uint8_t held[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    acts(1, "h/7654321/z/3/act", 2);
    CHECK(!get(1, "d/VA1234567891/config", held, 3) && !get(1, "h/7654321/z/3/config", held, 3));
    CHECK(!get(1, "d/VA1234567891/config", NULL, 0x13)); /* in the middle of a server's */
    CHECK(read_doc(1, "d/VA1234567891/config", NULL));
    static const uint8_t cap[] = {0x01, 0x43, 1,    0,    0x01, 0x40, 2,    0x00, 0xB4, 0x01, 0x5D,
                                  2,    0x00, 0x70, 0x01, 0x5C, 4,    0x00, 0x74, 0xCB, 0xB1, 0x02,
                                  0xB3, 1,    0,    0x02, 0x1A, 2,    0,    0,    0x01, 0x49, 1,
                                  0,    0x01, 0x5E, 2,    0x0D, 0x03, 0x01, 0x58, 2,    0x02, 0x00};
    CHECK(doc_len == sizeof cap && doc_len == 44u && memcmp(doc, cap, sizeof cap) == 0);
    /* The sensor's (PROTOCOL.md:2607), with its offset. */
    CHECK_EQ(zone_config_device_set(3, 3), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_offset_set(3, -20), ZONE_CONFIG_OK);
    CHECK(read_doc(3, "d/SU1234567893/config", NULL));
    static const uint8_t sen[] = {0x01, 0x43, 1,    0,    0x01, 0x40, 2,    0xFF, 0xEC, 0x01,
                                  0x5C, 4,    0x00, 0x74, 0xCB, 0xB1, 0x02, 0xB3, 1,    0,
                                  0x01, 0x5E, 2,    0x05, 0x03, 0x01, 0x58, 2,    0x02, 0x00};
    CHECK(doc_len == sizeof sen && memcmp(doc, sen, sizeof sen) == 0);
    /* The edit reaches the adopted device whatever it holds: the whole
     * document, 55 bytes, as the cloud's. */
    CHECK(get(1, "d/VA1234567891/config", held, 3) && ans.code == 0x45);
    zone_config_poll(1000);
    CHECK(sent.n == 1 && told_valve(1) && doc_len + 11u == 55u);
    CHECK(memcmp(doc, cap, sizeof cap) == 0);
    zone_config_poll(61000);
    CHECK(sent.n == 2 && told_is(3, NULL, 0));
    /* Another offset for a device of ours reaches it too. */
    CHECK(read_doc(3, "h/9/z/3/config", NULL) && read_doc(1, "h/9/z/3/config", NULL));
    CHECK_EQ(zone_config_due_get(), 0u);
    CHECK_EQ(zone_config_offset_set(3, -20), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_due_get(), 0u);
    CHECK_EQ(zone_config_offset_set(3, 50), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_due_get(), 8u);
    CHECK_EQ(zone_config_offset_set(3, 1001), ZONE_CONFIG_OFFSET);
    CHECK_EQ(zone_config_offset_set(9, 0), ZONE_CONFIG_NO_DEVICE);
}

/* An edit is saved at once, and each device keeps what it has until its own offset is known, which
 * goes on being learned. */
static void test_offsets_first(void) {
    start();
    LIVE(1, 2, 3, 4, 5);
    is_a(4, "VA1234567894");
    is_a(5, "SU1234567895");
    acts(4, "h/7/z/5/act", 1);
    acts(1, "h/7/z/6/act", 1);
    acts(2, "h/7/z/6/act", 2);
    CHECK_EQ(zone_config_device_set(1, 5), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_measuring_set(5, 1), ZONE_CONFIG_OK);
    CHECK(bridge_device_get(1)->zone == 5 && bridge_device_get(4)->zone == 5);
    CHECK_EQ(zone_config_device_needs_get(4), BRIDGE_DEVICE_NEEDS_REPORTS);
    CHECK_EQ(zone_config_device_needs_get(1), 0);
    CHECK(bridge_device_is_due(4) && !read_doc(4, "d/VA1234567894/config", NULL));
    CHECK(read_doc(1, "d/VA1234567891/config", NULL));
    /* It still reports as its old zone's owner, which moves nothing. */
    CHECK_EQ(zone_config_device_set(4, 6), ZONE_CONFIG_OK);
    acts(4, "h/7/z/5/act", 1);
    CHECK(bridge_device_get(4)->zone == 6 && bridge_zone_get(5)->measuring == 1);
    /* Nor is it told. */
    sent.n = 0;
    for (uint32_t t = 1000; t < 1000u + 10u * ZONE_CONFIG_TELL_MS; t += ZONE_CONFIG_TELL_MS) {
        zone_config_poll(t);
        CHECK(sent.n == 0 || !told_is(4, NULL, 0));
    }
    for (unsigned i = 0; i < 3u; i++) {
        reads(4, "d/VA1234567894/sen", 2000, 2160);
    }
    CHECK_EQ(zone_config_device_needs_get(4), 0);
    CHECK(read_doc(4, "d/VA1234567894/config", NULL));
    CHECK(memcmp(doc + 4, "\x01\x40\x02\xFF\x60", 5) == 0);
    /* A sensor's cannot be learned: 0, and it goes on reading as not known. */
    int16_t c100;
    CHECK_EQ(zone_config_device_set(5, 5), ZONE_CONFIG_OK);
    CHECK(read_doc(5, "d/SU1234567895/config", NULL));
    CHECK(memcmp(doc + 4, "\x01\x40\x02\x00\x00", 5) == 0);
    CHECK(!bridge_device_offset_get(5, &c100));
}

static void test_refused(void) {
    start();
    uint8_t z = 0, y = 0;
    CHECK_EQ(zone_config_create("", 1, &z), ZONE_CONFIG_NAME);
    CHECK_EQ(zone_config_create(NULL, 1, &z), ZONE_CONFIG_NAME);
    CHECK_EQ(zone_config_create("A name of forty-one characters: too long.", 1, &z), ZONE_CONFIG_NAME);
    CHECK_EQ(zone_config_create("a\nb", 1, &z), ZONE_CONFIG_NAME);
    CHECK_EQ(zone_config_create("Hall", 1, &z), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_set(1, 9), ZONE_CONFIG_NO_ZONE);
    CHECK_EQ(zone_config_device_set(9, z), ZONE_CONFIG_NO_DEVICE);
    CHECK_EQ(zone_config_device_set(200, z), ZONE_CONFIG_NO_DEVICE);
    CHECK_EQ(zone_config_create("None", 9, &y), ZONE_CONFIG_NO_DEVICE);
    CHECK_EQ(zone_config_create("None", BRIDGE_DEVICE_NONE, &y), ZONE_CONFIG_NO_DEVICE);
    CHECK(y == 0 && bridge_zone_get(2) == NULL);
    CHECK_EQ(zone_config_measuring_set(z, 2), ZONE_CONFIG_NOT_IN_ZONE);
    CHECK_EQ(zone_config_name_set(9, "x"), ZONE_CONFIG_NO_ZONE);
    CHECK_EQ(zone_config_name_set(z, "Landing"), ZONE_CONFIG_OK);
    CHECK(strcmp(bridge_zone_get(z)->name, "Landing") == 0);
    CHECK_EQ(zone_config_device_set(1, z), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_delete(z), ZONE_CONFIG_HAS_DEVICES);
    CHECK_EQ(zone_config_delete(9), ZONE_CONFIG_NO_ZONE);
    /* It goes with its last device; the next of its number is another zone. */
    CHECK_EQ(zone_config_create("Attic", 2, &y), ZONE_CONFIG_OK);
    uint8_t again = 0;
    CHECK_EQ(zone_config_device_set(2, z), ZONE_CONFIG_OK);
    CHECK(bridge_zone_get(y) == NULL);
    CHECK(zone_config_create("Cellar", 2, &again) == ZONE_CONFIG_OK && again == y + 1);
    CHECK_EQ(zone_config_device_set(2, z), ZONE_CONFIG_OK);
    /* Its number comes round again. */
    for (unsigned n = 0; again != y && n < BRIDGE_ZONE_NUMBER_MAX; n++) {
        CHECK_EQ(zone_config_create("Cellar", 2, &again), ZONE_CONFIG_OK);
        CHECK(again != 0 && again != z && again <= BRIDGE_ZONE_NUMBER_MAX);
    }
    CHECK_EQ(again, y);
    /* Every zone taken. */
    CHECK_EQ(zones_fill(), 20u + BRIDGE_ZONES_MAX - 3u);
    /* A device of a kind not known may drive the boiler. The zone's devices keep what they have
     * until it says what it is, and only that one cannot be put in a zone. */
    LIVE(1, 2, 3, 4);
    CHECK_EQ(zone_config_device_set(4, z), ZONE_CONFIG_UNKNOWN_KIND);
    CHECK_EQ(zone_config_device_set(2, z), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_needs_get(2), BRIDGE_DEVICE_NEEDS_CONTROLLER);
    CHECK(!get(1, "d/VA1234567891/config", NULL, 3) && bridge_device_get(2)->zone == z);
    is_new(4, "VA1234567894");
    CHECK_EQ(zone_config_device_needs_get(2), 0);
    CHECK(get(1, "d/VA1234567891/config", NULL, 3) && get(2, "d/VA1234567892/config", NULL, 3));
}

static void number(uint8_t slot, uint8_t code, const char *path, uint16_t tag, uint32_t v) {
    struct msg m = {0};
    tlv(&m, tag, v, 2);
    request(&m, code, path, NULL, NULL, 0);
    up(slot, &m, 1);
}

/* A home of a thermostat in zone 1, which drives the boiler and the hot
 * water, and a valve in zone 2, both adopted. */
static void start_heated(void) {
    struct msg m = {0};
    start();
    LIVE(1, 2, 3, 4);
    is_a(4, "RU1234567894");
    tlv(&m, 0x0143, 0, 1);
    tlv(&m, 0x0140, 0, 1);
    tlv(&m, 0x015D, 71, 2);
    tlv(&m, 0x015C, 0x0074CBB1, 4);
    tlv(&m, 0x015E, 0x0D00, 2);
    tlv(&m, 0x015E, 0x0B01, 2);
    tlv(&m, 0x015E, 0x0202, 2);
    request(&m, 0x03, "d/config", NULL, NULL, 0);
    down(4, &m);
    tlv(&m, 0x2040, 4800, 2);
    device_document(4, "h/7654321/c/1/config", &m);
    cloud_zone_write(4, 1, 0);
    cloud_zone_write(1, 2, 0);
}

#define ZONES_OF_ONE 10u /* what tado's help gives for one controller; more are taken */
static uint8_t controller_of(uint8_t zone) {
    uint8_t dev = 0;
    CHECK_EQ(zone_config_controller_get(zone, &dev), ZONE_CONFIG_OK);
    return dev;
}

/* The owner removes the thermostat that drives the boiler, with a server's
 * documents still: each zone goes on by itself, not only the one it was in. */
static void test_wall_removed(void) {
    start_heated();
    cloud_zone_write(2, 3, 0);
    SOURCE_DOCUMENT(4, 0x0D, 0, 0x0B, 1, 0x02, 2, 0x02, 3);
    CHECK_EQ(zone_config_due_get(), 0);
    leaves(4, true);
    zone_config_poll(1000);
    CHECK_EQ(zone_config_due_get(), 0x06u);
    CHECK(role(1) == 0x0D02 && role(2) == 0x0D03);
    w_zone(L(1), L(1));
    CHECK(read_doc(1, "h/7654321/z/2/config", NULL));
    DOC_IS_WANT();
    /* Another zone was edited, so its documents were this bridge's, but the
     * valve beside it has none yet, and an offset that is not known. */
    start_heated();
    LIVE(1, 2, 3, 4, 5);
    is_a(5, "VA1234567895");
    cloud_zone_write(5, 1, 0);
    system_device_clear(5);
    CHECK_EQ(zone_config_device_set(2, 2), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_due_get(), 0x16u);
    leaves(4, true);
    zone_config_poll(1000);
    CHECK_EQ(zone_config_due_get(), 0x26u);
    CHECK_EQ(zone_config_device_needs_get(5), BRIDGE_DEVICE_NEEDS_REPORTS);
    CHECK(!read_doc(5, "d/VA1234567895/config", NULL));
    system_offset_set(5, 30);
    CHECK(read_doc(5, "d/VA1234567895/config", NULL));
    /* Another wall thermostat does not take its place: that is for the owner to say. */
    start_heated();
    LIVE(1, 2, 3, 4, 5);
    is_new(5, "RU1234567895");
    leaves(4, true);
    number(5, 0x03, "h/7654321/c/1/act", 0x40A0, 0);
    zone_config_poll(1000);
    CHECK_EQ(zone_config_due_get(), 0x02u);
    CHECK_EQ(controller_of(2), BRIDGE_DEVICE_NONE);
    /* Not known which one drives it, or what a device is: it may be that one. */
    start();
    LIVE(1, 2, 3, 4, 5);
    is_new(4, "RU1234567894");
    acts(1, "h/7/z/5/act", 1);
}

static void test_wall(void) {
    static const uint8_t held[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    start_heated();
    CHECK(bridge_device_get(4)->zone == 1 && bridge_device_get(1)->zone == 2);
    CHECK(bridge_zone_get(1)->measuring == 4 && bridge_zone_get(2)->measuring == 1);
    /* It keeps the cloud's until an edit. */
    CHECK(!get(4, "d/RU1234567894/config", held, 3));
    CHECK_EQ(zone_config_device_set(2, 2), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_due_get(), 0x16u);
    /* Its document in the cloud's order, with no 021a, 0149 or 015a. */
    CHECK(read_doc(4, "d/RU1234567894/config", held));
    static const uint8_t ru[] = {
        0x01, 0x43, 1,    0,    0x01, 0x40, 2,    0,    0,    0x01, 0x5D, 2,    0, 71,   0x01,
        0x5C, 4,    0x00, 0x74, 0xCB, 0xB1, 0x02, 0xB3, 1,    0,    0x01, 0x5E, 2, 0x0D, 0x00,
        0x01, 0x5E, 2,    0x0B, 0x01, 0x01, 0x5E, 2,    0x02, 0x02, 0x01, 0x58, 2, 0,    0};
    CHECK(doc_len == sizeof ru && memcmp(doc, ru, sizeof ru) == 0);
    uint8_t own[8];
    memcpy(own, etag, 8);
    /* Then the circuit's, as it was learned, and the zones'. */
    CHECK(read_doc(4, "h/7654321/c/1/config", NULL) && doc_len == 5u
          && memcmp(doc, "\x20\x40\x02\x12\xC0", 5) == 0);
    CHECK(!get(4, "h/7654321/c/2/config", NULL, 3) && !get(1, "h/7654321/c/1/config", NULL, 3));
    CHECK_EQ(zone_config_due_get(), 0x16u); /* the zones' are still to follow */
    /* Two valves in a zone it only heats, as freedo's zone 5: 442 bytes
     * there, with longer addresses. */
    w_heated(L(1, 2), L(1, 2), 4);
    CHECK(read_doc(1, "h/7654321/z/2/config", NULL));
    DOC_IS_WANT();
    CHECK(read_doc(4, "h/7654321/z/2/config", NULL));
    DOC_IS_WANT();
    w_heated(L(4), L(-1), 4);
    CHECK(read_doc(4, "h/7654321/z/1/config", NULL));
    DOC_IS_WANT();
    CHECK(role(1) == 0x0D02 && role(2) == 0x0502);
    /* The hot water's, as captured. */
    want_n = 0;
    w_num(0x6020, 2, 1);
    w_num(0x63E0, 1, 1);
    w_uri(0x63A0, 4, "s");
    w_uri(0x8400, 4, "p");
    w_uri(0x8400, 4, "p");
    w_uri(0x8000, 4, "s");
    CHECK(read_doc(4, "h/7654321/z/0/config", NULL));
    DOC_IS_WANT();
    CHECK(!get(1, "h/7654321/z/0/config", NULL, 3));
    CHECK_EQ(zone_config_due_get(), 0x06u);
    /* Another owner of a zone it only heats: the same records, but it must
     * read again to follow that device. */
    CHECK(read_doc(4, "d/RU1234567894/config", own) && ans.code == 0x43);
    CHECK_EQ(zone_config_measuring_set(2, 2), ZONE_CONFIG_OK);
    CHECK(read_doc(4, "d/RU1234567894/config", own) && ans.code == 0x45);
    CHECK(memcmp(doc, ru, sizeof ru) == 0 && memcmp(etag, own, 8) != 0);
    memcpy(own, etag, 8);
    /* And another flow limit. */
    CHECK_EQ(zone_config_water_max_set(4, 55), ZONE_CONFIG_OK);
    CHECK(read_doc(4, "d/RU1234567894/config", own) && ans.code == 0x45);
    /* A valve of its zone measures it: role 03, never 0d or 05. */
    CHECK_EQ(zone_config_device_set(1, 1), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_measuring_set(1, 1), ZONE_CONFIG_OK);
    /* It is told with an empty write, as it takes no other. */
    unsigned n = 0;
    for (uint32_t t = 1000; t < 400000u && !(sent.n != n && told_is(4, NULL, 0)); t += 60000u) {
        n = sent.n;
        zone_config_poll(t);
    }
    CHECK(told_is(4, NULL, 0));
    CHECK(read_doc(4, "d/RU1234567894/config", own));
    CHECK(memcmp(doc + 25, "\x01\x5E\x02\x0D\x00\x01\x5E\x02\x03\x01", 10) == 0);
    w_heated(L(1, 4), L(1), 4);
    CHECK(read_doc(4, "h/7654321/z/1/config", NULL));
    DOC_IS_WANT();
    /* What the owner hears before removing one. */
    /* It leaves: the zones no longer name it. */
    zone_config_poll(500000);
    leaves(4, true);
    zone_config_poll(560000);
    CHECK(role(1) == 0x0D01 && role(2) == 0x0D02);
    CHECK_EQ(zone_config_due_get() & 0x10u, 0u);
    w_zone(L(2), L(2));
    CHECK(read_doc(2, "h/7654321/z/2/config", NULL));
    DOC_IS_WANT();
}

/* A home with a wireless receiver, which switches the hot water; a sensor to control
 * that from; and zones 2 and 3. */
static void start_receiver(void) {
    start();
    LIVE(1, 2, 3, 4, 5);
    is_a(4, "BP1234567894"); /* its offset is not known, nor needed */
    is_new(5, "SU1234567895");
    cloud_zone_write(1, 2, 0);
    cloud_zone_write(2, 3, 0);
    number(4, 0x03, "h/7/c/1/act", 0x40A0, 0);
    hot_water_report(5, 1);
    hot_water_report(4, 1);
}
/* All of it seen while a server ran the home, which has zone 3 on its own. */
static void start_relay(void) {
    struct msg m = {0};
    start_receiver();
    number(4, 0x03, "h/7/hvac/codes", 0x015D, 112); /* a wall thermostat's is never this */
    tlv(&m, 0x2040, 4800, 2);
    device_document(4, "h/7/c/1/config", &m);
    SOURCE_DOCUMENT(4, 0x0D, 0, 0x02, 2);
    zone_config_boot();
}

/* What is missing for it holds back its documents alone: the zones can be changed. */
static void test_held(void) {
    static const uint8_t held[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    uint8_t              z       = 0;
    start_receiver();
    CHECK(controller_of(2) == 4 && controller_of(3) == 4);
    CHECK_EQ(zone_config_device_needs_get(4),
             BRIDGE_DEVICE_NEEDS_INTERFACE | BRIDGE_DEVICE_NEEDS_WATER_MAX);
    CHECK_EQ(zone_config_check(), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_set(3, 3), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_due_get(), 0x1Cu);
    w_heated(L(2, 3), L(2), 4);
    CHECK(read_doc(2, "h/7/z/3/config", NULL));
    DOC_IS_WANT();
    /* It keeps what it has, also after a reset, and is told nothing. */
    CHECK(!get(4, "d/BP1234567894/config", held, 3) && !get(4, "d/BP1234567894/config", NULL, 3));
    CHECK(!get(4, "h/7/z/3/config", held, 3) && !get(4, "h/7/c/1/config", NULL, 3));
    for (uint32_t t = 1000; t < 20u * ZONE_CONFIG_TELL_MS; t += ZONE_CONFIG_TELL_MS) {
        const unsigned n = sent.n;
        zone_config_poll(t);
        CHECK(sent.n == n || !told_is(4, NULL, 0));
    }
    CHECK_EQ(sent.n, 10);
    CHECK_EQ(zone_config_create("Study", 3, &z), ZONE_CONFIG_OK);
    /* Its report and the owner give the rest. */
    number(4, 0x03, "h/7/hvac/codes", 0x015D, 71);
    CHECK_EQ(zone_config_device_needs_get(4), BRIDGE_DEVICE_NEEDS_WATER_MAX);
    CHECK_EQ(zone_config_water_max_set(4, 50), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_needs_get(4), 0);
    CHECK(read_doc(4, "d/BP1234567894/config", held) && ans.code == 0x45);
    CHECK(read_doc(4, "h/7/c/1/config", NULL) && doc_len == 5u
          && memcmp(doc, "\x20\x40\x02\x13\x88", 5) == 0);
    CHECK_EQ(zone_config_device_set(1, z), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_measuring_set(z, 1), ZONE_CONFIG_OK);
    zone_config_poll(21u * ZONE_CONFIG_TELL_MS);
    CHECK(told_is(4, NULL, 0));
}

/* What the owner sets stands, whatever a device or a server's document says. */
static void test_settings(void) {
    struct msg m = {0};
    uint8_t    own[8], c = 0, dev = 0;
    uint16_t   id    = 0;
    bool       wired = false;
    start_heated();
    /* The first values. */
    CHECK(zone_config_controls_get(4, &wired) == ZONE_CONFIG_OK && wired);
    CHECK(zone_config_interface_get(4, &id) && id == 71);
    CHECK(zone_config_water_max_get(4, &c) && c == 48);
    CHECK(zone_config_hot_water_get(&dev) && dev == 4);
    CHECK_EQ(zone_config_due_get(), 0); /* taking over changes nothing */
    CHECK_EQ(zone_config_water_max_set(4, 48), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_interface_set(4, 71), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_hot_water_set(4), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controls_set(4, true), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_due_get(), 0);
    /* The owner's: it alone hears of it. */
    CHECK_EQ(zone_config_water_max_set(4, 55), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_due_get(), 0x10u);
    CHECK(read_doc(4, "d/RU1234567894/config", NULL));
    memcpy(own, etag, 8);
    /* The rest of the circuit's document stays. */
    tlv(&m, 0x2041, 7, 1);
    tlv(&m, 0x2040, 3500, 2);
    device_document(4, "h/7654321/c/1/config", &m);
    CHECK(read_doc(4, "h/7654321/c/1/config", NULL) && doc_len == 9u
          && memcmp(doc, "\x20\x40\x02\x15\x7C\x20\x41\x01\x07", 9) == 0);
    CHECK(zone_config_water_max_get(4, &c) && c == 55);
    CHECK_EQ(zone_config_water_max_set(4, 50), ZONE_CONFIG_OK);
    CHECK(read_doc(4, "d/RU1234567894/config", own) && ans.code == 0x45);
    /* Another interface that it reports is not taken, one that is set is. */
    number(4, 0x03, "h/7654321/hvac/codes", 0x015D, 80);
    zone_config_poll(1000);
    CHECK(zone_config_interface_get(4, &id) && id == 71);
    CHECK_EQ(zone_config_interface_set(4, 80), ZONE_CONFIG_OK);
    CHECK(read_doc(4, "d/RU1234567894/config", NULL));
    CHECK(memcmp(doc + 9, "\x01\x5D\x02\x00\x50", 5) == 0);
    /* No hot water, though it asks for it; then again. */
    CHECK_EQ(zone_config_hot_water_set(BRIDGE_DEVICE_NONE), ZONE_CONFIG_OK);
    CHECK(bridge_system_hot_water_device_get(&dev) && dev == BRIDGE_DEVICE_NONE);
    hot_water_report(4, 5);
    CHECK(zone_config_hot_water_get(&dev) && dev == BRIDGE_DEVICE_NONE);
    CHECK(!get(4, "h/7654321/z/0/config", NULL, 3));
    CHECK(read_doc(4, "d/RU1234567894/config", NULL));
    CHECK(memcmp(doc + 25, "\x01\x5E\x02\x0B\x01", 5) == 0);
    CHECK_EQ(zone_config_hot_water_set(4), ZONE_CONFIG_OK);
    CHECK(get(4, "h/7654321/z/0/config", NULL, 3));
    /* A sensor to control it from, once it has a zone. */
    CHECK_EQ(zone_config_hot_water_control_set(3), ZONE_CONFIG_NEEDS_ZONE);
    CHECK_EQ(zone_config_device_set(3, 2), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_hot_water_control_set(3), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_hot_water_control_get(), 3);
    CHECK_EQ(zone_config_hot_water_control_set(1), ZONE_CONFIG_INVALID);
    CHECK_EQ(zone_config_hot_water_control_set(4), ZONE_CONFIG_INVALID);
    /* All of it over a restart, and what is still to be read. */
    const uint64_t was = zone_config_due_get();
    CHECK_EQ(was, 0x1Au); /* and those of the sensor's zone */
    restart();
    CHECK_EQ(zone_config_due_get(), was);
    CHECK(zone_config_controls_get(4, &wired) == ZONE_CONFIG_OK && wired);
    CHECK(zone_config_interface_get(4, &id) && id == 80);
    CHECK(zone_config_water_max_get(4, &c) && c == 50);
    CHECK(zone_config_hot_water_get(&dev) && dev == 4);
    CHECK_EQ(zone_config_hot_water_control_get(), 3);
    CHECK_EQ(zone_config_hot_water_control_set(BRIDGE_DEVICE_NONE), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_hot_water_control_get(), BRIDGE_DEVICE_NONE);
    /* It heats by this bridge's documents: those of its zone take that back. */
    CHECK_EQ(zone_config_controls_set(4, false), ZONE_CONFIG_OK);
}

/* A limit set before the thermostat's offset is known does not stop it being learned. */
static void test_offset_after(void) {
    start();
    LIVE(1, 2, 3, 4);
    is_a(4, "RU1234567894");
    cloud_zone_write(4, 1, 0);
    number(4, 0x03, "h/7/c/1/act", 0x40A0, 0);
    CHECK_EQ(zone_config_water_max_set(4, 50), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_check(), ZONE_CONFIG_OK); /* a zone that is not its own can be changed */
    CHECK(zone_config_device_needs_get(4) & BRIDGE_DEVICE_NEEDS_REPORTS);
    for (unsigned i = 0; i < 3u; i++) {
        reads(4, "d/RU1234567894/sen", 2000, 2160);
    }
    CHECK(!(zone_config_device_needs_get(4) & BRIDGE_DEVICE_NEEDS_REPORTS));
}

/* It is told of an edit as the wall thermostat that drives the boiler is. */
static void test_receiver(void) {
    static const uint8_t held[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    uint8_t              z       = 0, own[8];
    start_relay();
    CHECK(controller_of(2) == 4 && controller_of(3) == BRIDGE_DEVICE_NONE);
    CHECK_EQ(zone_config_hot_water_control_get(), 5);
    /* It keeps the server's documents until an edit. */
    CHECK(!get(4, "d/BP1234567894/config", held, 3));
    CHECK_EQ(zone_config_device_set(2, 2), ZONE_CONFIG_OK);
    CHECK(bridge_device_is_due(4) && bridge_device_is_due(1) && !bridge_device_is_due(5));
    zone_config_poll(500);
    CHECK(sent.n == 1 && told_is(4, NULL, 0)); /* first */
    /* The circuit's and a zone's documents alone do not say that it has read its own. */
    CHECK(read_doc(4, "h/7/c/1/config", NULL) && read_doc(4, "h/7/z/2/config", NULL)
          && read_doc(4, "h/7/z/0/config", NULL));
    CHECK(bridge_device_is_due(4));
    /* As a thermostat's in no zone, but with no offset. */
    CHECK(read_doc(4, "d/BP1234567894/config", held));
    static const uint8_t bp[] = {0x01, 0x43, 1,    0,    0x01, 0x5D, 2,    0,    112,  0x01, 0x5C,
                                 4,    0,    0,    0,    7,    0x02, 0xB3, 1,    0,    0x01, 0x5E,
                                 2,    0x0D, 0x00, 0x01, 0x5E, 2,    0x02, 0x02, 0x01, 0x58, 2,
                                 0,    0};
    CHECK(doc_len == sizeof bp && memcmp(doc, bp, sizeof bp) == 0);
    memcpy(own, etag, 8);
    CHECK(read_doc(4, "h/7/c/1/config", NULL) && doc_len == 5u);
    w_heated(L(1, 2), L(1, 2), 4);
    CHECK(read_doc(4, "h/7/z/2/config", held));
    DOC_IS_WANT();
    CHECK(bridge_device_is_due(4)); /* the hot water's follows */
    CHECK(read_doc(1, "h/7/z/2/config", NULL));
    DOC_IS_WANT();
    CHECK(!get(4, "h/7/z/3/config", NULL, 3));
    /* The hot water's names the sensor too, which keeps what it has. */
    want_n = 0;
    w_num(0x6020, 2, 1);
    w_num(0x63E0, 1, 1);
    w_uri(0x63A0, 4, "s");
    w_uri(0x8400, 4, "p");
    w_uri(0x8400, 4, "p");
    w_uri(0x8000, 4, "s");
    w_uri(0x8400, 5, "p");
    w_uri(0x8000, 5, "s");
    CHECK(read_doc(4, "h/7/z/0/config", NULL));
    DOC_IS_WANT();
    CHECK(!bridge_device_is_due(4) && bridge_device_is_due(1));
    CHECK(!get(5, "h/7/z/0/config", NULL, 3) && !get(5, "d/SU1234567895/config", NULL, 3));
    /* Another device measures: it must read again to follow that one. */
    CHECK_EQ(zone_config_measuring_set(2, 2), ZONE_CONFIG_OK);
    CHECK(read_doc(4, "d/BP1234567894/config", own) && ans.code == 0x45);
    memcpy(own, etag, 8);
    /* The zone that measures by the device that leaves it. */
    CHECK_EQ(zone_config_create("Study", 2, &z), ZONE_CONFIG_OK);
    CHECK_EQ(controller_of(z), 4);
    CHECK(read_doc(4, "d/BP1234567894/config", own) && ans.code == 0x45);
    w_heated(L(1), L(1), 4);
    CHECK(read_doc(4, "h/7/z/2/config", NULL));
    DOC_IS_WANT();
    /* A zone's controller, to none and back. */
    CHECK_EQ(zone_config_controller_set(2, BRIDGE_DEVICE_NONE), ZONE_CONFIG_OK);
    CHECK(!get(4, "h/7/z/2/config", NULL, 3));
    w_zone(L(1), L(1));
    CHECK(read_doc(1, "h/7/z/2/config", NULL));
    DOC_IS_WANT();
    CHECK_EQ(zone_config_controller_set(2, 4), ZONE_CONFIG_OK);
    CHECK(get(4, "h/7/z/2/config", NULL, 3));
    CHECK_EQ(zone_config_controller_set(2, 1), ZONE_CONFIG_CONTROLLER);
    /* A receiver is never in a zone, and measures nothing. */
    CHECK_EQ(zone_config_device_set(4, 2), ZONE_CONFIG_NOT_FOR_ZONE);
    uint8_t none = 0;
    CHECK(zone_config_create("None", 4, &none) == ZONE_CONFIG_NOT_FOR_ZONE && none == 0);
    CHECK_EQ(zone_config_offset_set(4, 150), ZONE_CONFIG_NOT_FOR_ZONE);
    /* Its last device leaves: the zone goes. */
    CHECK_EQ(zone_config_device_set(2, 2), ZONE_CONFIG_OK);
    CHECK(bridge_zone_get(z) == NULL);
    /* The sensor of the hot water leaves: the receiver's documents named it. */
    CHECK(read_doc(4, "d/BP1234567894/config", NULL) && read_doc(4, "h/7/z/2/config", NULL)
          && read_doc(4, "h/7/z/0/config", NULL));
    CHECK(!bridge_device_is_due(4));
    leaves(5, true);
    CHECK(bridge_device_is_due(4));
    CHECK_EQ(zone_config_hot_water_control_get(), BRIDGE_DEVICE_NONE);
    CHECK(read_doc(4, "h/7/z/0/config", NULL));
    want_n = 0;
    w_num(0x6020, 2, 1);
    w_num(0x63E0, 1, 1);
    w_uri(0x63A0, 4, "s");
    w_uri(0x8400, 4, "p");
    w_uri(0x8400, 4, "p");
    w_uri(0x8000, 4, "s");
    DOC_IS_WANT();
}

/* A receiver comes to a home whose thermostat drives the boiler, and takes over once the
 * owner says so. */
static void test_two_relays(void) {
    uint8_t dev;
    start_heated();
    CHECK_EQ(controller_of(2), 4);
    LIVE(1, 2, 3, 4, 5);
    is_new(5, "BP1234567895");
    number(5, 0x03, "h/7654321/c/1/act", 0x40A0, 0);
    CHECK_EQ(controller_of(2), 4);
    CHECK_EQ(zone_config_device_set(2, 2), ZONE_CONFIG_OK);
    CHECK(!get(5, "d/BP1234567895/config", NULL, 3));
    leaves(4, true);
    zone_config_poll(1000);
    CHECK_EQ(zone_config_due_get(), 0x06u);
    CHECK_EQ(controller_of(2), BRIDGE_DEVICE_NONE);
    w_zone(L(1, 2), L(1, 2));
    CHECK(read_doc(1, "h/7654321/z/2/config", NULL));
    DOC_IS_WANT();
    /* What the one before had is not taken for its own. */
    CHECK_EQ(zone_config_controller_set(2, 5), ZONE_CONFIG_OK);
    CHECK(controller_of(2) == 5 && zone_config_hot_water_get(&dev) && dev == BRIDGE_DEVICE_NONE);
    CHECK_EQ(zone_config_device_needs_get(5), BRIDGE_DEVICE_NEEDS_INTERFACE); /* it is new */
    zone_config_poll(70000);
    CHECK_EQ(zone_config_due_get(), 0x26u);
    w_heated(L(1, 2), L(1, 2), 5);
    CHECK(read_doc(1, "h/7654321/z/2/config", NULL));
    DOC_IS_WANT();
    CHECK_EQ(zone_config_interface_set(5, 71), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_water_max_set(5, 50), ZONE_CONFIG_OK);
    CHECK(read_doc(5, "d/BP1234567895/config", NULL));
    /* A thermostat that controls nothing: its zone can be changed like any other. */
    start_heated();
    zone_config_poll(1000); /* before it came */
    LIVE(1, 2, 3, 4, 5);
    is_new(5, "RU1234567895");
    cloud_zone_write(5, 3, 0);
    cloud_zone_write(2, 3, 0);
    CHECK_EQ(zone_config_device_set(3, 3), ZONE_CONFIG_HAS_THERMOSTAT); /* a sensor, beside it */
    CHECK_EQ(zone_config_device_set(1, 3), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_needs_get(1), 0);
    CHECK_EQ(zone_config_device_set(4, 3), ZONE_CONFIG_HAS_THERMOSTAT);
    CHECK_EQ(zone_config_controls_set(5, false), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_needs_get(1), 0);
    CHECK_EQ(zone_config_device_set(4, 3), ZONE_CONFIG_HAS_THERMOSTAT); /* whatever they control */
    CHECK_EQ(zone_config_measuring_set(3, 2), ZONE_CONFIG_OK);
    /* A server had both in one zone: they stay, and only one of them can control. */
    start_heated();
    LIVE(1, 2, 3, 4, 5);
    is_new(5, "RU1234567895");
    cloud_zone_write(5, 1, 0);
    CHECK_EQ(zone_config_controls_set(5, false), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controls_set(5, true), ZONE_CONFIG_HAS_THERMOSTAT);
    CHECK_EQ(zone_config_device_set(2, 1), ZONE_CONFIG_OK);
    CHECK(bridge_device_get(4)->zone == 1 && bridge_device_get(5)->zone == 1);
    leaves(5, true);
    zone_config_poll(1000);
    CHECK(zone_config_due_get() & 0x04u);
}

/* Devices leave a home with a receiver. */
static void test_receiver_removed(void) {
    uint8_t   hot;
    /* While it cannot be told, a call for heat may stay. */
    start_receiver();
    LIVE(1, 2, 3, 4, 5, 6);
    is_new(6, "VA1234567896");
    cloud_zone_write(6, 2, 0);
    (void)zone_measuring_set(2, 1);
    /* A stale one, now in another zone, still counts as measuring. */
    (void)zone_measuring_set(2, 6);
    device_zone_set(6, 3, BRIDGE_KIND_VALVE);
    /* A device of a kind not known is no reason. */
    start_relay();
    LIVE(1, 2, 3, 4, 5, 6);
    is_a(6, "VA1234567896"); /* not known where it is */
    /* It is told of a zone with nobody left. */
    start_relay();
    leaves(1, true);
    zone_config_poll(1000);
    CHECK_EQ(zone_config_due_get(), 0x10u);
    CHECK(!get(4, "h/7/z/2/config", NULL, 3));
    CHECK(bridge_zone_get(2) == NULL); /* it went with its only device */
    /* The measuring device with another beside it, and that one. */
    start_relay();
    LIVE(1, 2, 3, 4, 5, 6);
    is_new(6, "VA1234567896");
    cloud_zone_write(6, 2, 0);
    (void)zone_measuring_set(2, 1);
    /* The receiver itself: every zone stays, with no controller, and only those
     * it heated hear of it. */
    start_relay();
    leaves(4, true);
    CHECK(controller_of(2) == BRIDGE_DEVICE_NONE && controller_of(3) == BRIDGE_DEVICE_NONE);
    CHECK(bridge_zone_get(2) != NULL && bridge_zone_get(3) != NULL);
    zone_config_poll(2000);
    CHECK_EQ(zone_config_due_get(), 0x02u);
    w_zone(L(1), L(1));
    CHECK(read_doc(1, "h/7/z/2/config", NULL));
    DOC_IS_WANT();
    CHECK(bridge_system_hot_water_device_get(&hot) && hot == BRIDGE_DEVICE_NONE);
}

/* Its slot is lost, not by the owner: it stays the controller of its zones, and their
 * documents go on naming it. The owner is never stuck: it comes back, or another or none is
 * set. */
static void test_receiver_lost(void) {
    uint8_t dev;
    for (unsigned back = 0; back < 2u; back++) {
        start_relay();
        CHECK_EQ(zone_config_device_set(3, 2), ZONE_CONFIG_OK);
        zone_config_poll(1000);
        leaves(4, false);
        restart();
        CHECK_EQ(zone_config_water_max_set(4, 50), ZONE_CONFIG_NO_DEVICE);
        CHECK_EQ(zone_config_controller_get(2, &dev), ZONE_CONFIG_CONTROLLER_NOT_READY);
        CHECK_EQ(controller_of(3), BRIDGE_DEVICE_NONE);
        CHECK_EQ(zone_config_device_set(3, 3), ZONE_CONFIG_OK);
        w_heated(L(1), L(1), 4);
        CHECK(read_doc(1, "h/7/z/2/config", NULL));
        DOC_IS_WANT();
        if (back) {
            LIVE(1, 2, 3, 4, 5);
            is_a(4, "BP1234567894");
            zone_config_poll(200000);
            CHECK(bridge_device_is_due(4) && controller_of(2) == 4);
            CHECK_EQ(zone_config_device_needs_get(4), 0);
            CHECK(read_doc(4, "d/BP1234567894/config", NULL));
        } else {
            CHECK_EQ(zone_config_controller_set(2, BRIDGE_DEVICE_NONE), ZONE_CONFIG_OK);
            CHECK_EQ(controller_of(2), BRIDGE_DEVICE_NONE);
            zone_config_poll(200000);
            CHECK(bridge_device_is_due(1));
            w_zone(L(1), L(1));
            CHECK(read_doc(1, "h/7/z/2/config", NULL));
            DOC_IS_WANT();
            CHECK_EQ(zone_config_device_set(1, 3), ZONE_CONFIG_OK);
            /* Back, it is told that it has the zone no more. */
            LIVE(1, 2, 3, 4, 5);
            is_a(4, "BP1234567894");
            number(4, 0x03, "h/7/c/1/act", 0x40A0, 0);
            CHECK(bridge_zone_get(2) == NULL);
            zone_config_poll(300000);
            CHECK(bridge_device_is_due(4));
            CHECK(read_doc(4, "d/BP1234567894/config", NULL));
        }
    }
}

/* It hears of a change made while it was away, and of the bridge's documents that others
 * have had since before a restart. */
static void test_receiver_back(void) {
    for (unsigned restarted = 0; restarted < 2u; restarted++) {
        start_relay();
        if (restarted) {
            CHECK_EQ(zone_config_device_set(3, 2), ZONE_CONFIG_OK);
        } else {
            zone_config_poll(1000); /* the first values */
        }
        leaves(4, false);
        if (restarted) {
            restart();
        } else {
            CHECK_EQ(zone_config_device_set(3, 2), ZONE_CONFIG_OK);
        }
        zone_config_poll(200000);
        CHECK(!bridge_device_is_due(4));
        LIVE(1, 2, 3, 4, 5);
        is_a(4, "BP1234567894");
        zone_config_poll(300000);
        CHECK(bridge_device_is_due(4));
    }
}

/* The home has a number, and nothing told it yet: a change is saved and waits for it. With nobody
 * left to tell it the bridge makes one. */
static void test_number_first(void) {
    for (unsigned i = 0; i < 2u; i++) {
        uint8_t z = 0;
        start();
        LIVE(1, 2, 3, 4);
        is_a(4, "BP1234567894");
        CHECK_EQ(zone_config_create("Hall", 1, &z), ZONE_CONFIG_OK);
        zone_config_poll(1000);
        CHECK(!system_home_get(NULL) && sent.n == 0 && bridge_device_is_due(1));
        CHECK(zone_config_device_needs_get(1) & BRIDGE_DEVICE_NEEDS_REPORTS);
        CHECK(!get(1, "d/VA1234567891/config", NULL, 3));
        if (i == 0) {
            number(4, 0x03, "h/7/c/1/act", 0x40A0, 0);
        } else {
            leaves(4, true);
        }
        zone_config_poll(3000);
        CHECK(system_home_get(NULL) && zone_config_device_needs_get(1) == 0);
        CHECK(get(1, "d/VA1234567891/config", NULL, 3) && ans.code == 0x45);
    }
}

/* One that has not said what it is may know the home's number too. */
static void test_number_of_silent(void) {
    uint8_t z = 0;
    start();
    LIVE(1, 2, 3, 4);
    CHECK_EQ(zone_config_create("Hall", 1, &z), ZONE_CONFIG_OK);
    zone_config_poll(1000);
    CHECK(!system_home_get(NULL));
    is_a(4, "BP1234567894");
    number(4, 0x03, "h/7/c/1/act", 0x40A0, 0);
    uint32_t home = 0;
    CHECK(system_home_get(&home) && home == 7);
}

/* A controller does not ask a device that cannot be told yet that it measures: both hear of it
 * once that one can. */
static void test_told_together(void) {
    start_relay();
    LIVE(1, 2, 3, 4, 5, 6);
    is_a(6, "VA1234567896"); /* its offset is not known */
    CHECK_EQ(zone_config_device_needs_get(4), 0);
    CHECK_EQ(zone_config_device_set(6, 2), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_needs_get(4), 0); /* another measures there */
    CHECK_EQ(zone_config_measuring_set(2, 6), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_needs_get(4), BRIDGE_DEVICE_NEEDS_REPORTS);
    CHECK(bridge_device_is_due(4) && !read_doc(4, "d/BP1234567894/config", NULL));
    system_offset_set(6, 0);
    CHECK_EQ(zone_config_device_needs_get(4), 0);
    CHECK(read_doc(4, "d/BP1234567894/config", NULL));
}

static void wall_joins(uint8_t zone);
/* The thermostat 6 speaks of a circuit: a server has it control the heating. */
static void shows(void) {
    number(6, 0x03, "h/7/hvac/codes", 0x015D, 71);
    number(6, 0x03, "h/7/c/2/act", 0x40A0, 0);
}

/* The last device of a zone is lost, and who heated it is not known. That one hears of it once it
 * is. */
static void test_emptied_not_known(void) {
    uint8_t dev = 0;
    start_receiver();
    LIVE(1, 2, 3, 4, 5, 6);
    is_a(6, "BP1234567896");
    CHECK_EQ(bridge_device_get(2)->zone, 3);
    CHECK_EQ(zone_config_device_set(3, 3), ZONE_CONFIG_OK); /* its documents are ours */
    leaves(2, false);
    leaves(3, false);
    zone_config_poll(1000);
    CHECK_EQ(zone_config_controller_get(3, &dev), ZONE_CONFIG_CONTROLLER_NOT_KNOWN);
    CHECK(!bridge_device_is_due(4));
    leaves(6, true);
    zone_config_poll(2000);
    CHECK(controller_of(3) == 4 && bridge_device_is_due(4));
}

/* The same, and the zone goes before it is known. */
static void test_deleted_not_known(void) {
    for (unsigned i = 0; i < 2u; i++) {
        start_receiver();
        LIVE(1, 2, 3, 4, 5, 6);
        is_a(6, "BP1234567896");
        leaves(2, false);
        zone_config_poll(1000);
        CHECK(!bridge_device_is_due(6));
        if (i == 0) {
            CHECK_EQ(zone_config_delete(3), ZONE_CONFIG_OK);
        } else { /* or a zone that is new on the air takes its place */
            (void)zones_fill();
            acts(3, "h/7/z/40/act", 1);
            CHECK(bridge_zone_get(3) == NULL && bridge_zone_get(40) != NULL);
            zone_config_poll(2000);
        }
        CHECK(bridge_device_is_due(4) && bridge_device_is_due(6));
    }
}

/* A device that measured the zone already holds nobody back but itself, though it is silent. */
static void test_silent_measures(void) {
    start_relay();
    system_device_clear(1);
    CHECK_EQ(bridge_zone_get(2)->measuring, 1);
    CHECK_EQ(zone_config_device_set(3, 2), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_needs_get(1), BRIDGE_DEVICE_NEEDS_REPORTS);
    CHECK_EQ(zone_config_device_needs_get(4), 0);
    CHECK(read_doc(4, "d/BP1234567894/config", NULL));
}

/* A thermostat was said to only measure, and is wired after all: it hears what it has not read. */
static void test_wired_after_all(void) {
    start_heated();
    zone_config_poll(1000);
    CHECK_EQ(zone_config_controls_set(4, false), ZONE_CONFIG_OK);
    zone_config_poll(2000);
    CHECK_EQ(controller_of(2), BRIDGE_DEVICE_NONE);
    CHECK(bridge_device_is_due(4)); /* its zone's document says so */
    CHECK_EQ(zone_config_controls_set(4, true), ZONE_CONFIG_OK);
    zone_config_poll(3000);
    CHECK(controller_of(2) == BRIDGE_DEVICE_NONE && bridge_device_is_due(4));
    /* Held back, it may go on for a zone that it lost: the owner is to know. */
    start_relay();
    wall_joins(3);
    CHECK_EQ(zone_config_controls_set(6, true), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controller_set(2, 6), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controls_set(6, false), ZONE_CONFIG_OK);
    zone_config_poll(1000);
    CHECK_EQ(zone_config_controls_set(6, true), ZONE_CONFIG_OK);
    zone_config_poll(2000);
    CHECK(controller_of(2) == 4 && controller_of(3) == 6 && bridge_device_is_due(6));
    CHECK(zone_config_device_needs_get(6) != 0);
    /* Said for the first time it changes nothing. */
    start_relay();
    wall_joins(3);
    CHECK_EQ(zone_config_controls_set(6, true), ZONE_CONFIG_OK);
    zone_config_poll(1000);
    CHECK(!bridge_device_is_due(1));
}

/* The device that measured before is chosen again, and knows that it does: nobody waits. Not once
 * it has read of the other. */
static void test_measuring_back(void) {
    for (unsigned read = 0; read < 2u; read++) {
        start_relay();
        LIVE(1, 2, 3, 4, 5, 6);
        is_a(6, "VA1234567896");
        CHECK_EQ(zone_config_device_set(6, 2), ZONE_CONFIG_OK);
        CHECK_EQ(zone_config_measuring_set(2, 6), ZONE_CONFIG_OK);
        CHECK_EQ(zone_config_device_needs_get(4), BRIDGE_DEVICE_NEEDS_REPORTS);
        if (read) {
            CHECK(read_doc(1, "d/VA1234567891/config", NULL));
        }
        system_device_clear(1);
        CHECK_EQ(zone_config_measuring_set(2, 1), ZONE_CONFIG_OK);
        CHECK_EQ(zone_config_device_needs_get(4), read ? BRIDGE_DEVICE_NEEDS_REPORTS : 0);
    }
    /* Also beside a thermostat that turned out to only measure. */
    start_relay();
    wall_joins(2);
    (void)zone_measuring_set(2, 1);
    CHECK_EQ(zone_config_controller_set(2, 4), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_measuring_set(2, 6), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controls_set(6, false), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_needs_get(4), BRIDGE_DEVICE_NEEDS_INTERFACE); /* the thermostat's */
    CHECK_EQ(zone_config_measuring_set(2, 1), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_needs_get(4), 0);
    /* The one before was a thermostat, and says itself that it measures. */
    start_relay();
    wall_joins(2);
    CHECK_EQ(bridge_zone_get(2)->measuring, 6);
    CHECK_EQ(zone_config_controller_set(2, 4), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_measuring_set(2, 1), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controls_set(6, false), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_needs_get(4), 0);
    (void)zone_measuring_set(2, 6); /* as exchange.c does */
    CHECK_EQ(zone_config_device_needs_get(4), 0);
}

/* Once the new measuring device has read that it is, what holds back its zone holds back nobody
 * else. */
static void test_measuring_has_read(void) {
    start_relay();
    CHECK_EQ(zone_config_device_set(3, 2), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_measuring_set(2, 3), ZONE_CONFIG_OK);
    CHECK(read_doc(3, "d/VA1234567893/config", NULL) && read_doc(3, "h/7/z/2/config", NULL));
    LIVE(1, 2, 3, 4, 5, 6); /* it has not said what it is */
    acts(6, "h/7/z/2/act", 1);
    CHECK_EQ(zone_config_device_needs_get(3), BRIDGE_DEVICE_NEEDS_REPORTS);
    CHECK_EQ(zone_config_device_needs_get(4), 0);
}

/* A thermostat was moved, and has not read so. It goes on in its old zone, so while it cannot be
 * told the controller is not to ask it for the new one. */
static void test_moved_then_sensor(void) {
    uint8_t z = 0;
    start_relay();
    wall_joins(3);
    CHECK_EQ(zone_config_create("Study", 6, &z), ZONE_CONFIG_OK);
    CHECK_EQ(controller_of(z), 4);
    zone_config_poll(1000);
    CHECK_EQ(zone_config_device_needs_get(6), BRIDGE_DEVICE_NEEDS_INTERFACE);
    CHECK_EQ(zone_config_device_needs_get(4), BRIDGE_DEVICE_NEEDS_INTERFACE);
    CHECK(!read_doc(6, "d/RU1234567896/config", NULL));
    restart();
    CHECK_EQ(zone_config_device_needs_get(4), BRIDGE_DEVICE_NEEDS_INTERFACE);
    number(6, 0x03, "h/7/hvac/codes", 0x015D, 200);
    CHECK(zone_config_device_needs_get(6) == 0 && zone_config_device_needs_get(4) == 0);
}

/* A thermostat that only measures did so for a zone that was changed here. It is lost: another
 * device measures. */
static void test_sensor_wall_lost(void) {
    start_heated();
    zone_config_poll(1000);
    LIVE(1, 2, 3, 4, 5);
    is_a(5, "RU1234567895");
    cloud_zone_write(5, 3, 0);
    CHECK_EQ(bridge_zone_get(3)->measuring, 5);
    CHECK_EQ(zone_config_device_set(2, 3), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controls_set(5, false), ZONE_CONFIG_OK);
    CHECK_EQ(bridge_zone_get(3)->measuring, 5);
    leaves(5, false);
    zone_config_poll(2000);
    CHECK_EQ(bridge_zone_get(3)->measuring, 2);
    CHECK_EQ(zone_config_device_needs_get(2), 0);
}

/* Two that could heat a zone: the owner says which, for that zone, and hears if the other may
 * go on. */
static void test_controller_choice(void) {
    uint8_t dev = 0;
    start_receiver();
    LIVE(1, 2, 3, 4, 5, 6);
    is_a(6, "RU1234567896");
    cloud_zone_write(6, 4, 0);
    CHECK_EQ(controller_of(3), 4); /* it is not taken for one beside a receiver */
    CHECK_EQ(zone_config_controller_set(3, 6), ZONE_CONFIG_CONTROLLER);
    CHECK_EQ(zone_config_controls_set(6, true), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controller_get(3, &dev), ZONE_CONFIG_CONTROLLER_NOT_KNOWN);
    /* A change is saved, and nobody in the zone is told until the owner has said which. */
    CHECK_EQ(zone_config_device_set(3, 3), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_needs_get(3), BRIDGE_DEVICE_NEEDS_CONTROLLER);
    CHECK(!read_doc(3, "d/VA1234567893/config", NULL));
    CHECK_EQ(zone_config_name_set(3, "Bath"), ZONE_CONFIG_OK);
    /* It controls nothing: then there is one, and the zones are its own. */
    CHECK_EQ(zone_config_controls_set(6, false), ZONE_CONFIG_OK);
    CHECK_EQ(controller_of(3), 4);
    /* It keeps the documents it had, which may say otherwise. */
    /* Asking with no ETag does not prove a reset. */
    is_new(6, "RU1234567896");
    /* The other way round. */
    CHECK_EQ(zone_config_controls_set(6, true), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controls_set(4, false), ZONE_CONFIG_CONTROLLER); /* a receiver always is */
    CHECK_EQ(zone_config_controller_get(3, &dev), ZONE_CONFIG_CONTROLLER_NOT_KNOWN);
    CHECK(zone_config_device_needs_get(4) & BRIDGE_DEVICE_NEEDS_CONTROLLER);
    CHECK(!(zone_config_device_needs_get(6) & BRIDGE_DEVICE_NEEDS_CONTROLLER));
}


/* A device that never says what it is stops nothing but its own edits. */
static void test_unknown_kind(void) {
    uint8_t dev = 0;
    start_relay();
    CHECK_EQ(controller_of(2), 4);
    LIVE(1, 2, 3, 4, 5, 6);
    CHECK_EQ(zone_config_device_set(3, 2), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_set(6, 2), ZONE_CONFIG_UNKNOWN_KIND);
    CHECK_EQ(zone_config_water_max_set(4, 50), ZONE_CONFIG_OK);
    CHECK(get(4, "d/BP1234567894/config", NULL, 3) && get(1, "d/VA1234567891/config", NULL, 3));
    zone_config_poll(1000);
    CHECK(sent.n == 1 && told_is(4, NULL, 0));
    /* It may be the one that heats a zone, and the owner can say no for that zone. */
    start();
    cloud_zone_write(1, 2, 0);
    LIVE(1, 2, 3, 6);
    CHECK_EQ(zone_config_controller_get(2, &dev), ZONE_CONFIG_CONTROLLER_NOT_KNOWN);
    CHECK_EQ(zone_config_controller_set(2, BRIDGE_DEVICE_NONE), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_set(3, 2), ZONE_CONFIG_OK);
}

/* The measuring device is lost while what drives the boiler cannot be told. */
static void test_measuring_lost(void) {
    start_receiver();
    LIVE(1, 2, 3, 4, 5, 6);
    is_new(6, "VA1234567896");
    cloud_zone_write(6, 2, 0);
    (void)zone_measuring_set(2, 1);
    leaves(1, false);
    CHECK_EQ(zone_config_measuring_set(2, 6), ZONE_CONFIG_OK);
}

/* One valve is dead: what the other has read is kept all the same, in one write. */
static void test_dead_valve(void) {
    uint8_t z = 0;
    start();
    CHECK(zone_config_create("Hall", 1, &z) == ZONE_CONFIG_OK
          && zone_config_device_set(2, z) == ZONE_CONFIG_OK);
    zone_config_poll(1000);
    CHECK(read_doc(2, "d/VA1234567892/config", NULL) && read_doc(2, "h/9/z/1/config", NULL));
    const unsigned n = kvs.sets;
    uint32_t       t = 2000;
    for (; t < 10u * ZONE_CONFIG_TELL_MS; t += 1000u) {
        zone_config_poll(t);
    }
    CHECK_EQ(kvs.sets, n + 2u); /* its two records */
    restart();
    CHECK_EQ(zone_config_due_get(), 2u);
}

/* A change that it had not read when it was lost, also over a restart. */
static void test_receiver_owed(void) {
    for (unsigned n = 0; n < 4u; n++) {
        start_relay();
        zone_config_poll(1000);
        if (n & 1u) {
            CHECK_EQ(zone_config_water_max_set(4, 50), ZONE_CONFIG_OK);
        }
        leaves(4, false);
        zone_config_poll(2000);
        if (!(n & 1u)) {
            CHECK_EQ(zone_config_controller_set(2, BRIDGE_DEVICE_NONE), ZONE_CONFIG_OK);
        }
        if (n & 2u) {
            restart();
        }
        zone_config_poll(200000);
        LIVE(1, 2, 3, 4, 5);
        is_a(4, "BP1234567894");
        zone_config_poll(300000);
        CHECK(bridge_device_is_due(4));
    }
}

/* Another device in the slot of a lost one is neither of them when it leaves. */
static void test_slot_of_lost(void) {
    uint8_t dev;
    start_relay();
    CHECK_EQ(zone_config_hot_water_control_get(), 5);
    zone_config_poll(1000);
    leaves(4, false);
    leaves(5, false);
    zone_config_poll(2000);
    memset(slot_ids[4], 0, DEVICE_SLOT_ID_LEN); /* reused, and its device gone too */
    memset(slot_ids[5], 0, DEVICE_SLOT_ID_LEN);
    leaves(4, true);
    leaves(5, true);
    CHECK_EQ(zone_config_controller_get(2, &dev), ZONE_CONFIG_CONTROLLER_NOT_READY);
    LIVE(1, 2, 3, 4, 5);
    const uint8_t id4[] = {0xFF, 0xFE, 0, 0, 4}, id5[] = {0xFF, 0xFE, 0, 0, 5};
    memcpy(slot_ids[4], id4, sizeof id4);
    memcpy(slot_ids[5], id5, sizeof id5);
    CHECK_EQ(controller_of(2), 4);
    CHECK_EQ(zone_config_hot_water_control_get(), 5);
}

/* A zone takes the slot of one with no devices, not what was set for it. */
static void test_slot_taken(void) {
    start_heated();
    const uint8_t last = zones_fill();
    const uint8_t z    = bridge_device_get(last)->zone;
    CHECK_EQ(zone_config_controller_set(z, BRIDGE_DEVICE_NONE), ZONE_CONFIG_OK);
    leaves(last, false);
    cloud_zone_write(2, 30, 0);
    SOURCE_DOCUMENT(4, 0x0D, 0, 0x0B, 1, 0x02, 2, 0x02, 30);
    CHECK(bridge_zone_get(30) != NULL);
    CHECK_EQ(controller_of(30), 4);
    zone_config_poll(1000);
    CHECK_EQ(controller_of(30), 4);
}

/* A thermostat that drives the boiler heats the zones it is the controller of. */
static void test_controller(void) {
    static const uint8_t held[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    uint8_t              z       = 0;
    start_heated();
    CHECK(controller_of(1) == 4 && controller_of(2) == 4);
    CHECK_EQ(zone_config_controller_set(9, 4), ZONE_CONFIG_NO_ZONE);
    CHECK_EQ(zone_config_controller_set(1, BRIDGE_DEVICE_NONE), ZONE_CONFIG_CONTROLLER);
    CHECK_EQ(zone_config_controller_set(2, 1), ZONE_CONFIG_CONTROLLER);
    CHECK_EQ(zone_config_controller_set(2, 4), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_due_get(), 0);
    /* None: neither document names it, and it has no record for the zone. */
    CHECK_EQ(zone_config_controller_set(2, BRIDGE_DEVICE_NONE), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_due_get(), 0x12u);
    CHECK(read_doc(4, "d/RU1234567894/config", held));
    CHECK(memcmp(doc + 25, "\x01\x5E\x02\x0D\x00\x01\x5E\x02\x0B\x01\x01\x58", 12) == 0);
    CHECK(!get(4, "h/7654321/z/2/config", NULL, 3));
    CHECK_EQ(role(1), 0x0D02);
    w_zone(L(1), L(1));
    CHECK(read_doc(1, "h/7654321/z/2/config", NULL));
    DOC_IS_WANT();
    /* The thermostat hears of it first. */
    start_heated();
    CHECK_EQ(zone_config_controller_set(2, BRIDGE_DEVICE_NONE), ZONE_CONFIG_OK);
    zone_config_poll(500);
    CHECK(sent.n == 1 && told_is(4, NULL, 0));
    zone_config_poll(500u + ZONE_CONFIG_TELL_MS);
    CHECK(sent.n == 2 && told_valve(1));
    /* The schedule, target and devices are as they were; it is kept. */
    zone_config_poll(1000);
    snapshot_poll(5000);
    CHECK_EQ(zone_config_name_set(2, "Attic"), ZONE_CONFIG_OK);
    zone_config_poll(6000);
    fresh();
    (void)snapshot_load();
    zone_config_boot();
    check_devices();
    LIVE(1, 2, 3, 4);
    CHECK(controller_of(2) == BRIDGE_DEVICE_NONE && controller_of(1) == 4);
    /* And back. */
    CHECK_EQ(zone_config_controller_set(2, 4), ZONE_CONFIG_OK);
    w_heated(L(1), L(1), 4);
    CHECK(read_doc(1, "h/7654321/z/2/config", NULL));
    DOC_IS_WANT();
    /* A new zone is heated, and one the thermostat moves to has it. */
    CHECK_EQ(zone_config_create("Study", 2, &z), ZONE_CONFIG_OK);
    CHECK_EQ(controller_of(z), 4);
    CHECK_EQ(zone_config_controller_set(z, BRIDGE_DEVICE_NONE), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_set(4, z), ZONE_CONFIG_OK);
    CHECK(controller_of(z) == 4);
    CHECK(bridge_zone_get(1) == NULL); /* it was alone there */
    CHECK_EQ(zone_config_device_set(4, 2), ZONE_CONFIG_OK);
    CHECK_EQ(controller_of(z), 4); /* set by the move */
    /* A zone that goes takes its setting with it, for the next in its slot. */
    start_heated();
    CHECK_EQ(zone_config_create("Study", 3, &z), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controller_set(z, BRIDGE_DEVICE_NONE), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_set(3, 2), ZONE_CONFIG_OK);
    CHECK(bridge_zone_get(z) == NULL);
    cloud_zone_write(2, z, 0);
    SOURCE_DOCUMENT(4, 0x0D, 0, 0x0B, 1, 0x02, 2, 0x02, z);
    CHECK_EQ(controller_of(z), 4);
    /* What the server had on its own stays so when the zone is changed. */
    start_heated();
    SOURCE_DOCUMENT(4, 0x0D, 0, 0x0B, 1);
    zone_config_boot();
    CHECK(controller_of(2) == BRIDGE_DEVICE_NONE);
    CHECK_EQ(zone_config_device_set(2, 2), ZONE_CONFIG_OK);
    w_zone(L(1, 2), L(1, 2));
    CHECK(read_doc(1, "h/7654321/z/2/config", NULL));
    DOC_IS_WANT();
    SOURCE_DOCUMENT(4, 0x0D, 0, 0x0B, 1, 0x02, 2); /* whatever is seen after that */
    CHECK(controller_of(2) == BRIDGE_DEVICE_NONE);
    /* Removed by its owner, it does not come back into the zones by itself. */
    start_heated();
    leaves(4, true);
    CHECK(controller_of(1) == BRIDGE_DEVICE_NONE && controller_of(2) == BRIDGE_DEVICE_NONE);
}

/* A thermostat that was reset, in a home with a valve: what is still missing for it. */
static void test_wall_new(void) {
    struct msg m = {0};
    start();
    LIVE(1, 2, 3, 4);
    is_new(4, "RU1234567894");
    acts(1, "h/7/z/5/act", 1);
    CHECK_EQ(zone_config_device_set(2, 5), ZONE_CONFIG_OK);
    CHECK_EQ(controller_of(5), 4); /* with no receiver it is taken to control the heating */
    number(4, 0x03, "h/7/c/1/act", 0x40A0, 0);
    CHECK(get(2, "d/VA1234567892/config", NULL, 3) && ans.code == 0x45);
    CHECK(!get(4, "h/7/c/1/config", NULL, 3));
    number(4, 0x03, "h/7/hvac/codes", 0x015D, 71);
    tlv(&m, 0x2040, 4800, 2);
    device_document(4, "h/7/c/1/config", &m);
    CHECK_EQ(zone_config_device_needs_get(4), BRIDGE_DEVICE_NEEDS_HOT_WATER);
    CHECK(!get(4, "d/RU1234567894/config", NULL, 3));
    /* The circuit's is answered all the same: without it nothing drives
     * the boiler. */
    CHECK(get(4, "h/7/c/1/config", NULL, 3) && ans.code == 0x45);
    number(4, 0x03, "h/7/z/0/act", 0x40A0, 0);
    /* It is in no zone: a record for the one it heats. */
    CHECK(read_doc(4, "d/RU1234567894/config", NULL));
    CHECK(memcmp(doc + 25, "\x01\x5E\x02\x0D\x00\x01\x5E\x02\x02\x05", 10) == 0);
    /* It joins the zone. */
    CHECK_EQ(zone_config_device_set(4, 5), ZONE_CONFIG_OK);
    CHECK(read_doc(4, "d/RU1234567894/config", NULL));
    CHECK(memcmp(doc + 30, "\x01\x5E\x02\x03\x05", 5) == 0);
    /* A home with no boiler device goes on when one comes that could be it. */
    uint8_t z = 0;
    start();
    CHECK(zone_config_create("Hall", 1, &z) == ZONE_CONFIG_OK);
    LIVE(1, 2, 3, 4);
    is_new(4, "RU1234567894");
    CHECK_EQ(zone_config_device_set(2, z), ZONE_CONFIG_OK);
    CHECK(get(1, "d/VA1234567891/config", NULL, 3) && !get(4, "d/RU1234567894/config", NULL, 3));
    zone_config_poll(1000);
    CHECK(controller_of(z) == 4 && zone_config_due_get() == 0x16u);
    CHECK_EQ(zone_config_controls_set(4, false), ZONE_CONFIG_NEEDS_ZONE);
    CHECK_EQ(zone_config_device_set(4, z), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controls_set(4, false), ZONE_CONFIG_OK);
    zone_config_poll(2000);
    CHECK(controller_of(z) == BRIDGE_DEVICE_NONE && zone_config_due_get() == 0x16u);
}

/* Until it has read its documents, a device reports as its old zone's. */
static void test_old_reports(void) {
    start();
    acts(1, "h/7/z/5/act", 1);
    acts(2, "h/7/z/6/act", 1);
    CHECK_EQ(zone_config_device_set(1, 6), ZONE_CONFIG_OK);
    acts(1, "h/7/z/5/act", 2);
    CHECK(bridge_device_get(1)->zone == 6 && bridge_zone_get(5) == NULL); /* nor is it made again */
    CHECK_EQ(bridge_zone_get(6)->measuring, 2);
    acts(1, "h/7/z/6/act", 3); /* as if it still had its owner's role */
    CHECK_EQ(bridge_zone_get(6)->measuring, 2);
}

static void test_tell(void) {
    start();
    uint8_t z = 0;
    zone_config_poll(500);
    CHECK_EQ(sent.n, 0);
    CHECK_EQ(zone_config_create("Hall", 1, &z), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_set(2, z), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_due_get(), 6u);
    zone_config_poll(1000);
    CHECK(sent.n == 1 && told_valve(1));
    zone_config_poll(60999);
    CHECK_EQ(sent.n, 1);
    zone_config_poll(61000);
    CHECK(sent.n == 2 && told_valve(2));
    /* It reads them: done. */
    CHECK_EQ(role(2), 0x0501);
    CHECK(zone_config_due_get() == 6u && read_doc(2, "h/9/z/1/config", NULL));
    CHECK_EQ(zone_config_due_get(), 2u);
    /* The other never does: five times in all, then its own hourly look. */
    for (uint32_t t = 62000; t < 3000000u; t += 1000u) {
        zone_config_poll(t);
    }
    CHECK(sent.n == 6 && told_valve(1) && zone_config_due_get() == 2u);
    /* The owner leaves the network: another takes over and is told. */
    LIVE(2, 3);
    zone_config_poll(3000000u);
    CHECK(bridge_zone_get(z)->measuring == 2 && zone_config_due_get() == 4u);
    CHECK(sent.n == 7 && told_valve(2));
    CHECK_EQ(role(2), 0x0D01);
    w_zone(L(2), L(2));
    CHECK(read_doc(2, "h/9/z/1/config", NULL));
    DOC_IS_WANT();
}

static void test_kept(void) {
    start();
    uint8_t z = 0, e = 0;
    CHECK_EQ(zone_config_create("Hall", 1, &z), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_create("Den", 3, &e), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_set(2, z), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_measuring_set(z, 2), ZONE_CONFIG_OK);
    CHECK(read_doc(1, "h/9/z/1/config", NULL));
    uint8_t held[8];
    memcpy(held, etag, 8);
    snapshot_poll(5000); /* the zones' kinds */
    zone_config_poll(5000);
    unsigned n = kvs.sets;
    zone_config_poll(6000);
    CHECK_EQ(kvs.sets, n);
    /* A restart: the same documents, without waiting for a report. */
    fresh();
    CHECK(snapshot_load() & SNAPSHOT_LOADED_LAYOUT);
    zone_config_boot();
    check_devices();
    CHECK(strcmp(bridge_zone_get(z)->name, "Hall") == 0 && bridge_zone_get(z)->measuring == 2);
    CHECK(bridge_zone_get(e) && strcmp(bridge_zone_get(e)->name, "Den") == 0);
    CHECK(get(1, "h/9/z/1/config", held, 3) && ans.code == 0x43);
    CHECK(role(2) == 0x0D01 && role(1) == 0x0501);
    /* A sensor that joins does not take over. */
    CHECK_EQ(zone_config_device_set(3, z), ZONE_CONFIG_OK);
    CHECK_EQ(bridge_zone_get(z)->measuring, 2);
    /* A record cut short is not loaded. */
    unsigned i = kvs_find(BRIDGE_KVS_DOMAIN_FRAMEWORK, ZONE_CONFIG_KEY);
    CHECK(i < KVS_MAX);
    kvs.e[i].len--;
    fresh();
    (void)snapshot_load();
    zone_config_boot();
    check_devices();
    CHECK(strcmp(bridge_zone_get(z)->name, "Zone 1") == 0);
    CHECK(!get(1, "h/9/z/1/config", held, 3));
}

/* A zone whose last device moves out takes its week with it: another zone given its
 * number has none, now or after a restart. */
static void test_schedule_goes(void) {
    uint8_t  z = 0, again = 0, w[BRIDGE_SCHEDULE_MAX];
    size_t   n;
    uint32_t t = 1000u;
    start();
    memset(schedule_flash, 0xFF, sizeof schedule_flash);
    schedule_store_boot(true);
    schedule_boot();
    CHECK_EQ(zone_config_create("Lounge", 1, &z), ZONE_CONFIG_OK);
    schedule_poll(t, NULL);
    CHECK_EQ(schedule_time_zone_set("GMT0", t), SCHEDULE_OK);
    uint8_t week[5] = {0x7F, 1};
    bridge_schedule_block_put(week + 2, 0, 190);
    CHECK_EQ(schedule_set(z, week, sizeof week), SCHEDULE_OK);
    CHECK(schedule_store_run());
    schedule_poll(t += 1000u, NULL);
    CHECK(schedule_get(z, w, &n) == SCHEDULE_OK && n == sizeof week);
    CHECK_EQ(zone_config_create("Study", 1, &again), ZONE_CONFIG_OK);
    CHECK(again != z && bridge_zone_get(z) == NULL);
    schedule_poll(t += 1000u, NULL);
    CHECK_EQ(schedule_counts().schedules, 0); /* also while no other has its number */
    CHECK_EQ(zone_config_create("Attic", 2, &again), ZONE_CONFIG_OK);
    for (unsigned i = 0; again != z && i < BRIDGE_ZONE_NUMBER_MAX; i++) { /* its number again */
        CHECK_EQ(zone_config_create("Attic", 2, &again), ZONE_CONFIG_OK);
    }
    CHECK_EQ(again, z);
    CHECK_EQ(schedule_get(z, w, &n), SCHEDULE_NO_SCHEDULE);
    schedule_poll(t += 1000u, NULL);
    CHECK(schedule_store_run());
    schedule_store_boot(true);
    schedule_boot();
    schedule_poll(t += 1000u, NULL);
    CHECK_EQ(schedule_get(z, w, &n), SCHEDULE_NO_SCHEDULE);
}

/* Two controllers, each with its own settings, circuit and documents, and with zones of its
 * own. One that cannot be told holds back nothing of the other's. */
static void start_two(void) {
    static const uint8_t from[] = {0x0D, 0, 0x02, 2};
    struct msg           m      = {0};
    start();
    LIVE(1, 2, 3, 4, 5, 6);
    is_a(4, "BP1234567894");
    is_a(5, "RU1234567895");
    system_offset_set(5, 0);
    cloud_zone_write(1, 2, 0);
    cloud_zone_write(2, 3, 0);
    is_new(6, "VA1234567896");
    source_document(4, from, sizeof from);
    SOURCE_DOCUMENT(5, 0x0B, 4, 0x02, 3);
    cloud_zone_write(5, 4, 0);
    number(4, 0x03, "h/7/hvac/codes", 0x015D, 112);
    number(5, 0x03, "h/7/hvac/codes", 0x015D, 71);
    tlv(&m, 0x2040, 4800, 2);
    device_document(4, "h/7/c/1/config", &m);
    tlv(&m, 0x2040, 3500, 2);
    device_document(5, "h/7/c/2/config", &m);
    hot_water_report(4, 1);
    zone_config_poll(100);
}

static bool names(const char *what, unsigned slot) {
    char t[64];
    snprintf(t, sizeof t, "coap://[fe80:0:0:0:21b:c5ff:fe00:%x]/z/%s", slot, what);
    return memmem(doc, doc_len, t, strlen(t)) != NULL;
}

static bool circuit_is(uint8_t n) {
    const uint8_t *v;
    size_t         len;
    return tlv_find(doc, doc_len, 0x6060, &v, &len) && len == 1u && *v == n;
}

/* Whether what the config page is told of a zone or a device has this in it. */
static bool page_has(const char *list, unsigned id, const char *what) {
    static char text[32768];
    char        start[24];
    unsigned    at = 0;
    size_t      n  = 0, k;
    while ((k = config_home_next(&at, text + n)) != 0) {
        n += k;
        CHECK(n + PAGE_PIECE_MAX < sizeof text);
    }
    snprintf(start, sizeof start, "{\"id\":%u,", id);
    char *s = strstr(text, list);
    s       = s ? strstr(s, start) : NULL;
    if (s == NULL) {
        return false;
    }
    *(strchr(s, '}') + 1) = '\0';
    return strstr(s, what) != NULL;
}
#define ZONE_HAS(id, what)   page_has("\"zones\":", id, what)
#define DEVICE_HAS(id, what) page_has("\"devices\":", id, what)

/* The config page: the zones' controllers, and what holds one of those back. */
static void test_page(void) {
    uint8_t     z = 0;
    start_two();
    CHECK(ZONE_HAS(2, "\"controller\":4}") && ZONE_HAS(3, "\"controller\":5}"));
    CHECK(DEVICE_HAS(4, "\"controls\":true") && DEVICE_HAS(5, "\"controls\":true"));
    CHECK(DEVICE_HAS(4, "\"water_max\":48}"));
    LIVE(1, 2, 3, 4, 5, 6, 7);
    is_a(7, "BP1234567897");
    CHECK_EQ(zone_config_create("Study", 3, &z), ZONE_CONFIG_OK);
    leaves(4, false);
    CHECK(z == 1 && ZONE_HAS(1, "\"controller\":\"unknown\"}"));
    CHECK(ZONE_HAS(2, "\"controller\":\"lost\"}"));
    CHECK(DEVICE_HAS(7, "\"needs\":[\"interface\",\"water_max\""));
}

static void test_two_controllers(void) {
    uint8_t c = 0;
    start_two();
    CHECK(controller_of(2) == 4 && controller_of(3) == 5 && controller_of(4) == 5);
    CHECK_EQ(zone_config_due_get(), 0);
    CHECK(zone_config_device_needs_get(4) == 0 && zone_config_device_needs_get(5) == 0);
    /* A zone of the second: only that one hears. */
    CHECK_EQ(zone_config_device_set(6, 3), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_due_get(), 1u << 6 | 1u << 5 | 1u << 2);
    CHECK(read_doc(2, "h/7/z/3/config", NULL) && names("s", 5) && !names("s", 4) && circuit_is(2));
    CHECK(read_doc(5, "d/RU1234567895/config", NULL));
    CHECK(memmem(doc, doc_len, "\x01\x5E\x02\x02\x03", 5) != NULL
          && memmem(doc, doc_len, "\x01\x5E\x02\x02\x02", 5) == NULL);
    CHECK(read_doc(5, "h/7/c/2/config", NULL) && memcmp(doc, "\x20\x40\x02\x0D\xAC", 5) == 0);
    CHECK(read_doc(4, "h/7/c/1/config", NULL) && memcmp(doc, "\x20\x40\x02\x12\xC0", 5) == 0);
    CHECK(!get(4, "h/7/c/2/config", NULL, 3) && !get(5, "h/7/c/1/config", NULL, 3));
    CHECK(!get(5, "h/7/z/0/config", NULL, 3)); /* one switches the hot water */
    /* Each has its own water temperature. */
    CHECK_EQ(zone_config_water_max_set(5, 40), ZONE_CONFIG_OK);
    CHECK(zone_config_water_max_get(4, &c) && c == 48);
    CHECK(zone_config_water_max_get(5, &c) && c == 40);
    CHECK(read_doc(5, "h/7/c/2/config", NULL) && memcmp(doc, "\x20\x40\x02\x0F\xA0", 5) == 0);
    /* And its own interface, 71 and 112: another one's would stop its boiler's. */
    CHECK(read_doc(5, "d/RU1234567895/config", NULL)
          && memmem(doc, doc_len, "\x01\x5D\x02\x00\x47", 5) != NULL);
    CHECK_EQ(zone_config_name_set(2, "Hall"), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_set(3, 2), ZONE_CONFIG_OK);
    CHECK(read_doc(4, "d/BP1234567894/config", NULL)
          && memmem(doc, doc_len, "\x01\x5D\x02\x00\x70", 5) != NULL);
    /* A zone goes from one to the other, and both hear. */
    start_two();
    CHECK_EQ(zone_config_controller_set(2, 5), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_due_get(), 1u << 1 | 1u << 4 | 1u << 5);
    CHECK(!get(4, "h/7/z/2/config", NULL, 3) && read_doc(1, "h/7/z/2/config", NULL)
          && names("s", 5) && !names("s", 4) && circuit_is(2));
    /* The same after a restart. */
    restart();
    CHECK(controller_of(2) == 5 && controller_of(3) == 5 && controller_of(4) == 5);
    /* One of them is removed: its zones have none, and the other's do not change. */
    start_two();
    leaves(4, true);
    zone_config_poll(1000);
    CHECK(controller_of(2) == BRIDGE_DEVICE_NONE && controller_of(3) == 5);
    CHECK_EQ(zone_config_due_get(), 1u << 1);
    /* A thermostat's own zone is its own for good, and a zone has one of them. */
    start_two();
    CHECK_EQ(zone_config_controller_set(4, 4), ZONE_CONFIG_CONTROLLER);
    /* It moves to a zone of the other's: that one lets the zone go, and it keeps its own. */
    CHECK_EQ(zone_config_device_set(6, 4), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_set(5, 2), ZONE_CONFIG_OK);
    CHECK(controller_of(2) == 5 && controller_of(4) == 5);
    CHECK(zone_config_due_get() & 1u << 4 && !get(4, "h/7/z/2/config", NULL, 3));
    /* Neither was seen to have a number: they get two. */
    uint8_t y = 0, z = 0;
    start();
    LIVE(1, 2, 3, 4, 5);
    is_new(4, "BP1234567894");
    is_new(5, "BP1234567895");
    CHECK(zone_config_create("Hall", 1, &y) == ZONE_CONFIG_OK
          && zone_config_create("Bath", 2, &z) == ZONE_CONFIG_OK);
    CHECK(zone_config_controller_set(y, 4) == ZONE_CONFIG_OK
          && zone_config_controller_set(z, 5) == ZONE_CONFIG_OK);
    CHECK(read_doc(1, "h/7/z/1/config", NULL) && names("s", 4) && circuit_is(1));
    CHECK(read_doc(2, "h/7/z/2/config", NULL) && names("s", 5) && circuit_is(2));
}

/* What is missing for one holds back that one alone, and its circuit's document is answered
 * whatever else is not known: without it nothing drives the boiler. */
static void test_held_alone(void) {
    struct msg m = {0};
    start_receiver();
    LIVE(1, 2, 3, 4, 5, 6);
    is_a(6, "RU1234567896");
    tlv(&m, 0x2040, 4800, 2);
    device_document(4, "h/7/c/1/config", &m);
    zone_config_poll(1000);
    CHECK(get(4, "h/7/c/1/config", NULL, 3) && ans.code == 0x45);
    CHECK(!get(4, "d/BP1234567894/config", NULL, 3));
    start_two();
    CHECK_EQ(zone_config_controls_set(5, true), ZONE_CONFIG_OK);
    system_device_clear(6);
    device_zone_set(6, 0, BRIDGE_KIND_VALVE);
    cloud_zone_write(6, 2, 0);
    system_device_clear(6); /* its offset is not known: that is a matter of its own zone */
    CHECK_EQ(zone_config_device_set(3, 2), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_set(3, 3), ZONE_CONFIG_OK);
    CHECK(read_doc(5, "d/RU1234567895/config", NULL));
}

/* A zone asks for its own controller alone; the others go on. */
static void test_not_known_alone(void) {
    uint8_t dev = 0;
    start_two();
    LIVE(1, 2, 3, 4, 5, 6, 7, 8);
    is_new(7, "VA1234567897");
    is_a(8, "SU1234567898");
    cloud_zone_write(7, 6, 0); /* neither one's document has it */
    CHECK_EQ(controller_of(6), BRIDGE_DEVICE_NONE);
    /* Both have it. */
    SOURCE_DOCUMENT(4, 0x0D, 0, 0x02, 2, 0x02, 6);
    SOURCE_DOCUMENT(5, 0x0B, 4, 0x02, 3, 0x02, 6);
    CHECK_EQ(zone_config_controller_get(6, &dev), ZONE_CONFIG_CONTROLLER_NOT_KNOWN);
    CHECK_EQ(zone_config_device_set(3, 6), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_needs_get(3), BRIDGE_DEVICE_NEEDS_CONTROLLER);
    CHECK_EQ(zone_config_name_set(6, "Attic"), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_create("Study", 3, &dev), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_set(3, 2), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controller_set(6, 4), ZONE_CONFIG_OK);
    CHECK_EQ(controller_of(6), 4);
    CHECK_EQ(zone_config_device_set(3, 6), ZONE_CONFIG_OK);
}

/* The server's set-up is where a zone starts from. It never replaces what was set here, nor
 * says anything of a zone that was created here. */
static void test_server_memory(void) {
    uint8_t z = 0;
    start_two();
    CHECK_EQ(zone_config_controller_set(3, 4), ZONE_CONFIG_OK);
    zone_config_poll(1000);
    SOURCE_DOCUMENT(4, 0x0D, 0, 0x02, 2);
    SOURCE_DOCUMENT(5, 0x0B, 4, 0x02, 3, 0x02, 2);
    CHECK_EQ(controller_of(3), 4);
    restart();
    CHECK_EQ(controller_of(3), 4);
    /* A zone of that number was the server's, and this is another. */
    start_heated();
    CHECK_EQ(zone_config_create("Study", 2, &z), ZONE_CONFIG_OK);
    SOURCE_DOCUMENT(4, 0x0D, 0, 0x0B, 1, 0x02, 2, 0x02, 3); /* seen before, it gets another */
    CHECK(z == 3 && controller_of(3) == 4); /* the only one */
    LIVE(1, 2, 3, 4, 5);
    is_a(5, "BP1234567895");
    CHECK_EQ(controller_of(3), 4); /* its document says so since it was made */
    CHECK_EQ(controller_of(2), 4);
    restart();
    CHECK_EQ(controller_of(3), 4);
    CHECK_EQ(controller_of(2), 4);
}

/* The owner's choice for a zone stands while the home's controllers come and go (faults of
 * earlier versions, which kept one for the home). */
static void test_choice_stands(void) {
    uint8_t y = 0;
    /* None, for a zone made here, and a server's. */
    start_heated();
    CHECK_EQ(zone_config_create("Attic", 2, &y), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controller_set(y, BRIDGE_DEVICE_NONE), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controller_set(2, BRIDGE_DEVICE_NONE), ZONE_CONFIG_OK);
    zone_config_poll(1000);
    LIVE(1, 2, 3, 4, 5);
    is_a(5, "BP1234567895");
    zone_config_poll(2000);
    leaves(4, true);
    zone_config_poll(3000);
    CHECK(controller_of(y) == BRIDGE_DEVICE_NONE && controller_of(2) == BRIDGE_DEVICE_NONE
          && bridge_zone_get(1) == NULL);
    CHECK_EQ(zone_config_controller_set(2, 5), ZONE_CONFIG_OK);
    CHECK(controller_of(2) == 5 && controller_of(y) == BRIDGE_DEVICE_NONE);
}

/* It goes and comes back under each way a slot can be lost: its zones stay its own, and what it
 * is still to read is not forgotten. */
static void test_controller_missing_at_start(void) {
    uint8_t id[DEVICE_SLOT_ID_LEN], dev;
    start_relay();
    zone_config_poll(1000);
    CHECK_EQ(zone_config_water_max_set(4, 50), ZONE_CONFIG_OK);
    restart();
    memcpy(id, slot_ids[4], sizeof id);
    LIVE(1, 2, 3, 5);
    memset(slot_ids[4], 0, sizeof slot_ids[4]); /* as the device list reads for an empty slot */
    zone_config_poll(200000);
    CHECK_EQ(zone_config_controller_get(2, &dev), ZONE_CONFIG_CONTROLLER_NOT_READY);
    leaves(4, false);
    zone_config_poll(210000);
    CHECK_EQ(zone_config_controller_get(2, &dev), ZONE_CONFIG_CONTROLLER_NOT_READY);
    CHECK_EQ(controller_of(3), BRIDGE_DEVICE_NONE);
    memcpy(slot_ids[4], id, sizeof id);
    LIVE(1, 2, 3, 4, 5);
    is_a(4, "BP1234567894");
    zone_config_poll(300000);
    CHECK(bridge_device_is_due(4) && controller_of(2) == 4);
}

/* A zone's measuring device is gone, and the next one is set: the controller is told of it, so
 * nothing stays (it lacks that device's report alone). */
static void test_measuring_replaced(void) {
    start_relay();
    LIVE(1, 2, 3, 4, 5, 6);
    is_new(6, "VA1234567896");
    cloud_zone_write(6, 2, 0);
    (void)zone_measuring_set(2, 1);
    zone_config_poll(1000);
    leaves(1, false);
    CHECK_EQ(zone_config_device_needs_get(4), BRIDGE_DEVICE_NEEDS_REPORTS);
    CHECK_EQ(zone_config_measuring_set(2, 6), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_needs_get(4), 0);
    CHECK(bridge_device_is_due(4));
}

/* Whether a thermostat controls the heating can be put right at any time. */
static void test_wired_put_right(void) {
    bool is = false;
    start_heated();
    CHECK_EQ(zone_config_water_max_set(4, 50), ZONE_CONFIG_OK); /* set, and nothing read yet */
    /* It is told, and may go on all the same. */
    CHECK_EQ(zone_config_controls_set(4, false), ZONE_CONFIG_OK);
    CHECK(zone_config_controls_get(4, &is) == ZONE_CONFIG_OK && !is);
    CHECK_EQ(controller_of(2), BRIDGE_DEVICE_NONE);
    zone_config_poll(1000);
    CHECK_EQ(zone_config_due_get(), 0x12u);
    CHECK_EQ(zone_config_controls_set(4, true), ZONE_CONFIG_OK);
    CHECK_EQ(controller_of(1), 4);
    CHECK_EQ(controller_of(2), BRIDGE_DEVICE_NONE);
    CHECK_EQ(zone_config_controller_set(2, 4), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_water_max_set(4, 51), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_hot_water_set(4), ZONE_CONFIG_OK);
    CHECK(read_doc(4, "d/RU1234567894/config", NULL));
    CHECK_EQ(zone_config_controls_set(4, false), ZONE_CONFIG_OK);
}

/* tado's help gives ten zones for one controller. More are taken, and the owner hears that one of
 * them may not be able to call for heat, before and after. */
static void test_eleventh_zone(void) {
    uint8_t z = 0;
    for (unsigned late = 0; late < 2u; late++) { /* the controller comes first, or last */
        start();
        LIVE(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12);
        for (uint8_t d = 1; d <= 12u; d++) {
            char serial[16];
            snprintf(serial, sizeof serial, "VA12345678%02u", d);
            is_new(d, serial);
        }
        if (!late) {
            port_gone &= ~((uint64_t)1 << 14);
            is_new(14, "BP1234567814");
        }
        for (uint8_t d = 1; d <= ZONES_OF_ONE + 1u; d++) {
            CHECK(zone_config_create("Zone", d, &z) == ZONE_CONFIG_OK && z == d);
        }
        if (late) {
            port_gone &= ~((uint64_t)1 << 14);
            is_new(14, "BP1234567814");
            zone_config_poll(1000);
        }
        for (uint8_t d = 1; d <= z; d++) {
            CHECK_EQ(controller_of(d), 14);
        }
    }
    CHECK_EQ(zone_config_check(), ZONE_CONFIG_OK);
    CHECK(ZONE_HAS(11, "\"controller\":14}"));
    /* Its document has all of them, and the last is no different. */
    CHECK_EQ(zone_config_interface_set(14, 71), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_water_max_set(14, 50), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_hot_water_set(BRIDGE_DEVICE_NONE), ZONE_CONFIG_OK);
    CHECK(read_doc(14, "d/BP1234567814/config", NULL));
    CHECK(memmem(doc, doc_len, "\x01\x5E\x02\x02\x01", 5)
          && memmem(doc, doc_len, "\x01\x5E\x02\x02\x0B", 5));
    /* With another controller for one of them it is ten again. */
    port_gone &= ~((uint64_t)1 << 16);
    is_new(16, "BP1234567816");
    CHECK_EQ(zone_config_controller_set(z, 16), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controller_set(z, 14), ZONE_CONFIG_OK);
    CHECK_EQ(controller_of(z), 14);
    /* All of them go to the receiver as the thermostat that had some controls no more. */
    leaves(16, true);
    port_gone &= ~((uint64_t)1 << 17);
    is_new(17, "RU1234567817");
    CHECK_EQ(zone_config_create("Own", 17, &z), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controls_set(17, true), ZONE_CONFIG_OK);
    for (uint8_t d = 1; d < 4u; d++) {
        CHECK_EQ(zone_config_controller_set(d, 17), ZONE_CONFIG_OK);
    }
    CHECK_EQ(zone_config_controls_set(17, false), ZONE_CONFIG_OK);
}

static void wall_joins(uint8_t zone);

/* When the device that measures leaves its zone, a sensor takes over, else a wall thermostat, else
 * the first device. Removed or moved, it is the same. */
static void test_who_measures_next(void) {
    for (unsigned removed = 0; removed < 2u; removed++) {
        uint8_t z = 0, y = 0;
        start_relay();
        wall_joins(0);
        LIVE(1, 2, 3, 4, 5, 6, 7);
        is_new(7, "VA1234567897");
        /* A server had more in one zone than the bridge takes. The valve in slot 7 measures; 1 is
         * before the others in the list. */
        static const uint8_t in[] = {7, 1, 6, 3};
        for (size_t i = 0; i < sizeof in; i++) {
            cloud_zone_write(in[i], 5, 0);
        }
        z = 5;
        CHECK_EQ(zone_config_controls_set(6, true), ZONE_CONFIG_OK);
        CHECK_EQ(zone_config_interface_set(6, 71), ZONE_CONFIG_OK);
        CHECK_EQ(zone_config_water_max_set(6, 50), ZONE_CONFIG_OK);
        CHECK_EQ(zone_config_hot_water_set(BRIDGE_DEVICE_NONE), ZONE_CONFIG_OK);
        CHECK_EQ(zone_config_measuring_set(z, 7), ZONE_CONFIG_OK);
        CHECK_EQ(zone_config_controller_set(3, BRIDGE_DEVICE_NONE), ZONE_CONFIG_OK);
        CHECK_EQ(zone_config_device_needs_get(6), 0);
        static const uint8_t go[] = {7, 3, 6}, next[] = {3, 6, 1};
        for (size_t i = 0; i < sizeof go; i++) {
            if (removed) {
                leaves(go[i], true);
                zone_config_poll(1000);
            } else {
                CHECK_EQ(i == 0      ? zone_config_create("Other", go[i], &y)
                         : i == 1u ? zone_config_device_set(go[i], y)
                                   : zone_config_device_set(go[i], 3),
                         ZONE_CONFIG_OK);
            }
            CHECK_EQ(bridge_zone_get(z)->measuring, next[i]);
        }
    }
}

/* The zone's measuring device moves out while the controller cannot be told, as one of its settings
 * is missing or it is lost. That is kept, the owner can hear before what follows, and the
 * controller hears of the next one later. */
static void test_measuring_moves_out(void) {
    uint8_t     z = 0;
    for (unsigned lost = 0; lost < 2u; lost++) {
        start_receiver();
        LIVE(1, 2, 3, 4, 5, 6);
        is_new(6, "VA1234567896");
        CHECK_EQ(zone_config_device_set(6, 2), ZONE_CONFIG_OK);
        CHECK_EQ(bridge_zone_get(2)->measuring, 1);
        if (lost) {
            leaves(4, false);
        }
        CHECK_EQ(zone_config_create("New", 1, &z), ZONE_CONFIG_OK);
        CHECK(bridge_device_get(1)->zone == z && bridge_zone_get(2)->measuring == 6);
        zone_config_poll(1000);
        restart();
        CHECK(bridge_device_get(1)->zone == z && bridge_zone_get(2)->measuring == 6);
        if (lost) {
            LIVE(1, 2, 3, 4, 5, 6);
            is_a(4, "BP1234567894");
        }
        zone_config_poll(200000);
        CHECK(bridge_device_is_due(4));
        CHECK(DEVICE_HAS(4, "\"due\":true"));
        number(4, 0x03, "h/7/hvac/codes", 0x015D, 112);
        CHECK_EQ(zone_config_water_max_set(4, 50), ZONE_CONFIG_OK);
        CHECK_EQ(zone_config_device_needs_get(4), 0);
        sent.n = 0;
        for (uint32_t t = 1; t < 9u && !told_is(4, NULL, 0); t++) {
            zone_config_poll(200000u + t * ZONE_CONFIG_TELL_MS);
        }
        CHECK(told_is(4, NULL, 0));
        CHECK(read_doc(4, "d/BP1234567894/config", NULL) && read_doc(4, "h/7/z/2/config", NULL));
        w_heated(L(6), L(6), 4);
        DOC_IS_WANT();
    }
}

/* A controller that cannot be told takes no other change with it: each is kept, the page says that
 * it has not read it and what is missing, and once that is known it is told. */
static void test_kept_for_later(void) {
    uint8_t     hot = 0;
    start_receiver();
    LIVE(1, 2, 3, 4, 5, 6);
    is_new(6, "BP1234567896");
    CHECK_EQ(zone_config_controller_set(2, 4), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controller_set(3, 4), ZONE_CONFIG_OK);
    CHECK(zone_config_device_needs_get(4) != 0);
    /* To none, and to another: the owner hears that the first may go on. */
    CHECK_EQ(zone_config_controller_set(2, BRIDGE_DEVICE_NONE), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controller_set(3, 6), ZONE_CONFIG_OK);
    CHECK(controller_of(2) == BRIDGE_DEVICE_NONE && controller_of(3) == 6);
    CHECK_EQ(zone_config_hot_water_set(BRIDGE_DEVICE_NONE), ZONE_CONFIG_OK);
    CHECK(zone_config_hot_water_get(&hot) && hot == BRIDGE_DEVICE_NONE);
    CHECK_EQ(zone_config_device_set(3, 3), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_check(), ZONE_CONFIG_OK);
    CHECK(DEVICE_HAS(4, "\"kind\":\"receiver\"") && DEVICE_HAS(4, "\"due\":true"));
    CHECK(!DEVICE_HAS(4, "\"zone\"") && !DEVICE_HAS(4, "\"offset\"")
          && !DEVICE_HAS(4, "\"heard_s\""));
    CHECK(DEVICE_HAS(4, "\"needs\":[\"interface\",\"water_max\"]"));
    CHECK(ZONE_HAS(3, "\"controller\":6}"));
    restart();
    CHECK(controller_of(2) == BRIDGE_DEVICE_NONE && controller_of(3) == 6);
    CHECK(bridge_device_is_due(4));
    number(4, 0x03, "h/7/hvac/codes", 0x015D, 112);
    CHECK_EQ(zone_config_water_max_set(4, 50), ZONE_CONFIG_OK);
    CHECK(read_doc(4, "d/BP1234567894/config", NULL)
          && memmem(doc, doc_len, "\x01\x5E\x02\x02", 4) == NULL);
    /* A thermostat of its own takes a zone in the same way. */
    start_receiver();
    wall_joins(4);
    CHECK_EQ(zone_config_controls_set(6, true), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controller_set(2, 4), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_set(6, 2), ZONE_CONFIG_OK);
    CHECK(controller_of(2) == 6);
    /* And a zone whose measuring device is lost takes a new one, which measures. */
    start_receiver();
    LIVE(1, 2, 3, 4, 5, 6);
    is_new(6, "VA1234567896");
    CHECK_EQ(zone_config_controller_set(2, 4), ZONE_CONFIG_OK);
    leaves(1, false);
    CHECK_EQ(zone_config_device_set(6, 2), ZONE_CONFIG_OK);
    CHECK_EQ(bridge_zone_get(2)->measuring, 6);
}

/* All that is missing is named, and not only the first of it. */
static void test_all_needs(void) {
    start_receiver();
    LIVE(1, 2, 3, 4, 5, 20);
    is_a(20, "BP1234567820");
    CHECK(DEVICE_HAS(20, "\"needs\":[\"interface\",\"water_max\"") && DEVICE_HAS(20, "\"controller\""));
}

/* A zone set up here with no controller there gets the first that comes, and what it has then
 * stays: a second one that comes later does not put it in question. */
static void test_first_controller(void) {
    uint8_t z = 0;
    start();
    CHECK(zone_config_create("Hall", 1, &z) == ZONE_CONFIG_OK);
    CHECK_EQ(controller_of(z), BRIDGE_DEVICE_NONE);
    zone_config_poll(1000);
    LIVE(1, 2, 3, 4);
    is_new(4, "BP1234567894");
    zone_config_poll(2000);
    CHECK_EQ(controller_of(z), 4);
    CHECK(bridge_device_is_due(1) && bridge_device_is_due(4));
    LIVE(1, 2, 3, 4, 5);
    is_new(5, "BP1234567895");
    zone_config_poll(3000);
    CHECK_EQ(controller_of(z), 4);
    CHECK_EQ(zone_config_device_set(2, z), ZONE_CONFIG_OK);
    restart();
    CHECK_EQ(controller_of(z), 4);
}

static uint8_t asked(uint16_t zones) {
    uint8_t dev;
    CHECK_EQ(zone_config_question_get(&dev), zones);
    CHECK((dev == BRIDGE_DEVICE_NONE) == (zones == 0));
    return dev;
}
static uint16_t slot_bit(uint8_t zone) {
    size_t i = 0;
    while (bridge_zone_slot_get(i)->zone != zone) {
        i++;
    }
    return (uint16_t)(1u << i);
}

/* A receiver is replaced: its zones call none, so the owner is asked if they call the new one. */
static void test_question(void) {
    uint8_t hall = 0, den = 0, bath = 0;
    for (unsigned way = 0; way < 6u; way++) {
        start();
        LIVE(1, 2, 3, 4);
        is_new(4, "BP1234567894");
        CHECK(zone_config_create("Hall", 1, &hall) == ZONE_CONFIG_OK);
        CHECK(zone_config_create("Den", 2, &den) == ZONE_CONFIG_OK);
        zone_config_poll(1000);
        (void)asked(0); /* the first there is, or one that zones have already */
        leaves(4, true);
        zone_config_poll(2000);
        (void)asked(0);
        CHECK_EQ(zone_config_question_answer(4, true), ZONE_CONFIG_INVALID);
        LIVE(1, 2, 3, 5);
        is_new(5, "BP1234567895");
        zone_config_poll(3000);
        const uint16_t both = slot_bit(hall) | slot_bit(den);
        CHECK_EQ(asked(both), 5);
        CHECK(controller_of(hall) == BRIDGE_DEVICE_NONE && controller_of(den) == BRIDGE_DEVICE_NONE);
        /* A new zone has it, and is not asked about. */
        CHECK(zone_config_create("Bath", 3, &bath) == ZONE_CONFIG_OK);
        CHECK_EQ(controller_of(bath), 5);
        CHECK_EQ(asked(both), 5);
        restart();
        CHECK_EQ(asked(both), 5);
        CHECK_EQ(zone_config_question_answer(1, true), ZONE_CONFIG_INVALID);
        CHECK_EQ(asked(both), 5);
        if (way == 0) {
            CHECK_EQ(zone_config_question_answer(5, true), ZONE_CONFIG_OK);
            CHECK(controller_of(hall) == 5 && controller_of(den) == 5);
            CHECK(bridge_device_is_due(1) && bridge_device_is_due(2) && bridge_device_is_due(5));
        } else if (way == 1) {
            CHECK_EQ(zone_config_question_answer(5, false), ZONE_CONFIG_OK);
            CHECK(controller_of(hall) == BRIDGE_DEVICE_NONE);
        } else if (way == 2) { /* set one by one, and the last to none again later */
            CHECK_EQ(zone_config_controller_set(hall, 5), ZONE_CONFIG_OK);
            CHECK_EQ(asked(slot_bit(den)), 5);
            CHECK_EQ(zone_config_controller_set(den, 5), ZONE_CONFIG_OK);
            zone_config_poll(4000);
            CHECK_EQ(zone_config_controller_set(den, BRIDGE_DEVICE_NONE), ZONE_CONFIG_OK);
        } else if (way == 3) { /* it goes as well, and no other is asked about in its place */
            leaves(5, true);
            zone_config_poll(4000);
            CHECK_EQ(kvs.e[kvs_find(BRIDGE_KVS_DOMAIN_FRAMEWORK, ZONE_CONFIG_QUESTION_KEY)].b[1],
                     0xFF);
        } else if (way == 4) { /* out of reach of the network: nothing is asked until it is back */
            LIVE(1, 2, 3);
            (void)asked(0);
            LIVE(1, 2, 3, 5);
            CHECK_EQ(asked(both), 5);
            continue;
        } else { /* the record is of a version that is not known, or damaged */
            zone_config_poll(5000);
            const unsigned i = kvs_find(BRIDGE_KVS_DOMAIN_FRAMEWORK, ZONE_CONFIG_QUESTION_KEY);
            CHECK(i < KVS_MAX);
            kvs.e[i].b[0]++;
            fresh();
            (void)snapshot_load();
            zone_config_boot();
            check_devices();
            LIVE(1, 2, 3, 5);
        }
        (void)asked(0);
        restart();
        (void)asked(0);
    }
}

static uint8_t question_saved(void) {
    zone_config_poll(300000);
    const unsigned i = kvs_find(BRIDGE_KVS_DOMAIN_FRAMEWORK, ZONE_CONFIG_QUESTION_KEY);
    return i < KVS_MAX ? kvs.e[i].b[1] : 0xFF;
}

/* More than one controller at a time. */
static void test_question_of_several(void) {
    uint8_t hall = 0;
    for (unsigned way = 0; way < 7u; way++) {
        start();
        LIVE(1, 2, 3, 4);
        is_new(4, "BP1234567894");
        CHECK(zone_config_create("Hall", 1, &hall) == ZONE_CONFIG_OK);
        zone_config_poll(1000);
        LIVE(1, 2, 3, 4, 5);
        is_new(5, "BP1234567895");
        zone_config_poll(2000);
        (void)asked(0);
        if (way == 0) { /* there were two others: the owner chooses in the zone */
            LIVE(1, 2, 3, 4, 5, 6);
            is_new(6, "BP1234567896");
            zone_config_poll(3000);
            leaves(4, true);
            (void)asked(0);
            continue;
        }
        leaves(4, true); /* after the new one had paired */
        CHECK(controller_of(hall) == BRIDGE_DEVICE_NONE);
        CHECK_EQ(asked(slot_bit(hall)), 5);
        if (way == 1) {
            CHECK_EQ(zone_config_question_answer(5, true), ZONE_CONFIG_OK);
            CHECK_EQ(controller_of(hall), 5);
            continue;
        }
        if (way == 2) { /* a thermostat that only measures is not asked about, also later */
            LIVE(1, 2, 3, 5, 6);
            is_new(6, "RU1234567896");
            zone_config_poll(3000);
            CHECK_EQ(asked(slot_bit(hall)), 5);
            CHECK_EQ(zone_config_question_answer(5, false), ZONE_CONFIG_OK);
            LIVE(1, 2, 3, 5, 6, 7);
            is_new(7, "RU1234567897");
            zone_config_poll(4000);
            CHECK_EQ(question_saved(), 0xFF);
            continue;
        }
        LIVE(1, 2, 3, 5, 6);
        is_new(6, "BP1234567896");
        zone_config_poll(3000);
        CHECK_EQ(asked(slot_bit(hall)), 5);
        if (way == 3) {
            leaves(6, true);
            CHECK_EQ(asked(slot_bit(hall)), 5);
        } else if (way == 4) {
            leaves(5, true);
            CHECK_EQ(asked(slot_bit(hall)), 6);
        } else if (way == 5) { /* no is not asked again as one goes that no zone called */
            CHECK_EQ(zone_config_question_answer(5, false), ZONE_CONFIG_OK);
            leaves(6, true);
            (void)asked(0);
        } else { /* the one asked about is lost, and another comes */
            leaves(5, false);
            LIVE(1, 2, 3, 6, 7);
            is_new(7, "BP1234567897");
            zone_config_poll(4000);
            CHECK_EQ(asked(slot_bit(hall)), 7);
        }
    }
}

/* A no holds as a thermostat goes together with the one zone that it had. */
static void test_question_no_holds(void) {
    uint8_t hall = 0, bath = 0;
    start();
    LIVE(1, 2, 3, 4);
    is_new(4, "BP1234567894");
    CHECK(zone_config_create("Hall", 1, &hall) == ZONE_CONFIG_OK);
    zone_config_poll(1000);
    leaves(4, true);
    LIVE(1, 2, 3, 5, 6);
    is_new(5, "BP1234567895");
    is_new(6, "RU1234567896");
    zone_config_poll(2000);
    CHECK_EQ(zone_config_question_answer(5, false), ZONE_CONFIG_OK);
    CHECK(zone_config_create("Bath", 6, &bath) == ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controls_set(6, true), ZONE_CONFIG_OK);
    if (question_saved() != 0xFF) {
        CHECK_EQ(zone_config_question_answer(6, false), ZONE_CONFIG_OK);
    }
    leaves(6, true);
    (void)asked(0);
    zone_config_poll(400000);
    (void)asked(0);
}

/* One that is lost is not what replaced another. */
static void test_question_beside_a_lost_one(void) {
    uint8_t hall = 0;
    for (unsigned both = 0; both < 2u; both++) {
        start();
        LIVE(1, 2, 3, 4);
        is_new(4, "BP1234567894");
        zone_config_poll(1000);
        leaves(4, false);
        LIVE(1, 2, 3, 5);
        is_new(5, "BP1234567895");
        zone_config_poll(2000);
        CHECK(zone_config_create("Hall", 1, &hall) == ZONE_CONFIG_OK);
        CHECK_EQ(zone_config_controller_set(hall, 5), ZONE_CONFIG_OK);
        if (both) {
            LIVE(1, 2, 3, 5, 6);
            is_new(6, "BP1234567896");
            zone_config_poll(3000);
        }
        leaves(5, true);
        CHECK(controller_of(hall) == BRIDGE_DEVICE_NONE);
        if (both) {
            CHECK_EQ(asked(slot_bit(hall)), 6);
        } else {
            CHECK_EQ(question_saved(), 0xFF);
        }
    }
}

/* Of two thermostats the one asked about is said to measure alone: the other is asked about. */
static void test_question_moves_on(void) {
    uint8_t hall = 0, den = 0, bath = 0;
    start();
    LIVE(1, 2, 3, 4);
    is_new(4, "BP1234567894");
    CHECK(zone_config_create("Hall", 1, &hall) == ZONE_CONFIG_OK);
    zone_config_poll(1000);
    leaves(4, true);
    LIVE(1, 2, 3, 6, 7);
    is_new(6, "RU1234567896");
    is_new(7, "RU1234567897");
    zone_config_poll(2000);
    CHECK(zone_config_create("Den", 6, &den) == ZONE_CONFIG_OK);
    CHECK(zone_config_create("Bath", 7, &bath) == ZONE_CONFIG_OK);
    CHECK_EQ(asked(slot_bit(hall)), 6);
    CHECK_EQ(zone_config_controls_set(6, false), ZONE_CONFIG_OK);
    CHECK_EQ(asked(slot_bit(hall)), 7);
}

/* The record names a place that nobody has, or that there is not: who takes it is not asked about. */
static void test_question_of_a_free_place(void) {
    static const uint8_t places[] = {1, 7, 8, 0xFE};
    uint8_t              hall     = 0;
    for (unsigned n = 0; n < sizeof places; n++) {
        start();
        LIVE(1, 2, 3, 4);
        is_new(4, "BP1234567894");
        CHECK(zone_config_create("Hall", 1, &hall) == ZONE_CONFIG_OK);
        zone_config_poll(1000);
        leaves(4, true);
        LIVE(1, 2, 3, 5);
        is_new(5, "BP1234567895");
        CHECK_EQ(asked(slot_bit(hall)), 5);
        snapshot_poll(100000);
        zone_config_poll(100000);
        kvs.e[kvs_find(BRIDGE_KVS_DOMAIN_FRAMEWORK, ZONE_CONFIG_QUESTION_KEY)].b[1] = places[n];
        fresh();
        (void)snapshot_load();
        zone_config_boot();
        check_devices();
        LIVE(1, 2, 3, 5);
        (void)asked(0);
        CHECK_EQ(zone_config_name_set(hall, "Hallway"), ZONE_CONFIG_OK); /* any change saves it */
        CHECK_EQ(question_saved(), 0xFF);
    }
}

/* The home's records are damaged: a question from before is not asked of who is there then. */
static void test_question_of_a_lost_home(void) {
    uint8_t hall = 0;
    start();
    LIVE(1, 2, 3, 4);
    is_new(4, "BP1234567894");
    CHECK(zone_config_create("Hall", 1, &hall) == ZONE_CONFIG_OK);
    zone_config_poll(1000);
    leaves(4, true);
    LIVE(1, 2, 3, 5);
    is_new(5, "BP1234567895");
    CHECK_EQ(asked(slot_bit(hall)), 5);
    snapshot_poll(100000);
    zone_config_poll(100000);
    kvs.e[kvs_find(BRIDGE_KVS_DOMAIN_FRAMEWORK, ZONE_CONFIG_CONTROLLERS_KEY)].b[0]++;
    fresh();
    (void)snapshot_load();
    zone_config_boot();
    check_devices();
    LIVE(1, 2, 3, 5);
    (void)asked(0);
    zone_config_poll(200000);
    CHECK_EQ(kvs.e[kvs_find(BRIDGE_KVS_DOMAIN_FRAMEWORK, ZONE_CONFIG_QUESTION_KEY)].b[1], 0xFF);
}

/* What a server left with no controller is no reason to ask: neither as the home is taken over,
 * with all of it seen, nor as a receiver comes later. */
static void test_question_not_of_a_server(void) {
    start_relay();
    CHECK(controller_of(2) == 4 && controller_of(3) == BRIDGE_DEVICE_NONE);
    zone_config_poll(1000);
    (void)asked(0);
    /* A zone that the owner's removal left with none is asked about, the server's is not. */
    LIVE(1, 2, 3, 4, 5);
    is_new(5, "BP1234567895");
    zone_config_poll(2000);
    (void)asked(0);
    leaves(4, true);
    CHECK_EQ(asked(slot_bit(2)), 5);
    start_heated();
    SOURCE_DOCUMENT(4, 0x0D, 0, 0x0B, 1);
    CHECK_EQ(controller_of(2), BRIDGE_DEVICE_NONE);
    LIVE(1, 2, 3, 4, 5);
    is_new(5, "BP1234567895");
    zone_config_poll(1000);
    (void)asked(0);
}

/* A thermostat in place of one that was removed: once it has its zone, as it can have none
 * before. And one that only measured, which the owner sets to control. */
static void test_question_of_a_thermostat(void) {
    uint8_t hall = 0, den = 0;
    for (unsigned set = 0; set < 2u; set++) {
        start();
        LIVE(1, 2, 3, 4);
        is_new(4, set ? "BP1234567894" : "RU1234567894");
        CHECK(zone_config_create("Hall", 1, &hall) == ZONE_CONFIG_OK);
        CHECK_EQ(controller_of(hall), 4);
        if (set) {
            LIVE(1, 2, 3, 4, 5);
            is_new(5, "RU1234567895");
        }
        leaves(4, true);
        zone_config_poll(1000);
        LIVE(1, 2, 3, 5);
        is_new(5, "RU1234567895");
        zone_config_poll(2000);
        (void)asked(0);
        CHECK(zone_config_create("Den", 5, &den) == ZONE_CONFIG_OK);
        if (set) {
            (void)asked(0);
            CHECK_EQ(zone_config_controls_set(5, true), ZONE_CONFIG_OK);
        }
        CHECK_EQ(asked(slot_bit(hall)), 5);
        CHECK_EQ(zone_config_question_answer(5, true), ZONE_CONFIG_OK);
        CHECK(controller_of(hall) == 5 && controller_of(den) == 5);
    }
}

/* 10 zones at most, those that call it already counted. */
static void test_question_ten(void) {
    uint8_t z[13] = {0};
    char    serial[16], name[8];
    start();
    LIVE(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 20);
    is_new(20, "BP1234567820");
    for (uint8_t d = 1; d <= 12u; d++) {
        snprintf(serial, sizeof serial, "VA12345678%02u", d + 30u);
        snprintf(name, sizeof name, "Z%u", d);
        if (d > 3u) {
            is_new(d, serial);
        }
        CHECK(zone_config_create(name, d, &z[d]) == ZONE_CONFIG_OK);
    }
    zone_config_poll(1000);
    leaves(20, true);
    zone_config_poll(2000);
    LIVE(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 21);
    is_new(21, "BP1234567821");
    zone_config_poll(3000);
    CHECK_EQ(asked(0x03FF), 21);
    CHECK_EQ(zone_config_controller_set(z[12], 21), ZONE_CONFIG_OK);
    CHECK_EQ(asked(0x01FF), 21);
    CHECK_EQ(zone_config_question_answer(21, true), ZONE_CONFIG_OK);
    CHECK(controller_of(z[9]) == 21 && controller_of(z[10]) == BRIDGE_DEVICE_NONE);
    (void)asked(0);
}

/* A receiver that was reset gets its documents with no edit. The zones that they name are its own
 * from then on, also once another comes. */
static void test_links_of_reset(void) {
    struct msg m = {0};
    uint8_t    dev;
    start();
    LIVE(1, 2, 3, 4);
    cloud_zone_write(1, 2, 0);
    is_new(4, "BP1234567894");
    number(4, 0x03, "h/7/hvac/codes", 0x015D, 112);
    tlv(&m, 0x2040, 4800, 2);
    device_document(4, "h/7/c/1/config", &m);
    CHECK_EQ(zone_config_hot_water_set(BRIDGE_DEVICE_NONE), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_needs_get(4), 0);
    CHECK_EQ(controller_of(2), 4);
    CHECK(read_doc(4, "d/BP1234567894/config", NULL)
          && memmem(doc, doc_len, "\x01\x5E\x02\x02\x02", 5) != NULL);
    LIVE(1, 2, 3, 4, 5);
    is_a(5, "BP1234567895");
    CHECK(zone_config_controller_get(2, &dev) == ZONE_CONFIG_OK && dev == 4);
}

/* A start at which the slot of a receiver, removed before a power cut, holds another device: that
 * one is not taken for it, nor given what was seen of it. */
static void test_slot_is_anothers(void) {
    static const char *const serial[] = {"VA1234567899", "BP1234567899"};
    for (unsigned i = 0; i < 2u; i++) {
        bool     is;
        uint16_t id;
        uint8_t  z = 0;
        start_relay();
        zone_config_poll(1000);
        CHECK(zone_config_interface_get(4, &id) && id == 112);
        snapshot_poll(100000);
        zone_config_poll(100000);
        fresh();
        (void)snapshot_load();
        zone_config_boot();
        alt[4]         = 0x77;
        slot_ids[4][3] = 0x77;
        LIVE(1, 2, 3, 4);
        CHECK_EQ(snapshot_devices_check(), 0x10u);
        zone_config_device_drop(4, false); /* as device_forget() in bridge_network.c */
        exchange_device_drop(4);
        device_slot_clear(4);
        is_new(4, serial[i]);
        zone_config_poll(200000);
        CHECK(!zone_config_interface_get(4, &id));
        CHECK_EQ(zone_config_controls_get(4, &is) == ZONE_CONFIG_OK, i == 1u);
        if (i == 0) {
            CHECK_EQ(zone_config_create("New", 4, &z), ZONE_CONFIG_OK);
            CHECK(read_doc(4, "d/VA1234567899/config", NULL));
        }
        alt[4] = 0;
    }
}

/* A server may allow hotter water than the owner can here. That is kept, and with it all else. */
static void test_hot_circuit(void) {
    struct msg m = {0};
    start_relay();
    tlv(&m, 0x2040, 8000, 2);
    device_document(4, "h/7/c/1/config", &m);
    CHECK_EQ(zone_config_name_set(2, "Den"), ZONE_CONFIG_OK);
    zone_config_poll(1000);
    leaves(4, false);
    zone_config_poll(2000);
    restart();
    CHECK(strcmp(bridge_zone_get(2)->name, "Den") == 0);
}

/* A server's document gives the receiver the hot water and no zone: that is known, and no zone is
 * its own here either. */
static void test_heats_none(void) {
    static const uint8_t hot[] = {0x0D, 0};
    start_relay();
    CHECK_EQ(controller_of(2), 4);
    source_document(4, hot, sizeof hot);
    CHECK_EQ(controller_of(2), BRIDGE_DEVICE_NONE);
    CHECK_EQ(zone_config_device_set(3, 2), ZONE_CONFIG_OK);
    CHECK(read_doc(1, "h/7/z/2/config", NULL));
    CHECK(!names("s", 4));
}

/* A zone goes to a thermostat in it: the receiver that a server had for it hears of it, or may
 * have had it, however the thermostat came to it. */
static void wall_joins(uint8_t zone) {
    LIVE(1, 2, 3, 4, 5, 6);
    is_a(6, "RU1234567896");
    system_offset_set(6, 0);
    if (zone != 0) {
        cloud_zone_write(6, zone, 0);
    }
}
static void test_wall_takes_zone(void) {
    uint8_t e = 0;
    /* The owner says that it is wired. */
    start_relay();
    wall_joins(2);
    CHECK_EQ(zone_config_controls_set(6, true), ZONE_CONFIG_OK);
    CHECK(controller_of(2) == 6 && bridge_device_is_due(4));
    CHECK(read_doc(4, "d/BP1234567894/config", NULL));
    CHECK(memmem(doc, doc_len, "\x01\x5E\x02\x02\x02", 5) == NULL);
    /* The receiver cannot be told now. */
    start_relay();
    leaves(4, false);
    wall_joins(2);
    port_gone |= 1u << 4;
    /* It shows by itself that it is. */
    start_relay();
    wall_joins(2);
    shows();
    CHECK(controller_of(2) == 6 && !bridge_device_is_due(4));
    CHECK_EQ(zone_config_device_set(2, 2), ZONE_CONFIG_OK);
    CHECK(bridge_device_is_due(4) && bridge_device_is_due(6));
    /* Before that zone is edited, the thermostat gets this bridge's documents for another reason,
     * or leaves the zone. */
    for (unsigned i = 0; i < 3u; i++) {
        uint8_t z = 0;
        start_relay();
        wall_joins(2);
        shows();
        if (i == 0) {
            CHECK_EQ(zone_config_water_max_set(6, 50), ZONE_CONFIG_OK);
        } else if (i == 1u) {
            struct msg w = {0};
            tlv(&w, 0x2040, 4800, 2);
            device_document(6, "h/7/c/1/config", &w);
            CHECK_EQ(zone_config_controller_set(3, BRIDGE_DEVICE_NONE), ZONE_CONFIG_OK);
            CHECK(read_doc(6, "d/RU1234567896/config", NULL)); /* zone 2 is in it */
        } else {
            system_blank_set(6);
            CHECK_EQ(zone_config_create("New", 6, &z), ZONE_CONFIG_OK);
            CHECK_EQ(controller_of(z), 6);
        }
        CHECK(controller_of(2) == 6 && bridge_device_is_due(4));
    }
    /* The receiver is held back, as its water temperature is not known: the owner hears that it may
     * go on, before and after. */
    start_receiver();
    static const uint8_t two[] = {0x0D, 0, 0x02, 2};
    source_document(4, two, sizeof two);
    wall_joins(2);
    shows();
    CHECK_EQ(zone_config_water_max_set(6, 50), ZONE_CONFIG_OK);
    CHECK(controller_of(2) == 6 && zone_config_device_needs_get(4) != 0);
    start_receiver();
    source_document(4, two, sizeof two);
    wall_joins(2);
    shows();
    /* The same where only the receiver itself knows what it heats. */
    start_receiver();
    wall_joins(2);
    shows();
    CHECK_EQ(zone_config_water_max_set(6, 50), ZONE_CONFIG_OK);
    CHECK(controller_of(2) == 6 && zone_config_device_needs_get(4) != 0);
    /* It is moved to a zone whose controller is not known. */
    struct msg m = {0};
    start_receiver();
    wall_joins(0);
    shows();
    number(4, 0x03, "h/7/hvac/codes", 0x015D, 112);
    tlv(&m, 0x2040, 4800, 2);
    device_document(4, "h/7/c/1/config", &m);
    CHECK_EQ(zone_config_controller_get(3, &e), ZONE_CONFIG_CONTROLLER_NOT_KNOWN);
    CHECK_EQ(zone_config_device_set(6, 3), ZONE_CONFIG_OK);
    CHECK(controller_of(3) == 6 && bridge_device_is_due(4));
}

/* A thermostat took a zone from the receiver only by what it reported, and nothing was edited yet.
 * Whatever comes next, the receiver hears of it, or the owner that it may go on. */
static void wall_showed(void) {
    start_relay();
    wall_joins(2);
    shows();
    zone_config_poll(500);
    CHECK(controller_of(2) == 6 && !bridge_device_is_due(4));
}
static void test_wall_goes_again(void) {
    /* It is lost, or removed, or said to control nothing. */
    for (unsigned i = 0; i < 3u; i++) {
        wall_showed();
        if (i == 2u) {
            CHECK_EQ(zone_config_controls_set(6, false), ZONE_CONFIG_OK);
        } else {
            leaves(6, i == 1u);
        }
        zone_config_poll(1000);
        /* Said to control nothing, it hears so, and the receiver has the zone. */
        CHECK(bridge_device_is_due(4) && bridge_device_is_due(6) == (i == 2u));
        CHECK(read_doc(4, "d/BP1234567894/config", NULL));
        CHECK((memmem(doc, doc_len, "\x01\x5E\x02\x02\x02", 5) != NULL) == (i == 2u));
    }
    /* The owner chooses it before the next look, in a zone that was edited here. */
    start_relay();
    CHECK_EQ(zone_config_device_set(3, 2), ZONE_CONFIG_OK);
    CHECK(read_doc(4, "d/BP1234567894/config", NULL) && read_doc(4, "h/7/c/1/config", NULL)
          && read_doc(4, "h/7/z/2/config", NULL) && read_doc(4, "h/7/z/0/config", NULL));
    CHECK(!bridge_device_is_due(4));
    wall_joins(2);
    shows();
    CHECK_EQ(zone_config_controller_set(2, 6), ZONE_CONFIG_OK);
    CHECK(bridge_device_is_due(4));
    /* The owner chooses it, and what the receiver heats is known to that alone, which cannot be
     * told: kept, and the warning stays. Told, once it can be. */
    start_receiver();
    wall_joins(2);
    shows();
    CHECK_EQ(zone_config_controller_set(2, 6), ZONE_CONFIG_OK);
    number(4, 0x03, "h/7/hvac/codes", 0x015D, 112);
    CHECK_EQ(zone_config_water_max_set(4, 50), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controller_set(2, 6), ZONE_CONFIG_OK);
    CHECK(bridge_device_is_due(4));
    CHECK_EQ(zone_config_water_max_set(6, 50), ZONE_CONFIG_OK);
    /* No warning while it is only on its way, but if the receiver is lost before it reads. */
    CHECK_EQ(zone_config_controller_set(3, BRIDGE_DEVICE_NONE), ZONE_CONFIG_OK);
    leaves(4, false);
}

/* The last device of a receiver's zone is lost, and the owner gives the empty zone to another at
 * once: the receiver hears of it. */
static void test_empty_zone_changes_hands(void) {
    start_relay();
    LIVE(1, 2, 3, 4, 5);
    is_new(5, "BP1234567895");
    zone_config_poll(500);
    leaves(1, false);
    CHECK_EQ(zone_config_controller_set(2, 5), ZONE_CONFIG_OK);
    CHECK(bridge_device_is_due(4));
}

/* Two receivers, whose zones were not seen, and valves in zones 2 and 3. */
static void start_pair(void) {
    start();
    LIVE(1, 2, 3, 4, 5);
    is_a(4, "BP1234567894");
    is_a(5, "BP1234567895");
    cloud_zone_write(1, 2, 0);
    cloud_zone_write(2, 3, 0);
    system_home_read("7");
    CHECK_EQ(zone_config_hot_water_set(BRIDGE_DEVICE_NONE), ZONE_CONFIG_OK);
    for (uint8_t d = 4; d < 6u; d++) {
        CHECK_EQ(zone_config_interface_set(d, 71), ZONE_CONFIG_OK);
        CHECK_EQ(zone_config_water_max_set(d, 50), ZONE_CONFIG_OK);
    }
}

/* A receiver is lost and its zone given away, but given back before it reads: it has what it
 * should. */
static void test_given_back(void) {
    uint8_t tag[8];
    start_pair();
    CHECK_EQ(zone_config_controller_set(2, 4), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controller_set(3, 4), ZONE_CONFIG_OK);
    zone_config_poll(1000);
    CHECK(read_doc(4, "d/BP1234567894/config", NULL));
    memcpy(tag, etag, sizeof tag);
    leaves(4, false);
    zone_config_poll(2000);
    CHECK_EQ(zone_config_controller_set(2, 5), ZONE_CONFIG_OK);
    LIVE(1, 2, 3, 4, 5);
    is_a(4, "BP1234567894");
    zone_config_poll(3000);
    CHECK_EQ(zone_config_controller_set(2, 4), ZONE_CONFIG_OK);
    (void)read_doc(4, "d/BP1234567894/config", tag);
    CHECK_EQ(ans.code, 0x43);
}

/* A thermostat that controls the heating goes to a new zone: the receiver never had that one, nor
 * the zone that goes, and has nothing to hear. */
static void test_wall_in_unused_zone(void) {
    uint8_t z = 0;
    start_relay();
    wall_joins(4);
    shows();
    CHECK_EQ(zone_config_create("New", 6, &z), ZONE_CONFIG_OK);
    CHECK(z == 1 && bridge_zone_get(4) == NULL);
    zone_config_poll(1000);
    CHECK_EQ(controller_of(z), 6);
    CHECK(!bridge_device_is_due(4));
    leaves(4, false);
}

/* A zone made here goes with its last device, and the receiver is lost before it reads that: it
 * hears it once it is back. */
static void test_emptied_then_lost(void) {
    uint8_t z = 0;
    start_pair();
    CHECK_EQ(zone_config_controller_set(2, 4), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controller_set(3, 4), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_create("New", 3, &z), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controller_set(z, 4), ZONE_CONFIG_OK);
    zone_config_poll(1000);
    CHECK(read_doc(4, "d/BP1234567894/config", NULL));
    leaves(4, false);
    zone_config_poll(2000);
    CHECK_EQ(zone_config_device_set(3, 2), ZONE_CONFIG_OK);
    CHECK(bridge_zone_get(z) == NULL);
    restart();
    LIVE(1, 2, 3, 4, 5);
    is_a(4, "BP1234567894");
    zone_config_poll(200000);
    CHECK(bridge_device_is_due(4));
}

/* A thermostat that was not heard before reports from a zone in use: the zone keeps its controller,
 * the receiver. */
static void test_late_thermostat(void) {
    start_relay();
    CHECK_EQ(zone_config_device_set(3, 2), ZONE_CONFIG_OK);
    zone_config_poll(1000);
    wall_joins(0);
    acts(6, "h/7/z/2/act", 1);
    CHECK_EQ(bridge_device_get(6)->zone, 2);
    CHECK_EQ(controller_of(2), 4);
    CHECK(read_doc(4, "d/BP1234567894/config", NULL));
    CHECK(memmem(doc, doc_len, "\x01\x5E\x02\x02\x02", 5) != NULL);
    CHECK_EQ(zone_config_name_set(2, "Den"), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_measuring_set(2, 1), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_needs_get(1), 0);
    CHECK(read_doc(1, "h/7/z/2/config", NULL));
    CHECK_EQ(zone_config_controls_set(6, false), ZONE_CONFIG_OK);
    CHECK_EQ(controller_of(2), 4);
    /* Or it shows that it is, and the receiver, which had read the zone's record, hears of it. */
    start_relay();
    CHECK_EQ(zone_config_device_set(3, 2), ZONE_CONFIG_OK);
    zone_config_poll(1000);
    CHECK(read_doc(4, "d/BP1234567894/config", NULL) && read_doc(4, "h/7/c/1/config", NULL)
          && read_doc(4, "h/7/z/2/config", NULL) && read_doc(4, "h/7/z/0/config", NULL));
    CHECK(!bridge_device_is_due(4));
    wall_joins(0);
    acts(6, "h/7/z/2/act", 1);
    shows();
    zone_config_poll(2000);
    CHECK(controller_of(2) == 6 && bridge_device_is_due(4));
}

/* A thermostat that turns out not to be wired switches no hot water either. */
static void test_hot_water_of_sensor(void) {
    uint8_t dev = 0;
    start_heated();
    CHECK(zone_config_hot_water_get(&dev) && dev == 4);
    CHECK_EQ(zone_config_controls_set(4, false), ZONE_CONFIG_OK);
    zone_config_poll(1000);
    CHECK(!zone_config_hot_water_get(&dev) || dev == BRIDGE_DEVICE_NONE);
    LIVE(1, 2, 3, 4, 5);
    is_new(5, "BP1234567895");
    CHECK_EQ(zone_config_hot_water_set(5), ZONE_CONFIG_OK);
    zone_config_poll(2000);
    CHECK(zone_config_hot_water_get(&dev) && dev == 5);
}

/* Two controllers never have one circuit's number, though the second says the first's. */
static void test_circuit_numbers(void) {
    start_pair();
    CHECK_EQ(zone_config_controller_set(2, 5), ZONE_CONFIG_OK);
    CHECK(read_doc(1, "h/7/z/2/config", NULL) && circuit_is(1));
    number(4, 0x03, "h/7/c/1/act", 0x40A0, 0);
    CHECK_EQ(zone_config_controller_set(3, 4), ZONE_CONFIG_OK);
    CHECK(read_doc(2, "h/7/z/3/config", NULL) && circuit_is(2));
    CHECK(read_doc(1, "h/7/z/2/config", NULL) && circuit_is(1));
}

/* The last device that could have been a zone's controller is removed: the zone has none now, and
 * its devices hear so. */
static void test_unknown_is_removed(void) {
    uint8_t dev = 0;
    start();
    LIVE(1, 4); /* 4 has not said what it is */
    cloud_zone_write(1, 2, 0);
    system_home_read("7");
    zone_config_poll(1000);
    CHECK_EQ(zone_config_controller_get(2, &dev), ZONE_CONFIG_CONTROLLER_NOT_KNOWN);
    CHECK(!bridge_device_is_due(1));
    leaves(4, true);
    zone_config_poll(2000);
    CHECK_EQ(controller_of(2), BRIDGE_DEVICE_NONE);
    CHECK(bridge_device_is_due(1));
}

/* The only device of a zone is lost: the zone's controller hears that nobody is left, also if the
 * zone is deleted first. */
static void test_last_is_lost(void) {
    for (unsigned i = 0; i < 2u; i++) {
        start_relay();
        zone_config_poll(1000);
        CHECK(!bridge_device_is_due(4));
        leaves(1, false);
        if (i == 0) {
            zone_config_poll(2000);
        } else {
            CHECK_EQ(zone_config_delete(2), ZONE_CONFIG_OK);
        }
        CHECK(bridge_device_is_due(4));
    }
    /* The controller is lost too: it may go on with that zone, which nobody can see any more. */
    start_relay();
    CHECK_EQ(zone_config_controller_set(3, BRIDGE_DEVICE_NONE), ZONE_CONFIG_OK);
    zone_config_poll(1000);
    leaves(4, false);
    leaves(1, false);
    CHECK_EQ(zone_config_delete(2), ZONE_CONFIG_OK);
}

/* A thermostat was lost and is back: it says itself which zone is its own. */
static void test_wall_back(void) {
    start_heated();
    CHECK_EQ(zone_config_device_set(2, 2), ZONE_CONFIG_OK);
    zone_config_poll(1000);
    leaves(4, false);
    zone_config_poll(2000);
    LIVE(1, 2, 3, 4);
    is_a(4, "RU1234567894");
    zone_config_poll(3000);
    for (unsigned i = 0; i < 3u; i++) {
        reads(4, "d/RU1234567894/sen", 2000, 2000);
    }
    zone_config_poll(4000);
    acts(4, "h/7654321/z/1/act", 1);
    zone_config_poll(5000);
    CHECK(bridge_device_get(4)->zone == 1 && controller_of(1) == 4);
}

/* A thermostat with ten zones, alone in its own, can go to an empty one: it still has ten. */
static void test_ten_and_move(void) {
    uint8_t own = 0, z = 0;
    start();
    LIVE(1, 2, 3, 4, 5, 6, 7, 8, 9, 14);
    for (uint8_t d = 1; d < ZONES_OF_ONE; d++) { /* each says what it is first */
        char serial[16];
        snprintf(serial, sizeof serial, "VA12345678%02u", d);
        is_new(d, serial);
    }
    is_new(14, "RU1234567814");
    CHECK(zone_config_create("Own", 14, &own) == ZONE_CONFIG_OK);
    for (uint8_t d = 1; d < ZONES_OF_ONE; d++) {
        CHECK_EQ(zone_config_create("Zone", d, &z), ZONE_CONFIG_OK);
    }
    CHECK_EQ(zone_config_create("New", 14, &z), ZONE_CONFIG_OK);
}

/* The records of each: one that does not hold together loads nothing. */
/* The role in the document that the device reads, and its interface, 0 for none. */
static unsigned role_of(uint8_t dev, const char *path, unsigned *interface) {
    const uint8_t *v;
    size_t         n;
    /* One that asks with no ETag was reset. */
    CHECK(read_doc(dev, path, system_is_blank(dev) ? NULL : (const uint8_t *)"another"));
    *interface = tlv_find(doc, doc_len, 0x015D, &v, &n) && n == 2u ? (unsigned)(v[0] << 8 | v[1]) : 0u;
    return tlv_find(doc, doc_len, 0x015E, &v, &n) && n == 2u ? (unsigned)(v[0] << 8 | v[1]) : 0u;
}
#define WALL6 "d/RU1234567896/config"

/* The typical homes of docs/heating-setup.md with a receiver: the thermostat measures. */
static void test_receiver_and_thermostat(void) {
    unsigned id   = 0;
    uint8_t  z    = 0, dev;
    uint16_t seen = 0;
    bool     is   = true;
    start_relay();
    wall_joins(0);
    number(6, 0x03, "h/7/hvac/codes", 0x015D, 200);
    CHECK(zone_config_controls_get(6, &is) == ZONE_CONFIG_OK && !is);
    CHECK(zone_config_interface_get(6, &seen) && seen == 200);
    /* A zone with no TRV: it measures, and the receiver heats. */
    CHECK_EQ(zone_config_create("Hall", 6, &z), ZONE_CONFIG_OK);
    CHECK_EQ(controller_of(z), 4);
    CHECK(role_of(6, WALL6, &id) == (0x0900u | z) && id == 200);
    CHECK(memmem(doc, doc_len, "\x01\x58\x02\x00\x00", 5) != NULL);
    CHECK(read_doc(4, "d/BP1234567894/config", NULL));
    const uint8_t heats[] = {0x01, 0x5E, 2, 0x02, z};
    CHECK(memmem(doc, doc_len, heats, sizeof heats) != NULL);
    CHECK(!get(6, "h/7/c/1/config", NULL, 3)); /* the receiver's */
    w_heated(L(6), L(-1), 4);
    char p[32];
    snprintf(p, sizeof p, "h/7/z/%u/config", z);
    CHECK(read_doc(6, p, NULL));
    DOC_IS_WANT();
    CHECK(!bridge_device_is_due(6));
    /* A zone with TRVs: one measures, until the owner chooses the thermostat. */
    CHECK_EQ(zone_config_device_set(6, 2), ZONE_CONFIG_OK);
    CHECK_EQ(role_of(6, WALL6, &id), 0x0302u);
    CHECK(id == 200 && role(1) == 0x0D02);
    CHECK_EQ(zone_config_measuring_set(2, 6), ZONE_CONFIG_OK);
    CHECK_EQ(role_of(6, WALL6, &id), 0x0902u);
    CHECK(role(1) == 0x0502 && controller_of(2) == 4);
    /* No controller of a zone, of the hot water, or with a water temperature. */
    CHECK_EQ(zone_config_controller_set(3, 6), ZONE_CONFIG_CONTROLLER);
    CHECK_EQ(zone_config_hot_water_set(6), ZONE_CONFIG_CONTROLLER);
    CHECK_EQ(zone_config_water_max_set(6, 50), ZONE_CONFIG_CONTROLLER);
    /* The receiver is lost, or removed: the thermostat does not take over by itself. */
    leaves(4, false);
    zone_config_poll(1000);
    CHECK(zone_config_controls_get(6, &is) == ZONE_CONFIG_OK && !is);
    start_relay();
    wall_joins(3);
    leaves(4, true);
    zone_config_poll(1000);
    CHECK(zone_config_controls_get(6, &is) == ZONE_CONFIG_OK && !is);
    CHECK(controller_of(3) == BRIDGE_DEVICE_NONE && zone_config_hot_water_get(&dev));
    /* It drives something after all, with an interface that drives nothing: that is asked. */
    CHECK_EQ(zone_config_interface_set(6, 200), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controls_set(6, true), ZONE_CONFIG_OK);
    CHECK(controller_of(3) == 6 && (zone_config_device_needs_get(6) & BRIDGE_DEVICE_NEEDS_INTERFACE));
    CHECK_EQ(zone_config_interface_set(6, 200), ZONE_CONFIG_INVALID);
    CHECK_EQ(zone_config_interface_set(6, 71), ZONE_CONFIG_OK);
    CHECK(!(zone_config_device_needs_get(6) & BRIDGE_DEVICE_NEEDS_INTERFACE));
}

static unsigned home_number(void) {
    uint32_t n = 0;
    (void)system_home_get(&n);
    return (unsigned)n;
}

static bool reads_zone(uint8_t dev) {
    char p[40];
    snprintf(p, sizeof p, "h/%u/z/%u/config", home_number(), bridge_device_get(dev)->zone);
    return read_doc(dev, p, NULL) && !bridge_device_is_due(dev);
}

/* A new thermostat has no interface, and none is made up; one that it says later is handed back. */
static void test_new_thermostat(void) {
    unsigned id = 1;
    start_relay();
    LIVE(1, 2, 3, 4, 5, 6);
    is_new(6, "RU1234567896");
    CHECK_EQ(zone_config_device_set(6, 3), ZONE_CONFIG_OK);
    CHECK(role_of(6, WALL6, &id) == 0x0303 && id == 0);
    zone_config_poll(1000);
    restart();
    is_a(6, "RU1234567896");
    CHECK_EQ(zone_config_device_needs_get(6), 0);
    number(6, 0x03, "h/7/hvac/codes", 0x015D, 71);
    CHECK(role_of(6, WALL6, &id) == 0x0303 && id == 71);
    /* The bridge sees its own document go by: role 03 is no sign that it controls. */
    bool is = true;
    start_relay();
    LIVE(1, 2, 3, 4, 5, 6);
    is_new(6, "RU1234567896");
    CHECK_EQ(zone_config_device_set(6, 3), ZONE_CONFIG_OK);
    relayed = true;
    CHECK(role_of(6, WALL6, &id) == 0x0303 && read_doc(6, "h/7/z/3/config", NULL));
    relayed = false;
    CHECK(zone_config_controls_get(6, &is) == ZONE_CONFIG_OK && !is);
    /* It has none by its document: one that the owner sets is to be told, and as it does not
     * measure its zone, that is a controller's document. */
    CHECK(!bridge_device_is_due(6));
    CHECK_EQ(zone_config_interface_set(6, 71), ZONE_CONFIG_OK);
    CHECK(bridge_device_is_due(6));
    CHECK(role_of(6, WALL6, &id) == 0x0303 && id == 71);
    CHECK_EQ(zone_config_controls_set(6, true), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_water_max_set(6, 50), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_hot_water_set(BRIDGE_DEVICE_NONE), ZONE_CONFIG_OK);
    CHECK(role_of(6, WALL6, &id) == 0x0303 && id == 71);
    /* A reset takes it, and it gets it back: with none nothing drives its relay, which keeps the
     * last state. */
    for (unsigned controls = 0; controls < 2u; controls++) {
        start_relay();
        wall_joins(3);
        number(6, 0x03, "h/7/hvac/codes", 0x015D, 71);
        relayed = true;
        CHECK_EQ(zone_config_controls_set(6, controls != 0), ZONE_CONFIG_OK);
        CHECK_EQ(zone_config_water_max_set(6, 50),
                 controls ? ZONE_CONFIG_OK : ZONE_CONFIG_CONTROLLER);
        zone_config_poll(1000);
        CHECK((role_of(6, WALL6, &id) & 0xFFu) == 3 && id == 71);
        is_new(6, "RU1234567896");
        CHECK((role_of(6, WALL6, &id) & 0xFFu) == 3 && id == 71);
        relayed = false;
    }
}

/* A thermostat is said to control nothing: it is told once, however long that takes. */
static void test_controls_no_more(void) {
    static uint8_t before[256];
    uint8_t        z = 0;
    unsigned       id = 0;
    bool           is = true;
    /* One that does not measure its zone gets the very same document. */
    for (unsigned reset = 0; reset < 2u; reset++) {
        start_relay();
        wall_joins(3);
        shows();
        relayed = true;
        CHECK_EQ(zone_config_measuring_set(3, 2), ZONE_CONFIG_OK);
        CHECK_EQ(zone_config_controls_set(6, true), ZONE_CONFIG_OK);
        CHECK_EQ(zone_config_water_max_set(6, 50), ZONE_CONFIG_OK);
        zone_config_poll(1000);
        CHECK(role_of(6, WALL6, &id) == 0x0303 && id == 71);
        const size_t n = doc_len;
        CHECK(n <= sizeof before);
        memcpy(before, doc, n);
        CHECK_EQ(zone_config_controls_set(6, false), ZONE_CONFIG_OK);
        CHECK(controller_of(3) == 4);
        zone_config_poll(2000);
        CHECK(bridge_device_is_due(6));
        CHECK(role_of(6, WALL6, &id) == 0x0303 && id == 71);
        CHECK(doc_len == n && memcmp(before, doc, n) == 0);
        CHECK(read_doc(6, "h/7/z/3/config", NULL) && !bridge_device_is_due(6));
        CHECK_EQ(zone_config_device_needs_get(6), 0); /* it holds nothing back */
        zone_config_poll(3000);
        CHECK(!bridge_device_is_due(6)); /* told once */
        restart();
        is_a(6, "RU1234567896");
        if (reset) {
            is_new(6, "RU1234567896");
            CHECK(role_of(6, WALL6, &id) == 0x0303 && id == 71 && reads_zone(6));
        }
        restart();
        is_a(6, "RU1234567896");
        relayed = false;
    }
    /* It says no, and is moved to a zone of its own before it was told: it hears it there. */
    start_relay();
    wall_joins(3);
    shows();
    relayed = true;
    CHECK_EQ(zone_config_controls_set(6, true), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_water_max_set(6, 50), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controls_set(6, false), ZONE_CONFIG_OK);
    CHECK(controller_of(3) == 4);
    CHECK_EQ(zone_config_create("Hall", 6, &z), ZONE_CONFIG_OK);
    restart();
    is_a(6, "RU1234567896");
    CHECK(role_of(6, WALL6, &id) == (0x0900u | z) && id == 71);
    CHECK(reads_zone(6));
    relayed = false;
    /* What a server gave it was not seen, and beside a receiver it is taken to control nothing. */
    start_relay();
    wall_joins(3);
    CHECK(zone_config_controls_get(6, &is) == ZONE_CONFIG_OK && !is);
    zone_config_poll(1000);
    CHECK(!bridge_device_is_due(6)); /* a server may still run it */
    CHECK_EQ(zone_config_controls_set(6, false), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_interface_set(6, 71), ZONE_CONFIG_OK);
    zone_config_poll(2000);
    CHECK(bridge_device_is_due(6));
    CHECK_EQ(role_of(6, WALL6, &id), 0x0903u);
    CHECK(reads_zone(6));
    /* It was assumed, and a setting made of it, before it was seen to control the heating. */
    start_relay();
    wall_joins(3);
    CHECK_EQ(zone_config_interface_set(6, 71), ZONE_CONFIG_OK);
    shows();
    CHECK(zone_config_controls_get(6, &is) == ZONE_CONFIG_OK && !is);
    zone_config_poll(1000);
    CHECK(!bridge_device_is_due(6));
    CHECK_EQ(zone_config_controls_set(6, false), ZONE_CONFIG_OK);
    zone_config_poll(2000);
    CHECK(bridge_device_is_due(6));
    CHECK_EQ(role_of(6, WALL6, &id), 0x0903u);
    /* A server's documents have it heat another zone too, and its owner says no and then yes at
     * once: that zone has another by then, so it is told. */
    static const uint8_t heats[] = {0x0B, 4, 0x02, 3};
    start_relay();
    wall_joins(4);
    source_document(6, heats, sizeof heats);
    CHECK_EQ(zone_config_controls_set(6, true), ZONE_CONFIG_OK);
    zone_config_poll(1000);
    CHECK(!bridge_device_is_due(6));
    CHECK_EQ(zone_config_controls_set(6, false), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controller_set(3, 4), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controls_set(6, true), ZONE_CONFIG_OK);
    CHECK(controller_of(3) == 4 && controller_of(4) == 6 && bridge_device_is_due(6));
    /* Lost before anything was set: a server may still run it when it is back. */
    start_relay();
    wall_joins(3);
    leaves(6, false);
    wall_joins(3);
    zone_config_poll(1000);
    CHECK(!bridge_device_is_due(6));
    /* It was only assumed, so what it shows after that counts; or the owner says so, and it is told. */
    for (unsigned says = 0; says < 2u; says++) {
        start_relay();
        wall_joins(3);
        number(6, 0x03, "h/7/hvac/codes", 0x015D, 71);
        zone_config_poll(1000);
        leaves(6, false);
        wall_joins(3);
        if (says) {
            CHECK_EQ(zone_config_controls_set(6, false), ZONE_CONFIG_OK);
            zone_config_poll(2000);
            CHECK(bridge_device_is_due(6));
        } else {
            shows();
            CHECK(zone_config_controls_get(6, &is) == ZONE_CONFIG_OK && is);
        }
    }
    /* The receiver is removed: the thermostat does not take over, and is not told for that. */
    start_relay();
    wall_joins(0);
    zone_config_poll(1000);
    leaves(4, true);
    zone_config_poll(2000);
    CHECK(zone_config_controls_get(6, &is) == ZONE_CONFIG_OK && !is);
    CHECK(!bridge_device_is_due(6));
}

/* It measured its zone, and once another device does it reads 03, still with its interface. */
static void test_measures_no_more(void) {
    uint8_t  z  = 0;
    unsigned id = 0;
    for (unsigned moved = 0; moved < 2u; moved++) {
        start_relay();
        wall_joins(3);
        shows();
        relayed = true;
        CHECK_EQ(zone_config_measuring_set(3, 6), ZONE_CONFIG_OK);
        CHECK_EQ(zone_config_controls_set(6, false), ZONE_CONFIG_OK);
        zone_config_poll(1000);
        CHECK(role_of(6, WALL6, &id) == 0x0903 && id == 71 && reads_zone(6));
        CHECK_EQ(zone_config_name_set(3, "Den"), ZONE_CONFIG_OK);
        CHECK_EQ(zone_config_measuring_set(3, 6), ZONE_CONFIG_OK);
        CHECK_EQ(moved ? zone_config_device_set(6, 2) : zone_config_measuring_set(3, 2),
                 ZONE_CONFIG_OK);
        z = moved ? 2 : 3;
        CHECK(role_of(6, WALL6, &id) == (0x0300u | z) && id == 71);
        CHECK(reads_zone(6));
        restart();
        is_a(6, "RU1234567896");
        for (unsigned again = 0; again < 3u; again++) {
            is_new(6, "RU1234567896");
            CHECK(role_of(6, WALL6, &id) == (0x0300u | z) && id == 71 && reads_zone(6));
            restart();
            is_a(6, "RU1234567896");
        }
        CHECK_EQ(zone_config_measuring_set(z, 6), ZONE_CONFIG_OK);
        CHECK(role_of(6, WALL6, &id) == (0x0900u | z));
        CHECK_EQ(zone_config_measuring_set(z, (uint8_t)(z - 1u)), ZONE_CONFIG_OK);
        snapshot_poll(100000);
        zone_config_poll(100000);
        CHECK(role_of(6, WALL6, &id) == (0x0300u | z));
        /* The power goes before that is saved, and it has the document already. */
        uint8_t held[8];
        memcpy(held, etag, sizeof held);
        const uint64_t gone = port_gone;
        fresh();
        (void)snapshot_load();
        zone_config_boot();
        check_devices();
        port_gone = gone;
        is_a(6, "RU1234567896");
        CHECK(read_doc(6, WALL6, held) && doc_len == 0 && reads_zone(6));
        CHECK_EQ(zone_config_interface_set(6, 10), ZONE_CONFIG_OK);
        CHECK(role_of(6, WALL6, &id) == (0x0300u | z) && id == 10);
        relayed = false;
    }
    /* A server had it measure alone. A valve that comes back says that it measures the zone, or it
     * was not known who does and a sensor joins: nobody chose, and it reads so all the same. */
    for (unsigned joins = 0; joins < 2u; joins++) {
        struct msg m = {0};
        start_relay();
        wall_joins(3);
        tlv(&m, 0x0143, 0, 1);
        tlv(&m, 0x0140, 0, 1);
        tlv(&m, 0x015D, 71, 2);
        tlv(&m, 0x015C, 7, 4);
        tlv(&m, 0x015E, 0x0903, 2);
        request(&m, 0x03, "d/config", NULL, NULL, 0);
        down(6, &m);
        relayed = true;
        if (joins) {
            (void)zone_measuring_set(3, BRIDGE_DEVICE_NONE);
            CHECK_EQ(zone_config_device_set(1, 3), ZONE_CONFIG_OK);
            CHECK_EQ(zone_config_measuring_set(3, 1), ZONE_CONFIG_OK);
        } else {
            CHECK_EQ(zone_config_name_set(3, "Den"), ZONE_CONFIG_OK);
            CHECK_EQ(zone_config_measuring_set(3, 6), ZONE_CONFIG_OK);
            CHECK(role_of(6, WALL6, &id) == 0x0903);
            (void)zone_measuring_set(3, 2); /* as the exchange does by its report */
        }
        CHECK(role_of(6, WALL6, &id) == 0x0303 && id == 71);
        relayed = false;
    }
}

/* 200 drives nothing, whatever the role; and what the owner said of it stays. */
static void test_interface_that_drives_nothing(void) {
    struct msg                   m  = {0};
    struct bridge_system_missing miss;
    unsigned                     id = 0;
    bool                         is = true;
    start();
    LIVE(1, 2, 3, 6);
    is_a(6, "RU1234567896");
    tlv(&m, 0x0143, 0, 1);
    tlv(&m, 0x015D, 200, 2);
    tlv(&m, 0x015C, 7, 4);
    tlv(&m, 0x015E, 0x0303, 2);
    request(&m, 0x03, "d/config", NULL, NULL, 0);
    down(6, &m);
    CHECK(zone_config_controls_get(6, &is) == ZONE_CONFIG_OK && !is);
    start_relay();
    wall_joins(3);
    number(6, 0x03, "h/7/hvac/codes", 0x015D, 71);
    CHECK_EQ(zone_config_interface_set(6, 200), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_measuring_set(3, 2), ZONE_CONFIG_OK);
    zone_config_poll(1000);
    relayed = true;
    CHECK(role_of(6, WALL6, &id) == 0x0303 && id == 200);
    /* The bridge's own 03 asks for nothing of a controller, whatever the interface. */
    CHECK_EQ(zone_config_interface_set(6, 71), ZONE_CONFIG_OK);
    CHECK(role_of(6, WALL6, &id) == 0x0303 && id == 71);
    relayed = false;
    CHECK_EQ(zone_config_device_needs_get(6), 0);
    (void)bridge_system_missing_get(&miss);
    CHECK(!(miss.circuit >> 6 & 1u) && !(miss.interface >> 6 & 1u));
}

/* A server had the thermostat measure alone, and the owner says that it controls: its zone hears.
 */
static void test_measured_and_controls(void) {
    struct msg m = {0};
    start_relay();
    wall_joins(3);
    tlv(&m, 0x0143, 0, 1);
    tlv(&m, 0x015D, 200, 2);
    tlv(&m, 0x015C, 7, 4);
    tlv(&m, 0x015E, 0x0303, 2);
    request(&m, 0x03, "d/config", NULL, NULL, 0);
    down(6, &m);
    CHECK_EQ(zone_config_controls_set(6, true), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_interface_set(6, 71), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_water_max_set(6, 50), ZONE_CONFIG_OK);
    zone_config_poll(1000);
    CHECK(bridge_device_is_due(6) && bridge_device_is_due(2)); /* the valve in it too */
}

/* A home with a thermostat gets a receiver. */
static void test_receiver_joins(void) {
    bool    is = false;
    uint8_t z = 0;
    relayed = true;
    for (unsigned read = 0; read < 2u; read++) {
        start();
        LIVE(1, 2, 3, 4);
        is_new(4, "RU1234567894");
        CHECK(zone_config_create("Hall", 1, &z) == ZONE_CONFIG_OK);
        CHECK_EQ(controller_of(z), 4);
        if (read) {
            CHECK_EQ(zone_config_device_set(4, z), ZONE_CONFIG_OK);
            CHECK_EQ(zone_config_interface_set(4, 71), ZONE_CONFIG_OK);
            CHECK_EQ(zone_config_water_max_set(4, 50), ZONE_CONFIG_OK);
            CHECK_EQ(zone_config_hot_water_set(4), ZONE_CONFIG_OK);
            CHECK(read_doc(4, "d/RU1234567894/config", NULL));
        }
        zone_config_poll(1000);
        char p[32];
        snprintf(p, sizeof p, "h/%u/z/%u/config", home_number(), z);
        CHECK(read_doc(1, "d/VA1234567891/config", NULL) && read_doc(1, p, NULL));
        CHECK(!bridge_device_is_due(1));
        LIVE(1, 2, 3, 4, 5);
        is_new(5, "BP1234567895");
        zone_config_poll(2000);
        /* It takes over from one that never controlled anything; from any other not by itself. */
        CHECK(zone_config_controls_get(4, &is) == ZONE_CONFIG_OK && is == (read != 0));
        CHECK_EQ(controller_of(z), read ? 4 : 5);
        CHECK(bridge_device_is_due(1) == !read); /* the zone's document names the receiver */
    }
    /* The owner says that the receiver has it now. */
    uint8_t zone = 0;
    CHECK_EQ(zone_config_create("Den", 2, &zone), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controller_set(zone, 4), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controls_set(4, false), ZONE_CONFIG_OK);
    CHECK(controller_of(z) == 5 && controller_of(zone) == 5);
    zone_config_poll(3000);
    CHECK(bridge_device_is_due(4) && bridge_device_is_due(1) && bridge_device_is_due(2));
    unsigned id = 0;
    CHECK(role_of(4, "d/RU1234567894/config", &id) == (0x0300u | z) && id == 71);
    CHECK(memmem(doc, doc_len, "\x01\x5E\x02\x0D\x00", 5) == NULL);
    CHECK(reads_zone(4));
    /* The receiver switches the hot water once the owner says so. */
    CHECK_EQ(zone_config_hot_water_set(5), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_interface_set(5, 71), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_water_max_set(5, 50), ZONE_CONFIG_OK);
    CHECK_EQ(role_of(5, "d/BP1234567895/config", &id), 0x0D00u);
    /* Another thermostat, in a zone of its own, that had one more zone. */
    start_heated();
    relayed = true;
    LIVE(1, 2, 3, 4, 5);
    is_new(5, "RU1234567895");
    cloud_zone_write(5, 3, 0);
    CHECK_EQ(zone_config_interface_set(5, 71), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_water_max_set(5, 50), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controller_set(2, 5), ZONE_CONFIG_OK);
    CHECK(read_doc(5, "d/RU1234567895/config", NULL));
    CHECK_EQ(zone_config_controls_set(5, false), ZONE_CONFIG_OK);
    CHECK(controller_of(2) == 4);
    relayed = false;
}

/* It is said to control nothing, and lost before it reads so: it hears it once it is back. */
static void test_told_when_back(void) {
    start_heated();
    CHECK_EQ(zone_config_water_max_set(4, 50), ZONE_CONFIG_OK);
    CHECK(read_doc(4, "d/RU1234567894/config", NULL));
    CHECK_EQ(zone_config_controls_set(4, false), ZONE_CONFIG_OK);
    zone_config_poll(1000);
    leaves(4, false);
    zone_config_poll(2000);
    LIVE(1, 2, 3, 4);
    is_a(4, "RU1234567894");
    system_offset_set(4, 0);
    acts(4, "h/7654321/z/1/act", 1);
    zone_config_poll(3000);
    CHECK(bridge_device_is_due(4));
    unsigned id = 0;
    CHECK(role_of(4, "d/RU1234567894/config", &id) == 0x0901 && id == 71);
    /* Back, and it has not said yet which zone is its own: no setting is taken until then. */
    leaves(4, false);
    LIVE(1, 2, 3, 4);
    is_a(4, "RU1234567894");
    CHECK_EQ(bridge_device_get(4)->zone, 0);
    CHECK_EQ(zone_config_controls_set(4, true), ZONE_CONFIG_NEEDS_ZONE);
    CHECK_EQ(zone_config_controls_set(4, false), ZONE_CONFIG_NEEDS_ZONE);
}

/* More thermostats than are kept: only the zones of those beyond wait, and it is said why. */
static void test_too_many_thermostats(void) {
    char serial[13];
    start_receiver();
    port_gone = ~(uint64_t)0xFFFFFFFFu;
    for (uint8_t d = 6; d < 31u; d++) { /* with the receiver, one too many */
        snprintf(serial, sizeof serial, "RU12345678%02u", d);
        is_new(d, serial);
    }
    CHECK_EQ(zone_config_device_set(29, 2), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_set(30, 2), ZONE_CONFIG_FULL);
    cloud_zone_write(30, 3, 0);
    CHECK_EQ(zone_config_device_needs_get(2) & BRIDGE_DEVICE_NEEDS_PLACE, BRIDGE_DEVICE_NEEDS_PLACE);
    CHECK_EQ(zone_config_device_needs_get(29) & BRIDGE_DEVICE_NEEDS_PLACE, 0);
    /* The receiver is lost, and its place goes to the last: the others do not take over. */
    bool is = true;
    start_receiver();
    CHECK_EQ(zone_config_hot_water_set(BRIDGE_DEVICE_NONE), ZONE_CONFIG_OK);
    for (uint8_t zone = 2; zone < 4u; zone++) {
        CHECK_EQ(zone_config_controller_set(zone, BRIDGE_DEVICE_NONE), ZONE_CONFIG_OK);
    }
    port_gone = ~(uint64_t)0xFFFFFFFFu;
    for (uint8_t d = 6; d < 31u; d++) {
        snprintf(serial, sizeof serial, "RU12345678%02u", d);
        if (d == 30) {
            leaves(4, false);
        }
        is_new(d, serial);
        CHECK(zone_config_controls_get(6, &is) == ZONE_CONFIG_OK && !is);
    }
    uint8_t z = 0;
    CHECK_EQ(zone_config_create("Den", 30, &z), ZONE_CONFIG_OK); /* it has the place */
}

/* Wall thermostats that control the heating, from slot 20 on, each in a zone of its own. */
static void start_many(uint8_t n) {
    char    serial[16];
    uint8_t z;
    start();
    for (uint8_t d = 20; d < 20u + n; d++) {
        port_gone &= ~((uint64_t)1 << d);
        snprintf(serial, sizeof serial, "RU12345678%02u", d);
        is_new(d, serial);
        CHECK_EQ(zone_config_create("Own", d, &z), ZONE_CONFIG_OK);
        CHECK_EQ(zone_config_interface_set(d, 71), ZONE_CONFIG_OK);
    }
    CHECK_EQ(zone_config_hot_water_set(BRIDGE_DEVICE_NONE), ZONE_CONFIG_OK);
}
static bool lacks_circuit(uint8_t dev) {
    return zone_config_device_needs_get(dev) & BRIDGE_DEVICE_NEEDS_CIRCUIT;
}

/* Ten can control the heating. One more is told nothing, and no zone can call it. */
static void test_eleventh_controller(void) {
    char                     serial[16];
    static const char *const ELEVENTH = "d/RU1234567830/config";
    uint8_t                  z = 0;
    start_many(11);
    for (uint8_t d = 20; d < 30u; d++) {
        CHECK_EQ(zone_config_device_needs_get(d), 0);
    }
    CHECK_EQ(zone_config_device_needs_get(30), BRIDGE_DEVICE_NEEDS_CIRCUIT);
    CHECK(!get(30, ELEVENTH, NULL, 3) && !get(30, "h/7/z/11/config", NULL, 3));
    for (uint8_t d = 29; d >= 20u; d--) { /* each the number that it got with its zone */
        char path[32];
        snprintf(path, sizeof path, "h/7/z/%u/config", bridge_device_get(d)->zone);
        CHECK(read_doc(d, path, NULL) && names("s", d));
        const uint8_t *v;
        size_t         n;
        CHECK(tlv_find(doc, doc_len, 0x6060, &v, &n) && n == 1u && *v == d - 19u);
    }
    CHECK(lacks_circuit(30));
    CHECK_EQ(zone_config_create("Hall", 1, &z), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controller_set(z, 30), ZONE_CONFIG_CONTROLLERS_FULL);
    CHECK_EQ(zone_config_hot_water_set(30), ZONE_CONFIG_CONTROLLERS_FULL);
    /* A device in its zone waits too, and in any other not. */
    CHECK_EQ(zone_config_device_set(1, bridge_device_get(30)->zone), ZONE_CONFIG_OK);
    CHECK(lacks_circuit(1) && !get(1, "d/VA1234567891/config", NULL, 3));
    CHECK_EQ(zone_config_device_set(1, bridge_device_get(29)->zone), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_needs_get(1), 0);
    restart();
    is_new(30, "RU1234567830");
    CHECK(lacks_circuit(30) && !lacks_circuit(29));
    /* It only measures: it is told so, and cannot go back beside ten. */
    CHECK_EQ(zone_config_controls_set(30, false), ZONE_CONFIG_OK);
    CHECK(!lacks_circuit(30) && read_doc(30, ELEVENTH, NULL));
    CHECK_EQ(zone_config_controls_set(30, true), ZONE_CONFIG_CONTROLLERS_FULL);
    /* Nor does one that was lost give up its number, but one that is removed, or controls no more. */
    leaves(20, false);
    CHECK_EQ(zone_config_controls_set(30, true), ZONE_CONFIG_CONTROLLERS_FULL);
    CHECK_EQ(zone_config_controls_set(21, false), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controls_set(30, true), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controls_set(21, true), ZONE_CONFIG_CONTROLLERS_FULL);
    CHECK(!lacks_circuit(30) && read_doc(30, "h/7/z/11/config", NULL));
    /* A receiver as the eleventh, which is in no zone. */
    start_many(10);
    LIVE(1, 2, 3, 4, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29);
    is_new(4, "BP1234567894");
    CHECK_EQ(zone_config_interface_set(4, 71), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_needs_get(4), BRIDGE_DEVICE_NEEDS_CIRCUIT);
    CHECK(!get(4, "d/BP1234567894/config", NULL, 3) && !lacks_circuit(29));
    leaves(20, true);
    CHECK_EQ(zone_config_device_needs_get(4), 0);
    CHECK(read_doc(4, "d/BP1234567894/config", NULL));
    /* Nor can it take a zone that another heats, by moving there. One that calls none it can. */
    start_many(11);
    CHECK_EQ(zone_config_create("Hall", 1, &z), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controller_set(z, 20), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_set(30, z), ZONE_CONFIG_CONTROLLERS_FULL);
    CHECK(controller_of(z) == 20 && bridge_device_get(30)->zone != z);
    CHECK_EQ(zone_config_device_needs_get(1), 0);
    CHECK_EQ(zone_config_controller_set(z, BRIDGE_DEVICE_NONE), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_set(30, z), ZONE_CONFIG_OK);
    /* One that got a free number keeps it, though a newcomer has a place before its own. */
    for (unsigned way = 0; way < 4u; way++) {
        start_many(11);
        CHECK_EQ(zone_config_create("Hall", 1, &z), ZONE_CONFIG_OK);
        CHECK_EQ(zone_config_controller_set(z, 20), ZONE_CONFIG_OK);
        if (way == 3u) {
            CHECK_EQ(zone_config_controls_set(30, false), ZONE_CONFIG_OK);
        }
        leaves(25, true);
        CHECK_EQ(way == 0   ? zone_config_controller_set(z, 30)
                 : way == 1 ? zone_config_device_set(30, z)
                 : way == 2 ? zone_config_hot_water_set(30)
                            : zone_config_controls_set(30, true),
                 ZONE_CONFIG_OK);
        port_gone &= ~((uint64_t)1 << 40);
        is_new(40, "RU1234567840");
        zone_config_poll(5000);
        CHECK(!lacks_circuit(30) && !lacks_circuit(1) && lacks_circuit(40));
    }
    /* Of a new controller that is one too many the owner is not asked. */
    start_many(11);
    CHECK_EQ(zone_config_create("Hall", 1, &z), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controller_set(z, 25), ZONE_CONFIG_OK);
    leaves(25, true);
    CHECK_EQ(zone_config_hot_water_set(30), ZONE_CONFIG_OK); /* the number that was free */
    zone_config_poll(6000);
    LIVE(1, 2, 3, 4, 20, 21, 22, 23, 24, 26, 27, 28, 29, 30);
    is_new(4, "BP1234567894");
    CHECK_EQ(zone_config_interface_set(4, 71), ZONE_CONFIG_OK);
    zone_config_poll(7000);
    uint8_t dev;
    CHECK(lacks_circuit(4) && controller_of(z) == BRIDGE_DEVICE_NONE);
    CHECK_EQ(zone_config_question_get(&dev), 0);
    leaves(20, true); /* and once it can be one, it is */
    CHECK(zone_config_question_get(&dev) != 0 && dev == 4);
    /* Eleven of a server's, numbers 11 to 1: the owner sets a zone to the first before any number
     * was seen, and each keeps its own. */
    start();
    for (uint8_t d = 20; d < 31u; d++) {
        port_gone &= ~((uint64_t)1 << d);
        snprintf(serial, sizeof serial, "RU12345678%02u", d);
        is_a(d, serial);
        number(d, 0x03, "h/7/hvac/codes", 0x015D, 71);
    }
    for (uint8_t d = 30; d >= 20u; d--) {
        CHECK_EQ(zone_config_create("Own", d, &z), ZONE_CONFIG_OK);
    }
    CHECK_EQ(zone_config_create("Hall", 1, &z), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controller_set(z, 20), ZONE_CONFIG_OK);
    for (uint8_t d = 20; d < 31u; d++) {
        system_circuit_read(d, (uint8_t)(31u - d), (const uint8_t *)"\x20\x40\x02\x12\xC0", 5, false);
    }
    for (uint8_t d = 20; d < 31u; d++) {
        CHECK(!lacks_circuit(d));
    }
    /* Ten that are only assumed to control. Two are lost, and a receiver joins: all are free. */
    start();
    for (uint8_t d = 20; d < 30u; d++) {
        port_gone &= ~((uint64_t)1 << d);
        snprintf(serial, sizeof serial, "RU12345678%02u", d);
        is_new(d, serial);
        CHECK_EQ(zone_config_create("Own", d, &z), ZONE_CONFIG_OK);
    }
    leaves(20, false);
    leaves(21, false);
    LIVE(1, 2, 3, 4, 22, 23, 24, 25, 26, 27, 28, 29);
    is_new(4, "BP1234567894");
    CHECK_EQ(zone_config_interface_set(4, 71), ZONE_CONFIG_OK);
    for (uint8_t d = 22; d < 30u; d++) {
        CHECK_EQ(zone_config_controls_set(d, true), ZONE_CONFIG_OK);
    }
    port_gone &= ~((uint64_t)1 << 40);
    is_new(40, "RU1234567840");
    CHECK_EQ(zone_config_create("Own", 40, &z), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controls_set(40, true), ZONE_CONFIG_OK);
    /* 12 of them, and two are removed: those that waited get their numbers. */
    start_many(12);
    CHECK(lacks_circuit(30) && lacks_circuit(31));
    leaves(25, true);
    CHECK(!lacks_circuit(30) && lacks_circuit(31));
    leaves(20, true);
    CHECK(!lacks_circuit(30) && !lacks_circuit(31) && read_doc(31, "h/7/z/12/config", NULL));
}

static void   cut(void);
static size_t saved_len(uint8_t key) {
    return kvs.e[kvs_find(BRIDGE_KVS_DOMAIN_FRAMEWORK, key)].len;
}

/* A home with up to 8 thermostats and receivers has the records that an older image reads, and one
 * with more is kept whole. */
static void test_records_of_many(void) {
    uint8_t dev, controller[16];
    start_many(8);
    for (uint8_t d = 20; d < 28u; d++) {
        number(d, 0x03, "h/7/hvac/codes", 0x015D, 71);
    }
    snapshot_poll(100000);
    zone_config_poll(100000);
    CHECK_EQ(saved_len(ZONE_CONFIG_CONTROLLERS_KEY), 121);
    CHECK_EQ(saved_len(SNAPSHOT_KEY_SYSTEM), 528);
    CHECK_EQ(kvs.e[kvs_find(BRIDGE_KVS_DOMAIN_FRAMEWORK, SNAPSHOT_KEY_SYSTEM)].b[0], 5);
    char serial[16];
    start_many(10);
    CHECK_EQ(zone_config_name_set(10, "1234567890123456789012345678901234567890"), ZONE_CONFIG_OK);
    for (uint8_t d = 40; d < 55u; d++) { /* with the ten, 25: receivers, that no zone calls */
        port_gone &= ~((uint64_t)1 << d);
        snprintf(serial, sizeof serial, "BP12345678%02u", d);
        is_new(d, serial);
        number(d, 0x03, "h/7/hvac/codes", 0x015D, 100u + d);
    }
    uint8_t z = 0;
    CHECK_EQ(zone_config_create("Hall", 1, &z), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controller_set(z, 29), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_hot_water_set(29), ZONE_CONFIG_OK);
    system_circuit_read(29, 10, (const uint8_t *)"\x20\x40\x02\x12\xC0", 5, false);
    for (uint8_t i = 1; i <= z; i++) {
        CHECK_EQ(zone_config_controller_get(i, &controller[i]), ZONE_CONFIG_OK);
    }
    restart();
    CHECK_EQ(saved_len(ZONE_CONFIG_CONTROLLERS_KEY), ZONE_CONFIG_CONTROLLERS_LEN);
    CHECK_EQ(saved_len(SNAPSHOT_KEY_SYSTEM), SYSTEM_SAVE_LEN_6);
    for (uint8_t i = 1; i <= z; i++) {
        CHECK(zone_config_controller_get(i, &dev) == ZONE_CONFIG_OK && dev == controller[i]);
    }
    CHECK(zone_config_hot_water_get(&dev) && dev == 29);
    CHECK_EQ(strlen(bridge_zone_get(10)->name), 40);
    for (uint8_t d = 40; d < 55u; d++) {
        uint16_t id = 0;
        CHECK(bridge_device_interface_get(d, &id) && id == 100u + d);
    }
    const uint8_t *body;
    size_t         n;
    CHECK(bridge_device_circuit_get(29, &body, &n) == 10 && n == 5 && body[3] == 0x12);
    /* The place of the zones' record is above what an older image takes for a name's length. */
    const int      e  = kvs_find(BRIDGE_KVS_DOMAIN_FRAMEWORK, ZONE_CONFIG_KEY);
    const uint8_t *at = kvs.e[e].b + ZONE_CONFIG_SAVE_HEAD;
    for (uint8_t i = 1; i <= z; i++, at += ZONE_CONFIG_SAVE_ZONE + (at[3] & 0x3Fu)) {
        CHECK_EQ(at[3] >= BRIDGE_ZONE_NAME_MAX, controller[i] >= 28u);
    }
    /* Damaged ones are refused whole. */
    static const struct {
        uint8_t key;
        size_t  at, cut; /* cut: bytes that are missing */
        uint8_t v;
    } bad[] = {{ZONE_CONFIG_CONTROLLERS_KEY, 0, 1, 0},
               {ZONE_CONFIG_CONTROLLERS_KEY, 0, 18u * 15u, 0},
               /* The last zone's flags: none, and still a part of a place. */
               {ZONE_CONFIG_KEY, ZONE_CONFIG_SAVE_HEAD + 9u * 7u + 44u + 2u, 0, 4},
               {SNAPSHOT_KEY_SYSTEM, 0, 1, 0},
               {SNAPSHOT_KEY_SYSTEM, SYSTEM_SAVE_HEAD, 0, BRIDGE_DEVICES_MAX},
               {SNAPSHOT_KEY_SYSTEM, SYSTEM_SAVE_HEAD + 25u * 7u, 0, 63}, /* it has no place */
               {SNAPSHOT_KEY_SYSTEM, SYSTEM_SAVE_HEAD + 25u * 7u + 17u, 0, SYSTEM_CIRCUIT_MAX + 1u}};
    static __typeof__(kvs.e[0]) kept;
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        __typeof__(kept) *k = &kvs.e[kvs_find(BRIDGE_KVS_DOMAIN_FRAMEWORK, bad[i].key)];
        kept                = *k;
        k->len -= bad[i].cut;
        k->b[bad[i].at] = bad[i].cut != 0 ? k->b[bad[i].at] : bad[i].v;
        cut();
        uint16_t id;
        if (bad[i].key == SNAPSHOT_KEY_SYSTEM) {
            CHECK(!bridge_device_interface_get(40, &id));
        } else {
            CHECK(strlen(bridge_zone_get(10) != NULL ? bridge_zone_get(10)->name : "") != 40);
        }
        *k = kept;
    }
    cut();
    CHECK_EQ(strlen(bridge_zone_get(10)->name), 40);
}

/* What the bridge knows of zones and circuits is kept of ten. One that only measures makes room. */
static void test_heats_of_many(void) {
    const uint8_t rec[] = {0x01, 0x43, 1, 0, 0x01, 0x5D, 2, 0, 71, 0x01, 0x5E, 2, 0x02, 9};
    uint32_t      zones;
    start_many(11);
    for (uint8_t d = 20; d < 31u; d++) {
        system_document_read(d, rec, sizeof rec);
        CHECK_EQ(system_heats_zone(d, 9), d != 30);
        CHECK_EQ(bridge_device_zones_heated_get(d, &zones), d != 30);
    }
    system_measures_only_set(24, true);
    system_document_read(30, rec, sizeof rec);
    CHECK(system_heats_zone(30, 9) && !system_heats_zone(24, 9));
    CHECK(bridge_device_zones_heated_get(30, &zones) && !bridge_device_zones_heated_get(24, &zones));
}

/* Many thermostats and receivers that come and go at random: no two have the same circuit, none has
 * one above ten, who has none is told nothing, and a restart changes nothing. */
static void test_many_at_random(void) {
    uint32_t r = 12345;
    for (unsigned run = 0; run < 12u; run++) {
        start();
        for (unsigned step = 0; step < 60u; step++) {
            r               = r * 1103515245u + 12345u;
            const uint8_t d = (uint8_t)(20u + (r >> 16) % 30u);
            uint8_t       z;
            char          serial[16];
            if (port_gone >> d & 1u) {
                snprintf(serial, sizeof serial, "%s12345678%02u", d % 4u ? "RU" : "BP", d);
                port_gone &= ~((uint64_t)1 << d);
                is_new(d, serial);
                (void)zone_config_create("Own", d, &z);
                (void)zone_config_interface_set(d, 71);
            } else if ((r >> 24) % 3u == 0) {
                leaves(d, (r >> 24) & 1u);
            } else {
                (void)zone_config_controls_set(d, (r >> 24) & 1u);
            }
            zone_config_poll(step * 1000u);
            if (step % 8u != 7u) {
                continue;
            }
            uint64_t had = 0;
            for (unsigned pass = 0; pass < 2u; pass++) {
                uint32_t taken = 0;
                uint64_t lacks = 0;
                for (uint8_t i = 20; i < 50u; i++) {
                    bool           is = false;
                    const uint8_t *v;
                    size_t         n;
                    char           path[32];
                    if (port_gone >> i & 1u) {
                        continue;
                    }
                    if (lacks_circuit(i)) {
                        lacks |= (uint64_t)1 << i;
                        snprintf(path, sizeof path, "d/RU12345678%02u/config", i);
                        CHECK(!get(i, path, NULL, 3));
                    } else if (bridge_device_get(i)->zone != 0
                               && zone_config_controls_get(i, &is) == ZONE_CONFIG_OK && is
                               && zone_config_device_needs_get(i) == 0) {
                        snprintf(path, sizeof path, "h/7/z/%u/config", bridge_device_get(i)->zone);
                        CHECK(read_doc(i, path, NULL) && tlv_find(doc, doc_len, 0x6060, &v, &n));
                        CHECK(*v >= 1u && *v <= 10u && !(taken >> *v & 1u));
                        taken |= 1u << *v;
                    }
                }
                CHECK(pass == 0 || lacks == had);
                had = lacks;
                if (pass == 0) {
                    restart();
                }
            }
        }
    }
}

#define HOT_NAME_AT 0xFFFFu /* the last entry's length, before the 4 letters of its name */
static void test_records(void) {
    static const struct {
        uint8_t  key;
        unsigned at;
        uint8_t  v;
    } bad[] = {{ZONE_CONFIG_KEY, 0, 6},
               {ZONE_CONFIG_KEY, 17, 12},                      /* the hot water's */
               {ZONE_CONFIG_KEY, 17, 9},                       /* a place with none */
               {ZONE_CONFIG_KEY, ZONE_CONFIG_SAVE_HEAD, 0xFF}, /* a zone's number */
               {ZONE_CONFIG_KEY, HOT_NAME_AT, 0},              /* the hot water's name's length */
               {ZONE_CONFIG_KEY, HOT_NAME_AT, 5},
               {ZONE_CONFIG_KEY, ZONE_CONFIG_SAVE_HEAD + 2u, 0x78}, /* a place with none */
               {ZONE_CONFIG_CONTROLLERS_KEY, 0, 6},
               {ZONE_CONFIG_CONTROLLERS_KEY, 11, 101}, /* the water's temperature */
               {ZONE_CONFIG_CONTROLLERS_KEY, 15, 9},
               {ZONE_CONFIG_CONTROLLERS_KEY, 15, BRIDGE_KIND_VALVE},
               {ZONE_CONFIG_CONTROLLERS_KEY, 14, BRIDGE_DEVICES_MAX}};
    for (size_t i = 0; i <= sizeof bad / sizeof bad[0]; i++) {
        uint8_t c = 0;
        start_two();
        CHECK_EQ(zone_config_name_set(2, "Den"), ZONE_CONFIG_OK);
        CHECK_EQ(zone_config_water_max_set(4, 50), ZONE_CONFIG_OK);
        CHECK_EQ(zone_config_water_max_set(5, 40), ZONE_CONFIG_OK);
        CHECK_EQ(zone_config_hot_water_name_set("Tank"), ZONE_CONFIG_OK);
        snapshot_poll(100000);
        zone_config_poll(100000);
        if (i < sizeof bad / sizeof bad[0]) {
            const int e = kvs_find(BRIDGE_KVS_DOMAIN_FRAMEWORK, bad[i].key);
            kvs.e[e].b[bad[i].at == HOT_NAME_AT ? kvs.e[e].len - 5u : bad[i].at] = bad[i].v;
        }
        fresh();
        (void)snapshot_load();
        zone_config_boot();
        check_devices();
        LIVE(1, 2, 3, 4, 5, 6);
        const bool good = i == sizeof bad / sizeof bad[0];
        CHECK_EQ(strcmp(bridge_zone_get(2)->name, "Den") == 0, good);
        CHECK_EQ(strcmp(zone_config_hot_water_name_get(), "Tank") == 0, good);
        CHECK(zone_config_water_max_get(4, &c) && (c == 50) == good);
        CHECK(zone_config_water_max_get(5, &c) && (c == 40) == good);
    }
}

/* A zone goes with the last device that its owner removes. One whose last device is lost stays,
 * until its owner deletes it. Who heated it hears of it, also when it was away. */
static void test_zone_goes(void) {
    for (unsigned way = 0; way < 4u; way++) {
        const bool by_owner = way != 1u, away = way == 2u;
        start_relay();
        if (way == 3u) { /* not the last */
            CHECK_EQ(zone_config_device_set(3, 2), ZONE_CONFIG_OK);
            CHECK(read_doc(3, "d/SU1234567893/config", NULL));
        }
        CHECK_EQ(controller_of(2), 4);
        zone_config_poll(1000);
        if (away) {
            leaves(4, false);
        }
        leaves(1, by_owner);
        zone_config_poll(2000);
        CHECK_EQ(bridge_zone_get(2) == NULL, by_owner && way != 3u);
        CHECK(bridge_zone_get(3) != NULL);
        restart();
        CHECK_EQ(bridge_zone_get(2) == NULL, by_owner && way != 3u);
        if (away) {
            LIVE(2, 3, 4, 5);
            is_a(4, "BP1234567894");
            zone_config_poll(200000);
        }
        CHECK(bridge_device_is_due(4) || !by_owner);
        CHECK_EQ(zone_config_delete(2), by_owner && way != 3u ? ZONE_CONFIG_NO_ZONE
                                        : way == 3u           ? ZONE_CONFIG_HAS_DEVICES
                                                              : ZONE_CONFIG_OK);
    }
    /* A device is moved out before the removal is seen to: the zone has another by then. */
    start_relay();
    zone_config_poll(1000);
    leaves(1, true);
    CHECK_EQ(zone_config_device_set(3, 2), ZONE_CONFIG_OK);
    zone_config_poll(2000);
    CHECK(bridge_zone_get(2) != NULL && bridge_device_get(3)->zone == 2);
}

/* A device is put in a zone before its settings. What is known of it can be read. */
static void test_needs_zone(void) {
    uint8_t  c = 0, z = 0;
    uint16_t id = 0;
    bool     is = false;
    start_relay();
    wall_joins(0);
    zone_config_poll(1000);
    CHECK_EQ(zone_config_controls_set(6, true), ZONE_CONFIG_NEEDS_ZONE);
    CHECK_EQ(zone_config_controls_set(6, false), ZONE_CONFIG_NEEDS_ZONE);
    CHECK_EQ(zone_config_interface_set(6, 71), ZONE_CONFIG_NEEDS_ZONE);
    CHECK_EQ(zone_config_water_max_set(6, 50), ZONE_CONFIG_NEEDS_ZONE);
    CHECK_EQ(zone_config_hot_water_set(6), ZONE_CONFIG_NEEDS_ZONE);
    CHECK_EQ(zone_config_controller_set(2, 6), ZONE_CONFIG_NEEDS_ZONE);
    CHECK_EQ(zone_config_offset_set(3, 10), ZONE_CONFIG_NEEDS_ZONE);
    CHECK_EQ(zone_config_controls_get(6, &is), ZONE_CONFIG_OK);
    CHECK(!zone_config_interface_get(6, &id) && !zone_config_water_max_get(6, &c));
    CHECK_EQ(controller_of(2), 4);
    /* A receiver is in none. */
    CHECK_EQ(zone_config_water_max_set(4, 50), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_create("Hall", 4, &z), ZONE_CONFIG_NOT_FOR_ZONE);
    CHECK_EQ(zone_config_create("Hall", 6, &z), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controls_set(6, true), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_interface_set(6, 71), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_water_max_set(6, 50), ZONE_CONFIG_OK);
    CHECK(controller_of(z) == 6 && controller_of(2) == 4);
}

/* Seven devices in a zone, and one wall thermostat or sensor. What a server had stays. */
static void test_zone_limits(void) {
    char    serial[16];
    uint8_t z = 0;
    start();
    CHECK_EQ(zone_config_create("Hall", 3, &z), ZONE_CONFIG_OK);
    for (uint8_t d = 10; d < 17u; d++) {
        port_gone &= ~((uint64_t)1 << d);
        snprintf(serial, sizeof serial, "VA12345678%02u", d);
        is_new(d, serial);
        CHECK_EQ(zone_config_device_set(d, z), d < 16u ? ZONE_CONFIG_OK : ZONE_CONFIG_FULL);
    }
    CHECK_EQ(bridge_device_get(16)->zone, 0);
    start_relay();
    wall_joins(0);
    CHECK_EQ(zone_config_device_set(3, 2), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_set(5, 2), ZONE_CONFIG_HAS_THERMOSTAT);
    CHECK_EQ(zone_config_device_set(6, 2), ZONE_CONFIG_HAS_THERMOSTAT);
    CHECK_EQ(zone_config_device_set(6, 3), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_set(3, 3), ZONE_CONFIG_HAS_THERMOSTAT);
    CHECK_EQ(zone_config_device_set(3, 2), ZONE_CONFIG_OK); /* where it is */
    /* A server's. */
    start_relay();
    wall_joins(2);
    cloud_zone_write(3, 2, 0);
    cloud_zone_write(5, 2, 0);
    for (uint8_t d = 10; d < 16u; d++) {
        port_gone &= ~((uint64_t)1 << d);
        snprintf(serial, sizeof serial, "VA12345678%02u", d);
        is_a(d, serial);
        cloud_zone_write(d, 2, 0);
    }
    zone_config_poll(1000);
    CHECK_EQ(zone_config_device_set(2, 2), ZONE_CONFIG_FULL);
    CHECK_EQ(zone_config_measuring_set(2, 6), ZONE_CONFIG_OK);
    restart();
    unsigned n = 0;
    for (uint8_t d = 0; d < BRIDGE_DEVICES_MAX; d++) {
        n += bridge_device_get(d)->zone == 2;
    }
    CHECK_EQ(n, 10);
}

/* Its records, one for each zone and one for the hot water. */
static unsigned records(uint16_t want[4]) {
    unsigned n = 0;
    for (size_t i = 0; i + 5u <= doc_len; i += 3u + doc[i + 2u]) {
        if (doc[i] == 0x01 && doc[i + 1u] == 0x5E && n < 4u) {
            want[n++] = (uint16_t)(doc[i + 3u] << 8 | doc[i + 4u]);
        }
    }
    return n;
}

/* The highest water temperature can be left out, unless a server may have set one. */
static void test_water_none(void) {
    uint8_t c = 1, tag[8];
    /* A server's 48, and the owner wants none. */
    start_heated();
    CHECK_EQ(zone_config_water_max_set(4, 1), ZONE_CONFIG_INVALID);
    CHECK_EQ(zone_config_water_max_set(4, BRIDGE_WATER_MAX_NONE), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_due_get(), 0x10u);
    CHECK(zone_config_water_max_get(4, &c) && c == BRIDGE_WATER_MAX_NONE);
    CHECK(read_doc(4, "d/RU1234567894/config", NULL));
    memcpy(tag, etag, 8);
    CHECK(read_doc(4, "h/7654321/c/1/config", NULL) && doc_len == 0);
    /* It stands: over a restart, and whatever a server's document says. */
    struct msg m = {0};
    tlv(&m, 0x2040, 3500, 2);
    device_document(4, "h/7654321/c/1/config", &m);
    zone_config_poll(1000);
    restart();
    LIVE(1, 2, 3, 4, 5);
    CHECK(zone_config_water_max_get(4, &c) && c == BRIDGE_WATER_MAX_NONE);
    CHECK(read_doc(4, "d/RU1234567894/config", NULL) && memcmp(tag, etag, 8) == 0);
    CHECK_EQ(zone_config_water_max_set(4, 40), ZONE_CONFIG_OK);
    CHECK(read_doc(4, "d/RU1234567894/config", NULL) && memcmp(tag, etag, 8) != 0);
    CHECK(read_doc(4, "h/7654321/c/1/config", NULL) && doc_len == 5u
          && memcmp(doc, "\x20\x40\x02\x0F\xA0", 5) == 0);
    /* One with a server's set-up whose limit was not seen: the owner says, and it reads nothing. */
    start_receiver();
    CHECK(!zone_config_water_max_get(4, &c) && c == BRIDGE_WATER_MAX_NONE);
    CHECK(!get(4, "h/7/c/1/config", NULL, 3));
    number(4, 0x03, "h/7/hvac/codes", 0x015D, 71);
    CHECK(!get(4, "h/7/c/1/config", NULL, 3));
    CHECK_EQ(zone_config_device_needs_get(4), BRIDGE_DEVICE_NEEDS_WATER_MAX);
    CHECK_EQ(zone_config_water_max_set(4, BRIDGE_WATER_MAX_NONE), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_needs_get(4), 0);
    CHECK(get(4, "h/7/c/1/config", NULL, 3) && ans.code == 0x45 && ans.payload_len == 0);
    /* One that only switches is told no temperature, so nothing is asked. */
    start_receiver();
    number(4, 0x03, "h/7/hvac/codes", 0x015D, 6);
    CHECK_EQ(zone_config_device_needs_get(4), 0);
    CHECK(zone_config_water_max_get(4, &c) && c == BRIDGE_WATER_MAX_NONE);
    /* A server had something else for its circuit, but no limit. That is kept while it is lost. */
    start_receiver();
    number(4, 0x03, "h/7/hvac/codes", 0x015D, 71);
    struct msg o = {0};
    tlv(&o, 0x2041, 7, 1);
    device_document(4, "h/7/c/1/config", &o);
    CHECK(zone_config_water_max_get(4, &c) && c == BRIDGE_WATER_MAX_NONE);
    zone_config_poll(1000);
    leaves(4, false);
    LIVE(1, 2, 3, 4);
    is_a(4, "BP1234567894");
    zone_config_poll(2000);
    CHECK(zone_config_water_max_get(4, &c) && c == BRIDGE_WATER_MAX_NONE);
}

/* No limit goes without the owner's word. */
static void test_water_stays(void) {
    uint8_t    c = 0;
    struct msg m = {0};
    /* It asks for a circuit of another number, and what was seen of the one before is gone. */
    for (unsigned set = 0; set < 2u; set++) {
        start_heated();
        CHECK(zone_config_water_max_get(4, &c) && c == 48);
        if (set) {
            CHECK_EQ(zone_config_water_max_set(4, 48), ZONE_CONFIG_OK);
        }
        zone_config_poll(1000);
        number(4, 0x03, "h/7654321/c/2/act", 0x40A0, 0);
        zone_config_poll(2000);
        CHECK(zone_config_water_max_get(4, &c) && c == 48);
        restart();
        CHECK(zone_config_water_max_get(4, &c) && c == 48);
    }
    /* A relay's number by mistake, then the right one: it is asked again. */
    start_receiver();
    CHECK_EQ(zone_config_interface_set(4, 6), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_needs_get(4), 0);
    CHECK(read_doc(4, "d/BP1234567894/config", NULL));
    CHECK_EQ(zone_config_interface_set(4, 71), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_needs_get(4), BRIDGE_DEVICE_NEEDS_WATER_MAX);
    CHECK(!get(4, "h/7/c/1/config", NULL, 3));
    /* Nor does a reset answer it: the limit is there for the floor. */
    start_receiver();
    number(4, 0x03, "h/7/hvac/codes", 0x015D, 71);
    CHECK_EQ(zone_config_device_needs_get(4), BRIDGE_DEVICE_NEEDS_WATER_MAX);
    system_blank_set(4);
    CHECK_EQ(zone_config_device_needs_get(4), BRIDGE_DEVICE_NEEDS_WATER_MAX);
    /* What the owner says stands for another interface too. */
    CHECK_EQ(zone_config_water_max_set(4, BRIDGE_WATER_MAX_NONE), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_interface_set(4, 6), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_interface_set(4, 71), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_needs_get(4), 0);
    /* Said while it is on a relay, which needs none: it is kept over a restart. */
    start_receiver();
    CHECK_EQ(zone_config_interface_set(4, 6), ZONE_CONFIG_OK);
    zone_config_poll(1000);
    restart();
    CHECK_EQ(zone_config_water_max_set(4, BRIDGE_WATER_MAX_NONE), ZONE_CONFIG_OK);
    zone_config_poll(1000);
    restart();
    CHECK_EQ(zone_config_interface_set(4, 71), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_needs_get(4), 0);
    /* With a limit its circuit's document is answered whatever else is missing. */
    start_receiver();
    CHECK_EQ(zone_config_water_max_set(4, 50), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_needs_get(4), BRIDGE_DEVICE_NEEDS_INTERFACE);
    CHECK(get(4, "h/7/c/1/config", NULL, 3) && ans.payload_len == 5u);
    /* Without one it waits for the interface. */
    CHECK_EQ(zone_config_water_max_set(4, BRIDGE_WATER_MAX_NONE), ZONE_CONFIG_OK);
    CHECK(!get(4, "h/7/c/1/config", NULL, 3));
    tlv(&m, 0x2040, 3500, 2);
    start_receiver();
    device_document(4, "h/7/c/1/config", &m);
    system_blank_set(4); /* reset before the bridge looked: what was seen counts */
    CHECK(zone_config_water_max_get(4, &c) && c == 35);
}

/* The bathroom's sensor is in its zone and the hot water is controlled from it. */
static void test_hot_water_from_zone(void) {
    uint16_t r[4];
    uint8_t  tag[8], dev = 0;
    start_heated();
    LIVE(1, 2, 3, 4, 5);
    is_new(5, "BP1234567895");
    CHECK_EQ(zone_config_device_set(3, 2), ZONE_CONFIG_OK);
    CHECK(read_doc(3, "d/SU1234567893/config", NULL));
    CHECK(records(r) == 1 && (r[0] & 0xFFu) == 2);
    CHECK(!get(3, "h/7654321/z/0/config", NULL, 3));
    CHECK(read_doc(3, "h/7654321/z/2/config", NULL));
    CHECK(!bridge_device_is_due(3));
    zone_config_poll(1000);
    CHECK_EQ(zone_config_hot_water_control_set(3), ZONE_CONFIG_OK);
    zone_config_poll(2000);
    CHECK(bridge_device_is_due(3) && bridge_device_is_due(4));
    CHECK(read_doc(3, "d/SU1234567893/config", NULL));
    CHECK(records(r) == 2 && r[0] == 0x0500 && (r[1] & 0xFFu) == 2);
    /* Its zone's counts, not the hot water's. */
    CHECK(read_doc(3, "h/7654321/z/0/config", NULL) && bridge_device_is_due(3));
    CHECK(read_doc(3, "h/7654321/z/2/config", NULL) && !bridge_device_is_due(3));
    CHECK(!get(1, "h/7654321/z/0/config", NULL, 3)); /* another of the zone */
    /* The same document as the thermostat that switches it has. */
    CHECK(read_doc(3, "h/7654321/z/0/config", NULL));
    uint8_t      same[sizeof doc];
    const size_t n = doc_len;
    memcpy(same, doc, n);
    CHECK(read_doc(4, "d/RU1234567894/config", NULL) && read_doc(4, "h/7654321/z/0/config", NULL));
    CHECK(doc_len == n && memcmp(same, doc, n) == 0);
    /* Another device switches it: it is to read the new document, which its own leads it to. */
    CHECK(read_doc(3, "d/SU1234567893/config", NULL));
    memcpy(tag, etag, sizeof tag);
    CHECK(get(3, "d/SU1234567893/config", tag, 3) && ans.code == 0x43);
    zone_config_poll(3000);
    CHECK_EQ(zone_config_hot_water_set(5), ZONE_CONFIG_OK);
    zone_config_poll(4000);
    CHECK(zone_config_hot_water_control_get() == 3 && bridge_device_is_due(3));
    CHECK(get(3, "d/SU1234567893/config", tag, 3) && ans.code == 0x45);
    CHECK(read_doc(3, "h/7654321/z/0/config", NULL) && (doc_len != n || memcmp(same, doc, n) != 0));
    CHECK(read_doc(3, "d/SU1234567893/config", NULL) && read_doc(3, "h/7654321/z/2/config", NULL));
    /* It can be moved, and controls it still. */
    CHECK_EQ(zone_config_device_set(3, 2), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_create("Bathroom", 3, &dev), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controller_set(dev, 4), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_hot_water_control_get(), 3);
    CHECK(read_doc(3, "d/SU1234567893/config", NULL));
    CHECK(records(r) == 2 && r[0] == 0x0500 && (r[1] & 0xFFu) == dev);
    zone_config_poll(5000);
    /* No hot water any more, then no control: it hears of the first. */
    char p[32];
    snprintf(p, sizeof p, "h/7654321/z/%u/config", dev);
    CHECK(read_doc(3, p, NULL) && !bridge_device_is_due(3));
    CHECK_EQ(zone_config_hot_water_set(BRIDGE_DEVICE_NONE), ZONE_CONFIG_OK);
    zone_config_poll(6000);
    CHECK(bridge_device_is_due(3));
    CHECK(read_doc(3, "d/SU1234567893/config", NULL) && records(r) == 1);
    CHECK(!get(3, "h/7654321/z/0/config", NULL, 3));
}

/* So is the one before when another is chosen, and a thermostat that only measures can be it. */
static void test_hot_water_from_wall(void) {
    uint16_t r[4];
    uint8_t  z = 0;
    start_relay();
    wall_joins(3);
    number(6, 0x03, "h/7/hvac/codes", 0x015D, 71);
    CHECK_EQ(zone_config_hot_water_set(4), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controls_set(6, false), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_create("Bathroom", 5, &z), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_hot_water_control_set(6), ZONE_CONFIG_OK);
    zone_config_poll(1000);
    CHECK(read_doc(6, "d/RU1234567896/config", NULL));
    CHECK(records(r) == 2 && r[0] == 0x0500 && (r[1] & 0xFFu) == 3);
    CHECK(read_doc(6, "h/7/z/0/config", NULL) && read_doc(6, "h/7/z/3/config", NULL));
    CHECK(!bridge_device_is_due(6));
    CHECK_EQ(zone_config_hot_water_control_set(5), ZONE_CONFIG_OK);
    zone_config_poll(2000);
    CHECK(bridge_device_is_due(5) && bridge_device_is_due(6));
    CHECK(read_doc(6, "d/RU1234567896/config", NULL) && records(r) == 1);
    CHECK(!get(6, "h/7/z/0/config", NULL, 3));
    CHECK(read_doc(5, "d/SU1234567895/config", NULL) && records(r) == 2);
    /* The receiver leaves: there is nothing left to control. */
    CHECK(read_doc(5, "h/7/z/0/config", NULL));
    leaves(4, true);
    zone_config_poll(3000);
    CHECK(read_doc(5, "d/SU1234567895/config", NULL) && records(r) == 1 && r[0] != 0x0500);
    CHECK(!get(5, "h/7/z/0/config", NULL, 3));
}

/* One thermostat switches the hot water and another only measures: it is controlled from that one,
 * and a command goes to the first. */
static void hot_water_two_walls(bool goes) {
    uint16_t r[4];
    uint8_t  z = 0, dev = 0;
    start_heated();
    relayed = true;
    LIVE(1, 2, 3, 4, 6);
    is_new(6, "RU1234567896");
    system_offset_set(6, 0);
    cloud_hot_water_write(4, 0);
    CHECK_EQ(zone_config_create("Bath", 6, &z), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controls_set(6, false), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_interface_set(6, 71), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_hot_water_set(4), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_hot_water_control_set(6), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controller_set(z, 4), ZONE_CONFIG_OK);
    zone_config_poll(1000);
    CHECK(read_doc(6, "d/RU1234567896/config", NULL) && records(r) == 2 && r[0] == 0x0500);
    CHECK(read_doc(6, "h/7654321/z/0/config", NULL));
    (void)get(6, "h/7654321/z/0/s", NULL, -1);
    CHECK(bridge_system_hot_water_device_get(&dev) && dev == 4);
    CHECK_EQ(bridge_system_hot_water_control_get(), 6);
    uint8_t iid[8];
    sent.n = 0;
    CHECK(exchange_command_send(0, BRIDGE_COMMAND_HOT_WATER, 0, 300));
    CHECK(sent.n == 1 && device_slot_iid_get(4, iid) && memcmp(sent.iid, iid, 8) == 0);
    relayed = false;
    if (goes) {
        leaves(6, true);
        zone_config_poll(2000);
        CHECK(bridge_hot_water_get() != NULL && bridge_system_hot_water_device_get(&dev) && dev == 4);
        return;
    }
    /* It has one job: once it controls the heating it is that no more. */
    CHECK_EQ(zone_config_controls_set(6, true), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_hot_water_control_get(), BRIDGE_DEVICE_NONE);
    zone_config_poll(2000);
    CHECK(bridge_device_is_due(4) && bridge_device_is_due(6));
    CHECK_EQ(zone_config_water_max_set(6, 50), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_hot_water_set(6), ZONE_CONFIG_OK);
    CHECK(read_doc(6, "d/RU1234567896/config", NULL) && records(r) == 2 && r[0] == 0x0D00);
}

static void test_hot_water_two_walls(void) {
    hot_water_two_walls(true);
    hot_water_two_walls(false);
}

static bool refuses(uint8_t slot, const char *path, uint32_t now_ms) {
    struct msg      m = {0};
    struct coap_msg c;
    tlv(&m, 0x40A0, 0, 1);
    request(&m, 0x03, path, NULL, NULL, 0);
    CHECK(coap_parse(m.b, m.len, &c));
    return zone_config_hot_water_refuse(slot, &c, now_ms);
}

/* The receiver reads all that it is to know. */
static void relay_reads(void) {
    uint16_t r[4];
    CHECK(read_doc(4, "d/BP1234567894/config", NULL) && records(r) == 1);
    CHECK_EQ(r[0] & 0xFFu, 2); /* its zone, and no hot water */
    CHECK(read_doc(4, "h/7/z/2/config", NULL));
    CHECK(!bridge_device_is_due(4));
}

/* The owner said that there is no hot water. A device that speaks of it all the same is told so,
 * at most once an hour. */
static void test_no_hot_water(void) {
    const uint32_t t = 0xFFFFF000u; /* the clock starts again in between */
    start_relay();
    CHECK(!refuses(4, "h/7/z/0/act", t)); /* nothing said yet */
    CHECK_EQ(zone_config_hot_water_set(4), ZONE_CONFIG_OK);
    CHECK(!refuses(4, "h/7/z/0/act", t));
    CHECK_EQ(zone_config_water_max_set(4, 50), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_hot_water_set(BRIDGE_DEVICE_NONE), ZONE_CONFIG_OK);
    CHECK(bridge_device_is_due(4) && refuses(4, "h/7/z/0/act", t));
    relay_reads();
    /* Its zones are taken as ever. */
    CHECK(!refuses(4, "h/7/z/2/act", t) && !refuses(4, "h/7/c/0/act", t));
    CHECK(!refuses(4, "d/BP1234567894/sen", t) && !bridge_device_is_due(4));
    CHECK(refuses(4, "h/7/z/0/act", t) && bridge_device_is_due(4));
    relay_reads();
    CHECK(refuses(4, "h/7/z/0/overlay", t + ZONE_CONFIG_REFUSE_MS - 1u));
    CHECK(!bridge_device_is_due(4));
    CHECK(refuses(4, "h/7/z/0/config", t + ZONE_CONFIG_REFUSE_MS) && bridge_device_is_due(4));
    relay_reads();
    /* A valve is no controller, and has nothing to be told. */
    CHECK(refuses(1, "h/7/z/0/act", t + 3u * ZONE_CONFIG_REFUSE_MS) && !bridge_device_is_due(4));
    restart();
    CHECK(refuses(4, "h/7/z/0/act", t));
}

/* A thermostat with a server's documents, beside the receiver, speaks of the hot water. It is told
 * nothing: its new document would say that it controls nothing, before it was seen that it does. */
static void test_no_hot_water_adopted(void) {
    bool is = false;
    for (unsigned placed = 0; placed < 2u; placed++) {
        start_relay();
        LIVE(1, 2, 3, 4, 5, 6);
        if (placed) {
            wall_joins(3);
        } else {
            is_a(6, "RU1234567896");
            system_offset_set(6, 0);
        }
        number(6, 0x03, "h/7/hvac/codes", 0x015D, 71);
        zone_config_poll(1000);
        CHECK_EQ(zone_config_hot_water_set(BRIDGE_DEVICE_NONE), ZONE_CONFIG_OK);
        zone_config_poll(2000);
        const uint64_t due = zone_config_due_get();
        CHECK(!(due >> 6 & 1u) && refuses(6, "h/7/z/0/act", 600000));
        zone_config_poll(610000);
        CHECK_EQ(zone_config_due_get(), due);
        if (!placed) { /* its zone is learned, and nobody hears of that */
            cloud_zone_write(6, 3, 0);
            zone_config_poll(700000);
            CHECK_EQ(zone_config_due_get(), due);
        }
        number(6, 0x03, "h/7/c/2/act", 0x40A0, 0);
        zone_config_poll(800000);
        CHECK(zone_config_controls_get(6, &is) == ZONE_CONFIG_OK && is);
    }
}

/* A server had a thermostat that controls the heating as what the receiver's hot water is controlled
 * from. It is that no more once it switches the hot water. */
static void test_hot_water_both(void) {
    uint16_t r[4];
    start_relay();
    wall_joins(2);
    shows();
    system_hot_water_device_set(4);
    system_hot_water_device_set(6);
    zone_config_poll(1000);
    CHECK_EQ(zone_config_interface_set(6, 71), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_water_max_set(6, 50), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_hot_water_control_get(), 6);
    CHECK_EQ(zone_config_controller_set(2, 6), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_controller_set(3, 4), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_hot_water_set(6), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_hot_water_control_get(), BRIDGE_DEVICE_NONE);
    zone_config_poll(2000);
    CHECK(read_doc(6, "d/RU1234567896/config", NULL) && records(r) == 2 && r[0] == 0x0D00);
    CHECK(r[1] != 0x0500);
}

/* What it is controlled from gets its documents also while the device that switches it is lost. */
static void test_hot_water_lost(void) {
    uint8_t same[sizeof doc];
    start_relay();
    CHECK_EQ(zone_config_hot_water_set(4), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_set(3, 2), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_hot_water_control_set(3), ZONE_CONFIG_OK);
    zone_config_poll(1000);
    CHECK(read_doc(3, "h/7/z/0/config", NULL));
    const size_t n = doc_len;
    memcpy(same, doc, n);
    leaves(4, false);
    zone_config_poll(2000);
    CHECK(read_doc(3, "d/SU1234567893/config", NULL) && read_doc(3, "h/7/z/0/config", NULL));
    CHECK(doc_len == n && memcmp(same, doc, n) == 0);
}

/* A device that was lost comes back with a zone that is gone. No new zone has its number. */
static void test_number_of_gone(void) {
    uint8_t z = 0, y = 0;
    start_relay();
    wall_joins(2);
    shows();
    zone_config_poll(1000);
    leaves(6, false);
    CHECK_EQ(zone_config_device_set(1, 3), ZONE_CONFIG_OK);
    CHECK(bridge_zone_get(2) == NULL);
    restart();
    CHECK_EQ(zone_config_create("One", 1, &z), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_create("Two", 3, &y), ZONE_CONFIG_OK);
    CHECK(z != 2 && y != 2 && y != z);
    CHECK_EQ(zone_config_controller_set(z, 4), ZONE_CONFIG_OK);
    LIVE(1, 2, 3, 4, 5, 6);
    is_a(6, "RU1234567896");
    acts(6, "h/7/z/2/act", 1);
    zone_config_poll(200000);
    CHECK(controller_of(z) == 4 && bridge_zone_get(z)->measuring == 1);
}

static void test_hot_water_name(void) {
    char name[BRIDGE_ZONE_NAME_MAX];
    memset(name, 'n', sizeof name);
    name[sizeof name - 1u] = '\0';
    start_heated();
    CHECK(strcmp(zone_config_hot_water_name_get(), "Hot water") == 0);
    CHECK_EQ(zone_config_hot_water_name_set(""), ZONE_CONFIG_NAME);
    CHECK_EQ(zone_config_hot_water_name_set("a\nb"), ZONE_CONFIG_NAME);
    /* Latin-1, cut short, too long a form, a half of a pair, beyond the last, and a lone tail. */
    static const char *const BAD[] = {"K\xFC""che", "K\xC3", "\xE2\x82", "\xC0\xAF", "\xC1\xBF", "\xE0\x9F\xBF",
                                      "\xF0\x8F\xBF\xBF", "\xED\xA0\x80", "\xED\xBF\xBF", "\xF4\x90\x80\x80", "\xF8\x88\x80\x80\x80",
                                      "a\x80", "\xE2\x82(", "a\x7F"};
    static const char *const GOOD[] = {"K\xC3\xBC""che", "\xC2\x80", "\xE0\xA0\x80", "\xED\x9F\xBF", "\xEE\x80\x80",
                                       "\xF0\x90\x80\x80", "\xF0\x9F\x9B\x81 Bath", "\xF4\x8F\xBF\xBF"};
    for (unsigned i = 0; i < sizeof BAD / sizeof BAD[0]; i++) {
        CHECK_EQ(zone_config_hot_water_name_set(BAD[i]), ZONE_CONFIG_NAME);
        CHECK_EQ(zone_config_name_set(1, BAD[i]), ZONE_CONFIG_NAME);
    }
    for (unsigned i = 0; i < sizeof GOOD / sizeof GOOD[0]; i++) {
        CHECK_EQ(zone_config_hot_water_name_set(GOOD[i]), ZONE_CONFIG_OK);
    }
    CHECK_EQ(zone_config_hot_water_name_set("Cylinder upstairs"), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_hot_water_name_set("Tank"), ZONE_CONFIG_OK);
    restart();
    CHECK(strcmp(zone_config_hot_water_name_get(), "Tank") == 0);
    CHECK(bridge_zone_get(1) != NULL && bridge_zone_get(2) != NULL && bridge_zone_get(0) == NULL);
    /* The longest record there is. */
    start();
    for (uint8_t z = 1; z <= BRIDGE_ZONES_MAX; z++) {
        const uint8_t d = (uint8_t)(19u + z);
        char          serial[16];
        port_gone &= ~((uint64_t)1 << d);
        snprintf(serial, sizeof serial, "VA12345678%02u", d);
        is_new(d, serial);
        uint8_t at = 0;
        CHECK_EQ(zone_config_create(name, d, &at), ZONE_CONFIG_OK);
    }
    CHECK_EQ(zone_config_hot_water_name_set(name), ZONE_CONFIG_OK);
    restart();
    CHECK(strcmp(zone_config_hot_water_name_get(), name) == 0);
    CHECK(bridge_zone_get(BRIDGE_ZONES_MAX) != NULL
          && strcmp(bridge_zone_get(BRIDGE_ZONES_MAX)->name, name) == 0);
}

/* --- A zone at pairing ------------------------------------------------------------ */
#define PAIRED_LEN 12u
typedef unsigned __int128 zone_bits_t; /* one for each zone number */
static uint32_t           paired_ms = 400000;
static void     pass(void) {
    zone_config_poll(paired_ms += 1000u);
}
/* It pairs, and nothing is known of it but its slot. */
static void pairs(uint8_t slot) {
    port_gone &= ~((uint64_t)1 << slot);
    memset(port_serials[slot], 0, sizeof port_serials[slot]);
    zone_config_device_paired(slot);
}
static void pairs_as(uint8_t slot, const char *serial) {
    pairs(slot);
    is_new(slot, serial);
}
static unsigned members_of(uint8_t zone) {
    unsigned n = 0;
    for (uint8_t d = 0; d < BRIDGE_DEVICES_MAX; d++) {
        n += bridge_device_get(d)->zone == zone;
    }
    return n;
}
static uint8_t zone_at(uint8_t slot) {
    return bridge_device_get(slot)->zone;
}
/* It has a zone alone, which the bridge made and called "Zone <n>", with this controller. */
static bool has_own(uint8_t slot, unsigned n, uint8_t controller) {
    char name[16];
    snprintf(name, sizeof name, "Zone %u", n);
    const struct bridge_zone *z = bridge_zone_get(zone_at(slot));
    return z != NULL && strcmp(z->name, name) == 0 && zone_config_is_new(z->zone)
           && members_of(z->zone) == 1 && z->measuring == slot
           && controller_of(z->zone) == controller
           && zone_config_device_wait_get(slot) == BRIDGE_WAIT_NONE;
}
static bool waits_for(uint8_t slot, enum bridge_wait why) {
    return zone_at(slot) == 0 && zone_config_device_wait_get(slot) == why;
}
static uint8_t *paired_record(size_t *len) {
    const unsigned i = kvs_find(BRIDGE_KVS_DOMAIN_FRAMEWORK, ZONE_CONFIG_QUESTION_KEY);
    *len             = i < KVS_MAX ? kvs.e[i].len : 0u;
    return i < KVS_MAX ? kvs.e[i].b : NULL;
}
static bool record_is(uint8_t place, uint64_t devs, uint16_t zones) {
    size_t        len;
    const uint8_t want[PAIRED_LEN] = {
        2,
        place,
        (uint8_t)devs,
        (uint8_t)(devs >> 8),
        (uint8_t)(devs >> 16),
        (uint8_t)(devs >> 24),
        (uint8_t)(devs >> 32),
        (uint8_t)(devs >> 40),
        (uint8_t)(devs >> 48),
        (uint8_t)(devs >> 56),
        (uint8_t)zones,
        (uint8_t)(zones >> 8),
    };
    const uint8_t *b = paired_record(&len);
    return len == PAIRED_LEN && memcmp(b, want, sizeof want) == 0;
}
/* A start with what the store holds now: what was not saved is lost. */
static void cut(void) {
    const uint64_t gone = port_gone;
    fresh();
    (void)snapshot_load();
    zone_config_boot();
    check_devices();
    port_gone = gone;
}
static void saves(void) {
    snapshot_poll(paired_ms += 100000u);
    zone_config_poll(paired_ms);
}

/* The drawing in docs/pairing-journey.md, branch by branch. */
static void test_pairing(void) {
    start(); /* 1 to 3 hold no document, and that they paired is not known: it can be lost */
    pairs(5);
    CHECK(waits_for(5, BRIDGE_WAIT_NOT_KNOWN));
    pass();
    CHECK(waits_for(5, BRIDGE_WAIT_NOT_KNOWN) && record_is(0xFF, 1u << 5, 0));
    CHECK(bridge_zone_get(1) == NULL);
    is_new(5, "VA1234567895");
    memset(port_serials[5], 0, sizeof port_serials[5]); /* its serial is not waited for */
    CHECK(waits_for(5, BRIDGE_WAIT_NONE));              /* the next pass makes it */
    pass();
    /* No controller in the home: none, and nothing is set, so the first that comes takes it. */
    CHECK(has_own(5, 1, BRIDGE_DEVICE_NONE));
    CHECK(record_is(0xFF, 0, slot_bit(zone_at(5))));
    CHECK_EQ(bridge_zone_get(zone_at(5))->target_c100, 2000);
    pairs_as(6, "SU1234567896");
    pass();
    CHECK(has_own(6, 2, BRIDGE_DEVICE_NONE));
    /* A receiver gets none, and does not wait. */
    pairs_as(7, "BP1234567897");
    CHECK(waits_for(7, BRIDGE_WAIT_NONE));
    pass();
    CHECK(waits_for(7, BRIDGE_WAIT_NONE) && record_is(0xFF, 0, 0x3));
    CHECK(controller_of(zone_at(5)) == 7 && controller_of(zone_at(6)) == 7);
    (void)asked(0);
    /* The home's one controller. A thermostat beside a receiver only measures. */
    pairs_as(8, "VA1234567898");
    pairs_as(9, "RU1234567899");
    pass();
    CHECK(has_own(8, 3, 7) && has_own(9, 4, 7));
    CHECK(bridge_device_is_due(7)); /* it is to read of its new zones */
    /* Nobody else has one. */
    for (uint8_t d = 1; d < 4u; d++) {
        CHECK(waits_for(d, BRIDGE_WAIT_NONE));
    }
    restart();
    CHECK(has_own(5, 1, 7) && has_own(9, 4, 7));
    pass();
    CHECK(zone_at(1) == 0 && zone_at(2) == 0 && zone_at(3) == 0);
    /* Not a slot. */
    CHECK_EQ(zone_config_device_wait_get(64), BRIDGE_WAIT_NONE);
    zone_config_device_paired(64);
    CHECK(!zone_config_is_new(0) && !zone_config_is_new(99));
}

/* A home that a server ran before, with one receiver. A device that pairs with this bridge calls
 * that one, and all that was there stays as it was. */
static void test_pairing_taken_over(void) {
    start_relay();
    pass();
    CHECK(controller_of(2) == 4 && controller_of(3) == BRIDGE_DEVICE_NONE);
    const struct bridge_zone was[2] = {*bridge_zone_get(2), *bridge_zone_get(3)};
    pairs_as(7, "VA1234567897");
    pass();
    CHECK(has_own(7, 4, 4)); /* the two there are "Zone 2" and "Zone 3" */
    CHECK(controller_of(2) == 4 && controller_of(3) == BRIDGE_DEVICE_NONE);
    for (uint8_t i = 0; i < 2u; i++) {
        const struct bridge_zone *z = bridge_zone_get((uint8_t)(2u + i));
        CHECK(strcmp(z->name, was[i].name) == 0 && z->measuring == was[i].measuring
              && z->target_c100 == was[i].target_c100 && z->gen == was[i].gen);
    }
    CHECK(!zone_config_is_new(2) && !zone_config_is_new(3));
    CHECK(zone_config_due_get() == (1u << 4 | 1u << 7)); /* only those two are to read */
}

/* A thermostat that controls the heating: its zone calls it, whatever else is in the home. The
 * others of the same pass find it, with its own zone counted. */
static void test_pairing_thermostat(void) {
    char serial[20];
    start();
    for (uint8_t d = 5; d < 15u; d++) {
        snprintf(serial, sizeof serial, "VA12345678%02u", d);
        pairs_as(d, serial);
    }
    pairs_as(20, "RU1234567820");
    pass();
    CHECK(has_own(20, 1, 20));
    for (uint8_t d = 5; d < 14u; d++) {
        CHECK(has_own(d, d - 3u, 20)); /* 2 to 10, each counting those before it */
    }
    CHECK(waits_for(14, BRIDGE_WAIT_CONTROLLER_FULL));
    /* A second one, though the first is full: it calls itself. Then there are several. */
    pairs_as(21, "RU1234567821");
    pass();
    CHECK(has_own(21, 11, 21));
    CHECK(waits_for(14, BRIDGE_WAIT_CONTROLLERS));
    /* It only measures from now on: the first is the only one, and still full. */
    CHECK_EQ(zone_config_controls_set(21, false), ZONE_CONFIG_OK);
    pass();
    CHECK(waits_for(14, BRIDGE_WAIT_CONTROLLER_FULL));
}

/* Ten zones, and no more by itself. The next gets its own once there is room. */
static void test_pairing_full(void) {
    char serial[20];
    for (unsigned way = 0; way < 4u; way++) {
        uint8_t z = 0;
        start();
        LIVE(4);
        is_new(4, "BP1234567894");
        for (uint8_t d = 10; d < 22u; d++) { /* 12 at once */
            snprintf(serial, sizeof serial, "VA12345678%02u", d);
            pairs_as(d, serial);
        }
        pass();
        for (uint8_t d = 10; d < 20u; d++) {
            CHECK(has_own(d, d - 9u, 4));
        }
        CHECK(waits_for(20, BRIDGE_WAIT_CONTROLLER_FULL)
              && waits_for(21, BRIDGE_WAIT_CONTROLLER_FULL));
        restart();
        pass();
        CHECK(waits_for(20, BRIDGE_WAIT_CONTROLLER_FULL)
              && waits_for(21, BRIDGE_WAIT_CONTROLLER_FULL));
        CHECK(record_is(0xFF, 3u << 20, 0x3FF));
        if (way == 0) { /* a zone goes with its only device */
            leaves(12, true);
        } else if (way == 1) { /* or as two are put together */
            CHECK_EQ(zone_config_device_set(12, zone_at(11)), ZONE_CONFIG_OK);
        } else if (way == 2) { /* or one is to call none */
            CHECK_EQ(zone_config_controller_set(zone_at(12), BRIDGE_DEVICE_NONE), ZONE_CONFIG_OK);
        } else { /* the owner gives it one: the bridge's limit is not his */
            CHECK_EQ(zone_config_create("Bath", 20, &z), ZONE_CONFIG_OK);
            CHECK(controller_of(z) == 4 && !zone_config_is_new(z));
            CHECK_EQ(zone_config_device_wait_get(20), BRIDGE_WAIT_NONE);
            pass();
            CHECK(record_is(0xFF, 1u << 21, 0x3FF));
            CHECK(waits_for(21, BRIDGE_WAIT_CONTROLLER_FULL));
            continue;
        }
        pass();
        pass();                    /* an emptied zone goes in one, and the next gets its own then */
        CHECK(has_own(20, 11, 4)); /* with nine others too, as one of them is "Zone 10" */
        CHECK(waits_for(21, BRIDGE_WAIT_CONTROLLER_FULL));
    }
}

/* "Zone N": one more than there are, or the next number that is no zone's name. */
static void test_pairing_names(void) {
    uint8_t z = 0;
    start();
    CHECK_EQ(zone_config_create("Lounge", 1, &z), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_create("Bedroom", 2, &z), ZONE_CONFIG_OK);
    pairs_as(5, "VA1234567895");
    pass();
    CHECK(has_own(5, 3, BRIDGE_DEVICE_NONE));
    /* Three at once, and then one in the middle goes. */
    pairs_as(6, "VA1234567896");
    pairs_as(7, "VA1234567897");
    pairs_as(8, "VA1234567898");
    pass();
    CHECK(has_own(6, 4, BRIDGE_DEVICE_NONE) && has_own(7, 5, BRIDGE_DEVICE_NONE)
          && has_own(8, 6, BRIDGE_DEVICE_NONE));
    leaves(6, true);
    pass();
    pairs_as(9, "VA1234567899"); /* the sixth, and "Zone 6" is there */
    pass();
    CHECK(has_own(9, 7, BRIDGE_DEVICE_NONE));
    /* The names are kept, whatever the count is by then. */
    leaves(5, true);
    restart();
    pass();
    CHECK(has_own(7, 5, BRIDGE_DEVICE_NONE) && has_own(8, 6, BRIDGE_DEVICE_NONE)
          && has_own(9, 7, BRIDGE_DEVICE_NONE));
    /* The owner's own "Zone 3" counts, and one that only looks like it does not. */
    start();
    CHECK_EQ(zone_config_create("Zone 3", 1, &z), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_create("zone 4", 2, &z), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_create("Zone 44", 3, &z), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_name_set(1, "Zone 4"), ZONE_CONFIG_OK);
    pairs_as(5, "VA1234567895");
    pass();
    CHECK(has_own(5, 5, BRIDGE_DEVICE_NONE));
    CHECK_EQ(zone_config_name_set(1, "Zone 3"), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_name_set(zone_at(5), "Den"), ZONE_CONFIG_OK);
    leaves(2, true);
    leaves(3, true);
    pass();
    pairs_as(6, "VA1234567896"); /* the third, and that name is taken */
    pass();
    CHECK(has_own(6, 4, BRIDGE_DEVICE_NONE));
    start();
    CHECK_EQ(zone_config_create("Zone 22", 1, &z), ZONE_CONFIG_OK); /* is not "Zone 2" */
    pairs_as(5, "VA1234567895");
    pass();
    CHECK(has_own(5, 2, BRIDGE_DEVICE_NONE));
    /* The last of the 16, and the last again with all their numbers taken. */
    start();
    for (uint8_t d = 10; d < 26u; d++) {
        char serial[20];
        snprintf(serial, sizeof serial, "VA12345678%02u", d);
        pairs_as(d, serial);
    }
    pass();
    CHECK(has_own(10, 1, BRIDGE_DEVICE_NONE) && has_own(25, 16, BRIDGE_DEVICE_NONE));
    leaves(12, true);
    pass();
    pairs_as(26, "VA1234567826");
    pass();
    CHECK(has_own(26, 17, BRIDGE_DEVICE_NONE));
}

/* Several controllers: the owner chooses, until one of them is removed. One that is only lost may
 * come back. */
static void test_pairing_several(void) {
    start();
    LIVE(1, 2, 3, 4, 5);
    is_new(4, "BP1234567894");
    is_new(5, "BP1234567895");
    pairs_as(6, "VA1234567896");
    pass();
    CHECK(waits_for(6, BRIDGE_WAIT_CONTROLLERS));
    leaves(5, false);
    pass();
    CHECK(waits_for(6, BRIDGE_WAIT_CONTROLLERS));
    LIVE(1, 2, 3, 4, 5, 6);
    is_a(5, "BP1234567895");
    pass();
    CHECK(waits_for(6, BRIDGE_WAIT_CONTROLLERS));
    leaves(5, true);
    pass();
    CHECK(has_own(6, 1, 4));
    /* A device that has said nothing yet keeps nobody waiting: it may be a second controller, and
     * then the zone keeps the first. */
    pairs(7);
    pairs_as(8, "VA1234567898");
    pass();
    CHECK(has_own(8, 2, 4) && waits_for(7, BRIDGE_WAIT_NOT_KNOWN));
    is_new(7, "BP1234567897");
    pass();
    CHECK(has_own(8, 2, 4) && waits_for(7, BRIDGE_WAIT_NONE));
}

/* More thermostats and receivers than the bridge has places for. */
static void test_pairing_no_place(void) {
    char serial[20];
    start();
    LIVE(1, 2, 3, 4);
    is_new(4, "BP1234567894");
    for (uint8_t d = 6; d < 31u; d++) { /* with the receiver, one too many */
        snprintf(serial, sizeof serial, "RU12345678%02u", d);
        pairs_as(d, serial);
    }
    pairs_as(31, "VA1234567831");
    pass();
    CHECK(waits_for(30, BRIDGE_WAIT_NO_ZONE)); /* it can be in none */
    CHECK_EQ(zone_config_device_needs_get(30), BRIDGE_DEVICE_NEEDS_PLACE);
    CHECK_EQ(zone_config_device_needs_get(12) & BRIDGE_DEVICE_NEEDS_PLACE, 0);
    CHECK_EQ(zone_config_device_needs_get(31), 0);
    /* Whether that one controls anything is not known, so there may be several. */
    CHECK(waits_for(12, BRIDGE_WAIT_CONTROLLERS) && waits_for(31, BRIDGE_WAIT_CONTROLLERS));
    leaves(6, true);
    pass();
    pass();
    CHECK(has_own(13, 7, 4) && has_own(14, 8, 4));
    CHECK_EQ(zone_config_device_needs_get(30) & BRIDGE_DEVICE_NEEDS_PLACE, 0);
}

/* All zones are in use. */
static void test_pairing_no_zone(void) {
    start();
    (void)zones_fill(); /* no controller, so none has too many */
    pairs_as(50, "VA1234567850");
    pairs_as(51, "RU1234567851"); /* nor does one that would call itself get any */
    pass();
    CHECK(waits_for(50, BRIDGE_WAIT_NO_ZONE) && waits_for(51, BRIDGE_WAIT_NO_ZONE));
    leaves(20, true);
    pass();
    pass();
    CHECK(has_own(51, 16, 51) && waits_for(50, BRIDGE_WAIT_NO_ZONE));
    leaves(21, true);
    pass();
    pass(); /* the thermostat has the others' zones too, more than ten by now */
    CHECK(waits_for(50, BRIDGE_WAIT_CONTROLLER_FULL));
}

/* It pairs again: a zone that it still has stays as it is, and one that was removed is new. */
static void test_pairing_again(void) {
    uint8_t z = 0;
    start();
    pairs_as(5, "VA1234567895");
    pass();
    z = zone_at(5);
    CHECK_EQ(zone_config_name_set(z, "Lounge"), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_new_clear(z), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_set(1, z), ZONE_CONFIG_OK);
    saves();
    const unsigned sets = kvs.sets;
    pairs_as(5, "VA1234567895");
    pass();
    CHECK(zone_at(5) == z && strcmp(bridge_zone_get(z)->name, "Lounge") == 0);
    CHECK(!zone_config_is_new(z) && kvs.sets == sets && members_of(z) == 2);
    leaves(5, true);
    pass();
    CHECK(members_of(z) == 1 && zone_config_device_wait_get(5) == BRIDGE_WAIT_NONE);
    pairs_as(5, "VA1234567895");
    pass();
    CHECK(has_own(5, 2, BRIDGE_DEVICE_NONE) && zone_at(5) != z);
}

/* It is removed while it waits, or its slot goes to another device. */
static void test_pairing_slot(void) {
    for (unsigned by_owner = 0; by_owner < 2u; by_owner++) {
        start();
        LIVE(1, 2, 3, 4, 5);
        is_new(4, "BP1234567894");
        is_new(5, "BP1234567895");
        pairs_as(6, "VA1234567896");
        pass();
        CHECK(record_is(0xFF, 1u << 6, 0));
        leaves(6, by_owner);
        alt[6] = 1;
        CHECK_EQ(zone_config_device_wait_get(6), BRIDGE_WAIT_NONE);
        LIVE(1, 2, 3, 4, 5, 6);
        is_new(6, "VA1234567846"); /* it did not pair */
        leaves(5, true);
        pass();
        CHECK(record_is(0xFF, 0, 0) && waits_for(6, BRIDGE_WAIT_NONE));
        restart();
        pass();
        CHECK(waits_for(6, BRIDGE_WAIT_NONE));
        alt[6] = 0;
    }
    /* The board's list has it removed already, and the framework did not hear of it before a
     * restart. */
    start();
    pairs(6);
    pass();
    port_gone |= 1u << 6;
    cut();
    zone_config_device_drop(6, true); /* as bridge/bridge_network.c does then */
    CHECK_EQ(zone_config_device_wait_get(6), BRIDGE_WAIT_NONE);
    pass();
    CHECK(record_is(0xFF, 0, 0));
}

/* New until the owner is done with it, or it goes. */
static void test_pairing_new(void) {
    uint8_t z = 0;
    start();
    LIVE(5, 6);
    pairs_as(5, "VA1234567895");
    pairs_as(6, "VA1234567896");
    pass();
    const uint8_t a = zone_at(5), b = zone_at(6);
    CHECK(zone_config_is_new(a) && zone_config_is_new(b));
    CHECK_EQ(zone_config_name_set(a, "Lounge"), ZONE_CONFIG_OK);
    CHECK(zone_config_is_new(a)); /* only the page's Done ends it */
    CHECK_EQ(zone_config_new_clear(a), ZONE_CONFIG_OK);
    CHECK(!zone_config_is_new(a) && zone_config_is_new(b));
    CHECK_EQ(zone_config_new_clear(a), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_new_clear(77), ZONE_CONFIG_NO_ZONE);
    restart();
    CHECK(!zone_config_is_new(a) && zone_config_is_new(b));
    /* The zone goes as its device joins the other, and the next in its slot is the owner's. */
    CHECK_EQ(zone_config_device_set(6, a), ZONE_CONFIG_OK);
    CHECK(bridge_zone_get(b) == NULL && !zone_config_is_new(b));
    for (uint8_t d = 10; z == 0 || slot_bit(z) != 2u; d++) {
        char serial[20];
        port_gone &= ~((uint64_t)1 << d);
        snprintf(serial, sizeof serial, "VA12345678%02u", d);
        is_new(d, serial);
        CHECK_EQ(zone_config_create("Den", d, &z), ZONE_CONFIG_OK);
        CHECK(!zone_config_is_new(z));
    }
    pass();
    CHECK(record_is(0xFF, 0, 0));
    /* Not before the network's devices are known. */
    leaves(10, true);
    pairs_as(7, "VA1234567897");
    pass();
    saves();
    fresh();
    (void)snapshot_load();
    zone_config_boot();
    CHECK_EQ(zone_config_new_clear(zone_at(7)), ZONE_CONFIG_NO_NETWORK);
    CHECK_EQ(zone_config_device_wait_get(7), BRIDGE_WAIT_NONE);
    check_devices();
    CHECK(zone_config_is_new(zone_at(7)));
}

/* What was kept: by this image, by the one before it, by none, or damaged. */
static void test_pairing_record(void) {
    size_t   len;
    uint8_t *b, hall = 0;
    for (unsigned way = 0; way < 7u; way++) {
        start();
        LIVE(1, 2, 3, 4);
        is_new(4, "BP1234567894");
        CHECK(zone_config_create("Hall", 1, &hall) == ZONE_CONFIG_OK);
        pass();
        CHECK(paired_record(&len) == NULL); /* nothing to keep, nothing written */
        leaves(4, true);
        LIVE(1, 2, 3, 5);
        is_new(5, "BP1234567895");
        CHECK_EQ(asked(slot_bit(hall)), 5);
        pairs(6); /* it waits, and says nothing */
        pairs_as(7, "VA1234567897");
        saves();
        CHECK(has_own(7, 2, 5) && waits_for(6, BRIDGE_WAIT_NOT_KNOWN));
        const uint8_t den = zone_at(7);
        b                 = paired_record(&len);
        CHECK(b != NULL && b[1] != 0xFF && record_is(b[1], 1u << 6, slot_bit(den)));
        const uint8_t  place = b[1];
        const unsigned i     = kvs_find(BRIDGE_KVS_DOMAIN_FRAMEWORK, ZONE_CONFIG_QUESTION_KEY);
        const bool     good = way == 0, one = way == 1;
        switch (way) {
            case 0:
                break;
            case 1: /* version 1: the question alone */
                b[0]         = 1;
                kvs.e[i].len = 2;
                break;
            case 2: /* a version to come */
                b[0] = 3;
                break;
            case 3: /* cut short, or a length of the other version */
                kvs.e[i].len = PAIRED_LEN - 1u;
                break;
            case 4:
                kvs.e[i].len = 2;
                break;
            case 5:
                b[0] = 1;
                break;
            default: /* what it names was damaged: another home, for all that is known */
                kvs.e[kvs_find(BRIDGE_KVS_DOMAIN_FRAMEWORK, ZONE_CONFIG_KEY)].b[0]++;
        }
        cut();
        const unsigned sets = kvs.sets;
        CHECK_EQ(asked(good || one ? slot_bit(hall) : 0u), good || one ? 5 : BRIDGE_DEVICE_NONE);
        CHECK(waits_for(6, good ? BRIDGE_WAIT_NOT_KNOWN : BRIDGE_WAIT_NONE));
        CHECK_EQ(zone_config_is_new(den), good);
        if (one) { /* read as it is, and not written until something in it changes */
            pass();
            b = paired_record(&len);
            CHECK(len == 2u && b[0] == 1u && b[1] == place);
            pairs(8);
            pass();
            CHECK(record_is(place, 1u << 8, 0));
        } else if (good) {
            CHECK_EQ(kvs.sets, sets);
        } else { /* written over at the next change of anything here */
            CHECK_EQ(zone_config_name_set(den, "Den"), ZONE_CONFIG_OK);
            pass();
            if (way < 6u) {
                CHECK(record_is(0xFF, 0, 0));
            }
        }
    }
}

/* An older image ran in between, and the owner gave the device its zone there. One from before the
 * question leaves the record alone. The one that has the question's alone takes it for damaged and
 * writes its own over it: then nobody waits. */
static void test_pairing_older_image(void) {
    uint8_t z = 0;
    for (unsigned writes = 0; writes < 2u; writes++) {
        start();
        LIVE(5, 6);
        pairs(5);
        pairs(6);
        saves();
        CHECK(record_is(0xFF, 3u << 5, 0));
        const unsigned i      = kvs_find(BRIDGE_KVS_DOMAIN_FRAMEWORK, ZONE_CONFIG_QUESTION_KEY);
        const uint8_t  one[2] = {1, 0xFF};
        uint8_t        kept[PAIRED_LEN];
        memcpy(kept, kvs.e[i].b, sizeof kept);
        is_new(5, "VA1234567895");
        CHECK_EQ(zone_config_create("Lounge", 5, &z), ZONE_CONFIG_OK);
        saves();
        if (writes) {
            memcpy(kvs.e[i].b, one, sizeof one);
            kvs.e[i].len = sizeof one;
        } else {
            memcpy(kvs.e[i].b, kept, sizeof kept);
        }
        cut();
        CHECK_EQ(zone_config_device_wait_get(5), BRIDGE_WAIT_NONE);
        CHECK_EQ(zone_config_device_wait_get(6), writes ? BRIDGE_WAIT_NONE : BRIDGE_WAIT_NOT_KNOWN);
        pass();
        CHECK(zone_at(5) == z && strcmp(bridge_zone_get(z)->name, "Lounge") == 0);
        CHECK(!zone_config_is_new(z));
        CHECK(writes || record_is(0xFF, 1u << 6, 0));
        is_new(6, "VA1234567896");
        pass();
        CHECK_EQ(zone_at(6) != 0, !writes);
    }
}

/* The power goes at any moment: the store is written as a whole (bridge/storage/kvs.c), so what
 * was not saved is done again, once. */
static void test_pairing_power_cut(void) {
    start();
    LIVE(6);
    saves();
    pairs(5);
    cut(); /* before anything was kept: the owner gives it its zone */
    is_new(5, "VA1234567895");
    pass();
    CHECK(waits_for(5, BRIDGE_WAIT_NONE));
    pairs(6);
    pass();
    cut(); /* it is kept that it waits */
    CHECK(waits_for(6, BRIDGE_WAIT_NOT_KNOWN));
    /* The other's entry was lost, so it could be one that a server had in a zone. It is not once it
     * asks for a document, as one with none does at least each hour. */
    is_new(6, "VA1234567896");
    pass();
    CHECK(waits_for(6, BRIDGE_WAIT_HOME_NOT_KNOWN));
    const __typeof__(kvs) before = kvs;
    is_new(5, "VA1234567895");
    pass();
    CHECK(waits_for(5, BRIDGE_WAIT_NONE));
    CHECK(has_own(6, 1, BRIDGE_DEVICE_NONE));
    kvs = before; /* its zone was made, and not kept */
    cut();
    is_new(5, "VA1234567895");
    CHECK(zone_at(6) == 0);
    is_new(6, "VA1234567896");
    pass();
    CHECK(has_own(6, 1, BRIDGE_DEVICE_NONE));
    unsigned n = 0;
    for (size_t i = 0; i < BRIDGE_ZONES_MAX; i++) {
        n += bridge_zone_slot_get(i)->used;
    }
    CHECK_EQ(n, 1u);
    saves();
    cut();
    pass();
    CHECK(has_own(6, 1, BRIDGE_DEVICE_NONE));
}

/* Together with the question: a new zone calls the new controller, and is not asked about. It takes
 * one of the ten that the question may offer. */
static void test_pairing_and_question(void) {
    char serial[20];
    start();
    LIVE(4);
    is_new(4, "BP1234567894");
    for (uint8_t d = 10; d < 20u; d++) {
        snprintf(serial, sizeof serial, "VA12345678%02u", d);
        pairs_as(d, serial);
    }
    pass();
    leaves(4, true);
    pass();
    pairs_as(5, "BP1234567895");
    pass();
    CHECK_EQ(asked(0x03FF), 5);
    pairs_as(20, "VA1234567820");
    pass();
    CHECK(has_own(20, 11, 5));
    CHECK_EQ(asked(0x01FF), 5);
    size_t len;
    CHECK(record_is(paired_record(&len)[1], 0, 0x07FF));
    restart();
    CHECK_EQ(asked(0x01FF), 5);
    CHECK_EQ(zone_config_question_answer(5, true), ZONE_CONFIG_OK);
    pairs_as(21, "VA1234567821");
    pass();
    CHECK(waits_for(21, BRIDGE_WAIT_CONTROLLER_FULL) && record_is(0xFF, 1u << 21, 0x07FF));
    /* The answer changed the zones, not that they are new. */
    CHECK(zone_config_is_new(zone_at(10)) && controller_of(zone_at(10)) == 5);
    CHECK_EQ(controller_of(zone_at(19)), BRIDGE_DEVICE_NONE);
}

/* A home that a server ran before. Receiver 4 heats zones a, b and that, by its document. Those of
 * a and b are known by their valves 1 and 2, and slot 9 has said nothing since. */
static void start_half(uint8_t a, uint8_t b, uint8_t that) {
    struct msg m = {0};
    start();
    LIVE(1, 2, 4, 9);
    is_a(4, "BP1234567894");
    cloud_zone_write(1, a, 0);
    cloud_zone_write(2, b, 0);
    number(4, 0x03, "h/7/c/1/act", 0x40A0, 0);
    number(4, 0x03, "h/7/hvac/codes", 0x015D, 112);
    tlv(&m, 0x2040, 4800, 2);
    device_document(4, "h/7/c/1/config", &m);
    hot_water_report(4, 1);
    SOURCE_DOCUMENT(4, 0x0D, 0, 0x02, a, 0x02, b, 0x02, that);
    zone_config_boot();
    pass();
    CHECK_EQ(zone_config_device_needs_get(1), 0);
    CHECK_EQ(zone_config_device_needs_get(2), 0);
}
static void names_zone(uint8_t slot, uint8_t zone) {
    char p[24];
    snprintf(p, sizeof p, "h/7/z/%u/act", zone);
    acts(slot, p, 50);
}
/* The receiver reads its document, as it does each hour, and that has these zones. */
static bool heats(const int *zones) {
    static const uint8_t held[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    zone_bits_t          has = 0, want = 0;
    if (!read_doc(4, "d/BP1234567894/config", held)) {
        return false;
    }
    for (size_t i = 0; i + 5u <= doc_len; i += 3u + doc[i + 2u]) {
        has |= doc[i] == 0x01 && doc[i + 1u] == 0x5E ? (zone_bits_t)1 << doc[i + 4u] : 0u;
    }
    for (; *zones >= 0; zones++) {
        want |= (zone_bits_t)1 << *zones;
    }
    return has == (want | 1u); /* and the hot water */
}
#define HEATS(...) heats((const int[]){__VA_ARGS__, -1})

/* No zone is made by itself while a device may be in one that is not known here: it would get that
 * one's number, and the controller would forget the real one. */
static void test_pairing_half_known(void) {
    for (unsigned way = 0; way < 2u * 2u * 4u; way++) {
        const bool    again = way & 1u; /* restarts in between */
        const uint8_t that = way & 2u ? 7 : 1, end = (uint8_t)(way >> 2);
        const uint8_t a = that == 1u ? 2 : 1, b = that == 1u ? 3 : 2;
        relayed = true;
        start_half(a, b, that);
        pairs_as(7, "VA1234567897");
        pairs_as(8, "RU1234567898"); /* one that measures, beside a receiver */
        pass();
        CHECK(waits_for(7, BRIDGE_WAIT_HOME_NOT_KNOWN) && waits_for(8, BRIDGE_WAIT_HOME_NOT_KNOWN));
        if (again) {
            restart();
            pass();
        }
        is_a(9, "VA1234567899"); /* what it is does not say where */
        pass();
        CHECK(waits_for(7, BRIDGE_WAIT_HOME_NOT_KNOWN) && waits_for(8, BRIDGE_WAIT_HOME_NOT_KNOWN));
        CHECK(zone_config_device_wait_get(9) == BRIDGE_WAIT_NONE && zone_config_due_get() == 0);
        if (again) {
            restart();
            pass();
            CHECK(waits_for(7, BRIDGE_WAIT_HOME_NOT_KNOWN));
        }
        const bool stays = end == 0;
        if (stays) {
            is_a(9, "VA1234567899");
            names_zone(9, that);
        } else if (end == 1u) {
            leaves(9, true);
        } else if (end == 2u) { /* it was reset, and asks for a document. The owner places it */
            is_new(9, "VA1234567899");
        } else {
            pairs_as(9, "VA1234567899"); /* or pairs again */
        }
        pass();
        /* The model calls zone 3 "Zone 3", and 7 "Zone 7". */
        const unsigned n = stays || that == 1u ? 4 : 3;
        CHECK(has_own(7, n, 4) && has_own(8, n + 1u, 4));
        CHECK(zone_at(7) != that && zone_at(8) != that);
        CHECK(stays ? zone_at(9) == that : end == 3u ? has_own(9, n + 2u, 4) : zone_at(9) == 0);
        for (unsigned i = 0; i < 2u; i++) {
            is_new(8, "RU1234567898"); /* else it has an interface that it is still to tell */
            if (stays) {
                CHECK(members_of(that) == 1 && controller_of(that) == 4);
                CHECK(HEATS(a, b, that, zone_at(7), zone_at(8)));
            } else {
                CHECK(HEATS(a, b, zone_at(7), zone_at(8), end == 3u ? zone_at(9) : 0));
            }
            restart();
            pass();
        }
        relayed = false;
    }
}

/* The same if the receiver's document was not seen, and with no controller in the home. One that
 * calls itself waits too. */
static void test_pairing_nothing_seen(void) {
    for (unsigned way = 0; way < 4u; way++) {
        const bool    receiver = way & 1u;
        const uint8_t c        = receiver ? 4 : 8;
        start();
        LIVE(4, 11, 12);
        is_a(11, "VA1234567811");
        is_a(12, "VA1234567812");
        (receiver ? is_a : is_new)(4, receiver ? "BP1234567894" : "VA1234567894");
        zone_config_boot();
        names_zone(11, 1);
        pairs_as(7, "VA1234567897");
        if (!receiver) {
            pairs_as(8, "RU1234567898");
            CHECK(waits_for(8, BRIDGE_WAIT_HOME_NOT_KNOWN));
        }
        pass();
        system_blank_set(4); /* a valve that is new, or the receiver, which counts for nothing */
        CHECK(waits_for(7, BRIDGE_WAIT_HOME_NOT_KNOWN));
        if (way & 2u) {
            restart();
            system_blank_set(4);
        }
        names_zone(12, 2);
        pass();
        CHECK(has_own(7, receiver ? 3 : 4, c) && zone_at(7) != 2 && members_of(2) == 1);
        CHECK(controller_of(1) == c && controller_of(2) == c);
        CHECK(receiver || has_own(8, 3, 8));
    }
    /* A receiver that has not said what it is, nor paired here. */
    start();
    LIVE(4);
    pairs_as(7, "VA1234567897");
    is_a(7, "VA1234567897");
    system_blank_set(7);
    /* A thermostat in no zone holds nobody back once its document was seen. */
    LIVE(4, 6, 7);
    is_a(4, "BP1234567894");
    is_a(6, "RU1234567896");
    pass();
    CHECK(waits_for(7, BRIDGE_WAIT_HOME_NOT_KNOWN));
    SOURCE_DOCUMENT(6, 0x05, 0);
    pass();
    CHECK(has_own(7, 1, 4) && zone_at(6) == 0);
}

/* The owner is not refused: the number is not that of a zone which a controller heats, and that
 * controller keeps its document until the zone is known. */
static void test_by_hand_half_known(void) {
    for (unsigned way = 0; way < 4u; way++) {
        uint8_t z = 0;
        relayed   = true;
        start_half(1, 2, 3);
        port_gone &= ~((uint64_t)1 << 7);
        is_new(7, "VA1234567897");
        is_a(9, "VA1234567899"); /* what it is does not say where */
        CHECK_EQ(zone_config_create("Study", 7, &z), ZONE_CONFIG_OK);
        CHECK(z == 4 && controller_of(z) == 4 && zone_config_device_needs_get(7) == 0);
        pass();
        for (unsigned i = 0; i < 2u; i++) {
            CHECK_EQ(zone_config_device_needs_get(4), BRIDGE_DEVICE_NEEDS_REPORTS);
            CHECK(bridge_device_is_due(4) && !HEATS(1));
            if (way & 1u) {
                restart();
                pass();
            }
        }
        /* A zone that the owner gave up does not count, but that of the silent one still does. */
        CHECK_EQ(zone_config_device_set(2, 1), ZONE_CONFIG_OK);
        CHECK(bridge_zone_get(2) == NULL);
        CHECK_EQ(zone_config_device_needs_get(4), BRIDGE_DEVICE_NEEDS_REPORTS);
        if (way & 2u) {
            leaves(9, true);
        } else {
            names_zone(9, 3);
        }
        pass();
        CHECK_EQ(zone_config_device_needs_get(4), 0);
        CHECK(way & 2u ? HEATS(1, 4) : HEATS(1, 3, 4));
        CHECK((way & 2u) || controller_of(3) == 4);
        restart();
        CHECK((way & 2u) || controller_of(3) == 4);
        relayed = false;
    }
    /* Two in one zone, and the owner removes the one that is known. The controller hears that, as
     * nobody can tell that the other is there. When that one says so, the zone is back, but calls
     * no boiler until the owner says so. */
    relayed = true;
    start_half(1, 2, 2);
    is_a(9, "VA1234567899");
    leaves(2, true);
    pass();
    CHECK(bridge_zone_get(2) == NULL && zone_config_device_needs_get(4) == 0 && HEATS(1));
    names_zone(9, 2);
    pass();
    CHECK(zone_at(9) == 2 && controller_of(2) == BRIDGE_DEVICE_NONE);
    CHECK_EQ(zone_config_controller_set(2, 4), ZONE_CONFIG_OK);
    pass();
    CHECK(controller_of(2) == 4 && HEATS(1, 2));
    /* With all known, what the owner gave up holds nothing back. */
    start_half(1, 2, 7);
    leaves(9, true);
    CHECK_EQ(zone_config_device_set(2, 1), ZONE_CONFIG_OK);
    pass();
    CHECK_EQ(zone_config_device_needs_get(4), 0);
    CHECK(HEATS(1));
    /* One that has this bridge's document lost what it had of a server's. A device that comes to be
     * not known does not keep a change from it. */
    start_half(1, 2, 7);
    leaves(9, true);
    LIVE(1, 2, 4, 7);
    is_new(7, "VA1234567897");
    uint8_t own = 0;
    CHECK_EQ(zone_config_create("Study", 7, &own), ZONE_CONFIG_OK);
    pass();
    CHECK(HEATS(1, 2, own));
    LIVE(1, 2, 4, 7, 8);
    is_a(8, "VA1234567898");
    leaves(2, false); /* it is lost, and its zone stays */
    pass();
    CHECK(system_heats_zone(4, 2) && members_of(2) == 0);
    CHECK_EQ(zone_config_device_needs_get(4), 0);
    /* One that was reset has no zone to lose. */
    start_half(1, 2, 7);
    CHECK_EQ(zone_config_device_set(2, 1), ZONE_CONFIG_OK);
    CHECK_EQ(zone_config_device_needs_get(4), BRIDGE_DEVICE_NEEDS_REPORTS);
    system_blank_set(4);
    CHECK_EQ(zone_config_device_needs_get(4), 0);
    relayed = false;
}

/* The owner takes the last device out of a zone that a server had the receiver heat, while another
 * device does not say where it is, as a thermostat never does in a zone that a valve measures. The
 * receiver hears of it, or it could go on with the zone's last call for heat. */
static void test_given_up_half_known(void) {
    for (unsigned way = 0; way < 2u * 2u * 2u; way++) {
        relayed = true;
        start_half(1, 2, 2);
        if (way & 1u) {
            leaves(9, true);
            port_gone &= ~((uint64_t)1 << 6);
            is_a(6, "RU1234567896");
        } /* else 9 is silent */
        CHECK(system_heats_zone(4, 2));
        if (way & 2u) {
            leaves(2, true);
        } else {
            CHECK_EQ(zone_config_device_set(2, 1), ZONE_CONFIG_OK);
        }
        pass();
        CHECK(bridge_zone_get(2) == NULL && !system_heats_zone(4, 2));
        for (unsigned i = 0; i < 2u; i++) {
            CHECK(zone_config_device_needs_get(4) == 0 && bridge_device_is_due(4));
            if (way & 4u) {
                restart();
                pass();
            }
        }
        CHECK(HEATS(1));
        relayed = false;
    }
}

/* Who never names a heating zone, in a home that a server ran. */
static void test_pairing_never_names(void) {
    /* What the hot water is controlled from is in a zone as well, and may name that one later. The
     * receiver switches the water. */
    for (unsigned way = 0; way < 2u * 2u * 2u; way++) {
        const bool heats = way & 1u; /* the receiver's document was seen, with zone 2 */
        uint8_t    z     = 0;
        start();
        LIVE(4, 5, 11);
        is_a(4, "BP1234567894");
        is_a(5, "SU1234567895");
        is_a(11, "VA1234567811");
        names_zone(11, 1);
        number(4, 0x03, "h/7/c/1/act", 0x40A0, 0);
        if (heats) {
            SOURCE_DOCUMENT(4, 0x0D, 0, 0x0B, 1, 0x02, 2);
        }
        zone_config_boot();
        hot_water_report(4, 1);
        pairs_as(7, "VA1234567897");
        pass();
        CHECK(waits_for(7, BRIDGE_WAIT_HOME_NOT_KNOWN));
        hot_water_report(5, 1);
        CHECK_EQ(bridge_system_hot_water_control_get(), 5);
        if (way & 4u) {
            restart();
        }
        pass();
        CHECK(zone_at(5) == 0 && waits_for(7, BRIDGE_WAIT_HOME_NOT_KNOWN));
        if (way & 2u) {
            names_zone(5, 2);
            pass();
            CHECK(zone_at(5) == 2 && has_own(7, 3, 4) && controller_of(2) == 4);
        } else { /* it never does, so the owner ends it */
            CHECK_EQ(zone_config_create("Study", 7, &z), ZONE_CONFIG_OK);
            pass();
            CHECK(zone_at(7) == z && z != (heats ? 2 : 0));
            CHECK_EQ(system_heats_zone(4, 2), heats); /* and it keeps the document that has it */
            CHECK_EQ(zone_config_device_wait_get(7), BRIDGE_WAIT_NONE);
        }
    }
    /* These wait for the owner. A thermostat in a zone that a valve measures, whose document was
     * not seen: it reads the zone's, as one does that heats the zone and is not in it. */
    static const uint8_t held[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    for (unsigned way = 0; way < 2u * 3u; way++) {
        uint8_t z = 0;
        start();
        LIVE(4, 6, 11);
        is_a(4, "BP1234567894");
        is_a(6, "RU1234567896");
        is_a(11, "VA1234567811");
        names_zone(11, 1);
        zone_config_boot();
        pairs_as(7, "VA1234567897");
        for (unsigned i = 0; i < 20u; i++) {
            relayed = true;
            (void)get(6, "d/RU1234567896/config", held, -1);
            (void)get(6, "h/7/z/1/config", held, -1);
            relayed = false;
            pass();
        }
        if (way & 1u) {
            restart();
            pass();
        }
        CHECK(zone_at(6) == 0 && waits_for(7, BRIDGE_WAIT_HOME_NOT_KNOWN));
        for (uint8_t d = 0; d < BRIDGE_DEVICES_MAX; d++) {
            CHECK_EQ(zone_config_is_unplaced(d), d == 6u); /* and not the one that waits for it */
        }
        CHECK(!zone_config_is_unplaced(BRIDGE_DEVICE_NONE));
        if (way >> 1 == 0u) {
            CHECK_EQ(zone_config_device_set(6, 1), ZONE_CONFIG_OK);
        } else if (way >> 1 == 1u) {
            leaves(6, true);
        } else {
            CHECK_EQ(zone_config_create("Study", 7, &z), ZONE_CONFIG_OK);
        }
        pass();
        CHECK(z != 0 ? zone_at(7) == z : has_own(7, 2, 4));
        CHECK_EQ(zone_config_is_unplaced(6), z != 0);
        CHECK_EQ(zone_config_device_wait_get(7), BRIDGE_WAIT_NONE);
    }
    /* One whose kind is not known, here a receiver. Only the new device can be given its zone. */
    uint8_t z = 0;
    start();
    LIVE(4, 11);
    is_a(4, "BR1234567894");
    is_a(11, "VA1234567811");
    names_zone(11, 1);
    zone_config_boot();
    pairs_as(7, "VA1234567897");
    pass();
    CHECK(waits_for(7, BRIDGE_WAIT_HOME_NOT_KNOWN));
    CHECK_EQ(zone_config_device_set(4, 1), ZONE_CONFIG_UNKNOWN_KIND);
    CHECK_EQ(zone_config_create("Study", 7, &z), ZONE_CONFIG_OK);
    pass();
    CHECK(zone_at(7) == z && zone_config_device_wait_get(7) == BRIDGE_WAIT_NONE);
}

/* The board's list cannot be read as a new zone's devices are told: nobody measures there for a
 * moment. The next pass that can read it chooses again. */
static void test_measuring_list_late(void) {
    for (unsigned way = 0; way < 2u * 2u; way++) {
        uint8_t z = 0;
        start();
        pairs_as(4, "BP1234567894");
        if (way & 1u) {
            pairs_as(7, "VA1234567897");
        } else {
            port_gone &= ~((uint64_t)1 << 7);
            is_new(7, "VA1234567897");
            CHECK_EQ(zone_config_create("Study", 7, &z), ZONE_CONFIG_OK);
        }
        pass();
        z = zone_at(7);
        CHECK(z != 0 && bridge_zone_get(z)->measuring == 7);
        port_gone |= (uint64_t)1 << 7;
        pass();
        pass();
        CHECK_EQ(bridge_zone_get(z)->measuring, BRIDGE_DEVICE_NONE);
        if (way & 2u) {
            restart();
        }
        port_gone &= ~((uint64_t)1 << 7);
        pass();
        CHECK(zone_at(7) == z && bridge_zone_get(z)->measuring == 7 && bridge_device_is_due(7));
        CHECK_EQ(zone_config_device_needs_get(7), 0);
    }
    /* Not in a zone of a server's. */
    start();
    cloud_zone_write(1, 1, 0);
    (void)zone_measuring_set(1, BRIDGE_DEVICE_NONE);
    zone_config_boot();
    pass();
    CHECK(bridge_zone_get(1)->measuring == BRIDGE_DEVICE_NONE && zone_config_due_get() == 0);
}

/* A home that this bridge alone has set up never waits for that: whatever happened to a device, and
 * whether it has spoken. */
static void test_pairing_own_home(void) {
    /* But for one that was handed the network's key and never took it. It is in the board's list,
     * with no report that it paired, and nobody can tell it from a silent one of a server's. */
    for (unsigned again = 0; again < 2u; again++) {
        start();
        LIVE(4);
        pairs_as(4, "BP1234567894");
        pairs_as(10, "VA1234567810");
        pass();
        port_gone &= ~((uint64_t)1 << 9);
        pairs_as(11, "VA1234567811");
        pass();
        if (again) {
            restart();
            pass();
        }
        CHECK(waits_for(11, BRIDGE_WAIT_HOME_NOT_KNOWN));
        leaves(9, true);
        pass();
        CHECK(has_own(11, 2, 4));
    }
    for (unsigned again = 0; again < 2u; again++) {
        uint8_t z = 0;
        start();
        LIVE(4);
        pairs_as(4, "BP1234567894");
        pairs(10);                    /* waits, and has said nothing */
        pairs_as(11, "RU1234567811"); /* a spare thermostat, then in the owner's zone */
        pairs_as(12, "VA1234567812");
        pairs_as(13, "VA1234567813");
        pairs_as(14, "VA1234567814");
        pairs(15);
        pass();
        CHECK(has_own(11, 1, 4) && has_own(14, 4, 4));
        CHECK_EQ(zone_config_device_set(12, zone_at(11)), ZONE_CONFIG_OK); /* its zone goes */
        leaves(13, true);                                                  /* removed */
        leaves(14, false);                                                 /* lost */
        leaves(15, true);
        pass();
        if (again) {
            restart();
            pass();
        }
        pairs_as(20, "VA1234567820");
        pass();
        CHECK(zone_at(20) != 0 && controller_of(zone_at(20)) == 4);
        CHECK(waits_for(10, BRIDGE_WAIT_NOT_KNOWN));
        is_new(10,
               "VA1234567810"); /* the home's number waits for these: a server may have set one */
        is_new(4, "BP1234567894");
        is_new(11, "RU1234567811");
        pass();
        CHECK(zone_at(10) != 0);
        CHECK_EQ(zone_config_device_needs_get(4) & BRIDGE_DEVICE_NEEDS_REPORTS, 0);
        /* One waits, as there are two controllers: it does not keep the owner from anything. */
        pairs_as(5, "BP1234567895");
        pairs_as(21, "VA1234567821");
        pass();
        if (again) {
            restart();
            pass();
        }
        CHECK(waits_for(21, BRIDGE_WAIT_CONTROLLERS));
        CHECK_EQ(zone_config_create("Hall", 21, &z), ZONE_CONFIG_OK);
        CHECK_EQ(zone_config_device_needs_get(21) & BRIDGE_DEVICE_NEEDS_REPORTS, 0);
    }
}

/* Ten zones of a server's, and it is not known whose they are, as the receiver's document was not
 * seen and a device has not said what it is. They may all be the receiver's. */
static void test_pairing_full_unknown(void) {
    char serial[20];
    for (unsigned way = 0; way < 8u; way++) {
        const uint8_t n    = way & 1u ? 10 : 9;
        const bool    late = way & 2u; /* the receiver says what it is after the valve paired */
        start();
        LIVE(4, 40);
        if (!late) {
            is_a(4, "BP1234567894");
        }
        for (uint8_t d = 10; d < 10u + n; d++) {
            port_gone &= ~((uint64_t)1 << d);
            snprintf(serial, sizeof serial, "VA12345678%02u", d);
            is_a(d, serial);
            cloud_zone_write(d, (uint8_t)(d - 9u), 0);
        }
        zone_config_boot();
        pass();
        pairs(40); /* it may be a second controller */
        pairs_as(7, "VA1234567897");
        pass();
        if (late) {
            CHECK(waits_for(7, BRIDGE_WAIT_HOME_NOT_KNOWN));
            if (way & 4u) {
                restart();
            }
            is_a(4, "BP1234567894");
            pass();
        } else if (way & 4u) {
            restart();
            pass();
        }
        uint8_t dev;
        CHECK_EQ(zone_config_controller_get(1, &dev), ZONE_CONFIG_CONTROLLER_NOT_KNOWN);
        CHECK(n == 10u ? waits_for(7, BRIDGE_WAIT_CONTROLLER_FULL) : has_own(7, 10, 4));
        CHECK_EQ(zone_config_question_get(&dev), 0);
        is_new(40, "VA1234567840"); /* it is none */
        pass();
        CHECK_EQ(controller_of(1), 4);
        CHECK(waits_for(n == 10u ? 7 : 40, BRIDGE_WAIT_CONTROLLER_FULL));
    }
}

/* The board's list cannot be read, or does not say yet that a device is back. */
static void test_pairing_list_late(void) {
    /* For a pass, while it waits. */
    for (unsigned again = 0; again < 2u; again++) {
        start();
        LIVE(4, 5);
        is_new(4, "BP1234567894");
        is_new(5, "BP1234567895");
        pairs_as(6, "VA1234567896");
        pass();
        CHECK(waits_for(6, BRIDGE_WAIT_CONTROLLERS));
        port_gone |= 1u << 6;
        pass();
        CHECK(waits_for(6, BRIDGE_WAIT_NONE) && record_is(0xFF, 1u << 6, 0));
        port_gone &= ~((uint64_t)1 << 6);
        if (again) {
            restart();
        }
        pass();
        CHECK(waits_for(6, BRIDGE_WAIT_CONTROLLERS));
        leaves(5, true);
        pass();
        CHECK(has_own(6, 1, 4) && record_is(0xFF, 0, 1));
    }
}

#ifndef ZONE_CONFIG_MAIN /* test_zone_random.c has its own */
#define ZONE_CONFIG_MAIN main
#endif
int ZONE_CONFIG_MAIN(void) {
    test_who_measures_next();
    test_receiver_and_thermostat();
    test_new_thermostat();
    test_controls_no_more();
    test_interface_that_drives_nothing();
    test_measured_and_controls();
    test_measures_no_more();
    test_receiver_joins();
    test_told_when_back();
    test_too_many_thermostats();
    test_eleventh_controller();
    test_records_of_many();
    test_heats_of_many();
    test_many_at_random();
    test_measuring_moves_out();
    test_kept_for_later();
    test_all_needs();
    test_links_of_reset();
    test_slot_is_anothers();
    test_hot_circuit();
    test_heats_none();
    test_wall_takes_zone();
    test_wall_goes_again();
    test_empty_zone_changes_hands();
    test_given_back();
    test_wall_in_unused_zone();
    test_emptied_then_lost();
    test_late_thermostat();
    test_hot_water_of_sensor();
    test_circuit_numbers();
    test_unknown_is_removed();
    test_last_is_lost();
    test_wall_back();
    test_ten_and_move();
    test_schedule_goes();
    test_from_nothing();
    test_device_document();
    test_offsets_first();
    test_number_first();
    test_told_together();
    test_emptied_not_known();
    test_sensor_wall_lost();
    test_deleted_not_known();
    test_silent_measures();
    test_moved_then_sensor();
    test_measuring_has_read();
    test_wired_after_all();
    test_measuring_back();
    test_number_of_silent();
    test_refused();
    test_wall();
    test_wall_removed();
    test_wall_new();
    test_held();
    test_settings();
    test_offset_after();
    test_receiver();
    test_receiver_removed();
    test_receiver_lost();
    test_receiver_back();
    test_controller_choice();
    test_unknown_kind();
    test_measuring_lost();
    test_dead_valve();
    test_receiver_owed();
    test_slot_of_lost();
    test_two_relays();
    test_slot_taken();
    test_controller();
    test_old_reports();
    test_tell();
    test_kept();
    test_page();
    test_two_controllers();
    test_held_alone();
    test_not_known_alone();
    test_server_memory();
    test_choice_stands();
    test_controller_missing_at_start();
    test_measuring_replaced();
    test_wired_put_right();
    test_eleventh_zone();
    test_first_controller();
    test_question();
    test_question_of_a_lost_home();
    test_question_of_several();
    test_question_moves_on();
    test_question_no_holds();
    test_question_beside_a_lost_one();
    test_question_of_a_free_place();
    test_question_not_of_a_server();
    test_question_of_a_thermostat();
    test_question_ten();
    test_pairing();
    test_pairing_taken_over();
    test_pairing_thermostat();
    test_pairing_full();
    test_pairing_names();
    test_pairing_several();
    test_pairing_no_place();
    test_pairing_no_zone();
    test_pairing_again();
    test_pairing_slot();
    test_pairing_new();
    test_pairing_record();
    test_pairing_older_image();
    test_pairing_power_cut();
    test_pairing_and_question();
    test_pairing_half_known();
    test_pairing_nothing_seen();
    test_by_hand_half_known();
    test_given_up_half_known();
    test_pairing_never_names();
    test_measuring_list_late();
    test_pairing_own_home();
    test_pairing_full_unknown();
    test_pairing_list_late();
    test_records();
    test_zone_goes();
    test_needs_zone();
    test_zone_limits();
    test_water_none();
    test_water_stays();
    test_hot_water_from_zone();
    test_hot_water_from_wall();
    test_hot_water_name();
    test_hot_water_two_walls();
    test_hot_water_both();
    test_no_hot_water();
    test_no_hot_water_adopted();
    test_hot_water_lost();
    test_number_of_gone();
    return TEST_REPORT("test_zone_config");
}
