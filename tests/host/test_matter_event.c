/* Events over Matter: what an app is told of what happened. Each test runs in a process of its own:
 * test_matter_event [name's start]. */
#define WEEK_MAIN week_main
#include "test_matter_week.c"

/* --- What an app hears --------------------------------------------------------------------- */
#define GONE (-1)
static struct heard {
    uint32_t number, cluster, id;
    uint16_t endpoint;
    unsigned priority, status; /* of one that it cannot have */
    uint64_t at;
    struct {
        int      type; /* GONE: not there */
        uint64_t value;
    } f[5]; /* of the boost, or of the event */
    uint64_t app;
} heard[100];
static unsigned heard_n;

static void fields_in(const struct mt_reader *at, struct heard *h) {
    struct mt_reader r, in;
    CHECK(mt_enter(at, &r));
    while (mt_next(&r)) {
        if (r.type == MT_STRUCT) {
            CHECK(mt_enter(&r, &in) && r.tag == 0);
            while (mt_next(&in)) {
                CHECK(in.tag >= 0 && in.tag < 5);
                h->f[in.tag].type  = in.type;
                h->f[in.tag].value = in.value;
            }
            CHECK(!in.bad);
        } else if (r.tag == 254) {
            h->app = r.value;
        } else {
            CHECK(r.tag >= 0 && r.tag < 5);
            h->f[r.tag].type  = r.type;
            h->f[r.tag].value = r.value;
        }
    }
    CHECK(!r.bad);
}
static void take_events(const struct mt_reader *list) {
    struct mt_reader r, one, in, x;
    CHECK(list->type == MT_ARRAY && mt_enter(list, &r));
    while (mt_next(&r)) {
        CHECK(heard_n < sizeof heard / sizeof heard[0]);
        struct heard *h = &heard[heard_n++];
        memset(h, 0, sizeof *h);
        for (unsigned i = 0; i < 5u; i++) {
            h->f[i].type = GONE;
        }
        CHECK(r.type == MT_STRUCT && mt_enter(&r, &one) && mt_next(&one) && one.tag <= 1);
        CHECK(mt_enter(&one, &in));
        while (mt_next(&in)) {
            if (in.tag == 0) {
                CHECK(in.type == MT_LIST && mt_enter(&in, &x));
                CHECK(mt_next(&x) && x.tag == 1);
                h->endpoint = (uint16_t)x.value;
                CHECK(mt_next(&x) && x.tag == 2);
                h->cluster = (uint32_t)x.value;
                CHECK(mt_next(&x) && x.tag == 3);
                h->id = (uint32_t)x.value;
                CHECK(!mt_next(&x) && !x.bad);
            } else if (one.tag == 0) {
                CHECK(in.tag == 1 && mt_enter(&in, &x) && mt_next(&x) && x.tag == 0);
                h->status = (unsigned)x.value;
            } else if (in.tag == 1) {
                h->number = (uint32_t)in.value;
            } else if (in.tag == 2) {
                h->priority = (unsigned)in.value;
            } else if (in.tag == 4) {
                h->at = in.value;
            } else {
                CHECK_EQ(in.tag, 7);
                fields_in(&in, h);
            }
        }
        CHECK(!in.bad && !mt_next(&one));
    }
    CHECK(!r.bad && heard_n != 0u);
}

struct ask {
    uint16_t endpoint;
    uint32_t cluster, id;
};
#define ALL ((struct ask){MT_ANY_EP, MT_ANY, MT_ANY})

/* The message that asks for them: a read, or a subscription. */
static uint8_t asked[300];
static size_t
ask_put(bool subscribes, const struct ask *a, unsigned n, long from, bool attributes) {
    struct mt_writer w;
    unsigned         t = subscribes ? 3u : 0u;
    mt_writer_init(&w, asked, sizeof asked);
    mt_put_start(&w, MT_ANON, MT_STRUCT);
    if (subscribes) {
        mt_put_bool(&w, 0, false);
        mt_put_uint(&w, 1, 0);
        mt_put_uint(&w, 2, 60);
    }
    if (attributes) {
        mt_put_start(&w, (int)t, MT_ARRAY);
        put_path(&w, MT_ANON, MT_ANY_EP, MT_ANY, MT_ANY);
        mt_put_end(&w);
    }
    mt_put_start(&w, (int)t + 1, MT_ARRAY);
    for (unsigned i = 0; i < n; i++) {
        mt_put_start(&w, MT_ANON, MT_LIST);
        if (a[i].endpoint != MT_ANY_EP) {
            mt_put_uint(&w, 1, a[i].endpoint);
        }
        if (a[i].cluster != MT_ANY) {
            mt_put_uint(&w, 2, a[i].cluster);
        }
        if (a[i].id != MT_ANY) {
            mt_put_uint(&w, 3, a[i].id);
        }
        mt_put_bool(&w, 4, i % 2u == 0u);
        mt_put_end(&w);
    }
    mt_put_end(&w);
    if (from >= 0) {
        mt_put_start(&w, (int)t + 2, MT_ARRAY);
        mt_put_start(&w, MT_ANON, MT_STRUCT);
        mt_put_uint(&w, 1, (uint64_t)from);
        mt_put_end(&w);
        mt_put_end(&w);
    }
    mt_put_bool(&w, subscribes ? 7 : 3, false);
    mt_put_uint(&w, 255, 12);
    mt_put_end(&w);
    CHECK(!w.full);
    return w.n;
}
/* The attributes that came with them. */
static unsigned read_events_of(const struct ask *a, unsigned n, long from, bool attributes) {
    size_t         op, len = ask_put(false, a, n, from, attributes);
    unsigned       count = 0;
    bool           more  = true, quiet;
    uint32_t       id;
    const uint8_t *p = say(true, true, 1, 2, asked, len, &op);
    heard_n = refused = chunks = 0;
    facts_n                    = 0;
    while (more) {
        CHECK(p != NULL && op == 5u);
        chunks++;
        count += collect(p, message_n, &more, &id, &quiet);
        CHECK(quiet == !more);
        if (more) {
            p = say(true, false, 1, 1, all_right, sizeof all_right, &op);
        }
    }
    thanks(true);
    return count;
}
static void read_events(struct ask a, long from) {
    CHECK_EQ(read_events_of(&a, 1, from, false), 0);
}
static bool subscribe_events(struct ask a, long from, bool attributes) {
    size_t         op, len = ask_put(true, &a, 1, from, attributes);
    bool           more = true, quiet;
    uint32_t       id;
    const uint8_t *p = say(true, true, 1, 3, asked, len, &op);
    heard_n = facts_n = 0;
    while (p != NULL && op == 5u) {
        (void)collect(p, message_n, &more, &id, &quiet);
        CHECK(!quiet);
        p = say(true, false, 1, 1, all_right, sizeof all_right, &op);
    }
    thanks(true);
    return p != NULL && op == 4u && !more;
}
/* What is told within so many seconds. */
static unsigned told_in(unsigned seconds) {
    heard_n = 0;
    water_waits(seconds);
    return heard_n;
}
static bool is(unsigned i, uint16_t endpoint, uint32_t cluster, uint32_t id) {
    return i < heard_n && heard[i].endpoint == endpoint && heard[i].cluster == cluster
           && heard[i].id == id && heard[i].status == 0u;
}
/* Its only event, or its only boost, has this field and no other but the first. */
static bool has(unsigned i, unsigned field, uint64_t what) {
    return i < heard_n && heard[i].f[field].type != GONE && heard[i].f[field].value == what;
}
static bool has_no(unsigned i, unsigned field) {
    return i < heard_n && heard[i].f[field].type == GONE;
}

static void begins(void) {
    start_anew();
    window_open();
    pair_and_connect();
    events_in = take_events;
}
static void hot_water(void) {
    begins();
    CHECK(home_do("water off"));
    settle();
    CHECK(read_all(MT_ANY_EP, ABOUT, MT_ANY) > 0u);
    W = named("Hot water");
    CHECK(W != 0u);
}

/* --- The tests ------------------------------------------------------------------------------ */
/* Why and when it started, with numbers that go on after a restart. */
static void starts(void) {
    begins();
    uint32_t last = 0;
    for (unsigned i = 0; i < 4u; i++) {
        read_events((struct ask){0, MT_ANY, MT_ANY}, -1);
        unsigned at = i == 0u ? 0u : heard_n - 2u;
        CHECK(is(at, 0, 0x28, 0) && has(at, 0, 1) && heard[at].priority == 2u);
        CHECK(is(at + 1u, 0, 0x33, 3) && has(at + 1u, 0, MATTER_BOOT_POWER));
        CHECK(heard[at + 1u].priority == 2u && heard[at + 1u].number == heard[at].number + 1u);
        CHECK(heard[at].at <= now);
        CHECK(i == 0u || heard[at].number > last);
        last = heard[heard_n - 1u].number;
        if (i == 2u) { /* many, which the flash has to follow */
            for (unsigned k = 0; k < 200u; k++) {
                CHECK(home_do(k % 2u == 0u ? "quiet 2" : "heard 2"));
                settle();
            }
            read_events(ALL, -1);
            CHECK_EQ(heard_n, 16);
            CHECK(heard[15].number > last + 200u);
            last = heard[15].number;
        }
        restart();
        CHECK(connect(true));
    }
}

/* As the official test of a water heater: it asks for this cluster's events and boosts. */
static void boosts(void) {
    hot_water();
    CHECK(subscribe_events((struct ask){W, BOOST, MT_ANY}, -1, false));
    CHECK_EQ(heard_n, 0);
    CHECK_EQ(told_in(5), 0);
    CHECK_EQ(boost(W, 600), 0);
    CHECK_EQ(told_in(3), 1);
    CHECK(is(0, W, BOOST, 0) && has(0, 0, 600) && heard[0].priority == 1u);
    CHECK(has_no(0, 1) && has_no(0, 2) && has_no(0, 3) && has_no(0, 4));
    uint32_t number = heard[0].number;
    /* All that an app can say with it. A boost in a boost is one more, with its own temperature. */
    CHECK(home_do("water wired 71"));
    (void)told_in(3);
    for (unsigned i = 0; i < 4u; i++) {
        struct mt_writer w = start_fields();
        mt_put_start(&w, 0, MT_STRUCT);
        mt_put_uint(&w, 0, 700u + i);
        mt_put_bool(&w, 1, i % 2u != 0u);
        mt_put_bool(&w, 2, i >= 2u);
        mt_put_int(&w, 3, 6200 + 100 * (int)i);
        mt_put_end(&w);
        CHECK_EQ(command_at(W, BOOST, 0, fields_of, w.n).status, 0);
        CHECK_EQ(told_in(3), 1);
        CHECK(is(0, W, BOOST, 0) && has(0, 0, 700u + i) && has(0, 1, i % 2u != 0u)
              && has(0, 2, i >= 2u) && has(0, 3, 6200u + 100u * i) && heard[0].number == ++number);
    }
    CHECK_EQ(boost(W, 0), MT_S_CONSTRAINT); /* refused, so there is none */
    CHECK_EQ(told_in(3), 0);
    /* Each way that one ends, and each is told of once. */
    for (unsigned way = 0; way < 6u; way++) {
        CHECK_EQ(boost(W, way == 0u ? 20 : 600), 0);
        CHECK(told_in(3) == 1u && is(0, W, BOOST, 0));
        heard_n = 0;
        switch (way) {
            case 0:
                water_waits(17);
                break;
            case 1:
                CHECK_EQ(boost_stop(W), 0);
                break;
            case 2:
                CHECK_EQ(turn(W, false), 0);
                break;
            case 3:
                CHECK_EQ(mode(W, WATER_MANUAL), 0);
                break;
            case 4:
                CHECK(home_do("water off")); /* at its device */
                break;
            default:
                CHECK(home_do("water none"));
                break;
        }
        water_waits(20);
        CHECK(heard_n == 1u && is(0, W, BOOST, 1));
        CHECK(has_no(0, 0) && heard[0].priority == 1u);
        CHECK(way != 3u || turn(W, false) == 0u);
        heard_n = 0;
    }
    CHECK(home_do("water off"));
    CHECK_EQ(boost_stop(W), 0); /* of none */
    CHECK_EQ(told_in(3), 0);
    /* One that the page or a program began. */
    CHECK(bridge_command_ends_send(0, BRIDGE_COMMAND_TARGET, 5800, 60));
    CHECK_EQ(told_in(3), 1);
    CHECK(is(0, W, BOOST, 0) && has(0, 0, 60) && has(0, 3, 5800));
    heard_n = 0;
    water_waits(62);
    CHECK(heard_n == 1u && is(0, W, BOOST, 1));
    heard_n = 0;
    /* A power cut in one, which goes on after it: its end is told of, and it is no new one. */
    CHECK_EQ(boost(W, 600), 0);
    CHECK_EQ(told_in(3), 1);
    number = heard[0].number;
    restart();
    CHECK(connect(true)
          && subscribe_events((struct ask){W, BOOST, MT_ANY}, (long)number + 1, false));
    water_waits(20);
    CHECK_EQ(heard_n, 0);
    water_waits(600);
    CHECK(heard_n == 1u && is(0, W, BOOST, 1) && heard[0].number > number);
    /* The device speaks at any moment after it, and the power can be off for longer than that. */
    CHECK(home_do("water plan off"));
    for (unsigned way = 0; way < 12u; way++) {
        const bool over = way >= 10u;
        CHECK_EQ(boost(W, 600), 0);
        (void)told_in(3);
        number = heard[heard_n - 1u].number;
        now += over ? 700000u : 0u;
        home_unknown    = true;
        home_flash_slow = way % 3u == 2u ? UINT32_MAX : 0u; /* the schedules are read late */
        restart();
        CHECK(connect(true)
              && subscribe_events((struct ask){W, BOOST, MT_ANY}, (long)number + 1, false));
        water_waits(3);
        for (unsigned i = 0; i < way; i++) {
            now += 100u;
            settle();
        }
        CHECK_EQ(heard_n, 0);
        home_unknown = false;
        if (home_flash_slow != 0u) {
            water_waits(20);
            CHECK(heard_n == 0u && !boost_there());
            home_flash_slow = 0;
        } else {
            CHECK(over || boost_there());
        }
        water_waits(20);
        CHECK_EQ(heard_n, over ? 1 : 0);
        CHECK_EQ(boost_stop(W), 0);
        water_waits(20);
        CHECK(heard_n == 1u && is(0, W, BOOST, 1) && !bridge_hot_water_get()->on);
    }
}

/* Stopped after a restart, before its device has spoken: told at once, and once, also if another
 * restart comes first. */
static void stopped_early(void) {
    hot_water();
    CHECK(home_do("water plan off"));
    for (unsigned way = 0; way < 4u; way++) {
        CHECK_EQ(boost(W, 600), 0);
        (void)told_in(3);
        uint32_t number = 0;
        read_events((struct ask){W, BOOST, MT_ANY}, -1);
        number       = heard[heard_n - 1u].number;
        home_unknown = true;
        restart();
        CHECK(connect(true)
              && subscribe_events((struct ask){W, BOOST, MT_ANY}, (long)number + 1, false));
        water_waits(3);
        CHECK_EQ(heard_n, 0);
        if (way % 2u == 0u) {
            CHECK_EQ(boost_stop(W), 0);
        } else {
            CHECK(bridge_manual_end(0)); /* on the page */
        }
        water_waits(3);
        CHECK(heard_n == 1u && is(0, W, BOOST, 1));
        if (way >= 2u) {
            number = heard[0].number;
            restart();
            CHECK(connect(true)
                  && subscribe_events((struct ask){W, BOOST, MT_ANY}, (long)number + 1, false));
        }
        home_unknown = false;
        water_waits(20);
        CHECK(heard_n == (way >= 2u ? 0u : 1u) && !bridge_hot_water_get()->on && !boost_there());
    }
}

/* The end that has to be sent again, as it got lost, is one end. */
static void lost_end(void) {
    hot_water();
    CHECK(subscribe_events((struct ask){W, BOOST, MT_ANY}, -1, false));
    CHECK_EQ(boost(W, 20), 0);
    CHECK(home_do("water gets nothing"));
    water_waits(900);
    CHECK(home_do("water gets all") && home_do("water says"));
    water_waits(620);
    CHECK(!bridge_hot_water_get()->on && !boost_there());
    CHECK(heard_n == 2u && is(0, W, BOOST, 0) && is(1, W, BOOST, 1));
    /* Also if there is a restart before the device has it. */
    CHECK_EQ(boost(W, 20), 0);
    water_waits(3);
    CHECK(home_do("water gets nothing"));
    water_waits(300);
    const uint32_t number = heard[heard_n - 1u].number;
    CHECK(heard_n == 4u && is(3, W, BOOST, 1));
    restart();
    CHECK(connect(true)
          && subscribe_events((struct ask){W, BOOST, MT_ANY}, (long)number + 1, false));
    CHECK(home_do("water gets all") && home_do("water says"));
    water_waits(900);
    CHECK(heard_n == 0u && !bridge_hot_water_get()->on && !boost_there());
}

/* No event is told before the flash has a number above it, also if more come during a writing. */
static bool numbers_are_kept(void) {
    return get_le(records[MT_APPS][0].p + 5, 4) >= mt_event_end();
}
static void written_late(void) {
    begins();
    for (unsigned k = 0; k < 400u; k++) {
        CHECK(home_do(k % 2u == 0u ? "quiet 2" : "heard 2"));
        busy = k % 7u == 0u ? 0u : UINT32_MAX;
        settle();
        CHECK(numbers_are_kept());
        now += 60000; /* it may write again */
    }
    busy = 0;
    settle();
    CHECK(numbers_are_kept());
    /* An event that no app asked for keeps no subscription busy. */
    CHECK(connect(true) && subscribe_events((struct ask){0, 0x28, 0}, -1, false));
    CHECK(home_do("quiet 2"));
    CHECK_EQ(told_in(3), 0);
    unsigned subs = 0;
    for (unsigned i = 0; i < MT_SUBS; i++) {
        subs += mt_subs[i].used;
        CHECK(!mt_subs[i].used || mt_subs[i].event == mt_event_end());
    }
    CHECK_EQ(subs, 1);
}

/* A new device waits for its endpoint while the flash fails, and is quiet meanwhile. */
static void waits_for_endpoint(void) {
    begins();
    broken = true;
    char line[40];
    for (unsigned k = 0; k < 50u; k++) {
        snprintf(line, sizeof line, "serial 2 RU%010u", k);
        CHECK(home_do("leave 2"));
        settle();
        CHECK(home_do("wall 2 2") && home_do(line));
        now += 1100;
        settle();
    }
    facts_n = 0;
    CHECK(read_all(MT_ANY_EP, ABOUT, 5) > 0u && named("Kitchen wall thermostat") == 0u);
    CHECK(home_do("quiet 2"));
    settle();
    CHECK(home_do("heard 2"));
    settle();
    CHECK(home_do("quiet 2"));
    broken = false;
    now += 10000;
    settle();
    CHECK(connect(true));
    CHECK(read_all(MT_ANY_EP, ABOUT, 5) > 0u);
    uint16_t wall = named("Kitchen wall thermostat");
    CHECK(wall != 0u);
    read_events(ALL, -1);
    CHECK(heard_n > 0u);
    for (unsigned i = 0; i < heard_n; i++) {
        CHECK(heard[i].endpoint != MT_ANY_EP && heard[i].endpoint != wall);
    }
    CHECK(home_do("heard 2"));
    settle();
    read_events((struct ask){wall, ABOUT, 3}, -1);
    CHECK(heard_n == 1u && has(0, 0, 1));
}

/* The flash does not take it, or takes its time: a boost that did not begin has no events, and
 * no event is told whose number could come again. */
static void flash(void) {
    hot_water();
    CHECK(subscribe_events(ALL, -1, false));
    (void)told_in(3);
    home_refuse = true;
    CHECK(boost(W, 600) != 0u);
    CHECK_EQ(told_in(3), 0);
    home_refuse = false;
    broken      = true;
    unsigned n  = 0;
    for (unsigned k = 0; k < 80u; k++) {
        CHECK(home_do(k % 2u == 0u ? "quiet 2" : "heard 2"));
        n += told_in(1);
    }
    CHECK(n >= 30u && n <= 64u);
    n = told_in(3);
    CHECK_EQ(n, 0);
    broken = false;
    CHECK_EQ(told_in(20), 16); /* the last ones */
    CHECK(has(15, 0, 1));
    uint32_t last = heard[15].number;
    /* The power goes at any time after an event was told. */
    for (unsigned k = 0; k < 150u; k++) {
        CHECK(home_do(k % 2u == 0u ? "quiet 2" : "heard 2"));
        budget  = k % 3u == 0u ? 0u : UINT32_MAX;
        heard_n = 0;
        (void)hear(200);
        if (heard_n != 0u) {
            CHECK(heard[0].number > last);
            last = heard[heard_n - 1u].number;
        }
        if (k % 10u == 9u) {
            budget = UINT32_MAX;
            restart();
            CHECK(connect(true) && subscribe_events(ALL, (long)last + 1, false));
            CHECK(heard_n >= 2u && heard[0].number > last);
            last = heard[heard_n - 1u].number;
        }
        budget = UINT32_MAX;
    }
    /* An app that boosts all the time does not wear the flash out. */
    CHECK_EQ(boost(W, 600), 0);
    unsigned writes = 0;
    uint8_t  was[8];
    for (unsigned k = 0; k < 4000u; k++) {
        memcpy(was, records[MT_APPS][0].p, sizeof was);
        CHECK_EQ(boost(W, 600), 0);
        news.n = 0;
        writes += memcmp(was, records[MT_APPS][0].p, sizeof was) != 0;
    }
    CHECK(writes <= 21u);
}

/* What can no longer be reached. */
static void reach(void) {
    begins();
    CHECK(read_all(MT_ANY_EP, ABOUT, MT_ANY) > 0u);
    uint16_t trv = named("Lounge TRV"), wall = named("Kitchen wall thermostat");
    CHECK(trv != 0u && wall != 0u);
    CHECK(subscribe_events((struct ask){MT_ANY_EP, ABOUT, 3}, -1, true));
    CHECK_EQ(heard_n, 0); /* what is there from the start is no news */
    (void)told_in(3);
    CHECK(home_do("quiet 1"));
    CHECK_EQ(told_in(3), 1);
    CHECK(is(0, trv, ABOUT, 3) && has(0, 0, 0) && heard[0].priority == 1u);
    CHECK(home_do("quiet 3"));
    CHECK_EQ(told_in(3), 2); /* and with it the zone */
    CHECK(has(0, 0, 0) && has(1, 0, 0) && (heard[0].endpoint == 2u || heard[1].endpoint == 2u));
    CHECK(home_do("heard 1"));
    CHECK_EQ(told_in(3), 2);
    CHECK(has(0, 0, 1) && has(1, 0, 1));
    CHECK(home_do("heard 3"));
    CHECK_EQ(told_in(3), 1);
    /* One that comes, also in the place of one that was quiet, is no news. */
    CHECK(home_do("quiet 2"));
    CHECK(told_in(3) >= 1u && has(0, 0, 0));
    CHECK(home_do("leave 2"));
    CHECK_EQ(told_in(3), 0);
    CHECK(home_do("wall 2 2") && home_do("serial 2 RU9999999999") && home_do("valve 9 1")
          && home_do("serial 9 VA9999999999"));
    CHECK_EQ(told_in(3), 0);
    CHECK(home_do("quiet 9"));
    CHECK_EQ(told_in(3), 1);
}

/* Who changed who may do what. Only that app's owner hears of it. */
static void rules(void) {
    begins();
    struct ask rule = {0, 0x1F, 0};
    uint8_t    mine = mt_apps[0].index;
    read_events(rule, -1);
    CHECK(heard_n == 1u && is(0, 0, 0x1F, 0) && heard[0].app == mine && has(0, 3, 1));
    CHECK(heard[0].f[1].type == MT_NULL && has(0, 2, 0)); /* by the setup code */
    long from = (long)heard[0].number + 1;
    CHECK_EQ(write_rules(3, MT_OPERATE, 0x77, 2), 0);
    read_events(rule, from);
    CHECK_EQ(heard_n, 2);
    for (unsigned i = 0; i < 2u; i++) {
        CHECK(has(i, 1, OURS) && heard[i].f[2].type == MT_NULL && has(i, 3, 1)
              && heard[i].f[4].type == MT_NULL && heard[i].app == mine);
    }
    from = (long)heard[1].number + 1;
    CHECK_EQ(write_rules(3, MT_OPERATE, 0x77, 2), 0); /* the same */
    read_events(rule, from);
    CHECK_EQ(heard_n, 0);
    CHECK_EQ(write_rules(2, MT_VIEW, 0x77, 2), 0);
    read_events(rule, from);
    CHECK(heard_n == 2u && has(0, 3, 0) && has(1, 3, 2));
    /* Another app has its own alone, whether it asks for all apps or not. */
    pair_another(4321, 1);
    read_events(ALL, -1);
    unsigned n = 0;
    for (unsigned i = 0; i < heard_n; i++) {
        n += heard[i].cluster == 0x1Fu;
        CHECK(heard[i].cluster != 0x1Fu || heard[i].app == mt_apps[1].index);
    }
    CHECK_EQ(n, 1);
    be(0);
    read_events(rule, -1);
    CHECK_EQ(heard_n, 5);
    /* One that does not manage sees the others, and hears why it cannot have these. */
    struct mt_rule was       = mt_rules[0][0];
    mt_rules[0][0].privilege = MT_MANAGE;
    read_events(ALL, -1);
    CHECK_EQ(heard_n, 2);
    CHECK(heard[0].cluster == 0x28u && heard[1].cluster == 0x33u);
    read_events(rule, -1);
    CHECK(heard_n == 1u && heard[0].status == MT_S_DENIED);
    mt_rules[0][0] = was;
    /* The next app in its place does not get the old one's. */
    mt_app_remove(1);
    settle();
    pair_another(4321, 2);
    read_events(rule, -1);
    CHECK(heard_n == 1u && heard[0].app == mt_apps[1].index);
}

/* From a number on, and not one twice, whatever goes with them. */
static void numbers(void) {
    begins();
    for (unsigned k = 0; k < 30u; k++) {
        CHECK(home_do(k % 2u == 0u ? "quiet 2" : "heard 2"));
        settle();
    }
    unsigned all = read_all(MT_ANY_EP, MT_ANY, MT_ANY);
    read_events(ALL, -1);
    CHECK_EQ(heard_n, 16);
    uint32_t last = heard[15].number;
    for (unsigned i = 0; i < 16u; i++) {
        CHECK_EQ(heard[i].number, last - 15u + i);
    }
    struct ask twice[] = {ALL, ALL, {MT_ANY_EP, ABOUT, 3}};
    CHECK_EQ(read_events_of(twice, 3, -1, true), all);
    CHECK(heard_n == 16u && chunks > 3u);
    for (unsigned i = 0; i < 16u; i++) {
        CHECK_EQ(heard[i].number, last - 15u + i);
    }
    for (unsigned i = 0; i < 17u; i++) {
        read_events(ALL, (long)(last - 15u + i));
        CHECK(heard_n == 16u - i && (i == 16u || heard[0].number == last - 15u + i));
    }
    read_events(ALL, 0x100000000L);
    CHECK_EQ(heard_n, 0);
    /* A subscription that begins at one, and what comes while its reports go out. */
    CHECK(subscribe_events(ALL, (long)last - 2, true));
    CHECK(heard_n == 3u && heard[0].number == last - 2u);
    for (unsigned k = 0; k < 40u; k++) {
        CHECK(home_do(k % 2u == 0u ? "quiet 2" : "heard 2"));
        settle();
        heard_n = 0;
        if (k % 2u != 0u) {
            water_waits(1);
            CHECK_EQ(heard_n, 4); /* it is the only one in its zone */
            for (unsigned i = 0; i < 4u; i++) {
                CHECK_EQ(heard[i].number, ++last);
            }
        }
    }
    CHECK(connect(true)); /* the end of that subscription */
}

/* By their full path, those that are not there. */
static void refusals(void) {
    hot_water();
    struct ask a[] = {{99, BOOST, 0},
                      {W, 0x201, 0},
                      {2, BOOST, 0},
                      {W, BOOST, 2},
                      {W, BOOST, 0},
                      {99, MT_ANY, MT_ANY},
                      {W, BOOST, MT_ANY},
                      {0, 0x3E, 0},
                      {MT_ANY_EP, 0x999, 7}};
    CHECK_EQ(read_events_of(a, 9, -1, false), 0);
    CHECK_EQ(heard_n, 5);
    static const unsigned why[] = {
        MT_S_NO_ENDPOINT, MT_S_NO_EVENT, MT_S_NO_CLUSTER, MT_S_NO_EVENT, MT_S_NO_EVENT};
    for (unsigned i = 0; i < 5u; i++) {
        CHECK_EQ(heard[i].status, why[i]);
    }
    CHECK(heard[1].endpoint == W && heard[1].cluster == 0x201u && heard[1].id == 0u);
    CHECK(heard[4].cluster == 0x3Eu);
    /* A subscription hears of it once. */
    CHECK(subscribe_events(a[0], -1, false));
    CHECK(heard_n == 1u && heard[0].status == MT_S_NO_ENDPOINT);
    CHECK(home_do("quiet 2"));
    CHECK_EQ(told_in(70), 0); /* also not with the report that only says that it is there */
    /* Words that make no sense. */
    size_t op, n = ask_put(false, a, 1, 5, false);
    for (unsigned i = 0; i < 2u; i++) {
        uint8_t bad[300];
        memcpy(bad, asked, n);
        if (i == 0u) {
            uint8_t *at = memmem(bad, n, "\x24\x01\x05", 3); /* the number, now a truth */
            CHECK(at != NULL);
            at[0] = 0x29;
            memmove(at + 2, at + 3, n - (size_t)(at + 3 - bad));
        } else {
            uint8_t *at = memmem(bad, n, "\x24\x01\x63", 3); /* the endpoint, as another kind */
            CHECK(at != NULL);
            at[0] = 0x20; /* a signed number */
        }
        const uint8_t *p = say(true, true, 1, 2, bad, n - (i == 0u), &op);
        CHECK(p != NULL && op == 1u);
        thanks(true);
    }
}

static const struct {
    const char *name;
    void (*run)(void);
} event_tests[] = {
    T(starts),
    T(boosts),
    T(stopped_early),
    T(lost_end),
    T(flash),
    T(written_late),
    T(waits_for_endpoint),
    T(reach),
    T(rules),
    T(numbers),
    T(refusals),
};

#ifndef EVENT_MAIN
#define EVENT_MAIN main
#endif
int EVENT_MAIN(int argc, char **argv);
int EVENT_MAIN(int argc, char **argv) {
    int      bad     = 0, status;
    unsigned running = 0;
    for (unsigned i = 0; i < sizeof event_tests / sizeof event_tests[0]; i++) {
        if (argc > 1 && strncmp(argv[1], event_tests[i].name, strlen(argv[1])) != 0) {
            continue;
        }
        if (running == 4u) {
            (void)wait(&status);
            bad += status != 0;
            running--;
        }
        fflush(stdout);
        if (fork() == 0) {
            setvbuf(stdout, NULL, _IOLBF, 0);
            alarm(120);
            remember();
            matter_init(now);
            event_tests[i].run();
            _exit(TEST_REPORT(event_tests[i].name) != 0);
        }
        running++;
    }
    for (; running != 0u; running--) {
        (void)wait(&status);
        bad += status != 0;
    }
    return bad != 0;
}
