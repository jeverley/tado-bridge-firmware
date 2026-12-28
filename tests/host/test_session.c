/* The session as a whole (src/server/session.c): its real code for signing in,
 * pairing, reports, held uplinks and the home's devices, against a scripted
 * server and a pretend radio. What it checks is what a server and a device
 * see: every message, and their order.
 *
 * Only what the session sits on is pretend: the WebSocket (ws.h), the radio
 * task's queues (link.h, radio.h), the update task (fwupd_task.h), the
 * records in flash, the lights and the clock. The interface between the two
 * (docs/bridge-interfaces.md) is the real one: the framework's core (bridge/core)
 * on src/board/core.c.
 *
 * The session keeps its state in static variables, so every case runs in a
 * process of its own, as after a restart. Built for tanoclo and for tado's
 * cloud, each with and without a model that reads along. */
#include "board.h"
#include "board_interface.h"
#include "bridge_manage.h"
#include "build_id.h"
#include "coap.h"
#include "devlist.h"
#include "fwupd_task.h"
#include "heap_borrow.h"
#include "identity.h"
#include "image_desc.h"
#include "link.h"
#include "log.h"
#include "pair_found.h"
#include "pair_remote.h"
#include "radio.h"
#include "relay.h"
#include "rng.h"
#include "server/etag.h"
#include "server/pair_request.h"
#include "server/server_cfg.h"
#include "server/session.h"
#include "server/tls.h"
#include "server/ws.h"
#include "server_mode.h"
#include "test.h"
#include "watchdog.h"

#include "FreeRTOS.h"
#include "task.h"

#include <stdarg.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

#include "core/core.h"

#define HDR    RELAY_HDR_LEN
#define SERIAL "IB0000000001"
#define PAIR   "d/I/IB0000FT01000000000001/pair"
#define FOUND  PAIR "/found"

static const uint8_t KEY[16] = {
    0xA1, 0xB2, 0xC3, 0xD4, 0xE5, 0xF6, 0x17, 0x28, 0x39, 0x4A, 0x5B, 0x6C, 0x7D, 0x8E, 0x9F, 0xA0};
static const uint8_t OWN[16] = {0xFE, 0x80, 0, 0, 0, 0, 0, 0, 0x02, 0x1B, 0xC5, 1, 2, 3, 4, 5};
static const uint8_t A[16]   = {0xFE, 0x80, 0, 0, 0, 0, 0, 0, 0x02, 0x1B, 0xC5, 9, 9, 9, 9, 0x0A};
static const uint8_t B[16]   = {0xFE, 0x80, 0, 0, 0, 0, 0, 0, 0x02, 0x1B, 0xC5, 9, 9, 9, 9, 0x0B};
static const uint8_t C[16]   = {0xFE, 0x80, 0, 0, 0, 0, 0, 0, 0x02, 0x1B, 0xC5, 9, 9, 9, 9, 0x0C};

/* --- Clock, random numbers, log ------------------------------------------------- */
static uint32_t now = 1000;
TickType_t      xTaskGetTickCount(void) {
    return now;
}
void vTaskSetTimeOutState(TimeOut_t *t) {
    *t = (TimeOut_t){.xOverflowCount = 1, .xTimeOnEntering = xTaskGetTickCount()};
}
uint32_t rng_u32(void) {
    static uint32_t x = 12345;
    x                 = x * 1103515245u + 12345u;
    return x >> 8;
}
void rng_bytes(void *out, size_t len) {
    for (size_t i = 0; i < len; i++) {
        ((uint8_t *)out)[i] = (uint8_t)rng_u32();
    }
}

static struct store_id id = {
    .serial   = SERIAL,
    .eui64    = {0x00, 0x1B, 0xC5, 1, 2, 3, 4, 5},
    .has_cred = true,
    .cred     = {0xCC, 0xDD, 0xEE, 0x11, 0x22, 0x33, 0x44, 0x55, 1, 2, 3, 4, 5, 6, 7, 8},
};
static uint8_t token[8]; /* the session token of the last login */
static bool    verbose;

/* No line may show the network key, the login or the session token. */
static bool shows(const char *line, const uint8_t *secret) {
    char hex[9], up[9], sp[12];
    snprintf(hex, sizeof hex, "%02x%02x%02x%02x", secret[0], secret[1], secret[2], secret[3]);
    snprintf(up, sizeof up, "%02X%02X%02X%02X", secret[0], secret[1], secret[2], secret[3]);
    snprintf(sp, sizeof sp, "%02x %02x %02x %02x", secret[0], secret[1], secret[2], secret[3]);
    return strstr(line, hex) || strstr(line, up) || strstr(line, sp);
}
void log_printf(const char *fmt, ...) {
    char    b[600];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    CHECK(!shows(b, KEY) && (!id.has_cred || !shows(b, id.cred)));
    CHECK(token[0] == 0 || !shows(b, token));
    if (verbose) {
        printf("%8u %s", (unsigned)now, b);
    }
}

/* --- The server's side of the WebSocket ------------------------------------------- */
struct sent {
    uint32_t        at;
    uint8_t         from[16];
    uint16_t        port;
    uint8_t         raw[RELAY_MSG_MAX];
    size_t          raw_len;
    struct coap_msg m;
    char            path[64];
    uint8_t         session[8];
    bool            has_session;
};
static struct sent sent[400];
static unsigned    n_sent;

static struct {
    enum ws_state state;
    ws_message_fn on_message;
    unsigned      opens, closes;
    bool          full;    /* the send queue takes nothing */
    size_t        room;    /* or, if not 0, only messages up to this size */
    bool          no_open; /* the server cannot be reached */
    /* What the server leaves unanswered or answers otherwise. */
    bool        mute_login, mute_reports;
    uint8_t     login_code; /* instead of 2.05 */
    const char *found;      /* answers POST found: "2.03", "4.03", or NULL for not at all */
    uint8_t     in[64][RELAY_MSG_MAX + 1u];
    size_t      in_len[64];
    unsigned    in_first, in_n;
} ws = {.state = WS_CLOSED};

/* A frame from the server for ipv6. */
static void server_frame(const uint8_t ipv6[16], uint16_t port, const uint8_t *coap, size_t n) {
    CHECK(ws.in_n < 64u);
    uint8_t *f = ws.in[(ws.in_first + ws.in_n) % 64u];
    relay_frame_header(f, ipv6, port, n);
    f[0] = 0;
    f[1] = 2;
    memcpy(f + HDR, coap, n);
    ws.in_len[(ws.in_first + ws.in_n) % 64u] = HDR + n;
    ws.in_n++;
}

static size_t request(uint8_t       *out,
                      uint8_t        type,
                      uint8_t        code,
                      uint16_t       mid,
                      const char    *path,
                      const uint8_t *payload,
                      size_t         plen) {
    static const uint8_t tok[2] = {0x77, 0x66};
    struct coap_writer   w;
    char                 p[80];
    coap_begin(&w, out, RELAY_COAP_MAX, type, code, mid, tok, sizeof tok);
    snprintf(p, sizeof p, "%s", path);
    for (char *s = strtok(p, "/"); s; s = strtok(NULL, "/")) {
        coap_option(&w, COAP_OPT_URI_PATH, s, strlen(s));
    }
    if (plen) {
        coap_payload(&w, payload, plen);
    }
    CHECK(!w.overflow);
    return w.len;
}

/* A request of the server's for the bridge itself. */
static void
server_asks(uint8_t code, uint16_t mid, const char *path, const uint8_t *payload, size_t plen) {
    uint8_t c[256];
    server_frame(OWN, 5683, c, request(c, COAP_CON, code, mid, path, payload, plen));
}

static void answer(const struct sent *s, uint8_t code, const uint8_t *payload, size_t plen) {
    uint8_t            c[256];
    struct coap_writer w;
    coap_begin(&w, c, sizeof c, COAP_ACK, code, s->m.mid, s->m.token, s->m.tkl);
    if (plen) {
        coap_payload(&w, payload, plen);
    }
    server_frame(OWN, 5683, c, w.len);
}

/* What a server does by itself: takes the login, tells the time, takes the
 * bridge's reports. */
static void server_reacts(const struct sent *s) {
    if (memcmp(s->from, OWN, 16) != 0 || s->m.type != COAP_CON) {
        return;
    }
    if (!strcmp(s->path, "auth/key") && !ws.mute_login) {
        answer(s, COAP_CONTENT, NULL, 0);
    } else if (!strcmp(s->path, "auth/token") && !ws.mute_login) {
        uint8_t p[32];
        size_t  n = 0;
        rng_bytes(token, sizeof token);
        token[0] |= 1u;
        (void)tlv_put(p, sizeof p, &n, 0x025E, token, 8);
        (void)tlv_put(p, sizeof p, &n, 0x025F, "\x05\xA0", 2);
        answer(s, ws.login_code ? ws.login_code : COAP_CONTENT, p, n);
    } else if (!strcmp(s->path, "time")) {
        answer(s, COAP_CONTENT, (const uint8_t *)"\x0D\x00\x00\x00\x70", 5);
    } else if (!strcmp(s->path, FOUND)) {
        if (ws.found) {
            answer(s, COAP_CODE(ws.found[0] - '0', ws.found[3] - '0'), NULL, 0);
        }
    } else if (!strncmp(s->path, "d/" SERIAL "/", 15) && !ws.mute_reports) {
        uint32_t num;
        bool     more;
        unsigned szx;
        bool     cont = coap_block1(&s->m, &num, &more, &szx) && more;
        answer(s, s->m.code == COAP_GET ? COAP_VALID : cont ? COAP_CONTINUE : COAP_CHANGED, 0, 0);
    }
}

bool ws_open(
    const ip_addr_t *ip, uint16_t port, const char *host, const char *path, ws_message_fn fn) {
    (void)ip;
    CHECK_EQ(port, 8443);
    CHECK(!strcmp(host, "server.test") && !strcmp(path, "/hw/v2"));
    CHECK_EQ(ws.state, WS_CLOSED);
    ws.opens++;
    ws.on_message = fn;
    ws.in_n       = 0;
    ws.state      = ws.no_open ? WS_CLOSED : WS_OPEN;
    return !ws.no_open;
}
enum ws_state ws_poll(bool *busy) {
    *busy = false;
    while (ws.state == WS_OPEN && ws.in_n != 0) {
        unsigned i  = ws.in_first;
        ws.in_first = (ws.in_first + 1u) % 64u;
        ws.in_n--;
        ws.on_message(ws.in[i], ws.in_len[i]);
    }
    return ws.state;
}
bool ws_send(const uint8_t *data, size_t len) {
    if (ws.full || (ws.room != 0 && len > ws.room) || ws.state != WS_OPEN) {
        return false;
    }
    CHECK(n_sent < 400u && len <= RELAY_MSG_MAX);
    struct sent       *s = &sent[n_sent++];
    struct relay_frame f;
    size_t             pos = 0, vl;
    unsigned           num = 0;
    const uint8_t     *v;
    s->at = now;
    memcpy(s->raw, data, len);
    s->raw_len = len;
    CHECK(relay_frame_parse(s->raw, len, &f));
    CHECK_EQ(f.direction, 1);
    memcpy(s->from, f.ipv6, 16);
    s->port = f.port;
    CHECK(coap_parse(f.coap, f.coap_len, &s->m));
    coap_path(&s->m, s->path, sizeof s->path);
    while (coap_next_option(&s->m, &pos, &num, &v, &vl)) {
        if (num == COAP_OPT_SESSION && vl == 8u) {
            memcpy(s->session, v, 8);
            s->has_session = true;
        }
    }
    server_reacts(s);
    return true;
}
bool ws_send_parts(const uint8_t *a, size_t alen, const uint8_t *b, size_t blen) {
    uint8_t f[RELAY_MSG_MAX];
    memcpy(f, a, alen);
    memcpy(f + alen, b, blen);
    return ws_send(f, alen + blen);
}
void ws_close(uint16_t code) {
    (void)code;
    ws.closes++;
    ws.state = WS_CLOSED;
}
const char *ws_reason(void) {
    return "the test closed it";
}
static bool tls_ok = true;
bool        tls_setup(void) {
    return tls_ok;
}

/* --- Records in flash --------------------------------------------------------------- */
static enum identity_state id_state = IDENTITY_OK;
enum identity_state        identity_state(void) {
    return id_state;
}
const struct store_id *identity(void) {
    return id_state == IDENTITY_OK ? &id : NULL;
}
static enum server_cfg_src cfg_src = SERVER_CFG_RECORD;
enum server_cfg_src        server_cfg_src(void) {
    return cfg_src;
}
const char *server_cfg_host(void) {
    return "server.test";
}
uint16_t server_cfg_port(void) {
    return 8443;
}
void                     server_cfg_ca_done(void) {}
static struct store_etag etag;
static unsigned          etag_sets, etag_clears;
bool                     etag_get(struct store_etag *e) {
    *e = etag;
    return true;
}
bool etag_set(const uint8_t *tag, uint8_t len) {
    memcpy(etag.tag, tag, len);
    etag.len = len;
    etag_sets++;
    return true;
}
bool etag_clear(void) {
    etag.len = 0;
    etag_clears++;
    return true;
}
static bool     list_ready = true;
static unsigned list_n;
static uint8_t  list[64][8];
bool            devlist_ready(void) {
    return list_ready;
}
unsigned devlist_count(void) {
    return list_ready ? list_n : 0u;
}
bool devlist_slot(unsigned i, struct devlist_slot *out) {
    static unsigned busy;
    if (busy++ % 2u == 0) {
        return false; /* the radio task was changing the list: asked again */
    }
    memset(out, 0, sizeof *out);
    memcpy(out->iid, list[i], 8);
    return true;
}

/* --- The radio ------------------------------------------------------------------------ */
static struct {
    uint8_t  msg[64][RELAY_MSG_MAX];
    size_t   len[64];
    unsigned first, n;
} up;
static struct down {
    uint8_t  ipv6[16];
    uint16_t port;
    uint8_t  coap[RELAY_COAP_MAX];
    size_t   len;
} down[16];
static unsigned n_down, notified, asked_pairing;
static bool     down_full, window_open, has_key;

size_t link_uplink_peek(uint8_t *out, size_t cap) {
    if (up.n == 0) {
        return 0;
    }
    CHECK(up.len[up.first] <= cap);
    memcpy(out, up.msg[up.first], up.len[up.first]);
    return up.len[up.first];
}
void link_uplink_pop(void) {
    CHECK(up.n != 0);
    up.first = (up.first + 1u) % 64u;
    up.n--;
}
bool link_message_put(const uint8_t ipv6[16], uint16_t port, const uint8_t *coap, size_t len) {
    if (down_full || len > RELAY_COAP_MAX) {
        return false;
    }
    struct down *d = &down[n_down++ % 16u];
    memcpy(d->ipv6, ipv6, 16);
    d->port = port;
    memcpy(d->coap, coap, len);
    d->len = len;
    return true;
}
/* The buffer for a new device's messages (src/heap_borrow.h). */
static unsigned lends;
static int      lent;
void           *heap_borrow(size_t n) {
    lends++;
    lent++;
    return malloc(n);
}
void heap_give_back(void *p) {
    lent--;
    free(p);
}
bool link_net_key(uint8_t out[CCM_KEY_LEN]) {
    memset(out, 0, CCM_KEY_LEN);
    if (has_key) {
        memcpy(out, KEY, sizeof KEY);
    }
    return has_key;
}
void radio_notify_link(void) {
    notified++;
}
void radio_request_remote_pairing(void) {
    asked_pairing++;
}
uint8_t network_channel(void) {
    return 26;
}
bool radio_pairing_open(void) {
    return window_open;
}

/* A device's message, as the radio task queues it. The payload tells them apart. */
/* The radio task lists a device before its message or its pairing gets here. */
static void lists(const uint8_t ipv6[16]) {
    for (unsigned i = 0; i < list_n; i++) {
        if (memcmp(list[i], ipv6 + 8, 8) == 0) {
            return;
        }
    }
    memcpy(list[list_n++], ipv6 + 8, 8);
}
#define pair_found_post(ip, key) (lists(ip), pair_found_post(ip, key))
static void device_sends(const uint8_t ipv6[16], uint16_t mid, const char *path) {
    lists(ipv6);
    uint8_t *f = up.msg[(up.first + up.n) % 64u];
    size_t n = request(f + HDR, COAP_CON, COAP_POST, mid, path, (const uint8_t *)"\x01\x02\x03", 3);
    relay_frame_header(f, ipv6, 5683, n);
    up.len[(up.first + up.n) % 64u] = HDR + n;
    up.n++;
}
/* A device pairs, and asks to sign in at once. The report first, as src/link.c. */
static void device_joins(const uint8_t ipv6[16], uint16_t mid) {
    CHECK_EQ(pair_found_post(ipv6, KEY), PAIR_FOUND_QUEUED);
    device_sends(ipv6, mid, "auth/key");
}

/* --- Updates, lights, the rest ---------------------------------------------------------- */
static struct {
    unsigned      blocks, aborts, restarts;
    uint32_t      num;
    bool          more, session_ok, busy, done;
    size_t        len;
    enum fwupd_rc rc;
} upd;
bool fwupd_task_busy(void) {
    return upd.busy;
}
bool fwupd_task_submit(uint32_t num, bool more, const uint8_t *data, size_t len, bool session_ok) {
    (void)data;
    upd.blocks++;
    upd.num        = num;
    upd.more       = more;
    upd.len        = len;
    upd.session_ok = session_ok;
    upd.busy       = true;
    return true;
}
bool fwupd_task_result(enum fwupd_rc *rc, char *why, size_t cap) {
    if (!upd.done) {
        return false;
    }
    upd.busy = upd.done = false;
    *rc                 = upd.rc;
    snprintf(why, cap, "because");
    return true;
}
void fwupd_task_abort(void) {
    upd.aborts++;
}
void fwupd_task_restart(void) {
    upd.restarts++;
}
void fwupd_info(struct fwupd_info *out) {
    memset(out, 0, sizeof *out);
    out->boot_read = out->slots_read = true;
    out->run_fw                      = 7;
}
size_t fwupd_status_text(char *buf, size_t cap) {
    return (size_t)snprintf(buf, cap, "run 0123 boot none");
}
const struct fwimg_desc image_desc                  = {.fw_version = 7};
const char              build_id[BUILD_ID_LEN + 1u] = "abcdef0";
uint32_t                watchdog_reset_csr(void) {
    return WDG_CSR_SFTRSTF;
}
static bool     led[LED_COUNT];
static unsigned led_changes[LED_COUNT];
void            board_led(enum led l, bool on) {
    led_changes[l] += led[l] != on;
    led[l] = on;
}

void log_line(const char *line) {
    log_printf("%s\n", line);
}

/* The model, as the framework plugs it into the core: it has tests of its own
 * (test_bridge.c). A message to /own is an answer to a message of its own. */
#if BRIDGE_MODEL
static unsigned read_down;
static bool read_uplink(const uint8_t ipv6[16], const uint8_t *coap, size_t len, uint32_t now_ms) {
    struct coap_msg m;
    CHECK_EQ(now_ms, now);
    CHECK_EQ(ipv6[0], 0xFE);
    CHECK(coap_parse(coap, len, &m));
    return coap_path_is(&m, "own");
}
static void read_downlink(const uint8_t ipv6[16], const uint8_t *coap, size_t len) {
    struct coap_msg m;
    CHECK(ipv6[0] == 0xFE && coap_parse(coap, len, &m));
    read_down++;
}
static const struct core_reader model = {.uplink = read_uplink, .downlink = read_downlink};
#endif

/* --- Running it ----------------------------------------------------------------------------- */
static bool net_up = true;

static void pass(void) {
    static const ip_addr_t ip;
    bool                   busy;
    session_poll(net_up, &ip, &busy);
}
static void run(uint32_t ms) {
    for (uint32_t end = now + ms; now != end;) {
        now += 10;
        pass();
    }
}
/* Signed in, and the reports of a new session are out. */
static void sign_in(void) {
    for (unsigned i = 0; i < 1000u && !session_ready(); i++) {
        run(10);
    }
    CHECK(session_ready());
    run(200);
}
/* The n-th message sent to path (from 0), with its place in *at. */
static const struct sent *nth(const char *path, unsigned n) {
    for (unsigned i = 0; i < n_sent; i++) {
        if (!strcmp(sent[i].path, path) && n-- == 0) {
            return &sent[i];
        }
    }
    return NULL;
}
static unsigned count(const char *path) {
    unsigned n = 0;
    while (nth(path, n)) {
        n++;
    }
    return n;
}
/* Where the device's message mid is among those sent, -1 if it is not. */
static int place(const uint8_t ipv6[16], uint16_t mid) {
    for (unsigned i = 0; i < n_sent; i++) {
        if (!memcmp(sent[i].from, ipv6, 16) && sent[i].m.mid == mid) {
            return (int)i;
        }
    }
    return -1;
}
/* Where the n-th report of the device's pairing is, -1 if it is not. */
static int report_of(const uint8_t ipv6[16], unsigned n) {
    for (unsigned i = 0; i < n_sent; i++) {
        if (!strcmp(sent[i].path, FOUND) && !memcmp(sent[i].m.payload + 2, ipv6, 16) && n-- == 0) {
            return (int)i;
        }
    }
    return -1;
}
/* The bridge's answer to the server's request mid, NULL if there is none. */
static const struct sent *answered(uint16_t mid) {
    for (unsigned i = n_sent; i-- > 0;) {
        if (!memcmp(sent[i].from, OWN, 16) && sent[i].m.type == COAP_ACK && sent[i].m.mid == mid) {
            return &sent[i];
        }
    }
    return NULL;
}
static unsigned answers(uint16_t mid) {
    unsigned n = 0;
    for (unsigned i = 0; i < n_sent; i++) {
        n += !memcmp(sent[i].from, OWN, 16) && sent[i].m.type == COAP_ACK && sent[i].m.mid == mid;
    }
    return n;
}
/* --- Signing in ------------------------------------------------------------------------------- */
static void case_stock_login(void) {
    const uint8_t *v;
    size_t         vl;
    uint32_t       t;
    CHECK(!session_unix_time(&t));
    sign_in();
    CHECK_EQ(count("auth/key"), 0);
    CHECK_EQ(count("auth/token"), 1);
    const struct sent *a = nth("auth/token", 0);
    CHECK(tlv_find(a->m.payload, a->m.payload_len, 0x0260, &v, &vl) && vl == 12u);
    CHECK_MEM(v, SERIAL, 12);
    CHECK(tlv_find(a->m.payload, a->m.payload_len, 0x0007, &v, &vl) && vl == 16u);
    CHECK_MEM(v, id.cred, 16);
    CHECK(!a->has_session);
    CHECK_EQ(a->port, 5683);
    /* Then the time, and everything after it carries the session token. */
    CHECK(nth("time", 0) == a + 1);
    for (unsigned i = 1; i < n_sent; i++) {
        CHECK(sent[i].has_session);
        CHECK_MEM(sent[i].session, token, 8);
    }
    CHECK(session_unix_time(&t) && t == 0x70000000u);
    run(3000);
    CHECK(session_unix_time(&t) && t == 0x70000003u);
    /* A broadcast of the time sets it again. */
    uint8_t            c[32];
    struct coap_writer w;
    coap_begin(&w, c, sizeof c, COAP_NON, COAP_CONTENT, 9, (const uint8_t *)"", 0);
    coap_payload(&w, "\x0D\x10\x00\x00\x70", 5);
    server_frame(OWN, 5683, c, w.len);
    pass();
    CHECK(session_unix_time(&t) && t == 0x70000010u);
    CHECK(led[LED_CLOUD]);
}

static void case_login_without_credential(void) {
    id.has_cred = false;
    memset(id.cred, 0, sizeof id.cred);
#if SERVER_MODE_TADO
    run(20000);
    CHECK_EQ(ws.opens, 0); /* tado's cloud would not take it */
#else
    sign_in();
    CHECK(nth("auth/key", 0) == &sent[0]);
    CHECK(nth("auth/token", 0) == &sent[1]);
    CHECK(nth("time", 0) == &sent[2]);
    CHECK_EQ(sent[1].m.payload_len, 3u + 12u); /* the serial alone */
#endif
}

static void case_waits_for_records(void) {
    id_state = IDENTITY_PENDING;
    run(5000);
    CHECK_EQ(ws.opens, 0);
    id_state = IDENTITY_OK;
    cfg_src  = SERVER_CFG_PENDING;
    run(5000);
    CHECK_EQ(ws.opens, 0);
    cfg_src = SERVER_CFG_BUILD;
    net_up  = false;
    run(5000);
    CHECK_EQ(ws.opens, 0);
    net_up = true;
    sign_in();
    /* The network goes: no session, and a new one when it is back. */
    net_up = false;
    pass();
    CHECK(!session_ready() && !led[LED_CLOUD]);
    CHECK_EQ(ws.closes, 1);
    run(1000);
    net_up = true;
    sign_in();
    CHECK_EQ(ws.opens, 2);
}

static void case_no_identity(void) {
    id_state = IDENTITY_NONE;
    run(10000);
    CHECK_EQ(ws.opens, 0);
    CHECK_EQ(n_sent, 0);
    CHECK_EQ(led_changes[LED_POWER], 4u * FAULT_IDENTITY * 2u); /* its flashes every 2.5 s */
    CHECK_EQ(led_changes[LED_CLOUD], 0);
}

static void case_no_server(void) {
    cfg_src = SERVER_CFG_NONE;
    run(10000);
    CHECK_EQ(ws.opens, 0);
    CHECK_EQ(led_changes[LED_POWER], 0);
}

static void case_login_refused(void) {
    /* 4.01 waits the longest: 75 to 125 % of a minute. */
    ws.login_code = COAP_UNAUTH;
    run(1000);
    CHECK_EQ(ws.opens, 1);
    CHECK_EQ(ws.closes, 1);
    run(44000);
    CHECK_EQ(ws.opens, 1);
    ws.login_code = 0;
    run(32000);
    CHECK_EQ(ws.opens, 2);
    CHECK(session_ready());
}

static void case_login_not_answered(void) {
    ws.mute_login = true;
    run(9900);
    CHECK_EQ(ws.closes, 0);
    run(300);
    CHECK_EQ(ws.closes, 1);
    ws.mute_login = false;
    run(3000); /* the first retry comes after 1.5 to 2.5 s */
    CHECK_EQ(ws.opens, 2);
    CHECK(session_ready());
}

static void case_server_unreachable(void) {
    ws.no_open = true;
    run(60000);
    CHECK(ws.opens >= 5u && ws.opens <= 7u); /* 2, 4, 8, 16, 32 s, each give or take a quarter */
    CHECK_EQ(n_sent, 0);
    ws.no_open = false;
    run(80000);
    CHECK(session_ready());
}

/* --- The relay ---------------------------------------------------------------------------------
 */
static void case_relay(void) {
    device_sends(A, 0x100, "early"); /* no session yet */
    run(10);
    CHECK_EQ(up.n, 0);
    sign_in();
    CHECK_EQ(place(A, 0x100), -1);

    device_sends(A, 0x101, "z/s");
    uint8_t raw[RELAY_MSG_MAX];
    size_t  n = link_uplink_peek(raw, sizeof raw);
    pass();
    int i = place(A, 0x101);
    CHECK(i >= 0 && sent[i].raw_len == n);
    CHECK_MEM(sent[i].raw, raw, n); /* its frame, byte for byte */

    /* To the device: unchanged, and the radio is woken. */
    uint8_t c[256];
    n = request(c, COAP_CON, COAP_PUT, 0x55, "z/x", (const uint8_t *)"abc", 3);
    server_frame(A, 5684, c, n);
    pass();
    CHECK_EQ(n_down, 1);
    CHECK_EQ(notified, 1);
    CHECK_MEM(down[0].ipv6, A, 16);
    CHECK_EQ(down[0].port, 5684);
    CHECK_EQ(down[0].len, n);
    CHECK_MEM(down[0].coap, c, n);

    /* Not to one that has never been heard. */
    server_frame(B, 5683, c, n);
    pass();
    CHECK_EQ(n_down, 1);

    /* The radio's queue is full: dropped, the server repeats it. */
    down_full = true;
    server_frame(A, 5683, c, n);
    pass();
    down_full = false;
    run(1000);
    CHECK_EQ(n_down, 1);

    /* The longest that a device can get goes, one byte more does not. */
    static uint8_t big[RELAY_COAP_MAX + 1u]; /* zeros after the first payload byte */
    (void)request(big, COAP_CON, COAP_PUT, 0x56, "z/x", (const uint8_t *)"a", 1);
    server_frame(A, 5683, big, RELAY_COAP_MAX);
    server_frame(A, 5683, big, RELAY_COAP_MAX + 1u);
    run(100);
    CHECK_EQ(n_down, 2);
    CHECK_EQ(down[1].len, RELAY_COAP_MAX);

    /* The send queue is full: the uplinks wait, in order. */
    ws.full = true;
    device_sends(A, 0x102, "z/s");
    device_sends(B, 0x103, "z/s");
    run(500);
    CHECK_EQ(up.n, 2);
    ws.full = false;
    pass();
    CHECK(place(A, 0x102) >= 0 && place(B, 0x103) == place(A, 0x102) + 1);
    /* The framework's own messages go to the home's devices alone, too. */
    CHECK(core_message_send(A + 8, 5683, c, n));
    CHECK_EQ(n_down, 3);
    CHECK(!core_message_send(C + 8, 5683, c, n));
    CHECK_EQ(n_down, 3);
#if BRIDGE_MODEL
    /* The model reads what the server sends to the home's devices alone. */
    unsigned r = read_down;
    server_frame(A, 5683, c, n);
    server_frame(C, 5683, c, n);
    pass();
    CHECK_EQ(read_down, r + 1u);
    CHECK_EQ(n_down, 4);
    device_sends(A, 0x104, "own"); /* the framework's own business */
    pass();
    CHECK_EQ(up.n, 0);
    CHECK_EQ(place(A, 0x104), -1);
#endif
    session_log_minute();
}

static void case_listed_devices(void) {
    uint8_t c[64];
    size_t  n = request(c, COAP_CON, COAP_GET, 1, "z", NULL, 0);
    memcpy(list[0], A + 8, 8);
    memcpy(list[1], C + 8, 8);
    list_n     = 2;
    list_ready = false;
    sign_in();
    server_frame(A, 5683, c, n);
    pass();
    CHECK_EQ(n_down, 0); /* the list is not read yet */
    list_ready = true;
    pass();
    server_frame(A, 5683, c, n);
    server_frame(C, 5683, c, n);
    server_frame(B, 5683, c, n);
    pass();
    CHECK_EQ(n_down, 2);
    CHECK_MEM(down[1].ipv6, C, 16);
}

/* Firmware: tado's cloud gets none to a device or the bridge, and is asked
 * for none. */
static void case_firmware_filter(void) {
    uint8_t c[64];
    sign_in();
    device_sends(A, 1, "z/s");
    device_sends(A, 2, "d/fw");
    device_sends(A, 3, "z/s");
    pass();
    CHECK_EQ(up.n, 0);
    CHECK(place(A, 1) >= 0 && place(A, 3) >= 0);
    CHECK_EQ(place(A, 2) >= 0, !SERVER_MODE_TADO);
    server_frame(A, 5683, c, request(c, COAP_CON, COAP_POST, 4, "d/fw", NULL, 0));
    pass();
    CHECK_EQ(n_down, SERVER_MODE_TADO ? 0 : 1);
    server_asks(COAP_GET, 0x20, "b/fw", NULL, 0);
    pass();
    CHECK_EQ(answers(0x20), SERVER_MODE_TADO ? 0 : 1);
    /* Nor from a new device whose messages were held: B's report waits for the
     * answer to A's, so B's messages go at the hold's limit. */
    device_joins(A, 5);
    device_joins(B, 6);
    device_sends(B, 7, "d/fw");
    device_sends(B, 8, "z/s");
    run(9900);
    CHECK_EQ(place(B, 6), -1);
    run(200);
    CHECK(place(B, 6) >= 0 && place(B, 8) > place(B, 6));
    CHECK_EQ(place(B, 7) >= 0, !SERVER_MODE_TADO);
    CHECK_EQ(lent, 0);
}

/* A message cut short in the radio's queue is dropped, and the next goes on. */
static void case_cut_short(void) {
    sign_in();
    device_sends(A, 1, "z/s");
    device_sends(A, 2, "z/s");
    device_sends(A, 3, "z/s");
    up.len[(up.first + 0u) % 64u] = HDR - 1u;
    up.len[(up.first + 1u) % 64u] -= 1u;
    pass();
    CHECK_EQ(up.n, 0);
    CHECK(place(A, 1) == -1 && place(A, 2) == -1 && place(A, 3) >= 0);
}

/* --- A device pairs ------------------------------------------------------------------------------
 */
static void case_join(void) {
    sign_in();
    ws.found = "2.03";
    device_joins(A, 0x200);
    pass();
    int r = report_of(A, 0);
    CHECK(r >= 0);
    CHECK(r < place(A, 0x200)); /* the report before the device's own request */
    const struct sent *s = &sent[r];
    CHECK_EQ(s->m.type, COAP_CON);
    CHECK_EQ(s->m.code, COAP_POST);
    CHECK_EQ(s->m.payload_len, 36);
    CHECK_MEM(s->m.payload, "\x05\x10", 2);
    CHECK_MEM(s->m.payload + 18, "\x06\x10", 2);
    CHECK_MEM(s->m.payload + 20, KEY, 16);
    CHECK_MEM(s->session, token, 8);

    /* The second copy 10 s after the first, a message of its own. */
    run(9900);
    CHECK_EQ(count(FOUND), 1);
    run(200);
    CHECK_EQ(count(FOUND), 2);
    const struct sent *s2 = nth(FOUND, 1);
    CHECK(s2->m.mid != s->m.mid);
    CHECK_EQ(s2->m.payload_len, 36);
    CHECK_MEM(s2->m.payload, s->m.payload, 36);
    run(100000);
    CHECK_EQ(count(FOUND), 2);

    /* It is one of the home's now. */
    uint8_t c[64];
    server_frame(A, 5683, c, request(c, COAP_CON, COAP_GET, 1, "z", NULL, 0));
    pass();
    CHECK_EQ(n_down, 1);
}

/* The device's report comes while its first message is already waiting. */
static void case_join_with_others(void) {
    sign_in();
    device_joins(A, 0x201);
    device_joins(B, 0x202);
    device_sends(C, 0x203, "z/s");
    device_sends(B, 0x204, "z/s");
    device_sends(A, 0x205, "z/s");
    run(100);
    CHECK_EQ(up.n, 0);
    /* A's report is out, so its messages go; C has no part in this; B waits. */
    CHECK_EQ(count(FOUND), 1);
    CHECK(report_of(A, 0) >= 0);
    CHECK(place(A, 0x201) > report_of(A, 0) && place(A, 0x205) > place(A, 0x201));
    CHECK(place(C, 0x203) > 0);
    CHECK_EQ(place(B, 0x202), -1);
    CHECK_EQ(place(B, 0x204), -1);
    /* A's report is answered: B's goes, then B's messages, in order. */
    answer(&sent[report_of(A, 0)], COAP_VALID, NULL, 0);
    run(100);
    CHECK(report_of(B, 0) > 0);
    CHECK(place(B, 0x202) > report_of(B, 0));
    CHECK(place(B, 0x204) > place(B, 0x202));
    answer(&sent[report_of(B, 0)], COAP_VALID, NULL, 0);
    /* Both first copies went before either second one. */
    ws.found = "2.03";
    run(11000);
    CHECK_EQ(count(FOUND), 4);
    CHECK(report_of(A, 1) > report_of(B, 0) && report_of(B, 1) > report_of(A, 1));
}

/* The server never answers A's report: B's messages wait 10 s and no more. */
static void case_join_hold_ends(void) {
    sign_in();
    device_joins(A, 0x210);
    device_joins(B, 0x211);
    uint32_t t0 = now;
    run(9900);
    CHECK_EQ(place(B, 0x211), -1);
    run(200);
    CHECK(place(B, 0x211) > 0);
    CHECK(sent[place(B, 0x211)].at - t0 >= 10000u);
    CHECK_EQ(report_of(B, 0), -1);
    /* A's is sent five times, the same message, then given up; B's follows. */
    run(100000);
    CHECK_EQ(report_of(A, 5), -1);
    for (unsigned i = 1; i < 5u; i++) {
        CHECK(report_of(A, i) > 0);
        CHECK_EQ(sent[report_of(A, i)].m.mid, sent[report_of(A, 0)].m.mid);
    }
    CHECK(report_of(B, 0) > report_of(A, 4));
    CHECK_EQ(lends, 1); /* one buffer, given back */
    CHECK_EQ(lent, 0);
}

static void case_join_refused(void) {
    sign_in();
    ws.found = "4.03";
    device_joins(A, 0x220);
    run(20000);
    CHECK_EQ(count(FOUND), 1); /* no second copy */
    CHECK(place(A, 0x220) > report_of(A, 0));
}

static void case_join_queue_full(void) {
    sign_in();
    ws.full = true;
    device_joins(A, 0x230);
    device_sends(C, 0x231, "z/s");
    run(2000);
    CHECK_EQ(report_of(A, 0), -1);
    /* Room for a small message, not for the report: they all wait for it. */
    ws.full = false;
    ws.room = 90;
    run(500);
    CHECK_EQ(report_of(A, 0), -1);
    CHECK_EQ(up.n, 2);
    ws.room = 0;
    run(100);
    CHECK_EQ(count(FOUND), 1);
    CHECK(report_of(A, 0) >= 0 && place(A, 0x230) > report_of(A, 0));
    CHECK(place(C, 0x231) > place(A, 0x230));
    /* Its second copy counts from the send, not from the pairing. */
    answer(&sent[report_of(A, 0)], COAP_VALID, NULL, 0);
    run(9700);
    CHECK_EQ(count(FOUND), 1);
    run(400);
    CHECK_EQ(count(FOUND), 2);
}

/* The connection breaks before the server's answer. */
static void case_join_connection_lost(void) {
    sign_in();
    device_joins(A, 0x240);
    pass();
    uint8_t  first[8];
    uint16_t mid = sent[report_of(A, 0)].m.mid;
    memcpy(first, token, 8);
    ws.state = WS_CLOSED;
    pass();
    device_sends(A, 0x241, "z/s"); /* dropped, with no session */
    run(100);
    CHECK_EQ(up.n, 0);
    device_sends(A, 0x242, "z/s");
    ws.found = "2.03";
    sign_in();
    CHECK_EQ(place(A, 0x241), -1);
    /* Again on the new one, as a new message with the new session's token. */
    int r = report_of(A, 1);
    CHECK(r > 0);
    CHECK(sent[r].m.mid != mid);
    CHECK_MEM(sent[r].session, token, 8);
    CHECK(memcmp(token, first, 8) != 0);
    CHECK(!nth("auth/token", 1)->has_session); /* the old token is forgotten */
    device_sends(A, 0x243, "z/s");
    run(11000);
    CHECK(place(A, 0x243) > r);
    CHECK_EQ(count(FOUND), 3); /* and its second copy */
}

/* Paired with no session: reported first of all once there is one. */
static void case_join_offline(void) {
    ws.no_open = true;
    run(1000);
    device_joins(A, 0x250);
    CHECK_EQ(pair_found_post(B, NULL), PAIR_FOUND_QUEUED);
    run(1000);
    CHECK_EQ(up.n, 0);
    ws.no_open = false;
    ws.found   = "2.03";
    sign_in();
    CHECK(nth(FOUND, 0) == &sent[2]); /* after auth/token and time */
    CHECK(report_of(B, 0) > 0);
    CHECK_EQ(sent[report_of(B, 0)].m.payload_len, 18); /* no key was known */
}

/* A pairs while B's second copy waits for its answer: A goes ahead, and B's
 * copy is not sent again. */
static void case_join_before_second_copy(void) {
    sign_in();
    device_joins(B, 0x260);
    pass();
    answer(&sent[report_of(B, 0)], COAP_VALID, NULL, 0);
    run(10100);
    CHECK(report_of(B, 1) > 0);
    device_joins(A, 0x261);
    pass();
    CHECK(report_of(A, 0) > report_of(B, 1));
    CHECK(place(A, 0x261) > report_of(A, 0));
    answer(&sent[report_of(A, 0)], COAP_VALID, NULL, 0);
    ws.found = "2.03";
    run(60000);
    CHECK_EQ(report_of(B, 2), -1);
    CHECK(report_of(A, 1) > 0);
}

static void case_join_nine(void) {
    uint8_t d[16];
    sign_in();
    memcpy(d, A, 16);
    for (unsigned i = 0; i < 9u; i++) {
        d[15] = (uint8_t)(0x20u + i);
        CHECK_EQ(pair_found_post(d, KEY), i < 8u ? PAIR_FOUND_QUEUED : PAIR_FOUND_FULL);
    }
    ws.found = "2.03";
    run(30000);
    CHECK_EQ(count(FOUND), 16);
    /* Reported, so one of the home's, also with nothing heard from it. */
    uint8_t c[64];
    d[15] = 0x23;
    server_frame(d, 5683, c, request(c, COAP_CON, COAP_GET, 1, "z", NULL, 0));
    pass();
    CHECK_EQ(n_down, 1);
    for (unsigned i = 0; i < 8u; i++) {
        d[15] = (uint8_t)(0x20u + i);
        CHECK(report_of(d, 0) >= 0 && report_of(d, 1) > 0 && report_of(d, 2) < 0);
    }
}

/* --- The server opens the pairing window
 * ---------------------------------------------------------- */
static const uint8_t SECS_60[6] = {PAIR_REQUEST_TAG_DUR, 4, 0, 0, 0, 60};
static const uint8_t SECS_0[6]  = {PAIR_REQUEST_TAG_DUR, 4, 0, 0, 0, 0};

/* The radio task takes the request it was woken for. */
static void radio_takes(bool want_open, enum bridge_pairing_result rc, uint32_t secs) {
    bool     open = !want_open;
    uint32_t ms   = 1;
    CHECK(pair_remote_claim(&open, &ms));
    CHECK_EQ(open, want_open);
    CHECK_EQ(ms, want_open ? 60000 : 0);
    pair_remote_finish(rc, secs);
    window_open = rc == BRIDGE_PAIRING_OPENED;
}

static void case_pairing_window(void) {
    sign_in();
    server_asks(COAP_POST, 0x30, PAIR, SECS_60, 6);
    run(100);
    CHECK_EQ(asked_pairing, 1);
    CHECK_EQ(answers(0x30), 0); /* not before the radio has done it */
    server_asks(COAP_POST, 0x30, PAIR, SECS_60, 6);
    run(100);
    CHECK_EQ(asked_pairing, 1); /* the same one again */
    server_asks(COAP_POST, 0x31, PAIR, SECS_0, 6);
    run(100);
    CHECK_EQ(asked_pairing, 1); /* another has to wait: the server repeats it */
    CHECK_EQ(answers(0x31), 0);
    radio_takes(true, BRIDGE_PAIRING_OPENED, 60);
    run(100);
    CHECK_EQ(answers(0x30), 1);
    const struct sent *s = answered(0x30);
    CHECK_EQ(s->m.code, COAP_CONTENT);
    CHECK_EQ(s->m.payload_len, 0);
    CHECK_EQ(s->m.tkl, 2);
    CHECK_MEM(s->m.token, "\x77\x66", 2);
    /* The bridge reports the open window. */
    const struct sent *act = nth("d/" SERIAL "/act", 0);
    CHECK(act != NULL && act->m.payload[3] == 1);
    /* A late copy: its answer again, and nothing done. */
    server_asks(COAP_POST, 0x30, PAIR, SECS_60, 6);
    run(100);
    CHECK_EQ(answers(0x30), 2);
    CHECK_EQ(asked_pairing, 1);
    /* Now it can be closed. */
    server_asks(COAP_POST, 0x31, PAIR, SECS_0, 6);
    run(100);
    CHECK_EQ(asked_pairing, 2);
    radio_takes(false, BRIDGE_PAIRING_CLOSED, 0);
    run(100);
    CHECK_EQ(answered(0x31)->m.code, COAP_CONTENT);
    act = nth("d/" SERIAL "/act", 1);
    CHECK(act != NULL && act->m.payload[3] == 0);
}

static void case_pairing_window_refused(void) {
    bool     open;
    uint32_t ms;
    sign_in();
    server_asks(COAP_POST, 0x40, "d/I/IB0000FT01000000000002/pair", SECS_60, 6);
    server_asks(COAP_GET, 0x41, PAIR, NULL, 0);
    server_asks(COAP_POST, 0x42, PAIR, SECS_60, 3);
    pass();
    CHECK_EQ(answered(0x40)->m.code, COAP_NOT_FOUND);
    CHECK_EQ(answered(0x41)->m.code, COAP_CODE(4, 5));
    CHECK_EQ(answered(0x42)->m.code, COAP_BAD_REQUEST);
    CHECK_EQ(asked_pairing, 0);
    /* The radio says no. */
    server_asks(COAP_POST, 0x43, PAIR, SECS_60, 6);
    pass();
    radio_takes(true, BRIDGE_PAIRING_NETWORK, 0);
    pass();
    CHECK_EQ(answered(0x43)->m.code, COAP_UNAVAILABLE);
    /* The radio does not take it: refused after 10 s, and it never happens. */
    server_asks(COAP_POST, 0x44, PAIR, SECS_60, 6);
    run(9900);
    CHECK_EQ(answers(0x44), 0);
    run(300);
    CHECK_EQ(answered(0x44)->m.code, COAP_UNAVAILABLE);
    CHECK(!pair_remote_claim(&open, &ms));
    /* The connection breaks while the radio has it: the next one's copy gets
     * the outcome, and the window is not opened twice. */
    server_asks(COAP_POST, 0x45, PAIR, SECS_60, 6);
    pass();
    ws.state = WS_CLOSED;
    pass();
    radio_takes(true, BRIDGE_PAIRING_OPENED, 60);
    sign_in();
    CHECK_EQ(answers(0x45), 0);
    unsigned asked = asked_pairing;
    server_asks(COAP_POST, 0x45, PAIR, SECS_60, 6);
    run(100);
    CHECK_EQ(asked_pairing, asked);
    CHECK_EQ(answered(0x45)->m.code, COAP_CONTENT);
}

/* A second caller, as HomeKit could be: each gets its own outcome. */
static void case_pairing_window_two(void) {
    enum bridge_pairing_result rc;
    uint32_t                   secs;
    sign_in();
    uint32_t t = bridge_pairing_request(true, 60);
    CHECK(t != 0);
    server_asks(COAP_POST, 0x46, PAIR, SECS_0, 6);
    run(100);
    CHECK_EQ(asked_pairing, 1);
    CHECK_EQ(answers(0x46), 0); /* it waits: the server repeats it */
    radio_takes(true, BRIDGE_PAIRING_OPENED, 60);
    run(100);
    CHECK_EQ(answers(0x46), 0);
    server_asks(COAP_POST, 0x46, PAIR, SECS_0, 6);
    run(100);
    CHECK_EQ(asked_pairing, 2); /* though the other has not collected yet */
    radio_takes(false, BRIDGE_PAIRING_CLOSED, 0);
    run(100);
    CHECK_EQ(answered(0x46)->m.code, COAP_CONTENT);
    CHECK(bridge_pairing_result_take(t, &rc, &secs));
    CHECK(rc == BRIDGE_PAIRING_OPENED && secs == 60);
}

/* Others ask twice before the session looks again: the server's request is not
 * waited for any longer, and is served when it comes again. */
static void case_pairing_outcome_lost(void) {
    sign_in();
    server_asks(COAP_POST, 0x47, PAIR, SECS_60, 6);
    pass();
    CHECK_EQ(asked_pairing, 1);
    radio_takes(true, BRIDGE_PAIRING_OPENED, 60);
    CHECK(bridge_pairing_request(false, 0) != 0);
    radio_takes(false, BRIDGE_PAIRING_CLOSED, 0);
    uint32_t t = bridge_pairing_request(false, 0);
    CHECK(t != 0);
    pass();
    CHECK_EQ(answers(0x47), 0);
    CHECK(bridge_pairing_withdraw(t));
    server_asks(COAP_POST, 0x47, PAIR, SECS_60, 6);
    pass();
    CHECK_EQ(asked_pairing, 4);
    radio_takes(true, BRIDGE_PAIRING_OPENED, 60);
    pass();
    CHECK_EQ(answered(0x47)->m.code, COAP_CONTENT);
}

/* What the bridge says of itself. */
static void case_info(void) {
    struct bridge_info in;
    now += 5000;
    bridge_info_get(&in);
    CHECK(strcmp(in.serial, SERIAL) == 0);
    CHECK_EQ(in.up_s, (uint32_t)(((1ull << 32) + xTaskGetTickCount()) / 1000u));
    CHECK(in.known && in.run_ver == 7 && memcmp(in.build, build_id, BRIDGE_BUILD_LEN) == 0);
    CHECK(strcmp(in.server, SERVER_MODE_TADO ? "beside tado's cloud" : "beside its own server")
          == 0);
    id_state = IDENTITY_NONE;
    bridge_info_get(&in);
    CHECK_EQ(in.serial[0], 0);
    id_state = IDENTITY_OK;
}

/* --- Requests for the bridge itself
 * ----------------------------------------------------------------- */
static void case_network_key(void) {
    const uint8_t *v;
    size_t         vl;
    sign_in();
    server_asks(COAP_GET, 0x50, "d/rfkey", NULL, 0);
    pass();
    CHECK_EQ(answered(0x50)->m.code, COAP_NOT_FOUND);
    CHECK_EQ(answered(0x50)->m.payload_len, 0);
    has_key = true;
    server_asks(COAP_GET, 0x51, "d/rfkey", NULL, 0);
    server_asks(COAP_POST, 0x52, "d/rfkey", NULL, 0);
    pass();
    const struct sent *s = answered(0x51);
    CHECK_EQ(s->m.code, COAP_CONTENT);
    CHECK(tlv_find(s->m.payload, s->m.payload_len, 0x0003, &v, &vl) && vl == 16u);
    CHECK_MEM(v, KEY, 16);
    CHECK_EQ(answered(0x52)->m.code, COAP_CODE(4, 5));
    CHECK_EQ(answered(0x52)->m.payload_len, 0);
}

static void case_restart(void) {
    sign_in();
    /* Not before the answer is out. */
    ws.full = true;
    server_asks(COAP_POST, 0x60, "d/reboot", NULL, 0);
    run(10000);
    CHECK_EQ(upd.restarts, 0);
    ws.full = false;
    server_asks(COAP_POST, 0x60, "d/reboot", NULL, 0);
    run(3000);
    CHECK_EQ(answered(0x60)->m.code, COAP_CHANGED);
    server_asks(COAP_POST, 0x60, "d/reboot", NULL, 0);
    run(1900);
    CHECK_EQ(answers(0x60), 2);
    CHECK_EQ(upd.restarts, 0);
    run(200);
    CHECK_EQ(upd.restarts, 1);
    run(20000);
    CHECK_EQ(upd.restarts, 1);
}

static void case_identify_and_others(void) {
    sign_in();
    run(1000);
    unsigned before = led_changes[LED_CLOUD];
    CHECK(led[LED_CLOUD]);
    server_asks(COAP_PUT, 0x70, "d/identify", NULL, 0);
    run(4900);
    CHECK_EQ(answered(0x70)->m.code, COAP_CHANGED);
    CHECK(led_changes[LED_CLOUD] - before >= 18u);
    run(1000);
    before = led_changes[LED_CLOUD];
    run(2000);
    CHECK(led[LED_CLOUD] && led_changes[LED_CLOUD] == before);
    server_asks(COAP_PUT, 0x71, "d/config", (const uint8_t *)"\x00\x01\x02VA", 5);
    server_asks(COAP_GET, 0x72, "d/info", NULL, 0);
    server_asks(COAP_GET, 0x73, "d/unknown", NULL, 0);
    pass();
    CHECK_EQ(answered(0x71)->m.code, COAP_CHANGED);
    CHECK_EQ(answered(0x72)->m.code, COAP_NOT_FOUND);
    CHECK_EQ(answers(0x73), 0);
}

/* --- An update
 * ------------------------------------------------------------------------------------------ */
#if !SERVER_MODE_TADO
/* The server's connection breaks, and the next one is up. */
static void reconnect(void) {
    unsigned opens = ws.opens;
    ws.state       = WS_CLOSED;
    pass();
    CHECK(!session_ready());
    sign_in();
    CHECK_EQ(ws.opens, opens + 1u);
}

static void block(uint16_t mid, uint32_t num, bool more, size_t len) {
    static const uint8_t data[1100];
    uint8_t              c[1200], b[3];
    struct coap_writer   w;
    coap_begin(&w, c, sizeof c, COAP_CON, COAP_POST, mid, (const uint8_t *)"\x01\x02", 2);
    coap_option(&w, COAP_OPT_URI_PATH, "b", 1);
    coap_option(&w, COAP_OPT_URI_PATH, "fw", 2);
    coap_option(&w, COAP_OPT_BLOCK1, b, coap_block1_put(num, more, FWUPD_SZX, b));
    coap_payload(&w, data, len);
    CHECK(!w.overflow);
    server_frame(OWN, 5683, c, w.len);
}
static void block_done(enum fwupd_rc rc) {
    upd.rc   = rc;
    upd.done = true;
    pass();
}

static void case_update(void) {
    uint32_t num;
    bool     more;
    unsigned szx;
    sign_in();
    block(0x80, 0, true, 1024);
    run(500);
    CHECK_EQ(upd.blocks, 1);
    CHECK(upd.num == 0 && upd.more && upd.len == 1024 && upd.session_ok);
    CHECK_EQ(answers(0x80), 0); /* answered when it is in flash */
    block(0x80, 0, true, 1024); /* sent again meanwhile */
    block(0x81, 1, true, 1024); /* the next one, too early */
    pass();
    CHECK_EQ(upd.blocks, 1);
    CHECK_EQ(answers(0x80), 0);
    CHECK_EQ(answered(0x81)->m.code, COAP_UNAVAILABLE);
    block_done(FWUPD_CONTINUE);
    const struct sent *s = answered(0x80);
    CHECK_EQ(s->m.code, COAP_CONTINUE);
    CHECK(coap_block1(&s->m, &num, &more, &szx) && num == 0 && more && szx == FWUPD_SZX);
    CHECK_EQ(s->m.payload_len, 0);
    block(0x82, 1, false, 100);
    pass();
    CHECK(upd.num == 1 && !upd.more && upd.len == 100);
    block_done(FWUPD_DONE);
    CHECK_EQ(answered(0x82)->m.code, COAP_CHANGED);
    CHECK_MEM(answered(0x82)->m.payload, "because", 7);
    /* What the update task refuses, and what does not reach it. */
    block(0x83, 5, true, 1024);
    pass();
    block_done(FWUPD_INCOMPLETE);
    CHECK_EQ(answered(0x83)->m.code, COAP_INCOMPLETE);
    CHECK_EQ(upd.blocks, 3);
    block(0x84, 0, true, 1025);
    server_asks(COAP_POST, 0x85, "b/fw", (const uint8_t *)"x", 1);
    server_asks(COAP_PUT, 0x86, "b/fw", (const uint8_t *)"x", 1);
    server_asks(COAP_GET, 0x87, "b/fw", NULL, 0);
    pass();
    CHECK_EQ(answered(0x84)->m.code, COAP_TOO_LARGE);
    CHECK_EQ(answered(0x85)->m.code, COAP_BAD_REQUEST);
    CHECK_EQ(answered(0x86)->m.code, COAP_CODE(4, 5));
    CHECK_EQ(answered(0x87)->m.code, COAP_CONTENT);
    CHECK_MEM(answered(0x87)->m.payload, "run 0123", 8);
    CHECK_EQ(upd.blocks, 3);
    /* The connection breaks: the transfer is dropped, its block not answered. */
    block(0x88, 0, true, 1024);
    pass();
    CHECK_EQ(upd.aborts, 0);
    reconnect();
    CHECK_EQ(upd.aborts, 1);
    block_done(FWUPD_CONTINUE);
    CHECK_EQ(answers(0x88), 0);
}

/* Another sender has the turn: the server's block is refused, and gets
 * through once that one is done or has fallen silent. */
static void case_update_two(void) {
    enum bridge_update_result rc;
    char                      why[16];
    static const uint8_t      data[4];
    sign_in();
    uint32_t t = bridge_update_begin(now);
    CHECK(t != 0);
    block(0x90, 0, true, 1024);
    pass();
    CHECK_EQ(answered(0x90)->m.code, COAP_UNAVAILABLE);
    CHECK_EQ(upd.blocks, 0);
    CHECK(bridge_update_block(t, now, 0, true, data, sizeof data, true));
    block_done(FWUPD_CONTINUE);
    CHECK_EQ(answers(0x90), 1);
    CHECK(bridge_update_result_take(t, &rc, why, sizeof why) && rc == BRIDGE_UPDATE_CONTINUE);
    reconnect(); /* the server's end is not the other's */
    CHECK(bridge_update_is_held(t));
    CHECK_EQ(upd.aborts, 0);
    run(BRIDGE_UPDATE_SILENT_MS);
    block(0x91, 0, true, 1024);
    pass();
    CHECK(!bridge_update_is_held(t));
    CHECK_EQ(upd.aborts, 1);
    CHECK_EQ(upd.blocks, 2);
    block_done(FWUPD_CONTINUE);
    CHECK_EQ(answered(0x91)->m.code, COAP_CONTINUE);
    /* The server's own turn goes to another while its block is out: told so. */
    block(0x92, 1, true, 1024);
    pass();
    now += BRIDGE_UPDATE_SILENT_MS;
    upd.rc   = FWUPD_CONTINUE;
    upd.done = true;
    t        = bridge_update_begin(now);
    CHECK(t != 0);
    pass();
    CHECK_EQ(answered(0x92)->m.code, COAP_UNAVAILABLE);
    bridge_update_cancel(t);
}
#endif

/* --- The bridge's own reports
 * ----------------------------------------------------------------------------- */
static void case_reports(void) {
    const uint8_t *v;
    size_t         vl;
    etag.len    = 2;
    etag.tag[0] = 0x5A;
    etag.tag[1] = 0x5B;
    sign_in();
    run(1000);
    const struct sent *n = nth("d/" SERIAL "/neighbors", 0);
    CHECK(n != NULL && n->m.payload_len == 19u); /* itself alone */
    CHECK_MEM(n->m.payload + 3, OWN, 16);
    const struct sent *f = nth("d/" SERIAL "/fw/state", 0);
    CHECK(f != NULL);
    CHECK(tlv_find(f->m.payload, f->m.payload_len, 0x0210, &v, &vl) && vl == 7u);
    CHECK_MEM(v, "abcdef0", 7);
    CHECK(tlv_find(f->m.payload, f->m.payload_len, 0x003A, &v, &vl) && vl == 2u);
    CHECK_EQ(v[0] << 8 | v[1], (256 << 6) + 7);
    CHECK(nth("d/" SERIAL "/sen", 0) != NULL);
    CHECK(nth("d/" SERIAL "/err", 0) != NULL);
    /* The config it knows is asked for by its tag, and kept on 2.03. */
    const struct sent *c   = nth("d/" SERIAL "/config", 0);
    size_t             pos = 0;
    unsigned           num = 0;
    CHECK(c != NULL && coap_next_option(&c->m, &pos, &num, &v, &vl));
    CHECK(num == COAP_OPT_ETAG && vl == 2u && v[0] == 0x5A && v[1] == 0x5B);
    CHECK_EQ(etag_sets + etag_clears, 0);
    /* A device is heard: one report 10 s on, with it. */
    unsigned was = count("d/" SERIAL "/neighbors");
    device_sends(A, 1, "z/s");
    run(9900);
    CHECK_EQ(count("d/" SERIAL "/neighbors"), was);
    run(200);
    CHECK_EQ(count("d/" SERIAL "/neighbors"), was + 1u);
    n = nth("d/" SERIAL "/neighbors", was);
    CHECK_EQ(n->m.payload_len, 19 + 22);
    CHECK_MEM(n->m.payload + 25, A, 16);
}

/* A new config: its tag is stored, and a refusal clears it. */
static void case_config(void) {
    uint8_t            c[64];
    struct coap_writer w;
    ws.mute_reports = true;
    sign_in();
    /* One report at a time: the others first. */
    for (unsigned i = 0; i < 50u && !nth("d/" SERIAL "/config", 0); i++) {
        answer(&sent[n_sent - 1u], COAP_CHANGED, NULL, 0);
        run(20);
    }
    const struct sent *g = nth("d/" SERIAL "/config", 0);
    CHECK(g != NULL);
    coap_begin(&w, c, sizeof c, COAP_ACK, COAP_CONTENT, g->m.mid, g->m.token, g->m.tkl);
    coap_option(&w, COAP_OPT_ETAG, "\x09\x08\x07", 3);
    coap_payload(&w, "\x00\x01\x01\x05", 4);
    server_frame(OWN, 5683, c, w.len);
    ws.mute_reports = false;
    run(100);
    CHECK_EQ(etag_sets, 1);
    CHECK(etag.len == 3 && etag.tag[2] == 0x07);
    /* An hour later the server has it no more. */
    ws.mute_reports = true;
    unsigned i      = 0;
    while (count("d/" SERIAL "/config") < 2u && i++ < 400u) {
        if (sent[n_sent - 1u].m.type == COAP_CON) {
            answer(&sent[n_sent - 1u], COAP_CHANGED, NULL, 0);
        }
        run(10000);
    }
    g = nth("d/" SERIAL "/config", 1);
    CHECK(g != NULL);
    answer(g, COAP_NOT_FOUND, NULL, 0);
    run(100);
    CHECK_EQ(etag_clears, 1);
}

/* ---------------------------------------------------------------------------------------------------------------
 */
static const struct {
    const char *name;
    void (*run)(void);
} cases[] = {
    {"stock login", case_stock_login},
    {"login without a credential", case_login_without_credential},
    {"waits for the records and the network", case_waits_for_records},
    {"no identity", case_no_identity},
    {"no server", case_no_server},
    {"login refused", case_login_refused},
    {"login not answered", case_login_not_answered},
    {"server unreachable", case_server_unreachable},
    {"relay", case_relay},
    {"devices of the list", case_listed_devices},
    {"firmware filter", case_firmware_filter},
    {"a message cut short", case_cut_short},
    {"a device joins", case_join},
    {"two join beside a third", case_join_with_others},
    {"a joiner waits 10 s at most", case_join_hold_ends},
    {"a joiner refused", case_join_refused},
    {"a joiner, send queue full", case_join_queue_full},
    {"a joiner, connection lost", case_join_connection_lost},
    {"a joiner with no session", case_join_offline},
    {"a joiner before a second copy", case_join_before_second_copy},
    {"nine join", case_join_nine},
    {"pairing window", case_pairing_window},
    {"pairing window refused", case_pairing_window_refused},
    {"network key", case_network_key},
    {"restart", case_restart},
    {"identify and others", case_identify_and_others},
#if !SERVER_MODE_TADO
    {"update", case_update},
#endif
    {"reports", case_reports},
    {"config", case_config},
    {"two open the pairing window", case_pairing_window_two},
    {"a pairing outcome is lost", case_pairing_outcome_lost},
    {"what the bridge says of itself", case_info},
#if !SERVER_MODE_TADO
    {"two send an update", case_update_two},
#endif
};

/* With a number: that case alone, with the session's log. */
int main(int argc, char **argv) {
    const unsigned n = sizeof cases / sizeof cases[0];
#if BRIDGE_MODEL
    core_reader_set(&model);
#endif
    if (argc > 1) {
        unsigned i = (unsigned)atoi(argv[1]);
        if (i >= n) {
            return 2;
        }
        verbose = true;
        cases[i].run();
        return TEST_REPORT(cases[i].name);
    }
    for (unsigned i = 0; i < n; i++) {
        int p[2], got[2] = {0, 1}, status;
        fflush(stdout);
        if (pipe(p) != 0) {
            return 2;
        }
        pid_t child = fork();
        if (child == 0) {
            t_checks = t_failed = 0;
            cases[i].run();
            int out[2] = {t_checks, t_failed};
            fflush(stdout);
            _exit(write(p[1], out, sizeof out) == (ssize_t)sizeof out ? 0 : 1);
        }
        close(p[1]);
        /* A case that crashes writes nothing, and counts as failed. */
        bool ok = child > 0 && read(p[0], got, sizeof got) == (ssize_t)sizeof got;
        close(p[0]);
        if (child > 0) {
            ok = waitpid(child, &status, 0) == child && status == 0 && ok;
        }
        t_checks += got[0];
        t_failed += got[1];
        if (!ok || got[1] != 0) {
            t_failed += ok ? 0 : 1;
            printf("FAIL test_session, case %u: %s\n", i, cases[i].name);
        }
    }
    return TEST_REPORT("test_session");
}
