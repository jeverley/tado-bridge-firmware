/* The bridge with no server (SERVER_MODE=none, docs/coordinator.md, stage
 * H6a): this file takes the place of src/session.c behind src/session.h.
 * Each device's request is answered here (coord_answer.h) through the
 * radio task's queue, as a server's answer would be, and the time comes
 * from a time server (coord_clock.h). Nothing is sent to a device that did
 * not ask, except a local protocol's commands, the zones' schedules (coord_schedule.h) and a
 * read of a zone's state from its owner (src/local/model/zone_feed.h).
 *
 * The bridge itself is updated over the home network by the owner's tool
 * (coord_update.h). */
#include "session.h"

#include "coord_answer.h"
#include "coord_clock.h"
#include "coord_schedule.h"
#include "coord_update.h"
#include "coord_update_port.h"
#include "coord_zones.h"

#include "board.h"
#include "devlist.h"
#include "fault_led.h"
#include "identity.h"
#include "link.h"
#include "local/model/zone_feed.h"
#include "log.h"
#include "members.h"
#include "pair_found.h"
#include "radio.h"
#include "relay.h"
#include "rng.h"
#include "server_mode.h"

#include "lwip/dhcp.h"
#include "lwip/dns.h"
#include "lwip/pbuf.h"
#include "lwip/udp.h"

#include "FreeRTOS.h"
#include "task.h"

#include "mbedtls/platform_util.h"

#include <string.h>

#if !SERVER_MODE_NONE || !LOCAL_FRAMEWORK
#error "only for SERVER_MODE=none, which needs LOCAL_FRAMEWORK=1"
#endif

#define FRAME_HDR        RELAY_HDR_LEN
#define DIR_DOWNLINK     0x0002u
#define LED_BLINK_MS     250u
#define UPLINKS_PER_PASS 16u
#define NTP_PORT         123u

static struct members members;
static uint8_t        up_msg[RELAY_MSG_MAX];
static bool           ready; /* an identity, and the network is up */

/* The last minute's, for the log. */
static uint32_t answered[COORD_KINDS], not_queued, own_answers, documents;

static uint32_t now_ms(void) {
    return (uint32_t)xTaskGetTickCount() * portTICK_PERIOD_MS;
}

bool session_ready(void) {
    return ready && coord_update_signed_in();
}

bool session_unix_time(uint32_t *now) {
    return coord_clock_get(now_ms(), now);
}

/* --- To the devices ----------------------------------------------------------- */
/* As the session's: only to a device of our network (src/members.h). */
bool zone_feed_port_send(const uint8_t iid[8], const uint8_t *coap, size_t len) {
    uint8_t         f[FRAME_HDR + COORD_ZONES_ANSWER_MAX];
    struct coap_msg m;
    uint8_t         ipv6[16] = {0xFE, 0x80};
    memcpy(ipv6 + 8, iid, 8);
    if (len > sizeof f - FRAME_HDR || !coap_parse(coap, len, &m)
        || members_downlink(&members, ipv6, &m) != MEMBERS_DOWN_RELAY) {
        return false;
    }
    relay_frame_header(f, ipv6, RELAY_PORT_COAP, len);
    f[0] = (uint8_t)(DIR_DOWNLINK >> 8);
    f[1] = (uint8_t)DIR_DOWNLINK;
    memcpy(f + FRAME_HDR, coap, len);
    bool queued = link_downlink_put(f, FRAME_HDR + len);
    radio_notify_link();
    return queued;
}
_Static_assert(COORD_ANSWER_MAX <= COORD_ZONES_ANSWER_MAX, "every answer fits");

void zone_feed_port_random(uint8_t *out, size_t n) {
    rng_bytes(out, n);
}

/* --- From the devices --------------------------------------------------------- */
static void log_answer(enum coord_kind k, const struct coap_msg *m) {
    char path[48];
    switch (k) {
        case COORD_SIGN_IN:
            LOG("coord: a device signed in (mid %04x)", (unsigned)m->mid);
            break;
        case COORD_NO_DOCUMENT:
            coord_path(m, path, sizeof path);
            LOG("coord: GET %s (mid %04x) from a device that holds none, or lost its place: 5.03. "
                "It is in no zone, or its zone cannot be set up here",
                path,
                (unsigned)m->mid);
            break;
        case COORD_UNKNOWN:
            coord_path(m, path, sizeof path);
            LOG("coord: NOT KNOWN: code 0.%02u %s (mid %04x, %u bytes): 4.04",
                (unsigned)(m->code & 31u),
                path,
                (unsigned)m->mid,
                (unsigned)m->payload_len);
            break;
        default:
            break;
    }
}

static void take(const uint8_t *msg, size_t n) {
    struct coap_msg m;
    if (n < FRAME_HDR) {
        return;
    }
    const uint8_t *ipv6 = msg + 3, *coap = msg + FRAME_HDR;
    size_t         cl = (size_t)(msg[26] << 8 | msg[27]);
    /* It opened under our network key: a device of our network. */
    members_heard(&members, ipv6, now_ms());
    if (cl > n - FRAME_HDR || !coap_parse(coap, cl, &m)) {
        LOG("coord: a device's message is not CoAP (%u bytes)", (unsigned)cl);
        return;
    }
    if (zone_feed_answer(ipv6, coap, cl, now_ms() / 1000u)) {
        own_answers++;
        return;
    }
    zone_feed_uplink(ipv6, coap, cl, now_ms() / 1000u);

    uint8_t out[COORD_ZONES_ANSWER_MAX];
    size_t  len;
    int     slot = zone_feed_port_slot(ipv6 + 8);
    if (slot >= 0 && coord_zones_answer((uint8_t)slot, &m, out, &len)) {
        documents++;
        if (zone_feed_port_send(ipv6 + 8, out, len)) {
            zone_feed_downlink(ipv6, out, len);
        } else {
            not_queued++;
        }
        return;
    }
    uint32_t        t;
    bool            timed = coord_clock_get(now_ms(), &t);
    enum coord_kind k     = coord_answer(ipv6 + 8, &m, timed ? &t : NULL, out, &len);
    answered[k]++;
    log_answer(k, &m);
    if (len == 0) {
        return;
    }
    if (!zone_feed_port_send(ipv6 + 8, out, len)) {
        not_queued++; /* the device repeats its request */
        return;
    }
    zone_feed_downlink(ipv6, out, len);
}

/* A device that has just paired is one of ours. Nobody is told: with a
 * server this is its joiner report. */
static void joiners(void) {
    struct pair_found_report r;
    while (pair_found_peek(&r)) {
        members_heard(&members, r.ipv6, now_ms());
        mbedtls_platform_zeroize(&r, sizeof r); /* holds the network key */
        pair_found_pop();
        LOG("coord: a device has paired");
    }
}

/* As the session's: the device list's devices are ours from the start. */
static void members_from_list(void) {
    static bool done;
    if (done || !devlist_ready()) {
        return;
    }
    done = true;
    for (unsigned i = 0; i < devlist_count(); i++) {
        uint8_t ll[16] = {0xFE, 0x80};
        bool    ok     = false;
        /* The radio task may append meanwhile (higher priority): ask again. */
        for (unsigned t = 0; t < 4u && !ok; t++) {
            ok = devlist_entry(i, ll + 8);
        }
        if (ok) {
            members_heard(&members, ll, now_ms());
        }
    }
}

/* --- The time ----------------------------------------------------------------- */
static struct {
    struct udp_pcb *pcb;
    ip_addr_t       router; /* the network's time server, any if it names none */
    ip_addr_t       asked;
    uint8_t         nonce[COORD_SNTP_NONCE];
    bool            waiting;
    unsigned        requests, unanswered;
    uint32_t        last_ms;
} ntp;

/* From lwIP's DHCP client: option 42 of the lease, none if num is 0. */
void dhcp_set_ntp_servers(u8_t num, const ip4_addr_t *addrs) {
    if (num != 0) {
        ip_addr_copy_from_ip4(ntp.router, addrs[0]);
    } else {
        ip_addr_set_any(0, &ntp.router);
    }
}

static void
ntp_received(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *addr, u16_t port) {
    uint8_t  b[COORD_SNTP_LEN];
    uint32_t t, was;
    (void)arg;
    (void)pcb;
    size_t n = pbuf_copy_partial(p, b, sizeof b, 0);
    pbuf_free(p);
    if (!ntp.waiting || port != NTP_PORT || !ip_addr_eq(addr, &ntp.asked)) {
        return;
    }
    bool had = coord_clock_get(now_ms(), &was);
    if (!coord_sntp_reply(b, n, ntp.nonce, &t) || !coord_clock_set(t, now_ms())) {
        LOG("coord: the time server has no usable time; asking again");
        return;
    }
    ntp.waiting    = false;
    ntp.unanswered = 0;
    if (!had) {
        LOG("coord: the time is known (unix %lu)", (unsigned long)t);
    } else if ((int32_t)(was - t) > 2 || (int32_t)(was - t) < -2) {
        LOG("coord: the clock was %ld s off", (long)(int32_t)(was - t));
    }
}

static void ntp_send(const ip_addr_t *to) {
    struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, COORD_SNTP_LEN, PBUF_RAM);
    if (p == NULL) {
        return; /* the next request is due anyway */
    }
    rng_bytes(ntp.nonce, sizeof ntp.nonce);
    coord_sntp_request(p->payload, ntp.nonce);
    ntp.asked   = *to;
    ntp.waiting = true;
    (void)udp_sendto(ntp.pcb, p, to, NTP_PORT);
    pbuf_free(p);
}

static void ntp_found(const char *name, const ip_addr_t *addr, void *arg) {
    (void)name;
    (void)arg;
    if (addr != NULL) {
        ntp_send(addr);
    }
}

/* The router's server first, then in turn with the public one, so that
 * neither being silent leaves the bridge without the time. */
static void ntp_poll(bool net_up) {
    static bool was_up;
    bool        first = net_up && !was_up;
    was_up            = net_up;
    if (!net_up) {
        return;
    }
    if (ntp.pcb == NULL) {
        ntp.pcb = udp_new();
        if (ntp.pcb == NULL) {
            return;
        }
        udp_recv(ntp.pcb, ntp_received, NULL);
    }
    if (!first && now_ms() - ntp.last_ms < coord_sntp_wait_ms(ntp.unanswered)) {
        return;
    }
    if (first || ntp.unanswered == 0) {
        ntp.requests = 0;
    }
    ntp.last_ms = now_ms();
    ntp.waiting = false;
    ntp.unanswered++;
    if (!ip_addr_isany(&ntp.router) && ntp.requests++ % 2u == 0) {
        ntp_send(&ntp.router);
        return;
    }
    ip_addr_t a;
    if (dns_gethostbyname(NTP_SERVER, &a, ntp_found, NULL) == ERR_OK) {
        ntp_send(&a);
    }
}

/* --- src/session.h ------------------------------------------------------------ */
/* The cloud LED: on with the network and the time, blinking without the
 * time, off without the network. */
static void leds(bool net_up) {
    uint32_t t;
    bool     on = net_up && (coord_clock_get(now_ms(), &t) || (now_ms() / LED_BLINK_MS & 1u) != 0);
    board_led(LED_CLOUD, on);
}

void session_poll(bool net_up, const ip_addr_t *server, bool *busy) {
    static bool started;
    (void)server;
    *busy = false;
    if (identity_state() == IDENTITY_PENDING) {
        return;
    }
    const struct store_id *id = identity();
    if (!started) {
        started = true;
        LOG("coord: no server (SERVER_MODE=none): the bridge answers its devices itself%s",
            id ? "" : ". No bridge identity, so there is no radio network");
    }
    if (id == NULL) {
        board_led(LED_POWER, fault_led_on(FAULT_IDENTITY, now_ms())); /* as src/session.c */
        return;
    }
    members_from_list();
    joiners();
    for (unsigned i = 0; i < UPLINKS_PER_PASS; i++) {
        size_t n = link_uplink_peek(up_msg, sizeof up_msg);
        if (n == 0) {
            break;
        }
        take(up_msg, n);
        link_uplink_pop();
    }
    /* For the update task: an image is good that runs its network and that
     * the owner's tool has signed in to, so that it can be updated again.
     * Not the time: an outage of the internet never undoes an update. */
    ready = net_up;
    if (devlist_ready()) { /* before that every device would look gone */
        coord_zones_poll(now_ms());
        uint32_t t;
        bool     timed = coord_clock_get(now_ms(), &t);
        coord_schedule_poll(now_ms(), timed ? &t : NULL);
    }
    coord_update_port_poll(now_ms());
    ntp_poll(net_up);
    leds(net_up);
}

void session_log_minute(void) {
    uint32_t t;
    LOG("coord: 60 s: sign-ins %lu, time %lu (not known yet %lu), reports %lu, unchanged %lu, no "
        "document %lu, zone reads %lu, dial %lu, window %lu, not known %lu",
        (unsigned long)answered[COORD_SIGN_IN],
        (unsigned long)answered[COORD_TIME],
        (unsigned long)answered[COORD_NO_TIME],
        (unsigned long)answered[COORD_REPORT],
        (unsigned long)answered[COORD_KEEP],
        (unsigned long)answered[COORD_NO_DOCUMENT],
        (unsigned long)answered[COORD_ZONE_STATE],
        (unsigned long)answered[COORD_DIAL],
        (unsigned long)answered[COORD_WINDOW],
        (unsigned long)answered[COORD_UNKNOWN]);
    LOG("coord: 60 s: answers not sent (queue full) %lu, answers to the bridge's own commands %lu; "
        "time "
        "%s",
        (unsigned long)not_queued,
        (unsigned long)own_answers,
        coord_clock_get(now_ms(), &t) ? "known" : "NOT KNOWN");
    const struct zone_feed_counts *z = zone_feed_counts();
    LOG("coord: zones since the start: pushes read %lu, states asked for %lu, told %lu; commands "
        "sent again %lu, given up %lu",
        (unsigned long)z->pushes,
        (unsigned long)z->asked,
        (unsigned long)z->told,
        (unsigned long)z->resent,
        (unsigned long)z->given_up);
    uint64_t due   = coord_zones_due();
    unsigned n_due = 0;
    for (; due != 0; due &= due - 1u) {
        n_due++;
    }
    LOG("coord: 60 s: documents and states sent %lu; devices still to read theirs %u",
        (unsigned long)documents,
        n_due);
    const struct coord_schedule_counts w = coord_schedule_counts();
    LOG("coord: schedules %u, time zone %s; since the start: scheduled targets %s %lu, flash "
        "failures %lu",
        w.schedules,
        coord_schedule_time_zone_known() ? "set" : "NOT SET",
        LOCAL_SEND ? "written" : "due but not sent (built with LOCAL_SEND=0)",
        (unsigned long)w.targets,
        (unsigned long)w.failed);
    memset(answered, 0, sizeof answered);
    not_queued = own_answers = documents = 0;
}
