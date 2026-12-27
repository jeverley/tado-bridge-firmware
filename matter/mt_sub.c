/* Subscriptions: what each app wants to be told of, what has changed, and when
 * the next report is due. mt_im.c writes the reports. */
#include "mt.h"

#include <string.h>

struct mt_sub mt_subs[MT_SUBS];
uint32_t      mt_change;
uint32_t      mt_changes[MT_SPOTS];
uint8_t       mt_changed[MT_SPOTS];

/* --- Changes ---------------------------------------------------------------- */
void mt_touch(unsigned spot, unsigned what) {
    uint32_t least = mt_change;
    for (unsigned i = 0; i < MT_SUBS; i++) {
        if (mt_subs[i].used && mt_subs[i].told < least) {
            least = mt_subs[i].told;
        }
    }
    if (mt_changes[spot] <= least) {
        mt_changed[spot] = 0; /* everyone knows of what was there */
    }
    mt_changes[spot] = ++mt_change;
    mt_changed[spot] |= (uint8_t)(1u << (what - 1u));
}

uint32_t mt_version(unsigned spot) {
    /* Another start of the bridge has other numbers. */
    static uint32_t base;
    while (base == 0u) {
        matter_port_random(&base, sizeof base);
    }
    return base + mt_changes[spot];
}

/* --- The subscriptions ------------------------------------------------------ */
void mt_sub_drop(uint8_t sub) {
    struct mt_sub *s = &mt_subs[sub];
    memset(s, 0, sizeof *s);
    for (unsigned i = 0; i < MT_READS; i++) {
        if (mt_reads[i].exch != NULL && mt_reads[i].sub == sub) {
            mt_reads[i].sub = MT_NO_SUB;
            mt_exch_free(mt_reads[i].exch);
        }
    }
}

void mt_subs_end(uint8_t session) {
    for (uint8_t i = 0; i < MT_SUBS; i++) {
        if (mt_subs[i].used && mt_subs[i].session == session) {
            mt_sub_drop(i);
        }
    }
}

bool mt_session_has_sub(uint8_t session) {
    for (unsigned i = 0; i < MT_SUBS; i++) {
        if (mt_subs[i].used && mt_subs[i].session == session) {
            return true;
        }
    }
    return false;
}

static uint8_t app_of(const struct mt_sub *s) {
    return mt_sessions[s->session].app;
}

static unsigned count_of(uint8_t app) {
    unsigned n = 0;
    for (unsigned i = 0; i < MT_SUBS; i++) {
        n += mt_subs[i].used && app_of(&mt_subs[i]) == app;
    }
    return n;
}

/* keep: false, and those that the same controller had end, as it says. */
uint8_t mt_sub_new(uint8_t session, bool keep) {
    const struct mt_session *c    = &mt_sessions[session];
    uint8_t                  free = MT_NO_SUB;
    for (uint8_t i = 0; i < MT_SUBS; i++) {
        struct mt_sub *s = &mt_subs[i];
        if (!keep && s->used && app_of(s) == c->app && mt_sessions[s->session].peer == c->peer) {
            mt_sub_drop(i);
        }
        if (!s->used) {
            free = i;
        }
    }
    /* Three are for each app. One that has more gives the oldest back. */
    if (free == MT_NO_SUB && count_of(c->app) < MT_SUBS / MT_APPS) {
        for (uint8_t i = 0; i < MT_SUBS; i++) {
            if (count_of(app_of(&mt_subs[i])) > MT_SUBS / MT_APPS
                && (free == MT_NO_SUB || mt_subs[i].id < mt_subs[free].id)) {
                free = i;
            }
        }
        mt_sub_drop(free);
    }
    if (free != MT_NO_SUB) {
        static uint32_t last_id;
        mt_subs[free] = (struct mt_sub){.used    = true,
                                        .session = session,
                                        .id      = ++last_id,
                                        .told    = mt_change,
                                        .told_at = mt_now};
    }
    return free;
}

/* An app that hears nothing for `most` takes the bridge for gone, so that
 * without a change a report goes out a little before. */
static uint32_t due_at(const struct mt_sub *s) {
    uint32_t most = 1000u * s->most;
    return s->told_at + most - most / 8u;
}

static bool may_have_news(const struct mt_sub *s) {
    return s->told != mt_change || s->event < mt_event_end();
}

bool mt_sub_poll(void) {
    static uint8_t last;
    /* One report at a time. An app that is gone then holds one place for a
     * message, and the other one stays free for those that are there. */
    if (mt_exch_ours_is_open()) {
        return false;
    }
    for (unsigned k = 1; k <= MT_SUBS; k++) {
        uint8_t        i = (uint8_t)((last + k) % MT_SUBS);
        struct mt_sub *s = &mt_subs[i];
        if (!s->live) {
            continue;
        }
        bool due = mt_due(due_at(s));
        if (!due && may_have_news(s) && mt_due(s->told_at + 1000u * s->least)) {
            due = mt_im_has_news(s);
            if (!due) {
                s->told  = mt_change; /* what changed is not of its concern */
                s->event = mt_event_end();
            }
        }
        if (due && mt_im_report_begin(i)) {
            last = i;
            return true;
        }
    }
    return false;
}

uint32_t mt_sub_next(void) {
    uint32_t next = UINT32_MAX;
    if (mt_exch_ours_is_open()) {
        return next; /* its own timers come first */
    }
    for (unsigned i = 0; i < MT_SUBS; i++) {
        const struct mt_sub *s = &mt_subs[i];
        if (!s->live) {
            continue;
        }
        for (unsigned k = 0; k < (may_have_news(s) ? 2u : 1u); k++) {
            uint32_t at   = k == 0u ? due_at(s) : s->told_at + 1000u * s->least;
            uint32_t left = mt_due(at) ? 20u : at - mt_now; /* it waits for room */
            next          = left < next ? left : next;
        }
    }
    return next;
}
