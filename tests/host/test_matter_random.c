/* Matter under random bad messages, with the memory checkers on: test_matter_random [first seed]
 * [seeds]. It takes the messages that test_matter.c really sends, damages them, and sends them as
 * an app that may do everything, as one that may only look, as one that is still pairing, and as
 * a stranger who also sends old datagrams again. Whatever comes, the bridge ends its work, no
 * byte beyond a message is read, no key goes out, and nobody does more than it may.
 *
 * Built with -DLIBFUZZER and clang's -fsanitize=fuzzer it looks for new paths by itself
 * (matter/fuzz.sh). */
#define _GNU_SOURCE
#define EVENT_MAIN event_main
#include "test_matter_event.c"
#define GROUP_IN_ANOTHER
#include "test_matter_group.c"

#include <sanitizer/asan_interface.h>

/* --- What the real ones send ------------------------------------------------------------ */
struct message {
    uint16_t proto, n;
    uint8_t  secure, op;
    uint8_t  p[1200];
};
static struct message corpus[2000];
static unsigned       corpus_n;

static void collects(bool secure, uint16_t proto, uint8_t op, const uint8_t *p, size_t n) {
    if (corpus_n == sizeof corpus / sizeof *corpus || n > sizeof corpus->p) {
        return;
    }
    for (unsigned i = 0; i < corpus_n; i++) {
        if (corpus[i].op == op && corpus[i].n == n && corpus[i].secure == secure
            && memcmp(corpus[i].p, p, n) == 0) {
            return;
        }
    }
    struct message *m = &corpus[corpus_n++];
    *m                = (struct message){proto, (uint16_t)n, secure, op, {0}};
    memcpy(m->p, p, n);
}

/* --- Senders ------------------------------------------------------------------------------ */
enum { ADMIN_APP, LOOKS, PAIRING, SENDERS }; /* places in `crowd` */
enum { STRANGER = SENDERS, RAW, OLD, FINDS, OWNER, WAITS, TO_GROUP, KINDS };
/* One step of an input: its kind, an operation, bits, a length of 2 bytes, the bytes. */
#define STEP_HEAD 5u
enum { SAME_TALK = 1, HURRIED = 2, OTHER_PROTO = 4 };

static struct {
    uint8_t p[MATTER_MTU];
    size_t  n;
} old[16]; /* what came by on the network, from any sender */
static unsigned old_n;

static void deliver(const uint8_t *m, size_t n) {
    static uint8_t copy[MATTER_MTU + 40u];
    if (n <= MATTER_MTU) {
        memcpy(old[old_n % 16u].p, m, n);
        old[old_n++ % 16u].n = n;
    }
    /* At the end of its memory, so that a read beyond it shows. */
    memcpy(copy + sizeof copy - n, m, n);
    ASAN_UNPOISON_MEMORY_REGION(mt_rx.buf, sizeof mt_rx.buf);
    (void)matter_receive(&us, copy + sizeof copy - n, n);
}

/* A pass is a millisecond at least. A message can wait for as long as the bridge
 * sends an answer again that nobody acknowledges. */
#define LONG 60000u
/* False if the bridge does not come to rest. */
static bool work(unsigned passes) {
    for (unsigned i = 0; i < passes; i++, now++) {
        ASAN_UNPOISON_MEMORY_REGION(mt_rx.buf, sizeof mt_rx.buf);
        home_run(now);
        /* With a timer due the message can be dropped in this pass, and another part then
         * uses the memory. */
        if (mt_rx.n != 0u && matter_next_ms(now) != 0u) {
            ASAN_POISON_MEMORY_REGION(mt_rx.buf + mt_rx.n, sizeof mt_rx.buf - mt_rx.n);
        }
        if (!matter_poll(now) && !mt_store_is_open()) {
            ASAN_UNPOISON_MEMORY_REGION(mt_rx.buf, sizeof mt_rx.buf);
            return true;
        }
    }
    ASAN_UNPOISON_MEMORY_REGION(mt_rx.buf, sizeof mt_rx.buf);
    return passes < LONG;
}

static void post(bool secure, uint8_t op, uint8_t bits, const uint8_t *p, size_t n) {
    static uint8_t m[MATTER_MTU + 40u];
    uint8_t        no[13] = {0};
    size_t         head   = secure ? 8 : 16;
    bool           first  = (bits & SAME_TALK) == 0u;
    app.exch              = first ? (uint16_t)(app.exch + 1u) : app.exch;
    memset(m, 0, 32);
    m[0] = secure ? 0 : 4;
    put_le(m + 1, secure ? app.peer_session : 0u, 2);
    put_le(m + 4, secure ? app.ctr++ : app.plain_ctr++, 4);
    if (!secure) {
        put_le(m + 8, 0x1122334455667788u, 8);
    }
    m[head]     = (uint8_t)(1u | 4u | (first ? 0u : 2u));
    m[head + 1] = op;
    put_le(m + head + 2, app.exch, 2);
    put_le(m + head + 4, secure == ((bits & OTHER_PROTO) == 0u), 2);
    size_t at = head + 6u;
    if (!first) {
        put_le(m + at, app.theirs, 4);
        at += 4u;
    }
    n = n > MATTER_MTU - at - MT_TAG ? MATTER_MTU - at - MT_TAG : n;
    memcpy(m + at, p, n);
    n += at;
    if (secure) {
        put_le(no + 1, get_le(m + 4, 4), 4);
        put_le(no + 5, app.node, 8);
        CHECK(mt_seal(app.to, no, m, head, m + head, n - head));
        n += MT_TAG;
    }
    sent.n = 0;
    deliver(m, n);
}

/* What an answer says, so that a conversation can go on, and that no key is in it. */
static uint8_t secrets[40][MT_PRIV];
static uint8_t secret_len[40];
static size_t  secrets_n;
static void    is_secret(const uint8_t *p, size_t n) {
    memcpy(secrets[secrets_n], p, n);
    secret_len[secrets_n++] = (uint8_t)n;
}
/* What the sender itself sent in `input` is no secret to it. */
static void answer_look(const uint8_t *input, size_t input_n) {
    uint8_t m[MATTER_MTU], no[13] = {0};
    size_t  n = sent.n;
    if (n < 26u) {
        return;
    }
    memcpy(m, sent.p, n);
    app.theirs = (uint32_t)get_le(m + 4, 4);
    if (get_le(m + 1, 2) != 0u) {
        memcpy(no + 1, m + 4, 4);
        put_le(no + 5, app.peer, 8);
        if (!mt_unseal(app.from, no, m, 8, m + 8, n - 8u - MT_TAG)) {
            return; /* for another connection */
        }
    }
    for (unsigned i = 0; i < secrets_n; i++) {
        CHECK(memmem(m, n, secrets[i], secret_len[i]) == NULL
              || memmem(input, input_n, secrets[i], secret_len[i]) != NULL);
    }
}

/* --- One input ------------------------------------------------------------------------------- */
/* Everything as it was before: the stack, its storage, and the apps. */
static uint8_t *stack_was;
static struct {
    struct app app;
    uint32_t   now;
    uint8_t    pub[MT_POINT];
    uint8_t    crowd[sizeof crowd], records[sizeof records];
    uint32_t   group_ctr;
} was;

static void remember_all(void) {
    size_t zero = (size_t)(__stop_mt_zero - __start_mt_zero),
           data = (size_t)(__stop_mt_data - __start_mt_data);
    stack_was   = malloc(zero + data);
    copy(stack_was, __start_mt_zero, zero);
    copy(stack_was + zero, __start_mt_data, data);
    was.app       = app;
    was.now       = now;
    was.group_ctr = from.ctr;
    memcpy(was.pub, csr_pub, MT_POINT);
    memcpy(was.crowd, crowd, sizeof crowd);
    memcpy(was.records, records, sizeof records);
}
static void back_to_start(void) {
    size_t zero = (size_t)(__stop_mt_zero - __start_mt_zero);
    ASAN_UNPOISON_MEMORY_REGION(mt_rx.buf, sizeof mt_rx.buf);
    copy(__start_mt_zero, stack_was, zero);
    copy(__start_mt_data, stack_was + zero, (size_t)(__stop_mt_data - __start_mt_data));
    app      = was.app;
    now      = was.now;
    from.ctr = was.group_ctr;
    memcpy(csr_pub, was.pub, MT_POINT);
    memcpy(crowd, was.crowd, sizeof crowd);
    memcpy(records, was.records, sizeof records);
    crowd_at = ADMIN_APP;
    calls    = 0;
    old_n    = 0;
    sent.n   = 0; /* an answer to the last input is none to this one */
    home_first();
    CHECK(home_do("plan 1 1800"));
}

static unsigned weeks; /* that were written by an input */
static bool     one_input(const uint8_t *d, size_t n) {
    struct mt_rule   rules[MT_APPS][MT_RULES];
    struct mt_group  groups[MT_GROUP_ROWS];
    struct mt_keyset keysets[MT_KEYSET_ROWS];
    bool             trusted = false, rests = true;
    const uint8_t   *input   = d;
    const size_t     input_n = n;
    back_to_start();
    memcpy(rules, mt_rules, sizeof rules);
    memcpy(groups, mt_groups, sizeof groups);
    memcpy(keysets, mt_keysets, sizeof keysets);
    const unsigned weeks_before = weeks, sent_before = home_sent, apps = matter_apps_count();
    while (n >= STEP_HEAD) {
        unsigned kind = d[0] % KINDS, op = d[1], bits = d[2];
        size_t   len = get_le(d + 3, 2);
        d += STEP_HEAD;
        n -= STEP_HEAD;
        len = len > n ? n : len;
        len = len > MATTER_MTU + 40u ? MATTER_MTU + 40u : len;
        if (kind < SENDERS) {
            be(kind);
            /* Who pairs is trusted too: it knows the code. */
            trusted |= kind != LOOKS;
            post(true, (uint8_t)op, (uint8_t)bits, d, len);
        } else if (kind == STRANGER) {
            be(SENDERS);
            post(false, (uint8_t)op, (uint8_t)bits, d, len);
        } else if (kind == RAW) {
            deliver(d, len);
        } else if (kind == OLD && old_n != 0u) {
            unsigned i = op % (old_n < 16u ? old_n : 16u);
            uint8_t  m[MATTER_MTU];
            size_t   k = old[i].n;
            memcpy(m, old[i].p, k);
            if (k > 8u && len != 0u) { /* or damaged on its way */
                m[(size_t)d[0] * k / 256u] ^= (uint8_t)bits;
            }
            deliver(m, k);
        } else if (kind == FINDS) {
            matter_mdns_receive(&us, d, len > MATTER_MTU ? MATTER_MTU : len);
        } else if (kind == OWNER) {
            const struct bridge_apps *p = bridge_apps_get();
            trusted                     = true;
            if (op % 4u == 0u) {
                (void)p->remove((uint16_t)(1u + bits % 3u));
            } else if (op % 4u == 1u) {
                (void)p->window_open();
            } else if (op % 4u == 2u) {
                p->window_close();
            } else {
                (void)home_do(bits % 2u != 0u ? "temp 1 2110" : "leave 3");
            }
        } else if (kind == TO_GROUP) {
            /* From one who has the group's key. */
            static uint8_t m[1400];
            trusted       = true;
            from.security = (uint8_t)((bits & 1u) << 7);
            from.ctr += bits >> 4;
            deliver(m, seal(m, (uint8_t)op, d, len > 1200u ? 1200u : len));
        } else {
            now += op * 300u;
        }
        d += len;
        n -= len;
        now += 5;
        rests = work((bits & HURRIED) != 0u ? bits >> 3 : LONG) && rests;
        answer_look(input, input_n);
        if (sent.n != 0u && kind < SENDERS && (bits & HURRIED) == 0u) {
            thanks(true);
        }
    }
    rests = work(LONG) && rests;
    CHECK(rests);
    for (unsigned i = 1; i <= 2u; i++) {
        CHECK(zone(i)->target_c100 >= 500 && zone(i)->target_c100 <= 2500);
    }
    /* Whatever was written, a zone has a week that the bridge takes, and an app can read it. */
    for (uint8_t i = 1; i <= 2u; i++) {
        uint8_t        week[BRIDGE_SCHEDULE_MAX];
        size_t         week_n = 0;
        enum bridge_rc rc     = page_get(i, week, &week_n);
        CHECK(rc == BRIDGE_OK || rc == BRIDGE_NO_SCHEDULE || rc == BRIDGE_NO_ZONE);
        CHECK(rc != BRIDGE_OK || bridge_schedule_set(i, week, week_n) == BRIDGE_OK);
        weeks += rc == BRIDGE_OK && (week_n != 5u || i == 2u); /* not the one at first */
    }
    if (!trusted) {
        CHECK_EQ(weeks, weeks_before);
        CHECK_EQ(bridge_schedule_count_get(), 1);
        CHECK_EQ(home_sent, sent_before);
        CHECK_EQ(matter_apps_count(), apps);
        CHECK(memcmp(rules, mt_rules, sizeof rules) == 0);
        CHECK(memcmp(groups, mt_groups, sizeof groups) == 0);
        CHECK(memcmp(keysets, mt_keysets, sizeof keysets) == 0);
        CHECK(memcmp(was.records, records, sizeof records) == 0);
    }
    return trusted;
}

/* Once all are quiet, the app that was there connects again, unless one that may has changed
 * that, and a new one pairs. */
static void still_well(bool trusted) {
    for (unsigned i = 0; i < (trusted ? 200u : 20u); i++) { /* a time limit is at most 15 minutes */
        now += 5000;
        settle();
    }
    if (!trusted) {
        be(ADMIN_APP);
        CHECK(connect(true));
        CHECK_EQ(label("Well"), 0);
    }
    const struct bridge_apps *p = bridge_apps_get();
    struct bridge_app         a;
    while (matter_apps_count() > 3u && p->get(0, &a)) {
        CHECK_EQ(p->remove(a.id), BRIDGE_OK);
        settle();
    }
    p->window_close();
    settle();
    page = p;
    page_open();
    be(10);
    pair_as(code_of(code_text));
}

static unsigned group_from, group_to; /* those of the corpus that are about groups */
#define WEEK_MS (7u * 24u * 3600u * 1000u)
static void begin_all(void) {
    test_known();
    remember();
    home_reset();
    matter_init(now);
    /* What the tests send is what is damaged. */
    overhears = collects;
    test_pairing();
    test_rules();
    now += 10000;
    settle();
    CHECK(connect(true));
    remove_app();
    window_open();
    pair_and_connect();
    test_zones();
    test_setting();
    test_told();
    test_zones_change();
    test_subscriptions();
    news.n = 0;
    test_devices();
    test_quiet();
    test_hot_water();
    news.n = 0;
    test_rules_written();
    test_window();
    now += WEEK_MS - now % WEEK_MS; /* the next ones start on a Wednesday at noon, as home.h */
    settle();
    what_there_is();
    active();
    full_day_and_week();
    refused_weeks();
    steps();
    boosts();
    refusals();
    events_in = NULL;
    sets();
    maps_and_members();
    group_from = corpus_n;
    to_all_zones();
    nothing_else();
    group_to = corpus_n;
    /* Then the home that they come to: an app, one of the same that may only look, one pairing. */
    start_anew();
    crowd_at = ADMIN_APP;
    window_open();
    pair_and_connect();
    CHECK_EQ(label("Home"), 0);
    epochs();
    CHECK_EQ(read_all(MT_ANY_EP, ABOUT, 5) != 0u, 1);
    water = named("Hot water");
    set_up();
    for (unsigned i = 0; i < 16u; i++) {
        epoch[0][i] ^= 0xA5u;
    }
    CHECK_EQ(set_one(42), 0);
    is_secret(epoch[0], MT_KEY);
    is_secret(set_of(0)->key[0], MT_KEY);
    uint8_t *codes = records[0][MATTER_RECORD_CREDS].p;
    is_secret(codes + 4, MT_PRIV);
    is_secret(app.ipk, MT_KEY);
    is_secret(mt_apps[0].ipk_used, MT_KEY);
    pair_another(1234567, LOOKS);
    is_secret(records[1][MATTER_RECORD_CREDS].p + 4, MT_PRIV);
    is_secret(app.ipk, MT_KEY);
    mt_rules[1][0].privilege = MT_VIEW;
    be(ADMIN_APP);
    window_open();
    be(PAIRING);
    new_app();
    CHECK(pase(code_of(code_text)));
    CHECK_EQ(arm(900), 0);
    for (unsigned i = 0; i < MT_SESSIONS; i++) {
        if (mt_sessions[i].state != MT_FREE) {
            is_secret(mt_sessions[i].in, MT_KEY);
            is_secret(mt_sessions[i].out, MT_KEY);
        }
    }
    be(SENDERS);
    new_app();
    be(ADMIN_APP);
    overhears = NULL;
    remember_all();
    keep_busy(); /* with the shortest messages. Built with clang (fuzz.sh) a byte too many shows. */
    settle();
}

#ifdef LIBFUZZER
int LLVMFuzzerInitialize(int *argc, char ***argv);
int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n);
int LLVMFuzzerInitialize(int *argc, char ***argv) {
    (void)argc;
    (void)argv;
    setvbuf(stdout, NULL, _IONBF, 0); /* what failed shows before it stops */
    begin_all();
    printf("%u messages of real ones\n", corpus_n);
    /* What the tests send, to begin with: SEEDS is the folder for it. */
    const char *to = getenv("SEEDS");
    for (unsigned i = 0; to != NULL && i < corpus_n; i++) {
        const struct message *m = &corpus[i];
        char                  name[300];
        snprintf(name, sizeof name, "%s/m%04u", to, i);
        uint8_t head[STEP_HEAD] = {
            m->secure ? ADMIN_APP : STRANGER, m->op, 0, (uint8_t)m->n, (uint8_t)(m->n >> 8)};
        FILE *f = fopen(name, "wb");
        if (f != NULL) {
            fwrite(head, 1, sizeof head, f);
            fwrite(m->p, 1, m->n, f);
            fclose(f);
        }
    }
    return 0;
}
int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n) {
    (void)one_input(d, n);
    if (t_failed != 0) {
        abort();
    }
    return 0;
}
#else
static size_t damage(uint8_t *p, size_t n, size_t max) {
    static const uint8_t odd[] = {
        0, 1, 0x7F, 0x80, 0xFF, 0x18, 0x15, 0x16, 0x17, 0x30, 0x31, 0x32, 0x27, 0x2C};
    for (unsigned k = dice(4); k > 0u && n > 0u; k--) {
        size_t at = dice((uint32_t)n), len = 1u + dice((uint32_t)(n - at));
        switch (dice(7)) {
            case 0:
                p[at] = (uint8_t)dice(256);
                break;
            case 1:
                p[at] = odd[dice(sizeof odd)];
                break;
            case 2:
                p[at] ^= (uint8_t)(1u << dice(8));
                break;
            case 3: /* cut off */
                n = at;
                break;
            case 4: /* a part is missing */
                memmove(p + at, p + at + len, n - at - len);
                n -= len;
                break;
            case 5: /* a part comes twice */
                if (n + len <= max) {
                    memmove(p + at + len, p + at, n - at);
                    n += len;
                }
                break;
            default: { /* a part of another message */
                const struct message *m  = &corpus[dice(corpus_n)];
                size_t                k2 = m->n < max - at ? m->n : max - at;
                memcpy(p + at, m->p, k2);
                n = at + k2 > n ? at + k2 : n;
            }
        }
    }
    return n;
}

/* A real message about schedules: a step of an edit, or 3 for the week itself. Most are for
 * zone 1, so that often all of them are for the same. */
static const struct message *of_an_edit(unsigned step) {
    static const uint8_t atomic[] = {0x24, 0x02, 0xFE, 0x18, 0x35, 0x01, 0x24, 0x00},
                         week[] = {0x24, 0x04, 0x51}, zone_1[] = {0x24, 0x02, 0x02},
                         begins[] = {0x24, 0x00, 0x02, 0x25, 0x01, 0x01, 0x02, 0x24, 0x02,
                                     0xFE, 0x18, 0x35, 0x01, 0x24, 0x00, 0x00, 0x36, 0x01,
                                     0x04, 0x51, 0x18, 0x25, 0x02, 0x30, 0x75};
    const bool           any      = dice(8) == 0u;
    for (;;) {
        const struct message *m  = &corpus[dice(corpus_n)];
        const uint8_t        *at = m->op == 8u ? memmem(m->p, m->n, atomic, sizeof atomic) : NULL;
        if (step == 3u) {
            if (m->op == 6u && memmem(m->p, m->n, week, sizeof week) != NULL
                && (any || memmem(m->p, m->n, zone_1, sizeof zone_1) != NULL)) {
                return m;
            }
        } else if (at != NULL && at[sizeof atomic] == step
                   && (any
                       || memmem(m->p, m->n, begins, step == BEGIN ? sizeof begins : 3u) != NULL)) {
            return m;
        }
    }
}
/* An edit with one or more of its messages damaged. */
static bool random_edit(void) {
    static uint8_t d[6u * (STEP_HEAD + 1300u)];
    size_t         n       = 0;
    const uint8_t  order[] = {BEGIN, 3, 3, COMMIT, ROLLBACK};
    unsigned       who     = dice(8) == 0u ? LOOKS : ADMIN_APP;
    for (unsigned i = 0; i < sizeof order; i++) {
        if (i != 0u && dice(5) == 0u) {
            continue;
        }
        const struct message *m   = of_an_edit(order[i]);
        size_t                len = m->n;
        memcpy(d + n + STEP_HEAD, m->p, len);
        len      = dice(order[i] == 3u ? 2 : 8) == 0u ? damage(d + n + STEP_HEAD, len, 1290) : len;
        d[n]     = (uint8_t)who;
        d[n + 1] = m->op;
        d[n + 2] = 0;
        put_le(d + n + 3, len, 2);
        n += STEP_HEAD + len;
    }
    return one_input(d, n);
}

static bool random_input(void) {
    if (dice(4) == 0u) {
        return random_edit();
    }
    static uint8_t d[12u * (STEP_HEAD + 1300u)];
    size_t         n = 0;
    for (unsigned steps = 1u + dice(10); steps > 0u; steps--) {
        const struct message *m    = &corpus[dice(corpus_n)];
        uint8_t               kind = (uint8_t)dice(KINDS);
        while (kind < SENDERS && !m->secure) {
            m = &corpus[dice(corpus_n)];
        }
        while (kind == STRANGER && m->secure && dice(8) != 0u) {
            m = &corpus[dice(corpus_n)];
        }
        while (kind == TO_GROUP && m->op != 6u && m->op != 8u) {
            m = &corpus[group_from + dice(group_to - group_from)];
        }
        uint8_t *p   = d + n + STEP_HEAD;
        size_t   len = m->n;
        memcpy(p, m->p, len);
        len = damage(p, len, 1290);
        if (kind == RAW && dice(8) == 0u) {
            len = 1270u + dice(20);
        } else if (kind == RAW && dice(4) != 0u) {
            /* A head that is taken: not encrypted, or of a connection there is. */
            const struct mt_session *c = &mt_sessions[dice(MT_SESSIONS)];
            p[0]                       = (uint8_t)dice(8);
            put_le(p + 1, dice(2) != 0u ? c->id : 0u, 2);
            p[3] = 0;
            len  = dice(2) != 0u ? dice(48) : len;
        }
        d[n]     = kind;
        d[n + 1] = dice(12) == 0u ? (uint8_t)dice(256) : m->op;
        d[n + 2] = (uint8_t)(dice(3) == 0u ? dice(256) : dice(2));
        put_le(d + n + 3, len, 2);
        n += STEP_HEAD + len;
    }
    return one_input(d, n);
}

int main(int argc, char **argv) {
    uint32_t       seed  = argc > 1 ? (uint32_t)atoi(argv[1]) : 1u;
    const uint32_t seeds = argc > 2 ? (uint32_t)atoi(argv[2]) : 4u;
    begin_all();
    printf("%u messages of real ones\n", corpus_n);
    for (uint32_t last_seed = seed + seeds; seed < last_seed && t_failed == 0; seed++) {
        random_state = seed * 0x9E3779B97F4A7C15u + 1u;
        for (unsigned i = 0; i < 1500u && t_failed == 0; i++) {
            bool trusted = random_input();
            if (i % 100u == 0u) {
                still_well(trusted);
            }
        }
        if (t_failed != 0) {
            printf("seed %u\n", (unsigned)seed);
        }
    }
    printf("%u weeks were written\n", weeks);
    CHECK(weeks > 100u);
    return TEST_REPORT("test_matter_random");
}
#endif
