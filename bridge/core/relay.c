/* The way of every message between the devices and the server, and the table of
 * the home's devices it is checked against (core.h). */
#include "board_interface.h"
#include "bridge_network.h"
#include "bridge_server.h"
#include "members.h"

#include "core/core.h"
#if !BRIDGE_COORDINATOR
#include "core/uplink_hold.h"
#endif

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

void bridge_log(const char *fmt, ...) {
    char    line[BRIDGE_LOG_MAX];
    va_list ap;
    va_start(ap, fmt);
    (void)vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    board_log_write(line);
}

/* --- The home's devices -------------------------------------------------------- */
static struct members table;

/* The devices of the board's list are the home's from the start (#61): once,
 * as soon as it can be read, long before a server can send them anything. */
static struct members *devices(uint32_t now_ms) {
    static bool done;
    if (!done && board_devices_is_ready()) {
        done       = true;
        unsigned n = 0;
        for (unsigned i = 0; i < MEMBERS_MAX; i++) {
            struct board_device d;
            uint8_t             ll[16] = {0xFE, 0x80};
            if (board_device_get(i, &d)) {
                memcpy(ll + 8, d.iid, 8);
                members_heard(&table, ll, now_ms);
                n++;
            }
        }
        bridge_log("devices: %u of the device list are devices of our network from the start", n);
    }
    return &table;
}

/* --- To a device ----------------------------------------------------------------- */
static const struct core_reader *reader;
static uint32_t                  at_ms; /* the last pass */

void core_reader_set(const struct core_reader *r) {
    reader = r;
}

bool core_message_send(const uint8_t iid[8], uint16_t udp_port, const uint8_t *coap, size_t len) {
    uint8_t ipv6[16] = {0xFE, 0x80};
    memcpy(ipv6 + 8, iid, 8);
    return members_has(devices(at_ms), ipv6) && board_message_send(iid, udp_port, coap, len);
}

/* --- From the devices ------------------------------------------------------------- */
#if BRIDGE_COORDINATOR
void bridge_uplink_poll(uint32_t now_ms) {
    struct bridge_joiner j;
    struct board_uplink  u;
    at_ms = now_ms;
    /* A device that has just paired is one of the home's. Nobody is told: that
     * is for a server. */
    while (board_joiner_peek(&j)) {
        members_heard(devices(now_ms), j.ipv6, now_ms);
        bridge_joiner_wipe(&j);
        board_joiner_pop();
        bridge_log("devices: a device has paired");
    }
    while (board_uplink_peek(&u)) {
        /* It opened under our network key: a device of our network. */
        members_heard(devices(now_ms), u.ipv6, now_ms);
        if (reader != NULL) {
            (void)reader->uplink(u.ipv6, u.coap, u.len, now_ms);
        }
        board_uplink_pop();
    }
}
#else
static const struct bridge_server *server;
static struct uplink_hold          hold;

void bridge_server_set(const struct bridge_server *s) {
    server = s;
}

struct members *bridge_server_devices(uint32_t now_ms) {
    return devices(now_ms);
}

bool bridge_server_receive(const uint8_t  ipv6[16],
                           uint16_t       udp_port,
                           const uint8_t *coap,
                           size_t         len) {
    if (!members_has(devices(at_ms), ipv6)) {
        return false;
    }
    if (reader != NULL) {
        reader->downlink(ipv6, coap, len);
    }
    return core_message_send(ipv6 + 8, udp_port, coap, len);
}

static bool peek(void *ctx, struct board_uplink *u) {
    (void)ctx;
    return board_uplink_peek(u);
}

static void pop(void *ctx) {
    (void)ctx;
    board_uplink_pop();
}

static bool must_wait(void *ctx, const uint8_t ipv6[16]) {
    (void)ctx;
    return server != NULL && server->must_wait(ipv6);
}

/* The CoAP Message ID, for the log (0 if there is none). */
static unsigned mid_of(const struct board_uplink *u) {
    return u->len >= 4u ? (unsigned)(u->coap[2] << 8 | u->coap[3]) : 0u;
}

static void on_hold(void *ctx, const struct board_uplink *u) {
    (void)ctx;
    bridge_log("relay: message from a new device (mid %04x) held until the server knows of it "
               "(at most %u s; %u held)",
               mid_of(u),
               UPLINK_HOLD_MS / 1000u,
               uplink_hold_count(&hold));
}

static bool deliver(void *ctx, const struct board_uplink *u, const struct uplink_hold_rel *rel) {
    (void)ctx;
    /* It opened under our network key: a device of our network. */
    members_heard(devices(at_ms), u->ipv6, at_ms);
    if (reader != NULL && reader->uplink(u->ipv6, u->coap, u->len, at_ms)) {
        return true;
    }
    if (server != NULL && !server->send(u->ipv6, u->udp_port, u->coap, u->len)) {
        return false; /* not now: it stays the next one */
    }
    if (rel != NULL) {
        bridge_log("relay: message from a new device (mid %04x) held %lu ms: goes on%s",
                   mid_of(u),
                   (unsigned long)rel->held_ms,
                   rel->capped ? ", at the limit, before the server knows of it" : "");
    }
    return true;
}

static void *borrow(void *ctx, size_t n) {
    (void)ctx;
    static bool refused; /* asked again on every pass: one line is enough */
    void       *p = board_memory_borrow(n);
    if (p == NULL && !refused) {
        bridge_log(
            "relay: no memory to hold a new device's messages aside: they wait in the queue");
    }
    refused = p == NULL;
    return p;
}

static void give_back(void *ctx, void *p) {
    (void)ctx;
    board_memory_give_back(p);
}

void bridge_uplink_poll(uint32_t now_ms) {
    static const struct uplink_hold_io io = {
        .peek      = peek,
        .pop       = pop,
        .held      = must_wait,
        .deliver   = deliver,
        .on_hold   = on_hold,
        .borrow    = borrow,
        .give_back = give_back,
    };
    at_ms = now_ms;
    uplink_hold_run(&hold, &io, now_ms);
}
#endif
