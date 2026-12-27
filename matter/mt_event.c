/* What happened, to be told once: the last few events, in the order of their numbers. An app
 * passes over a number that it has had, so none is used twice, also after a restart: the flash
 * has one that is not in use yet, and no event is told before it is below that. The events
 * themselves are lost with a restart, which the standard allows. */
#include "mt.h"

#define KEPT  16u
#define AHEAD 64u /* so many numbers for each writing */
static struct mt_event events[KEPT];
static uint32_t        next, safe; /* the next one's number, and what the flash has */

/* Their clusters and numbers there, how much they matter, and who may know. */
enum { INFO = 1, CRITICAL };
static const struct {
    uint16_t cluster;
    uint8_t  id, priority, needs;
} kinds[] = {
    [MT_E_STARTED]     = {0x0028, 0, CRITICAL, MT_VIEW},
    [MT_E_WHY]         = {0x0033, 3, CRITICAL, MT_VIEW},
    [MT_E_REACH]       = {0x0039, 3, INFO, MT_VIEW},
    [MT_E_RULE]        = {0x001F, 0, INFO, MT_ADMIN},
    [MT_E_BOOST]       = {0x0094, 0, INFO, MT_VIEW},
    [MT_E_BOOST_ENDED] = {0x0094, 1, INFO, MT_VIEW},
};

struct mt_event *mt_event_add(enum mt_event_kind kind, unsigned spot) {
    struct mt_event *e = &events[next++ % KEPT];
    *e                 = (struct mt_event){
        .at = mt_now, .endpoint = mt_endpoint_at(spot), .kind = kind, .app = MT_NO_APP};
    return e;
}

/* Its place may be another app's next. */
void mt_events_forget(uint8_t app) {
    for (unsigned i = 0; i < KEPT; i++) {
        if (events[i].app == app) {
            events[i].kind = MT_E_NONE;
        }
    }
}

/* --- Their numbers ---------------------------------------------------------------- */
uint32_t mt_event_ahead(void) {
    return next + AHEAD;
}
void mt_event_kept(uint32_t ahead) {
    safe = ahead;
}
void mt_event_start(uint32_t kept) {
    next = safe = kept;
}

/* In time, so that an event seldom waits for the flash. A bridge without apps has nobody to tell.
 */
void mt_event_poll(void) {
    if (next + AHEAD / 2u > safe && matter_apps_count() != 0u && mt_keep_result(MT_APPS) == MT_S_OK
        && mt_keep_events_have_turn()) {
        mt_keep_table();
    }
}

uint32_t mt_event_end(void) {
    return next < safe ? next : safe;
}
uint32_t mt_event_from(uint32_t number) {
    uint32_t first = next > KEPT ? next - KEPT : 0u;
    return number > first ? number : first;
}

/* --- Telling ------------------------------------------------------------------------ */
static bool means(const struct mt_path *p, uint16_t endpoint, unsigned kind) {
    return p->event && (p->endpoint == MT_ANY_EP || p->endpoint == endpoint)
           && (p->cluster == MT_ANY || p->cluster == kinds[kind].cluster)
           && (p->attribute == MT_ANY || p->attribute == kinds[kind].id);
}

bool mt_event_wanted(const struct mt_session *s,
                     const struct mt_path    *paths,
                     unsigned                 n,
                     uint32_t                 number) {
    const struct mt_event *e = &events[number % KEPT];
    for (unsigned i = 0; e->kind != MT_E_NONE && i < n; i++) {
        if (means(&paths[i], e->endpoint, e->kind)) {
            return (e->app == MT_NO_APP || e->app == s->app)
                   && mt_may(s, e->endpoint, kinds[e->kind].cluster, kinds[e->kind].needs);
        }
    }
    return false;
}

/* Why an app can never have what it asks for by its full path. */
enum mt_status mt_event_refusal(const struct mt_session *s, const struct mt_path *p) {
    if (!p->event || p->endpoint == MT_ANY_EP || p->cluster == MT_ANY || p->attribute == MT_ANY) {
        return MT_S_OK;
    }
    uint8_t spot = mt_spot_of(p->endpoint);
    if (mt_cluster_find(spot, p->cluster) == NULL) {
        return spot == MT_NO_SPOT ? MT_S_NO_ENDPOINT : MT_S_NO_CLUSTER;
    }
    for (unsigned k = MT_E_NONE + 1u; k < MT_N(kinds); k++) {
        if (means(p, p->endpoint, k)) {
            return mt_may(s, p->endpoint, p->cluster, kinds[k].needs) ? MT_S_OK : MT_S_DENIED;
        }
    }
    return MT_S_NO_EVENT;
}

static void path_put(struct mt_writer *w, uint16_t endpoint, uint32_t cluster, uint32_t id) {
    mt_put_start(w, 0, MT_LIST);
    mt_put_uint(w, 1, endpoint);
    mt_put_uint(w, 2, cluster);
    mt_put_uint(w, 3, id);
    mt_put_end(w);
}

void mt_event_refuse(struct mt_writer *w, const struct mt_path *p, enum mt_status s) {
    mt_put_start(w, MT_ANON, MT_STRUCT);
    mt_put_start(w, 0, MT_STRUCT);
    path_put(w, p->endpoint, p->cluster, p->attribute);
    mt_put_start(w, 1, MT_STRUCT);
    mt_put_uint(w, 0, (uint64_t)s);
    mt_put_end(w);
    mt_put_end(w);
    mt_put_end(w);
}

/* What the app asked the boost to be. */
static void boost_put(struct mt_writer *w, const struct mt_event *e) {
    mt_put_start(w, 0, MT_STRUCT);
    mt_put_uint(w, 0, e->value);
    if ((e->flags & MT_E_HAS_ONE_SHOT) != 0u) {
        mt_put_bool(w, 1, (e->flags & MT_E_ONE_SHOT) != 0u);
    }
    if ((e->flags & MT_E_HAS_EMERGENCY) != 0u) {
        mt_put_bool(w, 2, (e->flags & MT_E_EMERGENCY) != 0u);
    }
    if ((e->flags & MT_E_HAS_TARGET) != 0u) {
        mt_put_int(w, 3, (int32_t)e->more);
    }
    mt_put_end(w);
}

/* A rule: who changed it, and how. The rule itself has no room here, which the standard allows. */
static void rule_put(struct mt_writer *w, const struct mt_event *e) {
    bool pairs = (e->flags & MT_E_PAIRS) != 0u;
    if (pairs) { /* by the setup code, and not as a node */
        mt_put_null(w, 1);
        mt_put_uint(w, 2, 0);
    } else {
        mt_put_uint(w, 1, (uint64_t)e->more << 32 | e->value);
        mt_put_null(w, 2);
    }
    mt_put_uint(w, 3, e->flags & MT_E_HOW);
    mt_put_null(w, 4);
    mt_put_uint(w, 254, mt_apps[e->app].index);
}

void mt_event_put(struct mt_writer *w, uint32_t number) {
    const struct mt_event *e = &events[number % KEPT];
    mt_put_start(w, MT_ANON, MT_STRUCT);
    mt_put_start(w, 1, MT_STRUCT);
    path_put(w, e->endpoint, kinds[e->kind].cluster, kinds[e->kind].id);
    mt_put_uint(w, 1, number);
    mt_put_uint(w, 2, kinds[e->kind].priority);
    mt_put_uint(w, 4, e->at); /* ms since the bridge started */
    mt_put_start(w, 7, MT_STRUCT);
    if (e->kind == MT_E_BOOST) {
        boost_put(w, e);
    } else if (e->kind == MT_E_RULE) {
        rule_put(w, e);
    } else if (e->kind == MT_E_REACH) {
        mt_put_bool(w, 0, e->value != 0u);
    } else if (e->kind != MT_E_BOOST_ENDED) {
        mt_put_uint(w, 0, e->value);
    }
    mt_put_end(w);
    mt_put_end(w);
    mt_put_end(w);
}
