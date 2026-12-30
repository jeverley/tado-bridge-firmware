/* Host test for the zones' weeks with no server: local time
 * (bridge/coordinator/time_zone.c) against the C library's, the week run over
 * the real feed (coordinator/schedule.c), and its records on a flash that can lose
 * power at any step (storage/schedule_store.c). The exchange's ports are the exchange test's. */
#define _DEFAULT_SOURCE
#include <stdlib.h>
#include <time.h>
#define main feed_main
int feed_main(void);
#include "test_exchange.c"
#undef main

#include "coordinator/manual.h"
#include "coordinator/schedule.h"
#include "coordinator/time_zone.h"
#include "storage/schedule_store.h"

/* --- The flash -------------------------------------------------------------------- */
#define SECTORS (2u * SCHEDULE_STORE_SLOTS)
static struct {
    uint8_t  b[SECTORS][4096];
    unsigned reads, erases;
    int      left; /* erases and programs until the power goes, -1 for never */
    bool     open, broken;
} fl;

static bool power(void) {
    if (fl.left > 0) {
        fl.left--;
    }
    return fl.left != 0;
}

void board_flash_open(enum board_area a) {
    CHECK(a == BOARD_AREA_SCHEDULES);
    fl.open = true;
}
void board_flash_close(enum board_area a) {
    CHECK(a == BOARD_AREA_SCHEDULES);
    fl.open = false;
}
/* A sector is a unit; no access crosses one. */
bool board_flash_read(enum board_area a, uint32_t at, uint8_t *dst, size_t n) {
    const uint32_t sector = at / BOARD_FLASH_UNIT, off = at % BOARD_FLASH_UNIT;
    CHECK(a == BOARD_AREA_SCHEDULES);
    CHECK(sector < SECTORS && off + n <= 4096u);
    fl.reads++;
    memcpy(dst, &fl.b[sector][off], n);
    return !fl.broken;
}
bool board_flash_program(enum board_area a, uint32_t at, const uint8_t *src, size_t n) {
    const uint32_t sector = at / BOARD_FLASH_UNIT, off = at % BOARD_FLASH_UNIT;
    CHECK(a == BOARD_AREA_SCHEDULES);
    CHECK(fl.open && sector < SECTORS && off % BOARD_FLASH_XFER == 0 && n <= BOARD_FLASH_XFER);
    const bool on = fl.left != 0 && !fl.broken, ok = power() && on;
    for (size_t i = 0; i < (ok ? n : n / 2u) && on; i++) {
        fl.b[sector][off + i] &= src[i];
    }
    return ok;
}
bool board_flash_erase(enum board_area a, unsigned sector) {
    CHECK(a == BOARD_AREA_SCHEDULES && fl.open && sector < SECTORS);
    fl.erases++;
    const bool on = fl.left != 0 && !fl.broken, ok = power() && on;
    if (on) {
        memset(fl.b[sector], 0xFF, ok ? 4096u : 2048u);
    }
    return ok;
}

/* --- The bridge ------------------------------------------------------------------- */
static uint32_t now_ms;
static uint32_t utc;
/* The owner confirms the last push. */
static void confirm(uint8_t slot) {
    struct coap_msg p;
    uint8_t         a[16];
    addr(a, slot);
    CHECK(coap_parse(sent.b, sent.len, &p));
    uint8_t ack[4] = {0x60, 0x44, (uint8_t)(p.mid >> 8), (uint8_t)p.mid};
    CHECK(exchange_reply_receive(a, ack, sizeof ack, now_ms / 1000u));
}

static unsigned writes; /* scheduled targets */
static bool     no_time, silent;
#ifndef COMMAND_IS_REAL /* tests/host/test_manual.c */
bool command_schedule_write(uint8_t zone, bool on, int16_t c100, bool resume) {
    const bool ok = exchange_program_set(zone, on, c100, resume, now_ms / 1000u);
    writes += ok;
    if (ok && !silent) {
        confirm(sent.iid[7]);
    }
    return ok;
}
#endif

/* A second passes: the net task's loop, with the radio task's between. */
static void second(void) {
    now_ms += 1000u;
    utc++;
    for (unsigned i = 0; i < 4u; i++) {
        schedule_poll(now_ms, no_time ? NULL : &utc);
        manual_poll(now_ms, no_time ? NULL : &utc);
        (void)schedule_store_run();
    }
}
static void seconds(unsigned n) {
    while (n-- > 0) {
        second();
    }
}
/* The clock goes on without the loop running. */
static void skip_to(uint32_t t) {
    now_ms += (t - utc) * 1000u;
    utc = t;
    second();
}

/* A Monday, 00:00 UTC, in winter. */
#define MONDAY      1767571200u /* 2026-01-05 */
#define AT(d, h, m) (MONDAY + (d) * 86400u + (h) * 3600u + (m) * 60u)
#define LONDON      "GMT0BST,M3.5.0/1,M10.5.0"

static void boot(void) {
    schedule_store_boot(true);
    schedule_boot();
    manual_boot();
}

/* Zone 3, owned by slot 5, on 20 C, and the hot water on 7. */
static void start(uint32_t t) {
    fresh();
    memset(&kvs, 0, sizeof kvs);
    memset(fl.b, 0xFF, sizeof fl.b);
    fl.reads = fl.erases = 0;
    fl.left              = -1;
    fl.broken = no_time = silent = false;
    writes                       = 0;
    now_ms                       = 1000u;
    utc                          = t;
    port_gone                    = 0;
    zone_add(3, "Lounge");
    cloud_zone_write(5, 3, 0);
    boot();
    second();
    CHECK_EQ(schedule_time_zone_set(LONDON, now_ms), SCHEDULE_OK);
}

/* Weekdays 06:30 21.0, 09:00 16.0, 17:00 20.5, 22:00 off; Saturday and
 * Sunday 08:00 19.0. Each day starts with off. */
struct day {
    uint8_t days, n;
    struct {
        uint16_t minute, c10;
    } b[BRIDGE_SCHEDULE_BLOCKS_MAX];
};
static const struct day USUAL[] = {
    {0x1F, 5, {{0, 0}, {390, 210}, {540, 160}, {1020, 205}, {1320, 0}}},
    {0x60, 2, {{0, 0}, {480, 190}}},
};
static size_t pack(uint8_t *w, const struct day *d, size_t days) {
    size_t at = 0;
    for (size_t k = 0; k < days; k++) {
        w[at++] = d[k].days;
        w[at++] = d[k].n;
        for (unsigned i = 0; i < d[k].n; i++, at += 3u) {
            bridge_schedule_block_put(w + at, d[k].b[i].minute, d[k].b[i].c10);
        }
    }
    return at;
}
static enum schedule_rc set(uint8_t zone, const struct day *d, size_t days) {
    uint8_t w[600];
    return schedule_set(zone, w, pack(w, d, days));
}
/* Waits for the flash as a caller would. */
static enum schedule_rc get(uint8_t zone, uint8_t *w, size_t *n) {
    enum schedule_rc rc = schedule_get(zone, w, n);
    for (unsigned i = 0; i < 8u && rc == SCHEDULE_BUSY; i++) {
        (void)schedule_store_run();
        schedule_poll(now_ms, no_time ? NULL : &utc);
        rc = schedule_get(zone, w, n);
    }
    return rc;
}
static bool holds(uint8_t zone, const struct day *d, size_t days) {
    uint8_t w[600], got[BRIDGE_SCHEDULE_MAX];
    size_t  n = pack(w, d, days), m;
    return get(zone, got, &m) == SCHEDULE_OK && m == n && memcmp(w, got, n) == 0;
}

static struct exchange_program prog(uint8_t zone) {
    struct exchange_program p = {0};
    CHECK(exchange_program_get(zone, &p));
    return p;
}
static bool is(uint8_t zone, int c10) {
    const struct exchange_program p = prog(zone);
    return p.on == (c10 != 0) && (c10 == 0 || p.c100 == c10 * 10);
}

/* --- Tests ------------------------------------------------------------------------ */
static void test_tz(void) {
    static const char *const rules[] = {
        LONDON,
        "IST-1GMT0,M10.5.0,M3.5.0/1", /* Dublin: winter is the other time */
        "CET-1CEST,M3.5.0,M10.5.0/3",
        "EST5EDT,M3.2.0,M11.1.0",
        "AEST-10AEDT,M10.1.0,M4.1.0/3",         /* Sydney */
        "NZST-12NZDT,M9.5.0,M4.1.0/3",          /* Auckland */
        "<+1030>-10:30<+11>-11,M10.1.0,M4.1.0", /* Lord Howe, half an hour */
        "<-03>3",                               /* no summer time */
        "IST-5:30",
        "<-02>2<-01>,M3.5.0/-1,M10.5.0/0", /* Nuuk: the day before */
    };
    for (size_t r = 0; r < sizeof rules / sizeof rules[0]; r++) {
        struct time_zone tz;
        unsigned        bad = 0, held = 0;
        uint16_t        before = 0;
        CHECK(time_zone_parse(rules[r], &tz));
        setenv("TZ", rules[r], 1);
        tzset();
        for (uint32_t t = MONDAY - 6u * 86400u; t < MONDAY + 1100u * 86400u; t += 600u) {
            const time_t tt = (time_t)t, was = (time_t)(t - 3600u), half = (time_t)(t - 1800u);
            struct tm    lt, l1, l2;
            uint8_t      day;
            uint16_t     minute;
            localtime_r(&tt, &lt);
            localtime_r(&was, &l1);
            localtime_r(&half, &l2);
            time_zone_local_get(&tz, t, &day, &minute);
            /* The hour that comes twice, the second time. */
            if ((l1.tm_gmtoff == lt.tm_gmtoff + 3600) || (l2.tm_gmtoff == lt.tm_gmtoff + 1800)) {
                held++;
                bad += minute % 30u != 29u || (held > 1u && minute < before);
            } else {
                bad += day != (lt.tm_wday + 6) % 7 || minute != lt.tm_hour * 60 + lt.tm_min;
            }
            before = minute;
        }
        CHECK_EQ(bad, 0);
        CHECK_EQ(held != 0, tz.std != tz.dst);
    }
    setenv("TZ", "UTC", 1);
    tzset();
    static const char *const wrong[] = {"",
                                        "GMT",
                                        "GM0",
                                        "Europe/London",
                                        "GMT0BST",
                                        "GMT0BST,M3.5.0/1",
                                        "GMT0BST,M13.5.0,M10.5.0",
                                        "GMT0BST,M3.6.0,M10.5.0",
                                        "GMT0BST,M3.5.7,M10.5.0",
                                        "GMT0BST,J60,J300",
                                        "GMT0BST,M3.5.0/1,M10.5.0x",
                                        "GMT25",
                                        "<+03",
                                        "<+0300000000000000000000000000000000000000000000>-3"};
    for (size_t i = 0; i < sizeof wrong / sizeof wrong[0]; i++) {
        struct time_zone tz;
        CHECK(!time_zone_parse(wrong[i], &tz));
    }
}

/* Every minute of two weeks, against the blocks read plainly. */
static void test_each_minute(void) {
    start(MONDAY - 60u);
    CHECK_EQ(set(3, USUAL, 2), SCHEDULE_OK);
    seconds(5);
    unsigned bad = 0;
    for (unsigned m = 0; m < 2u * 7u * 1440u; m++) {
        skip_to(MONDAY + m * 60u);
        const struct day *d    = &USUAL[m / 1440u % 7u >= 5u];
        unsigned          want = 0;
        for (unsigned i = 0; i < d->n; i++) {
            want = d->b[i].minute <= m % 1440u ? d->b[i].c10 : want;
        }
        bad += !is(3, (int)want);
    }
    CHECK_EQ(bad, 0);
    /* One message a change, and the flash only read: 4 changes a weekday, on
     * and off on each day of the weekend, and Sunday evening's at the start. */
    CHECK_EQ(writes, 1u + 2u * (5u * 4u + 2u * 2u));
    CHECK_EQ(fl.erases, 1);
    CHECK(bridge_zone_get(3)->follows);
}

/* The message is the cloud's block change, PROTOCOL.md:267-271. */
static void test_message(void) {
    start(AT(0, 6, 0));
    CHECK_EQ(set(3, USUAL, 2), SCHEDULE_OK);
    seconds(3);
    CHECK(is(3, 0));
    skip_to(AT(0, 6, 30));
    static const uint8_t body[] = {0x61, 0x60, 1,    1,    0x61, 0x80, 1,    0,    0x60, 0x20,
                                   1,    1,    0x61, 0xE0, 1,    1,    0x62, 0x00, 2,    0x08,
                                   0x34, 0x62, 0x40, 1,    0,    0x62, 0xE0, 1,    0};
    CHECK(push_is(5, "id=3", body, sizeof body));
    CHECK(bridge_zone_get(3)->target_c100 == 2100 && bridge_zone_get(3)->heat);
}

/* Both nights in London. A block at 01:30 starts once in October, and when
 * the skipped hour is over in March. */
static void test_clock_change(void) {
    static const struct day D[] = {{0x7F, 3, {{0, 150}, {90, 180}, {150, 210}}}};
    const uint32_t          oct = 1792886400u; /* Sunday 2026-10-25 00:00 UTC, 01:00 BST */
    start(oct - 7200u);                        /* 23:00 BST */
    CHECK_EQ(set(3, D, 1), SCHEDULE_OK);
    seconds(3);
    CHECK(is(3, 210));
    const unsigned w = writes;
    for (uint32_t t = oct - 7100u; t < oct + 4u * 3600u; t += 60u) {
        skip_to(t);
        const int32_t s = (int32_t)(t - oct);
        /* 00:00 BST; 01:30 BST; 02:30 GMT */
        CHECK(is(3,
                 s < -3599  ? 210
                 : s < 1801 ? 150
                 : s < 9001 ? 180
                            : 210)
              || (s > -3700 && s < -3500) || (s > 1700 && s < 1900) || (s > 8900 && s < 9100));
    }
    CHECK_EQ(writes, w + 3u);
    const uint32_t mar = 1774742400u; /* Sunday 2026-03-29 00:00 UTC */
    start(mar - 60u);
    CHECK_EQ(set(3, D, 1), SCHEDULE_OK);
    seconds(3);
    skip_to(mar + 3599u); /* 00:59:59, then 02:00 */
    seconds(3);
    CHECK(is(3, 180));
    skip_to(mar + 3600u + 1800u);
    CHECK(is(3, 210));
}

/* The wheel, as the owner reports it. */
static void wheel(int16_t c100) {
    struct msg m = {0};
    tlv(&m, 0x6240, 2, 1);
    tlv(&m, 0x6260, 1, 1);
    tlv(&m, 0x6280, (uint32_t)c100, 2);
    request(&m, 0x03, "h/1/z/3/overlay", NULL, NULL, 0);
    up(5, &m, now_ms / 1000u);
}

static void test_manual(void) {
    /* Until the next block, the one message ends it. */
    start(AT(0, 8, 0));
    CHECK_EQ(set(3, USUAL, 2), SCHEDULE_OK);
    seconds(3);
    wheel(2350);
    seconds(3);
    CHECK(prog(3).manual && !bridge_zone_get(3)->follows);
    unsigned w = writes;
    skip_to(AT(0, 9, 0));
    CHECK(!prog(3).manual && is(3, 160) && writes == w + 1u);
    second();
    CHECK(bridge_zone_get(3)->follows && bridge_zone_get(3)->target_c100 == 1600);
    /* Made after the block began: it stays, also if the owner is slow to
     * answer the block's message. */
    wheel(2200);
    skip_to(AT(0, 16, 59));
    CHECK(prog(3).manual && is(3, 160));
    silent = true;
    skip_to(AT(0, 17, 0));
    wheel(2300);
    silent = false;
    seconds(1000);
    CHECK(prog(3).manual && bridge_zone_get(3)->target_c100 == 2300 && is(3, 205));

    /* Until changed: the scheduled target goes on under it. */
    CHECK_EQ(schedule_ends_set(3, BRIDGE_ENDS_NEVER), SCHEDULE_OK);
    seconds(3);
    skip_to(AT(0, 22, 0));
    CHECK(prog(3).manual && is(3, 0) && bridge_zone_get(3)->target_c100 == 2300);
    CHECK(bridge_zone_get(3)->heat);
    /* ... over a restart too. */
    boot();
    seconds(5);
    uint32_t ends;
    CHECK(schedule_ends_get(3, &ends) == SCHEDULE_OK && ends == BRIDGE_ENDS_NEVER);
    skip_to(AT(1, 6, 30));
    CHECK(prog(3).manual && is(3, 210));
    CHECK_EQ(schedule_ends_set(3, BRIDGE_ENDS_NEXT), SCHEDULE_OK);
    seconds(3);
    CHECK(prog(3).manual);
    skip_to(AT(1, 9, 0));
    CHECK(!prog(3).manual);

    /* Midnight ends none when the day goes on as the evening was; the
     * next block does. A midnight that changes the target does. */
    wheel(2100);
    skip_to(AT(1, 22, 0));
    CHECK(!prog(3).manual);
    wheel(2100);
    seconds(2);
    skip_to(AT(2, 0, 0));
    seconds(3);
    CHECK(prog(3).manual);
    skip_to(AT(2, 6, 30));
    CHECK(!prog(3).manual);
    skip_to(AT(5, 12, 0));
    wheel(2100);
    seconds(2);
    skip_to(AT(6, 0, 0));
    seconds(3);
    CHECK(!prog(3).manual && is(3, 0));

    /* A new week in the middle ends none, but has its target at once. */
    static const struct day D[] = {{0x7F, 1, {{0, 175}}}};
    wheel(2100);
    CHECK_EQ(set(3, D, 1), SCHEDULE_OK);
    seconds(3);
    CHECK(prog(3).manual && is(3, 175));
}

static void test_restart(void) {
    start(AT(0, 8, 0));
    CHECK_EQ(set(3, USUAL, 2), SCHEDULE_OK);
    seconds(3);
    CHECK(is(3, 210));
    /* In the same block: nothing to say. */
    const unsigned w = writes;
    boot();
    CHECK(schedule_time_zone_is_known());
    seconds(5);
    CHECK_EQ(writes, w);
    /* A block missed: caught up, and a manual change stays. */
    wheel(2350);
    now_ms += 7200000u;
    utc += 7200u;
    boot();
    seconds(5);
    CHECK(writes == w + 1u && is(3, 160) && prog(3).manual);
    CHECK(holds(3, USUAL, 2));
}

/* The setting for manual changes is in the week's record: until that was
 * read after a start it is not known, and neither a new week nor the same
 * setting again may lose it. */
static void test_rule_unread(void) {
    static const struct day D[] = {{0x7F, 1, {{0, 175}}}};
    uint32_t                ends;
    start(AT(0, 8, 0));
    CHECK_EQ(set(3, USUAL, 2), SCHEDULE_OK);
    seconds(3);
    CHECK_EQ(schedule_ends_set(3, BRIDGE_ENDS_NEVER), SCHEDULE_OK);
    seconds(3);
    no_time = true; /* so nothing reads the record by itself */
    boot();
    schedule_poll(now_ms, NULL);
    CHECK_EQ(set(3, D, 1), SCHEDULE_BUSY);
    seconds(3);
    CHECK_EQ(set(3, D, 1), SCHEDULE_OK);
    seconds(3);
    CHECK(schedule_ends_get(3, &ends) == SCHEDULE_OK && ends == BRIDGE_ENDS_NEVER
          && holds(3, D, 1));

    boot();
    schedule_poll(now_ms, NULL);
    CHECK_EQ(schedule_ends_get(3, &ends), SCHEDULE_BUSY);
    seconds(3);
    CHECK(schedule_ends_get(3, &ends) == SCHEDULE_OK && ends == BRIDGE_ENDS_NEVER);

    boot();
    schedule_poll(now_ms, NULL);
    CHECK_EQ(schedule_ends_set(3, BRIDGE_ENDS_NEXT), SCHEDULE_OK);
    seconds(3);
    CHECK(schedule_ends_get(3, &ends) == SCHEDULE_OK && ends == BRIDGE_ENDS_NEXT);
    boot();
    seconds(3);
    CHECK_EQ(schedule_ends_get(3, &ends), SCHEDULE_BUSY);
    seconds(3);
    CHECK(schedule_ends_get(3, &ends) == SCHEDULE_OK && ends == BRIDGE_ENDS_NEXT && holds(3, D, 1));

    /* A record that cannot be read does not stop a new week. */
    boot();
    schedule_poll(now_ms, NULL);
    fl.broken = true;
    CHECK_EQ(schedule_ends_get(3, &ends), SCHEDULE_BUSY);
    seconds(3);
    CHECK_EQ(schedule_ends_get(3, &ends), SCHEDULE_NOT_KEPT);
    fl.broken = false;
    CHECK_EQ(set(3, USUAL, 2), SCHEDULE_OK);
    seconds(3);
    CHECK(holds(3, USUAL, 2));
}

static void test_not_yet(void) {
    start(AT(0, 8, 0));
    uint8_t w[600];
    size_t  n = pack(w, USUAL, 2);
    /* No time. */
    no_time = true;
    second();
    CHECK_EQ(set(3, USUAL, 2), SCHEDULE_OK);
    seconds(5);
    CHECK(writes == 0 && holds(3, USUAL, 2));
    no_time = false;
    second();
    CHECK(writes == 1 && is(3, 210));
    /* No time zone: refused. */
    start(AT(0, 8, 0));
    memset(&kvs, 0, sizeof kvs);
    boot();
    second();
    CHECK_EQ(schedule_set(3, w, n), SCHEDULE_NO_TIME_ZONE);
    CHECK_EQ(schedule_time_zone_set("Europe/London", now_ms), SCHEDULE_INVALID);
    /* No such zone, no week. */
    CHECK_EQ(schedule_time_zone_set(LONDON, now_ms), SCHEDULE_OK);
    CHECK_EQ(schedule_set(4, w, n), SCHEDULE_NO_ZONE);
    CHECK_EQ(schedule_clear(4), SCHEDULE_NO_ZONE);
    CHECK_EQ(schedule_clear(3), SCHEDULE_NO_SCHEDULE);
    CHECK_EQ(schedule_resume(3, now_ms), SCHEDULE_NO_SCHEDULE);
    CHECK_EQ(schedule_get(3, w, &n), SCHEDULE_NO_SCHEDULE);
    CHECK(!bridge_zone_get(3)->follows && writes == 0);
    /* Nothing known of the zone's state: it waits for it. */
    zone_add(6, "Hall");
    CHECK_EQ(set(6, USUAL, 2), SCHEDULE_OK);
    seconds(5);
    CHECK_EQ(writes, 0);
    cloud_zone_write(8, 6, 0);
    second();
    CHECK(writes == 1 && is(6, 210));
}

static void test_owner_silent(void) {
    start(AT(0, 9, 30));
    CHECK_EQ(set(3, USUAL, 2), SCHEDULE_OK);
    silent           = true;
    const unsigned n = sent.n;
    /* Seven hours with no answer: the exchange's resends, and the week's again
     * at most every ten minutes. */
    for (unsigned s = 0; s < 7u * 3600u; s++) {
        second();
        exchange_poll(now_ms / 1000u, true);
    }
    CHECK(writes >= 1u && writes <= 1u + 7u * 6u);
    CHECK(sent.n - n <= 7u * 6u * 8u);
    /* It is back, at the target it had: read within the hour, then told. */
    silent = false;
    skip_to(AT(0, 17, 0));
    for (unsigned s = 0; s < 3700u; s++) {
        const unsigned  k = sent.n;
        struct coap_msg p;
        second();
        if (sent.n != k) {
            continue; /* the week's, confirmed */
        }
        exchange_poll(now_ms / 1000u, true);
        CHECK(coap_parse(sent.b, sent.len, &p));
        if (sent.n != k && p.code == 0x01u) {
            struct msg m = {0};
            uint8_t    a[16];
            addr(a, 5);
            tlv(&m, 0x6160, 1, 1);
            tlv(&m, 0x6180, 0, 1);
            tlv(&m, 0x6020, 1, 1);
            tlv(&m, 0x61E0, 1, 1);
            tlv(&m, 0x6200, 2000, 2);
            tlv(&m, 0x6240, 0, 1);
            tlv(&m, 0x62E0, 0, 1);
            answer(&m, p.token, p.tkl);
            CHECK(exchange_reply_receive(a, m.b, m.len, now_ms / 1000u));
        } else if (sent.n != k) {
            confirm(5);
        }
    }
    CHECK(is(3, 205) && prog(3).settled);
}

/* An owner that confirms each write and goes on saying it holds another
 * target: told again every ten minutes, no more. */
static void test_owner_disagrees(void) {
    start(AT(0, 9, 30));
    CHECK_EQ(set(3, USUAL, 2), SCHEDULE_OK);
    unsigned w = writes;
    for (unsigned s = 0; s < 3600u; s++) {
        second();
        cloud_zone_write(5, 3, 0);
    }
    CHECK(writes - w >= 6u && writes - w <= 7u);
}

/* A block that begins while a command waits for the owner's answer: its
 * message goes after the answer, and ends that manual change. */
static void test_command_waits(void) {
    start(AT(0, 8, 59));
    CHECK_EQ(set(3, USUAL, 2), SCHEDULE_OK);
    seconds(3);
    const unsigned w = writes;
    CHECK(exchange_command_send(3, BRIDGE_COMMAND_TARGET, 2300, false, now_ms / 1000u));
    skip_to(AT(0, 9, 0));
    seconds(3);
    CHECK(writes == w && prog(3).manual);
    confirm(5);
    second();
    CHECK(writes == w + 1u && !prog(3).manual && is(3, 160));
}

/* The time is lost: the last target is not repeated as if it were now. */
static void test_time_lost(void) {
    start(AT(0, 8, 0));
    CHECK_EQ(set(3, USUAL, 2), SCHEDULE_OK);
    seconds(3);
    const unsigned w = writes;
    no_time          = true;
    cloud_zone_write(5, 3, 0);
    seconds(700);
    CHECK_EQ(writes, w);
    no_time = false;
    utc     = AT(0, 9, 10);
    seconds(3);
    CHECK(writes == w + 1u && is(3, 160));
}

static void test_clock_back(void) {
    start(AT(0, 8, 59) + 50u);
    CHECK_EQ(set(3, USUAL, 2), SCHEDULE_OK);
    seconds(10);
    CHECK(is(3, 160));
    const unsigned w = writes;
    wheel(2200);
    /* A second back over the start of the block, and on again. */
    utc -= 3u;
    seconds(6);
    CHECK(writes == w && prog(3).manual && is(3, 160));
    /* A clock that was wrong by days is taken as it is. */
    utc = AT(0, 6, 40) - 7u * 86400u;
    seconds(5);
    CHECK(is(3, 210));
}

static void test_resume(void) {
    start(AT(0, 8, 0));
    CHECK_EQ(set(3, USUAL, 2), SCHEDULE_OK);
    seconds(3);
    wheel(1500);
    second();
    CHECK_EQ(schedule_resume(3, now_ms), SCHEDULE_OK);
    CHECK(!prog(3).manual && is(3, 210) && bridge_zone_get(3)->target_c100 == 2100);
    second();
    CHECK(bridge_zone_get(3)->follows);
    /* While the time is not known: back to the scheduled target it had. */
    boot();
    no_time = true;
    seconds(3);
    wheel(1500);
    CHECK_EQ(schedule_resume(3, now_ms), SCHEDULE_OK);
    CHECK(!prog(3).manual && is(3, 210));
}

/* A zone tado had set to away: home again, on its week. */
static void test_away(void) {
    start(AT(0, 8, 0));
    struct msg m = {0};
    tlv(&m, 0x6160, 2, 1);
    tlv(&m, 0x6180, 0, 1);
    tlv(&m, 0x6020, 1, 1);
    tlv(&m, 0x61E0, 0, 1);
    tlv(&m, 0x6240, 0, 1);
    tlv(&m, 0x62E0, 0, 1);
    request(&m, 0x03, "z/s", "id=3", NULL, 0);
    down(5, &m);
    CHECK_EQ(set(3, USUAL, 2), SCHEDULE_OK);
    seconds(3);
    CHECK(is(3, 210) && bridge_zone_get(3)->heat);
}

static void test_hot_water_schedule(void) {
    static const struct day W[] = {{0x7F, 3, {{0, 0}, {360, 550}, {480, 0}}}};
    start(AT(0, 5, 0));
    CHECK_EQ(set(0, W, 1), SCHEDULE_NO_ZONE);
    struct msg m = {0};
    tlv(&m, 0x6160, 1, 1);
    tlv(&m, 0x6180, 0, 1);
    tlv(&m, 0x6020, 2, 1);
    tlv(&m, 0x61E0, 1, 1);
    tlv(&m, 0x6200, 5500, 2);
    tlv(&m, 0x6240, 0, 1);
    tlv(&m, 0x62E0, 0, 1);
    request(&m, 0x03, "z/s", "id=7", NULL, 0);
    down(2, &m);
    CHECK_EQ(set(0, USUAL, 2), SCHEDULE_INVALID); /* a zone's temperatures */
    CHECK_EQ(set(0, W, 1), SCHEDULE_OK);
    seconds(3);
    CHECK(!bridge_hot_water_get()->on);
    skip_to(AT(0, 6, 0));
    CHECK(bridge_hot_water_get()->on && is(0, 550));
    skip_to(AT(0, 8, 0));
    CHECK(!bridge_hot_water_get()->on);
}

/* What the hot water's device holds, as its answer to the bridge's read: a manual "on" or none. */
static void hot_answers(bool manual) {
    struct coap_msg p;
    struct msg      m = {0};
    uint8_t         a[16];
    addr(a, 2);
    CHECK(coap_parse(sent.b, sent.len, &p) && p.code == 0x01u);
    tlv(&m, 0x6160, 1, 1);
    tlv(&m, 0x6180, 0, 1);
    tlv(&m, 0x6020, 2, 1);
    tlv(&m, 0x61E0, 0, 1);
    tlv(&m, 0x6240, manual ? 2 : 0, 1);
    if (manual) {
        tlv(&m, 0x6260, 1, 1);
    }
    tlv(&m, 0x62E0, 0, 1);
    answer(&m, p.token, p.tkl);
    CHECK(exchange_reply_receive(a, m.b, m.len, now_ms / 1000u));
}

/* A boiler that takes less than 65 C: no new schedule above that, and an old one is run at it. */
static void test_hot_water_limit(void) {
    static const struct day W[] = {{0x7F, 2, {{0, 0}, {360, 650}}}};
    static const struct day L[] = {{0x7F, 2, {{0, 0}, {360, 600}}}};
    start(AT(0, 5, 0));
    cloud_hot_water_write(2, 7);
    CHECK_EQ(set(0, W, 1), SCHEDULE_OK);
    seconds(3);
    zone_hot_water_max_set(6000);
    CHECK_EQ(set(0, W, 1), SCHEDULE_INVALID);
    CHECK(holds(0, W, 1));
    boot(); /* and it is still read */
    seconds(3);
    CHECK(holds(0, W, 1));
    skip_to(AT(0, 6, 0));
    seconds(2);
    CHECK(is(0, 600) && bridge_hot_water_get()->target_c100 == 6000);
    const unsigned w = writes;
    seconds(1000);
    CHECK_EQ(writes, w);
    /* A lower limit in the middle of a block counts at once. */
    zone_hot_water_max_set(5000);
    seconds(2);
    CHECK(is(0, 500) && writes == w + 1u);
    zone_hot_water_max_set(6000);
    /* Midnight changes nothing, so a manual change stays, also with a limit. */
    static const struct day ALL[] = {{0x7F, 1, {{0, 650}}}};
    zone_hot_water_max_set(BRIDGE_HOT_WATER_C100_MAX);
    CHECK_EQ(set(0, ALL, 1), SCHEDULE_OK);
    seconds(3);
    zone_hot_water_max_set(6000);
    skip_to(AT(0, 23, 50));
    CHECK(is(0, 600));
    struct msg m = {0}; /* at the device */
    tlv(&m, 0x6280, 5500, 2);
    tlv(&m, 0x6240, 2, 1);
    tlv(&m, 0x6260, 1, 1);
    request(&m, 0x03, "h/1/z/7/overlay", NULL, NULL, 0);
    up(2, &m, now_ms / 1000u);
    CHECK(prog(0).manual);
    seconds(2);
    skip_to(AT(1, 0, 0));
    seconds(3);
    CHECK(prog(0).manual);
    CHECK_EQ(set(0, L, 1), SCHEDULE_OK);
    /* A zone's has nothing to do with it. */
    zone_hot_water_max_set(3000);
    CHECK_EQ(set(3, USUAL, 2), SCHEDULE_BUSY);
    seconds(3);
    CHECK_EQ(set(3, USUAL, 2), SCHEDULE_OK);
}

/* The loop with the sending again and the reads, until a read goes out. */
static bool until_read(unsigned n) {
    while (n-- > 0) {
        const unsigned  k = sent.n;
        struct coap_msg p;
        second();
        exchange_poll(now_ms / 1000u, true);
        if (sent.n != k && coap_parse(sent.b, sent.len, &p) && p.code == 0x01u) {
            return true;
        }
    }
    return false;
}

/* The hot water is off by hand, then a boost whose end gets lost, and meanwhile a block begins
 * that has it on. */
static void test_due(void) {
    static const struct day W[] = {{0x7F, 3, {{0, 0}, {360, 550}, {480, 0}}}};
    for (int lost = 0; lost < 2; lost++) {
        start(AT(0, 5, 50));
        struct msg m = {0};
        tlv(&m, 0x6160, 1, 1);
        tlv(&m, 0x6180, 0, 1);
        tlv(&m, 0x6020, 2, 1);
        tlv(&m, 0x61E0, 0, 1);
        tlv(&m, 0x6240, 0, 1);
        tlv(&m, 0x62E0, 0, 1);
        request(&m, 0x03, "z/s", "id=7", NULL, 0);
        down(2, &m);
        CHECK_EQ(set(0, W, 1), SCHEDULE_OK);
        seconds(3);
        for (int on = 0; on < 2; on++) {
            CHECK(exchange_command_send(0, BRIDGE_COMMAND_HOT_WATER, on, false, now_ms / 1000u));
            confirm(2);
        }
        skip_to(AT(0, 5, 59));
        CHECK(exchange_command_send(0, BRIDGE_COMMAND_HOT_WATER, 0, false, now_ms / 1000u));
        CHECK(!schedule_is_due(0));
        /* The block begins while "off" is being sent, and waits for that. */
        const unsigned w = writes;
        skip_to(AT(0, 6, 0));
        second();
        CHECK(schedule_is_due(0) && prog(0).manual && writes == w);
        /* "Off" is given up. No read is answered for hours: the block still waits. */
        for (unsigned i = 0; i < 5u; i++) {
            CHECK(until_read(3700));
            CHECK(exchange_command_state_get(0) == BRIDGE_COMMAND_GIVEN_UP);
            CHECK(schedule_is_due(0) && writes == w);
            if (i == 3) {
                utc = AT(0, 6, 30); /* the same block */
            }
        }
        /* It is heard again, still on by hand from the boost: the block goes out. */
        silent = lost != 0;
        hot_answers(true);
        CHECK(schedule_is_due(0));
        second();
        CHECK(writes == w + 1u && !prog(0).manual && is(0, 550) && bridge_hot_water_get()->on);
        if (lost != 0) {
            /* That got lost as well: it is due until the device has it. */
            CHECK(schedule_is_due(0) && until_read(300));
            CHECK(exchange_command_state_get(0) == BRIDGE_COMMAND_GIVEN_UP && schedule_is_due(0));
            silent = false;
            hot_answers(true);
            CHECK(schedule_is_due(0) && prog(0).manual);
            seconds(SCHEDULE_AGAIN_S);
            CHECK(writes == w + 2u && is(0, 550) && bridge_hot_water_get()->on);
        }
        CHECK(!schedule_is_due(0) && !prog(0).manual && prog(0).settled);
    }

    /* A newer manual change drops the block: at once, by a command or at the device. */
    for (int device = 0; device < 2; device++) {
        start(AT(0, 8, 59));
        CHECK_EQ(set(3, USUAL, 2), SCHEDULE_OK);
        seconds(3);
        CHECK(exchange_command_send(3, BRIDGE_COMMAND_TARGET, 2300, false, now_ms / 1000u));
        skip_to(AT(0, 9, 0));
        second();
        CHECK(schedule_is_due(3));
        if (device != 0) {
            wheel(1900);
        } else {
            CHECK(exchange_command_send(3, BRIDGE_COMMAND_TARGET, 2400, false, now_ms / 1000u));
            confirm(5);
        }
        CHECK(!schedule_is_due(3));
        seconds(3);
        CHECK(prog(3).manual && !schedule_is_due(3));
    }

    /* Until changed: never, also if that is chosen while a block waits. */
    start(AT(0, 8, 59));
    CHECK_EQ(set(3, USUAL, 2), SCHEDULE_OK);
    seconds(3);
    CHECK(exchange_command_send(3, BRIDGE_COMMAND_TARGET, 2300, false, now_ms / 1000u));
    skip_to(AT(0, 9, 0));
    second();
    CHECK(schedule_is_due(3));
    CHECK_EQ(schedule_ends_set(3, BRIDGE_ENDS_NEVER), SCHEDULE_OK);
    CHECK(!schedule_is_due(3));
    confirm(5);
    skip_to(AT(0, 17, 0));
    CHECK(!schedule_is_due(3) && prog(3).manual);
    CHECK(!schedule_is_due(4)); /* no such zone */
}

static void test_invalid(void) {
    start(MONDAY);
    static const struct day bad[][2] = {
        {{0x3F, 1, {{0, 200}}}, {0}},                     /* no Sunday */
        {{0x7F, 1, {{0, 200}}}, {0x01, 1, {{0, 200}}}},   /* Monday twice */
        {{0x7F, 1, {{1, 200}}}, {0}},                     /* not from midnight */
        {{0x7F, 2, {{0, 200}, {0, 210}}}, {0}},           /* the same minute */
        {{0x7F, 3, {{0, 200}, {60, 210}, {30, 0}}}, {0}}, /* out of order */
        {{0x7F, 2, {{0, 200}, {1440, 210}}}, {0}},        /* past the day */
        {{0x7F, 1, {{0, 49}}}, {0}},
        {{0x7F, 1, {{0, 251}}}, {0}},
        {{0xFF, 1, {{0, 200}}}, {0}},
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        CHECK_EQ(set(3, bad[i], bad[i][1].n ? 2 : 1), SCHEDULE_INVALID);
    }
    uint8_t w[600];
    size_t  n = pack(w, USUAL, 2);
    for (size_t k = 0; k < n; k++) {
        CHECK_EQ(schedule_set(3, w, k), SCHEDULE_INVALID); /* cut short */
    }
    memset(w + n, 0, sizeof w - n);
    CHECK_EQ(schedule_set(3, w, n + 1u), SCHEDULE_INVALID);
    seconds(3);
    CHECK_EQ(fl.erases, 0);
    /* The largest there is. */
    struct day big[7];
    for (unsigned d = 0; d < 7u; d++) {
        big[d] = (struct day){.days = (uint8_t)(1u << d), .n = BRIDGE_SCHEDULE_BLOCKS_MAX};
        for (unsigned i = 0; i < BRIDGE_SCHEDULE_BLOCKS_MAX; i++) {
            big[d].b[i].minute = (uint16_t)(i * 120u);
            big[d].b[i].c10    = (uint16_t)(50u + d * 12u + i);
        }
    }
    CHECK_EQ(pack(w, big, 7), BRIDGE_SCHEDULE_MAX);
    CHECK_EQ(set(3, big, 7), SCHEDULE_OK);
    CHECK(holds(3, big, 7));
}

static void test_store(void) {
    start(AT(0, 8, 0));
    uint8_t w[BRIDGE_SCHEDULE_MAX];
    size_t  n;
    /* One job at a time: the caller asks again. */
    CHECK_EQ(set(3, USUAL, 2), SCHEDULE_OK);
    CHECK_EQ(set(3, USUAL, 2), SCHEDULE_BUSY);
    CHECK_EQ(schedule_get(3, w, &n), SCHEDULE_BUSY);
    seconds(3);
    CHECK_EQ(fl.erases, 1);
    /* The same week again: the flash is left alone. */
    CHECK_EQ(set(3, USUAL, 2), SCHEDULE_OK);
    seconds(3);
    CHECK_EQ(fl.erases, 1);
    CHECK_EQ(schedule_ends_set(3, BRIDGE_ENDS_NEXT), SCHEDULE_OK);
    seconds(3);
    CHECK_EQ(fl.erases, 1);
    /* Cleared, and gone after a restart; the target stays. */
    CHECK_EQ(schedule_clear(3), SCHEDULE_OK);
    CHECK_EQ(schedule_get(3, w, &n), SCHEDULE_NO_SCHEDULE);
    seconds(3);
    CHECK(fl.erases == 2u && schedule_counts().schedules == 0
          && !bridge_zone_get(3)->follows);
    boot();
    seconds(3);
    CHECK_EQ(schedule_get(3, w, &n), SCHEDULE_NO_SCHEDULE);
    CHECK(is(3, 210));
    /* Cleared and set again before its record went: the new one, alone. */
    static const struct day D[] = {{0x7F, 1, {{0, 175}}}};
    CHECK_EQ(set(3, USUAL, 2), SCHEDULE_OK);
    seconds(3);
    CHECK_EQ(schedule_clear(3), SCHEDULE_OK);
    CHECK_EQ(set(3, D, 1), SCHEDULE_OK);
    seconds(3);
    CHECK(holds(3, D, 1) && schedule_counts().schedules == 1u);
    boot();
    seconds(3);
    CHECK(holds(3, D, 1) && schedule_counts().schedules == 1u);

    /* A flash that fails: the week before stays, and is said not to be the
     * new one. */
    fl.broken = true;
    CHECK_EQ(set(3, USUAL, 2), SCHEDULE_OK);
    seconds(3);
    CHECK_EQ(schedule_get(3, w, &n), SCHEDULE_NOT_KEPT);
    CHECK(schedule_counts().failed != 0);
    const unsigned r = fl.reads;
    skip_to(AT(0, 12, 0));
    seconds(300);
    CHECK(fl.reads - r < 100u); /* not again and again */
    fl.broken = false;
    seconds(70);
    CHECK(holds(3, D, 1) && is(3, 175));
    /* A flash that did not answer at the start: no week is taken. */
    schedule_store_boot(false);
    schedule_boot();
    second();
    CHECK_EQ(set(3, USUAL, 2), SCHEDULE_OK);
    seconds(3);
    CHECK_EQ(schedule_get(3, w, &n), SCHEDULE_NO_SCHEDULE);
}

/* The power goes at each step of a write: after the restart the week is
 * the one before or the new one, whole. */
static void test_power(void) {
    static const struct day D[]    = {{0x7F, 1, {{0, 175}}}};
    unsigned                before = 0, after = 0;
    for (int cut = 1; cut < 12; cut++) {
        start(AT(0, 8, 0));
        CHECK_EQ(set(3, D, 1), SCHEDULE_OK);
        seconds(3);
        fl.left = cut;
        CHECK_EQ(set(3, USUAL, 2), SCHEDULE_OK);
        (void)schedule_store_run();
        fl.left = -1;
        boot();
        seconds(3);
        const bool old = holds(3, D, 1), new = holds(3, USUAL, 2);
        CHECK(old != new);
        before += old;
        after += new;
        /* And it can be written again. */
        CHECK_EQ(set(3, USUAL, 2), SCHEDULE_OK);
        seconds(3);
        boot();
        seconds(3);
        CHECK(holds(3, USUAL, 2));
    }
    CHECK(before != 0 && after != 0);
}

/* A factory reset, cut at each step: the zone has its last week or none,
 * never the one before it, and a second reset finishes. */
static void test_factory_reset(void) {
    static const struct day D[] = {{0x7F, 1, {{0, 175}}}};
    for (unsigned flip = 0; flip < 2u; flip++) {
        for (int cut = 1; cut < 5; cut++) {
            start(AT(0, 8, 0));
            for (unsigned i = 0; i < 2u + flip; i++) { /* the last in either sector */
                CHECK_EQ(set(3, (i ^ flip) & 1u ? USUAL : D, (i ^ flip) & 1u ? 2 : 1),
                         SCHEDULE_OK);
                seconds(3);
            }
            CHECK(holds(3, USUAL, 2) || holds(3, D, 1));
            const bool usual  = holds(3, USUAL, 2);
            fl.b[33][4095]    = 0; /* what another firmware left */
            fl.left           = cut;
            const unsigned e  = fl.erases;
            const bool     ok = schedule_store_erase();
            CHECK_EQ(ok, cut == 4);
            CHECK(!ok || fl.erases == e + 3u); /* the blank ones are left */
            fl.left = -1;
            boot();
            seconds(3);
            const unsigned weeks = schedule_counts().schedules;
            CHECK_EQ(weeks, cut == 1);
            if (weeks) {
                CHECK(usual ? holds(3, USUAL, 2) : holds(3, D, 1));
            }
            CHECK(schedule_store_erase());
            for (unsigned s = 0; s < SECTORS; s++) {
                for (unsigned i = 0; i < 4096u; i += 1u) {
                    if (fl.b[s][i] != 0xFFu) {
                        CHECK(false);
                        break;
                    }
                }
            }
        }
    }
    start(AT(0, 8, 0));
    fl.b[2][0] = 0;
    fl.broken  = true;
    CHECK(!schedule_store_erase());
    fl.broken = false;
    schedule_store_boot(false);
    CHECK(!schedule_store_erase() && fl.b[2][0] == 0);
}

/* Every zone at once, all their blocks at the same minute. */
static void test_all_zones(void) {
    start(AT(0, 8, 0));
    for (uint8_t z = 1; z <= BRIDGE_ZONES_MAX; z++) {
        (void)zone_add(z, "Zone");
        cloud_zone_write((uint8_t)(20u + z), z, 0);
        CHECK_EQ(set(z, USUAL, 2), SCHEDULE_OK);
        seconds(2);
    }
    CHECK_EQ(schedule_counts().schedules, BRIDGE_ZONES_MAX);
    skip_to(AT(0, 9, 0));
    seconds(20);
    for (uint8_t z = 1; z <= BRIDGE_ZONES_MAX; z++) {
        CHECK(is(z, 160) && holds(z, USUAL, 2));
    }
    boot();
    seconds(20);
    CHECK_EQ(schedule_counts().schedules, BRIDGE_ZONES_MAX);
    skip_to(AT(0, 17, 0));
    seconds(20);
    for (uint8_t z = 1; z <= BRIDGE_ZONES_MAX; z++) {
        CHECK(is(z, 205));
    }
}

#ifndef SCHEDULE_TEST_PART /* tests/host/test_configure.c */
int main(void) {
    test_tz();
    test_each_minute();
    test_message();
    test_clock_change();
    test_manual();
    test_restart();
    test_rule_unread();
    test_not_yet();
    test_owner_silent();
    test_owner_disagrees();
    test_command_waits();
    test_time_lost();
    test_clock_back();
    test_resume();
    test_away();
    test_hot_water_schedule();
    test_due();
    test_hot_water_limit();
    test_invalid();
    test_store();
    test_power();
    test_factory_reset();
    test_all_zones();
    return TEST_REPORT("test_schedule");
}
#endif
