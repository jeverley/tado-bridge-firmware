/* With no server (SERVER_MODE=none): what a device gets for each request
 * (framework/coordinator/request.h) and the time (coordinator/utc_clock.h). The
 * expected bytes follow freedo's docs/PROTOCOL.md, "Zone read path" and
 * "d/config write". */
#include "coordinator/request.h"
#include "coordinator/utc_clock.h"
#include "local/coord_sntp.h"

#include "test.h"

#include <stdio.h>
#include <string.h>

static const uint8_t iid[8]  = {0x02, 0x1B, 0xC5, 0x07, 0x11, 0x22, 0x33, 0x44};
static const uint8_t tag8[8] = {0x6D, 0xDC, 0xB9, 0xDC, 0x8D, 0xA3, 0xB8, 0x65};

static uint8_t         req[256], out[REQUEST_ANSWER_MAX];
static size_t          len;
static struct coap_msg ans;

/* A request with MID 0x1234, an ETag of tl bytes (-1: none) and a Block2
 * value of one byte (-1: none). */
static struct coap_msg request(uint8_t type, uint8_t code, const char *path, int tl, int block2) {
    struct coap_writer w;
    struct coap_msg    m;
    char               p[96];
    uint8_t            b = (uint8_t)block2;
    coap_begin(&w, req, sizeof req, type, code, 0x1234, (const uint8_t *)"\x0A\x0B", 2);
    if (tl >= 0) {
        uint8_t t[12] = {0};
        memcpy(t, tag8, sizeof tag8);
        coap_option(&w, COAP_OPT_ETAG, t, (size_t)tl);
    }
    snprintf(p, sizeof p, "%s", path);
    for (char *s = strtok(p, "/"); s; s = strtok(NULL, "/")) {
        coap_option(&w, COAP_OPT_URI_PATH, s, strlen(s));
    }
    if (block2 >= 0) {
        coap_option(&w, COAP_OPT_BLOCK2, &b, 1);
    }
    CHECK(!w.overflow && coap_parse(req, w.len, &m));
    return m;
}

/* The answer's kind; ans is it, parsed. Every answer is an ACK with the
 * request's Message ID and token. */
static enum request_kind ask(uint8_t code, const char *path, int tl, int block2, const uint32_t *t) {
    struct coap_msg m = request(COAP_CON, code, path, tl, block2);
    enum request_kind k = request_answer(iid, &m, t, out, &len);
    memset(&ans, 0, sizeof ans);
    if (len) {
        CHECK(coap_parse(out, len, &ans));
        CHECK(ans.type == COAP_ACK && ans.mid == 0x1234 && ans.tkl == 2
              && memcmp(ans.token, "\x0A\x0B", 2) == 0);
    }
    return k;
}

static void test_sign_in(void) {
    static const uint8_t body[] = {
        0x02, 0x5E, 8, 0x02, 0x1B, 0xC5, 0x07, 0x11, 0x22, 0x33, 0x44, 0x02, 0x5F, 2, 0x05, 0xA0};
    static const char *const paths[] = {"auth/token", "auth/key"};
    for (unsigned i = 0; i < 2u; i++) {
        CHECK(ask(COAP_POST, paths[i], -1, -1, NULL) == REQUEST_SIGN_IN);
        CHECK(ans.code == COAP_CONTENT && ans.opts_len == 0 && ans.payload_len == sizeof body
              && memcmp(ans.payload, body, sizeof body) == 0);
    }
    CHECK(ask(COAP_GET, "auth/token", -1, -1, NULL) == REQUEST_UNKNOWN);
}

static void test_time(void) {
    const uint32_t t = 1786619383u; /* a captured answer: 0df7a57d6a */
    CHECK(ask(COAP_GET, "time", -1, -1, &t) == REQUEST_TIME);
    CHECK(ans.code == COAP_CONTENT && ans.opts_len == 0 && ans.payload_len == 5
          && memcmp(ans.payload, "\x0D\xF7\xA5\x7D\x6A", 5) == 0);
    CHECK(ask(COAP_GET, "time", -1, -1, NULL) == REQUEST_NO_TIME && len == 0);
}

static void test_configuration(void) {
    static const char *const docs[] = {
        "d/VA1234567890/config", "h/1234/z/5/config", "h/1234/c/1/config"};
    for (unsigned i = 0; i < 3u; i++) {
        /* 2.03 with the request's ETag and Block2, and no payload. */
        CHECK(ask(COAP_GET, docs[i], 8, 0x03, NULL) == REQUEST_KEEP);
        CHECK(ans.code == COAP_VALID && ans.payload_len == 0 && ans.opts_len == 1u + 8u + 2u + 1u);
        CHECK(ans.opts[0] == 0x48 && memcmp(ans.opts + 1, tag8, 8) == 0);
        uint32_t num  = 9;
        bool     more = true;
        unsigned szx  = 0;
        CHECK(coap_block(&ans, COAP_OPT_BLOCK2, &num, &more, &szx) == COAP_BLOCK_OK && num == 0
              && !more && szx == 3);
        CHECK(ask(COAP_GET, docs[i], 8, -1, NULL) == REQUEST_KEEP && ans.opts_len == 9);
        /* No ETag, an empty or too long one, a later block, a bad one: it
         * is not told to keep what it may not have. */
        CHECK(ask(COAP_GET, docs[i], -1, 0x03, NULL) == REQUEST_NO_DOCUMENT);
        CHECK(ans.code == COAP_UNAVAILABLE && ans.payload_len == 0);
        CHECK(ask(COAP_GET, docs[i], 0, 0x03, NULL) == REQUEST_NO_DOCUMENT);
        CHECK(ask(COAP_GET, docs[i], 9, 0x03, NULL) == REQUEST_NO_DOCUMENT);
        CHECK(ask(COAP_GET, docs[i], 8, 0x13, NULL) == REQUEST_NO_DOCUMENT);
        CHECK(ask(COAP_GET, docs[i], 8, 0x07, NULL) == REQUEST_NO_DOCUMENT);
    }
    /* The week and the lock: 2.03 also without an ETag. */
    CHECK(ask(COAP_GET, "h/1234/z/5/sched", -1, 0x03, NULL) == REQUEST_KEEP);
    CHECK(ans.code == COAP_VALID && ans.opts_len == 0 && ans.payload_len == 0);
    CHECK(ask(COAP_GET, "h/1234/z/5/sched", 8, 0x03, NULL) == REQUEST_KEEP && ans.opts_len == 9);
    CHECK(ask(COAP_GET, "d/VA1234567890/lock", -1, 0x03, NULL) == REQUEST_KEEP);
    CHECK(ans.code == COAP_VALID && ans.opts_len == 3);
    CHECK(ask(COAP_GET, "d/VA1234567890/lock", 9, -1, NULL) == REQUEST_KEEP && ans.opts_len == 0);
}

static void test_zone(void) {
    CHECK(ask(COAP_GET, "h/1234/z/5/s", -1, 0x03, NULL) == REQUEST_ZONE_STATE);
    CHECK(ans.code == COAP_CONTENT && ans.opts_len == 0 && ans.payload_len == 0);
    CHECK(ask(COAP_PUT, "h/1234/z/5/overlay", -1, -1, NULL) == REQUEST_DIAL);
    CHECK(ans.code == COAP_CONTENT);
    CHECK(ask(COAP_CODE(0, 4), "h/1234/z/5/overlay", -1, -1, NULL) == REQUEST_DIAL);
    CHECK(ask(COAP_PUT, "h/1234/z/5/ow", -1, -1, NULL) == REQUEST_WINDOW);
    CHECK(ans.code == COAP_CONTENT);
    CHECK(ask(COAP_CODE(0, 4), "h/1234/z/5/ow", -1, -1, NULL) == REQUEST_WINDOW);
}

static void test_reports(void) {
    static const char *const yes[] = {"d/VA1234567890/sen",
                                      "d/VA1234567890/act",
                                      "d/VA1234567890/mnt",
                                      "d/VA1234567890/err",
                                      "d/VA1234567890/fw/state",
                                      "d/VA1234567890/selftest/result",
                                      "h/1234/z/5/act",
                                      "h/1234/z/5/fallback",
                                      "h/1234/hvac/codes",
                                      "h/1234/hvac/mon/dhw"};
    for (unsigned i = 0; i < sizeof yes / sizeof yes[0]; i++) {
        CHECK(ask(COAP_PUT, yes[i], -1, -1, NULL) == REQUEST_REPORT);
        CHECK(ans.code == COAP_CHANGED && ans.opts_len == 0 && ans.payload_len == 0);
    }
    static const char *const no[] = {
        "state", "d/state", "fw/rq", "d/VA1234567890/fw", "a/b/c/d/e/f/sen", "x"};
    for (unsigned i = 0; i < sizeof no / sizeof no[0]; i++) {
        CHECK(ask(COAP_PUT, no[i], -1, -1, NULL) == REQUEST_UNKNOWN);
        CHECK(ans.code == COAP_NOT_FOUND);
    }
    CHECK(ask(COAP_GET, "h/1234/hvac/config", -1, -1, NULL) == REQUEST_UNKNOWN);
}

static void test_not_requests(void) {
    struct coap_msg m = request(COAP_NON, COAP_PUT, "d/VA1234567890/sen", -1, -1);
    CHECK(request_answer(iid, &m, NULL, out, &len) == REQUEST_NOTHING && len == 0);
    m = request(COAP_ACK, COAP_CHANGED, "", -1, -1);
    CHECK(request_answer(iid, &m, NULL, out, &len) == REQUEST_NOTHING && len == 0);
    /* A ping gets a Reset, a separate response an empty ACK. */
    CHECK(coap_parse((const uint8_t *)"\x40\x00\x12\x34", 4, &m));
    CHECK(request_answer(iid, &m, NULL, out, &len) == REQUEST_CLOSED && len == 4
          && memcmp(out, "\x70\x00\x12\x34", 4) == 0);
    m = request(COAP_CON, COAP_CONTENT, "", -1, -1);
    CHECK(request_answer(iid, &m, NULL, out, &len) == REQUEST_CLOSED && len == 4
          && memcmp(out, "\x60\x00\x12\x34", 4) == 0);
}

/* The largest answer: a token of 8, an ETag of 8 and a Block2 of 3. */
static void test_largest(void) {
    struct coap_writer w;
    struct coap_msg    m;
    coap_begin(&w, req, sizeof req, COAP_CON, COAP_GET, 1, tag8, 8);
    coap_option(&w, COAP_OPT_ETAG, tag8, 8);
    coap_option(&w, COAP_OPT_URI_PATH, "d", 1);
    coap_option(&w, COAP_OPT_URI_PATH, "VA1234567890", 12);
    coap_option(&w, COAP_OPT_URI_PATH, "config", 6);
    coap_option(&w, COAP_OPT_BLOCK2, "\x00\x00\x03", 3);
    CHECK(coap_parse(req, w.len, &m) && request_answer(iid, &m, NULL, out, &len) == REQUEST_KEEP);
    CHECK(len != 0 && len <= REQUEST_ANSWER_MAX);
    coap_begin(&w, req, sizeof req, COAP_CON, COAP_POST, 1, tag8, 8);
    coap_option(&w, COAP_OPT_URI_PATH, "auth", 4);
    coap_option(&w, COAP_OPT_URI_PATH, "token", 5);
    CHECK(coap_parse(req, w.len, &m) && request_answer(iid, &m, NULL, out, &len) == REQUEST_SIGN_IN);
    CHECK_EQ(len, 4 + 8 + 1 + 16);
}

static void test_path(void) {
    char            p[32];
    struct coap_msg m = request(COAP_CON, COAP_PUT, "d/VA1234567890/x/y", -1, -1);
    request_path_format(&m, p, sizeof p);
    CHECK(strcmp(p, "d/*/x/y") == 0);
    m = request(COAP_CON, COAP_PUT, "h/1234/z/5/act", -1, -1);
    request_path_format(&m, p, sizeof p);
    CHECK(strcmp(p, "h/*/z/5/act") == 0);
    request_path_format(&m, p, 6);
    CHECK(strcmp(p, "h/*") == 0 || strcmp(p, "h/*/z") == 0);
}

static void test_clock(void) {
    uint32_t t;
    utc_clock_reset();
    CHECK(!utc_clock_get(5, &t));
    CHECK(!utc_clock_set(UTC_CLOCK_MIN - 1u, 5) && !utc_clock_get(5, &t));
    /* Across the uptime's wrap, with a part of a second carried along. */
    CHECK(utc_clock_set(1800000000u, 0xFFFFFF00u));
    CHECK(utc_clock_get(0xFFFFFF00u + 999u, &t) && t == 1800000000u);
    CHECK(utc_clock_get(0xFFFFFF00u + 1999u, &t) && t == 1800000001u);
    CHECK(utc_clock_get(0xFFFFFF00u + 2000u, &t) && t == 1800000002u);
    for (uint32_t i = 1; i <= 200u; i++) { /* 200 days, asked once a day */
        CHECK(utc_clock_get(0xFFFFFF00u + 2000u + i * 86400000u, &t)
              && t == 1800000002u + i * 86400u);
    }
}

static void test_sntp(void) {
    uint8_t  q[COORD_SNTP_LEN], a[COORD_SNTP_LEN] = {0};
    uint32_t t;
    coord_sntp_request(q, tag8);
    CHECK(q[0] == 0x23 && memcmp(q + 40, tag8, 8) == 0);
    for (unsigned i = 1; i < 40u; i++) {
        CHECK(q[i] == 0);
    }
    a[0] = 0x24; /* server, version 4 */
    a[1] = 2;
    memcpy(a + 24, tag8, 8);
    const uint32_t s = 1800000000u + 2208988800u;
    a[40] = (uint8_t)(s >> 24), a[41] = (uint8_t)(s >> 16), a[42] = (uint8_t)(s >> 8),
    a[43] = (uint8_t)s;
    CHECK(coord_sntp_reply(a, sizeof a, tag8, &t) && t == 1800000000u);
    CHECK(!coord_sntp_reply(a, sizeof a - 1u, tag8, &t));
    a[0] = 0xE4; /* not synchronised */
    CHECK(!coord_sntp_reply(a, sizeof a, tag8, &t));
    a[0] = 0x23; /* a client's */
    CHECK(!coord_sntp_reply(a, sizeof a, tag8, &t));
    a[0] = 0x24;
    a[1] = 0; /* a refusal */
    CHECK(!coord_sntp_reply(a, sizeof a, tag8, &t));
    a[1] = 16;
    CHECK(!coord_sntp_reply(a, sizeof a, tag8, &t));
    a[1] = 1;
    a[24] ^= 1u; /* another request's */
    CHECK(!coord_sntp_reply(a, sizeof a, tag8, &t));
    a[24] ^= 1u;
    /* After the seconds wrap on 2036-02-07: 2085978496. */
    a[40] = a[41] = a[42] = 0, a[43] = 10;
    CHECK(coord_sntp_reply(a, sizeof a, tag8, &t) && t == 2085978496u + 10u);
    a[43] = 0;
    CHECK(!coord_sntp_reply(a, sizeof a, tag8, &t));

    CHECK_EQ(coord_sntp_wait_ms(0), 3600000);
    CHECK_EQ(coord_sntp_wait_ms(1), 15000);
    CHECK_EQ(coord_sntp_wait_ms(2), 30000);
    CHECK_EQ(coord_sntp_wait_ms(7), 960000);
    CHECK_EQ(coord_sntp_wait_ms(4000), 960000);
}

int main(void) {
    test_sign_in();
    test_time();
    test_configuration();
    test_zone();
    test_reports();
    test_not_requests();
    test_largest();
    test_path();
    test_clock();
    test_sntp();
    return TEST_REPORT("test_coordinator");
}
