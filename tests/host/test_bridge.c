/* Host test for the bridge framework as a whole (bridge/include/bridge_network.h), on a
 * board made of plain RAM (bridge/include/board_interface.h): nothing else of the
 * bridge is linked. Built beside a server and with none (tests/host/Makefile). */
#include "coap.h"
#include "bridge_network.h"
#include "bridge_internal.h"
#include "board_interface.h"
#include "bridge_server.h"
#include "bridge.h"
#include "config/config_status.h"
#include "config_page.h"
#include "core/core.h"
#include "model/device_slot.h"
#include "model/system.h"
#include "model/zone.h"
#if BRIDGE_COORDINATOR
#include "config/config_access.h"
#include "coordinator/zone_config.h"
#include "storage/schedule_store.h"
#endif
#if BRIDGE_COORDINATOR
#include "messaging/exchange.h"
#endif

#include "bridge_records.h"
#include "test.h"

#include <stdarg.h>
#include <stdlib.h>

/* --- The board ---------------------------------------------------------------- */
static uint8_t record[BOARD_RECORD_UNITS * BOARD_FLASH_UNIT];
static uint8_t schedules[BOARD_SCHEDULES_UNITS * BOARD_FLASH_UNIT];
/* Only the units that are in use, as this runs on an ESP32 too. NULL: blank. */
static uint8_t *protocols[BOARD_PROTOCOL_UNITS];
static bool confirmed = true; /* the image is not on trial */
static int  opened    = -1; /* the area open for writes */

static uint8_t *protocol_unit(unsigned u) {
    CHECK(u < BOARD_PROTOCOL_UNITS);
    if (protocols[u] == NULL) {
        protocols[u] = malloc(BOARD_FLASH_UNIT);
        CHECK(protocols[u] != NULL);
        memset(protocols[u], 0xFF, BOARD_FLASH_UNIT);
    }
    return protocols[u];
}
static bool protocols_are_blank(unsigned first) {
    for (unsigned u = first; u < BOARD_PROTOCOL_UNITS; u++) {
        if (protocols[u] != NULL) {
            return false;
        }
    }
    return true;
}

static uint8_t *area(enum board_area a, uint32_t off, size_t n) {
    if (a == BOARD_AREA_PROTOCOL) {
        CHECK(off % BOARD_FLASH_UNIT + n <= BOARD_FLASH_UNIT);
        return protocol_unit(off / BOARD_FLASH_UNIT) + off % BOARD_FLASH_UNIT;
    }
    const size_t size = a == BOARD_AREA_RECORD ? sizeof record : sizeof schedules;
    CHECK(off <= size && n <= size - off);
    CHECK(BRIDGE_COORDINATOR || a == BOARD_AREA_RECORD);
    return (a == BOARD_AREA_RECORD ? record : schedules) + off;
}
void board_flash_open(enum board_area a) {
    CHECK_EQ(opened, -1);
    opened = (int)a;
}
void board_flash_close(enum board_area a) {
    CHECK_EQ(opened, a);
    opened = -1;
}
bool board_flash_read(enum board_area a, uint32_t off, uint8_t *dst, size_t n) {
    if (a == BOARD_AREA_PROTOCOL && off / BOARD_FLASH_UNIT < BOARD_PROTOCOL_UNITS
        && protocols[off / BOARD_FLASH_UNIT] == NULL) {
        memset(dst, 0xFF, n);
        return true;
    }
    memcpy(dst, area(a, off, n), n);
    return true;
}
bool board_flash_program(enum board_area a, uint32_t off, const uint8_t *src, size_t n) {
    uint8_t *p = area(a, off, n);
    CHECK(opened == (int)a && n <= BOARD_FLASH_XFER && off % BOARD_FLASH_XFER == 0);
    for (size_t i = 0; i < n; i++) {
        CHECK_EQ(p[i], 0xFF);
        p[i] = src[i];
    }
    return true;
}
bool board_image_is_confirmed(void) {
    return confirmed;
}
bool board_flash_erase(enum board_area a, unsigned unit) {
    CHECK_EQ(opened, a);
    if (a == BOARD_AREA_PROTOCOL) {
        CHECK(unit < BOARD_PROTOCOL_UNITS);
        free(protocols[unit]);
        protocols[unit] = NULL;
        return true;
    }
    memset(area(a, unit * BOARD_FLASH_UNIT, BOARD_FLASH_UNIT), 0xFF, BOARD_FLASH_UNIT);
    return true;
}

static int locked;
void       board_lock(void) {
    CHECK_EQ(locked++, 0);
}
void board_unlock(void) {
    CHECK_EQ(--locked, 0);
}

/* The device in slot n has the address ...:00:<n>, or :01:<n> once the slot
 * went to another. */
static struct {
    bool               used;
    struct board_device d;
} list[64];
static void device(uint8_t slot, uint8_t which, bool gen) {
    const uint8_t iid[8] = {0x02, 0x1B, 0xC5, 0xFF, 0xFE, 0x00, which, slot};
    memset(&list[slot], 0, sizeof list[slot]);
    memcpy(list[slot].d.iid, iid, 8);
    list[slot].used  = true;
    list[slot].d.gen = gen;
}
static bool list_ready;
bool board_device_get(unsigned slot, struct board_device *out) {
    CHECK(slot < 64u);
    *out = list[slot].d;
    return list[slot].used;
}
void board_device_serial_set(unsigned slot, const uint8_t iid[8], const uint8_t serial[8]) {
    CHECK_MEM(list[slot].d.iid, iid, 8);
    memcpy(list[slot].d.serial, serial, 8);
}

/* The board takes a removal, and does it a moment later. */
static bool leave_full;
static int  leaving = -1;
bool        board_device_remove(const uint8_t iid[8]) {
    for (int i = 0; !leave_full && i < 64; i++) {
        if (list[i].used && memcmp(list[i].d.iid, iid, 8) == 0) {
            leaving = i;
        }
    }
    return !leave_full;
}

static struct {
    unsigned n;
    bool     full;
    uint8_t  iid[8], b[BOARD_SEND_MAX];
    size_t   len;
    uint16_t udp_port;
} sent;
bool board_message_send(const uint8_t iid[8], uint16_t udp_port, const uint8_t *coap, size_t len) {
    CHECK(len <= BOARD_SEND_MAX);
    if (sent.full) {
        return false;
    }
    sent.n++;
    memcpy(sent.iid, iid, 8);
    memcpy(sent.b, coap, len);
    sent.len      = len;
    sent.udp_port = udp_port;
    return true;
}
/* The devices' messages, as they wait at the board: one at most. */
static struct board_uplink waiting;
static bool                has_waiting;
bool board_uplink_peek(struct board_uplink *out) {
    *out = waiting;
    return has_waiting;
}
void board_uplink_pop(void) {
    CHECK(has_waiting);
    has_waiting = false;
}
bool        board_devices_is_ready(void) {
    return list_ready;
}
static bool network_up = true;
bool        board_network_is_active(void) {
    return network_up;
}
static struct bridge_joiner joiner;
static bool                 has_joiner;
bool                        board_joiner_peek(struct bridge_joiner *out) {
    *out = joiner;
    return has_joiner;
}
void board_joiner_pop(void) {
    CHECK(has_joiner);
    has_joiner = false;
}
static int lent;
void      *board_memory_borrow(size_t n) {
    lent++;
    return malloc(n);
}
void board_memory_give_back(void *p) {
    lent--;
    free(p);
}
#if !BRIDGE_COORDINATOR
/* The server's connection. */
static struct {
    unsigned n;
    bool     full;
    uint8_t  ipv6[16], b[BOARD_SEND_MAX];
    size_t   len;
    uint16_t udp_port;
} served;
static bool serve(const uint8_t ipv6[16], uint16_t udp_port, const uint8_t *coap, size_t len) {
    CHECK(len <= BOARD_SEND_MAX);
    if (served.full) {
        return false;
    }
    served.n++;
    memcpy(served.ipv6, ipv6, 16);
    memcpy(served.b, coap, len);
    served.len      = len;
    served.udp_port = udp_port;
    return true;
}
static bool told_to_wait;
static bool wait_for(const uint8_t ipv6[16]) {
    CHECK_EQ(ipv6[0], 0xFE);
    return told_to_wait;
}
static const struct bridge_server connection = {.send = serve, .must_wait = wait_for};
#endif
void board_random_get(uint8_t *out, size_t n) {
    static uint8_t next;
    while (n-- > 0) {
        *out++ = next++;
    }
}

static char     logged[8192];
static unsigned lines(const char *what) {
    unsigned n = 0;
    for (const char *p = logged; (p = strstr(p, what)) != NULL; p++) {
        n++;
    }
    return n;
}
void board_log_write(const char *line) {
    const size_t at = strlen(logged);
    CHECK(strchr(line, '\n') == NULL && strlen(line) + 1u < 192u);
    /* Nothing private is ever logged. */
    CHECK(strstr(line, "123456789") == NULL && strstr(line, "424242") == NULL);
    snprintf(logged + at, sizeof logged - at, "%s\n", line);
}
uint32_t bridge_update_begin(uint32_t now_ms) {
    (void)now_ms;
    return 0;
}
bool bridge_update_is_held(uint32_t ticket) {
    (void)ticket;
    return false;
}
bool bridge_update_block(uint32_t ticket, uint32_t now_ms, uint32_t num, bool more, const uint8_t *data, size_t len, bool signed_in) {
    (void)ticket, (void)now_ms, (void)num, (void)more, (void)data, (void)len, (void)signed_in;
    return false;
}
bool bridge_update_result_take(uint32_t ticket, enum bridge_update_result *rc, char *why, size_t cap) {
    (void)ticket, (void)rc, (void)why, (void)cap;
    return false;
}
void bridge_info_get(struct bridge_info *out) {
    *out = (struct bridge_info){.build = "abc1234", .server = "in a test"};
}

/* --- Messages ----------------------------------------------------------------- */
static uint8_t msg[256];
static size_t  msg_len;

/* Options: the path "a/b", a query or NULL; the body as pairs of tag and
 * value, one byte each (two from 0x100), up to a tag of 0. */
static void make(uint8_t code, const char *path, const char *query, ...) {
    struct coap_writer w;
    uint8_t            body[64];
    size_t             n = 0;
    char               p[64];
    va_list            ap;
    coap_begin(&w, msg, sizeof msg, COAP_CON, code, 0x1234, (const uint8_t *)"\x0A\x0B", 2);
    snprintf(p, sizeof p, "%s", path);
    for (char *s = strtok(p, "/"); s; s = strtok(NULL, "/")) {
        coap_option(&w, COAP_OPT_URI_PATH, s, strlen(s));
    }
    if (query) {
        coap_option(&w, 15, query, strlen(query));
    }
    va_start(ap, query);
    for (int tag; (tag = va_arg(ap, int)) != 0;) {
        const int     v    = va_arg(ap, int);
        const uint8_t b[2] = {(uint8_t)(v >> 8), (uint8_t)v};
        const size_t  k    = v >= 0x100 ? 2u : 1u;
        CHECK(tlv_put(body, sizeof body, &n, (uint16_t)tag, b + 2u - k, k));
    }
    va_end(ap);
    if (n) {
        coap_payload(&w, body, n);
    }
    CHECK(!w.overflow);
    msg_len = w.len;
}
static void address(uint8_t a[16], uint8_t slot) {
    memset(a, 0, 16);
    a[0] = 0xFE;
    a[1] = 0x80;
    memcpy(a + 8, list[slot].d.iid, 8);
}
#define UDP_PORT 40001u
/* One pass with this message. False if it still waits. */
static bool take(const uint8_t a[16], uint16_t port, const uint8_t *coap, size_t len, uint32_t ms) {
    waiting = (struct board_uplink){.udp_port = port, .coap = coap, .len = len};
    memcpy(waiting.ipv6, a, 16);
    has_waiting = true;
    bridge_uplink_poll(ms);
    const bool taken = !has_waiting;
    has_waiting      = false;
    return taken;
}
/* A device's message. With a server, true if it was kept from it. */
static bool up(uint8_t slot, uint32_t ms) {
    uint8_t a[16];
    address(a, slot);
#if BRIDGE_COORDINATOR
    CHECK(take(a, UDP_PORT, msg, msg_len, ms));
    return false;
#else
    const unsigned n = served.n;
    CHECK(take(a, UDP_PORT, msg, msg_len, ms));
    if (served.n == n) {
        return true;
    }
    CHECK(served.n == n + 1u && served.len == msg_len && served.udp_port == UDP_PORT);
    CHECK_MEM(served.b, msg, msg_len);
    CHECK_MEM(served.ipv6, a, 16);
    return false;
#endif
}
static void down(uint8_t slot) {
    uint8_t a[16];
    address(a, slot);
#if BRIDGE_COORDINATOR
    exchange_downlink_receive(a, msg, msg_len); /* as an answer of its own is read */
#else
    const unsigned n = sent.n;
    CHECK(bridge_server_receive(a, 1234, msg, msg_len));
    CHECK(sent.n == n + 1u && sent.len == msg_len && sent.udp_port == 1234u);
    CHECK_MEM(sent.b, msg, msg_len);
    CHECK_MEM(sent.iid, a + 8, 8);
#endif
}
#if BRIDGE_SEND
/* The device confirms the last message sent to it. */
static bool confirm(uint8_t slot, uint32_t ms) {
    struct coap_msg m;
    CHECK(coap_parse(sent.b, sent.len, &m) && m.type == COAP_CON);
    CHECK_MEM(sent.iid, list[slot].d.iid, 8);
    msg[0]  = 0x60;
    msg[1]  = 0x44;
    msg[2]  = (uint8_t)(m.mid >> 8);
    msg[3]  = (uint8_t)m.mid;
    msg_len = 4;
    return up(slot, ms);
}
#endif
/* Slot 3's valve owns zone 5, on at 20 C. */
static void zone_5(uint32_t ms) {
    make(COAP_PUT, "h/424242/z/5/act", NULL, 0x40A0, 10, 0);
    CHECK(!up(3, ms));
    make(COAP_PUT,
         "z/s",
         "id=5",
         0x6160,
         1,
         0x6180,
         0,
         0x6020,
         1,
         0x61E0,
         1,
         0x6200,
         2000,
         0x6240,
         0,
         0x62E0,
         0,
         0);
    down(3);
}

/* --- Tests -------------------------------------------------------------------- */
static uint32_t ms = 0xFFFFFFFFu - 100000u; /* 100 s before the uptime starts again */

static void polls(uint32_t for_ms) {
    for (uint32_t i = 0; i < for_ms; i += 250u) {
        ms += 250u;
        bridge_poll(ms);
        if (bridge_flash_is_due(ms)) {
            bridge_flash_run(ms);
        }
    }
}

static void test_boot(void) {
    memset(record, 0xFF, sizeof record);
    memset(schedules, 0xFF, sizeof schedules);
    CHECK(!bridge_kvs_is_ready());
    bridge_flash_boot(true);
    CHECK(bridge_kvs_is_ready() && lines("no record in the flash") == 1);
    bridge_boot();
    CHECK_EQ(lines("the last run loaded"), 0);
    CHECK(!bridge_device_drives_get(0));
}

#if !BRIDGE_COORDINATOR
/* Every message goes on with the bytes it came with, whatever the framework
 * makes of it. */
static void test_relay(void) {
    uint8_t  a[16];
    uint32_t r = 1;
    device(5, 0, false);
    address(a, 5);
    make(COAP_PUT, "d/VA1234567890/sen", NULL, 0x012D, 2153, 0);
    CHECK(up(5, ms) && served.n == 0); /* no server set: it goes no further */
    bridge_server_set(&connection);
    CHECK(!up(5, ms) && served.n == 1);

    /* Full either way: the caller is told, and nothing is lost by it. */
    served.full = sent.full = true;
    CHECK(!take(a, UDP_PORT, msg, msg_len, ms));
    CHECK(!bridge_server_receive(a, 0, msg, msg_len));
    served.full = sent.full = false;
    CHECK(!up(5, ms));
    down(5);

    /* Anything at all, up to the longest, both ways. */
    static uint8_t any[BOARD_SEND_MAX], was[BOARD_SEND_MAX];
    for (unsigned k = 0; k < 4000u; k++) {
        const size_t   n    = k < BOARD_SEND_MAX ? k + 1u : 1u + r % BOARD_SEND_MAX;
        const uint16_t port = (uint16_t)(r >> 8);
        for (size_t i = 0; i < n; i++) {
            r      = r * 1103515245u + 12345u;
            any[i] = (uint8_t)(r >> 16);
        }
        if (n > 4u) {
            any[0] = (uint8_t)(0x40u | (any[0] & 0x32u)); /* mostly CoAP */
        }
        memcpy(was, any, n);
        CHECK(take(a, port, any, n, ms));
        CHECK(served.len == n && served.udp_port == port && memcmp(served.b, was, n) == 0);
        CHECK(bridge_server_receive(a, port, any, n));
        CHECK(sent.len == n && sent.udp_port == port && memcmp(sent.b, was, n) == 0);
        CHECK(memcmp(any, was, n) == 0);
    }
    list[5].used = false;
}
#endif

#if !BRIDGE_COORDINATOR
/* Devices of the list are the home's once it can be read, others once heard. */
static void test_home(void) {
    uint8_t a[16], b[16];
    device(10, 3, false);
    device(11, 3, false);
    address(a, 10);
    address(b, 11);
    list[10].used = list[11].used = false; /* the board gives none until it is ready */
    make(COAP_GET, "z", NULL, 0);
    const unsigned n = sent.n;
    CHECK(!bridge_server_receive(a, 0, msg, msg_len));
    list_ready = list[10].used = true;
    CHECK(bridge_server_receive(a, 0, msg, msg_len) && sent.n == n + 1u);
    CHECK(!bridge_server_receive(b, 0, msg, msg_len) && sent.n == n + 1u);
    list[11].used = true; /* the radio task lists it before its message gets here */
    CHECK(take(b, UDP_PORT, msg, msg_len, ms));
    CHECK(bridge_server_receive(b, 0, msg, msg_len) && sent.n == n + 2u);
    b[0] = 0x20; /* not a device's address */
    CHECK(!bridge_server_receive(b, 0, msg, msg_len) && sent.n == n + 2u);
    list[10].used = list[11].used = false;
}

/* The server's rule holds a device's messages, 10 s at most. */
static void test_wait(void) {
    uint8_t a[16];
    device(5, 0, false);
    address(a, 5);
    make(COAP_GET, "z", NULL, 0);
    unsigned n   = served.n;
    told_to_wait = true;
    CHECK(take(a, UDP_PORT, msg, msg_len, ms) && served.n == n && lent == 1);
    told_to_wait = false;
    bridge_uplink_poll(ms + 100u);
    CHECK(served.n == n + 1u && lent == 0 && served.len == msg_len);
    CHECK_EQ(served.udp_port, UDP_PORT);
    CHECK_MEM(served.b, msg, msg_len);
    CHECK_MEM(served.ipv6, a, 16);
    CHECK_EQ(lines("held 100 ms: goes on"), 1);
    told_to_wait = true;
    CHECK(take(a, UDP_PORT, msg, msg_len, ms));
    bridge_uplink_poll(ms + 9999u);
    CHECK_EQ(served.n, n + 1u);
    bridge_uplink_poll(ms + 10000u);
    CHECK(served.n == n + 2u && lent == 0);
    told_to_wait = false;
    list[5].used = false;
}
#endif

/* A device is known by its slot; when the slot goes to another device,
 * nothing of the first one stays. */
static void test_devices(void) {
    device(3, 0, false);
    device(4, 0, false);
    list[4].d.removed = true;
    make(COAP_PUT, "d/VA1234567890/sen", NULL, 0x012D, 2153, 0);
    CHECK(!up(3, ms));
    CHECK(!up(4, ms)); /* removed: not read */
    CHECK(bridge_device_get(3)->kind == BRIDGE_KIND_VALVE && bridge_device_get(3)->temp_c100 == 2153);
    CHECK_EQ(bridge_device_get(4)->kind, BRIDGE_KIND_NONE);
    CHECK(bridge_device_is_present(3) && !bridge_device_is_present(4) && !bridge_device_is_present(5));
    char sn[BRIDGE_SERIAL_MAX];
    CHECK(bridge_device_serial_get(3, sn, sizeof sn) && strcmp(sn, "VA1234567890") == 0);

    /* The offline schedule enable is logged at first sight and at a change. */
    static const int on[] = {0, 0, 1, 1};
    for (unsigned i = 0; i < 4u; i++) {
        make(COAP_PUT, "d/config", NULL, 0x02B3, on[i], 0);
        down(3);
        CHECK_EQ(lines("device 3 (zone 0): offline schedules (02b3)"), 1u + i / 2u);
    }

    device(3, 1, true);
    make(COAP_PUT, "d/VA9876543210/err", NULL, 0x01A3, 0, 0);
    CHECK(!up(3, ms));
    CHECK_EQ(bridge_device_get(3)->temp_c100, 0);
    CHECK(bridge_device_serial_get(3, sn, sizeof sn) && strcmp(sn, "VA9876543210") == 0);
    make(COAP_PUT, "d/config", NULL, 0x02B3, 1, 0);
    down(3);
    CHECK_EQ(lines("device 3 (zone 0): offline schedules (02b3) on"), 2);
}

/* A command goes to the zone's owner, again after 10 s without an answer,
 * also when the uptime starts again meanwhile. */
static void test_command(void) {
    zone_5(ms);
    CHECK(bridge_zone_get(5) != NULL && bridge_zone_get(5)->target_c100 == 2000);
    polls(ms > 0x80000000u ? 0xFFFFFFFFu - ms - 3000u : 0); /* 3 s before it does */
    CHECK(ms > 0xFFFFFFFFu - 4000u);
    sent.n = 0;
#if BRIDGE_SEND
    CHECK(bridge_command_send(5, BRIDGE_COMMAND_TARGET, 2100));
    CHECK_EQ(sent.n, 1);
    polls(8000);
    CHECK_EQ(sent.n, 1);
    polls(4000);
    CHECK(ms < 20000u && sent.n == 2);
#if BRIDGE_COORDINATOR
    confirm(3, ms);
#else
    CHECK(confirm(3, ms));  /* the framework's own: not relayed */
    CHECK(!confirm(3, ms)); /* nobody waits for this one */
#endif
    polls(60000);
    CHECK_EQ(sent.n, 2);
    CHECK_EQ(bridge_zone_get(5)->target_c100, 2100);
    CHECK_EQ(lines("command 0 value 2100: pushed"), 1);
#else
    CHECK(!bridge_command_send(5, BRIDGE_COMMAND_TARGET, 2100));
    polls(72000);
    CHECK(sent.n == 0 && bridge_zone_get(5)->target_c100 == 2000);
    CHECK_EQ(lines("command 0 value 2100 refused"), 1);
#endif
    bridge_minute_log();
#if BRIDGE_COORDINATOR
    CHECK_EQ(lines("coord: 60 s: sign-ins 0"), 1);
    CHECK_EQ(lines("own commands 1;"), BRIDGE_SEND ? 1 : 0);
#else
    CHECK_EQ(lines("kept from the server 1"), BRIDGE_SEND ? 1 : 0);
#endif
}

#if BRIDGE_COORDINATOR
/* Nothing goes to a device that is not the home's: it is once it is heard or
 * has paired. */
static void test_new_device(void) {
    device(9, 2, false);
    list[9].used = false; /* listed by the radio task when it is handed the key */
    memset(&joiner, 0x5A, sizeof joiner);
    address(joiner.ipv6, 9);
    sent.n = 0;
    CHECK(!core_message_send(list[9].d.iid, 0, (const uint8_t *)"abcd", 4) && sent.n == 0);
    has_joiner   = true;
    list[9].used = true;
    bridge_uplink_poll(ms);
    CHECK(!has_joiner && lines("a device has paired") == 1);
    CHECK(core_message_send(list[9].d.iid, 0, (const uint8_t *)"abcd", 4) && sent.n == 1);
    list[9].used = false;
}

/* With no server every request is answered here. */
static void test_answers(void) {
    struct coap_msg m;
    uint32_t        t;
    sent.n = 0;
    make(COAP_GET, "time", NULL, 0);
    CHECK(!up(3, ms) && sent.n == 0 && !bridge_clock_get(ms, &t)); /* not known yet */
    CHECK(!bridge_clock_set(1000u, ms) && !bridge_time_is_known());
    CHECK(bridge_clock_set(1800000000u, ms) && bridge_time_is_known());
    CHECK(bridge_clock_get(ms + 5000u, &t) && t == 1800000005u);
    make(COAP_GET, "time", NULL, 0);
    CHECK(!up(3, ms) && sent.n == 1);
    CHECK(coap_parse(sent.b, sent.len, &m) && m.type == COAP_ACK && m.code == COAP_CONTENT
          && m.mid == 0x1234 && m.payload_len == 5);
    CHECK_MEM(sent.iid, list[3].d.iid, 8);
    make(COAP_GET, "d/VA9876543210/none", NULL, 0);
    CHECK(!up(3, ms) && sent.n == 2 && lines("NOT KNOWN: code 0.01 d/*/none") == 1);
    sent.full = true;
    make(COAP_GET, "time", NULL, 0);
    CHECK(!up(3, ms));
    sent.full = false;
    msg_len   = 2;
    CHECK(!up(3, ms) && lines("is not CoAP (2 bytes)") == 1);
    logged[0] = '\0';
    bridge_minute_log();
    CHECK(lines("time 2 (not known yet 1)") == 1 && lines("(queue full) 1") == 1);
}

/* A schedule is written, and what it says goes to the zone's owner. */
static void test_schedule(void) {
    uint8_t s[5] = {0x7F, 1};
    CHECK_EQ(bridge_time_zone_set("UTC0", ms), BRIDGE_OK);
    bridge_schedule_block_put(s + 2, 0, 180);
    CHECK_EQ(bridge_schedule_set(5, s, sizeof s), BRIDGE_OK);
    CHECK(bridge_flash_is_due(ms));
    logged[0] = '\0';
    polls(5000);
    CHECK_EQ(lines("schedules: record written"), 1);
    CHECK(
        lines(BRIDGE_SEND ? "0.01 C 1800: written to the zone's owner" : "0.01 C 1800: not sent")
        >= 1);
    char text[PAGE_PIECE_MAX];
    CHECK_EQ(config_status_text(text), strlen(text));
    CHECK(strstr(text, "\"firmware\":\"abc1234\"") && strstr(text, "\"schedules\":\"running\""));
}
#endif

static bool is_blank(const uint8_t *p, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (p[i] != 0xFF) {
            return false;
        }
    }
    return true;
}

/* What was learned is in the flash, and a reset takes it away, with all that a protocol of an
 * earlier image kept. This image's own protocol keeps what it does not drop. */
static void test_reset(void) {
    CHECK_EQ(bridge_kvs_set(0x40, 1, "kept", 4, ms), BRIDGE_PROTOCOL_KVS);
#if BRIDGE_COORDINATOR
    uint8_t access[ACCESS_KEY_LEN];
    CHECK(config_access_make(ms)); /* the integrations' */
#endif
    polls(120000);
    CHECK(bridge_is_saved());
    CHECK_EQ(lines("local protocol: record seq "), BRIDGE_PROTOCOL_KVS);
    logged[0] = '\0';
    bridge_flash_boot(true); /* a restart */
    bridge_boot();
    CHECK_EQ(lines("the last run loaded"), 3);
    CHECK_EQ(lines("no record in the flash"), 0);
#if BRIDGE_COORDINATOR
    CHECK(config_access_get(access));
#endif

    /* Another protocol's keys, where this image does not write itself, to the last byte. */
    const unsigned first = BRIDGE_PROTOCOL_KVS ? 2u : 0u;
    for (unsigned u = first; u < BOARD_PROTOCOL_UNITS; u += 5u) {
        memset(protocol_unit(u) + 20u, 0x5A, 100);
    }
    protocol_unit(BOARD_PROTOCOL_UNITS - 1u)[BOARD_FLASH_UNIT - 1u] = 0;

    static const uint8_t drop[] = {BRIDGE_KVS_DOMAIN_FRAMEWORK};
    bridge_kvs_reset_request(drop, sizeof drop);
    CHECK(bridge_reset(true, ms)); /* the framework's task never answered */
    CHECK_EQ(lines("did not answer"), 1);
    CHECK(is_blank(schedules, sizeof schedules));
    logged[0] = '\0';
    bridge_flash_boot(true);
    bridge_boot();
    CHECK_EQ(lines("the last run loaded"), 0);
#if BRIDGE_COORDINATOR
    CHECK(!config_access_get(access));
#endif
    char   v[8];
    size_t len;
    bool   found;
    CHECK(bridge_kvs_get(0x40, 1, v, sizeof v, &len, &found) && found == BRIDGE_PROTOCOL_KVS);
    CHECK(!found || len == 4);
    CHECK(protocols_are_blank(first));
}

#if BRIDGE_RECORDS
static size_t record_length(void) {
    static uint8_t out[BRIDGE_RECORD_MAX];
    size_t         n = 0;
    CHECK_EQ(bridge_record_read(7, out, sizeof out, &n), BRIDGE_IO_BUSY);
    CHECK(bridge_flash_is_due(ms));
    polls(1000);
    CHECK_EQ(bridge_record_read(7, out, sizeof out, &n), BRIDGE_IO_DONE);
    CHECK(n == 0 || memcmp(out, "an app", n) == 0);
    return n;
}

/* A protocol's records are there after a restart, and both resets take them, but only one takes the
 * schedules. */
static void test_records(void) {
    const struct bridge_part part = {"an app", 6};
    for (int everything = 0; everything < 2; everything++) {
        CHECK(!schedule_store_is_busy());
        memset(schedule_store_payload_get(), 5, 9);
        schedule_store_write(0, 9);
        polls(1000);
        CHECK_EQ(schedule_store_zone_get(0), 5);
        CHECK_EQ(record_length(), 0);
        CHECK_EQ(bridge_record_write(7, &part, 1), BRIDGE_IO_BUSY);
        polls(1000);
        CHECK_EQ(bridge_record_write(7, &part, 1), BRIDGE_IO_DONE);
        logged[0] = '\0';
        bridge_flash_boot(true);
        bridge_boot();
        CHECK_EQ(lines("records: 1 in the flash"), 1);
        CHECK_EQ(record_length(), 6);
        CHECK(bridge_reset(everything != 0, ms));
        logged[0] = '\0';
        bridge_flash_boot(true);
        bridge_boot();
        CHECK_EQ(lines("records: 0 in the flash"), 1);
        CHECK_EQ(schedule_store_zone_get(0), everything ? SCHEDULE_STORE_NONE : 5);
        CHECK(protocols_are_blank(0));
    }
}
#endif

#if BRIDGE_RECORDS || BRIDGE_PROTOCOL_KVS
static void start(void) {
    logged[0] = '\0';
    bridge_flash_boot(true);
    bridge_boot();
}
/* This image's protocol keeps something: whether it could. */
static bool keep(void) {
#if BRIDGE_RECORDS
    const struct bridge_part part = {"an app", 6};
    (void)bridge_record_write(7, &part, 1);
    polls(1000);
    return bridge_record_write(7, &part, 1) == BRIDGE_IO_DONE;
#else
    static uint8_t v[6]; /* another each time: a restart here does not clear the RAM */
    v[0]++;
    return bridge_kvs_set(0x40, 1, v, sizeof v, ms);
#endif
}
static unsigned others_left(void) {
    unsigned n = 0;
    for (unsigned u = 0; u < BOARD_PROTOCOL_UNITS; u++) {
        n += protocols[u] != NULL && memcmp(protocols[u], "XYZ1 an app's key", 17) == 0;
    }
    return n;
}

#if BRIDGE_PROTOCOL_KVS && !BRIDGE_COORDINATOR
/* The home of an image with no server is too long for this one: it stays while the bridge may go
 * back to that image. */
static void test_record_too_long(void) {
    static uint8_t before[sizeof record];
    memset(record, 0xFF, sizeof record);
    memcpy(record, "HKS1\1\0\10\7\5\0\0\0", 12); /* 1800 bytes, seq 5 */
    memcpy(before, record, sizeof record);
    confirmed = false;
    start();
    CHECK_EQ(lines("too long for this image"), 1);
    CHECK(bridge_kvs_set(BRIDGE_KVS_DOMAIN_FRAMEWORK, 0x70, "new", 3, ms));
    polls(120000);
    bridge_flash_run(ms);
    CHECK(memcmp(record, before, sizeof record) == 0 && !bridge_is_saved());
    confirmed = true;
    polls(5000);
    CHECK(memcmp(record, before, sizeof record) != 0 && bridge_is_saved());
    CHECK(bridge_kvs_remove(BRIDGE_KVS_DOMAIN_FRAMEWORK, 0x70, ms));
    polls(5000);
}
#endif

/* Another protocol's image ran before this one. While this one is on trial it leaves all of that,
 * as the bridge may go back, and writes nothing there; once confirmed it clears it and keeps its
 * own. */
static void test_switch(void) {
    for (unsigned u = 0; u < BOARD_PROTOCOL_UNITS; u++) {
        free(protocols[u]);
        protocols[u] = NULL;
    }
    for (unsigned u = 0; u < BOARD_PROTOCOL_UNITS; u += 5u) {
        memcpy(protocol_unit(u), "XYZ1 an app's key", 17);
    }
    confirmed = false;
    for (unsigned k = 0; k < 2u; k++) { /* the trial, and a restart in it */
        start();
        CHECK_EQ(lines("kept until this image is confirmed"), 1);
        CHECK_EQ(keep(), BRIDGE_PROTOCOL_KVS); /* in RAM, or not yet */
        polls(120000);
        for (unsigned i = 0; i < 10u; i++) {
            bridge_flash_run(ms); /* also when something else is due */
        }
        CHECK_EQ(others_left(), 7);
        for (unsigned u = 0; u < BOARD_PROTOCOL_UNITS; u++) {
            CHECK((protocols[u] != NULL) == (u % 5u == 0));
        }
    }
    confirmed = true;
    CHECK(bridge_flash_is_due(ms));
    bridge_flash_run(ms);
    CHECK_EQ(others_left(), 6); /* one at a time */
    polls(60000);
    CHECK_EQ(others_left(), 0);
    CHECK_EQ(lines("another one's data: 7 sectors erased, 0 FAILED"), 1);
    CHECK(keep());
    polls(5000);
    CHECK(!protocols_are_blank(0));

    start(); /* and all is as with one protocol only */
    CHECK_EQ(lines("another one's data"), 0);
#if BRIDGE_RECORDS
    CHECK_EQ(lines("records: 1 in the flash"), 1);
    CHECK_EQ(bridge_record_remove(7), BRIDGE_IO_BUSY);
    polls(1000);
    CHECK_EQ(bridge_record_remove(7), BRIDGE_IO_DONE);
#else
    char   v[8];
    size_t len;
    bool   found;
    CHECK(bridge_kvs_get(0x40, 1, v, sizeof v, &len, &found) && found && len == 6);
    CHECK(bridge_kvs_remove(0x40, 1, ms));
    polls(5000);
    logged[0] = '\0';
#endif
}
#endif

/* A time from a moment before the last call's changes nothing. Taken as a
 * later one it would be 49 days on. */
static void test_older_time(void) {
    bridge_poll(ms);
    const uint32_t s = bridge_seconds_get();
    bridge_poll(ms - 1500u);
    CHECK_EQ(bridge_seconds_get(), s);
    bridge_poll(ms + 1000u);
    CHECK_EQ(bridge_seconds_get(), s + 1u);
    ms += 1000u;
#if BRIDGE_COORDINATOR
    uint32_t t, u;
    CHECK(bridge_clock_set(1800000000u, ms));
    CHECK(bridge_clock_get(ms + 2500u, &t) && t == 1800000002u);
    CHECK(bridge_clock_get(ms, &u) && u == t);
    bridge_minute_log(); /* it may come before the next pass */
    CHECK(bridge_clock_get(ms + 3000u, &u) && u == t + 1u);
#endif
}

/* When a device was last heard: any message of its own counts, and nothing of the time before a
 * start is known. */
static void test_heard(void) {
    uint32_t ago = 7;
    device(9, 0, false);
    CHECK(!bridge_device_heard_get(9, &ago) && ago == 0);
    make(COAP_PUT, "d/VA1234567890/sen", NULL, 0x012D, 2153, 0);
    (void)up(9, ms);
    CHECK(bridge_device_heard_get(9, &ago) && ago <= 1u);
    ms += 5400000u;
    bridge_poll(ms);
    CHECK(bridge_device_heard_get(9, &ago) && ago >= 5400u && ago <= 5401u);
    polls(60000);
    CHECK_EQ(bridge_device_get(9)->reach, BRIDGE_REACH_QUIET);
    make(COAP_GET, "time", NULL, 0);
    (void)up(9, ms);
    CHECK(bridge_device_heard_get(9, &ago) && ago <= 1u);
    CHECK_EQ(bridge_device_get(9)->reach, BRIDGE_REACH_HEARD);
    CHECK(!bridge_device_heard_get(BRIDGE_DEVICES_MAX, &ago) && ago == 0);
    device(9, 1, true); /* its slot is another's */
    polls(1000);
    CHECK(!bridge_device_heard_get(9, &ago));
    bridge_boot();
    CHECK(!bridge_device_heard_get(3, &ago));
}

/* The slot of a zone's owner goes to another device: nothing meant for the
 * old one reaches the new one, though it has not spoken yet. */
static void test_reused_slot(void) {
    device(3, 0, false);
    zone_5(ms);
    CHECK(bridge_zone_get(5) != NULL && bridge_device_is_present(3));
    device(3, 1, true);
    CHECK(!bridge_device_is_present(3));
    sent.n = 0;
    (void)bridge_command_send(5, BRIDGE_COMMAND_TARGET, 1900);
    polls(30000);
    CHECK_EQ(sent.n, 0);
    /* Nor once the new device has spoken: it does not own the zone. */
    make(COAP_PUT, "d/VA1234567890/sen", NULL, 0x012D, 2153, 0);
    (void)up(3, ms);
    CHECK(bridge_device_get(3)->temp_c100 == 2153 && bridge_device_get(3)->zone == 0);
    sent.n = 0;
    (void)bridge_command_send(5, BRIDGE_COMMAND_TARGET, 2100);
    polls(30000);
    CHECK_EQ(sent.n, 0);
}

#if BRIDGE_COORDINATOR
/* A device's look at its document, with the tag of the one it has: it gets a
 * new one, as it is this bridge's to say from now on. */
static void look_at_document(uint8_t slot, const uint8_t tag[8]) {
    struct coap_msg    m;
    struct coap_writer w;
    uint8_t            a[16];
    address(a, slot);
    coap_begin(&w, msg, sizeof msg, COAP_CON, COAP_GET, 0x4242, (const uint8_t *)"\x01", 1);
    coap_option(&w, 4, tag, 8);
    coap_option(&w, COAP_OPT_URI_PATH, "d", 1);
    coap_option(&w, COAP_OPT_URI_PATH, "VA1234567890", 12);
    coap_option(&w, COAP_OPT_URI_PATH, "config", 6);
    msg_len = w.len;
    CHECK(take(a, UDP_PORT, msg, msg_len, ms));
    CHECK(coap_parse(sent.b, sent.len, &m) && m.code == COAP_CONTENT && m.payload_len != 0);
}
#endif

/* The owner removes a device: its zone goes on with the others, and a slot is
 * as good as new for whoever gets it. */
static void test_remove(void) {
#if !BRIDGE_COORDINATOR
    CHECK_EQ(bridge_device_remove(3), BRIDGE_NOT_HERE);
#else
    /* Three valves with a server's documents, not this bridge's. The offsets of
     * two are not known yet, so no document can be made for them. */
    memset(list, 0, sizeof list);
    polls(1000);
    for (uint8_t d = 20; d < 23u; d++) {
        device(d, 0, false);
        for (unsigned i = 0; i < (d == 20 ? 3u : 1u); i++) { /* so often until it is known */
            make(COAP_PUT, "d/VA1234567890/sen", NULL, 0x012D, 2100, 0x012E, 2100, 0);
            (void)up(d, ms);
        }
        make(COAP_PUT, "h/424242/z/5/act", NULL, 0x40A0, 10, 0);
        (void)up(d, ms);
    }
    (void)zone_measuring_set(5, 20);
    CHECK(bridge_device_get(20)->zone == 5 && bridge_device_get(21)->zone == 5);
    CHECK_EQ(zone_config_due_get(), 0);
    CHECK_EQ(bridge_device_remove(22), BRIDGE_OK);
    list[22].d.removed = true;
    polls(250);
    polls(5000);
    list_ready = false;
    CHECK(bridge_is_saved());
    bridge_flash_boot(true);
    bridge_boot(); /* what is to be told is not lost by a start */
    list_ready = true;
    polls(250);
    CHECK(bridge_zone_get(5)->measuring == 20 && bridge_device_get(22)->zone == 0);
    uint8_t lacks = 0xFF;
    CHECK_EQ(zone_config_due_get(), 3u << 20);
    CHECK(bridge_device_needs_get(20, &lacks) == BRIDGE_OK && lacks == 0);
    CHECK(bridge_device_needs_get(21, &lacks) == BRIDGE_OK && lacks == BRIDGE_DEVICE_NEEDS_REPORTS);
    for (unsigned i = 0; i < 3u; i++) {
        make(COAP_PUT, "d/VA1234567890/sen", NULL, 0x012D, 2100, 0x012E, 2100, 0);
        (void)up(21, ms);
    }
    static const uint8_t held[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    CHECK(bridge_device_needs_get(21, &lacks) == BRIDGE_OK && lacks == 0); /* now it can be told */
    look_at_document(21, held);
    CHECK_EQ(bridge_device_remove(20), BRIDGE_OK);
    list[20].d.removed = true;
    polls(250);
    CHECK(bridge_zone_get(5)->measuring == 21 && zone_config_due_get() == 1u << 21);
    list[21].d.removed = true;
    polls(5000); /* and the zone's schedule goes */
    CHECK(bridge_zone_get(5) == NULL);

    /* The hot water goes with its device, and as it may drive the boiler, each
     * zone hears that it is gone. */
    for (uint8_t d = 30; d < 32u; d++) {
        device(d, 0, false);
        for (unsigned i = 0; i < 3u; i++) {
            make(COAP_PUT, "d/VA1234567890/sen", NULL, 0x012D, 2100, 0x012E, 2100, 0);
            (void)up(d, ms);
        }
        make(COAP_PUT, d == 30 ? "h/424242/z/8/act" : "h/424242/z/9/act", NULL, 0x40A0, 10, 0);
        (void)up(d, ms);
    }
    device(7, 0, false);
    make(COAP_PUT, "d/RU1234567890/sen", NULL, 0x012D, 2100, 0);
    (void)up(7, ms);
    make(COAP_PUT, "h/424242/z/0/act", NULL, 0x61E0, 1, 0);
    (void)up(7, ms);
    make(COAP_PUT, "z/s", "id=0", 0x6160, 1, 0x6180, 0, 0x6020, 2, 0x61E0, 1, 0x62E0, 0, 0);
    down(7);
    uint8_t hot;
    CHECK(bridge_hot_water_get() != NULL && bridge_system_hot_water_device_get(&hot) && hot == 7);
    uint8_t week[5] = {0x7F, 1};
    bridge_schedule_block_put(week + 2, 0, 500);
    CHECK_EQ(bridge_schedule_set(0, week, sizeof week), BRIDGE_OK);
    polls(120000);
    /* Switched by hand, and back to its schedule, which says on. */
    struct bridge_schedule_now says;
    CHECK(bridge_schedule_now_get(0, &says) == BRIDGE_OK && says.on && !says.manual);
    if (BRIDGE_SEND) {
        CHECK(bridge_command_send(0, BRIDGE_COMMAND_HOT_WATER, 0) && !bridge_hot_water_get()->on);
        CHECK(bridge_schedule_now_get(0, &says) == BRIDGE_OK && says.manual);
        CHECK(bridge_command_send(0, BRIDGE_COMMAND_RESUME, 0));
        CHECK(bridge_schedule_now_get(0, &says) == BRIDGE_OK && says.on && !says.manual);
        CHECK(bridge_hot_water_get()->on);
    }
    /* A start that lost what was learned, but not the schedules, keeps this one
     * until it is known that there is no hot water. */
    uint8_t held_week[BRIDGE_SCHEDULE_MAX];
    size_t  held_n;
    zone_hot_water_remove();
    system_device_clear(7);
    polls(1000);
    CHECK(bridge_hot_water_get() == NULL && !bridge_system_hot_water_device_get(&hot));
    CHECK_EQ(bridge_schedule_get(0, held_week, &held_n), BRIDGE_OK);
    make(COAP_PUT, "h/424242/z/0/act", NULL, 0x61E0, 1, 0);
    (void)up(7, ms);
    make(COAP_PUT, "z/s", "id=0", 0x6160, 1, 0x6180, 0, 0x6020, 2, 0x61E0, 1, 0x62E0, 0, 0);
    down(7);
    make(COAP_PUT, "h/424242/c/1/act", NULL, 0x40A0, 10, 0);
    (void)up(7, ms);
    polls(120000);
    CHECK_EQ(zone_config_due_get(), 0);
    CHECK_EQ(bridge_device_remove(7), BRIDGE_OK);
    list[7].d.removed = true;
    /* The power goes before the framework has seen it. */
    CHECK(bridge_is_saved());
    list_ready = false;
    bridge_flash_boot(true);
    bridge_boot();
    list_ready = true;
    polls(250);
    CHECK_EQ(zone_config_due_get(), 3u << 30);
    polls(5000);
    /* They have not read it: a start still knows. */
    list_ready = false;
    bridge_flash_boot(true);
    bridge_boot();
    list_ready = true;
    polls(1000);
    CHECK_EQ(zone_config_due_get(), 3u << 30);
    list[30].d.removed = list[31].d.removed = true;
    polls(120000);
    CHECK(bridge_schedule_get(0, held_week, &held_n) != BRIDGE_OK);
    CHECK(bridge_zone_get(8) == NULL && bridge_zone_get(9) == NULL);
    CHECK(bridge_hot_water_get() == NULL && bridge_system_hot_water_device_get(&hot) && hot != 7);
    CHECK(!bridge_command_send(0, BRIDGE_COMMAND_HOT_WATER, 1));
    list_ready = false;
    bridge_flash_boot(true);
    bridge_boot();
    list_ready = true;
    polls(1000);
    CHECK(bridge_hot_water_get() == NULL);

    device(3, 0, false);
    device(6, 0, false);
    for (unsigned i = 0; i < 3u; i++) { /* so often until the offset is known */
        make(COAP_PUT, "d/VA1234567890/sen", NULL, 0x012D, 2100, 0x012E, 2100, 0);
        (void)up(3, ms);
        (void)up(6, ms);
    }
    zone_5(ms);
    CHECK_EQ(bridge_device_zone_set(6, 5), BRIDGE_OK);
    CHECK_EQ(bridge_zone_get(5)->measuring, 3);
    polls(120000);

    CHECK_EQ(bridge_device_remove(9), BRIDGE_NO_DEVICE);
    leaving    = -1;
    leave_full = true;
    CHECK(bridge_device_remove(3) == BRIDGE_BUSY && leaving < 0);
    leave_full = false;
    CHECK(bridge_device_remove(3) == BRIDGE_OK && leaving == 3);
    /* Until the board has done it nothing changes, so nothing is half done. */
    polls(1000);
    CHECK(bridge_device_get(3)->zone == 5 && bridge_zone_get(5)->measuring == 3);
    const uint32_t hash = bridge_layout_hash_get();
    list[3].d.removed   = true;
    logged[0]           = '\0';
    polls(250);
    CHECK(!bridge_device_is_present(3) && bridge_device_get(3)->kind == BRIDGE_KIND_NONE);
    CHECK(bridge_layout_hash_get() != hash && lines("device 3 left the home") == 1);
    CHECK(bridge_zone_get(5)->measuring == 6 && bridge_device_get(6)->zone == 5);
    CHECK_EQ(zone_config_due_get(), 1u << 6); /* it hears of it */
    CHECK_EQ(bridge_device_remove(3), BRIDGE_NO_DEVICE);
    /* It still speaks, as it holds the key: nothing comes back by it. */
    make(COAP_PUT, "d/VA1234567890/sen", NULL, 0x012D, 2100, 0);
    (void)up(3, ms);
    CHECK_EQ(bridge_device_get(3)->kind, BRIDGE_KIND_NONE);
    polls(120000);
    CHECK(bridge_is_saved() && lines("left the home") == 1);

    /* A start changes nothing. */
    const uint32_t writes = bridge_kvs_writes_get();
    list_ready            = false;
    bridge_flash_boot(true);
    bridge_boot();
    list_ready = true;
    polls(120000);
    CHECK(bridge_device_get(3)->zone == 0 && bridge_zone_get(5)->measuring == 6);
    CHECK_EQ(bridge_kvs_writes_get(), writes);

    /* It pairs again: its own slot, in no zone. */
    list[3].d.removed = false;
    (void)up(3, ms);
    CHECK(bridge_device_get(3)->kind == BRIDGE_KIND_VALVE && bridge_device_get(3)->zone == 0);

    /* A power cut after the board kept the removal, before the framework did. */
    polls(120000);
    CHECK_EQ(bridge_zone_delete(5), BRIDGE_HAS_DEVICES);
    CHECK(bridge_device_get(6)->zone == 5 && bridge_is_saved());
    list_ready = false;
    bridge_flash_boot(true);
    bridge_boot();
    CHECK_EQ(bridge_device_get(6)->zone, 5);
    list[6].d.removed = list_ready = true;
    polls(250);
    CHECK(bridge_device_get(6)->zone == 0 && bridge_zone_get(5) == NULL); /* it was the last */

    /* The slot goes to another device before the last one is found gone. */
    device(3, 1, true);
    make(COAP_PUT, "d/VA0987654321/sen", NULL, 0x012D, 1950, 0);
    (void)up(3, ms);
    char sn[BRIDGE_SERIAL_MAX];
    CHECK(bridge_device_get(3)->temp_c100 == 1950 && bridge_device_get(3)->zone == 0);
    CHECK(bridge_device_serial_get(3, sn, sizeof sn) && strcmp(sn, "VA0987654321") == 0);
    polls(120000);
    CHECK(bridge_is_saved());
#endif
}

/* A power cut after the framework's record was written and before the board's
 * device list was: slot 3 is empty after it, and may go to another device
 * under the same generation. What was kept of the old one is not the new
 * one's, whether that is there before the first pass or comes later. Runs
 * before test_reset(), after which the store takes nothing until a start. */
static void restart(void) {
    list_ready = false;
    logged[0]  = '\0';
    bridge_flash_boot(true);
    bridge_boot();
    CHECK_EQ(bridge_device_get(3)->zone, 5);
}
static void test_power_cut(void) {
    uint8_t iid[8];
    list_ready = true;
    device(3, 0, false);
    zone_5(ms);
    polls(120000);
    CHECK(bridge_is_saved() && bridge_device_get(3)->zone == 5);

    /* The same device: kept. */
    restart();
    list_ready = true;
    bridge_poll(ms);
    CHECK(bridge_device_get(3)->zone == 5 && bridge_device_is_present(3));
    CHECK_EQ(lines("no longer in their slot"), 0);

    /* It has not spoken since, and its slot goes to another. */
    device(3, 1, true);
    CHECK(!device_slot_iid_get(3, iid) && device_slot_find(list[3].d.iid) == -1);
    bridge_poll(ms);
    CHECK(device_slot_find(list[3].d.iid) == 3 && bridge_device_get(3)->zone == 0);

    for (unsigned k = 0; k < 3u; k++) {
        restart();
        list[3].used = false;
        if (k == 1u) { /* another device is there already */
            device(3, 1, false);
        }
        if (k == 2u) { /* its first message is the first thing that comes */
            device(3, 1, false);
            list_ready = true;
            make(COAP_GET, "time", NULL, 0);
            (void)up(3, ms);
            CHECK_EQ(bridge_device_get(3)->zone, 0);
        }
        list_ready = true;
        bridge_poll(ms);
        CHECK_EQ(bridge_device_get(3)->zone, 0);
        CHECK_EQ(lines("zone of 1 devices dropped"), 1);
        device(3, 1, false);
        CHECK_EQ(device_slot_find(list[3].d.iid), 3);
        CHECK_EQ(bridge_device_get(3)->zone, 0);
    }
}

/* A start without the network, whose list is then empty: nothing is lost by
 * it, however long it lasts. With no server, the devices of a zone hear of it
 * when one of them is really gone after a start. */
static void test_no_network(void) {
    memset(list, 0, sizeof list); /* the devices of the tests before */
    device(3, 0, false);
#if BRIDGE_COORDINATOR
    device(6, 0, false);
    for (unsigned i = 0; i < 3u; i++) { /* so often until the offset is known */
        make(COAP_PUT, "d/VA1234567890/sen", NULL, 0x012D, 2100, 0x012E, 2100, 0);
        (void)up(3, ms);
        (void)up(6, ms);
    }
#endif
    zone_5(ms);
#if BRIDGE_COORDINATOR
    CHECK_EQ(zone_config_device_set(6, 5), ZONE_CONFIG_OK);
#endif
    polls(120000);
    CHECK(bridge_is_saved());
    const uint32_t writes = bridge_kvs_writes_get();

    restart();
    list[3].used = list[6].used = false;
    list_ready                  = true;
    network_up                  = false;
    polls(200000);
    CHECK_EQ(bridge_device_get(3)->zone, 5);
#if BRIDGE_COORDINATOR
    /* An edit would be half kept, and zone 5 only looks empty. */
    uint8_t z;
    CHECK_EQ(bridge_zones_check(), BRIDGE_NO_NETWORK);
    CHECK_EQ(bridge_zone_create("Study", 3, &z), BRIDGE_NO_NETWORK);
    CHECK_EQ(bridge_zone_name_set(5, "Study"), BRIDGE_NO_NETWORK);
    CHECK_EQ(bridge_zone_delete(5), BRIDGE_NO_NETWORK);
    CHECK_EQ(bridge_device_zone_set(3, 5), BRIDGE_NO_NETWORK);
    CHECK_EQ(bridge_zone_measuring_set(5, 3), BRIDGE_NO_NETWORK);
    CHECK_EQ(bridge_device_offset_set(3, 100), BRIDGE_NO_NETWORK);
    polls(120000);
#endif
    CHECK_EQ(bridge_kvs_writes_get(), writes);

    list[3].used = true;
    restart();
    list_ready = network_up = true;
    ms += 250u;
    bridge_poll(ms);
    CHECK_EQ(bridge_device_get(3)->zone, 5);
#if BRIDGE_COORDINATOR
    CHECK(bridge_device_get(6)->zone == 0 && zone_config_due_get() == 1u << 3);
    CHECK_EQ(bridge_zones_check(), BRIDGE_OK);
    CHECK_EQ(bridge_zone_delete(5), BRIDGE_HAS_DEVICES);
#endif
}

#if BRIDGE_COORDINATOR
/* A zone's controller is not in the device list at a start, whose slot then reads as empty. It
 * is the zone's all the same, and once it is back it hears what it had not read. */
static void test_controller_missing(void) {
    uint8_t dev = 0;
    memset(list, 0, sizeof list);
    polls(120000);
    device(40, 0, false);
    device(41, 0, false);
    make(COAP_PUT, "d/BP1234567890/sen", NULL, 0x012D, 2100, 0);
    (void)up(40, ms);
    make(COAP_PUT, "h/424242/c/1/act", NULL, 0x40A0, 10, 0);
    (void)up(40, ms);
    for (unsigned i = 0; i < 3u; i++) {
        make(COAP_PUT, "d/VA1234567890/sen", NULL, 0x012D, 2100, 0x012E, 2100, 0);
        (void)up(41, ms);
    }
    make(COAP_PUT, "h/424242/z/12/act", NULL, 0x40A0, 10, 0);
    (void)up(41, ms);
    polls(1000);
    CHECK(bridge_zone_controller_get(12, &dev) == BRIDGE_OK && dev == 40);
    CHECK_EQ(bridge_controller_water_max_set(40, 50), BRIDGE_OK);
    CHECK(bridge_device_is_due(40));
    polls(120000);
    CHECK(bridge_is_saved());
    for (unsigned started = 0; started < 2u; started++) {
        list[40].used = false;
        if (started) {
            list_ready = false;
            bridge_flash_boot(true);
            bridge_boot();
            list_ready = true;
        }
        polls(120000);
        CHECK_EQ(bridge_zone_controller_get(12, &dev), BRIDGE_CONTROLLER_NOT_READY);
        CHECK(!bridge_device_is_due(40));
        list[40].used = true;
        make(COAP_PUT, "d/BP1234567890/sen", NULL, 0x012D, 2100, 0);
        (void)up(40, ms);
        polls(1000);
        CHECK(bridge_zone_controller_get(12, &dev) == BRIDGE_OK && dev == 40);
        CHECK(bridge_device_is_due(40));
        polls(120000);
    }
    /* Its owner removes it: the zone has none. */
    CHECK_EQ(bridge_device_remove(40), BRIDGE_OK);
    list[40].d.removed = true;
    polls(1000);
    CHECK(bridge_zone_controller_get(12, &dev) == BRIDGE_OK && dev == BRIDGE_DEVICE_NONE);
    list[41].d.removed = true;
    polls(120000);
}
#endif

#if BRIDGE_COORDINATOR
static void hot_water_report(uint8_t slot) {
    make(COAP_PUT, "h/424242/z/0/act", NULL, 0x61E0, 1, 0);
    (void)up(slot, ms);
}

/* The owner said that there is no hot water, and a receiver speaks of it, as one with its factory
 * settings may. It is not shown, and the receiver is told to read its documents, which have none. */
static void test_no_hot_water(void) {
    uint8_t dev = 0;
    memset(list, 0, sizeof list);
    polls(120000);
    device(42, 0, false);
    make(COAP_PUT, "d/BP1234567890/sen", NULL, 0x012D, 2100, 0);
    (void)up(42, ms);
    make(COAP_PUT, "h/424242/c/1/act", NULL, 0x40A0, 10, 0);
    (void)up(42, ms);
    make(COAP_PUT, "h/424242/hvac/codes", NULL, 0x015D, 112, 0);
    (void)up(42, ms);
    polls(1000);
    /* Nobody has said anything yet: it is taken. */
    hot_water_report(42);
    polls(1000);
    CHECK(bridge_hot_water_device_get(&dev) == BRIDGE_OK && dev == 42);
    CHECK_EQ(bridge_hot_water_device_set(BRIDGE_DEVICE_NONE), BRIDGE_OK);
    CHECK_EQ(bridge_controller_water_max_set(42, 50), BRIDGE_OK);
    CHECK(bridge_device_is_due(42));
    /* It has not read that yet. */
    hot_water_report(42);
    make(COAP_PUT, "h/424242/z/0/overlay", NULL, 0x6240, 2, 0x6260, 1, 0);
    (void)up(42, ms);
    CHECK(bridge_hot_water_get() == NULL);
    polls(300000);
    CHECK(bridge_hot_water_get() == NULL);
    CHECK(bridge_hot_water_device_get(&dev) == BRIDGE_OK && dev == BRIDGE_DEVICE_NONE);
    /* The same receiver may be the one after all. */
    CHECK_EQ(bridge_hot_water_device_set(42), BRIDGE_OK);
    hot_water_report(42);
    make(COAP_PUT, "z/s", "id=0", 0x6160, 1, 0x6180, 0, 0x6020, 2, 0x61E0, 1, 0x62E0, 0, 0);
    down(42);
    CHECK(bridge_hot_water_get() != NULL);
    list[42].d.removed = true;
    polls(120000);
}
#endif

#if BRIDGE_COORDINATOR
/* --- A zone at pairing --- */
static void pairs(uint8_t slot) {
    CHECK(!has_joiner);
    memset(&joiner, 0x5A, sizeof joiner);
    address(joiner.ipv6, slot);
    has_joiner = true;
    bridge_uplink_poll(ms);
    CHECK(!has_joiner);
}
/* It asks for its document, and holds none. */
static void asks(uint8_t slot, const char *serial) {
    char p[32];
    snprintf(p, sizeof p, "d/%s/config", serial);
    make(COAP_GET, p, NULL, 0);
    (void)up(slot, ms);
}
static void starts(void) {
    list_ready = false;
    bridge_flash_boot(true);
    bridge_boot();
}
static bool is_named(uint8_t slot, const char *name) { /* the homes before left no zone */
    const struct bridge_zone *z = bridge_zone_get(bridge_device_get(slot)->zone);
    return z != NULL && strcmp(z->name, name) == 0;
}
static bool is_waiting(uint8_t slot) {
    return bridge_device_get(slot)->zone == 0
           && bridge_device_wait_get(slot) == BRIDGE_WAIT_NOT_KNOWN;
}

/* A removed device pairs again while the board writes its list, which has it as removed until that
 * is done. The report comes once. */
static void test_paired_before_list(void) {
    for (unsigned way = 0; way < 6u; way++) {
        memset(list, 0, sizeof list);
        polls(120000);
        device(30, 0, false);
        pairs(30);
        make(COAP_PUT, "d/VA1234567830/sen", NULL, 0x012D, 2100, 0);
        (void)up(30, ms);
        polls(1000);
        const uint8_t z = bridge_device_get(30)->zone;
        CHECK(is_named(30, "Zone 1"));
        list[30].d.removed = true;
        if (way & 1u) { /* else its removal is seen only as it pairs */
            polls(1000);
        }
        pairs(30); /* and the next report is not kept waiting for it */
        CHECK(bridge_device_get(30)->zone == 0);
        CHECK_EQ(bridge_device_wait_get(30), BRIDGE_WAIT_NONE);
        make(COAP_PUT, "d/VA1234567830/sen", NULL, 0x012D, 2100, 0);
        (void)up(30, ms); /* one that is removed is not listened to */
        polls(way & 1u ? 10000 : 250);
        CHECK(bridge_device_get(30)->kind == BRIDGE_KIND_NONE && bridge_device_get(30)->zone == 0);
        if (way < 2u) {
            list[30].d.removed = false;
            CHECK(is_waiting(30));
            (void)up(30, ms);
            polls(1000);
            CHECK(is_named(30, "Zone 1") && bridge_zone_is_new(bridge_device_get(30)->zone));
        } else if (way < 4u) {
            /* It is removed again before the list was right, so it stays so, also after a start.
             * Heard once more, it did not pair. */
            polls(600000);
            CHECK(bridge_device_get(30)->zone == 0 && bridge_zone_get(z) == NULL);
            starts();
            list_ready = true;
            polls(1000);
            list[30].d.removed = false;
            (void)up(30, ms);
            polls(1000);
            CHECK(bridge_device_get(30)->zone == 0);
            CHECK_EQ(bridge_device_wait_get(30), BRIDGE_WAIT_NONE);
        } else {
            /* Its slot goes to another that pairs, which waits for itself. */
            device(30, 1, true);
            pairs(30);
            CHECK(is_waiting(30));
            make(COAP_PUT, "d/BP1234567830/sen", NULL, 0x012D, 2100, 0);
            (void)up(30, ms);
            polls(1000);
            CHECK_EQ(bridge_device_wait_get(30), BRIDGE_WAIT_NONE);
            CHECK(bridge_device_get(30)->zone == 0);
        }
        list[30].d.removed = true;
        polls(120000);
    }
    /* One that the list does not have at all is nobody. */
    pairs(31);
    polls(1000);
    device(31, 0, false);
    polls(1000);
    CHECK_EQ(bridge_device_wait_get(31), BRIDGE_WAIT_NONE);
    memset(list, 0, sizeof list);
    polls(1000);
}

/* From the board to the zone, over the core. The power goes at each point in between. */
static void test_zone_at_pairing(void) {
    memset(list, 0, sizeof list);
    polls(120000);
    /* A device of a network that was taken over is in the list, and never pairs. */
    device(20, 0, false);
    make(COAP_PUT, "d/VA1234567890/sen", NULL, 0x012D, 2100, 0);
    (void)up(20, ms);
    device(21, 0, false);
    pairs(21);
    CHECK(is_waiting(21));
    make(COAP_PUT, "d/VA1234567891/sen", NULL, 0x012D, 2100, 0);
    (void)up(21, ms);
    polls(1000);
    /* It holds the other back until its own zone is known, or it asks as one that has none. */
    CHECK(bridge_device_get(21)->zone == 0);
    CHECK_EQ(bridge_device_wait_get(21), BRIDGE_WAIT_HOME_NOT_KNOWN);
    asks(20, "VA1234567890");
    polls(1000);
    CHECK(is_named(21, "Zone 1") && bridge_zone_is_new(bridge_device_get(21)->zone));
    CHECK(bridge_device_get(20)->zone == 0 && bridge_device_wait_get(20) == BRIDGE_WAIT_NONE);
    list[20].d.removed = true; /* after a start it would have to ask again */

    /* 1. The board's list has it, and the store has nothing of it yet: the entry is lost. */
    polls(120000);
    device(22, 0, false);
    pairs(22);
    starts();
    list_ready = true;
    polls(1000);
    CHECK(bridge_device_get(22)->zone == 0 && bridge_device_wait_get(22) == BRIDGE_WAIT_NONE);
    CHECK(is_named(21, "Zone 1"));
    /* 2. The store has it, and its device has not spoken: it waits on. */
    pairs(22);
    polls(10000);
    starts();
    CHECK_EQ(bridge_device_wait_get(22), BRIDGE_WAIT_NONE); /* until the list can be read */
    list_ready = true;
    polls(1000);
    CHECK(is_waiting(22));
    /* 3. Its zone is made, and not in the store yet: it is made again, and once. */
    make(COAP_PUT, "d/SU1234567892/sen", NULL, 0x012D, 2100, 0);
    (void)up(22, ms);
    polls(250);
    CHECK(is_named(22, "Zone 2"));
    const uint8_t z = bridge_device_get(22)->zone;
    starts();
    CHECK(bridge_zone_get(z) == NULL);
    list_ready = true;
    polls(250);
    (void)up(22, ms);
    polls(10000);
    CHECK(is_named(22, "Zone 2") && bridge_device_get(22)->zone == z);
    starts();
    list_ready = true;
    polls(1000);
    CHECK(is_named(22, "Zone 2") && bridge_zone_is_new(z));
    /* 4. The store has it, and the board's list has not, or has another device in its slot. */
    for (unsigned other = 0; other < 2u; other++) {
        device(23, 0, false);
        pairs(23);
        polls(10000);
        CHECK(is_waiting(23));
        starts();
        list[23].used = false;
        if (other) {
            device(23, 1, false);
        }
        list_ready = true;
        polls(1000);
        device(23, 1, false);
        make(COAP_PUT, "d/VA1234567893/sen", NULL, 0x012D, 2100, 0);
        (void)up(23, ms);
        polls(10000);
        CHECK(bridge_device_get(23)->kind == BRIDGE_KIND_VALVE);
        CHECK(bridge_device_get(23)->zone == 0 && bridge_device_wait_get(23) == BRIDGE_WAIT_NONE);
        list[23].d.removed = true;
        polls(1000);
    }
    /* 5. Its removal is in the board's list, and not in the store. */
    device(24, 0, false);
    pairs(24);
    polls(10000);
    starts();
    list[24].d.removed = list_ready = true;
    polls(1000);
    CHECK_EQ(bridge_device_wait_get(24), BRIDGE_WAIT_NONE);
    list[24].d.removed = false; /* it is let in again, which is no pairing by itself */
    polls(1000);
    CHECK_EQ(bridge_device_wait_get(24), BRIDGE_WAIT_NONE);
    list[24].d.removed = true;

    /* The slot of one that waits goes to another that pairs, before a pass saw the first one go. */
    device(25, 0, false);
    pairs(25);
    make(COAP_PUT, "d/VA1234567895/sen", NULL, 0x012D, 2100, 0);
    device(25, 1, true);
    pairs(25);
    CHECK(is_waiting(25));
    polls(1000);
    CHECK(is_waiting(25)); /* the new one waits, with nothing left of the old */
    make(COAP_PUT, "d/RU1234567895/sen", NULL, 0x012D, 2100, 0);
    (void)up(25, ms);
    polls(1000);
    CHECK(is_named(25, "Zone 3"));
    /* A device that pairs again keeps its zone, and one that was removed gets a new one. */
    CHECK_EQ(bridge_zone_name_set(bridge_device_get(25)->zone, "Hall"), BRIDGE_OK);
    pairs(25);
    polls(1000);
    CHECK(is_named(25, "Hall"));
    list[25].d.removed = true;
    polls(1000);
    list[25].d.removed = false;
    pairs(25);
    (void)up(25, ms);
    polls(1000);
    CHECK(is_named(25, "Zone 3"));
    for (uint8_t i = 20; i < 26u; i++) {
        list[i].d.removed = true;
    }
    polls(120000);
    memset(list, 0, sizeof list);
}
#endif

int main(void) {
    test_boot();
#if !BRIDGE_COORDINATOR
    test_relay();
    test_home();
    test_wait();
#endif
    test_devices();
    test_command();
#if BRIDGE_COORDINATOR
    test_new_device();
    test_answers();
    test_schedule();
#endif
    test_power_cut();
    test_no_network();
    test_remove();
#if BRIDGE_COORDINATOR
    test_controller_missing();
    test_no_hot_water();
    test_zone_at_pairing();
    test_paired_before_list();
#endif
#if BRIDGE_RECORDS || BRIDGE_PROTOCOL_KVS
#if BRIDGE_PROTOCOL_KVS && !BRIDGE_COORDINATOR
    test_record_too_long();
#endif
    test_switch(); /* before a reset, after which the store takes nothing until a start */
#endif
    test_reset();
    test_older_time();
    test_heard();
    test_reused_slot();
#if BRIDGE_RECORDS
    test_records(); /* last: from a reset on nothing else is kept */
#endif
    return TEST_REPORT("test_bridge");
}
