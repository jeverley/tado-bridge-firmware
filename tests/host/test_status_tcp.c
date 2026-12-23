/* The status page's TCP port (src/status/status_tcp.c) over the real lwIP
 * with the firmware's options (src/lwipopts.h), against a client in the same
 * stack: what one interface sends comes back to it. */
#include "status_page.h"
#include "status/status_tcp.h"

#include "test.h"

#include "lwip/init.h"
#include "lwip/ip4.h"
#include "lwip/netif.h"
#include "lwip/priv/tcp_priv.h"
#include "lwip/timeouts.h"

#include <stdlib.h>
#include <string.h>

const char build_id[8] = "abc1234";

/* --- The board's and the framework's side ----------------------------------------- */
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

#define LINES 60u
size_t status_page_next(unsigned *at, char *out) {
    if (*at == LINES) {
        return 0;
    }
    return (size_t)snprintf(
        out, STATUS_PAGE_LINE_MAX, "line %03u ........................\n", (*at)++);
}

bool status_page_input(struct status_page_request *r, const uint8_t *p, size_t n) {
    r->other = r->n == 0 ? p[0] != 'G' : r->other;
    r->n     = 1;
    return n != 0 && p[n - 1u] == '\n';
}

const char *status_page_header(const struct status_page_request *r) {
    return r->other ? "404\r\n\r\n" : "200\r\n\r\n";
}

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

static void turn(unsigned ms) {
    for (unsigned i = 0; i < ms; i += 50u) {
        for (unsigned k = 0; k < 8u && wire_n; k++) {
            struct pbuf *p = wire[0];
            memmove(wire, wire + 1, --wire_n * sizeof wire[0]);
            (void)nif.input(p, &nif);
        }
        sys_check_timeouts();
        status_page_poll(now_ms);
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
    CHECK(tcp_connect(c->pcb, netif_ip_addr4(&nif), STATUS_PAGE_TCP_PORT, c_up) == ERR_OK);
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

/* The page is whole, comes again and again, and leaves nothing behind. */
static void test_page(void) {
    for (unsigned i = 0; i < 30u; i++) {
        c_open(&a);
        CHECK(a.up);
        c_ask(&a, "GET / HTTP/1.1\r\n");
        c_ask(&a, "\r\n");
        turn(5000);
        CHECK(a.end && !a.lost);
        CHECK(strncmp(a.text, "200\r\n\r\nline 000 ", 16) == 0);
        char last[16];
        snprintf(last, sizeof last, "line %03u ", LINES - 1u);
        CHECK(strstr(a.text, last) != NULL);
        CHECK_EQ(a.n, 7u + LINES * 34u);
        c_close(&a);
    }
    CHECK(tcp_active_pcbs == NULL);
}

static void test_refused(void) {
    c_open(&a);
    c_ask(&a, "POST / HTTP/1.1\r\n\r\n");
    turn(1000);
    CHECK(a.end && strcmp(a.text, "404\r\n\r\n") == 0);
    c_close(&a);
}

/* One at a time; a client that says nothing, or takes nothing, is dropped
 * after a while and the next one is served. */
static void test_slow(void) {
    c_open(&a);
    c_open(&b);
    CHECK(b.lost && !a.lost);
    turn(21000);
    CHECK(a.lost);
    c_open(&a);
    a.deaf = true;
    c_ask(&a, "GET / HTTP/1.1\r\n\r\n");
    turn(26000);
    CHECK(a.lost || a.end);
    c_close(&a);
    c_open(&a);
    c_ask(&a, "GET / HTTP/1.1\r\n\r\n");
    turn(5000);
    CHECK(a.end && a.n > 1000u);
    c_close(&a);
}

/* With every connection in use, a new one of the server's, a protocol's or the
 * update's takes the page's, and the page never takes one of theirs. */
static void test_gives_way(u8_t prio) {
    turn(150000); /* closed ones have gone */
    c_open(&a);
    CHECK(a.up && !a.lost);
    struct tcp_pcb *p[MEMP_NUM_TCP_PCB];
    for (unsigned i = 0; i + 1u < MEMP_NUM_TCP_PCB; i++) {
        p[i] = tcp_alloc(prio);
        CHECK(p[i] != NULL);
    }
    turn(500);
    CHECK(a.lost && tcp_active_pcbs == NULL); /* the page's side was reset */
    /* That left one free, for the client. The page's side finds none. */
    c_open(&a);
    turn(2000);
    CHECK(!a.up && a.n == 0);
    c_close(&a);
    for (unsigned i = 0; i + 1u < MEMP_NUM_TCP_PCB; i++) {
        tcp_abort(p[i]);
    }
    /* And with room again it answers. */
    c_open(&a);
    c_ask(&a, "GET / HTTP/1.1\r\n\r\n");
    turn(5000);
    CHECK(a.end && a.n > 1000u);
    c_close(&a);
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
    test_page();
    test_refused();
    test_slow();
    test_gives_way(TCP_PRIO_NORMAL);
    test_gives_way(LOCAL_TCP_PRIO);
    return TEST_REPORT("test_status_tcp");
}
