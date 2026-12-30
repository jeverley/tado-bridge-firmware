/* Schedules with no server (bridge/coordinator/schedule.h). */
#include "coordinator/schedule.h"

#include "coordinator/manual.h"
#include "coordinator/time_zone.h"
#include "storage/schedule_store.h"

#include "bridge_internal.h"
#include "messaging/exchange.h"
#include "model/device.h"
#include "model/zone.h"
#include "storage/kvs.h"
#include "storage/snapshot.h"

#include <string.h>

#define ZONE_MIN      (BRIDGE_TARGET_C100_MIN / 10u) /* 0.1 C */
#define ZONE_MAX      (BRIDGE_TARGET_C100_MAX / 10u)
#define HOT_WATER_MIN (BRIDGE_HOT_WATER_C100_MIN / 10u) /* freedo docs/API.md, 30 to 65 C */
#define HOT_WATER_MAX (BRIDGE_HOT_WATER_C100_MAX / 10u)
#define DAY_MIN       1440u
#define NOTHING       0xFFFFu
#define BACK_MAX_S    3600  /* a clock set back by less than this waits instead */
#define LOOK_AGAIN_S  1800u /* clocks change on a whole or half hour */
#define FLASH_AGAIN_S 60u   /* after a read or a write that failed */

#define HDR_MAX 4u /* zone, flags and a duration before the schedule */
_Static_assert(HDR_MAX + BRIDGE_SCHEDULE_MAX == SCHEDULE_STORE_MAX, "a schedule fits its record");
_Static_assert(BRIDGE_ZONES_MAX + 1u == SCHEDULE_STORE_SLOTS, "a slot for every zone");

/* A zone with a schedule, in the store's slot of the same number. */
static struct run {
    bool     used;
    bool     drop;     /* its record is to be emptied */
    bool     ends_due; /* its record is to take ends_min */
    bool     wanted;   /* schedule_get() asked for it */
    bool     known;    /* what follows is what the schedule says, until next */
    bool     on;
    bool     owed;       /* the block change is to end the manual change ... */
    bool     over;       /* ... or its duration being over is */
    bool     rule_known; /* ends_min is the record's, or newer */
    uint8_t  zone;
    uint8_t  changes; /* owed only if this is still the manual change (exchange_program) */
    int16_t  c100;
    uint16_t ends_min; /* of a manual change: ENDS_NEXT, ENDS_NEVER, or so many minutes */
    uint16_t block;    /* the block in force, day << 11 | minute, or NOTHING */
    uint16_t sent;     /* the target last written, or NOTHING */
    uint32_t next;     /* UTC */
    uint32_t sent_ms, flash_ms;
    bool     flash_failed;
} runs[SCHEDULE_STORE_SLOTS];

static struct time_zone       tz;
static bool                   tz_known;
static uint32_t               looked_ms, time_now;
static bool                   started, looked, timed, waiting;
static bool                   setting;   /* the job writes a new schedule */
static unsigned               job, held; /* slots: of the job, and whose schedule the buffer has */
static struct schedule_counts counts;
static uint8_t                changed[BRIDGE_ZONE_NUMBER_MAX / 8u + 1u]; /* a bit per zone */
static bool                   tz_changed;

#define ENDS_NEXT  0u
#define ENDS_NEVER 0xFFFFu

/* --- A record's head --------------------------------------------------------------- */
static size_t head_len(const uint8_t *p) {
    return p[1] & SCHEDULE_DURATION ? HDR_MAX : 2u;
}
static size_t head_put(uint8_t *p, const struct run *r) {
    const bool timed_end = r->ends_min != ENDS_NEXT && r->ends_min != ENDS_NEVER;
    p[0]                 = r->zone;
    p[1] = timed_end ? SCHEDULE_DURATION : r->ends_min == ENDS_NEVER ? SCHEDULE_NEVER : 0u;
    if (timed_end) {
        p[2] = (uint8_t)r->ends_min;
        p[3] = (uint8_t)(r->ends_min >> 8);
    }
    return head_len(p);
}
static uint16_t head_ends(const uint8_t *p) {
    const uint16_t min = p[1] & SCHEDULE_DURATION ? (uint16_t)(p[2] | (unsigned)p[3] << 8) : 0u;
    return min != 0u ? min : p[1] & SCHEDULE_NEVER ? ENDS_NEVER : ENDS_NEXT;
}

/* --- A schedule ----------------------------------------------------------------------- */
static uint32_t block_at(const uint8_t *b) {
    return b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16;
}

/* The highest that the hot water can be set to now, 0.01 C. */
static int16_t water_max(void) {
    const struct bridge_hot_water *h = bridge_hot_water_get();
    return h != NULL && h->max_c100 != 0 ? h->max_c100 : BRIDGE_HOT_WATER_C100_MAX;
}

/* The boiler can say after the schedule was made that it takes less. */
static int16_t at_most(uint8_t zone, int16_t c100) {
    return zone == 0 && c100 > water_max() ? water_max() : c100;
}

/* top is the hot water's, 0.1 C. */
static bool valid(uint8_t zone, unsigned top, const uint8_t *w, size_t n) {
    const unsigned min  = zone == 0 ? HOT_WATER_MIN : ZONE_MIN;
    const unsigned max  = zone == 0 ? top : ZONE_MAX;
    uint8_t        days = 0;
    if (n > BRIDGE_SCHEDULE_MAX) {
        return false;
    }
    for (size_t at = 0; at < n;) {
        if (n - at < 2u || w[at] == 0 || w[at] > 0x7Fu || (w[at] & days) || w[at + 1u] == 0
            || w[at + 1u] > BRIDGE_SCHEDULE_BLOCKS_MAX || n - at - 2u < 3u * w[at + 1u]) {
            return false;
        }
        days |= w[at];
        for (unsigned i = 0; i < w[at + 1u]; i++) {
            const uint32_t v      = block_at(w + at + 2u + 3u * i);
            const unsigned minute = v & 0x7FFu, c10 = v >> 11;
            if (minute >= DAY_MIN
                || (i == 0 ? minute != 0 : minute <= (block_at(w + at + 3u * i - 1u) & 0x7FFu))
                || (c10 != 0 && (c10 < min || c10 > max))) {
                return false;
            }
        }
        at += 2u + 3u * w[at + 1u];
    }
    return days == 0x7Fu;
}

/* The block in force, and the minute the next one starts at; the schedule is
 * valid, so there is one. */
static uint32_t in_force(const uint8_t *w, size_t n, uint8_t day, uint16_t minute, unsigned *next) {
    uint32_t v = 0;
    *next      = DAY_MIN;
    for (size_t at = 0; at < n; at += 2u + 3u * w[at + 1u]) {
        for (unsigned i = w[at + 1u]; (w[at] >> day & 1u) && i-- > 0;) {
            v = block_at(w + at + 2u + 3u * i);
            if ((v & 0x7FFu) <= minute) {
                return v;
            }
            *next = v & 0x7FFu;
        }
    }
    return v;
}

/* --- The zones -------------------------------------------------------------------- */
static bool zone_exists(uint8_t zone) {
    return zone == 0 ? bridge_hot_water_get() != NULL : bridge_zone_get(zone) != NULL;
}

static struct run *run_of(uint8_t zone) {
    for (unsigned i = 0; i < SCHEDULE_STORE_SLOTS; i++) {
        if (runs[i].used && !runs[i].drop && runs[i].zone == zone) {
            return &runs[i];
        }
    }
    return NULL;
}

static enum schedule_rc missing(uint8_t zone) {
    return !zone_exists(zone) ? SCHEDULE_NO_ZONE : !started ? SCHEDULE_BUSY : SCHEDULE_NO_SCHEDULE;
}

static void changes(uint8_t zone) {
    changed[zone / 8u] |= (uint8_t)(1u << zone % 8u);
}

/* What the zone's schedule says is worked out again. Its block is then not a
 * new one, and ends no manual change. */
static void afresh(struct run *r) {
    r->known = r->owed = false;
    r->block = r->sent = NOTHING;
    looked             = false;
}

/* --- Commands --------------------------------------------------------------------- */
enum schedule_rc schedule_set(uint8_t zone, const uint8_t *schedule, size_t n) {
    if (!zone_exists(zone)) {
        return SCHEDULE_NO_ZONE;
    }
    if (!valid(zone, (unsigned)water_max() / 10u, schedule, n)) {
        return SCHEDULE_INVALID;
    }
    if (!tz_known) {
        return SCHEDULE_NO_TIME_ZONE;
    }
    if (!started || waiting) {
        return SCHEDULE_BUSY;
    }
    /* The slot the zone has, or had: two records of one zone would leave a
     * restart to choose. */
    struct run *r = NULL;
    for (unsigned i = 0; i < SCHEDULE_STORE_SLOTS; i++) {
        if (runs[i].used ? runs[i].zone == zone : r == NULL) {
            r = &runs[i];
        }
    }
    if (r == NULL) {
        return SCHEDULE_BUSY; /* one that was deleted still has its slot */
    }
    if (!r->used || r->drop) {
        *r = (struct run){
            .used = true, .zone = zone, .block = NOTHING, .sent = NOTHING, .rule_known = true};
    }
    /* The record to be replaced also says when a manual change ends. */
    if (!r->rule_known && !r->flash_failed) {
        r->wanted = true;
        return SCHEDULE_BUSY;
    }
    uint8_t     *p    = schedule_store_payload_get();
    const size_t head = head_put(p, r);
    memcpy(p + head, schedule, n);
    r->ends_due = false;
    job         = (unsigned)(r - runs);
    waiting = setting = true;
    schedule_store_write(job, head + n);
    return SCHEDULE_OK;
}

enum schedule_rc schedule_get(uint8_t zone, uint8_t out[BRIDGE_SCHEDULE_MAX], size_t *n) {
    struct run *r = run_of(zone);
    *n            = 0;
    if (r == NULL) {
        return missing(zone);
    }
    size_t len;
    if (waiting || held != (unsigned)(r - runs) || !schedule_store_is_ok(&len)) {
        if (r->flash_failed) {
            return SCHEDULE_NOT_KEPT;
        }
        r->wanted = true;
        return SCHEDULE_BUSY;
    }
    const uint8_t *p = schedule_store_payload_get();
    *n               = len - head_len(p);
    memcpy(out, p + head_len(p), *n);
    return SCHEDULE_OK;
}

enum schedule_rc schedule_clear(uint8_t zone) {
    struct run *r = run_of(zone);
    if (r == NULL) {
        return missing(zone);
    }
    r->drop = true;
    changes(zone);
    (void)zone_follows_set(zone, false);
    return SCHEDULE_OK;
}

enum schedule_rc schedule_ends_set(uint8_t zone, uint32_t ends) {
    struct run *r = run_of(zone);
    if (ends != BRIDGE_ENDS_NEXT && ends != BRIDGE_ENDS_NEVER
        && (ends % 60u != 0u || ends > BRIDGE_ENDS_MAX_S)) {
        return SCHEDULE_INVALID;
    }
    const uint16_t min = ends == BRIDGE_ENDS_NEVER ? ENDS_NEVER : (uint16_t)(ends / 60u);
    if (r == NULL) {
        return missing(zone);
    }
    if (!r->rule_known || r->ends_min != min) {
        r->ends_min   = min;
        r->rule_known = r->ends_due = true;
        changes(zone);
        r->owed = r->owed && (min == ENDS_NEXT || manual_is_own(zone));
    }
    return SCHEDULE_OK;
}

enum schedule_rc schedule_ends_get(uint8_t zone, uint32_t *ends) {
    struct run *r = run_of(zone);
    *ends         = BRIDGE_ENDS_NEXT;
    if (r == NULL) {
        return missing(zone);
    }
    if (!r->rule_known) {
        r->wanted = !r->flash_failed;
        return r->flash_failed ? SCHEDULE_NOT_KEPT : SCHEDULE_BUSY;
    }
    *ends = r->ends_min == ENDS_NEVER ? BRIDGE_ENDS_NEVER : r->ends_min * 60u;
    return SCHEDULE_OK;
}

bool schedule_changes_take(uint8_t zone) {
    if (zone > BRIDGE_ZONE_NUMBER_MAX) {
        return false;
    }
    const uint8_t bit = (uint8_t)(1u << zone % 8u);
    const bool    was = (changed[zone / 8u] & bit) != 0;
    changed[zone / 8u] &= (uint8_t)~bit;
    return was;
}

static bool send(struct run *r, bool on, int16_t c100, bool resume, uint32_t now_ms) {
    if (!command_schedule_write(r->zone, on, c100, resume)) {
        return false;
    }
    counts.targets++;
    r->sent    = (uint16_t)((unsigned)c100 << 1 | resume);
    r->sent_ms = now_ms;
    return true;
}

void schedule_manual_end(uint8_t zone, bool first) {
    struct exchange_program p;
    struct run             *r = run_of(zone);
    if (r != NULL && exchange_program_get(zone, &p)) {
        r->owed = r->over = true;
        r->changes        = p.changes;
        r->sent           = first ? NOTHING : r->sent;
    }
}

enum schedule_rc schedule_resume(uint8_t zone, uint32_t now_ms) {
    struct exchange_program p;
    struct run             *r = run_of(zone);
    if (r == NULL) {
        return missing(zone);
    }
    if (!exchange_program_get(zone, &p)) {
        return SCHEDULE_NOT_SENT;
    }
    if (r->known && timed) {
        p.on   = r->on;
        p.c100 = r->c100;
    } else if (p.on && !p.c100_known) {
        return SCHEDULE_NOT_SENT; /* else back to the scheduled target it last had */
    }
    return send(r, p.on, p.c100, true, now_ms) ? SCHEDULE_OK : SCHEDULE_NOT_SENT;
}

enum schedule_rc schedule_time_zone_set(const char *rule, uint32_t now_ms) {
    struct time_zone t;
    if (!time_zone_parse(rule, &t)) {
        return SCHEDULE_INVALID;
    }
    if (!bridge_kvs_set(BRIDGE_KVS_DOMAIN_FRAMEWORK, SCHEDULE_TZ_KEY, rule, strlen(rule), now_ms)) {
        return SCHEDULE_NOT_KEPT;
    }
    if (!tz_known || memcmp(&t, &tz, sizeof t) != 0) {
        for (unsigned i = 0; i < SCHEDULE_STORE_SLOTS; i++) {
            afresh(&runs[i]);
        }
        tz_changed = true;
    }
    tz       = t;
    tz_known = true;
    return SCHEDULE_OK;
}

bool schedule_time_zone_is_known(void) {
    return tz_known;
}

static bool rule_kept(char out[BRIDGE_TIME_ZONE_MAX]) {
    size_t n     = 0;
    bool   found = false;
    memset(out, 0, BRIDGE_TIME_ZONE_MAX);
    return bridge_kvs_get(BRIDGE_KVS_DOMAIN_FRAMEWORK,
                          SCHEDULE_TZ_KEY,
                          out,
                          BRIDGE_TIME_ZONE_MAX - 1u,
                          &n,
                          &found)
           && found && n < BRIDGE_TIME_ZONE_MAX;
}

enum schedule_rc schedule_time_zone_get(char out[BRIDGE_TIME_ZONE_MAX]) {
    if (tz_known && rule_kept(out)) {
        return SCHEDULE_OK;
    }
    out[0] = '\0';
    return SCHEDULE_NO_TIME_ZONE;
}

bool schedule_local_get(uint32_t unix_s, uint8_t *day, uint16_t *minute) {
    if (tz_known) {
        time_zone_local_get(&tz, unix_s, day, minute);
    }
    return tz_known;
}

bool schedule_time_zone_changes_take(void) {
    const bool was = tz_changed;
    tz_changed     = false;
    return was;
}

struct schedule_counts schedule_counts(void) {
    counts.schedules = 0;
    for (unsigned i = 0; i < SCHEDULE_STORE_SLOTS; i++) {
        counts.schedules += runs[i].used && !runs[i].drop;
    }
    return counts;
}

/* --- The flash -------------------------------------------------------------------- */
void schedule_boot(void) {
    char rule[BRIDGE_TIME_ZONE_MAX];
    memset(changed, 0, sizeof changed);
    tz_changed = false;
    memset(runs, 0, sizeof runs);
    counts  = (struct schedule_counts){0};
    started = looked = timed = tz_known = waiting = setting = false;
    time_now                                                = 0;
    held                                                    = SCHEDULE_STORE_SLOTS;
    if (rule_kept(rule)) {
        tz_known = time_zone_parse(rule, &tz);
    }
}

/* What the schedule in the buffer says now, and until when. */
static void work_out(struct run *r, const uint8_t *schedule, size_t n) {
    uint8_t  day;
    uint16_t minute;
    unsigned next;
    if (!timed || !tz_known) {
        return;
    }
    time_zone_local_get(&tz, time_now, &day, &minute);
    const uint32_t v     = in_force(schedule, n, day, minute, &next);
    const uint16_t block = (uint16_t)((unsigned)day << 11 | (v & 0x7FFu));
    const uint32_t half  = time_now - time_now % LOOK_AGAIN_S + LOOK_AGAIN_S;
    r->next              = time_now - time_now % 60u + (next - minute) * 60u;
    r->next              = r->next < half ? r->next : half;
    const int16_t c100   = at_most(r->zone, (int16_t)((v >> 11) * 10u));
    /* A day's first block that goes on with the evening's target is no
     * change to anyone at home. */
    const bool goes_on = (v & 0x7FFu) == 0 && c100 == r->c100;
    r->on              = c100 != 0;
    r->c100            = c100;
    r->known           = true;
    if (block != r->block) {
        struct exchange_program p;
        if (r->block != NOTHING && !goes_on && manual_block_began(r->zone)
            && exchange_program_get(r->zone, &p) && p.manual) {
            r->owed    = true;
            r->over    = false;
            r->changes = p.changes;
            r->sent    = NOTHING;
        }
        r->block = block;
    }
}

/* The job is done. */
static void job_done(uint32_t now_ms) {
    struct run    *r = &runs[job];
    size_t         n;
    const uint8_t *p     = schedule_store_payload_get();
    const bool     ok    = schedule_store_is_ok(&n);
    const bool     whole = ok && n > HDR_MAX && p[0] == r->zone
                       && valid(r->zone, HOT_WATER_MAX, p + head_len(p), n - head_len(p));
    waiting = false;
    if (setting) {
        changes(r->zone);
    }
    held            = whole ? job : SCHEDULE_STORE_SLOTS;
    r->flash_failed = !whole && !(ok && n == 0);
    r->flash_ms     = now_ms;
    counts.failed += r->flash_failed;
    if (whole) {
        r->wanted     = false;
        r->ends_min   = r->ends_due ? r->ends_min : head_ends(p);
        r->rule_known = true;
    } else if (schedule_store_zone_get(job) == SCHEDULE_STORE_NONE) {
        *r = (struct run){0}; /* emptied, or a first schedule that could not be written */
    }
    if (whole && setting) {
        afresh(r);
    }
    setting = false;
}

/* The next thing the flash is needed for. */
static void next_job(uint32_t now_ms) {
    for (unsigned k = 0; k < SCHEDULE_STORE_SLOTS && !waiting; k++) {
        const unsigned i = (job + 1u + k) % SCHEDULE_STORE_SLOTS;
        struct run    *r = &runs[i];
        if (!r->used || (r->flash_failed && now_ms - r->flash_ms < FLASH_AGAIN_S * 1000u)
            || !(r->drop || r->ends_due || r->wanted || (timed && tz_known && !r->known))) {
            continue;
        }
        size_t n;
        if (r->drop) {
            schedule_store_write(i, 0);
        } else if (held == i && r->ends_due) {
            uint8_t     *p   = schedule_store_payload_get();
            const size_t was = head_len(p);
            (void)schedule_store_is_ok(&n);
            memmove(p + (r->ends_min != ENDS_NEXT && r->ends_min != ENDS_NEVER ? HDR_MAX : 2u),
                    p + was,
                    n - was);
            n           = n - was + head_put(p, r);
            r->ends_due = false;
            schedule_store_write(i, n);
        } else {
            schedule_store_read(i);
        }
        job     = i;
        waiting = true;
    }
}

/* --- Running it ------------------------------------------------------------------- */
/* Not if it is done, or the manual change is another one by now, made after the block began. */
static bool still_owed(const struct run *r, const struct exchange_program *p) {
    return r->owed && r->changes == p->changes && (p->manual || !p->settled)
           && (!r->over || manual_is_over(r->zone, p));
}

bool schedule_is_due(uint8_t zone) {
    const struct run       *r = run_of(zone);
    struct exchange_program p;
    return r && exchange_program_get(zone, &p) && still_owed(r, &p);
}

static void run_one(struct run *r, uint32_t now_ms) {
    struct exchange_program p;
    if (!zone_exists(r->zone) || !exchange_program_get(r->zone, &p)) {
        return;
    }
    (void)zone_follows_set(r->zone, !p.manual);
    r->c100      = at_most(r->zone, r->c100);
    r->owed      = still_owed(r, &p);
    bool    on   = r->on;
    int16_t c100 = r->c100;
    if (!r->known || !timed) {
        /* A duration can be over while the time is not known: back to the last scheduled target. */
        if (!r->owed || (p.on && !p.c100_known)) {
            return;
        }
        on   = p.on;
        c100 = p.on ? p.c100 : 0;
    }
    if (!p.settled || (!r->owed && p.on == on && (!on || (p.c100_known && p.c100 == c100)))
        || (r->sent == (uint16_t)((unsigned)c100 << 1 | r->owed)
            && now_ms - r->sent_ms < SCHEDULE_AGAIN_S * 1000u)) {
        return;
    }
    (void)send(r, on, c100, r->owed, now_ms);
}

/* A time server may set the clock back a second just after a block began:
 * the block does not end and begin again. */
static void take_time(const uint32_t *unix_s) {
    const bool had = timed;
    timed          = unix_s != NULL;
    if (!timed) {
        return;
    }
    const int32_t step = (int32_t)(*unix_s - time_now);
    if (had && step < 0 && step > -BACK_MAX_S) {
        return;
    }
    time_now = *unix_s;
    for (unsigned i = 0; i < SCHEDULE_STORE_SLOTS; i++) {
        runs[i].known = runs[i].known && time_now < runs[i].next && step >= 0;
    }
}

void schedule_poll(uint32_t now_ms, const uint32_t *unix_s) {
    if (!started) {
        if (!schedule_store_is_ready()) {
            return;
        }
        started = true;
        for (unsigned i = 0; i < SCHEDULE_STORE_SLOTS; i++) {
            const uint8_t zone = schedule_store_zone_get(i);
            if (zone != SCHEDULE_STORE_NONE) {
                runs[i] =
                    (struct run){.used = true, .zone = zone, .block = NOTHING, .sent = NOTHING};
            }
        }
    }
    take_time(unix_s);
    if (waiting && !schedule_store_is_busy()) {
        job_done(now_ms);
    }
    if (!waiting && held < SCHEDULE_STORE_SLOTS && runs[held].used && !runs[held].known) {
        size_t n;
        (void)schedule_store_is_ok(&n);
        const uint8_t *p = schedule_store_payload_get();
        work_out(&runs[held], p + head_len(p), n - head_len(p));
    }
    if (!waiting) {
        next_job(now_ms);
    }
    if (looked && now_ms - looked_ms < SCHEDULE_LOOK_MS) {
        return;
    }
    looked    = true;
    looked_ms = now_ms;
    for (unsigned i = 0; i < SCHEDULE_STORE_SLOTS; i++) {
        if (runs[i].used && !runs[i].drop) {
            run_one(&runs[i], now_ms);
        }
    }
}
