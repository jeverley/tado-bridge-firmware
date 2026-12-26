/* What stays over a restart: the apps with their rules, and which endpoint each
 * room and device has. Storage answers later, so there is one request at a time,
 * and while it is open nothing else of the stack runs. */
#include "mt.h"

#include <string.h>

/* --- One request at a time ---------------------------------------------------- */
static struct {
    enum { IDLE, OPEN, DONE } state;
    enum matter_io     io;
    bool               write;
    uint8_t            app, what, n;
    void              *out;
    size_t             max, got;
    struct matter_part parts[MATTER_PARTS_MAX];
} job;

static enum matter_io run(void) {
    enum matter_record what = (enum matter_record)job.what;
    job.got                 = 0;
    job.io    = job.write ? matter_port_write(job.app, what, job.parts, job.n)
                          : matter_port_read(job.app, what, job.out, job.max, &job.got);
    job.state = job.io == MATTER_IO_BUSY ? OPEN : IDLE;
    return job.io;
}

bool mt_store_is_open(void) {
    return job.state == OPEN;
}

/* An answer is good only in the pass that it comes in. Whoever asked and is
 * gone by then would leave it for another request that looks the same. */
bool mt_store_step(void) {
    if (job.state != OPEN) {
        job.state = IDLE;
        return false;
    }
    if (run() == MATTER_IO_BUSY) {
        return false;
    }
    job.state = DONE;
    return true;
}

static bool is_answer(bool write, uint8_t app, enum matter_record what) {
    if (job.state != DONE || job.write != write || job.app != app || job.what != what) {
        return false;
    }
    job.state = IDLE;
    return true;
}

enum matter_io
mt_store_read(uint8_t app, enum matter_record what, void *out, size_t max, size_t *n) {
    if (job.state == OPEN) {
        return MATTER_IO_BUSY;
    }
    if (job.out == out && is_answer(false, app, what)) {
        *n = job.got;
        return job.io;
    }
    job.write = false;
    job.app   = app;
    job.what  = (uint8_t)what;
    job.out   = out;
    job.max   = max;
    (void)run();
    *n = job.got;
    return job.io;
}

enum matter_io
mt_store_write(uint8_t app, enum matter_record what, const struct matter_part *parts, unsigned n) {
    if (job.state == OPEN) {
        return MATTER_IO_BUSY;
    }
    if (is_answer(true, app, what)) {
        return job.io;
    }
    job.write = true;
    job.app   = app;
    job.what  = (uint8_t)what;
    job.n     = (uint8_t)n;
    job.out   = NULL;
    memset(job.parts, 0, sizeof job.parts);
    for (unsigned i = 0; i < n; i++) {
        job.parts[i] = parts[i];
    }
    return run();
}

/* --- The records --------------------------------------------------------------- */
#define VERSION   4u
#define RULE_LEN  (2u + 8u * MT_SUBJECTS + 7u * MT_TARGETS)
#define APP_LEN   (5u + 8u + 8u + MT_POINT + MT_KEY + 33u + RULE_LEN * MT_RULES)
#define TABLE_LEN (11u + 4u * MT_PLACES)
/* An app's record ends with its groups and then its key sets, as they are in memory. The key
 * sets are parts of their own, so that the copy need not have room for them. */
#define GROUPS_LEN (MT_GROUPS * sizeof(struct mt_group))
_Static_assert(1u + MT_KEYSETS <= MATTER_PARTS_MAX, "parts");
_Static_assert(APP_LEN + GROUPS_LEN + MT_KEYSETS * sizeof(struct mt_keyset) <= MATTER_RECORD_MAX,
               "one record");
/* The last place for records is no app's: it has the table of endpoints. */
#define TABLE_APP MT_APPS
#define AHEAD     32u /* endpoints that may be given out before the next writing */

/* A copy, so that what it was made from may change while it is written. */
static uint8_t buf[APP_LEN + GROUPS_LEN > TABLE_LEN ? APP_LEN + GROUPS_LEN : TABLE_LEN];

static uint8_t *put(uint8_t *p, uint64_t v, unsigned n) {
    while (n-- > 0u) {
        *p++ = (uint8_t)v;
        v >>= 8;
    }
    return p;
}
static uint64_t get(const uint8_t **p, unsigned n) {
    uint64_t v = 0;
    for (unsigned i = 0; i < n; i++) {
        v |= (uint64_t)*(*p)++ << (8u * i);
    }
    return v;
}
static uint8_t *put_bytes(uint8_t *p, const void *from, size_t n) {
    memcpy(p, from, n);
    return p + n;
}

static uint8_t sets_of(uint8_t app) {
    uint8_t n = 0;
    for (unsigned i = 0; i < MT_KEYSET_ROWS; i++) {
        n += mt_keysets[i].id != 0u && mt_keysets[i].app == app;
    }
    return n;
}

static size_t app_put(uint8_t app) {
    const struct mt_app *a = &mt_apps[app];
    uint8_t             *p = put(buf, VERSION, 1);
    p                      = put(p, a->index, 1);
    p                      = put(p, sets_of(app), 1);
    p                      = put(p, a->vendor, 2);
    p                      = put(put(p, a->fabric, 8), a->node, 8);
    p                      = put_bytes(p, a->root, MT_POINT);
    p                      = put_bytes(p, a->ipk, MT_KEY);
    p                      = put_bytes(p, a->label, sizeof a->label);
    for (unsigned i = 0; i < MT_RULES; i++) {
        const struct mt_rule *r = &mt_rules[app][i];
        p                       = put(put(p, r->privilege, 1), r->auth, 1);
        for (unsigned k = 0; k < MT_SUBJECTS; k++) {
            p = put(p, r->subjects[k], 8);
        }
        for (unsigned k = 0; k < MT_TARGETS; k++) {
            p = put(p, r->targets[k].cluster, 4);
            p = put(p, r->targets[k].endpoint, 2);
            p = put(p, r->targets[k].has, 1);
        }
    }
    for (unsigned i = 0; i < MT_GROUP_ROWS; i++) {
        if (mt_groups[i].id != 0u && mt_groups[i].app == app) {
            p = put_bytes(p, &mt_groups[i], sizeof mt_groups[i]);
        }
    }
    return (size_t)(p - buf);
}

static bool app_get(uint8_t app, const uint8_t *rec, size_t n) {
    struct mt_app *a = &mt_apps[app];
    const uint8_t *p = rec + 1;
    uint8_t        index, sets;
    if (n < APP_LEN || rec[0] != VERSION) {
        return false;
    }
    index = (uint8_t)get(&p, 1);
    sets  = (uint8_t)get(&p, 1);
    n -= APP_LEN;
    if (sets > MT_KEYSETS || n < sets * sizeof(struct mt_keyset)
        || (n -= sets * sizeof(struct mt_keyset)) % sizeof(struct mt_group) != 0u
        || n / sizeof(struct mt_group) > MT_GROUPS) {
        return false;
    }
    if (index == 0u || index > 254u || mt_app_by_index(index) != NULL) {
        return false;
    }
    a->vendor = (uint16_t)get(&p, 2);
    a->fabric = get(&p, 8);
    a->node   = get(&p, 8);
    memcpy(a->root, p, MT_POINT);
    memcpy(a->ipk, p + MT_POINT, MT_KEY);
    memcpy(a->label, p + MT_POINT + MT_KEY, sizeof a->label - 1u);
    p += MT_POINT + MT_KEY + sizeof a->label;
    for (unsigned i = 0; i < MT_RULES; i++) {
        struct mt_rule *r = &mt_rules[app][i];
        r->privilege      = (uint8_t)get(&p, 1);
        r->auth           = (uint8_t)get(&p, 1);
        for (unsigned k = 0; k < MT_SUBJECTS; k++) {
            r->subjects[k] = get(&p, 8);
        }
        for (unsigned k = 0; k < MT_TARGETS; k++) {
            r->targets[k].cluster  = (uint32_t)get(&p, 4);
            r->targets[k].endpoint = (uint16_t)get(&p, 2);
            r->targets[k].has      = (uint8_t)get(&p, 1);
        }
    }
    /* There may be fewer rows than there were, if the power went between the record of an app that
     * took some and the one of the app that gave them up. */
    const uint8_t *keys = p + n;
    for (unsigned i = 0; i < MT_GROUP_ROWS && n > 0u; i++) {
        struct mt_group *g = &mt_groups[i];
        if (g->id == 0u) {
            memcpy(g, p, sizeof *g);
            g->app = app;
            p += sizeof *g;
            n -= sizeof *g;
        }
    }
    p = keys;
    for (unsigned i = 0; i < MT_KEYSET_ROWS && sets > 0u; i++) {
        struct mt_keyset *k = &mt_keysets[i];
        if (k->id == 0u) {
            memcpy(k, p, sizeof *k);
            k->app = app;
            k->n   = k->n > MT_EPOCHS ? 0u : k->n; /* as loops go up to it */
            p += sizeof *k;
            sets--;
        }
    }
    if (n != 0u || sets != 0u) {
        matter_port_log("no room for the groups of app", index);
    }
    a->index = index;
    mt_app_derive(a);
    return true;
}

/* --- Endpoints ------------------------------------------------------------------ */
uint8_t         mt_last_index;
static uint16_t next_endpoint = 2;
static uint16_t left; /* so many may be given out: the record says they are used */
static bool     more; /* they are not enough */

/* It starts again after 65532 of them. */
static uint16_t after(uint16_t e, unsigned n) {
    return (uint16_t)(2u + (e - 2u + n) % 0xFFFCu);
}

uint16_t mt_endpoint_new(void) {
    while (left != 0u) {
        uint16_t e     = next_endpoint;
        bool     taken = false;
        next_endpoint  = after(e, 1);
        left--;
        for (unsigned i = 0; i < MT_PLACES; i++) {
            taken |= mt_places[i].endpoint == e;
        }
        if (!taken) {
            return e;
        }
    }
    if (!more) {
        more = true;
        mt_keep_table();
    }
    return 0;
}

static size_t table_put(void) {
    uint8_t *p = put(put(buf, VERSION, 1), mt_last_index, 1);
    p          = put(p, after(next_endpoint, more ? AHEAD : left), 2);
    p          = put(p, mt_boost, 1);
    p          = put(p, (uint16_t)mt_water_before, 2);
    p          = put(p, mt_event_ahead(), 4);
    for (unsigned i = 0; i < MT_PLACES; i++) {
        p = put(p, mt_places[i].endpoint, 2);
        p = put(p, mt_places[i].who & ~MT_SHOWN, 2);
    }
    return (size_t)(p - buf);
}

static void table_get(const uint8_t *rec, size_t n) {
    const uint8_t *p = rec + 1;
    if (n != TABLE_LEN || rec[0] != VERSION) {
        return;
    }
    mt_last_index   = (uint8_t)get(&p, 1);
    next_endpoint   = (uint16_t)get(&p, 2);
    mt_boost        = (uint8_t)get(&p, 1);
    mt_water_before = (int16_t)get(&p, 2);
    if (mt_boost == 0u) {
        mt_water_before = 0; /* of one that is over */
    }
    mt_event_start((uint32_t)get(&p, 4));
    for (unsigned i = 0; i < MT_PLACES; i++) {
        mt_places[i].endpoint = (uint16_t)get(&p, 2);
        mt_places[i].who      = (uint16_t)get(&p, 2);
    }
}

/* --- What is still to be written or removed ------------------------------------- */
/* A bit for each: the records to remove, by app, the app's own first, as the
 * others are nobody's without it; then the apps to write; then the table. */
#define FORGET(app, what) (3u * (app) + (what))
#define WRITE_APP(app)    (FORGET(MT_APPS, 0) + (app))
#define WRITE_TABLE       WRITE_APP(MT_APPS)
#define JOBS              (WRITE_TABLE + 1u)
#define BIT(i)            ((uint32_t)1 << (i))
_Static_assert(MATTER_RECORD_APP == 0 && MATTER_RECORDS == 3, "FORGET()");
#define RETRY_MS 5000u

static uint32_t want, failed, retry_at;
static uint8_t  doing = JOBS; /* JOBS: nothing */
static size_t   doing_n;
static bool     doing_more;
static uint32_t doing_events;

static void wants(uint32_t bits) {
    want |= bits;
    failed &= ~bits;
}

void mt_keep_table(void) {
    wants(BIT(WRITE_TABLE));
}

void mt_keep_app(uint8_t app) {
    /* One that is still pairing is kept when that is done, and all at once. */
    if (app != mt_failsafe.app && !mt_app_is_leaving(app)) {
        wants(BIT(WRITE_APP(app)));
    }
}

void mt_keep_paired(uint8_t app) {
    wants(BIT(WRITE_APP(app)));
}

void mt_keep_drop(uint8_t app) {
    want &= ~BIT(WRITE_APP(app));
    failed &= ~BIT(WRITE_APP(app));
}

enum mt_status mt_keep_result(uint8_t app) {
    uint32_t b = BIT(WRITE_APP(app));
    return (failed & b) != 0u                            ? MT_S_FAILURE
           : (want & b) != 0u || doing == WRITE_APP(app) ? MT_S_AGAIN
                                                         : MT_S_OK;
}

void mt_keep_forget(uint8_t app) {
    mt_keep_drop(app);
    wants(7u * BIT(FORGET(app, 0)));
}

bool mt_keep_is_forgotten(uint8_t app) {
    return (want & 7u * BIT(FORGET(app, 0))) == 0u
           && (doing == JOBS || doing >= WRITE_APP(0) || doing / 3u != app);
}

bool mt_keep_is_stuck(uint8_t app) {
    return (failed & BIT(FORGET(app, MATTER_RECORD_APP))) != 0u;
}

/* The flash takes 100,000 erasures. Each app may write a few times in a row, and in the
 * long run once in ten minutes. What all apps write in the same place, or can get around
 * their own limit with, has a limit for all of them together: once in an hour in the long
 * run, or in ten minutes for schedules, which the flash stands for years. */
#define IN_A_ROW       20u
#define WEEKS_IN_A_ROW 60u
/* Setting up is one change for each room in each group: 17 in all four are 68. */
#define GROUPS_IN_A_ROW 120u
static struct {
    uint32_t at;
    uint8_t  n;
} often[MT_APPS + 6u];

static bool has_turn(unsigned who, unsigned most, uint32_t every_ms) {
    uint32_t past = (mt_now - often[who].at) / every_ms;
    often[who].n  = often[who].n > past ? (uint8_t)(often[who].n - past) : 0u;
    often[who].at = often[who].n == 0u ? mt_now : often[who].at + past * every_ms;
    if (often[who].n >= most) {
        return false;
    }
    often[who].n++;
    return true;
}

bool mt_keep_has_turn(uint8_t app) {
    return app >= MT_APPS || has_turn(app, IN_A_ROW, 600000u);
}

bool mt_keep_names_have_turn(void) {
    return has_turn(MT_APPS, IN_A_ROW, 3600000u);
}

bool mt_keep_pairing_has_turn(void) {
    return has_turn(MT_APPS + 1u, IN_A_ROW, 3600000u);
}

/* Each room's schedule has a place of its own in the flash, and an evening in which the
 * owner makes them all takes many. */
bool mt_keep_weeks_have_turn(void) {
    return has_turn(MT_APPS + 2u, WEEKS_IN_A_ROW, 600000u);
}

/* Groups: of all apps together. */
bool mt_keep_groups_have_turn(void) {
    return has_turn(MT_APPS + 3u, GROUPS_IN_A_ROW, 600000u);
}

/* Each boost of the hot water writes the table when it begins and when it is over. The end has
 * no limit, as it has to come. */
bool mt_keep_boosts_have_turn(void) {
    return has_turn(MT_APPS + 4u, IN_A_ROW, 600000u);
}

/* Numbers of events, 64 for each writing. An app that sends one command after another makes many.
 */
bool mt_keep_events_have_turn(void) {
    return has_turn(MT_APPS + 5u, IN_A_ROW, 600000u);
}

/* One that has just paired has a few, whatever the one before it used up. */
void mt_keep_new(uint8_t app) {
    if (often[app].n > IN_A_ROW - 5u) {
        often[app].n = IN_A_ROW - 5u;
    }
}

static bool begin(void) {
    uint32_t now = mt_due(retry_at) ? want : want & ~failed;
    if (now == 0u) {
        return false;
    }
    doing = 0;
    while ((now & BIT(doing)) == 0u) {
        doing++;
    }
    want &= ~BIT(doing);
    if (doing == WRITE_TABLE) {
        doing_more   = more;
        doing_events = mt_event_ahead();
        doing_n      = table_put();
    } else if (doing >= WRITE_APP(0)) {
        doing_n = app_put((uint8_t)(doing - WRITE_APP(0)));
    }
    return true;
}

bool mt_keep_poll(bool answered) {
    if (doing == JOBS && (answered || !begin())) {
        return false;
    }
    struct matter_part parts[MATTER_PARTS_MAX] = {{buf, doing_n}};
    enum matter_io     io;
    if (doing < WRITE_APP(0)) {
        io = mt_store_write(doing / 3u, (enum matter_record)(doing % 3u), NULL, 0);
    } else if (doing == WRITE_TABLE) {
        io = mt_store_write(TABLE_APP, MATTER_RECORD_APP, parts, 1);
    } else {
        uint8_t  app = (uint8_t)(doing - WRITE_APP(0));
        unsigned n   = 1;
        for (unsigned i = 0; i < MT_KEYSET_ROWS; i++) {
            if (mt_keysets[i].id != 0u && mt_keysets[i].app == app) {
                parts[n++] = (struct matter_part){&mt_keysets[i], sizeof mt_keysets[i]};
            }
        }
        io = mt_store_write(app, MATTER_RECORD_APP, parts, n);
    }
    if (io == MATTER_IO_BUSY) {
        return true;
    }
    if (io == MATTER_IO_FAILED) {
        matter_port_log("a record could not be written, tried again soon", doing);
        want |= BIT(doing);
        failed |= BIT(doing);
        retry_at = mt_now + RETRY_MS;
    } else {
        failed &= ~BIT(doing);
        if (doing == WRITE_TABLE) {
            mt_event_kept(doing_events);
            left = doing_more ? AHEAD : left;
            more = more && !doing_more;
        }
    }
    mt_wipe(buf, sizeof buf);
    doing = JOBS;
    return true;
}

uint32_t mt_keep_next(void) {
    return job.state == OPEN        ? 10u
           : (want & ~failed) != 0u ? 0u
           : want == 0u             ? UINT32_MAX
           : mt_due(retry_at)       ? 0u
                                    : retry_at - mt_now;
}

/* --- At the start ---------------------------------------------------------------- */
bool mt_ready;

/* A record is read to where messages are taken in, which begins once all are read. */
bool mt_keep_load(void) {
    static uint8_t app, tries;
    uint8_t       *rec = mt_rx.buf;
    size_t         n;
    enum matter_io io = mt_store_read(app, MATTER_RECORD_APP, rec, sizeof mt_rx.buf, &n);
    if (io == MATTER_IO_BUSY) {
        return false;
    }
    if (io == MATTER_IO_FAILED && ++tries < 3u) {
        return true;
    }
    tries = 0;
    if (io == MATTER_IO_FAILED) {
        /* It stays there: the next start may be able to read it. */
        matter_port_log("a record could not be read", app);
    } else if (app == TABLE_APP) {
        table_get(rec, n);
    } else if (!app_get(app, rec, n)) {
        /* What a pairing left that the power ended, or a removal. */
        mt_keep_forget(app);
    }
    mt_wipe(rec, sizeof mt_rx.buf);
    if (app++ == TABLE_APP) {
        app                                  = 0;
        mt_ready                             = true;
        mt_event_add(MT_E_STARTED, 0)->value = MT_SOFTWARE;
        mt_event_add(MT_E_WHY, 0)->value     = (uint32_t)matter_port_boot();
        matter_port_groups_changed();
        matter_port_log("ready, apps", matter_apps_count());
        mt_mdns_announce();
    }
    return true;
}
