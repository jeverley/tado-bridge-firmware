/* The apps that have paired ("fabrics" in the standard), who may do what, and
 * undoing a pairing that is not finished. */
#include "mt.h"

#include <string.h>

struct mt_app      mt_apps[MT_APPS];
struct mt_rule     mt_rules[MT_APPS][MT_RULES];
struct mt_failsafe mt_failsafe;

unsigned matter_apps_count(void) {
    unsigned n = 0;
    for (unsigned i = 0; i < MT_APPS; i++) {
        n += mt_apps[i].index != 0u;
    }
    return n;
}

struct mt_app *mt_app_by_index(uint8_t index) {
    for (unsigned i = 0; i < MT_APPS; i++) {
        if (index != 0u && mt_apps[i].index == index) {
            return &mt_apps[i];
        }
    }
    return NULL;
}

uint8_t mt_app_find(const uint8_t destination[MT_HASH], const uint8_t random[32]) {
    uint8_t in[32 + MT_POINT + 16], hash[MT_HASH];
    for (uint8_t i = 0; i < MT_APPS; i++) {
        const struct mt_app *a = &mt_apps[i];
        if (a->index == 0u) {
            continue;
        }
        memcpy(in, random, 32);
        memcpy(in + 32, a->root, MT_POINT);
        for (unsigned k = 0; k < 8u; k++) {
            in[32 + MT_POINT + k]      = (uint8_t)(a->fabric >> (8u * k));
            in[32 + MT_POINT + 8u + k] = (uint8_t)(a->node >> (8u * k));
        }
        mt_hmac(a->ipk_used, MT_KEY, in, sizeof in, hash);
        if (mt_equal(hash, destination, MT_HASH)) {
            return i;
        }
    }
    return MT_NO_APP;
}

/* A subject is a node, or a group of nodes (0xFFFFFFFD, number, version): of
 * those the version counts too, and a later one will do. */
static bool subject_is(uint64_t subject, const struct mt_session *s) {
    if (subject == s->peer) {
        return true;
    }
    if (subject >> 32 != 0xFFFFFFFDu) {
        return false;
    }
    uint32_t want = (uint32_t)subject;
    for (unsigned i = 0; i < 3u; i++) {
        if (s->cats[i] != 0u && s->cats[i] >> 16 == want >> 16
            && (s->cats[i] & 0xFFFFu) >= (want & 0xFFFFu)) {
            return true;
        }
    }
    return false;
}

static bool target_is(const struct mt_rule *r, uint16_t endpoint, uint32_t cluster) {
    bool any = false;
    for (unsigned i = 0; i < MT_TARGETS; i++) {
        uint8_t has = r->targets[i].has;
        any |= has != 0u;
        if (has != 0u && ((has & 1u) == 0u || r->targets[i].cluster == cluster)
            && ((has & 2u) == 0u || r->targets[i].endpoint == endpoint)) {
            return true;
        }
    }
    return !any; /* no targets: all of them */
}

bool mt_may(const struct mt_session *s, uint16_t endpoint, uint32_t cluster, uint8_t privilege) {
    if (s->state == MT_PASE) {
        return true; /* whoever knows the setup code sets the bridge up */
    }
    if (s->state != MT_CASE || s->app >= MT_APPS) {
        return false;
    }
    for (unsigned i = 0; i < MT_RULES; i++) {
        const struct mt_rule *r = &mt_rules[s->app][i];
        if (r->privilege == 0u || r->auth != MT_AUTH_CASE
            || (r->privilege == MT_PROXY_VIEW ? privilege != MT_VIEW : r->privilege < privilege)
            || !target_is(r, endpoint, cluster)) {
            continue;
        }
        bool any = false;
        for (unsigned k = 0; k < MT_SUBJECTS; k++) {
            any |= r->subjects[k] != 0u;
            if (r->subjects[k] != 0u && subject_is(r->subjects[k], s)) {
                return true;
            }
        }
        if (!any) {
            return true;
        }
    }
    return false;
}

bool mt_creds_open(struct mt_creds *c, const uint8_t *p, size_t n) {
    if (n < MT_CREDS_HEAD) {
        return false;
    }
    c->noc_n  = (size_t)(p[0] | p[1] << 8);
    c->icac_n = (size_t)(p[2] | p[3] << 8);
    c->key    = p + 4;
    c->noc    = p + MT_CREDS_HEAD;
    c->icac   = c->noc + c->noc_n;
    return c->noc_n != 0u && c->noc_n <= MT_CERT_MAX && c->icac_n <= MT_CERT_MAX
           && n == MT_CREDS_HEAD + c->noc_n + c->icac_n;
}

/* What goes from storage may take several calls. Tried again until it is
 * gone, as a certificate that stays would be of no app. */
static uint8_t forget[MT_APPS];
/* An app that removed itself gets its answer first. */
static uint8_t  leaving = MT_NO_APP;
static uint32_t leaving_at;

void mt_app_remove_soon(uint8_t app) {
    leaving    = app;
    leaving_at = mt_now + 2000u;
}

void mt_app_remove(uint8_t app) {
    struct mt_app *a = &mt_apps[app];
    if (a->index != 0u) {
        mt_mdns_goodbye(a->node, a->compressed);
    }
    mt_sessions_close(app, NULL);
    mt_wipe(a, sizeof *a);
    memset(mt_rules[app], 0, sizeof mt_rules[app]);
    forget[app] = (1u << MATTER_RECORDS) - 1u;
    mt_touch(0, MT_C_RULES);
    mt_touch(0, MT_C_APPS);
}

bool mt_app_poll(void) {
    if (leaving != MT_NO_APP && mt_due(leaving_at)) {
        mt_app_remove(leaving);
        leaving = MT_NO_APP;
        return true;
    }
    for (unsigned a = 0; a < MT_APPS; a++) {
        for (unsigned r = 0; r < MATTER_RECORDS; r++) {
            if ((forget[a] >> r & 1u) != 0u) {
                if (matter_port_write(a, (enum matter_record)r, NULL, 0u) != MATTER_IO_BUSY) {
                    forget[a] &= (uint8_t)~(1u << r);
                }
                return true;
            }
        }
    }
    return false;
}

bool mt_app_is_forgotten(uint8_t app) {
    return forget[app] == 0u;
}

void mt_failsafe_undo(void) {
    if (mt_failsafe.app != MT_NO_APP) {
        mt_app_remove(mt_failsafe.app);
    }
    mt_wipe(&mt_failsafe, sizeof mt_failsafe);
    mt_touch(0, MT_C_GENERAL);
    mt_failsafe.app = mt_failsafe.owner = MT_NO_APP;
    /* A connection made with the setup code ends with the pairing. */
    for (unsigned i = 0; i < MT_SESSIONS; i++) {
        if (mt_sessions[i].state == MT_PASE) {
            mt_session_free(&mt_sessions[i]);
        }
    }
}
