/* Weekly schedules over Matter: an app reads, makes, changes and removes a zone's week, over the
 * framework's own schedules on a pretend flash (matter/home.c). What a week means is worked out
 * here a second time, minute by minute, and never with the code under test. Each test runs in a
 * process of its own: test_matter_week [name's start]. */
#define MATTER_MAIN matter_main
#include "test_matter.c"

#include "board_interface.h"
#include "coordinator/schedule.h"

#define MINUTES (7u * 1440u)
#define OFF     (-1)

struct change {
    uint8_t  days; /* bit 0 Sunday */
    uint16_t minute;
    int32_t  c100; /* or OFF */
};
struct plan {
    unsigned      n;
    struct change c[100];
};

/* What is wrong with a schedule that is sent, beside its changes. */
enum { NOTHING, PRESET_IN_IT, NAMED, COOLS, BUILT_IN, NO_MODE, A_PRESET_OF_ALL };
static unsigned oddity;

/* --- What a week means: the target in each minute from Sunday on, Matter's way ------------ */
static void plan_means(const struct plan *p, int16_t out[MINUTES]) {
    for (unsigned i = 0; i < MINUTES; i++) {
        out[i] = INT16_MIN;
    }
    for (unsigned i = 0; i < p->n; i++) {
        for (unsigned d = 0; d < 7u; d++) {
            if ((p->c[i].days >> d & 1u) != 0u) {
                /* The bridge keeps tenths. */
                out[d * 1440u + p->c[i].minute] =
                    (int16_t)(p->c[i].c100 == OFF ? OFF : (p->c[i].c100 + 5) / 10 * 10);
            }
        }
    }
    int16_t now_is = INT16_MIN;
    for (unsigned i = 0; i < 2u * MINUTES; i++) { /* twice: Sunday goes on from Saturday */
        now_is           = out[i % MINUTES] != INT16_MIN ? out[i % MINUTES] : now_is;
        out[i % MINUTES] = now_is;
    }
}
/* The same for the framework's week, which begins on Monday. */
static void week_means(const uint8_t *w, size_t n, int16_t out[MINUTES]) {
    memset(out, 0x55, MINUTES * sizeof *out);
    for (size_t at = 0; at < n; at += 2u + 3u * w[at + 1u]) {
        for (unsigned d = 0; d < 7u; d++) {
            if ((w[at] >> d & 1u) == 0u) {
                continue;
            }
            for (unsigned i = 0; i < w[at + 1u]; i++) {
                const uint8_t *b    = w + at + 2u + 3u * i;
                uint32_t       v    = b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16;
                int16_t        c100 = (int16_t)(v >> 11 == 0u ? OFF : (int)(v >> 11) * 10);
                for (unsigned m = v & 0x7FFu; m < 1440u; m++) {
                    out[(d + 1u) % 7u * 1440u + m] = c100;
                }
            }
        }
    }
}

/* --- What the app sends ------------------------------------------------------------------- */
static uint8_t made[1500];
static void    put_schedule(struct mt_writer *w, int tag, uint16_t handle, const struct plan *p) {
    uint8_t h[6] = {'w', 'e', 'e', 'k', (uint8_t)(handle >> 8), (uint8_t)handle};
    mt_put_start(w, tag, MT_STRUCT);
    if (handle == 0u) {
        mt_put_null(w, 0);
    } else {
        mt_put_bytes(w, 0, h, sizeof h);
    }
    if (oddity != NO_MODE) {
        mt_put_uint(w, 1, oddity == COOLS ? 3 : 4);
    }
    if (oddity == NAMED) {
        mt_put_string(w, 2, "Winter");
    }
    if (oddity == A_PRESET_OF_ALL) {
        mt_put_bytes(w, 3, "schedule", 8);
    }
    mt_put_start(w, 4, MT_ARRAY);
    for (unsigned i = 0; i < p->n; i++) {
        mt_put_start(w, MT_ANON, MT_STRUCT);
        mt_put_uint(w, 0, p->c[i].days);
        mt_put_uint(w, 1, p->c[i].minute);
        if (i == 0u && oddity == PRESET_IN_IT) {
            mt_put_bytes(w, 2, "schedule", 8);
        } else if (p->c[i].c100 == OFF) {
            mt_put_uint(w, 3, 0);
        } else {
            mt_put_int(w, 5, p->c[i].c100);
        }
        mt_put_end(w);
    }
    mt_put_end(w);
    mt_put_bool(w, 5, oddity == BUILT_IN);
    mt_put_end(w);
}

/* One message of a write: the whole list, or one schedule more in it. */
enum { WHOLE, EMPTY, ONE_MORE };
static unsigned write_part(uint16_t           endpoint,
                           unsigned           part,
                           bool               first,
                           bool               more,
                           uint16_t           handle,
                           const struct plan *p,
                           unsigned           schedules) {
    struct mt_writer w;
    struct mt_reader r, list, one, st;
    size_t           op;
    unsigned         s = 0xFFFF;
    mt_writer_init(&w, made, MATTER_MTU - 60u);
    mt_put_start(&w, MT_ANON, MT_STRUCT);
    mt_put_bool(&w, 0, false);
    mt_put_bool(&w, 1, false);
    mt_put_start(&w, 2, MT_ARRAY);
    mt_put_start(&w, MT_ANON, MT_STRUCT);
    mt_put_start(&w, 1, MT_LIST);
    mt_put_uint(&w, 2, endpoint);
    mt_put_uint(&w, 3, THERMOSTAT);
    mt_put_uint(&w, 4, WEEK);
    if (part == ONE_MORE) {
        mt_put_null(&w, 5);
    }
    mt_put_end(&w);
    if (part == ONE_MORE) {
        put_schedule(&w, 2, handle, p);
    } else {
        mt_put_start(&w, 2, MT_ARRAY);
        for (unsigned i = 0; part == WHOLE && i < schedules; i++) {
            put_schedule(&w, MT_ANON, handle, p);
        }
        mt_put_end(&w);
    }
    mt_put_end(&w);
    mt_put_end(&w);
    mt_put_bool(&w, 3, more);
    mt_put_uint(&w, 255, 12);
    mt_put_end(&w);
    CHECK(!w.full);
    const uint8_t *a = say(true, first, 1, 6, made, w.n, &op);
    if (a == NULL || !mt_open(&r, a, message_n, MT_STRUCT) || !mt_next(&r)) {
        return s;
    }
    if (op == 1u) {
        s = 0x1000u + (unsigned)r.value;
    } else if (op == 7u && mt_enter(&r, &list)) {
        while (mt_next(&list)) {
            CHECK(mt_enter(&list, &one) && mt_next(&one) && one.tag == 0 && mt_next(&one)
                  && mt_enter(&one, &st) && mt_next(&st));
            s = (unsigned)st.value;
        }
    }
    if (!more || s != 0u) {
        thanks(true);
    }
    return s;
}
static bool     in_parts; /* as an app does whose message would be too long */
static unsigned write_week(uint16_t endpoint, uint16_t handle, const struct plan *p) {
    if (!in_parts) {
        return write_part(endpoint, WHOLE, true, false, handle, p, 1);
    }
    unsigned s = write_part(endpoint, EMPTY, true, true, 0, NULL, 0);
    return s != 0u ? s : write_part(endpoint, ONE_MORE, false, false, handle, p, 1);
}

enum { BEGIN, COMMIT, ROLLBACK };
static unsigned timeout_is; /* of the last answer, 0 if there was none */
/* The status of the attribute if the command itself was right. */
static unsigned atomic_of(uint16_t endpoint, unsigned what, unsigned attribute, long ms) {
    uint8_t          m[60];
    struct mt_writer w;
    struct mt_reader list, one;
    mt_writer_init(&w, m, sizeof m);
    mt_put_uint(&w, 0, what);
    mt_put_start(&w, 1, MT_ARRAY);
    mt_put_uint(&w, MT_ANON, attribute);
    mt_put_end(&w);
    if (ms >= 0) {
        mt_put_uint(&w, 2, (uint64_t)ms);
    }
    struct answer a = command_at(endpoint, THERMOSTAT, 0xFE, m, w.n);
    timeout_is      = 0;
    if (a.status != 0u) {
        return a.status;
    }
    CHECK_EQ(a.command, 0xFD);
    CHECK(mt_next(&a.fields) && a.fields.tag == 0);
    unsigned all = (unsigned)a.fields.value;
    CHECK(mt_next(&a.fields) && a.fields.tag == 1 && mt_enter(&a.fields, &list));
    CHECK(mt_next(&list) && mt_enter(&list, &one) && mt_next(&one) && one.value == attribute
          && mt_next(&one));
    unsigned s = (unsigned)one.value;
    CHECK(!mt_next(&list) && (all == 0u) == (s == 0u) && all <= 1u);
    timeout_is = mt_next(&a.fields) ? (unsigned)a.fields.value : 0u;
    return s;
}
static unsigned begin(uint16_t endpoint) {
    return atomic_of(endpoint, BEGIN, WEEK, 30000);
}
static unsigned commit(uint16_t endpoint) {
    return atomic_of(endpoint, COMMIT, WEEK, -1);
}
static unsigned rollback(uint16_t endpoint) {
    return atomic_of(endpoint, ROLLBACK, WEEK, -1);
}
/* All three steps, as the page of an app does; the first status that is not 0. A write that is
 * refused ends the edit. */
static unsigned set_week(uint16_t endpoint, uint16_t handle, const struct plan *p) {
    unsigned s = begin(endpoint);
    if (s != 0u) {
        return s;
    }
    s = write_week(endpoint, handle, p);
    if (s != 0u) {
        CHECK_EQ(rollback(endpoint), 0);
        return s;
    }
    return commit(endpoint);
}
static unsigned remove_week(uint16_t endpoint) {
    unsigned s = begin(endpoint);
    if (s != 0u) {
        return s;
    }
    CHECK_EQ(write_part(endpoint, WHOLE, true, false, 0, NULL, 0), 0);
    return commit(endpoint);
}

/* --- What the app reads ------------------------------------------------------------------- */
static uint16_t handle_is;
static void     schedule_read_by_app(const struct mt_reader *s, struct plan *p) {
    struct mt_reader f, changes, c;
    CHECK(mt_enter(s, &f));
    while (mt_next(&f)) {
        if (f.tag == 0) {
            CHECK(f.type == MT_BYTES && f.len == 6u);
            handle_is = (uint16_t)(f.data[4] << 8 | f.data[5]);
        } else if (f.tag == 1) {
            CHECK_EQ(f.value, 4);
        } else if (f.tag == 5) {
            CHECK(f.type == MT_BOOL && f.value == 0u);
        } else {
            CHECK(f.tag == 4 && mt_enter(&f, &changes));
            while (mt_next(&changes)) {
                struct change *to = &p->c[p->n++];
                bool           on = true;
                CHECK(p->n <= 84u && mt_enter(&changes, &c));
                while (mt_next(&c)) {
                    if (c.tag == 0) {
                        to->days = (uint8_t)c.value;
                    } else if (c.tag == 1) {
                        to->minute = (uint16_t)c.value;
                    } else if (c.tag == 3) {
                        CHECK(c.type == MT_UINT && c.value == 0u);
                        on       = false;
                        to->c100 = OFF;
                    } else {
                        CHECK(c.tag == 5 && c.type == MT_INT && on);
                        to->c100 = (int32_t)(int64_t)c.value;
                    }
                }
            }
        }
    }
}
/* The zone's schedules, 0 or 1, the week in `p`; or -1 and the status in last_value. */
static int read_week(uint16_t endpoint, struct plan *p) {
    size_t           op;
    int              schedules = 0;
    struct mt_reader r, list, one, in, s;
    const uint8_t   *a = read_begin(endpoint, THERMOSTAT, WEEK, &op);
    p->n               = 0;
    if (a == NULL || op != 5u) {
        return -2;
    }
    CHECK(mt_open(&r, a, message_n, MT_STRUCT));
    while (mt_next(&r)) {
        if (r.tag != 1) {
            CHECK(r.tag != 3 || r.value == 0u); /* one message is enough for a full week */
            continue;
        }
        CHECK(mt_enter(&r, &list));
        while (mt_next(&list)) {
            CHECK(mt_enter(&list, &one) && mt_next(&one) && mt_enter(&one, &in));
            if (one.tag == 0) {
                CHECK(mt_next(&in) && mt_next(&in) && mt_enter(&in, &s) && mt_next(&s));
                last_value = s.value;
                schedules  = -1;
                continue;
            }
            while (mt_next(&in)) {
                if (in.tag != 2) {
                    continue;
                }
                CHECK(in.type == MT_ARRAY && mt_enter(&in, &s));
                while (mt_next(&s)) {
                    schedules++;
                    schedule_read_by_app(&s, p);
                }
            }
        }
    }
    CHECK(!r.bad);
    thanks(true);
    return schedules;
}

/* What the config page sees of it: the same calls as its own (bridge/config/config_page.c). */
static enum bridge_rc page_get(uint8_t zone, uint8_t *w, size_t *n) {
    enum bridge_rc rc = BRIDGE_BUSY;
    for (unsigned i = 0; i < 100u && rc == BRIDGE_BUSY; i++) {
        rc = bridge_schedule_get(zone, w, n);
        home_run(now += 20u);
    }
    settle();
    return rc;
}

static uint16_t zones[17]; /* the endpoint of each */
static void     zones_find(void) {
    facts_n = 0;
    CHECK(read_all(MT_ANY_EP, ABOUT, 5) != 0u);
    char name[20];
    for (unsigned i = 1; i <= 16u; i++) {
        snprintf(name, sizeof name, "Zone %u", i);
        zones[i] = named(name);
    }
}
static uint16_t A, B; /* the endpoints of zones 1 and 2 */
static void     one_app(void) {
    memset(records, 0, sizeof records);
    home_reset();
    CHECK(home_do("zone 1 Zone 1") && home_do("valve 1 1") && home_do("temp 1 2000")
          && home_do("zone 2 Zone 2") && home_do("wall 2 2") && home_do("water on"));
    restart();
    CHECK_EQ(matter_apps_count(), 0);
    crowd_at = 0;
    window_open();
    pair_and_connect();
    zones_find();
    A = zones[1];
    B = zones[2];
    CHECK(A != 0u && B != 0u);
}

/* The zone has this week, and an app and the page both see it. */
static void is_the_week(uint16_t endpoint, uint8_t zone, const struct plan *want) {
    static int16_t     a[MINUTES], b[MINUTES], c[MINUTES];
    static struct plan p;
    uint8_t            w[BRIDGE_SCHEDULE_MAX];
    size_t             n = 0;
    plan_means(want, a);
    CHECK_EQ(page_get(zone, w, &n), BRIDGE_OK);
    week_means(w, n, b);
    CHECK(memcmp(a, b, sizeof a) == 0);
    CHECK_EQ(read_week(endpoint, &p), 1);
    CHECK_EQ(handle_is, endpoint);
    plan_means(&p, c);
    CHECK(memcmp(a, c, sizeof a) == 0);
}

static struct plan simple(int32_t c100) {
    return (struct plan){2, {{0x7F, 420, c100}, {0x3E, 1320, 1600}}};
}
/* Up to `most` changes a day, each in as many days as may be. */
static struct plan dice_plan(unsigned most) {
    struct plan p      = {.n = 0};
    unsigned    has[7] = {0}, tries = 1u + dice(90);
    bool        midnight[7] = {false};
    for (unsigned i = 0; i < tries && p.n < 84u; i++) {
        struct change c = {(uint8_t)(1u + dice(127)),
                           (uint16_t)(dice(6) == 0u   ? 0u
                                      : dice(4) == 0u ? 1439u - dice(3)
                                                      : dice(1440)),
                           dice(5) == 0u ? OFF : (int32_t)(500u + dice(2001))};
        if (dice(3) == 0u) {
            c.days = (uint8_t)(1u << dice(7));
        }
        bool fits = true;
        for (unsigned d = 0; d < 7u; d++) {
            if ((c.days >> d & 1u) == 0u) {
                continue;
            }
            /* A day with none at midnight needs a place for the one that the bridge adds. */
            fits &= has[d] + 1u + (midnight[d] || c.minute == 0u ? 0u : 1u) <= most;
            for (unsigned k = 0; k < p.n; k++) {
                fits &= (p.c[k].days >> d & 1u) == 0u || p.c[k].minute != c.minute;
            }
        }
        if (!fits) {
            continue;
        }
        for (unsigned d = 0; d < 7u; d++) {
            has[d] += c.days >> d & 1u;
            midnight[d] |= (c.days >> d & 1u) != 0u && c.minute == 0u;
        }
        p.c[p.n++] = c;
    }
    return p;
}
/* 84 different changes, the most a zone can have, in the longest numbers. */
static struct plan full_plan(unsigned seed) {
    struct plan p = {.n = 84};
    for (unsigned i = 0; i < 84u; i++) {
        p.c[i] = (struct change){(uint8_t)(1u << i / 12u),
                                 (uint16_t)(i % 12u == 0u ? 0u : i % 12u + 256u + 12u * (i / 12u)),
                                 (int32_t)(500u + (i * 13u + seed) % 200u * 10u)};
    }
    return p;
}

/* What the owner does in the middle of a commit. */
static const uint8_t *page_week; /* 5 bytes */
static void           page_saves(void) {
    (void)bridge_schedule_set(1, page_week, 5);
}
static void zone_is_gone(void) {
    CHECK(home_do("gone 1"));
}

/* --- The tests ---------------------------------------------------------------------------- */
static void what_there_is(void) {
    one_app();
    struct plan p;
    CHECK_EQ(read_week(A, &p), 0);
    facts_n = 0;
    CHECK(read_all(A, THERMOSTAT, MT_ANY) != 0u);
    CHECK_EQ(is_now(A, THERMOSTAT, 0xFFFC), 0x181);
    CHECK_EQ(fact(A, THERMOSTAT, 0x49)->items, 1);
    CHECK_EQ(is_now(A, THERMOSTAT, 0x4B), 1);
    CHECK_EQ(is_now(A, THERMOSTAT, 0x4C), 84);
    CHECK_EQ(is_now(A, THERMOSTAT, 0x4D), 12);
    CHECK_EQ(is_now(A, THERMOSTAT, ACTIVE), -1);
    CHECK_EQ(fact(A, THERMOSTAT, 0xFFF9)->items, 4);
    CHECK_EQ(fact(A, THERMOSTAT, 0xFFF8)->items, 1);
    /* Make, change, activate and remove one. */
    struct plan week = simple(2000);
    CHECK_EQ(set_week(A, 0, &week), 0);
    is_the_week(A, 1, &week);
    CHECK_EQ(read_week(B, &p), 0);
    week = simple(2100);
    CHECK_EQ(set_week(A, A, &week), 0);
    is_the_week(A, 1, &week);
    CHECK_EQ(set_week(A, B, &week), MT_S_NOT_FOUND); /* the other zone's */
    CHECK_EQ(set_week(B, B, &week), MT_S_NOT_FOUND); /* it has none yet */
}

static unsigned activate(uint16_t endpoint, uint16_t handle) {
    uint8_t          m[20], h[6] = {'w', 'e', 'e', 'k', (uint8_t)(handle >> 8), (uint8_t)handle};
    struct mt_writer w;
    mt_writer_init(&w, m, sizeof m);
    mt_put_bytes(&w, 0, h, sizeof h);
    return command_at(endpoint, THERMOSTAT, 5, m, w.n).status;
}

/* Back to the schedule after a change by hand, and which of them can be removed. */
static void active(void) {
    one_app();
    struct plan week = simple(2000), p;
    CHECK_EQ(activate(A, A), MT_S_INVALID_COMMAND); /* there is none */
    CHECK_EQ(set_week(A, 0, &week), 0);
    CHECK_EQ(write_int(A, THERMOSTAT, TARGET, 2350), 0);
    now += 2000;
    settle();
    CHECK(!zone(1)->follows);
    CHECK_EQ(read_all(A, THERMOSTAT, ACTIVE), 1);
    CHECK_EQ(is_now(A, THERMOSTAT, ACTIVE), -1);
    CHECK_EQ(activate(A, B), MT_S_INVALID_COMMAND);
    CHECK_EQ(activate(A, A), 0);
    settle();
    CHECK(zone(1)->follows && zone(1)->target_c100 == 2000); /* Wednesday noon */
    CHECK_EQ(read_all(A, THERMOSTAT, ACTIVE), 1);
    CHECK_EQ(fact(A, THERMOSTAT, ACTIVE)->type, MT_BYTES);
    CHECK(memcmp(fact(A, THERMOSTAT, ACTIVE)->text, "week", 4) == 0);
    unsigned n = home_sent;
    CHECK_EQ(activate(A, A), 0); /* it is already */
    CHECK_EQ(home_sent, n);
    /* The one in use stays, also when another would take its place. */
    CHECK_EQ(remove_week(A), MT_S_WRONG_STATE);
    CHECK_EQ(set_week(A, 0, &week), MT_S_WRONG_STATE);
    is_the_week(A, 1, &week);
    CHECK_EQ(write_int(A, THERMOSTAT, TARGET, 2350), 0);
    CHECK_EQ(remove_week(A), 0);
    now += 2000;
    settle();
    CHECK_EQ(read_week(A, &p), 0);
    CHECK_EQ(bridge_schedule_count_get(), 0);
    CHECK_EQ(remove_week(A), 0); /* none is what it has */
    home_refuse = true;
    CHECK_EQ(set_week(B, 0, &week), 0);
    now += 2000;
    settle();
    CHECK_EQ(write_int(B, THERMOSTAT, TARGET, 2350), MT_S_FAILURE);
    home_refuse = false;
    CHECK_EQ(write_int(B, THERMOSTAT, TARGET, 2350), 0);
    home_refuse = true;
    CHECK_EQ(activate(B, B), MT_S_FAILURE);
}

/* Any week goes both ways and means the same: from an app, and from the config page. */
static void random_weeks(void) {
    one_app();
    unsigned plain = 0;
    for (unsigned i = 0; i < 400u; i++) {
        struct plan p = dice_plan(12);
        in_parts      = dice(2) != 0u;
        now += 600001u; /* so that each has its turn */
        CHECK_EQ(set_week(A, i == 0u ? 0 : A, &p), 0);
        is_the_week(A, 1, &p);
        plain += p.n > 10u;
        /* What the app reads can be sent back as it is and changes nothing. */
        struct plan q;
        CHECK_EQ(read_week(A, &q), 1);
        now += 600001u;
        CHECK_EQ(set_week(A, A, &q), 0);
        is_the_week(A, 1, &p);
    }
    CHECK(plain > 100u);
    for (unsigned i = 0; i < 400u; i++) { /* from the page, day by day or some days together */
        uint8_t  w[BRIDGE_SCHEDULE_MAX], got[BRIDGE_SCHEDULE_MAX];
        size_t   n = 0, got_n = 0;
        unsigned left = 0x7Fu;
        while (left != 0u) {
            unsigned days = (1u + dice(127)) & left, k = 1u + dice(12);
            if (days == 0u) {
                continue;
            }
            left &= ~days;
            w[n++] = (uint8_t)days;
            w[n++] = (uint8_t)k;
            for (unsigned b = 0, m = 0; b < k; b++, m += 1u + dice(110)) {
                bridge_schedule_block_put(w + n, m, dice(5) == 0u ? 0u : 50u + dice(201));
                n += 3u;
            }
        }
        CHECK_EQ(bridge_schedule_set(1, w, n), BRIDGE_OK);
        settle();
        CHECK_EQ(page_get(1, got, &got_n), BRIDGE_OK);
        static int16_t a[MINUTES], b[MINUTES];
        struct plan    p;
        week_means(got, got_n, a);
        CHECK_EQ(read_week(A, &p), 1);
        plan_means(&p, b);
        CHECK(memcmp(a, b, sizeof a) == 0);
        now += 600001u;
        CHECK_EQ(set_week(A, A, &p), 0); /* the page's own week from an app */
        CHECK_EQ(page_get(1, got, &got_n), BRIDGE_OK);
        week_means(got, got_n, b);
        CHECK(memcmp(a, b, sizeof a) == 0);
    }
}

/* The most there can be, in one message each way, and one more than that. */
static void full_day_and_week(void) {
    one_app();
    struct plan full = full_plan(0), p;
    CHECK_EQ(set_week(A, 0, &full), 0);
    is_the_week(A, 1, &full);
    CHECK_EQ(read_week(A, &p), 1);
    CHECK_EQ(p.n, 84);
    in_parts = true;
    full     = full_plan(7);
    CHECK_EQ(set_week(A, A, &full), 0);
    is_the_week(A, 1, &full);
    in_parts = false;
    /* 12 in a day with none at midnight are 13 in the bridge. */
    struct plan day = {.n = 12};
    for (unsigned i = 0; i < 12u; i++) {
        day.c[i] = (struct change){0x08, (uint16_t)(60u + 60u * i), 2000};
    }
    CHECK_EQ(set_week(A, A, &day), MT_S_EXHAUSTED);
    is_the_week(A, 1, &full);
    day.c[0].minute = 0;
    CHECK_EQ(set_week(A, A, &day), 0);
    is_the_week(A, 1, &day);
    /* 13 of an app. */
    day.c[12] = (struct change){0x08, 1000, 2000};
    day.n     = 13;
    CHECK_EQ(set_week(A, A, &day), MT_S_EXHAUSTED);
    /* The app hears all of a full week in a report too. */
    CHECK(subscribe_to(false, 0, 60, 1, A, THERMOSTAT, WEEK) != 0u);
    full = full_plan(3);
    CHECK_EQ(bridge_schedule_set(1, (const uint8_t[]){0x7F, 1, 0, 0x40, 6}, 5), BRIDGE_OK);
    CHECK_EQ(hear(3000), 1);
    CHECK_EQ(chunks, 1);
    CHECK_EQ(set_week(A, A, &full), 0);
    CHECK_EQ(hear(3000), 1);
    CHECK_EQ(chunks, 1);
}

/* What the bridge cannot take is refused with a reason, and the old week stays. */
static void refused_weeks(void) {
    one_app();
    struct plan old = simple(1900), p = simple(2000);
    CHECK_EQ(set_week(A, 0, &old), 0);
    static const struct {
        unsigned oddity, status;
    } odd[] = {{PRESET_IN_IT, MT_S_CONSTRAINT},
               {NAMED, MT_S_CONSTRAINT},
               {COOLS, MT_S_CONSTRAINT},
               {BUILT_IN, MT_S_CONSTRAINT},
               {NO_MODE, MT_S_CONSTRAINT},
               {A_PRESET_OF_ALL, MT_S_CONSTRAINT}};
    for (unsigned i = 0; i < sizeof odd / sizeof *odd; i++) {
        oddity = odd[i].oddity;
        CHECK_EQ(set_week(A, A, &p), odd[i].status);
        oddity = NOTHING;
        is_the_week(A, 1, &old);
    }
    static const struct change bad[] = {
        {0x7F, 420, 499},
        {0x7F, 420, 2501},
        {0x7F, 420, 0},
        {0x7F, 420, -5},
        {0x7F, 1440, 2000},
        {0x00, 420, 2000},
        {0x80, 420, 2000},
        {0xFF, 420, 2000},
        {0x10, 1320, 2000}, /* the other one is then too */
    };
    for (unsigned i = 0; i < sizeof bad / sizeof *bad; i++) {
        p      = simple(2000);
        p.c[0] = bad[i];
        CHECK_EQ(set_week(A, A, &p), MT_S_CONSTRAINT);
        is_the_week(A, 1, &old);
    }
    p   = simple(2000);
    p.n = 0; /* a schedule with no change */
    CHECK_EQ(set_week(A, A, &p), MT_S_CONSTRAINT);
    /* Two schedules, in one message and one by one. */
    p = simple(2000);
    CHECK_EQ(begin(A), 0);
    CHECK_EQ(write_part(A, WHOLE, true, false, 0, &p, 2), MT_S_EXHAUSTED);
    CHECK_EQ(commit(A), MT_S_EXHAUSTED); /* it is not written by halves */
    CHECK_EQ(begin(A), 0);
    CHECK_EQ(write_part(A, EMPTY, true, true, 0, NULL, 0), 0);
    CHECK_EQ(write_part(A, ONE_MORE, false, true, A, &p, 1), 0);
    CHECK_EQ(write_part(A, ONE_MORE, false, false, A, &p, 1), MT_S_EXHAUSTED);
    CHECK_EQ(commit(A), MT_S_EXHAUSTED);
    is_the_week(A, 1, &old);
    /* What was wrong is put right by another write in the same edit. */
    CHECK_EQ(begin(A), 0);
    oddity = NAMED;
    CHECK_EQ(write_week(A, A, &p), MT_S_CONSTRAINT);
    oddity = NOTHING;
    CHECK_EQ(write_week(A, A, &p), 0);
    CHECK_EQ(commit(A), 0);
    is_the_week(A, 1, &p);
    /* A day without a change goes on with the day before, which is legal in Matter. */
    p = (struct plan){1, {{0x08, 420, 2000}}};
    CHECK_EQ(set_week(A, A, &p), 0);
    is_the_week(A, 1, &p);
    p = (struct plan){2, {{0x08, 420, 2000}, {0x20, 60, OFF}}};
    CHECK_EQ(set_week(A, A, &p), 0);
    is_the_week(A, 1, &p);
}

/* The steps in another order than they go. */
static void steps(void) {
    one_app();
    struct plan p = simple(2000), old;
    CHECK_EQ(write_week(A, 0, &p), MT_S_WRONG_STATE);
    CHECK_EQ(commit(A), MT_S_WRONG_STATE);
    CHECK_EQ(rollback(A), MT_S_WRONG_STATE);
    CHECK_EQ(atomic_of(A, BEGIN, WEEK, -1), MT_S_INVALID_COMMAND);
    CHECK_EQ(atomic_of(A, 3, WEEK, 1000), MT_S_INVALID_COMMAND);
    CHECK_EQ(atomic_of(A, BEGIN, 0x99, 1000), MT_S_INVALID_COMMAND);
    CHECK_EQ(atomic_of(A, BEGIN, 0x50, 1000), MT_S_INVALID_COMMAND);
    CHECK_EQ(begin(A), 0);
    CHECK_EQ(timeout_is, 30000);
    CHECK_EQ(begin(A), MT_S_WRONG_STATE);
    CHECK_EQ(write_week(B, 0, &p), MT_S_WRONG_STATE);
    CHECK_EQ(commit(B), MT_S_WRONG_STATE);
    CHECK_EQ(begin(B), MT_S_BUSY); /* one edit in the whole home */
    /* The one who writes sees what it wrote, and nobody has it before the commit. */
    CHECK_EQ(write_week(A, 0, &p), 0);
    CHECK_EQ(read_week(A, &old), 1);
    CHECK_EQ(old.n, p.n);
    CHECK_EQ(bridge_schedule_count_get(), 0);
    CHECK_EQ(rollback(A), 0);
    CHECK_EQ(read_week(A, &old), 0);
    CHECK_EQ(atomic_of(A, BEGIN, WEEK, 65535), 0);
    CHECK_EQ(timeout_is, 30000);
    CHECK_EQ(commit(A), 0); /* nothing was written */
    /* The last of two writes counts, whichever it is. */
    struct plan q = simple(2200);
    CHECK_EQ(begin(A), 0);
    CHECK_EQ(write_week(A, 0, &p), 0);
    CHECK_EQ(write_week(A, 0, &q), 0);
    CHECK_EQ(commit(A), 0);
    is_the_week(A, 1, &q);
    CHECK_EQ(write_int(A, THERMOSTAT, TARGET, 2350), 0);
    CHECK_EQ(begin(A), 0);
    CHECK_EQ(write_week(A, A, &p), 0);
    CHECK_EQ(write_part(A, WHOLE, true, false, 0, NULL, 0), 0);
    CHECK_EQ(commit(A), 0);
    CHECK_EQ(bridge_schedule_count_get(), 0);
    /* The first of two parts was wrong: the second does not make it right. */
    CHECK_EQ(begin(A), 0);
    CHECK_EQ(write_part(A, EMPTY, true, false, 0, NULL, 0), 0);
    CHECK_EQ(write_part(A, ONE_MORE, true, false, A, &p, 1), MT_S_NOT_FOUND);
    CHECK_EQ(write_part(A, ONE_MORE, true, false, 0, &p, 1), 0);
    CHECK_EQ(commit(A), MT_S_NOT_FOUND);
    CHECK_EQ(bridge_schedule_count_get(), 0);
    /* The time ends while the flash is at work on the commit: the app hears what became of it. */
    CHECK_EQ(atomic_of(A, BEGIN, WEEK, 1000), 0);
    CHECK_EQ(write_week(A, 0, &p), 0);
    home_flash_slow = 9000;
    uint32_t t      = now;
    CHECK_EQ(commit(A), 0);
    CHECK(now - t > 1000u);
    home_flash_slow = 0;
    is_the_week(A, 1, &p);
    CHECK_EQ(write_int(A, THERMOSTAT, TARGET, 2350), 0);
    CHECK_EQ(remove_week(A), 0);
    CHECK_EQ(atomic_of(A, BEGIN, WEEK, 5000), 0);
    CHECK_EQ(timeout_is, 5000);
    now += 6000;
    settle();
    CHECK_EQ(commit(A), MT_S_WRONG_STATE);
    /* A write that lost its way comes too late as well. */
    CHECK_EQ(write_week(A, 0, &p), MT_S_WRONG_STATE);
    CHECK_EQ(bridge_schedule_count_get(), 0);
}

/* Without a time zone the bridge takes no schedule. */
static void no_time_zone(void) {
    one_app();
    struct plan p = simple(2000);
    CHECK(home_do("clock none"));
    CHECK_EQ(set_week(A, 0, &p), MT_S_WRONG_STATE);
    CHECK_EQ(bridge_schedule_count_get(), 0);
    CHECK_EQ(read_week(A, &p), 0);
    CHECK(home_do("clock set"));
    p = simple(2000);
    CHECK_EQ(set_week(A, 0, &p), 0);
    is_the_week(A, 1, &p);
}

/* Two apps, or an app and the config page. */
static void two_at_once(void) {
    one_app();
    pair_another(1111, 1);
    struct plan a = simple(2000), b = simple(2200), p;
    be(0);
    CHECK_EQ(set_week(A, 0, &a), 0);
    CHECK_EQ(begin(A), 0);
    CHECK_EQ(write_week(A, A, &b), 0);
    be(1);
    CHECK_EQ(begin(A), MT_S_BUSY);
    CHECK_EQ(begin(B), MT_S_BUSY);
    CHECK_EQ(write_week(A, A, &b), MT_S_WRONG_STATE);
    CHECK_EQ(commit(A), MT_S_WRONG_STATE);
    CHECK_EQ(rollback(A), MT_S_WRONG_STATE);
    CHECK_EQ(read_week(A, &p), 1);
    CHECK_EQ(p.c[0].c100, 2000); /* the other's is not there yet */
    be(0);
    /* The page saves in between. The app's commit comes last, whole. */
    CHECK_EQ(bridge_schedule_set(1, (const uint8_t[]){0x7F, 1, 0, 0x40, 6}, 5), BRIDGE_OK);
    settle();
    CHECK_EQ(commit(A), 0);
    is_the_week(A, 1, &b);
    be(1);
    CHECK_EQ(set_week(A, A, &a), 0);
    is_the_week(A, 1, &a);
    /* The flash is at work on what the page saved for another zone: the commit waits for it. */
    CHECK_EQ(begin(A), 0);
    CHECK_EQ(write_week(A, A, &b), 0);
    home_flash_slow = 100;
    CHECK_EQ(bridge_schedule_set(2, (const uint8_t[]){0x7F, 1, 0, 0x40, 6}, 5), BRIDGE_OK);
    CHECK_EQ(commit(A), 0);
    home_flash_slow = 0;
    is_the_week(A, 1, &b);
    /* The page saves at any time of the app's edit: one of the two, and what the app is told of
     * its own is so. */
    be(0);
    unsigned apps = 0, pages = 0;
    for (unsigned i = 0; i < 300u; i++) {
        struct plan mine = dice_plan(12);
        uint8_t     w[BRIDGE_SCHEDULE_MAX], saved[5] = {0x7F, 1};
        size_t      n = 0;
        bridge_schedule_block_put(saved + 2, 0, 50u + i % 200u);
        now += 600001u;
        CHECK_EQ(begin(A), 0);
        CHECK_EQ(write_week(A, A, &mine), 0);
        page_week       = saved;
        home_flash_slow = dice(20);
        owner_does      = page_saves;
        owner_after     = dice(60);
        unsigned s      = commit(A);
        owner_does      = NULL;
        home_flash_slow = 0;
        settle();
        CHECK_EQ(page_get(1, w, &n), BRIDGE_OK);
        static int16_t want[MINUTES], is[MINUTES];
        plan_means(&mine, want);
        week_means(w, n, is);
        bool is_mine = memcmp(want, is, sizeof is) == 0,
             is_page = n == 5u && memcmp(w, saved, 5) == 0;
        CHECK(is_mine || is_page);
        CHECK(s == 0u || s == MT_S_BUSY || s == MT_S_FAILURE);
        CHECK(s == 0u || is_page);
        apps += is_mine;
        pages += is_page;
    }
    CHECK(apps > 20u && pages > 5u);
}

/* An edit that is left: after its time, with its connection, with its app. */
static void left_open(void) {
    one_app();
    pair_another(1111, 1);
    struct plan p = simple(2000);
    be(0);
    CHECK_EQ(begin(A), 0);
    CHECK_EQ(write_week(A, 0, &p), 0);
    be(1);
    now += 25000;
    settle();
    CHECK_EQ(begin(A), MT_S_BUSY);
    now += 6000;
    settle();
    CHECK_EQ(set_week(A, 0, &p), 0);
    be(0);
    CHECK_EQ(commit(A), MT_S_WRONG_STATE);
    /* The connection. */
    CHECK_EQ(begin(A), 0);
    struct mt_session *s = NULL;
    for (unsigned i = 0; i < MT_SESSIONS; i++) {
        s = mt_sessions[i].state == MT_CASE && mt_sessions[i].app == 0u ? &mt_sessions[i] : s;
    }
    CHECK(s != NULL);
    mt_session_free(s);
    settle();
    be(1);
    CHECK_EQ(begin(A), 0);
    CHECK_EQ(rollback(A), 0);
    /* The app itself: the other one removes it. */
    be(0);
    CHECK(connect(true));
    unsigned index = mt_apps[0].index;
    CHECK_EQ(begin(B), 0);
    CHECK_EQ(write_week(B, 0, &p), 0);
    be(1);
    CHECK_EQ(begin(B), MT_S_BUSY);
    uint8_t          m[8];
    struct mt_writer w;
    mt_writer_init(&w, m, sizeof m);
    mt_put_uint(&w, 0, index);
    CHECK_EQ(result(command(0x3E, 10, m, w.n)), 0);
    now += 3000;
    settle();
    CHECK_EQ(matter_apps_count(), 1);
    CHECK_EQ(set_week(B, 0, &p), 0);
    is_the_week(B, 2, &p);
}

/* The zone goes in the middle, and the next one with its number is another. */
static void zone_goes(void) {
    one_app();
    struct plan p = simple(2000);
    CHECK_EQ(begin(A), 0);
    CHECK_EQ(write_week(A, 0, &p), 0);
    CHECK(home_do("gone 1"));
    CHECK(home_do("zone 1 Zone 1"));
    now += 1000;
    settle();
    CHECK_EQ(commit(A), MT_S_NO_ENDPOINT);
    CHECK_EQ(bridge_schedule_count_get(), 0);
    CHECK_EQ(set_week(B, 0, &p), 0); /* another edit can be begun */
    zones_find();
    CHECK(zones[1] != 0u && zones[1] != A);
    CHECK_EQ(read_week(zones[1], &p), 0);
    /* At any time of the commit. */
    p = simple(2000);
    for (unsigned i = 0; i < 60u; i++) {
        zones_find();
        uint16_t at = zones[1];
        CHECK(at != 0u);
        now += 600001u;
        CHECK_EQ(begin(at), 0);
        CHECK_EQ(write_week(at, 0, &p), 0);
        home_flash_slow = 5;
        owner_does      = zone_is_gone;
        owner_after     = i;
        unsigned s      = commit(at);
        owner_does      = NULL;
        home_flash_slow = 0;
        settle();
        CHECK(s == 0u || s == MT_S_NOT_FOUND || s == MT_S_NO_ENDPOINT || s == MT_S_FAILURE);
        if (bridge_zone_get(1) != NULL) {
            CHECK_EQ(s, 0);
            zone_is_gone();
        }
        settle();
        CHECK(home_do("zone 1 Zone 1"));
        now += 2000;
        settle();
        CHECK_EQ(bridge_schedule_count_get(), 1); /* zone 2's */
        CHECK_EQ(begin(B), 0);
        CHECK_EQ(rollback(B), 0);
    }
}

/* The flash fails: the app hears of it, and the zone has the week it had. */
static void flash_fails(void) {
    one_app();
    struct plan old = simple(1900), p = simple(2000), got;
    CHECK_EQ(set_week(A, 0, &old), 0);
    CHECK_EQ(begin(A), 0);
    CHECK_EQ(write_week(A, A, &p), 0);
    home_flash_broken = true;
    unsigned s        = commit(A);
    CHECK(s == MT_S_FAILURE);
    /* An error, and not an empty list, which would say that there is none. */
    CHECK_EQ(read_week(A, &got), -1);
    CHECK_EQ(last_value, MT_S_FAILURE);
    /* All else of the zone is still read. */
    facts_n = 0;
    CHECK(read_all(MT_ANY_EP, MT_ANY, MT_ANY) > 100u);
    CHECK_EQ(refused, 0);
    CHECK(fact(A, THERMOSTAT, WEEK) == NULL && fact(A, THERMOSTAT, 0x50) != NULL
          && fact(B, THERMOSTAT, WEEK) != NULL);
    home_flash_broken = false;
    now += 61000;
    settle();
    is_the_week(A, 1, &old);
    CHECK_EQ(set_week(A, A, &p), 0);
    is_the_week(A, 1, &p);
    /* The first of a zone. */
    home_flash_broken = true;
    CHECK_EQ(set_week(B, 0, &p), MT_S_FAILURE);
    home_flash_broken = false;
    now += 61000;
    settle();
    CHECK_EQ(read_week(B, &got), 0);
    /* A flash that takes its time, and one that never ends. */
    home_flash_slow = 30;
    CHECK_EQ(set_week(B, 0, &p), 0);
    home_flash_slow = 0;
    is_the_week(B, 2, &p);
    CHECK_EQ(begin(B), 0);
    CHECK_EQ(write_week(B, B, &old), 0);
    home_flash_slow = 1000000;
    s               = commit(B);
    CHECK(s == MT_S_TIMEOUT || s == MT_S_BUSY);
    CHECK_EQ(begin(B), 0); /* and the edit is over */
    CHECK_EQ(rollback(B), 0);
}

/* Who may do what. */
static void rights(void) {
    one_app();
    struct plan    p   = simple(2000), got;
    struct mt_rule was = mt_rules[0][0];
    CHECK_EQ(set_week(A, 0, &p), 0);
    mt_rules[0][0].privilege = MT_VIEW;
    CHECK_EQ(begin(A), MT_S_DENIED);
    CHECK_EQ(write_week(A, A, &p), MT_S_DENIED);
    CHECK_EQ(commit(A), MT_S_DENIED);
    CHECK_EQ(activate(A, A), MT_S_DENIED);
    CHECK_EQ(read_week(A, &got), 1);
    mt_rules[0][0].privilege = MT_OPERATE; /* it may set a target, but not the week */
    CHECK_EQ(begin(A), MT_S_DENIED);
    CHECK_EQ(write_week(A, A, &p), MT_S_DENIED);
    CHECK_EQ(activate(A, A), 0);
    mt_rules[0][0].privilege = MT_MANAGE;
    p                        = simple(2100);
    CHECK_EQ(set_week(A, A, &p), 0);
    /* The right is taken away in the middle. */
    CHECK_EQ(begin(A), 0);
    struct plan q = simple(2300);
    CHECK_EQ(write_week(A, A, &q), 0);
    mt_rules[0][0].privilege = MT_OPERATE;
    CHECK_EQ(commit(A), MT_S_DENIED);
    mt_rules[0][0] = was;
    is_the_week(A, 1, &p);
    /* No app may wear out the flash. */
    unsigned jobs = home_flash_jobs, ok = 0;
    for (unsigned i = 0; i < 200u; i++) {
        q          = simple(500 + 10 * (int32_t)i);
        unsigned s = set_week(A, A, &q);
        CHECK(s == 0u || s == MT_S_BUSY);
        ok += s == 0u;
    }
    CHECK(ok >= 50u && ok <= 62u);
    CHECK(home_flash_jobs - jobs < 1000u);
    now += 600001u;
    CHECK_EQ(set_week(A, A, &q), 0);
}

static void hear_week(uint16_t endpoint) {
    for (unsigned i = 0; i < 4u; i++) {
        CHECK(hear(30000) > 0);
        if (fact(endpoint, THERMOSTAT, WEEK) != NULL) {
            return;
        }
    }
    CHECK(!"it is told");
}

/* A change on the config page is seen in every app, and one app's in the others. */
static void apps_are_told(void) {
    one_app();
    pair_another(1111, 1);
    struct plan p = simple(2000);
    CHECK(subscribe_to(false, 20, 600, 1, A, THERMOSTAT, MT_ANY) != 0u);
    CHECK_EQ(bridge_schedule_set(1, (const uint8_t[]){0x7F, 1, 0, 0x40, 6}, 5), BRIDGE_OK);
    facts_n = 0;
    hear_week(A);
    CHECK_EQ(fact(A, THERMOSTAT, WEEK)->items, 1);
    while (hear(30000) > 0) {
    }
    /* The answer to one app and the report to the other are out at once, and the test hears one
     * app at a time: the bridge sends the report again. */
    be(0);
    CHECK_EQ(begin(A), 0);
    CHECK_EQ(write_week(A, A, &p), 0);
    deaf = true;
    (void)commit(A);
    deaf = false;
    be(1);
    hear_week(A);
    while (hear(30000) > 0) {
    }
    CHECK_EQ(hear(40000), -1); /* and only once */
    CHECK_EQ(write_int(A, THERMOSTAT, TARGET, 2000), 0);
    while (hear(30000) > 0) {
    }
    CHECK_EQ(bridge_schedule_clear(1), BRIDGE_OK);
    hear_week(A);
    CHECK_EQ(fact(A, THERMOSTAT, WEEK)->items, 0);
}

/* --- The hot water's ------------------------------------------------------------------------- */
static uint16_t W;
static void     water_too(void) {
    one_app();
    facts_n = 0;
    CHECK(read_all(MT_ANY_EP, ABOUT, 5) != 0u);
    W = named("Hot water");
    CHECK(W != 0u);
}
static bool water_follows(void) {
    struct bridge_schedule_now s;
    return bridge_schedule_now_get(0, &s) == BRIDGE_OK && !s.manual;
}
/* As a relay has it, or with any temperature. */
static struct plan heated(struct plan p, bool any) {
    for (unsigned i = 0; i < p.n; i++) {
        p.c[i].c100 = p.c[i].c100 == OFF ? OFF : any ? 3000 + (p.c[i].c100 - 500) * 7 / 4 : 5500;
    }
    return p;
}

/* 16 zones and the hot water with full weeks, and five apps that read them all at once. */
static void full_home(void) {
    water_too();
    char line[40];
    for (unsigned i = 3; i <= 16u; i++) {
        snprintf(line, sizeof line, "zone %u Zone %u", i, i);
        CHECK(home_do(line));
    }
    now += 1000;
    settle();
    for (unsigned i = 1; i < 5u; i++) {
        pair_another(1111 * i, i);
        be(0);
    }
    zones_find();
    struct plan p;
    for (unsigned i = 1; i <= 16u; i++) {
        struct plan full = full_plan(i);
        CHECK(zones[i] != 0u);
        CHECK_EQ(set_week(zones[i], 0, &full), 0);
    }
    for (unsigned i = 1; i <= 16u; i++) {
        struct plan full = full_plan(i);
        be(i % 5u);
        is_the_week(zones[i], (uint8_t)i, &full);
        CHECK_EQ(read_week(zones[i], &p), 1);
        CHECK_EQ(p.n, 84);
    }
    CHECK(home_do("water wired 71"));
    struct plan hot = heated(full_plan(0), true);
    CHECK_EQ(set_week(W, 0, &hot), 0);
    is_the_week(W, 0, &hot);
    /* Each one asks for all of them before any has the first answer. */
    static unsigned got[5];
    for (unsigned i = 0; i < 5u; i++) {
        be(i);
        facts_n = 0;
        got[i]  = read_all(MT_ANY_EP, THERMOSTAT, WEEK);
        CHECK_EQ(got[i], 17);
        CHECK_EQ(facts_n, 17);
        for (unsigned k = 0; k < facts_n; k++) {
            CHECK_EQ(facts[k].items, 1);
        }
        CHECK(subscribe_to(true, 0, 600, 1, MT_ANY_EP, THERMOSTAT, MT_ANY) != 0u);
    }
}

/* A flash that takes its time, with a clock that goes on: an app that reads all zones at once has
 * the week of each, however long that takes. One that cannot be had is told later. */
static unsigned weeks_heard(void) {
    unsigned n = fact(W, THERMOSTAT, WEEK) != NULL;
    for (unsigned i = 1; i <= 16u; i++) {
        n += zones[i] != 0u && fact(zones[i], THERMOSTAT, WEEK) != NULL;
    }
    return n;
}
static void slow_flash(void) {
    water_too();
    char line[40];
    for (unsigned i = 3; i <= 16u; i++) {
        snprintf(line, sizeof line, "zone %u Zone %u", i, i);
        CHECK(home_do(line));
    }
    now += 1000;
    settle();
    zones_find();
    for (unsigned i = 1; i <= 16u; i++) {
        struct plan p = simple(2000 + 10 * (int32_t)i);
        CHECK_EQ(set_week(zones[i], 0, &p), 0);
    }
    struct plan hot = {2, {{0x7F, 360, 5500}, {0x7F, 450, OFF}}};
    CHECK_EQ(set_week(W, 0, &hot), 0);
    now += 60000;
    settle();
    pace = 10;
    for (unsigned ms = 20; ms <= 1500u; ms = ms * 5u / 2u) {
        home_flash_slow = ms / pace;
        facts_n         = 0;
        CHECK_EQ(read_all(MT_ANY_EP, THERMOSTAT, WEEK), 17);
        CHECK_EQ(weeks_heard(), 17);
    }
    /* After a save that took long the next zone's has its own time. */
    home_flash_slow = 230;
    struct plan p   = simple(2200), q;
    CHECK_EQ(set_week(zones[1], zones[1], &p), 0);
    home_flash_slow = 50;
    CHECK_EQ(read_week(zones[2], &q), 1);
    /* Too long for some of them: later, once the flash is well again. */
    home_flash_slow = 400;
    facts_n         = 0;
    CHECK(subscribe_to(false, 1, 600, 1, MT_ANY_EP, THERMOSTAT, WEEK) != 0u);
    unsigned heard = weeks_heard();
    CHECK(heard < 17u);
    home_flash_slow = 0;
    for (unsigned i = 0; i < 4u && heard < 17u; i++) {
        (void)hear(40000);
        heard += weeks_heard();
    }
    CHECK_EQ(heard, 17);
    CHECK_EQ(hear(100000), -1);
    /* A flash that never answers costs one wait and not one for each zone. */
    home_flash_slow = 1000000;
    uint32_t t      = now;
    facts_n         = 0;
    (void)read_all(MT_ANY_EP, THERMOSTAT, WEEK);
    CHECK(now - t >= 2000u && now - t < 4000u);
    home_flash_slow = 0;
    now += 60000;
    settle();
    /* How long one app can hold up the others with a flash that never answers. */
    home_flash_slow = 1000000;
    CHECK_EQ(begin(zones[1]), 0);
    CHECK_EQ(write_week(zones[1], zones[1], &q), 0);
    t = now;
    CHECK_EQ(commit(zones[1]), MT_S_TIMEOUT);
    CHECK(now - t >= 10000u && now - t < 13000u); /* and the 2 s of a report after it */
    pace = 0;
}

/* The app's own subscription told it of a week that it then did not save: it hears again. */
static void given_up(void) {
    one_app();
    struct plan old = simple(2000), other = simple(2500);
    CHECK_EQ(set_week(A, 0, &old), 0);
    now += 5000;
    settle();
    CHECK(subscribe_to(false, 1, 600, 1, A, THERMOSTAT, WEEK) != 0u);
    for (unsigned how = 0; how < 3u; how++) {
        CHECK_EQ(begin(A), 0);
        CHECK_EQ(write_week(A, A, &other), 0);
        CHECK_EQ(schedule_until_changed_set(1, how % 2u == 0u), SCHEDULE_OK); /* on the page */
        hear_week(A);
        if (how == 0u) {
            now += 31000; /* it runs out */
            settle();
        } else if (how == 1u) {
            deaf = true;
            (void)rollback(A);
            deaf = false;
        } else {
            home_flash_broken = true;
            deaf              = true;
            (void)commit(A);
            deaf              = false;
            home_flash_broken = false;
            now += 61000;
        }
        hear_week(A);
        while (hear(40000) > 0) {
        }
        is_the_week(A, 1, &old);
    }
}

static void water_week(void) {
    water_too();
    struct plan p, week = {2, {{0x7F, 360, 5500}, {0x7F, 450, OFF}}};
    CHECK_EQ(read_week(W, &p), 0);
    facts_n = 0;
    CHECK(read_all(W, THERMOSTAT, MT_ANY) != 0u);
    CHECK_EQ(is_now(W, THERMOSTAT, 0xFFFC), 0x81);
    CHECK_EQ(fact(W, THERMOSTAT, 0x49)->items, 1);
    CHECK_EQ(is_now(W, THERMOSTAT, 0x4B), 1);
    CHECK_EQ(is_now(W, THERMOSTAT, 0x4C), 84);
    CHECK_EQ(is_now(W, THERMOSTAT, 0x4D), 12);
    CHECK_EQ(is_now(W, THERMOSTAT, ACTIVE), -1);
    CHECK_EQ(fact(W, THERMOSTAT, 0xFFF9)->items, 3);
    CHECK_EQ(fact(W, THERMOSTAT, 0xFFF8)->items, 1);
    CHECK_EQ(activate(W, W), MT_S_INVALID_COMMAND);                  /* there is none */
    CHECK_EQ(atomic_of(W, BEGIN, 0x50, 1000), MT_S_INVALID_COMMAND); /* only a zone has that */
    CHECK_EQ(set_week(W, W, &week), MT_S_NOT_FOUND);
    CHECK_EQ(set_week(W, 0, &week), 0);
    is_the_week(W, 0, &week);
    CHECK_EQ(read_week(A, &p), 0);
    CHECK_EQ(set_week(W, A, &week), MT_S_NOT_FOUND);
    /* Activated, as by the mode, and in use it cannot be removed, also not in a boost over it. */
    CHECK_EQ(turn(W, true), 0);
    CHECK_EQ(read_all(W, THERMOSTAT, ACTIVE), 1);
    CHECK_EQ(is_now(W, THERMOSTAT, ACTIVE),
             bridge_hot_water_get()->on && !water_follows() ? -1 : 0);
    CHECK_EQ(mode(W, WATER_MANUAL), 0);
    CHECK_EQ(activate(W, A), MT_S_INVALID_COMMAND);
    CHECK_EQ(activate(W, W), 0);
    settle();
    CHECK(water_follows() && !bridge_hot_water_get()->on);
    facts_n = 0;
    CHECK_EQ(read_all(W, THERMOSTAT, ACTIVE), 1);
    CHECK_EQ(fact(W, THERMOSTAT, ACTIVE)->type, MT_BYTES);
    CHECK_EQ(remove_week(W), MT_S_WRONG_STATE);
    CHECK_EQ(set_week(W, 0, &week), MT_S_WRONG_STATE);
    CHECK_EQ(boost(W, 60), 0);
    CHECK_EQ(remove_week(W), MT_S_WRONG_STATE);
    CHECK_EQ(activate(W, W), 0); /* that ends the boost */
    CHECK(water_follows());
    water_waits(3);
    CHECK(mt_boost == 0u && water_follows());
    /* Another week in a boost: the boost goes on, and then back to the new one. */
    CHECK_EQ(boost(W, 3000), 0);
    week.c[0].minute = 300;
    CHECK_EQ(set_week(W, W, &week), 0);
    CHECK_EQ(boost_stop(W), 0);
    settle();
    CHECK(water_follows() && !bridge_hot_water_get()->on);
    is_the_week(W, 0, &week);
    CHECK_EQ(mode(W, WATER_OFF), 0);
    CHECK_EQ(remove_week(W), 0);
    now += 2000;
    settle();
    CHECK_EQ(read_week(W, &p), 0);
    CHECK_EQ(bridge_schedule_count_get(), 0);
    CHECK_EQ(mode(W, WATER_PLAN), 3);
}

/* What it can be set to depends on what switches it. */
static void water_targets(void) {
    water_too();
    static const struct {
        int32_t c100;
        bool    relay, opentherm;
    } t[]           = {{5500, true, true},
                       {5490, false, true},
                       {3000, false, true},
                       {6500, false, true},
                       {2999, false, false},
                       {6501, false, false},
                       {2000, false, false},
                       {0, false, false}};
    struct plan old = {2, {{0x7F, 360, 5500}, {0x7F, 450, OFF}}};
    CHECK_EQ(set_week(W, 0, &old), 0);
    CHECK_EQ(mode(W, WATER_PLAN), 0);
    for (unsigned any = 0; any < 2u; any++) {
        CHECK(home_do(any != 0u ? "water wired 71" : "water wired 1"));
        settle();
        for (unsigned i = 0; i < sizeof t / sizeof *t; i++) {
            struct plan p = old;
            p.c[0].c100   = t[i].c100;
            bool ok       = any != 0u ? t[i].opentherm : t[i].relay;
            CHECK_EQ(set_week(W, W, &p), ok ? 0u : MT_S_CONSTRAINT);
            is_the_week(W, 0, ok ? &p : &old);
            CHECK_EQ(set_week(W, W, &old), 0);
        }
    }
    /* The boiler's own limit. */
    struct plan hot = {1, {{0x7F, 0, 6000}}}, hotter = {1, {{0x7F, 0, 6010}}};
    CHECK(home_do("water max 6000"));
    CHECK_EQ(set_week(W, W, &hotter), MT_S_CONSTRAINT);
    CHECK_EQ(set_week(W, W, &hot), 0);
    is_the_week(W, 0, &hot);
    /* A zone's stay as they are. */
    struct plan p = simple(2600);
    CHECK_EQ(set_week(A, 0, &p), MT_S_CONSTRAINT);
}

static void water_random_weeks(void) {
    water_too();
    for (unsigned i = 0; i < 300u; i++) {
        bool any = i % 3u != 0u;
        CHECK(home_do(any ? "water wired 71" : "water wired 1"));
        struct plan p = heated(dice_plan(12), any), q;
        in_parts      = dice(2) != 0u;
        now += 600001u;
        CHECK_EQ(set_week(W, i == 0u ? 0 : W, &p), 0);
        is_the_week(W, 0, &p);
        CHECK_EQ(read_week(W, &q), 1);
        now += 600001u;
        CHECK_EQ(set_week(W, W, &q), 0); /* as it was read */
        is_the_week(W, 0, &p);
    }
    in_parts         = false;
    struct plan full = heated(full_plan(0), true), q;
    CHECK(home_do("water wired 71"));
    now += 600001u;
    CHECK_EQ(set_week(W, W, &full), 0);
    is_the_week(W, 0, &full);
    CHECK_EQ(read_week(W, &q), 1);
}

/* The next block ends a boost, whatever there was before it. */
static void water_next_block(void) {
    for (unsigned i = 0; i < 8u; i++) {
        bool     goes_on = i % 2u != 0u;
        uint8_t  day;
        uint16_t minute;
        water_too();
        CHECK(home_time_get(&day, &minute));
        unsigned    next = (minute + 10u) % 1440u, last = (minute + 1430u) % 1440u;
        struct plan p = {2,
                         {{0x7F, last, goes_on ? OFF : 5500}, {0x7F, next, goes_on ? 5500 : OFF}}};
        CHECK_EQ(set_week(W, 0, &p), 0);
        CHECK_EQ(mode(W, WATER_PLAN), 0);
        water_waits(5);
        CHECK_EQ(bridge_hot_water_get()->on, !goes_on);
        if (i / 2u == 1u) {
            CHECK_EQ(mode(W, WATER_OFF), 0);
        } else if (i / 2u == 2u) {
            CHECK_EQ(mode(W, WATER_MANUAL), 0);
        } else if (i / 2u == 3u) {
            CHECK(home_do("water off"));
        }
        CHECK(connect(true));
        CHECK_EQ(boost(W, 3600), 0);
        water_waits(500);
        CHECK(bridge_hot_water_get()->on && mt_boost != 0u);
        water_waits(200);
        CHECK(bridge_hot_water_get()->on == goes_on && water_follows() && mt_boost == 0u);
        water_waits(3700);
        CHECK(bridge_hot_water_get()->on == goes_on && water_follows());
    }
}

/* The end of a boost got lost, and the schedule is picked before its device says so. */
static void water_lost_end(void) {
    for (unsigned way = 0; way < 3u; way++) {
        water_too();
        CHECK(home_do("water plan off"));
        settle();
        CHECK_EQ(boost(W, 20), 0);
        CHECK(home_do("water gets nothing"));
        water_waits(253);
        CHECK(connect(true));
        CHECK(way != 1u || mode(W, WATER_PLAN) == 0u);
        CHECK(way != 2u || activate(W, W) == 0u);
        CHECK(home_do("water gets all") && home_do("water says"));
        CHECK(bridge_hot_water_get()->on);
        water_waits(310);
        CHECK(!bridge_hot_water_get()->on && water_follows() && mt_boost == 0u);
    }
}

/* The end got lost, and the next block begins before its device is heard again. The framework then
 * sends the block at once, with the "on" by hand still in it. */
static void water_lost_end_and_block(void) {
    for (unsigned i = 0; i < 6u; i++) {
        uint8_t  day;
        uint16_t minute;
        water_too();
        CHECK(home_time_get(&day, &minute));
        unsigned    next = (minute + 10u) % 1440u, last = (minute + 1430u) % 1440u;
        struct plan p = {2, {{0x7F, last, 5500}, {0x7F, next, OFF}}};
        CHECK_EQ(set_week(W, 0, &p), 0);
        CHECK_EQ(schedule_until_changed_set(0, i % 2u != 0u), SCHEDULE_OK);
        CHECK_EQ(mode(W, WATER_PLAN), 0);
        water_waits(5);
        CHECK_EQ(boost(W, 20), 0);
        CHECK(home_do("water gets nothing"));
        water_waits(i / 2u != 1u ? 850 : 4200);
        CHECK(mt_boost != 0u);
        if (i >= 4u) { /* and that block gets lost too */
            CHECK(home_do("water says"));
            water_waits(100);
            CHECK(bridge_hot_water_get()->on && mt_boost != 0u);
            water_waits(140);
        }
        CHECK(home_do("water gets all") && home_do("water says"));
        water_waits(5); /* after a long time its next turn is due, and it goes at once */
        CHECK_EQ(bridge_hot_water_get()->on, i / 2u != 1u);
        water_waits(310);
        CHECK(!bridge_hot_water_get()->on && water_follows() && mt_boost == 0u);
    }
}

/* Off by hand before a boost, and a block that has it on begins while its device hears nothing:
 * after the end of the boost, or in the boost. The block wins, also if the device is silent for
 * hours, and not where a manual change is to hold until it is changed. */
static void water_lost_off_and_block(void) {
    for (unsigned i = 0; i < 12u; i++) {
        bool     holds = i % 2u != 0u, in_it = i / 2u % 2u != 0u;
        unsigned silent = i / 4u;
        uint8_t  day;
        uint16_t minute;
        water_too();
        CHECK(home_time_get(&day, &minute));
        unsigned    next = (minute + 10u) % 1440u, last = (minute + 1430u) % 1440u;
        struct plan p = {2, {{0x7F, last, OFF}, {0x7F, next, 5500}}};
        CHECK_EQ(set_week(W, 0, &p), 0);
        CHECK_EQ(schedule_until_changed_set(0, holds), SCHEDULE_OK);
        CHECK_EQ(turn(W, false), 0);
        water_waits(5);
        CHECK_EQ(boost(W, in_it ? 1200 : 20), 0);
        CHECK(bridge_hot_water_get()->on && mt_boost == (MT_BOOST | MT_BOOST_OFF));
        CHECK(home_do("water gets nothing"));
        water_waits(silent == 0u ? 1250 : silent == 1u ? 4000 : 14000);
        CHECK(home_do("water gets all") && home_do("water says"));
        water_waits(300); /* one that was under way is given up */
        CHECK(home_do("water says"));
        water_waits(700);
        CHECK_EQ(bridge_hot_water_get()->on, !holds || silent == 2u);
        CHECK_EQ(water_follows(), !holds);
        CHECK_EQ(mt_boost, 0);
    }
}

/* A boost at 65 over a target of 45, and a block that begins shortly before its end. Its device
 * gets neither, and says that it is on at 65. The block has the last word, and then 45 counts
 * again. With a second boost, back at 45, which gets lost too, it is no different. */
static void water_block_after_hot(void) {
    for (unsigned i = 0; i < 4u; i++) {
        uint8_t  day;
        uint16_t minute;
        water_too();
        CHECK(home_do("water wired 71") && home_time_get(&day, &minute));
        unsigned    next = (minute + 10u) % 1440u, last = (minute + 1430u) % 1440u;
        struct plan p = {2, {{0x7F, last, 5000}, {0x7F, next, OFF}}};
        CHECK_EQ(set_week(W, 0, &p), 0);
        CHECK_EQ(write_int(W, THERMOSTAT, TARGET, 4500), 0);
        CHECK(i % 2u != 0u || turn(W, false) == 0u);
        water_waits(5);
        CHECK_EQ(boost_at(W, 610, 6500), 0);
        water_waits(400);
        CHECK(home_do("water gets nothing"));
        CHECK(i < 2u || boost(W, 210) == 0u);
        water_waits(225);
        CHECK_EQ(mt_boost, 0);
        CHECK_EQ(bridge_hot_water_get()->on, i >= 2u); /* else the block went out at once */
        water_waits(240);
        home_refuse = true; /* the block cannot go out again yet */
        CHECK(home_do("water says"));
        water_waits(3);
        CHECK(bridge_hot_water_get()->on && water_at(W, 6500, 6500));
        home_refuse = false;
        CHECK(home_do("water gets all"));
        water_waits(700);
        CHECK(!bridge_hot_water_get()->on && water_at(W, 4500, 6500));
        CHECK_EQ(turn(W, true), 0);
        CHECK(water_at(W, 4500, 4500));
    }
    /* The boost ends while the block still waits for its turn. */
    uint8_t  day;
    uint16_t minute;
    water_too();
    CHECK(home_do("water wired 71") && home_time_get(&day, &minute));
    unsigned    next = (minute + 10u) % 1440u, last = (minute + 1430u) % 1440u;
    struct plan p = {2, {{0x7F, last, 4500}, {0x7F, next, OFF}}};
    CHECK_EQ(set_week(W, 0, &p), 0);
    CHECK_EQ(mode(W, WATER_PLAN), 0);
    water_waits(5);
    CHECK_EQ(boost_at(W, 610, 6500), 0);
    water_waits(400);
    home_refuse = true;
    water_waits(225);
    CHECK(mt_boost == 0u && bridge_hot_water_get()->on && water_at(W, 6500, 6500));
    home_refuse = false;
    water_waits(60);
    CHECK(!bridge_hot_water_get()->on && water_at(W, 4500, 6500));
}

/* A week for OpenTherm runs, and then a relay switches it. */
static void water_was_opentherm(void) {
    water_too();
    struct plan p = {1, {{0x7F, 0, 6000}}}, relay = {1, {{0x7F, 0, 5500}}}, q;
    CHECK(home_do("water wired 71"));
    CHECK_EQ(set_week(W, 0, &p), 0);
    CHECK_EQ(mode(W, WATER_PLAN), 0);
    water_waits(5);
    (void)read_all(W, THERMOSTAT, 0x12);
    CHECK_EQ(is_now(W, THERMOSTAT, 0x12), 6000);
    CHECK(home_do("water wired 1"));
    settle();
    (void)read_all(W, THERMOSTAT, 0x12);
    (void)read_all(W, THERMOSTAT, 4);
    CHECK_EQ(is_now(W, THERMOSTAT, 0x12), 5500);
    CHECK_EQ(is_now(W, THERMOSTAT, 4), 5500);
    CHECK_EQ(read_week(W, &q), 1);
    CHECK_EQ(set_week(W, W, &q), MT_S_CONSTRAINT);
    CHECK_EQ(set_week(W, W, &relay), 0);
    is_the_week(W, 0, &relay);
}

/* The page saves or deletes it, the flash fails, the hot water goes. */
static void water_and_the_page(void) {
    water_too();
    uint8_t     w[5] = {0x7F, 1};
    struct plan p, week = {1, {{0x7F, 0, OFF}}};
    bridge_schedule_block_put(w + 2, 0, 550);
    CHECK(subscribe_to(false, 1, 600, 1, W, THERMOSTAT, MT_ANY) != 0u);
    CHECK_EQ(bridge_schedule_set(0, w, sizeof w), BRIDGE_OK);
    hear_week(W);
    CHECK_EQ(fact(W, THERMOSTAT, WEEK)->items, 1);
    while (hear(30000) > 0) {
    }
    CHECK_EQ(bridge_schedule_clear(0), BRIDGE_OK);
    hear_week(W);
    CHECK_EQ(fact(W, THERMOSTAT, WEEK)->items, 0);
    while (hear(30000) > 0) {
    }
    CHECK_EQ(set_week(W, 0, &week), 0);
    p = simple(2000);
    CHECK_EQ(set_week(A, 0, &p), 0); /* the framework has the last one at hand */
    now += 61000;
    settle();
    /* One that cannot be read is told once it can be. */
    CHECK(connect(true));
    home_flash_broken = true;
    facts_n           = 0;
    CHECK(subscribe_to(false, 1, 600, 1, W, THERMOSTAT, WEEK) != 0u);
    CHECK(fact(W, THERMOSTAT, WEEK) == NULL);
    CHECK_EQ(read_week(W, &p), -1);
    home_flash_broken = false;
    now += 61000;
    hear_week(W);
    is_the_week(W, 0, &week);
    /* It goes while an app is at it. */
    CHECK_EQ(begin(W), 0);
    CHECK_EQ(write_week(W, W, &week), 0);
    CHECK(home_do("water none"));
    settle();
    CHECK_EQ(commit(W), MT_S_NO_ENDPOINT);
    CHECK_EQ(begin(A), 0);
    CHECK_EQ(rollback(A), 0);
}

/* A zone that goes at any time of its commit never takes the hot water's week with it. */
static void water_and_a_zone_that_goes(void) {
    water_too();
    struct plan week = {2, {{0x7F, 360, 5500}, {0x7F, 450, OFF}}}, off = {1, {{0x7F, 0, OFF}}};
    CHECK_EQ(set_week(W, 0, &week), 0);
    for (unsigned i = 0; i < 40u; i++) {
        zones_find();
        uint16_t at = zones[1];
        now += 600001u;
        bool clears = i % 2u != 0u;
        if (clears) {
            CHECK_EQ(set_week(at, 0, &off), 0);
            CHECK_EQ(write_int(at, THERMOSTAT, TARGET, 2350), 0);
        }
        CHECK_EQ(begin(at), 0);
        CHECK_EQ(clears ? write_part(at, WHOLE, true, false, 0, NULL, 0) : write_week(at, 0, &off),
                 0);
        home_flash_slow = 5;
        owner_does      = zone_is_gone;
        owner_after     = i / 2u;
        (void)commit(at);
        owner_does      = NULL;
        home_flash_slow = 0;
        settle();
        if (bridge_zone_get(1) != NULL) {
            zone_is_gone();
        }
        settle();
        is_the_week(W, 0, &week);
        CHECK(home_do("zone 1 Zone 1"));
        now += 2000;
        settle();
    }
}

/* After a restart the same week, by the same handle. */
static void over_a_restart(void) {
    one_app();
    struct plan p = simple(2000);
    CHECK_EQ(set_week(A, 0, &p), 0);
    CHECK_EQ(begin(A), 0);
    restart();
    CHECK(connect(true));
    CHECK_EQ(commit(A), MT_S_WRONG_STATE);
    is_the_week(A, 1, &p);
    p = simple(2100);
    CHECK_EQ(set_week(A, A, &p), 0);
    is_the_week(A, 1, &p);
}

static const struct {
    const char *name;
    void (*run)(void);
} tests[] = {
#define T(f) {#f, f}
    T(what_there_is),
    T(active),
    T(random_weeks),
    T(full_day_and_week),
    T(refused_weeks),
    T(steps),
    T(no_time_zone),
    T(two_at_once),
    T(left_open),
    T(zone_goes),
    T(flash_fails),
    T(rights),
    T(apps_are_told),
    T(full_home),
    T(over_a_restart),
    T(slow_flash),
    T(given_up),
    T(water_week),
    T(water_targets),
    T(water_random_weeks),
    T(water_next_block),
    T(water_lost_end),
    T(water_lost_end_and_block),
    T(water_lost_off_and_block),
    T(water_block_after_hot),
    T(water_was_opentherm),
    T(water_and_the_page),
    T(water_and_a_zone_that_goes),
};

/* They run beside each other, four at a time. */
#ifndef WEEK_MAIN
#define WEEK_MAIN main
#endif
int WEEK_MAIN(int argc, char **argv);
int WEEK_MAIN(int argc, char **argv) {
    int      bad     = 0, status;
    unsigned running = 0;
    for (unsigned i = 0; i < sizeof tests / sizeof tests[0]; i++) {
        if (argc > 1 && strncmp(argv[1], tests[i].name, strlen(argv[1])) != 0) {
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
            tests[i].run();
            _exit(TEST_REPORT(tests[i].name) != 0);
        }
        running++;
    }
    for (; running != 0u; running--) {
        (void)wait(&status);
        bad += status != 0;
    }
    return bad != 0;
}
