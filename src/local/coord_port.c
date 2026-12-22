/* The bridge with no server (SERVER_MODE=none, docs/coordinator.md, stage
 * H6a): this file takes the place of src/session.c behind src/session.h.
 * Each device's request goes to the local framework, which answers it
 * (framework/include/framework.h) through the radio task's queue, as a server's
 * answer would go, and the time comes from a time server (coord_sntp.h).
 * Nothing is sent to a device that did not ask, except a local protocol's
 * commands, the zones' schedules and a read of a zone's state from its owner.
 *
 * The bridge itself is updated over the home network by the owner's tool
 * (coord_update.h). */
#include "session.h"

#include "coord_sntp.h"
#include "update_direct/coord_update.h"
#include "update_direct/coord_update_port.h"

#include "board.h"
#include "devlist.h"
#include "fault_led.h"
#include "framework.h"
#include "framework_port.h"
#include "identity.h"
#include "link.h"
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

static uint32_t now_ms(void) {
    return (uint32_t)xTaskGetTickCount() * portTICK_PERIOD_MS;
}

bool session_ready(void) {
    return ready && coord_update_signed_in();
}

bool session_unix_time(uint32_t *now) {
    return framework_clock_get(now_ms(), now);
}

/* --- To the devices ----------------------------------------------------------- */
/* As the session's: only to a device of our network (src/members.h). */
bool port_message_send(const uint8_t iid[8], const uint8_t *coap, size_t len) {
    uint8_t         f[FRAME_HDR + PORT_SEND_MAX];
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
/* --- From the devices --------------------------------------------------------- */
static void take(const uint8_t *msg, size_t n) {
    if (n < FRAME_HDR) {
        return;
    }
    size_t cl = (size_t)(msg[26] << 8 | msg[27]);
    /* It opened under our network key: a device of our network. */
    members_heard(&members, msg + 3, now_ms());
    if (cl > n - FRAME_HDR) {
        LOG("coord: a device's message is cut short (%u bytes)", (unsigned)cl);
        return;
    }
    (void)framework_uplink_receive(msg + 3, msg + FRAME_HDR, cl, now_ms());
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
    bool had = framework_clock_get(now_ms(), &was);
    if (!coord_sntp_reply(b, n, ntp.nonce, &t) || !framework_clock_set(t, now_ms())) {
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
    bool on = net_up && (framework_clock_get(now_ms(), &t) || (now_ms() / LED_BLINK_MS & 1u) != 0);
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
    coord_update_port_poll(now_ms());
    ntp_poll(net_up);
    leds(net_up);
}

void session_log_minute(void) {
    framework_minute_log();
}
