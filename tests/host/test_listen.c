/* The listener (boards/esp32s3/listener/core): made-up messages of a made-up home as
 * frames on the air, and the lines that come out. With -DLIBFUZZER and clang's -fsanitize=fuzzer it is a fuzzer. */
#include "test.h"

#include "coap.h"
#include "listen.h"
#include "log_ring.h"
#include "lowpan.h"
#include "mac.h"
#include "pair.h"

#include <stdint.h>
#include <stdlib.h>

/* --- A made-up home --------------------------------------------------------- */
static const uint8_t home_key[16] = "a made-up key 01", other_key[16] = "a made-up key 02";
static const uint8_t bridge[8] = {0x11, 0x22, 0x01, 0x00, 0x00, 0xC5, 0x1B, 0x00};
static const uint8_t valve[8]  = {0x21, 0x3F, 0x02, 0x00, 0x00, 0xC5, 0x1B, 0x00};
static const uint8_t relay_[8] = {0xC4, 0x90, 0x03, 0x00, 0x00, 0xC5, 0x1B, 0x00};

static struct ccm_key net, other, pairing;
static char           lines[64][6100];
static unsigned       n_lines;
static uint32_t       now, counter;

void listen_line(const char *line, size_t len) {
    CHECK(strlen(line) == len);
    CHECK(len < 1000u);
    for (size_t i = 0; i < len; i++) {
        CHECK(line[i] >= ' ' && line[i] < 0x7F && !strchr("<\"'", line[i]));
    }
    if (n_lines < 64u) {
        memcpy(lines[n_lines], line, len + 1u);
    }
    n_lines++;
}

static void start(bool with_key) {
    struct listen_secret k = {.has_bridge = true};
    memcpy(k.key, home_key, 16);
    memcpy(k.bridge, bridge, 8);
    ccm_set_key(&net, home_key);
    ccm_set_key(&other, other_key);
    ccm_set_key(&pairing, pair_static_key);
    listen_init(with_key ? &k : NULL);
    n_lines = 0;
    now     = 1000;
}

static void frame(const uint8_t *f, size_t len, bool crc_ok) {
    /* A copy of its own size, so that a read past its end is seen. */
    uint8_t *own = malloc(len ? len : 1u);
    memcpy(own, f, len);
    now += 10;
    listen_frame(own, len, crc_ok, "T", now);
    free(own);
}

static size_t data(uint8_t f[127], const struct ccm_key *k, const uint8_t to[8],
                   const uint8_t from[8], const uint8_t *dg, size_t n) {
    counter++;
    const size_t len = mac_build_data(k, f, 127, false, (uint8_t)counter, to, from, counter, dg, n);
    CHECK(len > 0);
    return len;
}

/* One datagram in as many frames as it needs; skip: a frame that is lost. */
static uint16_t part_tag;
static void     send_dg(const struct ccm_key *k, const uint8_t to[8], const uint8_t from[8],
                        const uint8_t *dg, size_t n, int skip) {
    uint8_t f[127], body[LOWPAN_FRAME_MAX];
    if (n <= LOWPAN_FRAME_MAX) {
        frame(f, data(f, k, to, from, dg, n), true);
        return;
    }
    part_tag++;
    size_t b;
    for (unsigned i = 0; (b = lowpan_frag_body(dg, n, part_tag, i, body)) != 0; i++) {
        if ((int)i != skip) {
            frame(f, data(f, k, to, from, body, b), true);
        }
    }
}

struct msg {
    uint8_t            coap[1300], dg[1400];
    struct coap_writer w;
};
static struct msg m;
static void       begin(uint8_t type, uint8_t code, uint16_t mid, const char *path) {
    coap_begin(&m.w, m.coap, sizeof m.coap, type, code, mid, (const uint8_t *)"\x07", 1);
    while (path && *path) {
        const char *e = strchr(path, '/');
        size_t      n = e ? (size_t)(e - path) : strlen(path);
        coap_option(&m.w, COAP_OPT_URI_PATH, path, n);
        path += n + (e != NULL);
    }
}
static size_t dgram(const uint8_t to[8], const uint8_t from[8]) {
    CHECK(!m.w.overflow);
    size_t n = lowpan_build_udp_ll(m.dg, sizeof m.dg, from, to, 5683, 5683, m.coap, m.w.len);
    CHECK(n > 0);
    return n;
}
static void send_msg(const struct ccm_key *k, const uint8_t to[8], const uint8_t from[8]) {
    send_dg(k, to, from, m.dg, dgram(to, from), -1);
}

static bool has(const char *text) { /* in any line */
    for (unsigned i = 0; i < n_lines && i < 64u; i++) {
        if (strstr(lines[i], text)) {
            return true;
        }
    }
    return false;
}
static void only_line(const char *want) {
    CHECK_EQ(n_lines, 1);
    if (strcmp(lines[0], want) != 0) {
        t_failed++;
        printf("FAIL line: %s\n     want: %s\n", lines[0], want);
    }
    t_checks++;
    n_lines = 0;
}
/* A secret, or any 4 bytes of it, in no line. */
static void hidden(const uint8_t *secret, size_t n) {
    for (size_t i = 0; i + 4u <= n; i++) {
        char hex[9];
        snprintf(hex, sizeof hex, "%02x%02x%02x%02x", secret[i], secret[i + 1], secret[i + 2],
                 secret[i + 3]);
        CHECK(!has(hex));
        char text[5] = {0};
        memcpy(text, secret + i, 4);
        CHECK(!has(text));
    }
}

/* --- Lines ------------------------------------------------------------------ */
static void test_lines(void) {
    start(true);
    CHECK_EQ(listen_key_state(), LISTEN_KEY_FOUND);
    begin(COAP_CON, COAP_PUT, 0x1A2B, "d/VA0123456789/sen");
    coap_option(&m.w, COAP_OPT_SESSION, "ABCDEFGH", 8);
    coap_payload(&m.w, "\x01\x62\x02\x0B\x3A\x01\x35\x02\x02\x00", 10);
    send_msg(&net, bridge, valve);
    only_line("T  valve-3f21 > bridge  CON PUT d/VA0123456789/sen  mid=1a2b tok=07 o2048[8]  0162=0b3a 0135=0200");
    CHECK_EQ(listen_key_state(), LISTEN_KEY_IN_USE);

    begin(COAP_ACK, COAP_CHANGED, 0x1A2B, NULL);
    send_msg(&net, valve, bridge);
    only_line("T  bridge > valve-3f21  ACK 2.04  mid=1a2b tok=07");

    /* The home's number, a serial of another kind, a question, another option. */
    begin(COAP_CON, COAP_GET, 1, "h/424242/z/1/act");
    coap_option(&m.w, 15, "id=1", 4);
    coap_option(&m.w, 15, "RU9876543210", 12);
    send_msg(&net, bridge, valve);
    only_line("T  thermostat-3f21 > bridge  CON GET h/424242/z/1/act?id=1&RU9876543210  mid=0001 tok=07");
    begin(COAP_CON, COAP_GET, 2, NULL);
    coap_option(&m.w, 6, "\x00", 1);
    coap_option(&m.w, 11, "z", 1);
    send_msg(&net, bridge, relay_);
    only_line("T  device-90c4 > bridge  CON GET z  mid=0002 tok=07 o6=00");
    /* A kind that is not known, and text that would harm a page. */
    begin(COAP_NON, COAP_POST, 3, "d/XY0123456789/<b>\"&'\n");
    coap_payload(&m.w, "\x99\x99", 2);
    send_msg(&net, bridge, relay_);
    only_line("T  XY-90c4 > bridge  NON POST d/XY0123456789/%3cb%3e%22%26%27%0a  mid=0003 tok=07  raw=9999");
    /* Not CoAP. */
    size_t n = lowpan_build_udp_ll(m.dg, sizeof m.dg, valve, bridge, 7, 9, (const uint8_t *)"\x01\x02\x03", 3);
    send_dg(&net, bridge, valve, m.dg, n, -1);
    only_line("T  thermostat-3f21 > bridge  port 7 > 9  raw=010203");
}

static void test_passed_on(void) {
    start(true);
    begin(COAP_NON, COAP_CONTENT, 0x0C11, NULL);
    coap_payload(&m.w, "\x40\x60\x01\x23", 4);
    /* From the valve for the receiver, straight. */
    size_t n = lowpan_build_udp_ctx0(m.dg, sizeof m.dg, valve, relay_, 5683, 5683, m.coap, m.w.len);
    CHECK(n > 0);
    send_dg(&net, relay_, valve, m.dg, n, -1);
    only_line("T  device-3f21 > device-90c4  NON 2.05  mid=0c11 tok=07  4060=23");
    /* To the bridge, the receiver's address inline, and on from there. */
    uint8_t dg[127] = {0x7E, 0xF5, 0x00};
    lowpan_iid_from_wire(relay_, dg + 3);
    memcpy(dg + 11, m.dg + 3, n - 3u);
    send_dg(&net, bridge, valve, dg, n + 8u, -1);
    only_line("T  device-3f21 > device-90c4 (to the bridge)  NON 2.05  mid=0c11 tok=07  4060=23");
    uint8_t iid[8];
    lowpan_iid_from_wire(valve, iid);
    n = lowpan_build_udp_ctx0_relay(m.dg, sizeof m.dg, iid, relay_, 63, 5683, 5683, m.coap,
                                    m.w.len);
    CHECK(n > 0);
    send_dg(&net, relay_, bridge, m.dg, n, -1);
    only_line("T  device-3f21 > device-90c4 (by the bridge)  NON 2.05  mid=0c11 tok=07  4060=23");
}

/* Puts the lines of parts together as the page does. False if the n-th message is not whole. */
static char joined[6000];
static bool join(unsigned nth) {
    unsigned id = 0, had = 0, got = 0, all = 1;
    joined[0] = '\0';
    for (unsigned i = 0; i < n_lines && i < 64u; i++) {
        unsigned    a, b, c;
        const char *text = strchr(lines[i], '|');
        if (sscanf(lines[i], "T  part %u %u/%u|", &a, &b, &c) != 3 || text == NULL) {
            continue;
        }
        if (strstr(text, " > ") && had++ == nth) {
            id = a;
        } else if (had <= nth || a != id) {
            continue;
        }
        strcat(joined, text + 1);
        CHECK(b > got && b <= c);
        got = b, all = c;
    }
    return got == all;
}
/* `n` bytes in a message of parts; skip: one that is lost. */
static void send_long(uint16_t mid, const uint8_t *p, size_t n, int skip) {
    begin(COAP_ACK, COAP_CONTENT, mid, NULL);
    coap_payload(&m.w, p, n);
    n = dgram(valve, bridge);
    send_dg(&net, valve, bridge, m.dg, n, skip);
}

static void test_parts(void) {
    static uint8_t body[1000];
    start(true);
    for (unsigned i = 0; i < sizeof body; i += 100u) {
        body[i] = 0x50, body[i + 1] = (uint8_t)i, body[i + 2] = 97;
        memset(body + i + 3, 0x42, 97);
    }
    static char want[6000];
    size_t      w = (size_t)sprintf(want, "bridge > valve-3f21  ACK 2.05  mid=0005 tok=07 ");
    for (unsigned i = 0; i < sizeof body; i += 100u) {
        w += (size_t)sprintf(want + w, " 50%02x=", i & 255u);
        for (unsigned k = 0; k < 97u; k++) {
            w += (size_t)sprintf(want + w, "42");
        }
    }
    begin(COAP_CON, COAP_PUT, 1, "VA0123456789"); /* so that it has a name */
    send_msg(&net, bridge, valve);
    n_lines = 0;
    send_long(5, body, sizeof body, -1);
    CHECK(n_lines > 8u && join(0) && strcmp(joined, want) == 0);
    CHECK_EQ(listen_counts()->messages, 2);

    /* To more devices at once, their frames in turn, and each twice. */
    n_lines = 0;
    static uint8_t f[4][20][127];
    size_t         fl[4][20], k = 0;
    for (unsigned d = 0; d < 4u; d++) {
        uint8_t to[8];
        memcpy(to, valve, 8);
        to[2] = (uint8_t)(0x40u + d);
        begin(COAP_ACK, COAP_CONTENT, (uint16_t)(0x100u + d), NULL);
        coap_payload(&m.w, body, sizeof body);
        size_t n = dgram(to, bridge);
        part_tag++;
        uint8_t b[LOWPAN_FRAME_MAX];
        size_t  bl;
        for (k = 0; (bl = lowpan_frag_body(m.dg, n, part_tag, (unsigned)k, b)) != 0; k++) {
            fl[d][k] = data(f[d][k], &net, to, bridge, b, bl);
        }
    }
    for (size_t i = 0; i < k; i++) {
        for (unsigned d = 0; d < 4u; d++) {
            frame(f[d][i], fl[d][i], true);
            frame(f[d][i], fl[d][i], true);
        }
    }
    CHECK_EQ(n_lines, 4u * k);
    for (unsigned d = 0; d < 4u; d++) {
        CHECK(join(d) && strcmp(strchr(joined, '=') + 5, strchr(want, '=') + 5) == 0);
    }
    CHECK_EQ(listen_counts()->incomplete, 0);

    /* A part lost, at any place: what follows it is not written, and it counts once. */
    for (int skip = 0; skip < 11; skip++) {
        start(true);
        send_long(7, body, sizeof body, skip);
        CHECK_EQ(n_lines, (unsigned)skip);
        now += 61000;
        n_lines = 0;
        send_long(8, body, sizeof body, -1);
        CHECK(join(0));
        CHECK_EQ(listen_counts()->incomplete, 1);
    }
    /* More at once than there is room for. */
    start(true);
    for (unsigned i = 0; i < 20u; i++) {
        send_long((uint16_t)(20u + i), body, sizeof body, (int)k - 1); /* the last part */
    }
    CHECK_EQ(listen_counts()->incomplete, 4);
    /* A block of a longer document but its first is shown as it is. */
    n_lines = 0;
    begin(COAP_ACK, COAP_CONTENT, 9, NULL);
    coap_option(&m.w, 23, "\x1D", 1);
    coap_payload(&m.w, body, 200);
    size_t n = dgram(valve, bridge);
    send_dg(&net, valve, bridge, m.dg, n, -1);
    CHECK(join(0) && strstr(joined, " o23=1d  raw=50006142") && strlen(strstr(joined, "raw=")) == 404u);
    /* One that is no list to its end says so. */
    n_lines = 0;
    send_long(10, body, 250, -1);
    CHECK(join(0) && strstr(joined, "4242 (ends inside a tag)"));
}

/* What is hidden stays so wherever the parts divide it. */
static void test_hidden_parts(void) {
    static const uint8_t secret[24] = {0xD1, 0xE2, 0xF3, 0xA4, 0xB5, 0xC6, 0xD7, 0xE8, 0xD9, 0xEA, 0xFB, 0xAC,
                                       0xBD, 0xCE, 0xDF, 0xE0, 0x91, 0xA2, 0xB3, 0xC4, 0xD5, 0xE6, 0xF7, 0x88};
    uint8_t              b[600];
    for (unsigned shift = 0; shift < 130u; shift++) {
        size_t n = 0;
        start(true);
        memset(b, 0x42, sizeof b);
        n = 3u + shift;
        b[0] = 0x50, b[1] = 0, b[2] = (uint8_t)shift;
        CHECK(tlv_put(b, sizeof b, &n, 0x0261, secret, 24));
        CHECK(tlv_put(b, sizeof b, &n, 0x7070, "VA0123456789", 12));
        uint8_t v[40];
        memset(v, 0x43, sizeof v);
        memcpy(v + 11, home_key, 16);
        CHECK(tlv_put(b, sizeof b, &n, 0x7071, v, 40));
        CHECK(tlv_put(b, sizeof b, &n, 0x025E, secret + 8, 8));
        CHECK(tlv_put(b, sizeof b, &n, 0x7072, home_key, 16));
        CHECK(tlv_put(b, sizeof b, &n, 0x7073, "\x01\x02", 2));
        send_long((uint16_t)shift, b, n, -1);
        CHECK(n_lines > 1u && join(0));
        CHECK(strstr(joined, " 0261[24] 7070=VA0123456789 7071=") && strstr(joined, " 025e[8] 7072[16] 7073=0102"));
        hidden(secret, 24);
        for (unsigned i = 0; i < 64u; i++) { /* the joined text as a line, for the same check */
            lines[i][0] = '\0';
        }
        snprintf(lines[0], sizeof lines[0], "%s", joined);
        hidden(secret, 24);
        for (unsigned i = 0; i + 8u <= 16u; i++) { /* less than half of the key is no use */
            char hex[17];
            for (unsigned k = 0; k < 8u; k++) {
                sprintf(hex + 2u * k, "%02x", home_key[i + k]);
            }
            CHECK(!has(hex));
        }
        /* A sign-in and its answer, both in parts. */
        n_lines = 0;
        begin(COAP_CON, COAP_POST, 0x700, "auth/token");
        memcpy(b + shift, secret, 24);
        coap_payload(&m.w, b, 200);
        send_msg(&net, bridge, valve);
        CHECK(join(0) && has(" auth/token  mid=0700 tok=07  hidden[200]"));
        hidden(secret, 24);
        n_lines = 0;
        send_long(0x701, b, 200, -1);
        CHECK(join(0) && has(" hidden[200]"));
        hidden(secret, 24);
    }
}

/* What hides in odd places, divided between the parts at every byte. */
static void test_hidden_places(void) {
    static const uint8_t secret[40] = {0xD1, 0xE2, 0xF3, 0xA4, 0xB5, 0xC6, 0xD7, 0xE8, 0xD9, 0xEA, 0xFB, 0xAC, 0xBD, 0xCE,
                                       0xDF, 0xE0, 0x91, 0xA2, 0xB3, 0xC4, 0xD5, 0xE6, 0xF7, 0x88, 0x99, 0xAB, 0xCB, 0xDB,
                                       0xEB, 0xFC, 0x8D, 0x9E, 0xAF, 0xB1, 0xC2, 0xD3, 0xE4, 0xF5, 0x86, 0x97};
    enum { LATER, INNER, INNER_LONG, STRAY, STRAY_KEY, LATER_KEY, LONG_KEY, KINDS };
    for (unsigned kind = 0; kind < KINDS; kind++) {
        for (unsigned shift = 0; shift < 200u; shift++) {
            uint8_t b[600];
            size_t  n = 0;
            start(true);
            memset(b, 0x42, sizeof b);
            const bool    key  = kind >= STRAY_KEY;
            const uint8_t len  = kind == INNER_LONG ? 40 : 16;
            const uint8_t *is  = key ? home_key : secret;
            if (kind == INNER || kind == INNER_LONG || kind == LONG_KEY) {
                b[0] = 0x50, b[1] = 0, b[2] = (uint8_t)shift; /* fills up to the place */
                n    = 3u + shift;
                uint8_t v[80];
                size_t  k = 0;
                CHECK(tlv_put(v, sizeof v, &k, 0x7001, "\x01\x02", 2));
                CHECK(tlv_put(v, sizeof v, &k, key ? 0x7002 : 0x0261, is, len));
                CHECK(tlv_put(v, sizeof v, &k, 0x7003, "\x03\x04", 2));
                CHECK(tlv_put(b, sizeof b, &n, 0x7777, v, (uint8_t)k));
                CHECK(tlv_put(b, sizeof b, &n, 0x7004, "\x05\x06", 2));
            } else {
                n = shift + 1u; /* no list, or not from its beginning */
                if (kind == STRAY && shift % 2u) {
                    memset(b, 0, n);
                }
                CHECK(tlv_put(b, sizeof b, &n, key ? 0x7002 : 0x0261, is, len));
            }
            begin(COAP_ACK, COAP_CONTENT, (uint16_t)shift, NULL);
            if (kind == LATER || kind == LATER_KEY) {
                coap_option(&m.w, 23, "\x1b", 1);
            }
            coap_payload(&m.w, b, n + 150u);
            send_msg(&net, valve, bridge);
            CHECK(n_lines > 1u && join(0));
            const unsigned had = n_lines;
            snprintf(lines[n_lines++], sizeof lines[0], "%s", joined);
            for (unsigned i = 0; i + 4u <= len; i++) {
                char hex[9];
                sprintf(hex, "%02x%02x%02x%02x", is[i], is[i + 1u], is[i + 2u], is[i + 3u]);
                CHECK(!has(hex));
            }
            if (kind == INNER || kind == INNER_LONG || kind == LONG_KEY) { /* and no more than that */
                CHECK(strstr(joined, "7001020102") && strstr(joined, "7003020304 7004=0506"));
            } else if (kind == LATER) {
                CHECK(strstr(joined, "42026110(hidden[") && strstr(joined, "])4242"));
            }
            n_lines = had;
        }
    }
    /* A tag that is read wrongly takes the head of a secret one into its short value, or ends right behind that. */
    for (unsigned way = 0; way < 2u; way++) {
        static const uint8_t before[2][8] = {{0x70, 0x05, 12, 0x02, 0x61, 8}, {0x70, 0x05, 5, 1, 2, 0x02, 0x61, 8}};
        const size_t         k            = way == 0 ? 6u : 8u;
        uint8_t              b[250];
        memset(b, 0x42, sizeof b);
        memcpy(b, before[way], k);
        memcpy(b + k, secret, 8);
        start(true);
        send_long(5, b, sizeof b, -1);
        CHECK(join(0) && strstr(joined, "7005"));
        CHECK(!strstr(joined, "d1e2") && !strstr(joined, "a4b5") && !strstr(joined, "d7e8"));
    }
    /* In one frame: deeper in a value, and in one that is no list. */
    for (unsigned way = 0; way < 2u; way++) {
        uint8_t v[40] = {0x01}, w[40];
        size_t  k = way, n = 0;
        CHECK(tlv_put(v, sizeof v, &k, 0x0261, secret, 16));
        CHECK(tlv_put(w, sizeof w, &n, way ? 0x7777 : 0x7001, v, (uint8_t)k));
        if (!way) {
            memcpy(v, w, n);
            k = n;
            n = 0;
            CHECK(tlv_put(w, sizeof w, &n, 0x7777, v, (uint8_t)k));
        }
        start(true);
        begin(COAP_CON, COAP_PUT, 6, "x");
        coap_payload(&m.w, w, n);
        send_msg(&net, bridge, valve);
        CHECK_EQ(n_lines, 1);
        CHECK(has(way ? " 7777=01026110(hidden[16])" : " 7777=700113026110(hidden[16])"));
        hidden(secret, 16);
    }
    /* What looks like a secret tag in a long value hides no more than that value. */
    {
        uint8_t b[250];
        size_t  n = 0;
        uint8_t v[60];
        memset(v, 0x11, sizeof v);
        v[0] = 0, v[1] = 7, v[2] = 0xE6;
        CHECK(tlv_put(b, sizeof b, &n, 0x7001, v, sizeof v));
        for (unsigned i = 0; i < 20u; i++) {
            CHECK(tlv_put(b, sizeof b, &n, 0x7002, "\x01\x02", 2));
        }
        start(true);
        send_long(7, b, n, -1);
        CHECK(join(0) && strstr(joined, "7001=0007e6(hidden["));
        unsigned seen = 0;
        for (const char *at = joined; (at = strstr(at, " 7002=0102")) != NULL; at++) {
            seen++;
        }
        CHECK_EQ(seen, 20);
    }
    /* A secret that runs past the end of a misread value, and holds what looks like another one there. */
    for (unsigned shift = 0; shift < 120u; shift++) {
        uint8_t b[250], own[32];
        memcpy(own, secret, sizeof own);
        own[7] = 0, own[8] = 3, own[9] = 0xFF;
        memset(b, 0x42, sizeof b);
        b[0] = 0x70, b[1] = 1, b[2] = (uint8_t)shift; /* a whole tag, then one that is misread */
        uint8_t *p = b + 3u + shift;
        p[0] = 0x70, p[1] = 2, p[2] = 20;
        p[3] = 0x70, p[4] = 3, p[5] = 7; /* inner: ends where own[7] begins */
        p[6] = 0x01, p[7] = 0x02, p[8] = 0x61, p[9] = 32;
        memcpy(p + 10, own, 32);
        p[5] = 11; /* 01 02 61 20 and own[0..6] */
        start(true);
        send_long((uint16_t)shift, b, sizeof b, -1);
        CHECK(join(0));
        snprintf(lines[n_lines++], sizeof lines[0], "%s", joined);
        for (unsigned i = 0; i + 4u <= sizeof own; i++) { /* as hex only, as it holds a zero */
            char hex[9];
            sprintf(hex, "%02x%02x%02x%02x", own[i], own[i + 1u], own[i + 2u], own[i + 3u]);
            CHECK(!has(hex));
        }
    }
    /* A later block that begins inside the key, with any number of its bytes in the first part. */
    for (unsigned from = 1; from <= 12u; from++) {
        for (unsigned room = 30; room < 90u; room++) {
            uint8_t b[150], fill[90];
            memset(b, 0x42, sizeof b);
            memset(fill, 0x55, sizeof fill);
            memcpy(b, home_key + from, 16u - from);
            start(true);
            begin(COAP_ACK, COAP_CONTENT, 8, NULL);
            coap_option(&m.w, 4, fill, room);
            coap_option(&m.w, 23, "\x1b", 1);
            coap_payload(&m.w, b, sizeof b);
            send_msg(&net, valve, bridge);
            CHECK(join(0));
            snprintf(lines[n_lines++], sizeof lines[0], "%s", joined);
            for (unsigned i = from; i + 4u <= 16u; i++) {
                char hex[9];
                sprintf(hex, "%02x%02x%02x%02x", home_key[i], home_key[i + 1u], home_key[i + 2u], home_key[i + 3u]);
                CHECK(!has(hex));
            }
        }
    }
    /* A sign-in whose options go on in the next part: its answer is hidden. */
    for (unsigned len = 20; len < 200u; len++) {
        uint8_t session[200];
        memset(session, 0x55, sizeof session);
        for (unsigned later = 0; later < 2u; later++) {
            start(true);
            if (later) { /* the path is in the next part */
                begin(COAP_CON, COAP_POST, 0x800, NULL);
                coap_option(&m.w, 3, session, len);
                coap_option(&m.w, COAP_OPT_URI_PATH, "auth", 4);
            } else {
                begin(COAP_CON, COAP_POST, 0x800, "auth/token");
                coap_option(&m.w, COAP_OPT_SESSION, session, len);
            }
            coap_payload(&m.w, session, 60);
            send_msg(&net, bridge, valve);
            begin(COAP_ACK, COAP_CONTENT, 0x800, NULL);
            coap_payload(&m.w, secret, 16);
            send_msg(&net, valve, bridge);
            CHECK(has(" hidden[16]"));
            hidden(secret, 16);
        }
    }
    /* Under the other key with the same tag it is another message. The same tag again is one too. */
    uint8_t text[200], one[LOWPAN_FRAME_MAX], two[LOWPAN_FRAME_MAX], f[127];
    memset(text, 0x42, sizeof text);
    memcpy(text + 100, secret, 40);
    start(true);
    begin(COAP_ACK, COAP_CONTENT, 0x900, NULL);
    coap_option(&m.w, 23, "\x1b", 1);
    coap_payload(&m.w, text, sizeof text);
    const size_t n = dgram(valve, bridge);
    const size_t a = lowpan_frag_body(m.dg, n, 77, 0, one), z = lowpan_frag_body(m.dg, n, 77, 1, two);
    frame(f, data(f, &net, valve, bridge, one, a), true);
    frame(f, data(f, &pairing, valve, bridge, two, z), true);
    CHECK_EQ(n_lines, 1);
    hidden(secret, 40);
    start(true);
    part_tag = 500;
    send_dg(&net, valve, bridge, m.dg, n, -1);
    const unsigned parts = n_lines;
    now += 20000;
    part_tag = 500;
    send_dg(&net, valve, bridge, m.dg, n, -1);
    CHECK(parts > 1u && n_lines == 2u * parts);
    CHECK_EQ(listen_counts()->incomplete, 0);
}

static void test_counts(void) {
    uint8_t f[127];
    start(true);
    begin(COAP_CON, COAP_GET, 1, "time");
    size_t n = dgram(bridge, valve), len = data(f, &net, bridge, valve, m.dg, n);
    frame(f, len, false);
    CHECK_EQ(listen_counts()->damaged, 1);
    frame(f, len, true);
    frame(f, len, true);
    CHECK_EQ(n_lines, 1);
    CHECK_EQ(listen_counts()->repeats, 1);
    now += 61000; /* the same after a while is news */
    frame(f, len, true);
    CHECK_EQ(n_lines, 2);
    len = data(f, &other, bridge, valve, m.dg, n);
    frame(f, len, true);
    CHECK_EQ(listen_counts()->wrong_key, 1);
    CHECK_EQ(n_lines, 2);
    frame(f, data(f, &net, bridge, relay_, m.dg, n), true); /* another sender: news */
    CHECK_EQ(n_lines, 3);
    mac_build_wakeup(f, MAC_PAN_TADO, 1, valve, 9);
    frame(f, MAC_WAKE_LEN, true);
    CHECK_EQ(listen_counts()->wake, 1);
    frame(f, 0, true);
    CHECK_EQ(listen_counts()->frames, 8);
    start(false);
    frame(f, data(f, &net, bridge, valve, m.dg, n), true);
    CHECK_EQ(listen_counts()->no_key, 1);
    CHECK_EQ(n_lines, 0);

    /* The longest line that a frame can give is not cut. */
    start(true);
    begin(COAP_NON, COAP_GET, 1, "auth");
    coap_option(&m.w, 65000, "", 0);
    for (unsigned i = 0; i < 60u; i++) {
        coap_option(&m.w, 65000, "", 0);
    }
    send_msg(&net, bridge, valve);
    CHECK_EQ(n_lines, 1);
    CHECK_EQ(listen_counts()->cut, 0);
}

/* --- Secrets ---------------------------------------------------------------- */
static void test_hidden(void) {
    static const uint8_t  secret[16] = {0xD1, 0xE2, 0xF3, 0xA4, 0xB5, 0xC6, 0xD7, 0xE8,
                                        0xD9, 0xEA, 0xFB, 0xAC, 0xBD, 0xCE, 0xDF, 0xE0};
    static const uint16_t tags[]     = {0x0003, 0x0007, 0x0012, 0x025E, 0x0261, 0x0262};
    uint8_t               b[64];
    start(true);
    for (unsigned i = 0; i < 6u; i++) {
        size_t n = 0;
        n_lines  = 0;
        CHECK(tlv_put(b, sizeof b, &n, 0x025F, "\x05\xA0", 2));
        CHECK(tlv_put(b, sizeof b, &n, tags[i], secret, 16));
        begin(COAP_ACK, COAP_CONTENT, (uint16_t)i, NULL); /* an answer has no path */
        coap_payload(&m.w, b, n);
        send_msg(&net, valve, bridge);
        CHECK_EQ(n_lines, 1);
        CHECK(has(" 025f=05a0 ") && has("[16]"));
        /* The same cut off in the middle of the secret, or with something before it. */
        begin(COAP_ACK, COAP_CONTENT, (uint16_t)(0x100u + i), NULL);
        coap_payload(&m.w, b, n - 3u);
        send_msg(&net, bridge, valve);
        begin(COAP_ACK, COAP_CONTENT, (uint16_t)(0x200u + i), NULL);
        coap_payload(&m.w, b + 2, n - 2u);
        send_msg(&net, relay_, bridge);
        CHECK_EQ(n_lines, 3);
        hidden(secret, 16);
    }
    /* Sign-ins and pairings by their path, whatever is in them. */
    static const char *const paths[] = {"auth/token", "auth/key", "d/pair", "d/I/x/pair/found"};
    for (unsigned i = 0; i < 4u; i++) {
        n_lines = 0;
        begin(COAP_CON, COAP_POST, (uint16_t)(0x300u + i), paths[i]);
        coap_option(&m.w, 100, secret, 8);
        coap_payload(&m.w, secret, 16);
        send_msg(&net, bridge, valve);
        CHECK_EQ(n_lines, 1);
        CHECK(has(paths[i]) && has("hidden[16]") && has("o100[8]"));
        hidden(secret, 16);
    }
    /* Values in such a path or its query, and its answer, by its token or its number. */
    for (unsigned i = 0; i < 2u; i++) {
        n_lines = 0;
        begin(COAP_CON, COAP_GET, (uint16_t)(0x340u + i), "auth/S3CRETTOKEN");
        coap_option(&m.w, 15, i ? "auth=S3CRETTOKEN" : "S3CRETTOKEN", i ? 16 : 11);
        send_msg(&net, bridge, valve);
        CHECK(has(i ? " auth/*?auth=*  mid" : " auth/*?*  mid"));
        CHECK(!has("S3C") && !has("TOKEN"));
        begin(COAP_ACK, COAP_CONTENT, (uint16_t)(i ? 0x340u + i : 0x999u), NULL);
        if (i) { /* no token */
            coap_begin(&m.w, m.coap, sizeof m.coap, COAP_ACK, COAP_CONTENT, 0x341, (const uint8_t *)"", 0);
        }
        coap_payload(&m.w, secret, 16);
        send_msg(&net, valve, bridge);
        CHECK_EQ(n_lines, 2);
        CHECK(has("hidden[16]"));
        hidden(secret, 16);
    }
    n_lines = 0;
    begin(COAP_CON, COAP_GET, 0x350, "auth/key");
    send_msg(&net, bridge, valve);
    begin(COAP_ACK, COAP_CONTENT, 0x351, NULL);
    coap_payload(&m.w, secret, 15);
    send_msg(&net, relay_, valve); /* another sends nothing of it */
    CHECK(has("raw="));
    n_lines = 0;
    begin(COAP_CON, COAP_GET, 0x352, "x"); /* the token is another request's now */
    send_msg(&net, bridge, valve);
    begin(COAP_ACK, COAP_CONTENT, 0x352, NULL);
    coap_payload(&m.w, secret, 14);
    send_msg(&net, valve, bridge);
    CHECK(has("raw=") && !has("hidden"));
    /* A secret tag inside another's value. */
    n_lines  = 0;
    size_t k = 0, inner = 0;
    CHECK(tlv_put(b + 3, sizeof b - 3u, &inner, 0x0261, secret, 16));
    CHECK(tlv_put(b, sizeof b, &k, 0x7777, b + 3, (uint8_t)inner));
    begin(COAP_CON, COAP_PUT, 0x360, "x");
    coap_payload(&m.w, b, k);
    send_msg(&net, bridge, valve);
    CHECK(has(" 7777[19]"));
    hidden(secret, 16);
    /* A value that only looks a little like it, such as a schedule's, shows. */
    n_lines = 0;
    begin(COAP_CON, COAP_PUT, 0x361, "x");
    coap_payload(&m.w, "\x50\x00\x06\x01\x00\x07\x08\x02\x03", 9);
    send_msg(&net, bridge, valve);
    CHECK(has(" 5000=010007080203"));
    /* Everything under the pairing key, also an answer, which has no path. */
    n_lines = 0;
    begin(COAP_ACK, COAP_CONTENT, 0x380, NULL);
    coap_payload(&m.w, secret, 16);
    send_msg(&pairing, bridge, valve);
    CHECK_EQ(n_lines, 1);
    CHECK(has("hidden[16]"));
    hidden(secret, 16);
    /* The network's key anywhere: in a value, in an option, in something unknown. */
    n_lines  = 0;
    size_t n = 0;
    CHECK(tlv_put(b, sizeof b, &n, 0x7777, home_key, 16));
    begin(COAP_CON, COAP_PUT, 0x400, "x");
    coap_option(&m.w, 100, home_key, 16);
    coap_payload(&m.w, b, n);
    send_msg(&net, bridge, valve);
    n = lowpan_build_udp_ll(m.dg, sizeof m.dg, valve, bridge, 7, 9, home_key, 16);
    send_dg(&net, bridge, valve, m.dg, n, -1);
    CHECK_EQ(n_lines, 2);
    hidden(home_key, 16);
}

/* --- The key ---------------------------------------------------------------- */
static void test_key(void) {
    uint8_t              coap[PAIR_COAP_LEN], f[127];
    struct listen_secret k;
    start(false);
    CHECK_EQ(listen_key_state(), LISTEN_KEY_NONE);
    /* One that only the device can read. */
    begin(COAP_CON, COAP_POST, 9, "d/pair");
    coap_payload(&m.w, "\x07\x10qqqqqqqqqqqqqqqq", 18);
    send_msg(&pairing, valve, bridge);
    CHECK_EQ(listen_counts()->wrapped, 1);
    CHECK_EQ(listen_key_state(), LISTEN_KEY_NONE);
    /* The same path under no pairing key, a cut off one, one of another length. */
    begin(COAP_CON, COAP_POST, 10, "d/pair");
    coap_payload(&m.w, "\x12\x10short", 7);
    send_msg(&pairing, valve, bridge);
    begin(COAP_CON, COAP_POST, 11, "d/pair");
    coap_payload(&m.w, "\x12\x04" "abcd", 6);
    send_msg(&pairing, valve, bridge);
    begin(COAP_CON, COAP_POST, 12, "x/pair");
    coap_payload(&m.w, "\x12\x10qqqqqqqqqqqqqqqq", 18);
    send_msg(&pairing, valve, bridge);
    CHECK_EQ(listen_key_state(), LISTEN_KEY_NONE);
    CHECK(!listen_secret_take(&k));
    /* As this firmware sends it (src/pair.c). */
    size_t n = pair_build_coap(coap, sizeof coap, 13, (const uint8_t *)"sessions", home_key);
    CHECK_EQ(n, PAIR_COAP_LEN);
    n = lowpan_build_udp_ll(m.dg, sizeof m.dg, bridge, valve, 5683, 5683, coap, n);
    send_dg(&pairing, valve, bridge, m.dg, n, -1);
    CHECK_EQ(listen_key_state(), LISTEN_KEY_FOUND);
    CHECK(listen_secret_take(&k));
    CHECK(!listen_secret_take(&k));
    CHECK_MEM(k.key, home_key, 16);
    CHECK(k.has_bridge);
    CHECK_MEM(k.bridge, bridge, 8);
    CHECK(has("bridge > device-3f21  CON POST d/pair") && has("hidden[18]"));
    hidden(home_key, 16);
    hidden((const uint8_t *)"sessions", 8);
    /* A second one, such as a neighbour's, changes nothing. */
    n = pair_build_coap(coap, sizeof coap, 14, (const uint8_t *)"sessions", other_key);
    n = lowpan_build_udp_ll(m.dg, sizeof m.dg, relay_, valve, 5683, 5683, coap, n);
    send_dg(&pairing, valve, relay_, m.dg, n, -1);
    CHECK(!listen_secret_take(&k));
    CHECK_EQ(listen_key_state(), LISTEN_KEY_FOUND);
    begin(COAP_CON, COAP_GET, 15, "time");
    n = dgram(bridge, valve);
    frame(f, data(f, &net, bridge, valve, m.dg, n), true);
    CHECK_EQ(listen_key_state(), LISTEN_KEY_IN_USE);
    /* Saved without the bridge's address: its advertisements tell it. */
    memset(&k, 0, sizeof k);
    memcpy(k.key, home_key, 16);
    listen_init(&k);
    static const uint8_t ip[4];
    n   = lowpan_build_ra(m.dg, sizeof m.dg, bridge, ip, ip);
    n   = mac_build_broadcast(&other, f, sizeof f, false, 1, relay_, 1, m.dg, n);
    CHECK(n > 0);
    frame(f, n, true);
    CHECK(!listen_secret_take(&k));
    n = lowpan_build_ra(m.dg, sizeof m.dg, bridge, ip, ip);
    n = mac_build_broadcast(&net, f, sizeof f, false, 1, bridge, 1, m.dg, n);
    frame(f, n, true);
    CHECK(listen_secret_take(&k));
    CHECK_MEM(k.bridge, bridge, 8);
}

/* --- The log ---------------------------------------------------------------- */
static void test_ring(void) {
    char            memory_[32], out[64];
    struct log_ring r;
    uint64_t        at = 0;
    log_ring_init(&r, memory_, sizeof memory_);
    CHECK_EQ(log_ring_read(&r, &at, out, sizeof out), 0);
    CHECK_EQ(log_ring_last(&r, 5), 0);
    log_ring_add(&r, "one", 3);
    log_ring_add(&r, "t\no", 3);
    CHECK_EQ(log_ring_read(&r, &at, out, sizeof out), 8);
    CHECK_MEM(out, "one\nt o\n", 8);
    at = log_ring_last(&r, 1);
    CHECK_EQ(log_ring_read(&r, &at, out, sizeof out), 4);
    at = 2; /* in the middle of a line that then goes */
    log_ring_add(&r, "0123456789012345678901234", 25);
    CHECK_EQ(log_ring_read(&r, &at, out, sizeof out), 30);
    CHECK_MEM(out, "t o\n0123", 8);
    log_ring_add(&r, "0123456789012345678901234567890123", 34); /* never fits */
    log_ring_add(&r, "abcdefghijabcdefghijabcdefghija", 31);    /* just fits */
    at = 0;
    CHECK_EQ(log_ring_read(&r, &at, out, 10), 10);
    CHECK_EQ(log_ring_read(&r, &at, out + 10, 54), 22);
    CHECK_MEM(out, "abcdefghijabcdefghijabcdefghija\n", 32);
    CHECK_EQ(log_ring_line(&r, 0), r.begin);
    CHECK_EQ(log_ring_line(&r, r.begin + 1u), r.end);
    /* Many of any length: always whole lines. */
    for (unsigned i = 0; i < 5000u; i++) {
        memset(out, 'a' + (int)(i % 26u), sizeof out);
        log_ring_add(&r, out, (i * 7u) % 32u);
        CHECK(r.end - r.begin <= sizeof memory_);
        at       = 0;
        size_t n = log_ring_read(&r, &at, out, sizeof out), run = 0;
        CHECK(n > 0 && out[n - 1u] == '\n');
        for (size_t j = 0; j < n; j++) {
            CHECK(out[j] == '\n' || run == 0 || out[j] == out[j - 1u]);
            run = out[j] == '\n' ? 0 : run + 1u;
        }
    }
}

/* --- Random bytes ------------------------------------------------------------ */
/* The first byte chooses: a frame as it is, or one that the key opens, with the rest as
 * its datagram, as the message in it, or as parts. */
static void any(const uint8_t *p, size_t n) {
    uint8_t f[127];
    if (n < 2u) {
        return;
    }
    const uint8_t        how = *p++;
    const struct ccm_key *k  = how & 0x80u ? &pairing : &net;
    const uint8_t *to = how & 0x40u ? valve : bridge, *from = how & 0x40u ? bridge : valve;
    n--;
    if ((how & 3u) == 0) {
        frame(p, n < 200u ? n : 200u, true);
    } else if ((how & 3u) == 1u || n > 1200u) {
        n = n < MAC_DATA_MAX_DGRAM ? n : MAC_DATA_MAX_DGRAM;
        frame(f, data(f, k, to, from, p, n), true);
    } else if ((how & 3u) == 2u) {
        size_t dl = lowpan_build_udp_ll(m.dg, sizeof m.dg, from, to, 5683, 5683, p, n);
        send_dg(k, to, from, m.dg, dl, -1);
    } else { /* a well-formed head, so that its options and payload are reached */
        m.coap[0] = 0x40, m.coap[1] = p[0], m.coap[2] = 0, m.coap[3] = p[0];
        memcpy(m.coap + 4, p, n);
        size_t dl = lowpan_build_udp_ll(m.dg, sizeof m.dg, from, to, 5683, 5683, m.coap, n + 4u);
        send_dg(k, to, from, m.dg, dl, how & 4u ? 1 : -1);
    }
    now += (uint32_t)(how & 0x38u) * 200u;
    n_lines = 0;
}

#ifdef LIBFUZZER
int LLVMFuzzerTestOneInput(const uint8_t *p, size_t n);
int LLVMFuzzerTestOneInput(const uint8_t *p, size_t n) {
    static unsigned runs;
    if (runs++ % 1000u == 0) {
        start(runs % 2000u < 1000u);
    }
    any(p, n);
    if (t_failed) {
        abort();
    }
    return 0;
}
#else
static void test_random(void) {
    static uint8_t b[1300];
    srand(1);
    start(true);
    for (unsigned i = 0; i < 40000u; i++) {
        size_t n = (size_t)rand() % (i % 8u == 0 ? sizeof b : 120u);
        for (size_t j = 0; j < n; j++) {
            b[j] = (uint8_t)(rand() % (i % 3u == 0 ? 18 : 256));
        }
        any(b, n);
    }
}

int main(void) {
    test_lines();
    test_passed_on();
    test_parts();
    test_counts();
    test_hidden();
    test_hidden_parts();
    test_hidden_places();
    test_key();
    test_ring();
    test_random();
    return TEST_REPORT("test_listen");
}
#endif
