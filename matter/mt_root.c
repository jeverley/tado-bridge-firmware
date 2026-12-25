/* What an app finds on the bridge itself: the clusters of endpoint 0, and
 * endpoint 1, which lists the rooms. */
#include "mt.h"

#include <string.h>

#define LIST  MT_IS_LIST
#define ADMIN MT_IS_ADMIN
#define N(a)  MT_N(a)
#define field mt_field

static uint8_t app_of(const struct mt_session *s) {
    return s->app < MT_APPS ? mt_apps[s->app].index : 0u;
}

/* Which app is the nth that this reader may see; NULL past the last. */
static const struct mt_app *nth_app(const struct mt_ask *a, unsigned n, bool own_only) {
    for (unsigned i = 0; i < MT_APPS; i++) {
        if (mt_apps[i].index != 0u && (!own_only || i == a->session->app) && n-- == 0u) {
            return &mt_apps[i];
        }
    }
    return NULL;
}

/* --- Descriptor ------------------------------------------------------------- */
static const uint16_t descriptor_a[] = {
    0 | LIST, 1 | LIST, 2 | LIST, 3 | LIST | MT_TELLS(MT_C_PARTS)};
enum mt_status mt_descriptor(const struct mt_ask *a, uint16_t id, int tag, unsigned i) {
    /* The bridge itself; the aggregator; a room, at once something behind a
     * bridge, a thermostat and a sensor of humidity; a device, with sensors of
     * temperature and humidity and a battery; the hot water, a switch. */
    static const uint16_t    types[][2] = {{0x0016, 3},
                                           {0x000E, 2},
                                           {0x0013, 3},
                                           {0x0301, 4},
                                           {0x0307, 2},
                                           {0x0013, 3},
                                           {0x0302, 2},
                                           {0x0307, 2},
                                           {0x0011, 1},
                                           {0x0013, 3},
                                           {0x010A, 3}};
    unsigned                 first      = a->spot < MT_ROOMS_AT     ? a->spot
                                          : a->spot < MT_DEVICES_AT ? 2u
                                          : a->spot < MT_WATER_AT   ? 5u
                                                                    : 9u;
    unsigned                 many = first < 2u ? 1u : first == 2u ? 3u : first == 5u ? 4u : 2u;
    unsigned                 n;
    const struct mt_cluster *c = mt_clusters_at(a->spot, &n);
    if (id == 0u && i < many) {
        const uint16_t *t = types[first + i];
        mt_put_start(a->w, tag, MT_STRUCT);
        mt_put_uint(a->w, 0, t[0]);
        mt_put_uint(a->w, 1, t[1]);
        mt_put_end(a->w);
        return MT_S_OK;
    }
    if (id == 1u && i < n) {
        mt_put_uint(a->w, tag, c[i].id);
        return MT_S_OK;
    }
    if (id == 3u && a->spot < 2u) {
        for (unsigned k = a->spot + 1u; k < MT_SPOTS; k++) {
            if (mt_endpoint_at(k) != MT_ANY_EP && i-- == 0u) {
                mt_put_uint(a->w, tag, mt_endpoint_at(k));
                return MT_S_OK;
            }
        }
    }
    return MT_S_END;
}

/* --- Access control --------------------------------------------------------- */
static const uint16_t access_a[] = {
    0 | LIST | ADMIN | MT_WRITE(MT_ADMIN) | MT_TELLS(MT_C_RULES), 2, 3, 4};
static enum mt_status access_rules(const struct mt_ask *a, uint16_t id, int tag, unsigned i) {
    if (id != 0u) {
        mt_put_uint(a->w, tag, id == 2u ? MT_SUBJECTS : id == 3u ? MT_TARGETS : MT_RULES);
        return MT_S_OK;
    }
    for (unsigned k = 0; k < MT_APPS; k++) {
        for (unsigned n = 0; n < MT_RULES; n++) {
            const struct mt_rule *r   = &mt_rules[k][n];
            bool                  own = k == a->session->app;
            if (r->privilege == 0u || (a->own_only && !own) || i-- != 0u) {
                continue;
            }
            mt_put_start(a->w, tag, MT_STRUCT);
            if (own) { /* another app's rules are its own business */
                mt_put_uint(a->w, 1, r->privilege);
                mt_put_uint(a->w, 2, r->auth);
                mt_put_start(a->w, 3, MT_ARRAY);
                for (unsigned s = 0; s < MT_SUBJECTS; s++) {
                    if (r->subjects[s] != 0u) {
                        mt_put_uint(a->w, MT_ANON, r->subjects[s]);
                    }
                }
                mt_put_end(a->w);
                if (r->targets[0].has == 0u) {
                    mt_put_null(a->w, 4);
                } else {
                    mt_put_start(a->w, 4, MT_ARRAY);
                    for (unsigned t = 0; t < MT_TARGETS && r->targets[t].has != 0u; t++) {
                        mt_put_start(a->w, MT_ANON, MT_STRUCT);
                        if ((r->targets[t].has & 1u) != 0u) {
                            mt_put_uint(a->w, 0, r->targets[t].cluster);
                        } else {
                            mt_put_null(a->w, 0);
                        }
                        if ((r->targets[t].has & 2u) != 0u) {
                            mt_put_uint(a->w, 1, r->targets[t].endpoint);
                        } else {
                            mt_put_null(a->w, 1);
                        }
                        mt_put_null(a->w, 2);
                        mt_put_end(a->w);
                    }
                    mt_put_end(a->w);
                }
            }
            mt_put_uint(a->w, 254, mt_apps[k].index);
            mt_put_end(a->w);
            return MT_S_OK;
        }
    }
    return MT_S_END;
}

/* The hardware address is in it, but cannot be read from it. */
void mt_unique(char text[17], uint16_t endpoint) {
    uint8_t b[6 + 6 + 2] = {'m', 'a', 't', 't', 'e', 'r'}, hash[MT_HASH];
    matter_port_mac(b + 6);
    b[12] = (uint8_t)(endpoint >> 8);
    b[13] = (uint8_t)endpoint;
    mt_sha256(b, endpoint == 0u ? 12u : 14u, hash);
    for (unsigned k = 0; k < 16u; k++) {
        text[k] = "0123456789abcdef"[hash[k / 2u] >> (k % 2u == 0u ? 4 : 0) & 15];
    }
    text[16] = '\0';
}

/* --- Basic information ------------------------------------------------------ */
static const uint16_t basic_a[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 18, 19, 21, 22, 24};
static enum mt_status basic(const struct mt_ask *a, uint16_t id, int tag, unsigned i) {
    (void)i;
    switch (id) {
        case 0:
            mt_put_uint(a->w, tag, 18);
            break;
        case 1:
            mt_put_string(a->w, tag, "Test vendor");
            break;
        case 2:
            mt_put_uint(a->w, tag, MT_VENDOR);
            break;
        case 3:
            mt_put_string(a->w, tag, "Heating bridge");
            break;
        case 4:
            mt_put_uint(a->w, tag, MT_PRODUCT);
            break;
        case 5:
            mt_put_string(a->w, tag, "");
            break;
        case 6:
            mt_put_string(a->w, tag, "XX");
            break;
        case 7:
        case 9:
        case 22:
        case 24:
            mt_put_uint(a->w, tag, 1);
            break;
        case 8:
        case 10:
            mt_put_string(a->w, tag, "1");
            break;
        case 18: {
            char text[17];
            mt_unique(text, 0);
            mt_put_string(a->w, tag, text);
            break;
        }
        case 19:
            mt_put_start(a->w, tag, MT_STRUCT);
            mt_put_uint(a->w, 0, 3);
            mt_put_uint(a->w, 1, 3);
            mt_put_end(a->w);
            break;
        default:
            mt_put_uint(a->w, tag, 0x01040000);
            break;
    }
    return MT_S_OK;
}

/* --- General commissioning -------------------------------------------------- */
static const uint16_t general_a[] = {
    0 | MT_TELLS(MT_C_GENERAL), 1, 2 | MT_TELLS(MT_C_GENERAL), 3, 4};
static const uint8_t  general_c[] = {0, 2, 4}, general_g[] = {1, 3, 5};
static uint8_t        regulatory = 2; /* indoors and outdoors */
static enum mt_status general(const struct mt_ask *a, uint16_t id, int tag, unsigned i) {
    (void)i;
    if (id == 0u) {
        mt_put_uint(a->w, tag, mt_failsafe.breadcrumb);
    } else if (id == 1u) {
        mt_put_start(a->w, tag, MT_STRUCT);
        mt_put_uint(a->w, 0, 60);
        mt_put_uint(a->w, 1, MT_FAILSAFE_MAX);
        mt_put_end(a->w);
    } else if (id == 4u) {
        mt_put_bool(a->w, tag, true);
    } else {
        mt_put_uint(a->w, tag, id == 2u ? regulatory : 2u);
    }
    return MT_S_OK;
}

enum { G_OK, G_RANGE, G_WHO, G_NOT_ARMED, G_BUSY };

static enum mt_status general_do(struct mt_command *c, uint8_t command) {
    const struct mt_session *s      = c->ask.session;
    unsigned                 result = G_OK;
    struct mt_reader         r;
    c->answer = command + 1u;
    if (command == 0u) {
        if (!field(c, 0, &r) || !mt_is_uint(&r, 0xFFFF)) {
            return MT_S_INVALID_COMMAND;
        }
        uint32_t seconds = (uint32_t)r.value;
        if (mt_failsafe.armed && mt_failsafe.owner != s->app) {
            result = G_BUSY;
        } else if (seconds > MT_FAILSAFE_MAX) {
            result = G_RANGE;
        } else if (mt_failsafe.armed || seconds != 0u) {
            /* 0 ends it, in the next pass: the answer comes first. */
            if (!mt_failsafe.armed) {
                mt_failsafe.from = s->app;
                mt_failsafe.last = mt_now + 1000u * MT_FAILSAFE_MAX;
            }
            mt_failsafe.armed = true;
            mt_failsafe.owner = s->app;
            uint32_t left     = mt_due(mt_failsafe.last) ? 0u : mt_failsafe.last - mt_now;
            mt_failsafe.until = mt_now + (1000u * seconds < left ? 1000u * seconds : left);
        }
    } else if (command == 2u) {
        if (!field(c, 0, &r) || !mt_is_uint(&r, 2)) {
            return MT_S_INVALID_COMMAND;
        }
        regulatory = (uint8_t)r.value;
    } else if (!mt_failsafe.armed) {
        result = G_NOT_ARMED;
    } else if (s->state != MT_CASE || mt_failsafe.owner != s->app) {
        result = G_WHO;
    } else {
        /* The pairing is done, and everything of it stays: it is written in one
         * go, so that after a power cut there is a whole app or none. */
        uint8_t app = mt_failsafe.app;
        if (app != MT_NO_APP) {
            if (mt_rx.step == 0u) {
                mt_keep_paired(app);
                return MT_S_AGAIN;
            }
            enum mt_status kept = mt_keep_result(app);
            if (kept != MT_S_OK) {
                if (kept == MT_S_FAILURE) {
                    mt_keep_drop(app); /* the pairing is undone when its time is up */
                }
                return kept;
            }
        }
        for (unsigned i = 0; i < MT_SESSIONS; i++) {
            if (mt_sessions[i].state == MT_PASE) {
                mt_session_free(&mt_sessions[i]);
            }
        }
        mt_wipe(&mt_failsafe, sizeof mt_failsafe);
        mt_failsafe.app = mt_failsafe.owner = mt_failsafe.from = MT_NO_APP;
        matter_window_close();
        matter_port_log("an app has paired, apps", matter_apps_count());
    }
    if (result == G_OK && command != 4u && field(c, command == 0u ? 1 : 2, &r)
        && r.type == MT_UINT) {
        mt_failsafe.breadcrumb = r.value;
    }
    mt_touch(0, MT_C_GENERAL);
    mt_put_uint(c->ask.w, 0, result);
    mt_put_string(c->ask.w, 1, "");
    return MT_S_OK;
}

/* --- The network ------------------------------------------------------------ */
static const uint16_t network_a[] = {
    0 | ADMIN, 1 | LIST | ADMIN, 4, 5 | ADMIN, 6 | ADMIN, 7 | ADMIN};
static enum mt_status network(const struct mt_ask *a, uint16_t id, int tag, unsigned i) {
    if (id == 1u) {
        if (i != 0u) {
            return MT_S_END;
        }
        mt_put_start(a->w, tag, MT_STRUCT);
        mt_put_bytes(a->w, 0, "eth", 3);
        mt_put_bool(a->w, 1, true);
        mt_put_end(a->w);
    } else if (id == 4u) {
        mt_put_bool(a->w, tag, true);
    } else if (id == 0u) {
        mt_put_uint(a->w, tag, 1);
    } else {
        mt_put_null(a->w, tag);
    }
    return MT_S_OK;
}

static const uint16_t diagnostics_a[] = {0 | LIST | MT_TELLS(MT_C_NETWORK), 1, 2, 8};
static const uint8_t  diagnostics_c[] = {0, 1}, diagnostics_g[] = {2};
static enum mt_status diagnostics(const struct mt_ask *a, uint16_t id, int tag, unsigned i) {
    if (id == 0u) {
        if (i != 0u) {
            return MT_S_END;
        }
        uint8_t mac[6], ip[16];
        matter_port_mac(mac);
        mt_put_start(a->w, tag, MT_STRUCT);
        mt_put_string(a->w, 0, "eth");
        mt_put_bool(a->w, 1, true);
        mt_put_null(a->w, 2);
        mt_put_null(a->w, 3);
        mt_put_bytes(a->w, 4, mac, sizeof mac);
        mt_put_start(a->w, 5, MT_ARRAY);
        mt_put_end(a->w);
        mt_put_start(a->w, 6, MT_ARRAY);
        for (unsigned k = 0; matter_port_address(k, ip); k++) {
            mt_put_bytes(a->w, MT_ANON, ip, sizeof ip);
        }
        mt_put_end(a->w);
        mt_put_uint(a->w, 7, 2);
        mt_put_end(a->w);
    } else if (id == 8u) {
        mt_put_bool(a->w, tag, false);
    } else {
        mt_put_uint(a->w, tag, id == 2u ? mt_now / 1000u : 0u);
    }
    return MT_S_OK;
}

static enum mt_status diagnostics_do(struct mt_command *c, uint8_t command) {
    if (command == 0u) {
        return MT_S_CONSTRAINT; /* it starts tests, of which there are none */
    }
    c->answer = 2;
    mt_put_uint(c->ask.w, 0, mt_now);
    mt_put_null(c->ask.w, 1);
    return MT_S_OK;
}

/* --- Letting more apps in ---------------------------------------------------- */
static const uint16_t window_a[] = {
    0 | MT_TELLS(MT_C_WINDOW), 1 | MT_TELLS(MT_C_WINDOW), 2 | MT_TELLS(MT_C_WINDOW)};
static const uint8_t  window_c[] = {0, 2};
static enum mt_status window(const struct mt_ask *a, uint16_t id, int tag, unsigned i) {
    (void)i;
    uint8_t              index = mt_window_index(); /* the owner's own window is not told */
    const struct mt_app *app   = mt_app_by_index(index);
    if (id == 0u) {
        mt_put_uint(a->w, tag, index != 0u ? 1u : 0u);
    } else if (app == NULL) {
        mt_put_null(a->w, tag);
    } else {
        mt_put_uint(a->w, tag, id == 1u ? index : app->vendor);
    }
    return MT_S_OK;
}

enum {
    W_BUSY    = MT_S_OF_CLUSTER | 2,
    W_SECRETS = MT_S_OF_CLUSTER | 3,
    W_SHUT    = MT_S_OF_CLUSTER | 4
};

static enum mt_status window_do(struct mt_command *c, uint8_t command) {
    struct mt_reader seconds, verifier, discriminator, rounds, salt;
    if (!c->timed) {
        return MT_S_NEED_TIMED;
    }
    if (app_of(c->ask.session) == 0u) {
        return MT_S_DENIED; /* a connection that is itself still pairing */
    }
    if (command == 2u) {
        if (!matter_window_is_open()) {
            return (enum mt_status)W_SHUT;
        }
        mt_window_stop(c->ask.session->app);
        return MT_S_OK;
    }
    if (!field(c, 0, &seconds) || !mt_is_uint(&seconds, 900) || seconds.value < 180u
        || !field(c, 1, &verifier) || verifier.type != MT_BYTES || !field(c, 2, &discriminator)
        || !mt_is_uint(&discriminator, 0xFFF) || !field(c, 3, &rounds) || rounds.type != MT_UINT
        || !field(c, 4, &salt) || salt.type != MT_BYTES) {
        return MT_S_INVALID_COMMAND;
    }
    if (verifier.len != MT_PRIV + MT_POINT || rounds.value < 1000u || rounds.value > 100000u
        || salt.len < 16u || salt.len > MT_SALT_MAX) {
        return (enum mt_status)W_SECRETS;
    }
    const struct mt_window w = {.verifier      = verifier.data,
                                .salt          = salt.data,
                                .salt_n        = salt.len,
                                .rounds        = (uint32_t)rounds.value,
                                .seconds       = (uint16_t)seconds.value,
                                .discriminator = (uint16_t)discriminator.value,
                                .index         = app_of(c->ask.session)};
    if (!mt_window_open_for(&w)) {
        return (enum mt_status)W_BUSY;
    }
    matter_port_log("an app lets another one pair, seconds", w.seconds);
    return MT_S_OK;
}

/* --- The apps' certificates --------------------------------------------------- */
static const uint16_t apps_a[] = {0 | LIST | ADMIN | MT_TELLS(MT_C_APPS),
                                  1 | LIST | MT_TELLS(MT_C_APPS),
                                  2,
                                  3 | MT_TELLS(MT_C_APPS),
                                  4 | LIST | MT_TELLS(MT_C_APPS),
                                  5};
static const uint8_t  apps_c[] = {0, 2, 4, 6, 9, 10, 11}, apps_g[] = {1, 3, 5, 8};

/* A certificate from storage, read to where it belongs in the message, or a
 * little behind it, and moved. */
static enum mt_status
stored(struct mt_writer *w, uint8_t app, enum matter_record what, uint8_t **p, size_t *n) {
    size_t gap = 8;
    if (w->max - w->n < gap + (what == MATTER_RECORD_ROOT ? MT_CERT_MAX : MT_CREDS_MAX)) {
        w->full = true;
        return MT_S_OK;
    }
    *p = w->p + w->n + gap;
    switch (mt_store_read(app, what, *p, w->max - w->n - gap, n)) {
        case MATTER_IO_BUSY:
            return MT_S_AGAIN;
        case MATTER_IO_DONE:
            return MT_S_OK;
        default:
            return MT_S_FAILURE;
    }
}

static void put_moved(struct mt_writer *w, int tag, const uint8_t *p, size_t n) {
    uint8_t *to = mt_put_room(w, tag, n);
    if (to != NULL) {
        memmove(to, p, n);
    }
}

static enum mt_status apps(const struct mt_ask *a, uint16_t id, int tag, unsigned i) {
    struct mt_writer *w = a->w;
    if (id == 2u || id == 3u || id == 5u) {
        mt_put_uint(w,
                    tag,
                    id == 2u   ? MT_APPS
                    : id == 3u ? matter_apps_count()
                               : app_of(a->session));
        return MT_S_OK;
    }
    /* The bridge's certificates are shown to the app they are for alone. */
    const struct mt_app *app = nth_app(a, i, id == 0u || (id == 1u && a->own_only));
    if (app == NULL) {
        return MT_S_END;
    }
    uint8_t *p = NULL;
    size_t   n = 0;
    if (id == 1u) {
        mt_put_start(w, tag, MT_STRUCT);
        mt_put_bytes(w, 1, app->root, MT_POINT);
        mt_put_uint(w, 2, app->vendor);
        mt_put_uint(w, 3, app->fabric);
        mt_put_uint(w, 4, app->node);
        mt_put_string(w, 5, app->label);
    } else {
        enum mt_status s = stored(w,
                                  (uint8_t)(app - mt_apps),
                                  id == 0u ? MATTER_RECORD_CREDS : MATTER_RECORD_ROOT,
                                  &p,
                                  &n);
        if (s != MT_S_OK || w->full) {
            return s;
        }
        if (id == 4u) {
            put_moved(w, tag, p, n);
            return MT_S_OK;
        }
        struct mt_creds c;
        if (!mt_creds_open(&c, p, n)) {
            return MT_S_FAILURE;
        }
        mt_wipe(p + 4, MT_PRIV); /* the key does not leave the bridge */
        mt_put_start(w, tag, MT_STRUCT);
        put_moved(w, 1, c.noc, c.noc_n);
        if (c.icac_n == 0u) {
            mt_put_null(w, 2);
        } else {
            put_moved(w, 2, c.icac, c.icac_n);
        }
    }
    mt_put_uint(w, 254, app->index);
    mt_put_end(w);
    return MT_S_OK;
}

/* What a command that takes several passes keeps between them. */
static struct {
    uint8_t step;
    uint8_t pub[MT_POINT], sig[MT_SIG], hash[MT_HASH];
    uint8_t head[MT_CREDS_HEAD];
} work;

/* Signs what is in the answer from `at`, and the connection's own number with
 * it, so that the proof is good for this connection alone. */
static bool attest(const struct mt_command *c, const uint8_t *p, size_t n, uint8_t sig[MT_SIG]) {
    mbedtls_sha256_context h;
    uint8_t                hash[MT_HASH];
    mbedtls_sha256_init(&h);
    (void)mbedtls_sha256_starts(&h, 0);
    (void)mbedtls_sha256_update(&h, p, n);
    (void)mbedtls_sha256_update(&h, c->ask.session->challenge, MT_KEY);
    (void)mbedtls_sha256_finish(&h, hash);
    mbedtls_sha256_free(&h);
    return mt_p256_sign(mt_dac_key, hash, sig);
}

static enum mt_status attestation(struct mt_command *c) {
    struct mt_reader r;
    struct mt_writer in;
    if (!field(c, 0, &r) || !mt_is_bytes(&r, 32, 32)) {
        return MT_S_INVALID_COMMAND;
    }
    if (mt_rx.step == 0u) {
        return MT_S_AGAIN;
    }
    size_t   n = 1u + 4u + mt_cd_n + 3u + 32u + 3u + 1u;
    uint8_t *p = mt_put_room(c->ask.w, 0, n), sig[MT_SIG];
    if (p == NULL) {
        return MT_S_EXHAUSTED;
    }
    mt_writer_init(&in, p, n);
    mt_put_start(&in, MT_ANON, MT_STRUCT);
    mt_put_bytes(&in, 1, mt_cd, mt_cd_n);
    mt_put_bytes(&in, 2, r.data, 32);
    mt_put_uint(&in, 3, 0); /* the time, which it need not know */
    mt_put_end(&in);
    if (in.full || in.n != n || !attest(c, p, n, sig)) {
        return MT_S_FAILURE;
    }
    mt_put_bytes(c->ask.w, 1, sig, MT_SIG);
    c->answer = 1;
    return MT_S_OK;
}

/* A request for a certificate, as X.509 has it: always the same but for the
 * key and the signature. */
#define CSR_BEFORE 47u
#define CSR_INFO   (CSR_BEFORE + MT_POINT + 2u)
static void csr_info(uint8_t out[CSR_INFO], const uint8_t pub[MT_POINT]) {
    static const uint8_t
        before[CSR_BEFORE]        = {0x30, CSR_INFO - 2u, 0x02, 0x01, 0x00, /* version 1 */
                                     0x30, 0x0e,          0x31, 0x0c, 0x30, 0x0a, 0x06,
                                     0x03, 0x55,          0x04, 0x0a,      /* organization */
                                     0x0c, 0x03,          'C',  'S',  'R', /* "CSR" */
                                     0x30, 0x59,          0x30, 0x13, 0x06, 0x07, 0x2a,
                                     0x86, 0x48,          0xce, 0x3d, 0x02, 0x01, /* EC */
                                     0x06, 0x08,          0x2a, 0x86, 0x48, 0xce, 0x3d,
                                     0x03, 0x01,          0x07, /* P-256 */
                                     0x03, 0x42,          0x00};
    static const uint8_t after[2] = {0xA0, 0x00}; /* no attributes */
    memcpy(out, before, CSR_BEFORE);
    memcpy(out + CSR_BEFORE, pub, MT_POINT);
    memcpy(out + CSR_BEFORE + MT_POINT, after, 2);
}

/* The steps of pairing are for the one that began it. An app that is there
 * already could otherwise put its own certificates into another's pairing. */
static bool is_pairing(const struct mt_command *c) {
    return mt_failsafe.armed && mt_failsafe.owner == c->ask.session->app;
}

static enum mt_status request(struct mt_command *c) {
    struct mt_reader r, update;
    if (!field(c, 0, &r) || !mt_is_bytes(&r, 32, 32)) {
        return MT_S_INVALID_COMMAND;
    }
    bool for_update = field(c, 1, &update) && update.type == MT_BOOL && update.value != 0u;
    if (!is_pairing(c)) {
        return MT_S_NEED_FAILSAFE;
    }
    if (for_update || mt_failsafe.added) {
        return MT_S_CONSTRAINT; /* new certificates for an app that has some: not here */
    }
    if (mt_rx.step == 0u) {
        work.step = 0;
        return MT_S_AGAIN;
    }
    uint8_t info[CSR_INFO];
    if (work.step == 0u) {
        mt_failsafe.has_key = false;
        if (!mt_p256_key(mt_failsafe.key, work.pub)) {
            return MT_S_FAILURE;
        }
        work.step = 1;
        return MT_S_AGAIN;
    }
    csr_info(info, work.pub);
    if (work.step == 1u) {
        uint8_t hash[MT_HASH];
        mt_sha256(info, sizeof info, hash);
        if (!mt_p256_sign(mt_failsafe.key, hash, work.sig)) {
            return MT_S_FAILURE;
        }
        work.step = 2;
        return MT_S_AGAIN;
    }
    static const uint8_t algorithm[12] = {
        0x30, 0x0a, 0x06, 0x08, 0x2a, 0x86, 0x48, 0xce, 0x3d, 0x04, 0x03, 0x02};
    uint8_t  der[72], sig[MT_SIG];
    size_t   der_n = mt_sig_der(work.sig, der), body = CSR_INFO + sizeof algorithm + 3u + der_n;
    size_t   csr_n = 3u + body, n = 1u + 3u + csr_n + 3u + 32u + 1u;
    uint8_t *p = mt_put_room(c->ask.w, 0, n);
    if (p == NULL) {
        return MT_S_EXHAUSTED;
    }
    struct mt_writer in;
    mt_writer_init(&in, p, n);
    mt_put_start(&in, MT_ANON, MT_STRUCT);
    uint8_t *q = mt_put_room(&in, 1, csr_n);
    if (q == NULL) {
        return MT_S_FAILURE;
    }
    const uint8_t head[3] = {0x30, 0x81, (uint8_t)body}, bits[3] = {0x03, (uint8_t)(der_n + 1u), 0};
    memcpy(q, head, 3);
    memcpy(q + 3, info, sizeof info);
    memcpy(q + 3 + CSR_INFO, algorithm, sizeof algorithm);
    memcpy(q + 3 + CSR_INFO + sizeof algorithm, bits, 3);
    memcpy(q + 6 + CSR_INFO + sizeof algorithm, der, der_n);
    mt_put_bytes(&in, 2, r.data, 32);
    mt_put_end(&in);
    if (in.full || in.n != n || !attest(c, p, n, sig)) {
        return MT_S_FAILURE;
    }
    mt_put_bytes(c->ask.w, 1, sig, MT_SIG);
    mt_failsafe.has_key = true;
    c->answer           = 5;
    return MT_S_OK;
}

static enum mt_status root_add(struct mt_command *c) {
    struct mt_reader r;
    struct mt_cert   cert;
    if (!field(c, 0, &r) || !mt_is_bytes(&r, 1, MT_CERT_MAX)) {
        return MT_S_INVALID_COMMAND;
    }
    if (!is_pairing(c)) {
        return MT_S_NEED_FAILSAFE;
    }
    if (mt_failsafe.has_root || mt_failsafe.added) {
        return MT_S_CONSTRAINT;
    }
    if (mt_rx.step == 0u) {
        /* The owner let this one in, or an app did. */
        bool own = c->ask.session->state == MT_PASE && mt_window_index() == 0u;
        if (!mt_keep_has_turn(c->ask.session->app) || (!own && !mt_keep_pairing_has_turn())) {
            return MT_S_BUSY;
        }
        work.step = 0;
        return MT_S_AGAIN;
    }
    if (work.step == 0u) {
        if (!mt_cert_read(&cert, r.data, r.len, MT_CERT_ROOT) || !mt_cert_is_by(&cert, &cert)
            || !mt_p256_verify(cert.pub, cert.hash, cert.sig)) {
            return MT_S_INVALID_COMMAND;
        }
        uint8_t app = 0;
        while (app < MT_APPS && (mt_apps[app].index != 0u || !mt_keep_is_forgotten(app))) {
            app++;
        }
        if (app == MT_APPS) {
            return MT_S_EXHAUSTED;
        }
        mt_failsafe.app = app;
        memcpy(mt_failsafe.root, cert.pub, MT_POINT);
        work.step = 1;
        return MT_S_AGAIN;
    }
    const struct matter_part part = {r.data, r.len};
    switch (mt_store_write(mt_failsafe.app, MATTER_RECORD_ROOT, &part, 1)) {
        case MATTER_IO_BUSY:
            return MT_S_AGAIN;
        case MATTER_IO_DONE:
            mt_failsafe.has_root = true;
            return MT_S_OK;
        default:
            return MT_S_FAILURE;
    }
}

enum { C_OK, C_KEY, C_NODE, C_CERT, C_NO_CSR, C_FULL, C_ADMIN, C_CONFLICT = 9, C_LABEL, C_INDEX };

static enum mt_status app_add(struct mt_command *c, unsigned *result) {
    struct mt_reader noc, icac, ipk, admin, vendor;
    struct mt_cert   n, i;
    bool             has_icac = field(c, 1, &icac) && icac.type == MT_BYTES && icac.len != 0u;
    if (!field(c, 0, &noc) || !mt_is_bytes(&noc, 1, MT_CERT_MAX) || !field(c, 2, &ipk)
        || !mt_is_bytes(&ipk, MT_KEY, MT_KEY) || !field(c, 3, &admin) || admin.type != MT_UINT
        || !field(c, 4, &vendor) || !mt_is_uint(&vendor, 0xFFFF)
        || (has_icac && icac.len > MT_CERT_MAX)) {
        return MT_S_INVALID_COMMAND;
    }
    if (!is_pairing(c)) {
        return MT_S_NEED_FAILSAFE;
    }
    if (mt_failsafe.added) {
        return MT_S_CONSTRAINT;
    }
    if (!mt_failsafe.has_key) {
        *result = C_NO_CSR;
        return MT_S_OK;
    }
    if (!mt_failsafe.has_root) {
        *result = C_CERT;
        return MT_S_OK;
    }
    struct mt_app *a = &mt_apps[mt_failsafe.app]; /* it has a place since it gave a root */
    if (mt_rx.step == 0u) {
        work.step = 0;
        return MT_S_AGAIN;
    }
    if (work.step <= 1u) {
        /* The chain up to the root, and that it is for the key just made. */
        bool ok = mt_cert_read(&n, noc.data, noc.len, MT_CERT_NODE)
                  && (!has_icac
                      || (mt_cert_read(&i, icac.data, icac.len, MT_CERT_ICAC)
                          && (i.fabric == 0u || i.fabric == n.fabric) && mt_cert_is_by(&n, &i)));
        if (ok && work.step == 0u) {
            ok = !has_icac || mt_p256_verify(mt_failsafe.root, i.hash, i.sig);
        } else if (ok) {
            ok = mt_p256_verify(has_icac ? i.pub : mt_failsafe.root, n.hash, n.sig);
            if (ok && memcmp(n.pub, work.pub, MT_POINT) != 0) {
                *result = C_KEY;
                return MT_S_OK;
            }
        }
        if (!ok) {
            *result = C_CERT;
            return MT_S_OK;
        }
        if (work.step == 1u) {
            /* A node, or a group of nodes with a version. */
            if (admin.value == 0u
                || (admin.value >= 0xFFFFFFF000000000u
                    && (admin.value >> 32 != 0xFFFFFFFDu || (admin.value & 0xFFFFu) == 0u))) {
                *result = C_ADMIN;
                return MT_S_OK;
            }
            for (unsigned k = 0; k < MT_APPS; k++) {
                if (mt_apps[k].index != 0u && mt_apps[k].fabric == n.fabric
                    && memcmp(mt_apps[k].root, mt_failsafe.root, MT_POINT) == 0) {
                    *result = C_CONFLICT;
                    return MT_S_OK;
                }
            }
            a->fabric = n.fabric;
            a->node   = n.node;
        }
        work.step++;
        return MT_S_AGAIN;
    }
    work.head[0] = (uint8_t)noc.len;
    work.head[1] = (uint8_t)(noc.len >> 8);
    work.head[2] = has_icac ? (uint8_t)icac.len : 0u;
    work.head[3] = has_icac ? (uint8_t)(icac.len >> 8) : 0u;
    memcpy(work.head + 4, mt_failsafe.key, MT_PRIV);
    const struct matter_part parts[3] = {
        {work.head, sizeof work.head}, {noc.data, noc.len}, {icac.data, icac.len}};
    enum matter_io io =
        mt_store_write(mt_failsafe.app, MATTER_RECORD_CREDS, parts, has_icac ? 3 : 2);
    if (io == MATTER_IO_BUSY) {
        return MT_S_AGAIN;
    }
    mt_wipe(work.head, sizeof work.head);
    mt_wipe(mt_failsafe.key, sizeof mt_failsafe.key);
    if (io != MATTER_IO_DONE) {
        return MT_S_FAILURE;
    }
    memcpy(a->root, mt_failsafe.root, MT_POINT);
    memcpy(a->ipk, ipk.data, MT_KEY);
    mt_app_derive(a);
    a->vendor = (uint16_t)vendor.value;
    do {
        mt_last_index = (uint8_t)(mt_last_index % 254u + 1u);
    } while (mt_app_by_index(mt_last_index) != NULL);
    mt_keep_table();
    a->index             = mt_last_index;
    struct mt_rule *rule = mt_rules[mt_failsafe.app];
    rule[0].privilege    = MT_ADMIN;
    rule[0].auth         = MT_AUTH_CASE;
    rule[0].subjects[0]  = admin.value;
    mt_failsafe.added    = true;
    mt_keep_new(mt_failsafe.app);
    mt_failsafe.owner = mt_failsafe.app;
    /* From here on the connection that pairs acts for this app. */
    mt_sessions[mt_rx.exch->session].app = mt_failsafe.app;
    mt_touch(0, MT_C_RULES);
    mt_touch(0, MT_C_APPS);
    mt_mdns_announce();
    *result = C_OK;
    return MT_S_OK;
}

static enum mt_status apps_do(struct mt_command *c, uint8_t command) {
    struct mt_reader r;
    unsigned         result = C_OK;
    uint8_t          index  = app_of(c->ask.session);
    switch (command) {
        case 0:
            return attestation(c);
        case 2:
            if (!field(c, 0, &r) || !mt_is_uint(&r, 2) || r.value == 0u) {
                return MT_S_INVALID_COMMAND;
            }
            mt_put_bytes(
                c->ask.w, 0, r.value == 1u ? mt_dac : mt_pai, r.value == 1u ? mt_dac_n : mt_pai_n);
            c->answer = 3;
            return MT_S_OK;
        case 4:
            return request(c);
        case 6: {
            enum mt_status s = app_add(c, &result);
            if (s != MT_S_OK) {
                return s;
            }
            index = app_of(c->ask.session);
            break;
        }
        case 9: {
            struct mt_app *a = mt_app_by_index(index);
            if (!field(c, 0, &r) || r.type != MT_STRING || r.len >= sizeof a->label) {
                return MT_S_CONSTRAINT;
            }
            if (a == NULL) {
                return MT_S_DENIED;
            }
            for (unsigned i = 0; i < MT_APPS; i++) {
                if (r.len != 0u && &mt_apps[i] != a && strlen(mt_apps[i].label) == r.len
                    && memcmp(mt_apps[i].label, r.data, r.len) == 0) {
                    result = C_LABEL;
                }
            }
            if (result == C_OK) {
                uint8_t app = (uint8_t)(a - mt_apps);
                if (mt_rx.step == 0u) {
                    if (!mt_keep_has_turn(app)) {
                        return MT_S_BUSY;
                    }
                    memset(a->label, 0, sizeof a->label);
                    memcpy(a->label, r.data, r.len);
                    mt_touch(0, MT_C_APPS);
                    mt_keep_app(app);
                    return MT_S_AGAIN;
                }
                enum mt_status kept = mt_keep_result(app);
                if (kept != MT_S_OK) {
                    return kept;
                }
            }
            break;
        }
        case 10: {
            if (!field(c, 0, &r) || !mt_is_uint(&r, 254) || r.value == 0u) {
                return MT_S_CONSTRAINT;
            }
            index                  = (uint8_t)r.value;
            const struct mt_app *a = mt_app_by_index(index);
            if (a == NULL) {
                result = C_INDEX;
            } else {
                /* Without this record it is no app after a restart either. The
                 * rest goes once it has its answer. */
                uint8_t app = (uint8_t)(a - mt_apps);
                switch (mt_store_write(app, MATTER_RECORD_APP, NULL, 0)) {
                    case MATTER_IO_BUSY:
                        return MT_S_AGAIN;
                    case MATTER_IO_FAILED:
                        return MT_S_FAILURE;
                    default:
                        mt_app_remove_soon(app);
                }
            }
            break;
        }
        default:
            return root_add(c);
    }
    mt_put_uint(c->ask.w, 0, result);
    if (result == C_OK) {
        mt_put_uint(c->ask.w, 1, index);
    }
    c->answer = 8;
    return MT_S_OK;
}

/* --- Group keys: the one that every app has, for connecting ------------------ */
static const uint16_t keys_a[] = {0 | LIST, 1 | LIST, 2, 3};
static const uint8_t  keys_c[] = {0, 1, 3, 4}, keys_g[] = {2, 5};
static enum mt_status group_keys(const struct mt_ask *a, uint16_t id, int tag, unsigned i) {
    (void)i;
    if (id < 2u) {
        return MT_S_END;
    }
    mt_put_uint(a->w, tag, id == 2u ? 0u : 1u);
    return MT_S_OK;
}

static enum mt_status keys_do(struct mt_command *c, uint8_t command) {
    struct mt_reader r;
    if (command == 1u) {
        if (!field(c, 0, &r) || !mt_is_uint(&r, 0xFFFF)) {
            return MT_S_INVALID_COMMAND;
        }
        if (r.value != 0u || app_of(c->ask.session) == 0u) {
            return MT_S_FAILURE;
        }
        mt_put_start(c->ask.w, 0, MT_STRUCT);
        mt_put_uint(c->ask.w, 0, 0);
        mt_put_uint(c->ask.w, 1, 0);
        for (int i = 2; i < 8; i++) { /* the keys themselves are never told */
            if (i == 3) {
                mt_put_uint(c->ask.w, i, 0);
            } else {
                mt_put_null(c->ask.w, i);
            }
        }
        mt_put_end(c->ask.w);
        c->answer = 2;
        return MT_S_OK;
    }
    if (command == 4u) {
        mt_put_start(c->ask.w, 0, MT_ARRAY);
        mt_put_uint(c->ask.w, MT_ANON, 0);
        mt_put_end(c->ask.w);
        c->answer = 5;
        return MT_S_OK;
    }
    return MT_S_EXHAUSTED;
}

/* Every command of the bridge itself is for administrators. */
#define CLUSTER(id, rev, feat, a, cmd, gen, rd, inv) \
    {id, feat, rev, MT_ADMIN, a, cmd, gen, N(a), sizeof(cmd), sizeof(gen), rd, inv, NULL}

const struct mt_cluster mt_root[] = {
    MT_ONLY_READ(0x001D, 2, 0, descriptor_a, mt_descriptor),
    {0x001F, 0, 1, 0, access_a, NULL, NULL, N(access_a), 0, 0, access_rules, NULL, mt_rules_write},
    MT_ONLY_READ(0x0028, 4, 0, basic_a, basic),
    CLUSTER(0x0030, 1, 0, general_a, general_c, general_g, general, general_do),
    MT_ONLY_READ(0x0031, 2, 4, network_a, network),
    CLUSTER(0x0033, 2, 0, diagnostics_a, diagnostics_c, diagnostics_g, diagnostics, diagnostics_do),
    {0x003C,
     0,
     1,
     MT_ADMIN,
     window_a,
     window_c,
     NULL,
     N(window_a),
     sizeof window_c,
     0,
     window,
     window_do,
     NULL},
    CLUSTER(0x003E, 1, 0, apps_a, apps_c, apps_g, apps, apps_do),
    CLUSTER(0x003F, 2, 0, keys_a, keys_c, keys_g, group_keys, keys_do),
};
const struct mt_cluster mt_aggregator[] = {
    MT_ONLY_READ(0x001D, 2, 0, descriptor_a, mt_descriptor),
};
const uint8_t mt_root_n = N(mt_root), mt_aggregator_n = N(mt_aggregator);
