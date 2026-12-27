/* An app writes who may do what: its own rules, as a whole list, or emptied and
 * then rule by rule, in one message or in several. */
#include "mt.h"

#include <string.h>

struct mt_list mt_list;

/* A node, or a group of nodes with a version; of messages to groups, a group. */
static bool subject_is_right(uint64_t v, uint8_t auth) {
    if (auth != MT_AUTH_CASE) {
        return v != 0u && v <= 0xFFFFu;
    }
    if (v >> 32 == 0xFFFFFFFDu) {
        return (v & 0xFFFFu) != 0u;
    }
    return v != 0u && v < 0xFFFFFFF000000000u;
}

static enum mt_status target_read(const struct mt_reader *v, struct mt_rule *t, unsigned n) {
    struct mt_reader r;
    if (n == MT_TARGETS) {
        return MT_S_EXHAUSTED;
    }
    if (v->type != MT_STRUCT || !mt_enter(v, &r)) {
        return MT_S_CONSTRAINT;
    }
    while (mt_next(&r)) {
        if (r.type == MT_NULL) {
            continue;
        }
        if (r.tag == 0 && mt_is_uint(&r, 0xFFFFFFFE)) {
            t->targets[n].cluster = (uint32_t)r.value;
            t->targets[n].has |= 1u;
        } else if (r.tag == 1 && mt_is_uint(&r, 0xFFFE)) {
            t->targets[n].endpoint = (uint16_t)r.value;
            t->targets[n].has |= 2u;
        } else {
            return MT_S_CONSTRAINT; /* a kind of device cannot be a target here */
        }
    }
    return r.bad || t->targets[n].has == 0u ? MT_S_CONSTRAINT : MT_S_OK;
}

static enum mt_status rule_read(const struct mt_reader *v, struct mt_rule *t) {
    struct mt_reader r, in;
    enum mt_status   s = MT_S_OK;
    unsigned         n;
    memset(t, 0, sizeof *t);
    if (v->type != MT_STRUCT || !mt_enter(v, &r)) {
        return MT_S_CONSTRAINT;
    }
    /* What it says of itself comes before its lists. */
    while (s == MT_S_OK && mt_next(&r)) {
        if (r.tag == 1 && mt_is_uint(&r, MT_ADMIN)) {
            t->privilege = (uint8_t)r.value;
        } else if (r.tag == 2 && mt_is_uint(&r, 3)) {
            t->auth = (uint8_t)r.value;
        } else if ((r.tag == 3 || r.tag == 4) && r.type == MT_ARRAY && mt_enter(&r, &in)) {
            for (n = 0; s == MT_S_OK && mt_next(&in); n++) {
                if (r.tag == 4) {
                    s = target_read(&in, t, n);
                } else if (n == MT_SUBJECTS) {
                    s = MT_S_EXHAUSTED;
                } else if (in.type != MT_UINT || !subject_is_right(in.value, t->auth)) {
                    s = MT_S_CONSTRAINT;
                } else {
                    t->subjects[n] = in.value;
                }
            }
            r.bad |= in.bad;
        } else if (r.tag >= 1 && r.tag <= 4 && !(r.tag >= 3 && r.type == MT_NULL)) {
            s = MT_S_CONSTRAINT;
        }
    }
    if (s != MT_S_OK) {
        return s;
    }
    /* Whoever has the setup code has no rule, and a group does not manage. */
    return r.bad || t->privilege == 0u || t->auth < MT_AUTH_CASE
                   || (t->auth != MT_AUTH_CASE && t->privilege == MT_ADMIN)
               ? MT_S_CONSTRAINT
               : MT_S_OK;
}

static enum mt_status rule_add(const struct mt_reader *v) {
    if (mt_list.n == MT_RULES) {
        return MT_S_EXHAUSTED;
    }
    enum mt_status s = rule_read(v, &mt_list.rules[mt_list.n]);
    if (s == MT_S_OK) {
        mt_list.n++;
    } else {
        memset(&mt_list.rules[mt_list.n], 0, sizeof mt_list.rules[0]);
    }
    return s;
}

enum mt_status mt_rules_write(const struct mt_ask *a, uint16_t id, const struct mt_reader *v) {
    (void)id;
    struct mt_reader r;
    enum mt_status   s = MT_S_OK;
    if (a->session->app >= MT_APPS) {
        return MT_S_DENIED; /* rules are of an app */
    }
    bool mine = mt_list.exch == a->exch && a->exch->writes;
    if (!mine && mt_list.exch != NULL && mt_list.exch->writes) {
        return MT_S_BUSY; /* another app is at it */
    }
    if (!mine && !mt_keep_has_turn(a->session->app)) {
        return MT_S_BUSY;
    }
    if (!mine) {
        /* One more is added to those that there are. */
        memset(&mt_list, 0, sizeof mt_list);
        mt_list.exch    = a->exch;
        a->exch->writes = true;
        memcpy(mt_list.rules, mt_rules[a->session->app], sizeof mt_list.rules);
        while (mt_list.n < MT_RULES && mt_list.rules[mt_list.n].privilege != 0u) {
            mt_list.n++;
        }
    }
    if (a->append) {
        s = rule_add(v);
    } else if (v->type != MT_ARRAY || !mt_enter(v, &r)) {
        s = MT_S_WRONG_TYPE;
    } else {
        memset(mt_list.rules, 0, sizeof mt_list.rules);
        mt_list.n = 0;
        while (s == MT_S_OK && mt_next(&r)) {
            s = rule_add(&r);
        }
    }
    /* A list with a rule missing could let in or lock out: then all stays. */
    mt_list.wrong |= s != MT_S_OK;
    return s;
}

/* Which of an app's rules changed, by whom. */
static void rules_told(const struct mt_session *s, uint8_t app) {
    for (unsigned i = 0; i < MT_RULES; i++) {
        const struct mt_rule *was = &mt_rules[app][i], *is = &mt_list.rules[i];
        if (memcmp(was, is, sizeof *is) != 0) {
            mt_rule_told(s,
                         app,
                         was->privilege == 0u  ? MT_E_ADDED
                         : is->privilege == 0u ? MT_E_REMOVED
                                               : MT_E_CHANGED);
        }
    }
}
void mt_rule_told(const struct mt_session *s, uint8_t app, uint8_t how) {
    struct mt_event *e     = mt_event_add(MT_E_RULE, 0);
    bool             pairs = s->state != MT_CASE;
    e->app                 = app;
    e->flags               = (how | (pairs ? MT_E_PAIRS : 0u)) & 31u;
    e->value               = (uint32_t)s->peer;
    e->more                = (uint32_t)(s->peer >> 32);
}

bool mt_rules_end(struct mt_exch *e) {
    if (!e->writes) {
        return false;
    }
    uint8_t app  = mt_sessions[e->session].app;
    bool    good = mt_list.exch == e && !mt_list.wrong && app < MT_APPS;
    if (good) {
        rules_told(&mt_sessions[e->session], app);
        memcpy(mt_rules[app], mt_list.rules, sizeof mt_rules[app]);
        mt_touch(0, MT_C_RULES);
        mt_keep_app(app);
    }
    e->writes    = false;
    mt_list.exch = NULL;
    return good;
}
