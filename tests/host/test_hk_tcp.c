/* HomeKit's TCP streams (src/homekit/hk_tcp.c) over the real lwIP, against
 * clients in the same stack, with one stream as in the default HomeKit image
 * and a small stand-in for the ADK. */
#include "homekit/hk_tcp.h"

/* lwIP keeps its memory for two connections, one for each client below. */
#undef HK_TCP_STREAMS
#define HK_TCP_STREAMS 1u
#include "homekit/hk_tcp.c"

#include "test.h"

#include "lwip/inet_chksum.h"
#include "lwip/init.h"
#include "lwip/ip4.h"
#include "lwip/netif.h"
#include "lwip/priv/tcp_priv.h"
#include "lwip/timeouts.h"

#include <stdlib.h>

#define PORT 7889u

static uint32_t now_ms = 1000;
u32_t           sys_now(void) {
    return now_ms;
}

uint32_t rng_u32(void) {
    static uint32_t x = 12345;
    return x          = x * 1103515245u + 12345u;
}

void log_printf(const char *fmt, ...) {
    (void)fmt;
}

void fw_panic(const char *what, const char *file, int line) {
    printf("%s:%d: %s\n", file, line, what);
    abort();
}

void HAPPlatformAbort(void) {
    abort();
}

static bool more; /* what hk_tcp_poll() said last */

/* --- An interface that hands back what it is given ---------------------------------- */
static struct pbuf *wire[64];
static unsigned     wire_n;
static struct netif nif;

static err_t out(struct netif *n, struct pbuf *p, const ip4_addr_t *to) {
    (void)n;
    (void)to;
    CHECK(wire_n < 64u);
    wire[wire_n++] = pbuf_clone(PBUF_RAW, PBUF_POOL, p);
    CHECK(wire[wire_n - 1u] != NULL);
    return ERR_OK;
}

static err_t nif_init(struct netif *n) {
    n->output = out;
    n->mtu    = 1500;
    return ERR_OK;
}

static void after_poll(void);
static void turn(unsigned ms) {
    for (unsigned i = 0; i < ms; i += 50u) {
        for (unsigned k = 0; k < 8u && wire_n; k++) {
            struct pbuf *p = wire[0];
            memmove(wire, wire + 1, --wire_n * sizeof wire[0]);
            (void)nif.input(p, &nif);
        }
        sys_check_timeouts();
        more = hk_tcp_poll();
        after_poll();
        now_ms += 50u;
    }
}

/* --- A client ------------------------------------------------------------------------ */
struct client {
    struct tcp_pcb *pcb;
    char            text[8192];
    size_t          n;
    bool            up, end, lost, deaf;
};

static err_t c_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err) {
    struct client *c = arg;
    (void)err;
    if (p == NULL) {
        c->end = true;
        return ERR_OK;
    }
    if (c->deaf) {
        return ERR_MEM;
    }
    CHECK(c->n + p->tot_len < sizeof c->text);
    c->n += pbuf_copy_partial(p, c->text + c->n, p->tot_len, 0);
    tcp_recved(pcb, p->tot_len);
    pbuf_free(p);
    return ERR_OK;
}

static void c_err(void *arg, err_t err) {
    struct client *c = arg;
    (void)err;
    c->pcb  = NULL;
    c->lost = true;
}

static err_t c_up(void *arg, struct tcp_pcb *pcb, err_t err) {
    (void)pcb;
    (void)err;
    ((struct client *)arg)->up = true;
    return ERR_OK;
}

static void c_open(struct client *c) {
    memset(c, 0, sizeof *c);
    c->pcb = tcp_new();
    CHECK(c->pcb != NULL);
    tcp_arg(c->pcb, c);
    tcp_recv(c->pcb, c_recv);
    tcp_err(c->pcb, c_err);
    CHECK(tcp_connect(c->pcb, netif_ip_addr4(&nif), PORT, c_up) == ERR_OK);
    turn(500);
}

static void c_ask(struct client *c, const char *what) {
    CHECK(tcp_write(c->pcb, what, (u16_t)strlen(what), TCP_WRITE_FLAG_COPY) == ERR_OK);
    (void)tcp_output(c->pcb);
}

static void c_close(struct client *c) {
    if (c->pcb) {
        tcp_arg(c->pcb, NULL);
        tcp_err(c->pcb, NULL);
        tcp_recv(c->pcb, NULL);
        CHECK(tcp_close(c->pcb) == ERR_OK);
        c->pcb = NULL;
    }
    turn(500);
}

static struct client a, b;

/* --- The ADK's side ------------------------------------------------------------------ */
static HAPPlatformTCPStreamRef stream;  /* 0: none */
static bool                    session; /* freed a pass after its stream, as the ADK does */
static unsigned                accepts, refusals;
static char                    got[64];
static size_t                  got_n;

static void on_stream(HAPPlatformTCPStreamManagerRef m,
                      HAPPlatformTCPStreamRef        ref,
                      HAPPlatformTCPStreamEvent      ev,
                      void                          *ctx) {
    size_t n = 0;
    (void)ctx;
    CHECK(ev.hasBytesAvailable);
    if (HAPPlatformTCPStreamRead(m, ref, got + got_n, sizeof got - got_n, &n) != kHAPError_None
        || n == 0) {
        HAPPlatformTCPStreamClose(m, ref);
        stream = 0;
        n      = 0;
    }
    got_n += n;
}

static void on_listen(HAPPlatformTCPStreamManagerRef m, void *ctx) {
    (void)ctx;
    if (HAPPlatformTCPStreamManagerAcceptTCPStream(m, &stream) != kHAPError_None) {
        refusals++;
        return;
    }
    if (session) {
        refusals++;
        HAPPlatformTCPStreamClose(m, stream);
        stream = 0;
        return;
    }
    session = true;
    accepts++;
    got_n = 0;
    HAPPlatformTCPStreamUpdateInterests(
        m, stream, (HAPPlatformTCPStreamEvent){.hasBytesAvailable = true}, on_stream, NULL);
}

static bool idle_out; /* the ADK's idle timer ends the stream */
static void after_poll(void) {
    /* Its timers, which run after the streams: the clean-up set by the last
     * pass's, then the idle one. */
    session = stream != 0;
    if (idle_out && stream != 0) {
        idle_out = false;
        HAPPlatformTCPStreamClose(&manager, stream);
        stream = 0;
    }
}

/* A second connection waits its turn without keeping the net task awake,
 * and is served, with what it sent meanwhile, once the first has gone. */
static void test_waits(void) {
    c_open(&a);
    c_ask(&a, "one");
    turn(500);
    CHECK(accepts == 1u && got_n == 3u && !more);
    c_open(&b);
    c_ask(&b, "two");
    for (unsigned i = 0; i < 100u; i++) {
        turn(50);
        CHECK(!more);
    }
    CHECK(b.up && !b.lost && accepts == 1u && refusals == 0 && manager.n_pending == 1u);
    c_close(&a);
    turn(1000);
    CHECK(accepts == 2u && got_n == 3u && memcmp(got, "two", 3) == 0 && !more);
    c_close(&b);
    turn(1000);
    CHECK(stream == 0 && manager.n_pending == 0);
}

/* One that leaves while it waits does not take the stream afterwards. */
static void test_leaves(void) {
    const unsigned before = accepts;
    turn(150000);
    c_open(&a);
    c_open(&b);
    CHECK(manager.n_pending == 1u);
    c_close(&b);
    turn(1000);
    CHECK(manager.n_pending == 0 && !a.lost);
    c_close(&a);
    turn(1000);
    CHECK(accepts == before + 1u && stream == 0 && !more);
    turn(150000);
    CHECK(tcp_active_pcbs == NULL);
}

/* The first is ended by the ADK's idle timer, not by its client: the one
 * that waits is served then too. */
static void test_idle(void) {
    const unsigned before = accepts;
    c_open(&a);
    c_open(&b);
    c_ask(&b, "two");
    turn(500);
    idle_out = true;
    turn(1000);
    CHECK(a.end && !b.lost && accepts == before + 2u && refusals == 0);
    CHECK(got_n == 3u && memcmp(got, "two", 3) == 0);
    c_close(&a);
    c_close(&b);
    turn(150000);
}

/* A new list of devices: the ADK closes its listener and every stream, and
 * opens again. The connection the bridge closed keeps the port in TIME_WAIT. */
static void test_reopen(void) {
    const unsigned before = accepts;
    c_open(&a);
    CHECK(accepts == before + 1u);
    HAPPlatformTCPStreamManagerCloseListener(&manager);
    CHECK(!HAPPlatformTCPStreamManagerIsListenerOpen(&manager));
    idle_out = true;
    turn(500);
    CHECK(a.end);
    c_close(&a);
    turn(1000);
    CHECK(tcp_tw_pcbs != NULL);
    c_open(&b); /* refused while it is closed */
    CHECK(b.lost && accepts == before + 1u);
    HAPPlatformTCPStreamManagerOpenListener(&manager, on_listen, NULL);
    CHECK(HAPPlatformTCPStreamManagerIsListenerOpen(&manager));
    c_open(&b);
    c_ask(&b, "new");
    turn(500);
    CHECK(b.up && !b.lost && accepts == before + 2u && got_n == 3u && memcmp(got, "new", 3) == 0);
    c_close(&b);
    turn(1000);
}

/* A connection's first packet alone, from 10.0.0.x. The answer is thrown
 * away, so the connection stays half open. */
static void syn_only(uint8_t x) {
    struct pbuf *p = pbuf_alloc(PBUF_RAW, IP_HLEN + TCP_HLEN, PBUF_POOL);
    CHECK(p != NULL);
    memset(p->payload, 0, p->len);
    struct ip_hdr *i = p->payload;
    ip4_addr_t     src, dst;
    IP4_ADDR(&src, 10, 0, 0, x);
    IP4_ADDR(&dst, 10, 0, 0, 1);
    IPH_VHL_SET(i, 4, 5);
    IPH_LEN_SET(i, lwip_htons(IP_HLEN + TCP_HLEN));
    IPH_TTL_SET(i, 64);
    IPH_PROTO_SET(i, IP_PROTO_TCP);
    ip4_addr_copy(i->src, src);
    ip4_addr_copy(i->dest, dst);
    IPH_CHKSUM_SET(i, inet_chksum(i, IP_HLEN));
    struct tcp_hdr *t = (struct tcp_hdr *)((uint8_t *)p->payload + IP_HLEN);
    t->src            = lwip_htons((u16_t)(4000u + x));
    t->dest           = lwip_htons(PORT);
    t->seqno          = lwip_htonl(1);
    t->wnd            = lwip_htons(1000);
    TCPH_HDRLEN_FLAGS_SET(t, 5, TCP_SYN);
    pbuf_remove_header(p, IP_HLEN);
    t->chksum = ip_chksum_pseudo(p, IP_PROTO_TCP, TCP_HLEN, &src, &dst);
    pbuf_add_header(p, IP_HLEN);
    CHECK(nif.input(p, &nif) == ERR_OK);
    while (wire_n) {
        pbuf_free(wire[--wire_n]);
    }
}

/* Half-open connections take every control block; the server's connection
 * (src/server/tls.c, tcp_new) still gets one. */
static void test_half_open(void) {
    turn(150000);
    CHECK(tcp_active_pcbs == NULL && tcp_tw_pcbs == NULL);
    for (uint8_t x = 50; x < 50u + MEMP_NUM_TCP_PCB; x++) {
        syn_only(x);
    }
    unsigned n = 0;
    for (struct tcp_pcb *p = tcp_active_pcbs; p; p = p->next) {
        CHECK(p->state == SYN_RCVD && p->prio < TCP_PRIO_NORMAL);
        n++;
    }
    CHECK_EQ(n, MEMP_NUM_TCP_PCB);
    struct tcp_pcb *server = tcp_new();
    CHECK(server != NULL);
    if (server) {
        tcp_abort(server);
    }
}

int main(void) {
    ip4_addr_t ip, mask, gw;
    IP4_ADDR(&ip, 10, 0, 0, 1);
    IP4_ADDR(&mask, 255, 255, 255, 0);
    IP4_ADDR(&gw, 10, 0, 0, 1);
    lwip_init();
    CHECK(netif_add(&nif, &ip, &mask, &gw, NULL, nif_init, ip4_input) != NULL);
    netif_set_default(&nif);
    netif_set_up(&nif);
    netif_set_link_up(&nif);
    turn(100);
    (void)hk_tcp_manager(PORT);
    HAPPlatformTCPStreamManagerOpenListener(&manager, on_listen, NULL);
    test_waits();
    test_leaves();
    test_idle();
    test_reopen();
    test_half_open();
    return TEST_REPORT("test_hk_tcp");
}
