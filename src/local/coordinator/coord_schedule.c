/* Schedules with no server (src/local/coordinator/coord_schedule.h). */
#include "coord_schedule.h"

#include "coord_tz.h"
#include "schedule_store.h"

#include "local/framework_internal.h"
#include "local/model/local_keep.h"
#include "local/model/local_kvs.h"
#include "local/model/zone_feed.h"
#include "local/model/zone_model.h"

#include <string.h>

#define ROOM_MIN      50u /* 0.1 C, as src/local/model/zone_feed.c */
#define ROOM_MAX      250u
#define HOT_WATER_MIN 300u /* freedo docs/API.md, 30 to 65 C */
#define HOT_WATER_MAX 650u
#define DAY_MIN       1440u
#define NOTHING       0xFFFFu
#define BACK_MAX_S    3600  /* a clock set back by less than this waits instead */
#define LOOK_AGAIN_S  1800u /* clocks change on a whole or half hour */
#define FLASH_AGAIN_S 60u   /* after a read or a write that failed */

#define HDR 2u /* zone and flags before the schedule */
_Static_assert(HDR + LOCAL_SCHEDULE_MAX == SCHEDULE_STORE_MAX, "a schedule fits its record");
_Static_assert(ZONE_ROOMS_MAX + 1u == SCHEDULE_STORE_SLOTS, "a slot for every zone");

/* A zone with a schedule, in the store's slot of the same number. */
static struct run {
    bool     used;
    bool     drop;      /* its record is to be emptied */
    bool     flags_due; /* its record is to take until_changed */
    bool     wanted;    /* coord_schedule_get() asked for it */
    bool     known;     /* what follows is what the schedule says, until next */
    bool     on;
    bool     owed; /* the block change is to end the manual change */
    bool     until_changed;
    bool     rule_known; /* until_changed is the record's, or newer */
    uint8_t  zone;
    uint8_t  changes; /* owed only if this is still the manual change (zone_feed_program) */
    int16_t  c100;
    uint16_t block; /* the block in force, day << 11 | minute, or NOTHING */
    uint16_t sent;  /* the target last written, or NOTHING */
    uint32_t next;  /* UTC */
    uint32_t sent_ms, flash_ms;
    bool     flash_failed;
} runs[SCHEDULE_STORE_SLOTS];

static struct coord_tz tz;
static bool            tz_known;
static uint32_t        looked_ms, time_now;
static bool            started, looked, timed, waiting;
static bool            setting;   /* the job writes a new schedule */
static unsigned        job, held; /* slots: of the job, and whose schedule the buffer has */
static struct coord_schedule_counts counts;
static uint8_t                      changed[ZONE_NUM_MAX / 8u + 1u]; /* a bit per zone */
static bool                         tz_changed;

/* --- A schedule ----------------------------------------------------------------------- */
static uint32_t block_at(const uint8_t *b) {
    return b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16;
}

static bool valid(uint8_t zone, const uint8_t *w, size_t n) {
    const unsigned min  = zone == 0 ? HOT_WATER_MIN : ROOM_MIN;
    const unsigned max  = zone == 0 ? HOT_WATER_MAX : ROOM_MAX;
    uint8_t        days = 0;
    if (n > LOCAL_SCHEDULE_MAX) {
        return false;
    }
    for (size_t at = 0; at < n;) {
        if (n - at < 2u || w[at] == 0 || w[at] > 0x7Fu || (w[at] & days) || w[at + 1u] == 0
            || w[at + 1u] > LOCAL_SCHEDULE_BLOCKS_MAX || n - at - 2u < 3u * w[at + 1u]) {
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
    return zone == 0 ? zone_model_hot_water() != NULL : zone_model_room(zone) != NULL;
}

static struct run *run_of(uint8_t zone) {
    for (unsigned i = 0; i < SCHEDULE_STORE_SLOTS; i++) {
        if (runs[i].used && !runs[i].drop && runs[i].zone == zone) {
            return &runs[i];
        }
    }
    return NULL;
}

static enum coord_schedule_rc missing(uint8_t zone) {
    return !zone_exists(zone) ? COORD_SCHEDULE_NO_ZONE
           : !started         ? COORD_SCHEDULE_BUSY
                              : COORD_SCHEDULE_NO_SCHEDULE;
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
enum coord_schedule_rc coord_schedule_set(uint8_t zone, const uint8_t *schedule, size_t n) {
    if (!zone_exists(zone)) {
        return COORD_SCHEDULE_NO_ZONE;
    }
    if (!valid(zone, schedule, n)) {
        return COORD_SCHEDULE_INVALID;
    }
    if (!tz_known) {
        return COORD_SCHEDULE_NO_TIME_ZONE;
    }
    if (!started || waiting) {
        return COORD_SCHEDULE_BUSY;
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
        return COORD_SCHEDULE_BUSY; /* one that was deleted still has its slot */
    }
    if (!r->used || r->drop) {
        *r = (struct run){
            .used = true, .zone = zone, .block = NOTHING, .sent = NOTHING, .rule_known = true};
    }
    /* The record to be replaced also says when a manual change ends. */
    if (!r->rule_known && !r->flash_failed) {
        r->wanted = true;
        return COORD_SCHEDULE_BUSY;
    }
    uint8_t *p = schedule_store_payload();
    p[0]       = zone;
    p[1]       = r->until_changed ? COORD_SCHEDULE_UNTIL_CHANGED : 0u;
    memcpy(p + HDR, schedule, n);
    r->flags_due = false;
    job          = (unsigned)(r - runs);
    waiting = setting = true;
    schedule_store_write(job, HDR + n);
    return COORD_SCHEDULE_OK;
}

enum coord_schedule_rc
coord_schedule_get(uint8_t zone, uint8_t out[LOCAL_SCHEDULE_MAX], size_t *n) {
    struct run *r = run_of(zone);
    *n            = 0;
    if (r == NULL) {
        return missing(zone);
    }
    size_t len;
    if (waiting || held != (unsigned)(r - runs) || !schedule_store_ok(&len)) {
        if (r->flash_failed) {
            return COORD_SCHEDULE_NOT_KEPT;
        }
        r->wanted = true;
        return COORD_SCHEDULE_BUSY;
    }
    *n = len - HDR;
    memcpy(out, schedule_store_payload() + HDR, *n);
    return COORD_SCHEDULE_OK;
}

enum coord_schedule_rc coord_schedule_clear(uint8_t zone) {
    struct run *r = run_of(zone);
    if (r == NULL) {
        return missing(zone);
    }
    r->drop = true;
    changes(zone);
    (void)zone_model_set_follows(zone, false);
    return COORD_SCHEDULE_OK;
}

enum coord_schedule_rc coord_schedule_until_changed(uint8_t zone, bool on) {
    struct run *r = run_of(zone);
    if (r == NULL) {
        return missing(zone);
    }
    if (!r->rule_known || r->until_changed != on) {
        r->until_changed = on;
        r->rule_known = r->flags_due = true;
        changes(zone);
        r->owed = r->owed && !on;
    }
    return COORD_SCHEDULE_OK;
}

enum coord_schedule_rc coord_schedule_until_changed_get(uint8_t zone, bool *on) {
    struct run *r = run_of(zone);
    *on           = false;
    if (r == NULL) {
        return missing(zone);
    }
    if (!r->rule_known) {
        r->wanted = !r->flash_failed;
        return r->flash_failed ? COORD_SCHEDULE_NOT_KEPT : COORD_SCHEDULE_BUSY;
    }
    *on = r->until_changed;
    return COORD_SCHEDULE_OK;
}

bool coord_schedule_take(uint8_t zone) {
    if (zone > ZONE_NUM_MAX) {
        return false;
    }
    const uint8_t bit = (uint8_t)(1u << zone % 8u);
    const bool    was = (changed[zone / 8u] & bit) != 0;
    changed[zone / 8u] &= (uint8_t)~bit;
    return was;
}

static bool send(struct run *r, bool on, int16_t c100, bool resume, uint32_t now_ms) {
    if (!framework_schedule_write(r->zone, on, c100, resume)) {
        return false;
    }
    counts.targets++;
    r->sent    = (uint16_t)((unsigned)c100 << 1 | resume);
    r->sent_ms = now_ms;
    return true;
}

enum coord_schedule_rc coord_schedule_resume(uint8_t zone, uint32_t now_ms) {
    struct zone_feed_program p;
    struct run              *r = run_of(zone);
    if (r == NULL) {
        return missing(zone);
    }
    if (!zone_feed_program_get(zone, &p)) {
        return COORD_SCHEDULE_NOT_SENT;
    }
    if (r->known && timed) {
        p.on   = r->on;
        p.c100 = r->c100;
    } else if (p.on && !p.c100_known) {
        return COORD_SCHEDULE_NOT_SENT; /* else back to the scheduled target it last had */
    }
    return send(r, p.on, p.c100, true, now_ms) ? COORD_SCHEDULE_OK : COORD_SCHEDULE_NOT_SENT;
}

enum coord_schedule_rc coord_schedule_time_zone(const char *rule, uint32_t now_ms) {
    struct coord_tz t;
    if (!coord_tz_parse(rule, &t)) {
        return COORD_SCHEDULE_INVALID;
    }
    if (!local_kvs_set(LOCAL_KEEP_DOMAIN, COORD_SCHEDULE_TZ_KEY, rule, strlen(rule), now_ms)) {
        return COORD_SCHEDULE_NOT_KEPT;
    }
    if (!tz_known || memcmp(&t, &tz, sizeof t) != 0) {
        for (unsigned i = 0; i < SCHEDULE_STORE_SLOTS; i++) {
            afresh(&runs[i]);
        }
        tz_changed = true;
    }
    tz       = t;
    tz_known = true;
    return COORD_SCHEDULE_OK;
}

bool coord_schedule_time_zone_known(void) {
    return tz_known;
}

static bool rule_kept(char out[LOCAL_TIME_ZONE_MAX]) {
    size_t n     = 0;
    bool   found = false;
    memset(out, 0, LOCAL_TIME_ZONE_MAX);
    return local_kvs_get(
               LOCAL_KEEP_DOMAIN, COORD_SCHEDULE_TZ_KEY, out, LOCAL_TIME_ZONE_MAX - 1u, &n, &found)
           && found && n < LOCAL_TIME_ZONE_MAX;
}

enum coord_schedule_rc coord_schedule_time_zone_get(char out[LOCAL_TIME_ZONE_MAX]) {
    if (tz_known && rule_kept(out)) {
        return COORD_SCHEDULE_OK;
    }
    out[0] = '\0';
    return COORD_SCHEDULE_NO_TIME_ZONE;
}

bool coord_schedule_time_zone_take(void) {
    const bool was = tz_changed;
    tz_changed     = false;
    return was;
}

struct coord_schedule_counts coord_schedule_counts(void) {
    counts.schedules = 0;
    for (unsigned i = 0; i < SCHEDULE_STORE_SLOTS; i++) {
        counts.schedules += runs[i].used && !runs[i].drop;
    }
    return counts;
}

/* --- The flash -------------------------------------------------------------------- */
void coord_schedule_boot(void) {
    char rule[LOCAL_TIME_ZONE_MAX];
    memset(changed, 0, sizeof changed);
    tz_changed = false;
    memset(runs, 0, sizeof runs);
    counts  = (struct coord_schedule_counts){0};
    started = looked = timed = tz_known = waiting = setting = false;
    time_now                                                = 0;
    held                                                    = SCHEDULE_STORE_SLOTS;
    if (rule_kept(rule)) {
        tz_known = coord_tz_parse(rule, &tz);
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
    coord_tz_local(&tz, time_now, &day, &minute);
    const uint32_t v     = in_force(schedule, n, day, minute, &next);
    const uint16_t block = (uint16_t)((unsigned)day << 11 | (v & 0x7FFu));
    const uint32_t half  = time_now - time_now % LOOK_AGAIN_S + LOOK_AGAIN_S;
    r->next              = time_now - time_now % 60u + (next - minute) * 60u;
    r->next              = r->next < half ? r->next : half;
    const int16_t c100   = (int16_t)((v >> 11) * 10u);
    /* A day's first block that goes on with the evening's target is no
     * change to anyone in the room. */
    const bool goes_on = (v & 0x7FFu) == 0 && c100 == r->c100;
    r->on              = c100 != 0;
    r->c100            = c100;
    r->known           = true;
    if (block != r->block) {
        struct zone_feed_program p;
        if (r->block != NOTHING && !goes_on && !r->until_changed
            && zone_feed_program_get(r->zone, &p) && p.manual) {
            r->owed    = true;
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
    const uint8_t *p     = schedule_store_payload();
    const bool     ok    = schedule_store_ok(&n);
    const bool     whole = ok && n > HDR && p[0] == r->zone && valid(r->zone, p + HDR, n - HDR);
    waiting              = false;
    if (setting) {
        changes(r->zone);
    }
    held            = whole ? job : SCHEDULE_STORE_SLOTS;
    r->flash_failed = !whole && !(ok && n == 0);
    r->flash_ms     = now_ms;
    counts.failed += r->flash_failed;
    if (whole) {
        r->wanted = false;
        r->until_changed =
            r->flags_due ? r->until_changed : (p[1] & COORD_SCHEDULE_UNTIL_CHANGED) != 0;
        r->rule_known = true;
    } else if (schedule_store_zone(job) == SCHEDULE_STORE_NONE) {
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
            || !(r->drop || r->flags_due || r->wanted || (timed && tz_known && !r->known))) {
            continue;
        }
        size_t n;
        if (r->drop) {
            schedule_store_write(i, 0);
        } else if (held == i && r->flags_due) {
            (void)schedule_store_ok(&n);
            schedule_store_payload()[1] = r->until_changed ? COORD_SCHEDULE_UNTIL_CHANGED : 0u;
            r->flags_due                = false;
            schedule_store_write(i, n);
        } else {
            schedule_store_read(i);
        }
        job     = i;
        waiting = true;
    }
}

/* --- Running it ------------------------------------------------------------------- */
static void run_one(struct run *r, uint32_t now_ms) {
    struct zone_feed_program p;
    if (!zone_exists(r->zone) || !zone_feed_program_get(r->zone, &p)) {
        return;
    }
    (void)zone_model_set_follows(r->zone, !p.manual);
    /* Done, or the manual change is another one by now, made after the
     * block began. */
    if (r->owed && (r->changes != p.changes || (p.settled && !p.manual))) {
        r->owed = false;
    }
    if (!r->known || !timed || !p.settled
        || (!r->owed && p.on == r->on && (!r->on || (p.c100_known && p.c100 == r->c100)))
        || (r->sent == (uint16_t)((unsigned)r->c100 << 1 | r->owed)
            && now_ms - r->sent_ms < COORD_SCHEDULE_AGAIN_S * 1000u)) {
        return;
    }
    (void)send(r, r->on, r->c100, r->owed, now_ms);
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

void coord_schedule_poll(uint32_t now_ms, const uint32_t *unix_s) {
    if (!started) {
        if (!schedule_store_ready()) {
            return;
        }
        started = true;
        for (unsigned i = 0; i < SCHEDULE_STORE_SLOTS; i++) {
            const uint8_t zone = schedule_store_zone(i);
            if (zone != SCHEDULE_STORE_NONE) {
                runs[i] =
                    (struct run){.used = true, .zone = zone, .block = NOTHING, .sent = NOTHING};
            }
        }
    }
    take_time(unix_s);
    if (waiting && !schedule_store_busy()) {
        job_done(now_ms);
    }
    if (!waiting && held < SCHEDULE_STORE_SLOTS && runs[held].used && !runs[held].known) {
        size_t n;
        (void)schedule_store_ok(&n);
        work_out(&runs[held], schedule_store_payload() + HDR, n - HDR);
    }
    if (!waiting) {
        next_job(now_ms);
    }
    if (looked && now_ms - looked_ms < COORD_SCHEDULE_LOOK_MS) {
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
