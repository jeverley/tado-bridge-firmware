/* Host test for when a manual change ends (bridge/coordinator/manual.c), over the real commands,
 * schedules and messages. The device at the other end is a small model of one: it takes what it is
 * sent, answers when it is asked, has a dial, and can be out of reach. */
#define COMMAND_IS_REAL
#define SCHEDULE_TEST_PART
#include "test_schedule.c"

uint32_t bridge_ms_get(void) {
    return now_ms;
}
void bridge_log(const char *fmt, ...) {
    (void)fmt;
}

/* --- The device --------------------------------------------------------------------- */
static struct {
    uint8_t  slot, number, kind;
    bool     away; /* out of reach */
    bool     mute; /* it hears, and what it says gets lost */
    bool     power, manual, on, timed;
    int16_t  program, c100, max;
    unsigned took, seen; /* messages */
} dev;

static uint32_t tag(const struct coap_msg *m, uint16_t want, uint32_t none) {
    for (size_t at = 0; at + 3u <= m->payload_len;) {
        const uint8_t *p = m->payload + at;
        uint32_t       v = 0;
        for (size_t i = 0; i < p[2]; i++) {
            v = v << 8 | p[3u + i];
        }
        if ((p[0] << 8 | p[1]) == want) {
            return v;
        }
        at += 3u + p[2];
    }
    return none;
}

static void device_reads(void) {
    struct coap_msg p;
    uint8_t         a[16];
    if (sent.n == dev.seen) {
        return;
    }
    dev.seen = sent.n;
    CHECK(coap_parse(sent.b, sent.len, &p));
    if (dev.away || sent.iid[7] != dev.slot) {
        return;
    }
    addr(a, dev.slot);
    if (p.code == 0x01u && dev.mute) {
        return;
    }
    if (p.code == 0x01u) {
        struct msg m = {0};
        tlv(&m, 0x6160, 1, 1);
        tlv(&m, 0x6180, 0, 1);
        tlv(&m, 0x6020, dev.kind, 1);
        tlv(&m, 0x61E0, dev.power, 1);
        if (dev.power) {
            tlv(&m, 0x6200, (uint32_t)dev.program, 2);
        }
        tlv(&m, 0x6240, !dev.manual ? 0 : dev.timed ? 3 : 2, 1);
        if (dev.manual) {
            tlv(&m, 0x6260, dev.on, 1);
        }
        if (dev.manual && dev.on && dev.c100 != 0) {
            tlv(&m, 0x6280, (uint32_t)dev.c100, 2);
        }
        tlv(&m, 0x62E0, 0, 1);
        answer(&m, p.token, p.tkl);
        CHECK(exchange_reply_receive(a, m.b, m.len, now_ms / 1000u));
        return;
    }
    dev.took++;
    dev.power   = tag(&p, 0x61E0, dev.power) != 0;
    dev.program = (int16_t)tag(&p, 0x6200, (uint32_t)dev.program);
    dev.timed   = tag(&p, 0x6240, 0) == 3u;
    dev.manual  = tag(&p, 0x6240, dev.manual) != 0;
    if (dev.manual) {
        dev.on   = tag(&p, 0x6260, 1) != 0;
        dev.c100 = dev.on ? (int16_t)tag(&p, 0x6280, 0) : 0;
    }
    if (dev.mute) {
        return;
    }
    const uint8_t ack[4] = {0x60, 0x44, (uint8_t)(p.mid >> 8), (uint8_t)p.mid};
    CHECK(exchange_reply_receive(a, ack, sizeof ack, now_ms / 1000u));
}

static void device_tells(void) {
    struct msg m = {0};
    char       path[24];
    snprintf(path, sizeof path, "h/1/z/%u/overlay", (unsigned)dev.number);
    if (dev.manual) {
        tlv(&m, 0x6240, dev.timed ? 3 : 2, 1);
        tlv(&m, 0x6260, dev.on, 1);
        if (dev.on && dev.c100 != 0) {
            tlv(&m, 0x6280, (uint32_t)dev.c100, 2);
        }
    }
    request(&m, dev.manual ? 0x03 : 0x04, path, NULL, NULL, 0);
    up(dev.slot, &m, now_ms / 1000u);
}

/* At its dial: 0 for off. */
static void dial(int16_t c100) {
    dev.manual = true;
    dev.timed  = false;
    dev.on     = c100 != 0;
    dev.c100   = c100;
    if (!dev.away) {
        device_tells();
    }
}

/* --- The bridge ----------------------------------------------------------------------- */
static uint32_t ahead; /* of the next second */
static void     pass(void) {
    now_ms += 1000u - ahead;
    ahead    = 0;
    uptime_s = now_ms / 1000u;
    utc++;
    for (unsigned i = 0; i < (i == 0 || schedule_store_is_busy() ? 4u : 1u); i++) {
        schedule_poll(now_ms, no_time ? NULL : &utc);
        manual_poll(now_ms, no_time ? NULL : &utc);
        device_reads();
        (void)schedule_store_run();
    }
    exchange_poll(now_ms / 1000u, true);
    zone_hot_water_max_set(dev.max); /* what it says of its boiler is not sent here */
    device_reads();
}
static void run(uint32_t n) {
    while (n-- > 0) {
        pass();
    }
}
static void until(uint32_t t) {
    while (utc < t) {
        pass();
    }
}

/* A tenth of a second. */
static void moment(void) {
    if (ahead < 900u) {
        now_ms += 100u;
        ahead += 100u;
    }
    manual_poll(now_ms, no_time ? NULL : &utc);
    device_reads();
}
static bool cmd_at_once(uint8_t zone, enum bridge_command what, int32_t v, uint32_t ends) {
    uptime_s      = now_ms / 1000u;
    const bool ok = bridge_command_ends_send(zone, what, v, ends);
    device_reads();
    return ok;
}
static bool cmd(uint8_t zone, enum bridge_command what, int32_t v, uint32_t ends) {
    const bool ok = cmd_at_once(zone, what, v, ends);
    for (unsigned i = 0; ok && i < 4u; i++) {
        moment();
    }
    return ok;
}
#define HEAT(c100, ends) cmd(3, BRIDGE_COMMAND_TARGET, c100, ends)
#define OFF(ends)        cmd(3, BRIDGE_COMMAND_MODE, 0, ends)

static struct bridge_manual man(uint8_t zone) {
    struct bridge_manual m;
    CHECK(bridge_manual_get(zone, &m));
    return m;
}
static bool no_change(uint8_t zone) {
    struct bridge_manual m;
    return !bridge_manual_get(zone, &m);
}
/* About so much, as a restart takes a second or two. */
static bool is_left(uint32_t s) {
    const uint32_t left = man(3).left_s;
    return left + 3u >= s && left <= s + 3u;
}
/* The device is on this by hand: 0 for off. */
static bool by_hand(int16_t c100) {
    return dev.manual && dev.on == (c100 != 0) && dev.c100 == c100;
}

/* The power goes and comes back. */
static void restart(void) {
    exchange_reset();
    boot();
}

/* A home on a Monday at 08:00: zone 3 at slot 5, with the USUAL schedule or none. */
static void home(bool schedule) {
    start(AT(0, 8, 0));
    memset(&dev, 0, sizeof dev);
    dev.slot    = 5;
    dev.number  = 3;
    dev.kind    = 1;
    dev.power   = true;
    dev.program = 2000;
    if (schedule) {
        CHECK_EQ(set(3, USUAL, 2), SCHEDULE_OK);
        run(5);
        CHECK(dev.program == 2100 && !dev.manual);
    } else {
        run(5);
    }
    CHECK(no_change(3));
}

/* Hot water at slot 2, off by its schedule until 17:00, or with none on. */
static void water(bool schedule, int16_t max) {
    static const struct day W[] = {{0x7F, 3, {{0, 0}, {1020, 550}, {1080, 0}}}};
    home(false);
    cloud_hot_water_write(2, 7);
    dev.slot    = 2;
    dev.number  = 7;
    dev.kind    = 2;
    dev.program = 5500;
    dev.max     = max;
    zone_hot_water_max_set(max);
    if (schedule) {
        CHECK_EQ(set(0, W, 1), SCHEDULE_OK);
    }
    run(5);
    CHECK(no_change(0) && dev.power == !schedule);
}
#define WATER(on, ends) cmd(0, BRIDGE_COMMAND_HOT_WATER, on, ends)

/* In the flash, also what is over. */
static size_t noted(void) {
    const unsigned i = kvs_find(BRIDGE_KVS_DOMAIN_FRAMEWORK, MANUAL_KEY);
    return i < KVS_MAX ? kvs.e[i].len / MANUAL_ENTRY : 0;
}
/* In the flash, but for those that are over by what it says itself: with their time or a mark. */
static size_t kept(void) {
    const unsigned i = kvs_find(BRIDGE_KVS_DOMAIN_FRAMEWORK, MANUAL_KEY);
    size_t         n = 0;
    for (size_t at = 1; i < KVS_MAX && at < kvs.e[i].len; at += MANUAL_ENTRY) {
        const uint8_t *b = kvs.e[i].b + at + 10u;
        const uint32_t until =
            b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
        n += until == 0 || until > utc;
    }
    return n;
}

/* --- Tests ------------------------------------------------------------------------------ */
/* An hour is an hour: from 08:30, over the block at 09:00. */
static void test_duration(void) {
    home(true);
    until(AT(0, 8, 30));
    CHECK(HEAT(2300, 3600));
    CHECK(by_hand(2300) && man(3).ends == 3600 && man(3).left_s == 3600 && man(3).own);
    CHECK(man(3).then == BRIDGE_THEN_SCHEDULE && kept() == 1);
    run(1);
    CHECK(kept() == 1 && is_left(3599));
    until(AT(0, 9, 29) + 58u);
    CHECK(by_hand(2300) && dev.program == 1600 && man(3).left_s == 2);
    const unsigned took = dev.took;
    run(3);
    CHECK(!dev.manual && dev.program == 1600 && dev.took == took + 1u);
    run(1);
    CHECK(no_change(3) && kept() == 0 && bridge_zone_get(3)->follows);
    /* The next one does not wait for the last. */
    CHECK(HEAT(2300, 60));
    run(62);
    CHECK(!dev.manual && no_change(3));
    CHECK(HEAT(2300, 60));
    run(62);
    CHECK(!dev.manual && no_change(3));
}

/* Its own end counts before the zone's default, each of the three over each. */
static void test_own_and_default(void) {
    static const uint32_t ENDS[] = {BRIDGE_ENDS_NEXT, BRIDGE_ENDS_NEVER, 7200, BRIDGE_ENDS_DEFAULT};
    for (unsigned d = 0; d < 3u; d++) {
        for (unsigned o = 0; o < 4u; o++) {
            home(true);
            CHECK_EQ(schedule_ends_set(3, ENDS[d]), SCHEDULE_OK);
            run(3);
            const uint32_t is = ENDS[o] == BRIDGE_ENDS_DEFAULT ? ENDS[d] : ENDS[o];
            CHECK(HEAT(2300, ENDS[o]));
            CHECK(man(3).ends == is && man(3).own == (ENDS[o] != BRIDGE_ENDS_DEFAULT));
            until(AT(0, 9, 1));
            CHECK(dev.manual == (is != BRIDGE_ENDS_NEXT));
            until(AT(0, 9, 59));
            CHECK(dev.manual == (is != BRIDGE_ENDS_NEXT));
            until(AT(0, 10, 1));
            CHECK(dev.manual == (is == BRIDGE_ENDS_NEVER));
            until(AT(1, 12, 0));
            CHECK(dev.manual == (is == BRIDGE_ENDS_NEVER) && dev.program == 1600);
        }
    }
    /* A dial has the default, and each turn begins the time anew. */
    home(true);
    CHECK_EQ(schedule_ends_set(3, 3600), SCHEDULE_OK);
    dial(2200);
    run(1800);
    CHECK(man(3).ends == 3600 && !man(3).own);
    dial(2300);
    run(3590);
    CHECK(by_hand(2300));
    run(20);
    CHECK(!dev.manual);
    /* Off as well. */
    dial(0);
    run(3610);
    CHECK(!dev.manual);
    /* The default changes while one stands: that counts for it, from then on. */
    dial(2200);
    run(1800);
    CHECK_EQ(schedule_ends_set(3, BRIDGE_ENDS_NEVER), SCHEDULE_OK);
    run(7200);
    CHECK(by_hand(2200) && man(3).ends == BRIDGE_ENDS_NEVER);
    CHECK_EQ(schedule_ends_set(3, 600), SCHEDULE_OK);
    run(590);
    CHECK(dev.manual);
    run(20);
    CHECK(!dev.manual);
    /* ... and not for one with its own. */
    CHECK(HEAT(2300, BRIDGE_ENDS_NEVER));
    CHECK_EQ(schedule_ends_set(3, BRIDGE_ENDS_NEXT), SCHEDULE_OK);
    until(AT(1, 12, 0));
    CHECK(by_hand(2300));
    CHECK_EQ(schedule_ends_set(3, 90), SCHEDULE_INVALID);
    CHECK_EQ(schedule_ends_set(3, BRIDGE_ENDS_MAX_S + 60u), SCHEDULE_INVALID);
}

/* The latest change wins. */
static void test_latest(void) {
    home(true);
    CHECK(HEAT(2300, 3600));
    run(60);
    dial(1900);
    run(60);
    CHECK(by_hand(1900) && man(3).ends == BRIDGE_ENDS_NEXT);
    until(AT(0, 9, 1));
    CHECK(!dev.manual);
    /* An app that names no end. */
    CHECK(HEAT(2300, 3600));
    CHECK(cmd(3, BRIDGE_COMMAND_TARGET, 2300, BRIDGE_ENDS_DEFAULT));
    CHECK(man(3).ends == BRIDGE_ENDS_NEXT);
    run(7200);
    CHECK(by_hand(2300));
    /* The time begins anew. */
    CHECK(HEAT(2300, 600));
    run(500);
    CHECK(HEAT(2300, 600));
    run(500);
    CHECK(dev.manual);
    run(110);
    CHECK(!dev.manual);
    /* The schedule, asked for in the middle, also at the device. */
    CHECK(HEAT(2300, 3600) && cmd(3, BRIDGE_COMMAND_RESUME, 0, BRIDGE_ENDS_DEFAULT));
    run(2);
    CHECK(!dev.manual && no_change(3) && kept() == 0);
    CHECK(HEAT(2300, 3600));
    run(5);
    dev.manual = false;
    device_tells();
    run(2);
    CHECK(no_change(3) && kept() == 0);
    CHECK(!bridge_manual_end(3));
}

/* What was off by hand is off again. */
static void test_off_before(void) {
    home(true);
    CHECK_EQ(schedule_ends_set(3, BRIDGE_ENDS_NEVER), SCHEDULE_OK);
    dial(0);
    run(5);
    for (unsigned i = 0; i < 2u; i++) { /* one after the other, and one over the other */
        CHECK(HEAT(2300, 3600));
        CHECK(man(3).then == BRIDGE_THEN_OFF);
        run(1800);
        CHECK(HEAT(2200, 3600));
        run(3590);
        CHECK(by_hand(2200));
        run(20);
        CHECK(by_hand(0) && man(3).ends == BRIDGE_ENDS_NEVER && !man(3).own && kept() == 0);
    }
    until(AT(2, 12, 0));
    CHECK(by_hand(0));
    /* Off by its own end is that again, over any default. */
    CHECK_EQ(schedule_ends_set(3, BRIDGE_ENDS_NEXT), SCHEDULE_OK);
    CHECK(OFF(BRIDGE_ENDS_NEVER) && HEAT(2300, 60));
    run(65);
    CHECK(by_hand(0) && man(3).own && man(3).ends == BRIDGE_ENDS_NEVER && kept() == 1);
    until(AT(3, 12, 0));
    CHECK(by_hand(0));

    /* Until the next block: off again before that, and the schedule after it. */
    for (unsigned late = 0; late < 2u; late++) {
        home(true);
        dial(0);
        until(AT(0, 8, 30));
        CHECK(HEAT(2300, late ? 3600 : 600));
        run(late ? 3610 : 610);
        CHECK(late ? !dev.manual : by_hand(0));
        until(AT(0, 9, 31));
        CHECK(!dev.manual && dev.program == 1600);
    }
    /* That "off" is on its way as the block begins, and arrives after it: the block wins. */
    for (unsigned late = 0; late < 200u; late += 20u) {
        home(true);
        dial(0);
        until(AT(0, 8, 47) + 40u);
        CHECK(HEAT(2300, 600));
        run(5);
        dev.away = true;
        run(735);
        CHECK(man(3).is_over);
        run(5u + late);
        dev.away = false;
        run(3600);
        CHECK(!dev.manual && dev.program == 1600 && no_change(3));
    }
    /* On by hand before, it follows the schedule. */
    home(true);
    CHECK_EQ(schedule_ends_set(3, BRIDGE_ENDS_NEVER), SCHEDULE_OK);
    dial(2500);
    CHECK(HEAT(1800, 60));
    run(65);
    CHECK(!dev.manual);
}

/* With no schedule it is as before. */
static void test_no_schedule(void) {
    home(false);
    CHECK(!HEAT(2300, BRIDGE_ENDS_NEXT) && !dev.manual);
    dial(1750);
    run(3);
    CHECK(man(3).ends == BRIDGE_ENDS_NEVER && HEAT(2300, 60));
    CHECK(man(3).then == BRIDGE_THEN_ON && man(3).was_c100 == 1750);
    run(65);
    CHECK(by_hand(1750) && man(3).ends == BRIDGE_ENDS_NEVER && kept() == 0);
    CHECK(!bridge_manual_end(3));
    dial(0);
    run(3);
    CHECK(HEAT(2300, 3600));
    run(10);
    CHECK(bridge_manual_end(3));
    device_reads();
    run(2);
    CHECK(by_hand(0));
    /* It never was by hand. */
    home(false);
    CHECK(HEAT(2300, 60));
    run(65);
    CHECK(by_hand(2000));
    /* The schedule goes in the middle, or comes. */
    home(true);
    CHECK(HEAT(2300, 600));
    CHECK_EQ(schedule_clear(3), SCHEDULE_OK);
    run(610);
    CHECK(by_hand(2100));
    CHECK(HEAT(2300, 600));
    CHECK_EQ(set(3, USUAL, 2), SCHEDULE_OK);
    run(610);
    CHECK(!dev.manual);
}

static void test_water(void) {
    /* A relay. */
    water(true, 0);
    CHECK(WATER(1, 3600) && dev.on && dev.manual);
    CHECK(man(0).then == BRIDGE_THEN_SCHEDULE);
    run(3605);
    CHECK(!dev.manual && !dev.power && no_change(0));
    CHECK(WATER(0, BRIDGE_ENDS_NEVER) && WATER(1, 3600));
    CHECK(man(0).then == BRIDGE_THEN_OFF);
    run(3605);
    CHECK(by_hand(0));
    until(AT(0, 17, 30));
    CHECK(by_hand(0));
    /* With no schedule: on before, and its device is told that this has no duration now. */
    water(false, 0);
    CHECK(WATER(1, BRIDGE_ENDS_NEVER) && WATER(1, 60));
    unsigned took = dev.took;
    run(65);
    CHECK(dev.on && dev.manual && !dev.timed && dev.took == took + 1u
          && man(0).ends == BRIDGE_ENDS_NEVER);
    CHECK(WATER(0, BRIDGE_ENDS_NEVER) && WATER(1, 60));
    run(65);
    CHECK(by_hand(0));
    /* It had a schedule, which went: off, and not on for good. */
    water(true, 0);
    CHECK(WATER(1, 60));
    CHECK_EQ(schedule_clear(0), SCHEDULE_OK);
    run(65);
    CHECK(by_hand(0));
    /* OpenTherm: at the target from before, or the boiler's limit. */
    water(false, 6000);
    CHECK(cmd(0, BRIDGE_COMMAND_TARGET, 5000, BRIDGE_ENDS_NEVER));
    CHECK(cmd(0, BRIDGE_COMMAND_TARGET, 6000, 60));
    run(65);
    CHECK(by_hand(5000));
    CHECK(cmd(0, BRIDGE_COMMAND_TARGET, 6000, BRIDGE_ENDS_NEVER));
    CHECK(cmd(0, BRIDGE_COMMAND_TARGET, 5000, 60));
    run(5);
    CHECK(man(0).was_c100 == 6000);
    /* Off before, by its schedule or by hand: its target from then is the one for the next time,
     * whatever ended the duration. */
    for (unsigned way = 0; way < 8u; way++) {
        const bool plan = way % 2u != 0u;
        water(plan, 6000);
        CHECK(cmd(0, BRIDGE_COMMAND_TARGET, 4500, BRIDGE_ENDS_NEVER));
        run(5);
        CHECK(plan ? cmd(0, BRIDGE_COMMAND_RESUME, 0, BRIDGE_ENDS_DEFAULT)
                   : WATER(0, BRIDGE_ENDS_NEVER));
        run(5);
        CHECK(!bridge_hot_water_get()->on && bridge_hot_water_get()->target_c100 == 4500);
        CHECK(cmd(0, BRIDGE_COMMAND_TARGET, 6000, 600));
        CHECK(man(0).was_c100 == 4500 && man(0).was_manual == !plan);
        run(5);
        if (way >= 6u) {
            restart();
            cloud_hot_water_write(2, 7);
            device_tells();
            run(60);
            CHECK(man(0).was_c100 == 4500 && man(0).was_manual == !plan);
        }
        if (way / 2u == 1u) {
            CHECK(WATER(0, BRIDGE_ENDS_DEFAULT));
        } else if (way / 2u == 2u) {
            dial(0);
        }
        run(way / 2u % 3u == 0u ? 610 : 5);
        CHECK(!bridge_hot_water_get()->on && bridge_hot_water_get()->target_c100 == 4500);
    }
}

/* Out of reach when the time is over: it goes on until the device has it. */
static void test_away_device(void) {
    for (unsigned off = 0; off < 2u; off++) {
        home(true);
        CHECK_EQ(schedule_ends_set(3, BRIDGE_ENDS_NEVER), SCHEDULE_OK);
        if (off) {
            dial(0);
        }
        run(3);
        CHECK(HEAT(2300, 600));
        run(300);
        dev.away = true;
        run(3 * 3600);
        CHECK(by_hand(2300) && man(3).is_over && noted() == 1 && kept() == 0);
        dev.away = false;
        run(3600 + 1200);
        CHECK(off ? by_hand(0) : !dev.manual);
        CHECK(kept() == 0 && (off ? !man(3).is_over : no_change(3)));
        /* Somebody at the dial meanwhile has the last word. */
        CHECK(HEAT(2300, 600));
        run(300);
        dev.away = true;
        run(1200);
        dial(1900);
        dev.away = false;
        run(3600 + 1200);
        CHECK(by_hand(1900) && kept() == 0);
    }
    /* A target turns a zone on that is off, also as long as only the bridge knows. */
    home(false);
    dial(0);
    run(3);
    dev.away = true;
    CHECK(!bridge_zone_get(3)->heat && HEAT(2300, 600) && bridge_zone_get(3)->heat);
    /* The change itself never comes. */
    home(true);
    dev.away = true;
    CHECK(HEAT(2300, 3600));
    run(400);
    dev.away = false;
    run(3600);
    CHECK(!dev.manual && no_change(3) && kept() == 0);
    CHECK(OFF(BRIDGE_ENDS_NEVER));
    dev.away = true;
    CHECK(HEAT(2300, 7200));
    run(400);
    dev.away = false;
    run(3600);
    CHECK(by_hand(0) && man(3).ends == BRIDGE_ENDS_NEVER && man(3).own);

    /* Off, or the schedule, in the middle of a duration is its end, and is sent again as well. */
    for (unsigned off = 0; off < 2u; off++) {
        home(true);
        CHECK_EQ(schedule_ends_set(3, BRIDGE_ENDS_NEVER), SCHEDULE_OK);
        run(3);
        CHECK(HEAT(2300, 6 * 3600));
        run(5);
        dev.away = true;
        CHECK(off ? OFF(BRIDGE_ENDS_DEFAULT)
                  : cmd(3, BRIDGE_COMMAND_RESUME, 0, BRIDGE_ENDS_DEFAULT));
        run(1200);
        CHECK(by_hand(2300) && man(3).is_over);
        dev.away = false;
        run(3600 + 1200);
        CHECK(off ? by_hand(0) && man(3).ends == BRIDGE_ENDS_NEVER : !dev.manual);
    }
    /* A new schedule while the end waits. */
    home(true);
    CHECK_EQ(schedule_ends_set(3, BRIDGE_ENDS_NEVER), SCHEDULE_OK);
    CHECK(HEAT(2300, 60));
    dev.away = true;
    run(300);
    CHECK_EQ(set(3, USUAL, 2), SCHEDULE_OK);
    run(300);
    dev.away = false;
    run(3600 + 1200);
    CHECK(!dev.manual);
}

/* A second change in the middle of a duration never comes, so the device is on the first one. That
 * is over at the end of the second one, and somebody at the dial is still somebody. */
static void test_second_lost(void) {
    for (unsigned i = 0; i < 24u; i++) {
        const bool plan = i % 2u != 0u, turned = i / 2u % 2u != 0u, late = i / 4u % 2u != 0u;
        home(plan);
        CHECK(HEAT(2500, 3600));
        run(60);
        dev.away = true;
        CHECK(HEAT(2200, 7200));
        CHECK(i < 8u || HEAT(2300, 7200)); /* nor does a third */
        run(400);
        CHECK(by_hand(2500));
        if (!late) { /* the device is there again long before the end */
            dev.away = false;
            run(4000);
            CHECK(by_hand(2500) && man(3).own && man(3).left_s > 2000u);
            if (i >= 16u) { /* another one after that is no different */
                dev.away = true;
                CHECK(HEAT(2100, 7200));
                run(400);
                dev.away = false;
            }
        }
        if (turned) {
            dial(1900);
        }
        run(7200);
        dev.away = false;
        run(3600 + 1200);
        CHECK(turned ? by_hand(1900) : plan ? !dev.manual : by_hand(2000));
        CHECK(kept() == 0);
    }
}

/* The second change arrived, and a third did not. */
static void test_third_lost(void) {
    home(true);
    CHECK(HEAT(2500, 3600));
    run(60);
    CHECK(HEAT(2200, 3600));
    run(60);
    dev.away = true;
    CHECK(HEAT(2300, 7200));
    run(400);
    dev.away = false;
    run(4000);
    CHECK(by_hand(2200) && man(3).own && man(3).left_s > 2000u);
    run(3600);
    CHECK(!dev.manual && no_change(3));
}

/* The time of day is lost: the end does not wait for it. */
static void test_no_time(void) {
    home(true);
    CHECK_EQ(schedule_ends_set(3, BRIDGE_ENDS_NEVER), SCHEDULE_OK);
    CHECK(HEAT(2300, 600));
    run(10);
    no_time = true;
    run(600);
    CHECK(!dev.manual && dev.program == 2100);
}

static void test_restarts(void) {
    /* A duration goes on. */
    home(true);
    CHECK(HEAT(2300, 3600));
    run(1000);
    restart();
    CHECK(no_change(3)); /* its device has not spoken */
    run(60);
    CHECK(by_hand(2300) && man(3).own && man(3).ends == 3600 && is_left(2540));
    run(2535);
    CHECK(by_hand(2300));
    run(10);
    CHECK(!dev.manual && no_change(3) && kept() == 0);
    /* The power was off for longer than that. */
    CHECK(HEAT(2300, 3600));
    run(5);
    now_ms += 7200000u;
    utc += 7200u;
    restart();
    run(60);
    CHECK(!dev.manual && no_change(3) && kept() == 0);
    /* The time comes late: it counts anew until then, and is over at the right moment. */
    for (unsigned late = 0; late < 2u; late++) {
        home(true);
        CHECK(HEAT(2300, 3600));
        run(1800);
        no_time = true;
        restart();
        run(600);
        CHECK(by_hand(2300) && is_left(3000));
        if (late) { /* never */
            run(2990);
            CHECK(dev.manual);
            run(20);
        } else {
            no_time = false;
            run(5);
            CHECK(is_left(1195));
            run(1200);
        }
        CHECK(!dev.manual);
    }
    /* It was over, its device did not hear that, and then the time is not known: it does not begin
     * anew. */
    home(true);
    CHECK(HEAT(2300, 600));
    run(60);
    dev.away = true;
    run(1000);
    no_time = true;
    restart();
    dev.away = false;
    run(60);
    CHECK(!dev.manual);
    no_time = false;
    /* The time was not known when it began, and is before the restart. */
    home(true);
    no_time = true;
    run(2);
    CHECK(HEAT(2300, 3600));
    run(600);
    no_time = false;
    run(600);
    restart();
    run(60);
    CHECK(by_hand(2300) && is_left(2340));
    /* A wrong clock makes it no longer than it is. */
    utc -= 86400u;
    restart();
    run(60);
    CHECK(is_left(3540) && man(3).ends == 3600);
    /* The default's as well. */
    home(true);
    CHECK_EQ(schedule_ends_set(3, 3600), SCHEDULE_OK);
    dial(2200);
    run(1000);
    restart();
    run(60);
    CHECK(by_hand(2200) && !man(3).own && is_left(2540));
    CHECK_EQ(schedule_ends_set(3, BRIDGE_ENDS_NEXT), SCHEDULE_OK);
    CHECK(cmd(3, BRIDGE_COMMAND_RESUME, 0, BRIDGE_ENDS_DEFAULT));
    run(5);
    /* It was off by hand before. */
    CHECK(OFF(BRIDGE_ENDS_NEVER) && HEAT(2300, 3600));
    run(5);
    restart();
    run(60);
    CHECK(by_hand(2300) && man(3).then == BRIDGE_THEN_OFF);
    run(3600);
    CHECK(by_hand(0) && man(3).own && man(3).ends == BRIDGE_ENDS_NEVER && kept() == 1);
    /* An end of its own goes on. */
    restart();
    until(AT(1, 12, 0));
    CHECK(by_hand(0) && man(3).own);
    CHECK_EQ(schedule_ends_set(3, BRIDGE_ENDS_NEVER), SCHEDULE_OK);
    CHECK(HEAT(2300, BRIDGE_ENDS_NEXT));
    run(5);
    restart();
    run(60);
    CHECK(by_hand(2300) && man(3).ends == BRIDGE_ENDS_NEXT);
    until(AT(1, 17, 1));
    CHECK(!dev.manual);
    /* No schedule: the target from before. */
    home(false);
    dial(1750);
    CHECK(HEAT(2300, 3600));
    run(5);
    restart();
    run(3700);
    CHECK(by_hand(1750));
    /* Somebody was there while the power was off. */
    CHECK(HEAT(2300, 3600));
    run(5);
    dev.c100  = 1900;
    dev.timed = false;
    restart();
    run(3700);
    CHECK(by_hand(1900) && kept() == 0);
    /* In the middle of the end. */
    home(true);
    CHECK(HEAT(2300, 60));
    run(5);
    dev.away = true;
    run(300);
    restart();
    dev.away = false;
    run(1200);
    CHECK(!dev.manual);
    /* A change that is not known, with a duration as the default: all of it from then on. */
    home(true);
    CHECK_EQ(schedule_ends_set(3, 3600), SCHEDULE_OK);
    run(5);
    dev.manual = dev.on = true;
    dev.c100            = 2400;
    restart();
    run(3500);
    CHECK(by_hand(2400));
    run(200);
    CHECK(!dev.manual);
    /* A record that is damaged or of another version, or of a zone that is gone. */
    for (unsigned i = 0; i < 4u; i++) {
        home(true);
        CHECK(HEAT(2300, BRIDGE_ENDS_NEVER));
        run(5);
        const unsigned k = kvs_find(BRIDGE_KVS_DOMAIN_FRAMEWORK, MANUAL_KEY);
        CHECK(k < KVS_MAX && kept() == 1);
        kvs.e[k].b[0] ^= i == 0;
        kvs.e[k].b[1] ^= i == 1; /* the zone's number */
        kvs.e[k].len -= i == 2;
        kvs.e[k].len += i == 3 ? MANUAL_SAVE_MAX : 0u;
        restart();
        run(60);
        CHECK(!man(3).own && man(3).ends == BRIDGE_ENDS_NEXT && kept() == 0);
    }
}

/* What was before a change, and what came in the middle of it, counts after a restart too. */
static void test_restart_before(void) {
    /* It was off until the next block: off again before that. */
    home(true);
    dial(0);
    run(5);
    CHECK(HEAT(2300, 1800));
    run(5);
    restart();
    until(AT(0, 8, 35));
    CHECK(by_hand(0) && man(3).ends == BRIDGE_ENDS_NEXT);
    until(AT(0, 9, 1));
    CHECK(!dev.manual);
    /* That block came before the restart. */
    home(true);
    dial(0);
    run(5);
    CHECK(HEAT(2300, 5400));
    until(AT(0, 9, 5));
    CHECK(man(3).then == BRIDGE_THEN_SCHEDULE && !man(3).was_manual);
    run(5);
    restart();
    until(AT(0, 9, 35));
    CHECK(!dev.manual && no_change(3));
    /* That is written also if nothing else is: the block, and at once the restart. */
    home(true);
    dial(0);
    run(5);
    CHECK(HEAT(2300, 5400));
    until(AT(0, 9, 5));
    const unsigned k = kvs_find(BRIDGE_KVS_DOMAIN_FRAMEWORK, MANUAL_KEY);
    CHECK(k < KVS_MAX && (kvs.e[k].b[2] & 0x18u) == 0);
    /* On by its schedule, and that is gone: hot water does not stay on. */
    for (unsigned again = 0; again < 2u; again++) {
        water(true, 6000);
        until(AT(0, 17, 5));
        CHECK(WATER(1, 3600));
        run(5);
        CHECK_EQ(schedule_clear(0), SCHEDULE_OK);
        run(5);
        if (again) {
            restart();
            cloud_hot_water_write(2, 7);
            device_tells();
        }
        run(3700);
        CHECK(dev.manual && !dev.on);
    }
    /* The flash with the schedules fails: it ends all the same. */
    home(true);
    CHECK(HEAT(2300, 600));
    run(5);
    restart();
    schedule_poll(now_ms, NULL); /* which one is there it knows, but not what it says */
    fl.broken = true;
    run(1300);
    CHECK(!dev.manual);
    fl.broken = false;
    /* The end had arrived, but its answer had not. */
    for (unsigned way = 0; way < 2u; way++) {
        home(true);
        CHECK(OFF(BRIDGE_ENDS_NEVER) && HEAT(2300, 600));
        run(5);
        dev.mute = true;
        if (way) {
            CHECK(OFF(BRIDGE_ENDS_NEVER));
        } else {
            run(600);
        }
        run(5);
        CHECK(by_hand(0));
        restart();
        dev.mute = false;
        until(AT(1, 12, 0));
        CHECK(by_hand(0) && man(3).ends == BRIDGE_ENDS_NEVER);
    }
}

/* The hot water changes between a relay and OpenTherm in the middle, or the boiler's limit does. */
static void test_water_changes(void) {
    for (unsigned way = 0; way < 2u; way++) {
        water(false, way ? 0 : 6000);
        CHECK(WATER(0, BRIDGE_ENDS_NEVER));
        run(5);
        CHECK(way ? WATER(1, 600) : cmd(0, BRIDGE_COMMAND_TARGET, 6000, 600));
        run(5);
        dev.max = way ? 6000 : 0;
        run(100);
        CHECK(man(0).own && man(0).left_s != 0);
        run(600);
        CHECK(dev.manual && !dev.on);
    }
    water(false, 6000);
    CHECK(cmd(0, BRIDGE_COMMAND_TARGET, 5500, BRIDGE_ENDS_NEVER));
    run(5);
    CHECK(cmd(0, BRIDGE_COMMAND_TARGET, 6000, 600));
    run(5);
    dev.max = 5000;
    run(700);
    CHECK(dev.manual && dev.on && dev.c100 == 5000);
}

/* A new change in the moment that a late end would be sent takes its place. */
static void test_end_or_command(void) {
    home(true);
    CHECK(OFF(BRIDGE_ENDS_NEVER) && HEAT(2300, 60));
    run(3);
    dev.away = true;
    run(900);
    CHECK(man(3).is_over);
    const unsigned n          = dev.took;
    dev.away                  = false;
    struct exchange_program p = {0};
    for (unsigned i = 0; i < 3700u && !p.settled; i++) { /* it is asked, and answers */
        now_ms += 1000u;
        exchange_poll(now_ms / 1000u, true);
        device_reads();
        CHECK(exchange_program_get(3, &p));
    }
    CHECK(p.settled && p.manual_on && man(3).is_over);
    CHECK(HEAT(2150, 3600));
    CHECK(dev.took == n + 1u && by_hand(2150) && bridge_zone_get(3)->heat);
    run(100);
    CHECK(by_hand(2150) && bridge_zone_get(3)->heat && bridge_zone_get(3)->target_c100 == 2150);
    run(3600);
    CHECK(by_hand(0));
}

/* What the zone's default does to a change that stands. */
static void test_default_changes(void) {
    /* An end by a block after one by a duration. */
    home(true);
    CHECK(HEAT(2300, 60));
    run(65);
    CHECK(!dev.manual && HEAT(2200, BRIDGE_ENDS_NEXT));
    until(AT(0, 9, 1));
    CHECK(!dev.manual);
    /* What was before the change stays known. */
    home(true);
    CHECK_EQ(schedule_ends_set(3, 3600), SCHEDULE_OK);
    CHECK(OFF(BRIDGE_ENDS_NEVER));
    dial(2200);
    run(5);
    CHECK_EQ(schedule_ends_set(3, 7200), SCHEDULE_OK);
    run(5);
    CHECK(man(3).ends == 7200 && man(3).then == BRIDGE_THEN_OFF);
    run(7200);
    CHECK(by_hand(0));
    /* Also if that change had no duration at first. */
    home(true);
    CHECK(OFF(BRIDGE_ENDS_NEVER));
    dial(2200);
    run(5);
    CHECK_EQ(schedule_ends_set(3, 600), SCHEDULE_OK);
    run(610);
    CHECK(by_hand(0) && man(3).ends == BRIDGE_ENDS_NEVER);
    /* A block's end that waits for its device: the change's own stays, the default's goes. */
    for (unsigned own = 0; own < 2u; own++) {
        home(true);
        if (own) {
            CHECK(HEAT(2300, BRIDGE_ENDS_NEXT));
        } else {
            dial(2300);
        }
        CHECK_EQ(schedule_ends_set(3, own ? 3600 : BRIDGE_ENDS_NEXT), SCHEDULE_OK);
        run(5);
        dev.away = true;
        until(AT(0, 9, 6)); /* the first try is given up */
        CHECK_EQ(schedule_ends_set(3, BRIDGE_ENDS_NEVER), SCHEDULE_OK);
        run(5);
        dev.away = false;
        run(4000);
        CHECK(dev.manual == !own);
    }
}

/* The default with its duration, in the schedule's record. */
static void test_default_kept(void) {
    static const struct day D[] = {{0x7F, 1, {{0, 175}}}};
    uint32_t                ends;
    static const uint32_t   E[] = {60, 86400, BRIDGE_ENDS_NEVER, 3600, BRIDGE_ENDS_NEXT, 120};
    home(true);
    for (unsigned i = 0; i < 6u; i++) {
        CHECK_EQ(schedule_ends_set(3, E[i]), SCHEDULE_OK);
        run(3);
        boot();
        run(5);
        CHECK(schedule_ends_get(3, &ends) == SCHEDULE_OK && ends == E[i]);
        const bool usual = i % 2u == 0;
        CHECK(holds(3, usual ? USUAL : D, usual ? 2 : 1));
        CHECK_EQ(set(3, usual ? D : USUAL, usual ? 1 : 2), SCHEDULE_OK); /* it keeps the default */
        run(3);
        CHECK(schedule_ends_get(3, &ends) == SCHEDULE_OK && ends == E[i]);
    }
    /* The longest schedule, with one. */
    struct day full[7];
    for (unsigned d = 0; d < 7u; d++) {
        full[d] = (struct day){.days = (uint8_t)(1u << d), .n = BRIDGE_SCHEDULE_BLOCKS_MAX};
        for (unsigned i = 0; i < BRIDGE_SCHEDULE_BLOCKS_MAX; i++) {
            full[d].b[i].minute = (uint16_t)(i * 60u);
            full[d].b[i].c10    = (uint16_t)(180u + i);
        }
    }
    CHECK_EQ(set(3, full, 7), SCHEDULE_OK);
    run(3);
    boot();
    run(5);
    CHECK(holds(3, full, 7) && schedule_ends_get(3, &ends) == SCHEDULE_OK && ends == 120);
}

/* What is written to the flash. */
static void test_writes(void) {
    home(true);
    CHECK_EQ(schedule_ends_set(3, BRIDGE_ENDS_NEVER), SCHEDULE_OK);
    run(5);
    CHECK(HEAT(2300, 3600));
    run(5);
    /* The same again takes a turn too. With none left the one that is kept is over sooner, which
     * counts after a restart alone. */
    for (unsigned i = 0; i < 70u; i++) {
        CHECK(HEAT(2300, 3600));
        run(3);
        CHECK(kept() == 1);
    }
    CHECK(HEAT(2300, 3600));
    run(60);
    CHECK(is_left(3540));
    restart();
    run(60);
    CHECK(by_hand(2300) && man(3).left_s < 3540 - 60);
    /* An end without a duration is the same however often it comes. */
    CHECK(HEAT(2300, BRIDGE_ENDS_NEXT));
    run(3);
    const size_t one = kept();
    for (unsigned i = 0; i < 30u; i++) {
        CHECK(HEAT(2300, BRIDGE_ENDS_NEXT));
        run(3);
        CHECK(kept() == one);
    }
    /* Many others: after 60 one each 10 minutes is kept, and all of them end. */
    home(true);
    CHECK_EQ(schedule_ends_set(3, BRIDGE_ENDS_NEVER), SCHEDULE_OK);
    unsigned n = 0;
    for (unsigned i = 0; i < 100u; i++) {
        CHECK(HEAT(2000 + (int)(i % 2u) * 100, 3600));
        run(3);
        n += kept() != 0;
    }
    CHECK(n == 60u && kept() == 0);
    run(3610);
    CHECK(!dev.manual);
    CHECK(HEAT(2300, 60));
    run(3);
    CHECK(kept() == 1);
    run(60);
    CHECK(!dev.manual && kept() == 0);
}

/* The power fails: the flash has what was written to it. */
static void power_cut(void) {
    memcpy(&kvs, kvs_flash, sizeof kvs);
    restart();
}

/* A change is written first and then sent, so whenever the power fails, the device is on it only if
 * the bridge knows when it ends. */
static void test_power_cuts(void) {
    for (unsigned before = 0; before < 5u; before++) {
        for (unsigned at = 0; at < 9u; at++) {
            home(before < 3u);
            CHECK_EQ(schedule_ends_set(3, BRIDGE_ENDS_NEXT),
                     before < 3u ? SCHEDULE_OK : SCHEDULE_NO_SCHEDULE);
            if (before == 1u) {
                CHECK(OFF(BRIDGE_ENDS_NEVER));
            } else if (before == 2u) {
                CHECK(HEAT(1900, BRIDGE_ENDS_NEVER));
            } else if (before == 4u) {
                dial(1750);
            }
            run(5);
            memcpy(kvs_flash, &kvs, sizeof kvs);
            const int16_t was   = dev.manual && dev.on ? dev.c100 : 0;
            const bool    had   = dev.manual;
            kvs_slow            = 3;
            const unsigned took = dev.took;
            CHECK(cmd_at_once(3, BRIDGE_COMMAND_TARGET, 2300, 3600));
            CHECK(dev.took == took && bridge_zone_get(3)->target_c100 == 2300);
            for (unsigned i = 0; i < at; i++) {
                moment();
            }
            const bool sent_it = dev.took != took;
            CHECK(sent_it == by_hand(2300) && (at < 7u || sent_it) && (at > 6u || !sent_it));
            power_cut();
            run(60);
            if (sent_it) {
                CHECK(by_hand(2300) && man(3).own && is_left(3540));
            } else {
                CHECK(dev.manual == had && (!had || by_hand(was)));
            }
            run(3700);
            CHECK(before == 0u || before == 3u ? sent_it && before == 3u ? dev.on : !dev.manual
                  : before == 2u && sent_it    ? !dev.manual
                                               : by_hand(was));
            CHECK(!had || before == 4u || !dev.manual
                  || (man(3).own && man(3).ends == BRIDGE_ENDS_NEVER));
            kvs_slow = 0;
        }
    }
}

/* Which message goes when, and how often that is written. */
static void test_written_first(void) {
    /* A flash that is slow or fails holds it up for a second. */
    home(true);
    unsigned took = dev.took;
    kvs_slow      = 1000000u;
    CHECK(cmd_at_once(3, BRIDGE_COMMAND_TARGET, 2300, 3600));
    CHECK(bridge_command_state_get(3) == BRIDGE_COMMAND_SENDING);
    for (unsigned i = 0; i < 9u; i++) {
        moment();
    }
    CHECK(dev.took == took);
    run(2);
    CHECK(dev.took == took + 1u && by_hand(2300));
    CHECK(bridge_command_state_get(3) == BRIDGE_COMMAND_ARRIVED);
    /* The next one does not wait for that write longer than for its own. */
    CHECK(cmd_at_once(3, BRIDGE_COMMAND_TARGET, 2200, 3600));
    run(2);
    CHECK(by_hand(2200));
    kvs_slow = 0;
    /* A plain change waits only until the one that it replaces is out of the flash. */
    unsigned n = kvs_hurries;
    CHECK(cmd_at_once(3, BRIDGE_COMMAND_TARGET, 2100, BRIDGE_ENDS_DEFAULT) && by_hand(2200));
    run(1);
    CHECK(by_hand(2100) && dev.timed && kvs_hurries == n + 1u && noted() == 0);
    n = kvs_hurries;
    CHECK(cmd_at_once(3, BRIDGE_COMMAND_TARGET, 2150, BRIDGE_ENDS_DEFAULT) && by_hand(2150));
    run(3);
    CHECK(kvs_hurries == n);
    /* Only the last of two goes, and none if somebody was at the dial meanwhile. */
    took = dev.took;
    CHECK(cmd_at_once(3, BRIDGE_COMMAND_TARGET, 2300, 3600));
    moment();
    CHECK(cmd_at_once(3, BRIDGE_COMMAND_TARGET, 2400, 7200));
    run(3);
    CHECK(dev.took == took + 1u && by_hand(2400) && man(3).ends == 7200 && kvs_hurries == n + 1u);
    CHECK(cmd_at_once(3, BRIDGE_COMMAND_TARGET, 2300, 3600));
    dial(1800);
    run(20);
    CHECK(dev.took == took + 1u && by_hand(1800) && man(3).ends == BRIDGE_ENDS_NEXT);
    /* A plain one, "off" and "schedule" take its place at once. */
    for (unsigned way = 0; way < 3u; way++) {
        took = dev.took;
        CHECK(cmd_at_once(3, BRIDGE_COMMAND_TARGET, 2300, 3600));
        CHECK(way == 0u   ? cmd_at_once(3, BRIDGE_COMMAND_TARGET, 2000, BRIDGE_ENDS_DEFAULT)
              : way == 1u ? cmd_at_once(3, BRIDGE_COMMAND_MODE, 0, BRIDGE_ENDS_DEFAULT)
                          : cmd_at_once(3, BRIDGE_COMMAND_RESUME, 0, BRIDGE_ENDS_DEFAULT));
        run(20);
        CHECK(dev.took == took + 1u);
        CHECK(way == 2u ? !dev.manual : by_hand(way == 0u ? 2000 : 0));
    }
    /* Stopped while it waits. */
    CHECK(cmd_at_once(3, BRIDGE_COMMAND_TARGET, 2300, 3600) && bridge_manual_end(3));
    run(20);
    CHECK(!dev.manual && no_change(3) && kept() == 0);
    /* At the dial, with a duration as the default: written within a second. */
    CHECK_EQ(schedule_ends_set(3, 3600), SCHEDULE_OK);
    run(5);
    n = kvs_hurries;
    dial(2200);
    for (unsigned i = 0; i < 4u; i++) {
        moment();
    }
    CHECK(kvs_hurries == n + 1u && kept() == 1); /* not a second later */
}

/* Several at the same moment share a write, and those that come during it share the next. */
static void test_shared_writes(void) {
    water(false, 6000);
    unsigned n = kvs_hurries;
    CHECK(cmd_at_once(0, BRIDGE_COMMAND_TARGET, 6000, 3600));
    moment();
    CHECK(cmd_at_once(3, BRIDGE_COMMAND_TARGET, 2300, 3600));
    run(3);
    CHECK(kvs_hurries == n + 1u && kept() == 2);
    CHECK(dev.on && dev.c100 == 6000 && bridge_command_state_get(3) == BRIDGE_COMMAND_SENDING);
    /* More pairs than there are writes in a row would allow alone. */
    unsigned both = 0;
    for (unsigned i = 0; i < 50u; i++) {
        const int by = (int)(i % 2u) * 100;
        CHECK(cmd_at_once(0, BRIDGE_COMMAND_TARGET, 5000 + by, 3600));
        CHECK(cmd_at_once(3, BRIDGE_COMMAND_TARGET, 2000 + by, 3600));
        run(3);
        both += kept() == 2;
    }
    CHECK_EQ(both, 50);
    /* One comes during the write of another: that one does not wait for it, nor it for that. */
    for (unsigned hot = 0; hot < 2u; hot++) {
        water(false, 6000);
        n                   = kvs_hurries;
        kvs_slow            = 5;
        const unsigned took = dev.took;
        CHECK(hot ? cmd_at_once(0, BRIDGE_COMMAND_TARGET, 6000, 3600)
                  : cmd_at_once(3, BRIDGE_COMMAND_TARGET, 2300, 3600));
        for (unsigned i = 0; i < 4u; i++) {
            moment();
        }
        CHECK(kvs_hurries == n + 1u);
        CHECK(hot ? cmd_at_once(3, BRIDGE_COMMAND_TARGET, 2300, 3600)
                  : cmd_at_once(0, BRIDGE_COMMAND_TARGET, 6000, 3600));
        for (unsigned i = 0; i < 4u; i++) {
            moment();
        }
        CHECK(kvs_hurries == n + 1u && dev.took == took);
        moment();
        CHECK(kvs_hurries == n + 2u && dev.took == took + hot);
        run(3);
        CHECK(kvs_hurries == n + 2u && dev.took == took + 1u && dev.c100 == 6000);
    }
    kvs_slow = 0;
}

/* A device keeps that it is on one that ends by itself, and no dial does that to it. */
static void test_device_knows(void) {
    /* Which is sent as that: all but one that stays until it is cancelled. */
    static const uint32_t ENDS[] = {3600, BRIDGE_ENDS_DEFAULT, BRIDGE_ENDS_NEXT, BRIDGE_ENDS_NEVER};
    home(true);
    CHECK_EQ(schedule_ends_set(3, 7200), SCHEDULE_OK);
    for (unsigned i = 0; i < 8u; i++) {
        CHECK(i < 4u ? HEAT(2300, ENDS[i]) : OFF(ENDS[i % 4u]));
        run(2);
        CHECK(by_hand(i < 4u ? 2300 : 0) && dev.timed == (i % 4u != 3u));
    }
    for (unsigned plan = 0; plan < 2u; plan++) {
        /* A second one over a first, and the power fails before its message goes: the first ends
         * when the second would have. */
        home(plan != 0);
        CHECK_EQ(schedule_ends_set(3, BRIDGE_ENDS_NEVER),
                 plan ? SCHEDULE_OK : SCHEDULE_NO_SCHEDULE);
        CHECK(HEAT(2300, 36000));
        run(5);
        kvs_slow = 4;
        CHECK(cmd_at_once(3, BRIDGE_COMMAND_TARGET, 2400, 1800));
        for (unsigned i = 0; i < 6u; i++) {
            moment();
        }
        CHECK(by_hand(2300));
        power_cut();
        kvs_slow = 0;
        run(60);
        CHECK(by_hand(2300) && man(3).own && is_left(1740) && !man(3).is_over);
        CHECK(man(3).then == (plan ? BRIDGE_THEN_SCHEDULE : BRIDGE_THEN_ON));
        run(1750);
        CHECK(plan ? !dev.manual : by_hand(2000) && !dev.timed);
        /* The second has no duration: the first ends at once, as its end is gone. */
        CHECK(HEAT(2300, 36000));
        run(5);
        kvs_slow = 4;
        CHECK(cmd_at_once(3, BRIDGE_COMMAND_TARGET, 2400, BRIDGE_ENDS_NEVER));
        for (unsigned i = 0; i < 6u; i++) {
            moment();
        }
        CHECK(by_hand(2300));
        power_cut();
        kvs_slow = 0;
        run(60);
        CHECK(plan ? !dev.manual : by_hand(2000) && !dev.timed);
        /* And one that the flash has nothing of. */
        CHECK(HEAT(2300, 36000));
        run(5);
        memset(&kvs.e[kvs_find(BRIDGE_KVS_DOMAIN_FRAMEWORK, MANUAL_KEY)], 0, sizeof kvs.e[0]);
        restart();
        run(60);
        CHECK(plan ? !dev.manual : !dev.timed && !man(3).own);
    }
    /* Somebody was at the dial while the power was off, and chose the same. */
    home(true);
    CHECK_EQ(schedule_ends_set(3, BRIDGE_ENDS_NEVER), SCHEDULE_OK);
    CHECK(HEAT(2300, 3600));
    run(5);
    dev.timed = false;
    restart();
    run(7200);
    CHECK(by_hand(2300) && !man(3).own);
    /* Or long after it was over. */
    CHECK(HEAT(2400, 600));
    run(700);
    CHECK(!dev.manual && noted() == 1);
    dev.manual = dev.on = true;
    dev.c100            = 2400;
    restart();
    run(7200);
    CHECK(by_hand(2400) && !man(3).own && man(3).ends == BRIDGE_ENDS_NEVER);
}

static unsigned writes_n(void) {
    return kvs.sets + kvs_removes;
}
/* Until the schedule's next change: as tado sends it, and by the default not in the flash. */
static void test_until_next(void) {
    home(true);
    unsigned n = writes_n();
    CHECK(HEAT(2300, BRIDGE_ENDS_DEFAULT));
    run(5);
    CHECK(by_hand(2300) && dev.timed && writes_n() == n);
    restart();
    run(60);
    CHECK(by_hand(2300) && man(3).ends == BRIDGE_ENDS_NEXT && !man(3).is_over);
    /* A duration that did not get to its device leaves it as it was. */
    kvs_slow = 4;
    CHECK(cmd_at_once(3, BRIDGE_COMMAND_TARGET, 2400, 600));
    for (unsigned i = 0; i < 6u; i++) {
        moment();
    }
    power_cut();
    kvs_slow = 0;
    run(700);
    CHECK(by_hand(2300) && dev.timed && man(3).ends == BRIDGE_ENDS_NEXT);
    /* The same if it is lost on the radio. */
    dev.away = true;
    CHECK(HEAT(2400, 7200));
    run(300);
    dev.away = false;
    run(1500);
    CHECK(by_hand(2300) && man(3).ends == BRIDGE_ENDS_NEXT);
    until(AT(0, 9, 1));
    CHECK(!dev.manual && no_change(3));
    /* Its own, with another default: that is in the flash. */
    for (unsigned lost = 0; lost < 2u; lost++) {
        home(true);
        CHECK_EQ(schedule_ends_set(3, BRIDGE_ENDS_NEVER), SCHEDULE_OK);
        n = writes_n();
        CHECK(HEAT(2300, BRIDGE_ENDS_NEXT));
        run(5);
        CHECK(dev.timed && writes_n() == n + 1u && kept() == 1);
        if (lost) {
            kvs.e[kvs_find(BRIDGE_KVS_DOMAIN_FRAMEWORK, MANUAL_KEY)].used = false;
        }
        restart();
        run(60);
        CHECK(lost ? !dev.manual : by_hand(2300) && man(3).own && man(3).ends == BRIDGE_ENDS_NEXT);
        until(AT(0, 9, 1));
        CHECK(!dev.manual && noted() == 0);
    }
}

/* What a zone had before is told from what it has by how its device has it. */
static void test_before(void) {
    /* Until it is cancelled, which its device never got: the duration before it ends. */
    home(true);
    CHECK_EQ(schedule_ends_set(3, BRIDGE_ENDS_NEVER), SCHEDULE_OK);
    CHECK(HEAT(2300, 7200));
    run(5);
    dev.away = true;
    CHECK(HEAT(1900, BRIDGE_ENDS_NEVER));
    run(300);
    dev.away = false;
    device_tells();
    run(1200);
    CHECK(!dev.manual && no_change(3));
    /* By hand until it is cancelled, then twice with a duration. The power fails before the
     * second goes, and the first has the target from before: it is not that. */
    home(true);
    CHECK_EQ(schedule_ends_set(3, BRIDGE_ENDS_NEVER), SCHEDULE_OK);
    dial(2100);
    run(5);
    CHECK(HEAT(2100, 7200));
    run(5);
    kvs_slow = 4;
    CHECK(cmd_at_once(3, BRIDGE_COMMAND_TARGET, 2300, 1800));
    for (unsigned i = 0; i < 6u; i++) {
        moment();
    }
    power_cut();
    kvs_slow = 0;
    run(60);
    CHECK(by_hand(2100) && dev.timed && man(3).own && is_left(1740));
    run(1800);
    CHECK(!dev.manual);
    /* The same after a restart as before it: by hand, and in the flash as it is not the default. */
    home(true);
    CHECK_EQ(schedule_ends_set(3, BRIDGE_ENDS_NEVER), SCHEDULE_OK);
    dial(0);
    run(5);
    CHECK_EQ(schedule_ends_set(3, BRIDGE_ENDS_NEXT), SCHEDULE_OK);
    run(5);
    CHECK(man(3).ends == BRIDGE_ENDS_NEXT);
    dev.away = true;
    CHECK(HEAT(2300, 1200));
    CHECK_EQ(schedule_ends_set(3, BRIDGE_ENDS_NEVER), SCHEDULE_OK);
    run(300);
    dev.away = false;
    device_tells();
    run(5);
    CHECK(by_hand(0) && !dev.timed && man(3).own && man(3).ends == BRIDGE_ENDS_NEXT);
    restart();
    run(60);
    CHECK(by_hand(0) && man(3).own && man(3).ends == BRIDGE_ENDS_NEXT);
}

/* The device goes out of reach, a command for it is given up, and it is back on what it had. */
static void command_lost(enum bridge_command what, int32_t v, uint32_t ends) {
    dev.away = true;
    CHECK(cmd(3, what, v, ends));
    run(300);
    dev.away = false;
    device_tells();
    run(5);
}

/* What stands again after that has its end, also after a restart. */
static void test_stands_again(void) {
    /* A dial's with a duration, under one until it is cancelled: that counts anew. */
    for (unsigned on = 0; on < 2u; on++) {
        home(true);
        CHECK_EQ(schedule_ends_set(3, 1800), SCHEDULE_OK);
        dial(on ? 2100 : 0);
        run(60);
        command_lost(BRIDGE_COMMAND_TARGET, 2300, BRIDGE_ENDS_NEVER);
        run(60);
        CHECK(by_hand(on ? 2100 : 0) && man(3).ends == 1800 && !man(3).own);
        run(1900);
        CHECK(!dev.manual);
    }
    /* Off for the summer, and the other way round. */
    for (unsigned summer = 0; summer < 2u; summer++) {
        const uint32_t ends = summer ? BRIDGE_ENDS_NEVER : BRIDGE_ENDS_NEXT;
        home(true);
        CHECK_EQ(schedule_ends_set(3, summer ? BRIDGE_ENDS_NEXT : BRIDGE_ENDS_NEVER), SCHEDULE_OK);
        CHECK(OFF(ends));
        run(5);
        command_lost(BRIDGE_COMMAND_TARGET, 2100, BRIDGE_ENDS_DEFAULT);
        CHECK(by_hand(0) && man(3).own && man(3).ends == ends);
        restart();
        run(60);
        CHECK(by_hand(0) && man(3).own && man(3).ends == ends);
        until(AT(0, 9, 1));
        CHECK(summer ? by_hand(0) : !dev.manual);
        if (summer) { /* the power fails as another takes its place */
            for (unsigned at = 0; at < 12u; at++) {
                CHECK(OFF(BRIDGE_ENDS_NEVER));
                run(5);
                /* At once, as its device has it as another kind than what the flash has. */
                CHECK(cmd_at_once(3, BRIDGE_COMMAND_TARGET, 2100, BRIDGE_ENDS_DEFAULT)
                      && by_hand(2100));
                for (unsigned i = 0; i < at; i++) {
                    moment();
                }
                power_cut();
                run(60);
                CHECK(by_hand(2100) && man(3).ends == BRIDGE_ENDS_NEXT);
            }
        }
    }
    /* Off until the next change, and a duration over that. Around that change its device is out of
     * reach, and somebody turns it off there, which nobody hears: that is not the off from before.
     */
    home(true);
    CHECK_EQ(schedule_ends_set(3, BRIDGE_ENDS_NEVER), SCHEDULE_OK);
    CHECK(OFF(BRIDGE_ENDS_NEXT));
    until(AT(0, 8, 30));
    CHECK(HEAT(2300, 7200));
    until(AT(0, 8, 58));
    CHECK(by_hand(2300));
    dev.away = true;
    until(AT(0, 9, 10));
    dev.on = dev.timed = false; /* at the dial */
    dev.away           = false;
    until(AT(0, 14, 0));
    CHECK(by_hand(0) && man(3).ends == BRIDGE_ENDS_NEVER);
    /* The hot water with no schedule, off before a boost: that is until it is cancelled. */
    water(true, 0);
    CHECK_EQ(schedule_clear(0), SCHEDULE_OK);
    run(5);
    const unsigned n = writes_n();
    CHECK(WATER(1, 600));
    run(700);
    CHECK(by_hand(0) && man(0).ends == BRIDGE_ENDS_NEVER && !man(0).own && writes_n() == n + 1u);
    /* The boiler takes less than what the hot water stays on at: its device hears of the end. */
    water(false, 6000);
    CHECK(cmd(0, BRIDGE_COMMAND_TARGET, 6000, BRIDGE_ENDS_NEVER));
    run(5);
    CHECK(cmd(0, BRIDGE_COMMAND_TARGET, 6000, 600));
    run(5);
    CHECK(dev.timed);
    dev.away = true;
    run(1000); /* given up */
    dev.max = 5000;
    zone_hot_water_max_set(5000);
    dev.away = false;
    run(7300);
    CHECK(by_hand(5000) && !dev.timed);
    /* With an end of its own, which that keeps. */
    water(true, 6000);
    CHECK(cmd(0, BRIDGE_COMMAND_TARGET, 6000, 36000));
    run(5);
    dev.away = true;
    CHECK(cmd(0, BRIDGE_COMMAND_TARGET, 6000, BRIDGE_ENDS_NEVER));
    run(400);
    dev.max = 5000;
    zone_hot_water_max_set(5000);
    dev.away = false;
    run(7300);
    CHECK(by_hand(5000) && !dev.timed && man(0).own && man(0).ends == BRIDGE_ENDS_NEVER);
}

/* The limit on writes holds also if a dial and a command come right after a new one is allowed. */
static void test_limit_holds(void) {
    for (unsigned at = 0; at < 9u; at++) {
        home(true);
        CHECK_EQ(schedule_ends_set(3, 7200), SCHEDULE_OK);
        run(5);
        for (unsigned k = 0; k < 5u; k++) {
            moment(); /* between two looks at the zones */
        }
        CHECK(cmd_at_once(3, BRIDGE_COMMAND_TARGET, 1750, 7200));
        const uint32_t from = now_ms;
        run(2);
        for (unsigned i = 0; i < 62u; i++) {
            CHECK(HEAT(1800 + 10 * (int32_t)i, 7200));
            run(2);
        }
        while (now_ms - from < MANUAL_TURN_MS - 5000u) {
            run(1);
        }
        for (unsigned i = 0; i < 12u; i++) { /* around the moment when there is one more */
            for (unsigned k = 0; k < at; k++) {
                moment();
            }
            CHECK(cmd_at_once(3, BRIDGE_COMMAND_TARGET, i % 2u ? 2300 : 2350, 7200));
            dial(i % 2u ? 2000 : 2050);
            CHECK(cmd_at_once(3, BRIDGE_COMMAND_TARGET, i % 2u ? 2100 : 2150, 7200));
            run(1);
        }
        const unsigned n = kvs_hurries;
        for (unsigned i = 0; i < 20u; i++) {
            CHECK(HEAT(1800 + 10 * (int32_t)i, 7200));
            run(2);
        }
        CHECK(kvs_hurries <= n + 1u);
    }
}

/* A duration by the default is as one of its own: one write, and the same end after a restart. */
static void test_default_duration(void) {
    home(true);
    CHECK_EQ(schedule_ends_set(3, 3600), SCHEDULE_OK);
    run(5);
    unsigned n = writes_n();
    CHECK(HEAT(2300, BRIDGE_ENDS_DEFAULT));
    run(1200);
    CHECK(dev.timed && !man(3).own);
    restart();
    run(60);
    CHECK(by_hand(2300) && !man(3).own && is_left(2340));
    run(2400);
    CHECK(!dev.manual && writes_n() == n + 1u);
    /* Somebody at the dial chose the same while the power was off: all of it from then on. */
    CHECK(HEAT(2300, BRIDGE_ENDS_DEFAULT));
    run(1200);
    dev.timed = false;
    restart();
    run(60);
    CHECK(by_hand(2300) && is_left(3540));
    run(3600);
    CHECK(!dev.manual);
    /* The default is another in the middle of it: until it is cancelled, and its device hears. */
    CHECK(HEAT(2300, BRIDGE_ENDS_DEFAULT));
    run(60);
    CHECK_EQ(schedule_ends_set(3, BRIDGE_ENDS_NEVER), SCHEDULE_OK);
    run(60);
    CHECK(by_hand(2300) && !dev.timed && man(3).ends == BRIDGE_ENDS_NEVER);
    restart();
    run(7200);
    CHECK(by_hand(2300));
    /* Or until the next change of the schedule, which its device has as the same. */
    CHECK_EQ(schedule_ends_set(3, 3600), SCHEDULE_OK);
    CHECK(HEAT(2350, BRIDGE_ENDS_DEFAULT));
    run(60);
    const unsigned took = dev.took;
    CHECK_EQ(schedule_ends_set(3, BRIDGE_ENDS_NEXT), SCHEDULE_OK);
    run(60);
    restart();
    run(60);
    CHECK(by_hand(2350) && dev.took == took && man(3).ends == BRIDGE_ENDS_NEXT);
}

/* One takes the place of another, and the power fails at any moment of that. */
static void test_replaced(void) {
    for (unsigned over = 0; over < 2u; over++) { /* the first one stands, or is over */
        for (unsigned at = 0; at < 24u; at++) {
            home(true);
            CHECK(HEAT(2300, 600));
            run(over ? 700 : 5);
            CHECK(over ? !dev.manual : by_hand(2300));
            CHECK(cmd_at_once(3, BRIDGE_COMMAND_TARGET, 2100, BRIDGE_ENDS_DEFAULT));
            for (unsigned i = 0; i < at; i++) {
                moment();
            }
            const bool there = by_hand(2100);
            CHECK(at < 20u || there);
            power_cut();
            run(120);
            CHECK(there  ? by_hand(2100) && man(3).ends == BRIDGE_ENDS_NEXT && !man(3).is_over
                  : over ? !dev.manual
                         : by_hand(2300) && man(3).own && man(3).left_s < 600u);
            run(700);
            CHECK(there ? by_hand(2100) : !dev.manual);
        }
    }
}

/* The entry goes from the flash, as with any write once it is over. */
static void entry_goes(void) {
    const unsigned i = kvs_find(BRIDGE_KVS_DOMAIN_FRAMEWORK, MANUAL_KEY);
    if (i < KVS_MAX) {
        kvs.e[i].used = false;
    }
    restart();
    if (dev.kind == 2u) {
        cloud_hot_water_write(2, 7);
        device_tells();
    }
    run(60);
}

/* What stands after a duration has none for its device either, and stays after a restart. */
static void test_none_left(void) {
    /* Off, for two hours, and still off. */
    home(true);
    CHECK_EQ(schedule_ends_set(3, BRIDGE_ENDS_NEVER), SCHEDULE_OK);
    dial(0);
    run(5);
    CHECK(OFF(7200));
    run(7300);
    CHECK(by_hand(0) && !dev.timed);
    entry_goes();
    CHECK(by_hand(0));
    /* The same target, no schedule. */
    home(false);
    dial(2100);
    CHECK(HEAT(2100, 3600));
    run(3700);
    CHECK(by_hand(2100) && !dev.timed);
    entry_goes();
    CHECK(by_hand(2100));
    /* The hot water, turned on and then boosted. */
    water(false, 0);
    CHECK(WATER(0, BRIDGE_ENDS_NEVER) && WATER(1, BRIDGE_ENDS_NEVER) && WATER(1, 3600));
    run(3700);
    CHECK(dev.on && dev.manual && !dev.timed);
    entry_goes();
    CHECK(dev.on && dev.manual);
    /* One without a duration at the same target got lost. */
    home(true);
    CHECK_EQ(schedule_ends_set(3, BRIDGE_ENDS_NEVER), SCHEDULE_OK);
    CHECK(HEAT(2300, 3600));
    run(5);
    dev.away = true;
    CHECK(HEAT(2300, BRIDGE_ENDS_DEFAULT));
    run(300);
    CHECK(dev.timed);
    dev.away = false;
    run(7300);
    CHECK(by_hand(2300) && !dev.timed && !man(3).own);
    const unsigned took = dev.took;
    run(7200);
    CHECK(dev.took == took);
    entry_goes();
    CHECK(by_hand(2300));
}

/* "On", and then a duration before its device has answered that. */
static void test_on_then_boost(void) {
    home(false);
    dev.mute = true; /* it takes it, and what it says comes late */
    CHECK(cmd_at_once(3, BRIDGE_COMMAND_TARGET, 2300, BRIDGE_ENDS_DEFAULT) && by_hand(2300));
    CHECK(cmd_at_once(3, BRIDGE_COMMAND_TARGET, 2300, 1800));
    dev.mute = false;
    device_tells();
    run(5);
    CHECK(by_hand(2300) && dev.timed);
    restart();
    run(60);
    CHECK(man(3).own && !man(3).is_over && is_left(1735));
    run(1800);
    CHECK(by_hand(2300) && !dev.timed && !man(3).own);
}

/* Off with an end of its own in the middle of a duration is written first too. */
static void test_off_kept(void) {
    for (unsigned at = 0; at < 9u; at++) {
        home(true);
        CHECK(HEAT(2300, 3600));
        run(5);
        kvs_slow = 3;
        CHECK(cmd_at_once(3, BRIDGE_COMMAND_MODE, 0, BRIDGE_ENDS_NEVER) && by_hand(2300));
        for (unsigned i = 0; i < at; i++) {
            moment();
        }
        CHECK(by_hand(0) == (at > 6u));
        const bool off = by_hand(0);
        power_cut();
        kvs_slow = 0;
        run(3 * 3600);
        CHECK(!off || (by_hand(0) && man(3).ends == BRIDGE_ENDS_NEVER));
        CHECK(off || by_hand(0) || !dev.manual);
    }
}

/* One write for each with a duration, and none when that is over. */
static void test_one_write(void) {
    home(true);
    unsigned n = writes_n();
    for (unsigned i = 0; i < 10u; i++) {
        CHECK(HEAT(2300, 600));
        run(700);
        CHECK(!dev.manual && writes_n() == n + i + 1u && kept() == 0);
    }
    /* What is left there goes with the next change of the zone. */
    CHECK(noted() == 1);
    dial(2000);
    run(3);
    CHECK(noted() == 0 && no_time == false);
    /* Off by hand before, and off again: the same. */
    home(true);
    dial(0);
    run(5);
    n = writes_n();
    CHECK(HEAT(2300, 600));
    run(700);
    CHECK(by_hand(0) && writes_n() == n + 1u);
    /* No schedule: on again as before. */
    home(false);
    n = writes_n();
    CHECK(HEAT(2300, 600));
    run(700);
    CHECK(by_hand(2000) && writes_n() == n + 1u);
    /* Stopped early that is written, and also once a device does not hear the end. */
    home(true);
    n = writes_n();
    CHECK(HEAT(2300, 600));
    run(5);
    CHECK(bridge_manual_end(3));
    run(5);
    CHECK(!dev.manual && writes_n() <= n + 2u);
    n = writes_n();
    CHECK(HEAT(2300, 600));
    run(5);
    dev.away = true;
    run(640);
    CHECK(writes_n() == n + 1u);
    run(30);
    CHECK(writes_n() == n + 2u && noted() == 1);
}

/* The zone goes, and another one comes in its place. */
static void test_zone_gone(void) {
    home(true);
    CHECK(HEAT(2300, 3600));
    run(5);
    CHECK_EQ(kept(), 1);
    zone_reset();
    exchange_reset();
    run(3);
    CHECK(no_change(3) && kept() == 0);
    CHECK(!HEAT(2300, 3600) && !bridge_manual_end(3));
}

/* Anything in any order. In the end the device is on what the bridge has, and no duration is left
 * once it was over and the device in reach for long enough. */
static uint32_t seed;
static unsigned any(unsigned n) {
    seed = seed * 1103515245u + 12345u;
    return (seed >> 16) % n;
}
static void test_random(void) {
    static const uint32_t ENDS[] = {
        BRIDGE_ENDS_NEXT, BRIDGE_ENDS_NEVER, 60, 1800, 5400, BRIDGE_ENDS_DEFAULT};
    for (unsigned round = 0; round < 12u; round++) {
        seed = round;
        home(any(4) != 0);
        memcpy(kvs_flash, &kvs, sizeof kvs);
        for (unsigned i = 0; i < 25u; i++) {
            const uint32_t ends = ENDS[any(6)];
            switch (any(9)) {
                case 0:
                case 1:
                    (void)cmd_at_once(3, BRIDGE_COMMAND_TARGET, 1800 + (int)any(5) * 100, ends);
                    break;
                case 2:
                    (void)cmd_at_once(3, BRIDGE_COMMAND_MODE, 0, ends);
                    break;
                case 3:
                    dial((int16_t)(any(3) != 0 ? 1800 + (int)any(5) * 100 : 0));
                    break;
                case 4:
                    if (any(2) != 0) {
                        dev.away = true;
                    } else if (dev.away) {
                        dev.away = false;
                        device_tells(); /* as a device does that was not heard */
                    }
                    break;
                case 5:
                    if (any(2) != 0) {
                        restart();
                    } else {
                        power_cut();
                    }
                    break;
                case 6:
                    (void)cmd_at_once(3, BRIDGE_COMMAND_RESUME, 0, BRIDGE_ENDS_DEFAULT);
                    break;
                case 7:
                    (void)schedule_ends_set(3, ENDS[any(5)]);
                    break;
                default:
                    if (any(3) == 0) {
                        (void)(any(2) ? set(3, USUAL, 2) : schedule_clear(3));
                    }
                    break;
            }
            kvs_slow = any(4) == 0 ? any(14) : 0; /* 10 is a second */
            if (any(4) == 0) {
                for (unsigned left = any(9); left > 0; left--) {
                    moment();
                }
            } else {
                run(1u + any(any(3) ? 40 : 4000));
                memcpy(kvs_flash, &kvs, sizeof kvs); /* the others are written by then too */
            }
        }
        kvs_slow        = 0;
        const bool told = !dev.away;
        dev.away        = false;
        if (!told) {
            device_tells();
        }
        run(3 * 3600);
        struct bridge_manual      m;
        const bool                by = bridge_manual_get(3, &m);
        const struct bridge_zone *z  = bridge_zone_get(3);
        uint32_t                  left;
        CHECK(!by || (!m.is_over && m.ends != 1u));
        CHECK(by == dev.manual && z->heat == (dev.manual ? dev.on : dev.power));
        CHECK(!z->heat || z->target_c100 == (dev.manual ? dev.c100 : dev.program));
        /* Only the default's can be left: it begins with a dial, not here. */
        CHECK(!by || m.ends == BRIDGE_ENDS_NEVER || m.ends == BRIDGE_ENDS_NEXT || m.left_s != 0);
        if (by && m.ends != BRIDGE_ENDS_NEVER && m.ends != BRIDGE_ENDS_NEXT) {
            CHECK(!m.own && schedule_ends_get(3, &left) == SCHEDULE_OK && left == m.ends);
        }
        /* A device is on one that ends by itself only if the bridge knows its end. */
        CHECK(!dev.manual || !dev.timed || (by && (m.left_s != 0 || m.ends == BRIDGE_ENDS_NEXT)));
        /* What stays until it is cancelled does so over a restart as well. */
        if (by && m.ends == BRIDGE_ENDS_NEVER) {
            const bool    on   = dev.on;
            const int16_t c100 = dev.c100;
            restart();
            run(2 * 3600);
            CHECK(dev.manual && dev.on == on && (!on || dev.c100 == c100));
        }
        if (t_failed != 0) {
            printf("round %u\n", round);
            return;
        }
    }
}

int main(void) {
    test_duration();
    test_own_and_default();
    test_latest();
    test_off_before();
    test_no_schedule();
    test_water();
    test_away_device();
    test_second_lost();
    test_third_lost();
    test_no_time();
    test_restarts();
    test_restart_before();
    test_water_changes();
    test_end_or_command();
    test_default_changes();
    test_default_kept();
    test_writes();
    test_power_cuts();
    test_written_first();
    test_shared_writes();
    test_device_knows();
    test_one_write();
    test_until_next();
    test_before();
    test_stands_again();
    test_limit_holds();
    test_default_duration();
    test_replaced();
    test_none_left();
    test_on_then_boost();
    test_off_kept();
    test_zone_gone();
    test_random();
    return TEST_REPORT("test_manual");
}
