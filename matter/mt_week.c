/* A week as an app sees it, a room's or the hot water's, and how it writes one. The framework has a
 * day program for each day, from midnight on (bridge.h). Matter has a list of changes, each with
 * its days. An app writes in three steps (an "atomic write"): it begins, sends the week, and
 * commits. Whether a week is right for the room is for the framework to say. */
#include "mt_home.h"

#include <string.h>

#define DAYS    7u
#define A_DAY   BRIDGE_SCHEDULE_BLOCKS_MAX
#define A_WEEK  (DAYS * A_DAY)
#define DAY_MIN 1440u
#define OFF     0u
#define HEAT    4u

/* What a schedule can have here: targets (bit 1) and off (bit 3), no presets and no names. */
#define CAN_HAVE 0x0Au

/* An app that began and is not heard of again holds up the others no longer than this. */
#define EDIT_MS 30000u
/* A read of the flash is done in some hundredths of a second, a write within a second or two. */
#define READ_MS  2000u
#define WRITE_MS 10000u

/* The one edit there can be at a time, in the whole home. */
static struct {
    uint64_t peer;
    uint32_t until;
    uint16_t endpoint; /* 0: none is open */
    uint16_t size;     /* of the week */
    uint8_t  app, session;
    enum { OPEN, SET, SAVED } step;     /* how far the commit is */
    bool           written, has, fresh; /* has: a week, and not an empty list. fresh: a new one */
    enum mt_status wrong; /* what was not right with it; then it cannot be committed */
    uint8_t        week[BRIDGE_SCHEDULE_MAX];
} edit;

/* For the length of one call: a week that was read, or one that is being put together. */
static union {
    uint8_t week[BRIDGE_SCHEDULE_MAX];
    struct {
        uint8_t n[DAYS];
        uint8_t block[DAYS][A_DAY][3];
    } by_day;
} work;

/* The framework is asked again in the next pass, but not for ever. Each wait has its own
 * time: a report reads every room's week, one after another. */
static struct {
    uint32_t since, last;
    bool     on;
} wait;
static enum mt_status not_yet(uint32_t most, enum mt_status late) {
    if (!wait.on || mt_now - wait.last > 1000u) { /* the one before was given up */
        wait.since = mt_now;
    }
    wait.on   = mt_now - wait.since < most;
    wait.last = mt_now;
    return wait.on ? MT_S_AGAIN : late;
}

/* What the two kinds of spot differ in. The hot water is the framework's zone 0, so a room that is
 * gone must never be asked for its number. */
static bool is_there(unsigned spot) {
    return spot == MT_WATER_AT ? bridge_hot_water_get() != NULL : mt_room_is_there(spot);
}
static uint8_t zone_at(unsigned spot) {
    return spot == MT_WATER_AT ? 0u : mt_room_at(spot)->zone;
}
static bool follows(unsigned spot) {
    return spot == MT_WATER_AT ? mt_water_follows() : mt_room_at(spot)->follows;
}

/* The rooms whose week could not be read, and after them the hot water. A report that leaves it out
 * counts as told, so the apps are told again a while later. Once one took too long, the others do
 * not wait either until then: Matter does nothing else during a wait. */
#define UNREAD_MS 30000u
static struct {
    uint32_t rooms, due;
    bool     slow;
} unread;
#define UNREAD_WATER MT_ROOMS
static void read_later(unsigned spot) {
    unsigned i = spot == MT_WATER_AT ? UNREAD_WATER : spot - MT_ROOMS_AT;
    unread.due = unread.rooms == 0u ? mt_now + UNREAD_MS : unread.due;
    unread.rooms |= 1u << i;
}

/* --- The framework's week --------------------------------------------------- */
/* Its days start at Monday, Matter's at Sunday. */
static uint8_t matter_day(unsigned day) {
    return (uint8_t)(day == 6u ? 1u : 2u << day);
}

static uint32_t block_get(const uint8_t *b) {
    return b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16;
}
static unsigned minute_of(uint32_t block) {
    return block & 0x7FFu;
}
static unsigned target_of(uint32_t block) {
    return block >> 11;
}

/* A day's program: how many blocks, and then the blocks. */
static const uint8_t *program(const uint8_t *week, size_t n, unsigned day) {
    size_t at = 0;
    while (at + 2u < n && (week[at] >> day & 1u) == 0u) {
        at += 2u + 3u * week[at + 1u];
    }
    return week + at + 1u;
}

/* Where a day's changes begin. A day that goes on with the evening before does not
 * change at midnight: the framework has a block there, and an app need not see it. */
static unsigned first_of(const uint8_t *week, size_t n, unsigned day) {
    const uint8_t *p = program(week, n, day), *before = program(week, n, (day + 6u) % DAYS);
    uint32_t       last = block_get(before + 1 + 3u * (before[0] - 1u));
    return target_of(block_get(p + 1)) == target_of(last) ? 1u : 0u;
}

static bool day_has(const uint8_t *week, size_t n, unsigned day, uint32_t block) {
    const uint8_t *p = program(week, n, day);
    for (unsigned i = first_of(week, n, day); i < p[0]; i++) {
        if (block_get(p + 1 + 3u * i) == block) {
            return true;
        }
    }
    return false;
}

static void change_put(struct mt_writer *w, uint8_t days, uint32_t block) {
    mt_put_start(w, MT_ANON, MT_STRUCT);
    mt_put_uint(w, 0, days);
    mt_put_uint(w, 1, minute_of(block));
    if (target_of(block) == 0u) {
        mt_put_uint(w, 3, OFF);
    } else {
        mt_put_int(w, 5, (int32_t)(10u * target_of(block)));
    }
    mt_put_end(w);
}

/* --- What an app reads ------------------------------------------------------ */
#define HANDLE_N 6u
/* The room's one schedule, by a name that no other room's ever has. It stays the same, so
 * that what an app kept to activate it goes on working. */
static void handle_of(uint16_t endpoint, uint8_t out[HANDLE_N]) {
    memcpy(out, "week", 4);
    out[4] = (uint8_t)(endpoint >> 8);
    out[5] = (uint8_t)endpoint;
}

static bool is_handle_of(uint16_t endpoint, const struct mt_reader *r) {
    uint8_t is[HANDLE_N];
    handle_of(endpoint, is);
    return mt_is_bytes(r, HANDLE_N, HANDLE_N) && memcmp(r->data, is, HANDLE_N) == 0;
}

static void week_put(struct mt_writer *w, uint16_t endpoint, const uint8_t *week, size_t n) {
    uint8_t handle[HANDLE_N];
    bool    any = false;
    handle_of(endpoint, handle);
    mt_put_start(w, MT_ANON, MT_STRUCT);
    mt_put_bytes(w, 0, handle, HANDLE_N);
    mt_put_uint(w, 1, HEAT);
    mt_put_start(w, 4, MT_ARRAY);
    for (unsigned day = 0; day < DAYS; day++) {
        const uint8_t *p = program(week, n, day);
        for (unsigned i = first_of(week, n, day); i < p[0]; i++) {
            /* Once for all the days that have it. */
            uint32_t block = block_get(p + 1 + 3u * i);
            uint8_t  days  = 0;
            unsigned first = DAYS;
            for (unsigned d = DAYS; d-- > 0u;) {
                if (day_has(week, n, d, block)) {
                    days |= matter_day(d);
                    first = d;
                }
            }
            if (first == day) {
                change_put(w, days, block);
            }
            any = true;
        }
    }
    if (!any) { /* the same all week, and a schedule needs a change */
        change_put(w, 0x7Fu, block_get(week + 2));
    }
    mt_put_end(w);
    mt_put_bool(w, 5, false);
    mt_put_end(w);
}

static bool is_mine(const struct mt_session *s, uint16_t endpoint) {
    return edit.endpoint == endpoint && s->app == edit.app && s->peer == edit.peer;
}

bool mt_week_is_there(uint8_t zone) {
    bool until_changed;
    return bridge_schedule_until_changed_get(zone, &until_changed) != BRIDGE_NO_SCHEDULE;
}

/* The list is one value, so that an app never sees it without what is in it. */
static enum mt_status week_read(const struct mt_ask *a, int tag) {
    uint16_t       endpoint = mt_endpoint_at(a->spot);
    const uint8_t *week     = work.week;
    size_t         n        = 0;                         /* no schedule */
    if (is_mine(a->session, endpoint) && edit.written) { /* the one who writes sees that */
        week = edit.week;
        n    = edit.has && edit.wrong == MT_S_OK ? edit.size : 0u;
    } else if (is_there(a->spot)) {
        /* The report may have waited for the flash, and the room gone in the meantime. */
        enum bridge_rc rc = bridge_schedule_get(zone_at(a->spot), work.week, &n);
        enum mt_status s  = rc != BRIDGE_BUSY ? MT_S_FAILURE
                            : unread.slow     ? MT_S_BUSY
                                              : not_yet(READ_MS, MT_S_BUSY);
        if (s == MT_S_AGAIN) {
            return s;
        }
        wait.on = false;
        unread.slow |= rc == BRIDGE_BUSY;
        if (rc != BRIDGE_OK && rc != BRIDGE_NO_SCHEDULE) {
            read_later(a->spot);
            return s; /* and not an empty list */
        }
        n = rc == BRIDGE_OK ? n : 0u;
    }
    mt_put_start(a->w, tag, MT_ARRAY);
    if (n != 0u) {
        week_put(a->w, endpoint, week, n);
    }
    mt_put_end(a->w);
    return MT_S_OK;
}

enum mt_status mt_week(const struct mt_ask *a, uint16_t id, int tag, unsigned i) {
    struct mt_writer *w = a->w;
    uint8_t           handle[HANDLE_N];
    switch (id) {
        case 0x49:
            if (i != 0u) {
                return MT_S_END;
            }
            mt_put_start(w, tag, MT_STRUCT);
            mt_put_uint(w, 0, HEAT);
            mt_put_uint(w, 1, 1);
            mt_put_uint(w, 2, CAN_HAVE);
            mt_put_end(w);
            break;
        case 0x4B:
            mt_put_uint(w, tag, 1);
            break;
        case 0x4C:
            mt_put_uint(w, tag, A_WEEK);
            break;
        case 0x4D:
            mt_put_uint(w, tag, A_DAY);
            break;
        case 0x4F:
            handle_of(mt_endpoint_at(a->spot), handle);
            if (follows(a->spot)) {
                mt_put_bytes(w, tag, handle, HANDLE_N);
            } else {
                mt_put_null(w, tag);
            }
            break;
        default:
            return week_read(a, tag);
    }
    return MT_S_OK;
}

/* --- What an app writes ----------------------------------------------------- */
/* One change, sorted into each of its days. */
static enum mt_status change_read(unsigned spot, const struct mt_reader *v) {
    struct mt_reader r;
    int16_t          least = BRIDGE_TARGET_C100_MIN, most = BRIDGE_TARGET_C100_MAX;
    unsigned         days = 0, minute = DAY_MIN, mode = HEAT, c100 = 0;
    if (v->type != MT_STRUCT || !mt_enter(v, &r)) {
        return MT_S_CONSTRAINT;
    }
    if (spot == MT_WATER_AT) {
        mt_water_limits(&least, &most);
    }
    while (mt_next(&r)) {
        if (r.type == MT_NULL) {
            continue;
        }
        if (r.tag == 0 && mt_is_uint(&r, 0x7F)) { /* the bit after them means "away" */
            days = (unsigned)r.value;
        } else if (r.tag == 1 && mt_is_uint(&r, DAY_MIN - 1u)) {
            minute = (unsigned)r.value;
        } else if (r.tag == 3 && mt_is_uint(&r, HEAT) && (r.value == OFF || r.value == HEAT)) {
            mode = (unsigned)r.value;
        } else if (r.tag == 5 && r.type == MT_INT && (int64_t)r.value >= least
                   && (int64_t)r.value <= most) {
            c100 = (unsigned)r.value;
        } else if (r.tag >= 0 && r.tag <= 5) {
            return MT_S_CONSTRAINT; /* a preset or a cooling target among them */
        }
    }
    if (r.bad || days == 0u || minute == DAY_MIN || (mode == HEAT) != (c100 != 0u)) {
        return MT_S_CONSTRAINT;
    }
    for (unsigned d = 0; d < DAYS; d++) {
        if ((days & matter_day(d)) == 0u) {
            continue;
        }
        uint8_t (*day)[3] = work.by_day.block[d];
        unsigned at       = work.by_day.n[d];
        while (at > 0u && minute_of(block_get(day[at - 1u])) > minute) {
            at--;
        }
        if (at > 0u && minute_of(block_get(day[at - 1u])) == minute) {
            return MT_S_CONSTRAINT; /* two at once */
        }
        if (work.by_day.n[d] == A_DAY) {
            return MT_S_EXHAUSTED;
        }
        memmove(day[at + 1u], day[at], 3u * (work.by_day.n[d] - at));
        bridge_schedule_block_put(day[at], minute, (c100 + 5u) / 10u);
        work.by_day.n[d]++;
    }
    return MT_S_OK;
}

/* A block at midnight for each day that has none: the target goes on from the evening
 * before, or from an earlier day if that one has no change at all. */
static bool midnights_add(void) {
    unsigned d = DAYS;
    while (work.by_day.n[d - 1u] == 0u) { /* there is one: the list is not empty */
        d--;
    }
    uint32_t last = block_get(work.by_day.block[d - 1u][work.by_day.n[d - 1u] - 1u]);
    for (d = 0; d < DAYS; d++) {
        uint8_t (*day)[3] = work.by_day.block[d];
        uint8_t *n        = &work.by_day.n[d];
        if (*n == 0u || minute_of(block_get(day[0])) != 0u) {
            if (*n == A_DAY) {
                return false;
            }
            memmove(day[1], day[0], 3u * *n);
            bridge_schedule_block_put(day[0], 0, target_of(last));
            (*n)++;
        }
        last = block_get(day[*n - 1u]);
    }
    return true;
}

/* As the framework has it, days that are the same in one program. */
static void week_make(void) {
    uint8_t *to   = edit.week;
    unsigned done = 0;
    for (unsigned d = 0; d < DAYS; d++) {
        unsigned n    = work.by_day.n[d];
        uint8_t  days = 0;
        for (unsigned e = d; e < DAYS && (done >> d & 1u) == 0u; e++) {
            if (work.by_day.n[e] == n
                && memcmp(work.by_day.block[d], work.by_day.block[e], 3u * n) == 0) {
                days |= (uint8_t)(1u << e);
            }
        }
        if (days != 0u) {
            *to++ = days;
            *to++ = (uint8_t)n;
            memcpy(to, work.by_day.block[d], 3u * n);
            to += 3u * n;
            done |= days;
        }
    }
    edit.size = (uint16_t)(to - edit.week);
}

static enum mt_status schedule_read(const struct mt_ask *a, const struct mt_reader *v) {
    struct mt_reader r, in;
    bool             named = false, heats = false, listed = false;
    enum mt_status   s = MT_S_OK;
    if (v->type != MT_STRUCT || !mt_enter(v, &r)) {
        return MT_S_CONSTRAINT;
    }
    memset(&work, 0, sizeof work);
    while (s == MT_S_OK && mt_next(&r)) {
        if (r.tag == 0) {
            named      = r.type == MT_NULL || mt_is_bytes(&r, 1, 16);
            edit.fresh = r.type == MT_NULL;
            if (named && !edit.fresh
                && !(is_handle_of(edit.endpoint, &r) && mt_week_is_there(zone_at(a->spot)))) {
                s = MT_S_NOT_FOUND;
            }
        } else if (r.tag == 1) {
            heats = r.type == MT_UINT && r.value == HEAT;
        } else if (r.tag == 4 && r.type == MT_ARRAY && mt_enter(&r, &in)) {
            while (s == MT_S_OK && mt_next(&in)) {
                s      = change_read(a->spot, &in);
                listed = true;
            }
            r.bad |= in.bad;
        } else if (r.tag == 5 && r.type == MT_BOOL && r.value == 0u) {
            continue; /* it is not one that came with the bridge */
        } else if (r.tag >= 2 && r.tag <= 5 && r.type != MT_NULL) {
            s = MT_S_CONSTRAINT; /* a name or a preset among them */
        }
    }
    if (s != MT_S_OK) {
        return s;
    }
    if (r.bad || !named || !heats || !listed) {
        return MT_S_CONSTRAINT;
    }
    if (edit.has || !midnights_add()) { /* a room has one, and a day so many blocks */
        return MT_S_EXHAUSTED;
    }
    edit.has = true;
    week_make();
    return MT_S_OK;
}

/* The app may have been told of what it wrote, as its own. If that was not saved it is told
 * again of the week that there is. */
static void edit_end(bool saved) {
    uint8_t spot = mt_spot_of(edit.endpoint);
    if (edit.written && !saved && spot != MT_NO_SPOT) {
        mt_touch(spot, MT_C_PLAN);
    }
    memset(&edit, 0, sizeof edit);
    wait.on = false;
}

enum mt_status mt_week_write(const struct mt_ask *a, const struct mt_reader *v) {
    struct mt_reader in;
    enum mt_status   s = MT_S_OK;
    if (!is_mine(a->session, mt_endpoint_at(a->spot))) {
        return MT_S_WRONG_STATE;
    }
    if (a->append) {
        s = schedule_read(a, v);
    } else if (v->type != MT_ARRAY || !mt_enter(v, &in)) {
        s = MT_S_WRONG_TYPE;
    } else {
        edit.has   = false;
        edit.wrong = MT_S_OK;
        while (s == MT_S_OK && mt_next(&in)) {
            s = schedule_read(a, &in);
        }
    }
    edit.written = true;
    edit.wrong   = edit.wrong != MT_S_OK ? edit.wrong : s;
    return s;
}

/* --- Commands --------------------------------------------------------------- */
static enum mt_status status_of(enum bridge_rc rc) {
    return rc == BRIDGE_OK             ? MT_S_OK
           : rc == BRIDGE_BUSY         ? MT_S_BUSY
           : rc == BRIDGE_INVALID      ? MT_S_CONSTRAINT
           : rc == BRIDGE_NO_ZONE      ? MT_S_NOT_FOUND
           : rc == BRIDGE_NO_TIME_ZONE ? MT_S_WRONG_STATE /* it has to be set first */
                                       : MT_S_FAILURE;
}

/* Takes several passes: the app has its answer once the framework says what it kept. */
static enum mt_status commit(unsigned spot) {
    enum bridge_rc rc;
    size_t         n;
    if (!is_there(spot)) {
        return MT_S_NOT_FOUND;
    }
    uint8_t zone = zone_at(spot);
    if (edit.step == OPEN) {
        bool there = mt_week_is_there(zone);
        if (edit.wrong != MT_S_OK || !edit.written || (!edit.has && !there)) {
            return edit.wrong; /* or there is nothing to do */
        }
        if ((!edit.has || edit.fresh) && there && follows(spot)) {
            return MT_S_WRONG_STATE; /* the active one would be removed */
        }
        if (!mt_keep_weeks_have_turn()) {
            return MT_S_BUSY;
        }
        if (!edit.has) {
            return status_of(bridge_schedule_clear(zone));
        }
        edit.step = SET;
        wait.on   = false;
    }
    if (edit.step == SET) {
        rc = bridge_schedule_set(zone, edit.week, edit.size);
        if (rc != BRIDGE_OK) {
            return rc == BRIDGE_BUSY ? not_yet(WRITE_MS, MT_S_BUSY) : status_of(rc);
        }
        edit.step = SAVED;
        wait.on   = false;
        return MT_S_AGAIN;
    }
    rc = bridge_schedule_get(zone, work.week, &n);
    if (rc == BRIDGE_BUSY) {
        return not_yet(WRITE_MS, MT_S_TIMEOUT);
    }
    /* If it could not be kept, the room still has the week before. */
    return rc == BRIDGE_OK && n == edit.size && memcmp(work.week, edit.week, n) == 0 ? MT_S_OK
                                                                                     : MT_S_FAILURE;
}

#define SCHEDULES 0x51u
enum { BEGIN, COMMIT, ROLLBACK };

/* The place of an attribute among those of this thermostat; 32 or more: it has none. */
static unsigned place_of(unsigned spot, uint16_t attribute) {
    unsigned                 n;
    const struct mt_cluster *c = mt_clusters_at(spot, &n);
    while (n > 0u && c->id != 0x0201u) {
        c++;
        n--;
    }
    for (unsigned i = 0; n > 0u && i < c->n_attributes; i++) {
        if (MT_ID(c->attributes[i]) == attribute) {
            return i;
        }
    }
    return 32u;
}

/* What the app wants to write at once. Only the schedules can be: MT_S_OK if it is those
 * alone. Each other one is told apart in the answer. */
static enum mt_status list_check(unsigned spot, const struct mt_reader *list) {
    struct mt_reader r;
    uint32_t         seen  = 0;
    bool             other = false;
    if (list->type != MT_ARRAY || !mt_enter(list, &r)) {
        return MT_S_INVALID_COMMAND;
    }
    while (mt_next(&r)) {
        unsigned i = mt_is_uint(&r, 0xFF) ? place_of(spot, (uint16_t)r.value) : 32u;
        if (i >= 32u || (seen >> i & 1u) != 0u) {
            return MT_S_INVALID_COMMAND; /* there is none, or it is there twice */
        }
        seen |= 1u << i;
        other |= r.value != SCHEDULES;
    }
    return r.bad || seen == 0u ? MT_S_INVALID_COMMAND : other ? MT_S_FAILURE : MT_S_OK;
}

static enum mt_status
answer(struct mt_command *c, const struct mt_reader *list, enum mt_status s, uint32_t *timeout) {
    struct mt_writer *w = c->ask.w;
    struct mt_reader  r;
    bool              all = s == MT_S_OK;
    c->answer             = 0xFD;
    (void)mt_enter(list, &r);
    for (struct mt_reader k = r; mt_next(&k);) {
        all &= k.value == SCHEDULES;
    }
    mt_put_uint(w, 0, all ? MT_S_OK : MT_S_FAILURE);
    mt_put_start(w, 1, MT_ARRAY);
    while (mt_next(&r)) {
        mt_put_start(w, MT_ANON, MT_STRUCT);
        mt_put_uint(w, 0, r.value);
        mt_put_uint(w, 1, r.value == SCHEDULES ? (uint64_t)s : MT_S_INVALID_COMMAND);
        mt_put_end(w);
    }
    mt_put_end(w);
    if (timeout != NULL) {
        mt_put_uint(w, 2, *timeout);
    }
    return MT_S_OK;
}

static enum mt_status atomic(struct mt_command *c) {
    const struct mt_session *s        = c->ask.session;
    uint16_t                 endpoint = mt_endpoint_at(c->ask.spot);
    struct mt_reader         what, list, time;
    if (s->app >= MT_APPS || !mt_field(c, 0, &what) || !mt_is_uint(&what, ROLLBACK)
        || !mt_field(c, 1, &list)) {
        return MT_S_INVALID_COMMAND;
    }
    enum mt_status st    = list_check(c->ask.spot, &list);
    bool           mine  = is_mine(s, endpoint);
    enum mt_status right = mt_may(s, endpoint, 0x0201, MT_MANAGE) ? MT_S_OK : MT_S_DENIED;
    if (st == MT_S_INVALID_COMMAND) {
        return st;
    }
    if (what.value == BEGIN) {
        if (mine) {
            return MT_S_WRONG_STATE;
        }
        if (!mt_field(c, 2, &time) || !mt_is_uint(&time, UINT16_MAX)) {
            return MT_S_INVALID_COMMAND;
        }
        uint32_t ms = time.value < EDIT_MS ? (uint32_t)time.value : EDIT_MS;
        right       = right == MT_S_OK && edit.endpoint != 0u ? MT_S_BUSY : right;
        if (st == MT_S_OK && right == MT_S_OK) {
            edit.endpoint = endpoint;
            edit.app      = s->app;
            edit.peer     = s->peer;
            edit.session  = (uint8_t)(s - mt_sessions);
            edit.until    = mt_now + ms;
        }
        return answer(c, &list, right, &ms);
    }
    if (!mine || st != MT_S_OK) {
        return MT_S_WRONG_STATE;
    }
    st = what.value == ROLLBACK ? MT_S_OK : right != MT_S_OK ? right : commit(c->ask.spot);
    if (st == MT_S_AGAIN) {
        return st;
    }
    edit_end(st == MT_S_OK && what.value == COMMIT);
    return answer(c, &list, st, NULL);
}

enum mt_status mt_week_do(struct mt_command *c, uint8_t command) {
    unsigned         spot = c->ask.spot;
    struct mt_reader r;
    if (command == MT_ATOMIC) {
        return atomic(c);
    }
    /* Back to the schedule, as the preset does. */
    if (!mt_field(c, 0, &r) || !is_handle_of(mt_endpoint_at(c->ask.spot), &r)
        || !mt_week_is_there(zone_at(spot))) {
        return MT_S_INVALID_COMMAND;
    }
    if (spot == MT_WATER_AT) {
        return mt_water_resume();
    }
    return follows(spot) || bridge_command_send(zone_at(spot), BRIDGE_COMMAND_RESUME, 0)
               ? MT_S_OK
               : MT_S_FAILURE;
}

/* --- An edit that is not finished ------------------------------------------- */
void mt_week_session_end(uint8_t session) {
    if (edit.endpoint != 0u && edit.session == session) {
        edit_end(false);
    }
}

void mt_week_poll(void) {
    /* One that is being saved has its answer first. */
    uint32_t more = edit.step == OPEN ? 0u : 2u * WRITE_MS;
    if (edit.endpoint != 0u
        && (mt_due(edit.until + more) || mt_spot_of(edit.endpoint) == MT_NO_SPOT)) {
        edit_end(false);
    }
    if (unread.rooms != 0u && mt_due(unread.due)) {
        for (unsigned i = 0; i < MT_ROOMS; i++) {
            if ((unread.rooms >> i & 1u) != 0u && mt_room_is_there(MT_ROOMS_AT + i)) {
                mt_touch(MT_ROOMS_AT + i, MT_C_PLAN);
            }
        }
        if ((unread.rooms >> UNREAD_WATER & 1u) != 0u && is_there(MT_WATER_AT)) {
            mt_touch(MT_WATER_AT, MT_C_PLAN);
        }
        unread.rooms = 0;
        unread.slow  = false;
    }
}
