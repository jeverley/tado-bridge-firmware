/* The status page's port (src/web/web_tcp.c) over the real lwIP
 * with the firmware's options (src/lwipopts.h), against a client in the same
 * stack: what one interface sends comes back to it. Built a second time with no server, so with
 * the config page (bridge/include/config_page.h) behind the port. */
#include "web/web_tcp.h"
#if SERVER_MODE_NONE
#include "bridge.h"
#include "bridge_listener.h"
#include "config/config_access.h"
#include "config/config_change.h"
#include "config/config_edit.h"
#include "config/config_state.h"
#include "config/config_home.h"
#include "config/config_status.h"
#include "config_page.h"
#else
#include "status_page.h"
#endif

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

#if SERVER_MODE_NONE
#define TEST_NAME "test_config_tcp"
#else
#define TEST_NAME "test_web_tcp"
#endif
#if SERVER_MODE_NONE
#define OTHER "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"
void dhcp_set_ntp_servers(u8_t n, const ip4_addr_t *servers) {
    (void)n, (void)servers;
}
void board_random_get(uint8_t *out, size_t n) {
    static uint8_t x;
    memset(out, ++x, n);
}
static unsigned changes;
bool config_change_make(char *text, uint32_t now_ms, struct config_result *out) {
    CHECK(strcmp(text, "a change") == 0);
    changes++;
    *out = (struct config_result){"ok", 7, false};
    return true;
}
#define PIECES 80u
size_t config_home_next(unsigned *at, char *out) {
    return *at == PIECES ? 0 : (size_t)snprintf(out, PAGE_PIECE_MAX, "piece %03u%0300u\n", (*at)++, 0u);
}
size_t config_schedules_next(unsigned *at, uint32_t now_ms, char *out) {
    return 0;
}
const char *config_schedule_read(uint8_t zone, uint8_t *week, size_t *n) {
    return "busy";
}
size_t config_schedule_next(unsigned *at, const uint8_t *week, size_t n, char *out) {
    return 0;
}
/* The integrations' requests have a test of their own (test_config_api.c). */
bool config_access_get(uint8_t key[16]) {
    return false;
}
enum access config_access_check(char *said, const char *target) {
    return ACCESS_NO;
}
uint32_t config_access_nonce_next(void) {
    return 0;
}
void config_access_nonce_text(uint32_t nonce, char out[ACCESS_NONCE_MAX]) {
    *out = 0;
}
bool config_edit_start(struct config_edit *e, const struct state_of *of, const char *method) {
    return false;
}
void config_edit_methods_get(uint8_t kind, char out[EDIT_METHODS_MAX]) {
    out[0] = '\0';
}
void config_edit_put(struct config_edit *e, char c) {
}
void config_edit_make(struct config_edit *e,
                      bool                is_owner,
                      uint32_t            now_ms,
                      uint8_t            *week,
                      struct edit_result *out) {
}
uint16_t config_edit_code(enum bridge_rc rc) {
    return 409;
}
bool config_state_find(const char *path, struct state_of *of) {
    return false;
}
uint32_t config_state_sum(uint32_t sum, const char *s, size_t n) {
    return sum;
}
size_t config_week_next(
    unsigned *at, uint8_t zone, const uint8_t *week, size_t n, bool until, char *out) {
    return 0;
}
const char *config_change_word(enum bridge_rc rc) {
    return "";
}
enum bridge_rc bridge_schedule_get(uint8_t zone, uint8_t out[BRIDGE_SCHEDULE_MAX], size_t *n) {
    return BRIDGE_NO_ZONE;
}
enum bridge_rc bridge_schedule_until_changed_get(uint8_t zone, bool *on) {
    return BRIDGE_NO_ZONE;
}
size_t config_state_next(const struct state_of *of, unsigned *at, char *out, uint32_t *sum) {
    return 0;
}
size_t config_listener_text(char *out) {
    return 0 * (size_t)out[0];
}
const struct bridge_listener *bridge_listener_get(void) {
    return NULL;
}
size_t config_status_text(char *out) {
    return (size_t)snprintf(out, PAGE_PIECE_MAX, "how it is\n");
}
extern const char config_html[], config_html_end[];
static void page_check(const char *text, size_t n) {
    const char  *body = strstr(text, "\r\n\r\n");
    const size_t all  = (size_t)(config_html_end - config_html);
    CHECK(strncmp(text, "HTTP/1.1 200 OK\r\n", 17) == 0 && body != NULL);
    CHECK(body != NULL && n - (size_t)(body + 4 - text) == all && memcmp(body + 4, config_html, all) == 0);
}
#else
#define GOOD "200\r\n\r\n"
#define OTHER "404\r\n\r\n"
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
    return r->other ? OTHER : GOOD;
}
static void page_check(const char *text, size_t n) {
    char last[16];
    CHECK(strncmp(text, GOOD "line 000 ", sizeof GOOD - 1u + 9u) == 0);
    snprintf(last, sizeof last, "line %03u ", LINES - 1u);
    CHECK(strstr(text, last) != NULL);
    CHECK_EQ(n, sizeof GOOD - 1u + LINES * 34u);
}
#endif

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
        web_poll(now_ms);
        now_ms += 50u;
    }
}

/* --- A client ------------------------------------------------------------------------ */
struct client {
    struct tcp_pcb *pcb;
    char            text[65536];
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
    CHECK(tcp_connect(c->pcb, netif_ip_addr4(&nif), WEB_TCP_PORT, c_up) == ERR_OK);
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
        turn(12000); /* much less than the 20 s that an answer may take */
        CHECK(a.end && !a.lost);
        page_check(a.text, a.n);
        c_close(&a);
    }
    CHECK(tcp_active_pcbs == NULL);
}

static void test_refused(void) {
    c_open(&a);
    c_ask(&a, "POST / HTTP/1.1\r\n\r\n");
    turn(1000);
    CHECK(a.end && strcmp(a.text, OTHER) == 0);
    c_close(&a);
}

/* The next client waits while one asks, and is served after it with no new try of its own. */
static void test_waits(void) {
    c_open(&a);
    c_ask(&a, "GET / HT");
    turn(100);
    c_open(&b);
    CHECK(!b.up && !b.lost && !a.lost);
    c_ask(&a, "TP/1.1\r\n\r\n");
    turn(12000);
    CHECK(a.end && !a.lost && b.up && !b.lost);
    page_check(a.text, a.n);
    c_ask(&b, "GET / HTTP/1.1\r\n\r\n");
    turn(12000);
    CHECK(b.end && !b.lost);
    page_check(b.text, b.n);
    c_close(&a);
    c_close(&b);
}

/* One at a time; a client that says nothing gives way to the next. One that takes
 * nothing, or asks for nothing, is dropped after a while and the next one is served. */
static void test_slow(void) {
    c_open(&b);
    c_open(&a);
    CHECK(b.lost && !a.lost);
    c_ask(&a, "GET / HT");
    turn(100);
    turn(12000); /* lwIP as a client tries six times, each 3 s */
    c_open(&b);
    CHECK(!b.up && !b.lost && !a.lost);
    turn(12000);
    CHECK(a.lost && b.up);
    c_close(&b);
    c_open(&a);
    a.deaf = true;
    c_ask(&a, "GET / HTTP/1.1\r\n\r\n");
    turn(26000);
    CHECK(a.lost || a.end);
    c_close(&a);
    c_open(&a);
    c_ask(&a, "GET / HTTP/1.1\r\n\r\n");
    turn(12000);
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
    /* And with zone again it answers. */
    c_open(&a);
    c_ask(&a, "GET / HTTP/1.1\r\n\r\n");
    turn(12000);
    CHECK(a.end && a.n > 1000u);
    c_close(&a);
}

#if SERVER_MODE_NONE
static void ask(const char *what, const char *key) {
    char text[200];
    snprintf(text, sizeof text, "%s HTTP/1.1\r\nHost: 10.0.0.1\r\nX-Config-Key: %s\r\n\r\n", what, key);
    c_open(&a);
    c_ask(&a, text);
    turn(12000);
    CHECK(a.end && !a.lost);
    c_close(&a);
}

static void test_config(void) {
    char key[33] = {0};
    ask("GET /api/status", "none");
    CHECK(strstr(a.text, "how it is") != NULL);
    ask("POST /api/unlock", "none");
    const char *k = strstr(a.text, "\"key\":\"");
    CHECK(k != NULL && strstr(a.text, "waiting") != NULL);
    memcpy(key, k + 7, 32);
    ask("GET /api/home", key);
    CHECK(strstr(a.text, "403") != NULL && strstr(a.text, "piece") == NULL);
    config_page_press();
    ask("GET /api/home", key);
    CHECK(strstr(a.text, "piece 000") != NULL && strstr(a.text, "piece 079") != NULL);
    CHECK_EQ((size_t)(a.text + a.n - strstr(a.text, "piece 000")), PIECES * 317u);
    /* A change, its text in a packet of its own, is made once. */
    char text[200];
    snprintf(text, sizeof text, "POST /api/change HTTP/1.1\r\nHost: 10.0.0.1\r\nX-Config-Key: %s\r\n"
             "Content-Length: 8\r\n\r\n", key);
    c_open(&a);
    c_ask(&a, text);
    turn(500);
    CHECK(!a.end && changes == 0);
    c_ask(&a, "a change");
    turn(2000);
    CHECK(a.end && changes == 1u && strstr(a.text, "{\"result\":\"ok\",\"zone\":7}") != NULL);
    c_close(&a);
}

/* Requests one after another on one connection. */
static void test_kept(void) {
    static const char GET[] = "GET /api/status HTTP/1.1\r\nHost: 10.0.0.1\r\nX-Config-Key: none\r\n\r\n";
    static const char ANSWER_END[] = "\r\n\r\n00a\r\nhow it is\n\r\n0\r\n\r\n";
    c_open(&a);
    for (unsigned i = 0; i < 40u; i++) {
        a.n = 0;
        memset(a.text, 0, 1000);
        if (i % 2u) {
            c_ask(&a, GET);
        } else { /* in two packets */
            char half[21] = {0};
            memcpy(half, GET, 20);
            c_ask(&a, half);
            turn(100);
            c_ask(&a, GET + 20);
        }
        turn(1000);
        CHECK(!a.end && !a.lost && strstr(a.text, ANSWER_END) != NULL);
        CHECK(strstr(strstr(a.text, "HTTP/1.1") + 1, "HTTP/1.1") == NULL);
        turn(i == 20u ? 4500 : 500);
    }
    /* With nothing on its way it gives way at once, and in order. */
    c_open(&b);
    CHECK(a.end && !a.lost && b.up && !b.lost);
    c_ask(&b, "GET / HTTP/1.1\r\n\r\n");
    turn(12000);
    CHECK(b.end && !b.lost);
    page_check(b.text, b.n);
    c_close(&a);
    c_close(&b);
    /* While it asks it does not. */
    c_open(&a);
    c_ask(&a, GET);
    turn(1000);
    c_ask(&a, "GET /api/st");
    turn(100);
    turn(12000);
    c_open(&b);
    CHECK(!b.up && !b.lost && !a.lost && !a.end);
    turn(12000);
    CHECK(a.lost && b.up); /* and has no longer than any other */
    c_close(&a);
    c_close(&b);
    /* The other waits for this answer, and then goes first. */
    c_open(&a);
    c_ask(&a, GET);
    turn(1000);
    c_ask(&a, "GET /api/st");
    turn(100);
    c_open(&b);
    CHECK(!b.up && !b.lost && !a.end);
    c_ask(&a, GET + 11);
    turn(4000);
    CHECK(a.end && !a.lost && b.up && !b.lost);
    c_close(&a);
    c_close(&b);
    /* Left alone it is closed. */
    c_open(&a);
    c_ask(&a, GET);
    turn(5000);
    CHECK(!a.end && !a.lost);
    turn(2500);
    CHECK(a.end && !a.lost);
    c_close(&a);
    /* A client that closed its side has its answer and no more. */
    c_open(&a);
    CHECK(tcp_write(a.pcb, GET, sizeof GET - 1u, TCP_WRITE_FLAG_COPY) == ERR_OK);
    CHECK(tcp_shutdown(a.pcb, 0, 1) == ERR_OK);
    turn(1000);
    CHECK(a.end && !a.lost && strstr(a.text, "how it is") != NULL);
    c_close(&a);
    turn(150000);
    CHECK(tcp_active_pcbs == NULL);
}
#endif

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
    test_waits();
    test_slow();
#if SERVER_MODE_NONE
    test_config();
    test_kept();
#endif
    test_gives_way(TCP_PRIO_NORMAL);
    test_gives_way(LOCAL_TCP_PRIO);
    return TEST_REPORT(TEST_NAME);
}
