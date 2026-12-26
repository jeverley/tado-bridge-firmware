/* Reading, reports, writing and commands (the standard's Interaction Model).
 * When a report is due is for mt_sub.c. */
#include "mt.h"

#include <string.h>

#define REVISION 12u  /* of the Interaction Model */
#define T_END    0xFF /* the tag that every message ends with */

enum {
    OP_STATUS     = 1,
    OP_READ       = 2,
    OP_SUBSCRIBE  = 3,
    OP_SUBSCRIBED = 4,
    OP_REPORT     = 5,
    OP_WRITE      = 6,
    OP_WRITTEN    = 7,
    OP_INVOKE     = 8,
    OP_ANSWER     = 9,
    OP_TIMED      = 10
};

struct mt_read mt_reads[MT_READS];

const struct mt_cluster *mt_cluster_find(unsigned spot, uint32_t id) {
    unsigned                 n = 0;
    const struct mt_cluster *c = spot < MT_SPOTS ? mt_clusters_at(spot, &n) : NULL;
    for (unsigned i = 0; i < n; i++) {
        if (c[i].id == id) {
            return &c[i];
        }
    }
    return NULL;
}

bool mt_field(const struct mt_command *c, int tag, struct mt_reader *r) {
    *r = c->fields;
    while (mt_next(r)) {
        if (r->tag == tag) {
            return true;
        }
    }
    return false;
}

/* Whoever sent a message to a group hears nothing of it. */
static bool is_group(const struct mt_exch *e) {
    return e->session == MT_GROUP_SESSION;
}

static bool finish(struct mt_tx *t, struct mt_writer *w, uint8_t op) {
    mt_put_uint(w, T_END, REVISION);
    mt_put_end(w);
    if (w->full) {
        mt_msg_cancel(t);
        return false;
    }
    mt_msg_send(t, MT_PROTO_IM, op, w->n);
    return true;
}

static bool status(struct mt_exch *e, enum mt_status s, bool last) {
    if (is_group(e)) {
        mt_exch_free(e);
        return true;
    }
    struct mt_writer w;
    struct mt_tx    *t = mt_msg_begin(e, &w);
    if (t == NULL) {
        return false;
    }
    mt_put_start(&w, MT_ANON, MT_STRUCT);
    mt_put_uint(&w, 0, (uint64_t)s);
    e->closing = last;
    (void)finish(t, &w, OP_STATUS);
    return true;
}

/* --- Reading ---------------------------------------------------------------- */
static bool path_read(const struct mt_reader *in, struct mt_path *p, bool event) {
    struct mt_reader r;
    *p = (struct mt_path){MT_ANY, MT_ANY, MT_ANY_EP, false, event};
    if (in->type != MT_LIST || !mt_enter(in, &r)) {
        return false;
    }
    while (mt_next(&r)) {
        if (event) { /* the same by other tags, and no list. Urgent or not, it is told at once. */
            if (r.tag == 4 && r.type == MT_BOOL) {
                continue;
            }
            r.tag += r.tag >= 1 ? 1 : 0;
        }
        if (r.tag == 2 && mt_is_uint(&r, 0xFFFE)) {
            p->endpoint = (uint16_t)r.value;
        } else if (r.tag == 3 && mt_is_uint(&r, 0xFFFFFFFE)) {
            p->cluster = (uint32_t)r.value;
        } else if (r.tag == 4 && mt_is_uint(&r, 0xFFFFFFFE)) {
            p->attribute = (uint32_t)r.value;
        } else if (r.tag == 5 && r.type == MT_NULL) {
            p->append = true;
        } else if (r.tag >= 2 && r.tag <= 5) {
            return false; /* one item of a list is not to be had alone */
        }
    }
    return !r.bad;
}

static void read_free(struct mt_read *k) {
    if (k->exch != NULL) {
        k->exch->read = MT_NO_READ;
    }
    k->exch = NULL;
    k->sub  = MT_NO_SUB;
}

void mt_read_end(struct mt_read *k) {
    uint8_t sub = k->sub;
    read_free(k);
    if (sub != MT_NO_SUB) {
        mt_sub_drop(sub);
    }
}

static struct mt_read *read_new(void) {
    for (unsigned i = 0; i < MT_READS; i++) {
        if (mt_reads[i].exch == NULL) {
            memset(&mt_reads[i], 0, sizeof mt_reads[i]);
            mt_reads[i].sub = MT_NO_SUB;
            return &mt_reads[i];
        }
    }
    return NULL;
}

static void read_begin(struct mt_read *k, struct mt_exch *e) {
    k->exch      = e;
    k->ready     = true;
    k->upto      = mt_change;
    k->event_end = mt_event_end();
    e->read      = (uint8_t)(k - mt_reads);
}

/* The first event that the app has not had. */
static bool filter_read(const struct mt_reader *filters, uint32_t *event) {
    struct mt_reader r, in;
    if (filters->type != MT_ARRAY || !mt_enter(filters, &r)) {
        return false;
    }
    while (mt_next(&r)) {
        if (r.type != MT_STRUCT || !mt_enter(&r, &in)) {
            return false;
        }
        while (mt_next(&in)) {
            if (in.tag == 1 && in.type != MT_UINT) {
                return false;
            } else if (in.tag == 1) {
                *event = in.value > UINT32_MAX ? UINT32_MAX : (uint32_t)in.value;
            }
        }
        if (in.bad) {
            return false;
        }
    }
    return !r.bad;
}

/* A read, or a subscription, whose first report is much the same. */
static bool read_message(bool subscribes) {
    struct mt_exch  *e = mt_rx.exch;
    struct mt_read  *k = read_new();
    struct mt_reader r, in;
    bool             keep  = true;
    uint32_t         least = 0, most = 0;
    if (k == NULL) {
        return status(e, MT_S_BUSY, true);
    }
    enum mt_status s = MT_S_OK;
    if (!mt_open(&r, mt_rx.data, mt_rx.data_n, MT_STRUCT)) {
        return status(e, MT_S_INVALID_ACTION, true);
    }
    while (s == MT_S_OK && mt_next(&r)) {
        bool event = r.tag == (subscribes ? 4 : 1);
        if ((event || r.tag == (subscribes ? 3 : 0)) && r.type == MT_ARRAY && mt_enter(&r, &in)) {
            while (s == MT_S_OK && mt_next(&in)) {
                if (k->n == (subscribes ? MT_SUB_PATHS : MT_PATHS)) {
                    s = MT_S_PATHS;
                } else if (!path_read(&in, &k->paths[k->n++], event)
                           || k->paths[k->n - 1u].append) {
                    s = MT_S_INVALID_ACTION;
                }
            }
            r.bad |= in.bad;
        } else if (r.tag == (subscribes ? 7 : 3) && r.type == MT_BOOL) {
            k->own_only = r.value != 0u;
        } else if (subscribes && r.tag == 0 && r.type == MT_BOOL) {
            keep = r.value != 0u;
        } else if (subscribes && (r.tag == 1 || r.tag == 2) && mt_is_uint(&r, 0xFFFF)) {
            *(r.tag == 1 ? &least : &most) = (uint32_t)r.value;
        } else if (r.tag == (subscribes ? 5 : 2) && !filter_read(&r, &k->event)) {
            s = MT_S_INVALID_ACTION;
        }
        /* Versions of data that the app has: it gets all of it again, which is allowed. */
    }
    if (r.bad
        || (subscribes
            && (least > most || most == 0u || k->n == 0u
                || mt_sessions[e->session].state != MT_CASE))) {
        s = s == MT_S_PATHS ? s : MT_S_INVALID_ACTION;
    }
    if (s != MT_S_OK) {
        return status(e, s, true);
    }
    if (subscribes) {
        uint8_t sub = mt_sub_new(e->session, keep);
        if (sub == MT_NO_SUB) {
            return status(e, MT_S_EXHAUSTED, true);
        }
        struct mt_sub *u = &mt_subs[sub];
        memcpy(u->paths, k->paths, sizeof u->paths);
        u->n        = k->n;
        u->own_only = k->own_only;
        u->least    = (uint16_t)least;
        u->most     = (uint16_t)(most > 3600u ? 3600u : most);
        k->sub      = sub;
        k->first    = true;
    }
    read_begin(k, e);
    return true;
}

bool mt_im_report_begin(uint8_t sub) {
    struct mt_sub  *u = &mt_subs[sub];
    struct mt_read *k = read_new();
    struct mt_exch *e = k != NULL ? mt_exch_begin(u->session) : NULL;
    if (e == NULL) {
        return false;
    }
    memcpy(k->paths, u->paths, sizeof u->paths);
    k->n        = u->n;
    k->own_only = u->own_only;
    k->sub      = sub;
    k->event    = u->event;
    u->told_at  = mt_now;
    read_begin(k, e);
    return true;
}

/* The app has the whole report. */
static void reported(struct mt_read *k) {
    mt_subs[k->sub].told  = k->upto;
    mt_subs[k->sub].event = k->event_end;
    mt_subs[k->sub].live  = true;
    read_free(k);
}

static void
put_path(struct mt_writer *w, int tag, uint16_t ep, uint32_t cluster, uint32_t id, bool item) {
    mt_put_start(w, tag, MT_LIST);
    mt_put_uint(w, 2, ep);
    mt_put_uint(w, 3, cluster);
    mt_put_uint(w, 4, id);
    if (item) {
        mt_put_null(w, 5); /* one more item at the end */
    }
    mt_put_end(w);
}

/* What every cluster has: which attributes and commands, and its revision. */
static bool global(const struct mt_cluster *c, uint32_t id, struct mt_writer *w) {
    if (id < 0xFFF8u || id == 0xFFFAu) {
        return false;
    }
    if (id >= 0xFFFCu) {
        mt_put_uint(w, 2, id == 0xFFFDu ? c->revision : c->features);
        return true;
    }
    mt_put_start(w, 2, MT_ARRAY);
    if (id == 0xFFFBu) {
        for (unsigned i = 0; i < c->n_attributes; i++) {
            mt_put_uint(w, MT_ANON, MT_ID(c->attributes[i]));
        }
        for (uint32_t g = 0xFFF8u; g <= 0xFFFDu; g++) {
            if (g != 0xFFFAu) {
                mt_put_uint(w, MT_ANON, g);
            }
        }
    } else {
        const uint8_t *p = id == 0xFFF9u ? c->commands : c->answers;
        for (unsigned i = 0; i < (id == 0xFFF9u ? c->n_commands : c->n_answers); i++) {
            mt_put_uint(w, MT_ANON, p[i]);
        }
    }
    mt_put_end(w);
    return true;
}

/* The attribute at place i of a cluster, the five of every cluster after its
 * own; MT_ANY past the last. */
static uint32_t attribute_at(const struct mt_cluster *c, unsigned i) {
    static const uint16_t all[] = {0xFFF8, 0xFFF9, 0xFFFB, 0xFFFC, 0xFFFD};
    if (i < c->n_attributes) {
        return c->attributes[i];
    }
    i -= c->n_attributes;
    return i < 5u ? all[i] : MT_ANY;
}

static uint32_t number_of(uint32_t attribute) {
    return attribute < 0xFFF8u ? MT_ID(attribute) : attribute;
}

/* Whether the path means this attribute and the app may read it. news: what
 * changed at the spot, MT_IS_NEW for everything. */
static bool wanted(const struct mt_session *s,
                   const struct mt_path    *p,
                   unsigned                 spot,
                   const struct mt_cluster *c,
                   uint32_t                 at,
                   uint8_t                  news) {
    bool own = at < 0xFFF8u;
    if (p->attribute != MT_ANY && p->attribute != number_of(at)) {
        return false;
    }
    if ((news & MT_IS_NEW) == 0u
        && (!own || MT_TOLD_BY(at) == 0u || (news >> (MT_TOLD_BY(at) - 1u) & 1u) == 0u)) {
        return false;
    }
    return mt_may(
        s, mt_endpoint_at(spot), c->id, own && (at & MT_IS_ADMIN) != 0u ? MT_ADMIN : MT_VIEW);
}

/* What changed at a spot since a change's number. */
static uint8_t news_at(unsigned spot, uint32_t since) {
    return mt_changes[spot] > since ? mt_changed[spot] : 0u;
}

bool mt_im_has_news(const struct mt_sub *u) {
    const struct mt_session *s = &mt_sessions[u->session];
    for (uint32_t e = mt_event_from(u->event); e < mt_event_end(); e++) {
        if (mt_event_wanted(s, u->paths, u->n, e)) {
            return true;
        }
    }
    for (unsigned spot = 0; spot < MT_SPOTS; spot++) {
        uint8_t                  news = news_at(spot, u->told);
        unsigned                 n    = 0;
        const struct mt_cluster *c    = news != 0u ? mt_clusters_at(spot, &n) : NULL;
        for (unsigned i = 0; i < n * u->n; i++) {
            const struct mt_path    *p = &u->paths[i / n];
            const struct mt_cluster *k = &c[i % n];
            if (p->event || (p->endpoint != MT_ANY_EP && p->endpoint != mt_endpoint_at(spot))
                || (p->cluster != MT_ANY && p->cluster != k->id)) {
                continue;
            }
            for (unsigned a = 0; attribute_at(k, a) != MT_ANY; a++) {
                if (wanted(s, p, spot, k, attribute_at(k, a), news)) {
                    return true;
                }
            }
        }
    }
    return false;
}

static void error_put(struct mt_writer *w, const struct mt_path *p, enum mt_status s) {
    mt_put_start(w, MT_ANON, MT_STRUCT);
    mt_put_start(w, 0, MT_STRUCT);
    put_path(w, 0, p->endpoint, p->cluster, p->attribute, false);
    mt_put_start(w, 1, MT_STRUCT);
    mt_put_uint(w, 0, (uint64_t)s);
    mt_put_end(w);
    mt_put_end(w);
    mt_put_end(w);
}

/* One attribute, or one item of it. */
static enum mt_status one(struct mt_read          *k,
                          const struct mt_session *s,
                          const struct mt_cluster *c,
                          uint32_t                 attribute,
                          struct mt_writer        *w) {
    bool           own = attribute < 0xFFF8u, list = own && (attribute & MT_IS_LIST) != 0u;
    uint32_t       id = own ? MT_ID(attribute) : attribute;
    enum mt_status r  = MT_S_OK;
    mt_put_start(w, MT_ANON, MT_STRUCT);
    mt_put_start(w, 1, MT_STRUCT);
    mt_put_uint(w, 0, mt_version(k->spot));
    put_path(w, 1, mt_endpoint_at(k->spot), c->id, id, list && k->item != 0u);
    struct mt_ask a = {.session = s, .spot = k->spot, .w = w, .own_only = k->own_only};
    if (list && k->item == 0u) { /* first an empty list, then its items */
        mt_put_start(w, 2, MT_ARRAY);
        mt_put_end(w);
    } else if (own) {
        r = c->read(&a, (uint16_t)id, 2, list ? k->item - 1u : 0u);
    } else {
        (void)global(c, id, w);
    }
    mt_put_end(w);
    mt_put_end(w);
    if (r == MT_S_OK && list) {
        k->item++;
    } else if (r == MT_S_OK) {
        r = MT_S_END;
    }
    return r;
}

/* The end of a report: closing the array, "more follows", the revision. */
#define TAIL 16u

/* The report being put together, over several passes if storage is asked. What
 * is read goes straight to its place in the message. */
static struct {
    struct mt_read  *k;
    struct mt_tx    *t;
    struct mt_writer w;
    size_t           begun; /* the message's length with nothing read yet */
} building;

bool mt_im_is_building(void) {
    return building.k != NULL;
}

/* Why an attribute that was asked for by its full path cannot be read. */
static enum mt_status refusal(const struct mt_session *s, const struct mt_path *p) {
    uint8_t                  spot = mt_spot_of(p->endpoint);
    const struct mt_cluster *c    = mt_cluster_find(spot, p->cluster);
    if (c == NULL) {
        return spot == MT_NO_SPOT ? MT_S_NO_ENDPOINT : MT_S_NO_CLUSTER;
    }
    for (unsigned i = 0; attribute_at(c, i) != MT_ANY; i++) {
        if (number_of(attribute_at(c, i)) == p->attribute) {
            return wanted(s, p, spot, c, attribute_at(c, i), MT_IS_NEW) ? MT_S_OK : MT_S_DENIED;
        }
    }
    return MT_S_NO_ATTRIBUTE;
}

/* After the attributes: which events the app cannot have, if it is the first report, and then those
 * that there are. True if all are in the message. */
static bool
events_put(struct mt_read *k, const struct mt_session *s, struct mt_writer *w, bool all) {
    bool begun = false;
    k->event   = mt_event_from(k->event);
    for (;;) {
        bool           refuses = all && k->spot < k->n;
        enum mt_status r       = refuses ? mt_event_refusal(s, &k->paths[k->spot]) : MT_S_OK;
        size_t         n       = w->n;
        if (!refuses && k->event >= k->event_end) {
            return true;
        }
        if (refuses ? r != MT_S_OK : mt_event_wanted(s, k->paths, k->n, k->event)) {
            if (!begun) {
                if (n == building.begun) {
                    w->n -= 2u; /* the start of the list of attributes, which has none */
                } else {
                    mt_put_end(w);
                }
                mt_put_start(w, 2, MT_ARRAY);
            }
            if (refuses) {
                mt_event_refuse(w, &k->paths[k->spot], r);
            } else {
                mt_event_put(w, k->event);
            }
            if (w->full) { /* in the next message */
                w->n    = n;
                w->full = false;
                return false;
            }
            begun = true;
        }
        if (refuses) {
            k->spot++;
        } else {
            k->event++;
        }
    }
}

/* Fills one message. False if it could not begin or waits for storage. */
static bool report(struct mt_read *k) {
    struct mt_exch          *e    = k->exch;
    const struct mt_session *s    = &mt_sessions[e->session];
    bool                     subs = k->sub != MT_NO_SUB, all = !subs || k->first;
    struct mt_writer         w;
    struct mt_tx            *t = building.t;
    if (building.k != NULL) {
        w = building.w;
    } else {
        t = mt_msg_begin(e, &w);
        if (t == NULL) {
            return false;
        }
        w.max -= TAIL;
        mt_put_start(&w, MT_ANON, MT_STRUCT);
        if (subs) {
            mt_put_uint(&w, 0, mt_subs[k->sub].id);
        }
        mt_put_start(&w, 1, MT_ARRAY);
        building.begun = w.n;
    }
    building.k = NULL;
    building.t = NULL;
    for (; k->path < k->n; k->path++, k->spot = k->cluster = k->attribute = 0, k->item = 0) {
        const struct mt_path *p = &k->paths[k->path];
        if (p->event) {
            continue;
        }
        if (all && p->endpoint != MT_ANY_EP && p->cluster != MT_ANY && p->attribute != MT_ANY) {
            enum mt_status r = refusal(s, p);
            if (r != MT_S_OK) {
                size_t n = w.n;
                error_put(&w, p, r);
                if (w.full) {
                    w.n    = n;
                    w.full = false;
                    goto full;
                }
                continue;
            }
        }
        for (; k->spot < MT_SPOTS; k->spot++, k->cluster = 0) {
            uint8_t  news = all ? MT_IS_NEW : news_at(k->spot, mt_subs[k->sub].told);
            unsigned cn;
            const struct mt_cluster *cs = mt_clusters_at(k->spot, &cn);
            if (news == 0u
                || (p->endpoint != MT_ANY_EP && p->endpoint != mt_endpoint_at(k->spot))) {
                continue;
            }
            for (; k->cluster < cn; k->cluster++, k->attribute = 0) {
                const struct mt_cluster *c = &cs[k->cluster];
                if (p->cluster != MT_ANY && p->cluster != c->id) {
                    continue;
                }
                for (;; k->attribute++, k->item = 0) {
                    uint32_t at = attribute_at(c, k->attribute);
                    if (at == MT_ANY) {
                        break;
                    }
                    /* Not left out in the middle: the rest of a list follows. */
                    if (k->item == 0u && !wanted(s, p, k->spot, c, at, news)) {
                        continue;
                    }
                    for (;;) {
                        size_t         n = w.n;
                        enum mt_status r = one(k, s, c, at, &w);
                        if (r == MT_S_AGAIN) {
                            w.n        = n;
                            building.k = k;
                            building.t = t;
                            building.w = w;
                            return false;
                        }
                        if (w.full) {
                            w.n    = n;
                            w.full = false;
                            if (n == building.begun) { /* would never fit */
                                break;
                            }
                            if (k->item != 0u && r == MT_S_OK) {
                                k->item--; /* this one again */
                            }
                            goto full;
                        }
                        if (r != MT_S_OK) {
                            if (r == MT_S_END && (at >= 0xFFF8u || (at & MT_IS_LIST) == 0u)) {
                                break; /* a value: done */
                            }
                            w.n = n; /* past a list's last item */
                            /* An app that asked for this alone hears why it cannot be read. */
                            if (r != MT_S_END && p->endpoint != MT_ANY_EP && p->cluster != MT_ANY
                                && p->attribute != MT_ANY) {
                                error_put(&w, p, r);
                                if (w.full) {
                                    w.n    = n;
                                    w.full = false;
                                    goto full; /* in the next message */
                                }
                            }
                            break;
                        }
                    }
                }
            }
        }
    }
    k->done = events_put(k, s, &w, all);
full:
    w.max += TAIL;
    /* With nothing to say a report only tells that the bridge is there. */
    bool nothing = subs && w.n == building.begun;
    if (nothing) {
        w.n -= 2u; /* the start of the list */
    } else {
        mt_put_end(&w);
    }
    if (!k->done) {
        mt_put_bool(&w, 3, true);
    } else if (!subs || (nothing && !k->first)) {
        mt_put_bool(&w, 4, true); /* no answer is needed */
        e->closing = true;
        if (subs) {
            reported(k);
        } else {
            read_free(k);
        }
    }
    return finish(t, &w, OP_REPORT);
}

bool mt_im_poll(void) {
    static uint8_t turn; /* one part each, so that no app waits for all of another's */
    for (unsigned i = 0; i < MT_READS; i++) {
        struct mt_read *k = &mt_reads[(turn + i) % MT_READS];
        /* The next part goes once the app has said that it wants it, which
         * is when the one before is off the table. */
        if (building.k == k
            || (building.k == NULL && k->exch != NULL && k->ready && !mt_msg_is_waiting(k->exch))) {
            k->ready = false;
            if (!report(k)) {
                k->ready = building.k == NULL && k->exch != NULL;
                return building.k != NULL;
            }
            turn = (uint8_t)((turn + i + 1u) % MT_READS);
            return true;
        }
    }
    return false;
}

/* --- Writing ---------------------------------------------------------------- */
/* Writes one value to every place that the path means, and answers for each. */
static void write_one(const struct mt_session *s,
                      const struct mt_path    *p,
                      const struct mt_reader  *version,
                      const struct mt_reader  *v,
                      struct mt_writer        *w) {
    bool any = p->endpoint == MT_ANY_EP, group = s->state == MT_GROUP;
    if (group && (!any || !mt_group_may(p->cluster, p->attribute))) {
        return;
    }
    for (unsigned spot = 0; spot < MT_SPOTS; spot++) {
        if (!any) {
            spot = mt_spot_of(p->endpoint);
        }
        if (group && !mt_group_has(spot)) {
            continue;
        }
        struct mt_path           at = {p->cluster, p->attribute, 0, false, false};
        const struct mt_cluster *c  = mt_cluster_find(spot, p->cluster);
        enum mt_status           r  = spot == MT_NO_SPOT ? MT_S_NO_ENDPOINT
                                      : c == NULL        ? MT_S_NO_CLUSTER
                                                         : MT_S_NO_ATTRIBUTE;
        for (unsigned i = 0; c != NULL && attribute_at(c, i) != MT_ANY; i++) {
            uint32_t a = attribute_at(c, i);
            if (number_of(a) != p->attribute) {
                continue;
            }
            unsigned by = a < 0xFFF8u ? MT_WRITTEN_BY(a) : 0u;
            if (by == 0u) {
                r = MT_S_NO_WRITE;
            } else if (!mt_may(s, mt_endpoint_at(spot), c->id, (uint8_t)(MT_PROXY_VIEW + by))) {
                r = MT_S_DENIED;
            } else if (version->type == MT_UINT && version->value != mt_version(spot)) {
                r = MT_S_VERSION;
            } else if (p->append && (a & (MT_IS_LIST | MT_IS_WHOLE)) == 0u) {
                r = MT_S_WRONG_TYPE;
            } else {
                r = c->write(&(struct mt_ask){s, (uint8_t)spot, NULL, false, p->append, mt_rx.exch},
                             (uint16_t)p->attribute,
                             v);
            }
        }
        at.endpoint = any ? mt_endpoint_at(spot) : p->endpoint;
        /* Of all places only those that have it, and may be written by this app. */
        if (!any
            || (c != NULL && r != MT_S_NO_ATTRIBUTE && r != MT_S_NO_WRITE && r != MT_S_DENIED)) {
            mt_put_start(w, MT_ANON, MT_STRUCT);
            put_path(w, 0, at.endpoint, at.cluster, at.attribute, false);
            mt_put_start(w, 1, MT_STRUCT);
            mt_put_uint(w, 0, (uint64_t)r);
            mt_put_end(w);
            mt_put_end(w);
        }
        if (!any) {
            return;
        }
    }
}

/* The first time to see whether it can be read at all, w NULL, so that nothing
 * is written of a message that is wrong further on. */
static bool write_each(const struct mt_reader *list, struct mt_writer *w) {
    struct mt_reader in, r, version, v;
    if (!mt_enter(list, &in)) {
        return false;
    }
    while (mt_next(&in)) {
        struct mt_path p = {MT_ANY, MT_ANY, MT_ANY_EP, false, false};
        version.type     = MT_NULL;
        v.type           = MT_END;
        if (in.type != MT_STRUCT || !mt_enter(&in, &r)) {
            return false;
        }
        while (mt_next(&r)) {
            if (r.tag == 0 && mt_is_uint(&r, UINT32_MAX)) {
                version = r;
            } else if (r.tag == 1 && !path_read(&r, &p, false)) {
                return false;
            } else if (r.tag == 2) {
                v = r;
            }
        }
        if (r.bad || p.cluster == MT_ANY || p.attribute == MT_ANY || v.type == MT_END) {
            return false;
        }
        if (w != NULL) {
            write_one(&mt_sessions[mt_rx.exch->session], &p, &version, &v, w);
        }
    }
    return !in.bad;
}

/* Whether a message came in time, if its app said that it would. */
static enum mt_status in_time(struct mt_exch *e, bool timed) {
    return timed != e->timed              ? MT_S_TIMED_MISMATCH
           : e->timed && mt_due(e->until) ? MT_S_TIMEOUT
                                          : MT_S_OK;
}

/* The answer to a write that is not given before the storage has it. */
static struct {
    struct mt_tx    *t;
    struct mt_writer w;
    bool             quiet;
} written;

static bool write_end(void) {
    struct mt_exch *e = mt_rx.exch;
    enum mt_status  s = mt_keep_result(mt_sessions[e->session].app);
    if (s == MT_S_AGAIN) {
        return false;
    }
    if (written.quiet || s != MT_S_OK) {
        mt_msg_cancel(written.t);
        if (!written.quiet) {
            return status(e, s, true); /* it is tried again, but may be lost */
        }
        mt_msg_ack(e);
        mt_exch_free(e);
        return true;
    }
    return finish(written.t, &written.w, OP_WRITTEN) || status(e, MT_S_EXHAUSTED, true);
}

static bool write_message(void) {
    struct mt_exch  *e = mt_rx.exch;
    struct mt_reader r, list;
    bool             quiet = false, more = false, timed = false;
    if (mt_rx.step != 0u) {
        return write_end();
    }
    list.type = MT_END;
    if (!mt_open(&r, mt_rx.data, mt_rx.data_n, MT_STRUCT)) {
        return status(e, MT_S_INVALID_ACTION, true);
    }
    while (mt_next(&r)) {
        if (r.tag == 0 && r.type == MT_BOOL) {
            quiet = r.value != 0u;
        } else if (r.tag == 1 && r.type == MT_BOOL) {
            timed = r.value != 0u;
        } else if (r.tag == 2 && r.type == MT_ARRAY) {
            list = r;
        } else if (r.tag == 3 && r.type == MT_BOOL) {
            more = r.value != 0u;
        }
    }
    if (r.bad || list.type == MT_END || !write_each(&list, NULL)) {
        return status(e, MT_S_INVALID_ACTION, true);
    }
    if (is_group(e)) {
        quiet = true;
        more  = false;
    }
    enum mt_status s = in_time(e, timed);
    if (s != MT_S_OK) {
        return status(e, s, true);
    }
    struct mt_writer w;
    struct mt_tx    *t = mt_msg_begin(e, &w);
    if (t == NULL) {
        return false; /* before anything is written: it comes back here */
    }
    mt_put_start(&w, MT_ANON, MT_STRUCT);
    mt_put_start(&w, 0, MT_ARRAY);
    (void)write_each(&list, &w);
    mt_put_end(&w);
    e->closing    = !more;
    e->until      = mt_now + 60000u; /* the first part was in time */
    written.t     = t;
    written.w     = w;
    written.quiet = quiet && !more;
    /* What is kept of an app: its rules once they are whole, and its groups. */
    uint8_t app  = mt_sessions[e->session].app;
    bool    kept = !more && mt_rules_end(e);
    if (kept || (app < MT_APPS && mt_keep_result(app) == MT_S_AGAIN)) {
        mt_rx.step = 1;
        return false;
    }
    if (written.quiet) {
        mt_msg_cancel(t);
        mt_msg_ack(e);
        mt_exch_free(e);
        return true;
    }
    return finish(t, &w, OP_WRITTEN) || status(e, MT_S_EXHAUSTED, true);
}

/* --- Commands --------------------------------------------------------------- */
static bool takes(const struct mt_cluster *k, uint32_t command) {
    for (unsigned i = 0; i < k->n_commands; i++) {
        if (k->commands[i] == command) {
            return true;
        }
    }
    return false;
}

/* The same command to each room of a group that the group may tell it to. What each would answer
 * is written over by the next one's. On its own, so that pairing does not carry its stack. */
__attribute__((noinline)) static void invoke_group(const struct mt_command *all,
                                                   uint32_t                 cluster,
                                                   uint32_t                 command,
                                                   struct mt_writer        *w) {
    for (uint8_t spot = 0; mt_group_may(cluster, command) && spot < MT_SPOTS; spot++) {
        const struct mt_cluster *k = mt_group_has(spot) ? mt_cluster_find(spot, cluster) : NULL;
        const struct mt_session *s = &mt_sessions[MT_GROUP_SESSION];
        if (k == NULL || !takes(k, command)
            || !mt_may(s, mt_endpoint_at(spot), cluster, k->needs)) {
            continue;
        }
        struct mt_writer  out = *w;
        struct mt_command c   = *all;
        c.ask                 = (struct mt_ask){.session = s, .spot = spot, .w = &out};
        (void)k->invoke(&c, (uint8_t)command);
    }
}

static bool invoke_message(void) {
    struct mt_reader  r, in, cmd, path;
    struct mt_command c;
    bool              quiet = false, found = false, has_ref = false, timed = false;
    uint32_t          cluster = MT_ANY, command = MT_ANY, ref = 0;
    uint16_t          endpoint = MT_ANY_EP;
    memset(&c, 0, sizeof c);
    if (!mt_open(&r, mt_rx.data, mt_rx.data_n, MT_STRUCT)) {
        return status(mt_rx.exch, MT_S_INVALID_ACTION, true);
    }
    while (mt_next(&r)) {
        if (r.tag == 0 && r.type == MT_BOOL) {
            quiet = r.value != 0u;
        } else if (r.tag == 1 && r.type == MT_BOOL) {
            timed = r.value != 0u;
        } else if (r.tag == 2 && r.type == MT_ARRAY && mt_enter(&r, &in)) {
            while (mt_next(&in)) {
                if (found || !mt_enter(&in, &cmd)) {
                    r.bad = true; /* one at a time, as MaxPathsPerInvoke says */
                    break;
                }
                found = true;
                while (mt_next(&cmd)) {
                    if (cmd.tag == 0 && cmd.type == MT_LIST && mt_enter(&cmd, &path)) {
                        while (mt_next(&path)) {
                            if (path.tag == 0 && mt_is_uint(&path, 0xFFFE)) {
                                endpoint = (uint16_t)path.value;
                            } else if (path.tag == 1 && mt_is_uint(&path, 0xFFFFFFFE)) {
                                cluster = (uint32_t)path.value;
                            } else if (path.tag == 2 && mt_is_uint(&path, 0xFFFFFFFE)) {
                                command = (uint32_t)path.value;
                            }
                        }
                        r.bad |= path.bad;
                    } else if (cmd.tag == 1 && cmd.type == MT_STRUCT) {
                        (void)mt_enter(&cmd, &c.fields);
                    } else if (cmd.tag == 2 && mt_is_uint(&cmd, 0xFFFF)) {
                        has_ref = true;
                        ref     = (uint32_t)cmd.value;
                    }
                }
                r.bad |= cmd.bad;
            }
            r.bad |= in.bad;
        }
    }
    if (r.bad || !found || (endpoint == MT_ANY_EP) != is_group(mt_rx.exch) || cluster == MT_ANY
        || command == MT_ANY) {
        return status(mt_rx.exch, MT_S_INVALID_ACTION, true);
    }
    struct mt_session *s  = &mt_sessions[mt_rx.exch->session];
    struct mt_exch    *e  = mt_rx.exch;
    enum mt_status     st = mt_rx.step == 0u ? in_time(e, timed) : MT_S_OK;
    if (st != MT_S_OK) {
        return status(e, st, true);
    }
    struct mt_writer w;
    struct mt_tx    *t = mt_msg_begin(e, &w);
    if (t == NULL) {
        return false;
    }
    if (is_group(e)) {
        invoke_group(&c, cluster, command, &w);
        mt_msg_cancel(t);
        mt_exch_free(e);
        return true;
    }
    mt_put_start(&w, MT_ANON, MT_STRUCT);
    mt_put_bool(&w, 0, false);
    mt_put_start(&w, 1, MT_ARRAY);
    size_t                   at   = w.n;
    uint8_t                  spot = mt_spot_of(endpoint);
    const struct mt_cluster *k    = mt_cluster_find(spot, cluster);
    if (spot == MT_NO_SPOT) {
        st = MT_S_NO_ENDPOINT;
    } else if (k == NULL) {
        st = MT_S_NO_CLUSTER;
    } else {
        st = !takes(k, command)                       ? MT_S_NO_COMMAND
             : mt_may(s, endpoint, cluster, k->needs) ? MT_S_OK
                                                      : MT_S_DENIED;
    }
    if (st == MT_S_OK) {
        /* As if it had an answer of its own; else it is written again below.
         * The answer's number has always the same size, and is put in then. */
        mt_put_start(&w, MT_ANON, MT_STRUCT);
        mt_put_start(&w, 0, MT_STRUCT);
        mt_put_start(&w, 0, MT_LIST);
        mt_put_uint(&w, 0, endpoint);
        mt_put_uint(&w, 1, cluster);
        size_t number = w.n + 2u;
        mt_put_uint(&w, 2, 0);
        mt_put_end(&w);
        mt_put_start(&w, 1, MT_STRUCT);
        c.ask    = (struct mt_ask){.session = s, .spot = spot, .w = &w, .exch = e};
        c.answer = MT_ANY;
        c.timed  = timed;
        st       = k->invoke(&c, (uint8_t)command);
        if (st == MT_S_AGAIN) {
            mt_msg_cancel(t);
            mt_rx.step = 1; /* it has begun */
            return false;
        }
        if (mt_rx.exch == NULL) { /* it ended the connection */
            return true;
        }
        if (st == MT_S_OK && c.answer != MT_ANY) {
            w.p[number] = (uint8_t)c.answer;
            mt_put_end(&w);
            if (has_ref) {
                mt_put_uint(&w, 2, ref);
            }
            mt_put_end(&w);
            mt_put_end(&w);
            at = 0;
        }
    }
    if (at != 0u) {
        w.n    = at;
        w.full = false;
        mt_put_start(&w, MT_ANON, MT_STRUCT);
        mt_put_start(&w, 1, MT_STRUCT);
        mt_put_start(&w, 0, MT_LIST);
        mt_put_uint(&w, 0, endpoint);
        mt_put_uint(&w, 1, cluster);
        mt_put_uint(&w, 2, command);
        mt_put_end(&w);
        mt_put_start(&w, 1, MT_STRUCT);
        if ((st & MT_S_OF_CLUSTER) != 0) {
            mt_put_uint(&w, 0, MT_S_FAILURE);
            mt_put_uint(&w, 1, (uint64_t)(st & 0xFF));
        } else {
            mt_put_uint(&w, 0, (uint64_t)st);
        }
        mt_put_end(&w);
        if (has_ref) {
            mt_put_uint(&w, 2, ref);
        }
        mt_put_end(&w);
        mt_put_end(&w);
    }
    mt_put_end(&w);
    e->closing = true;
    if (quiet) {
        mt_msg_cancel(t);
        mt_msg_ack(e);
        mt_exch_free(e);
        return true;
    }
    if (!finish(t, &w, OP_ANSWER)) {
        return status(e, MT_S_EXHAUSTED, true);
    }
    return true;
}

/* What comes next has to come soon, so that nobody can hold it back and let it
 * through later. */
static bool timed_message(void) {
    struct mt_exch  *e = mt_rx.exch;
    struct mt_reader r;
    if (!mt_open(&r, mt_rx.data, mt_rx.data_n, MT_STRUCT) || !mt_next(&r) || r.tag != 0
        || !mt_is_uint(&r, 0xFFFF)) {
        return status(e, MT_S_INVALID_ACTION, true);
    }
    if (!status(e, MT_S_OK, false)) {
        return false;
    }
    e->timed = true;
    e->until = mt_now + (uint32_t)r.value;
    return true;
}

/* An app's word on a part of an answer or a report. */
static bool is_good(const uint8_t *p, size_t n) {
    struct mt_reader r;
    return mt_open(&r, p, n, MT_STRUCT) && mt_next(&r) && r.tag == 0 && mt_is_uint(&r, 0);
}

bool mt_im_wants_more(const struct mt_exch *e, uint8_t op, const uint8_t *p, size_t n) {
    return op == OP_STATUS && e->read != MT_NO_READ && !mt_reads[e->read].done
           && !mt_reads[e->read].ready && !mt_msg_is_waiting(e) && is_good(p, n);
}
void mt_im_more(const struct mt_exch *e) {
    mt_reads[e->read].ready = true;
}

static bool status_message(void) {
    struct mt_exch *e  = mt_rx.exch;
    struct mt_read *k  = e->read != MT_NO_READ ? &mt_reads[e->read] : NULL;
    bool            ok = is_good(mt_rx.data, mt_rx.data_n);
    if (k != NULL && ok && !k->done) {
        k->ready = true;
        return true;
    }
    if (k != NULL && ok && k->first) {
        const struct mt_sub *u = &mt_subs[k->sub];
        struct mt_writer     w;
        struct mt_tx        *t = mt_msg_begin(e, &w);
        if (t == NULL) {
            return false;
        }
        mt_put_start(&w, MT_ANON, MT_STRUCT);
        mt_put_uint(&w, 0, u->id);
        mt_put_uint(&w, 2, u->most);
        reported(k);
        e->closing = true;
        return finish(t, &w, OP_SUBSCRIBED);
    }
    if (k != NULL && ok) {
        reported(k);
    }
    mt_msg_ack(e);
    mt_exch_free(e); /* and a subscription, if the app no longer wants it */
    return true;
}

bool mt_im_message(void) {
    struct mt_exch *e = mt_rx.exch;
    if (e->ours && mt_rx.op != OP_STATUS) {
        mt_msg_ack(e);
        mt_exch_free(e);
        return true;
    }
    if (is_group(e) && mt_rx.op != OP_WRITE && mt_rx.op != OP_INVOKE) {
        mt_exch_free(e);
        return true;
    }
    switch (mt_rx.op) {
        case OP_READ:
        case OP_SUBSCRIBE:
            return e->read != MT_NO_READ || read_message(mt_rx.op == OP_SUBSCRIBE);
        case OP_WRITE:
            return write_message();
        case OP_INVOKE:
            return invoke_message();
        case OP_TIMED:
            return timed_message();
        case OP_STATUS:
            return status_message();
        default:
            return status(e, MT_S_INVALID_ACTION, true);
    }
}
