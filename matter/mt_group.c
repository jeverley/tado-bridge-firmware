/* Group messages: one message to many rooms, which nobody answers. An app first gives the bridge
 * a key, says which group uses it, and puts rooms and the hot water in the group. Here are those
 * tables, their clusters, and opening such a message. What it asks for is done by mt_im.c. */
#include "mt_home.h"

#include <string.h>

struct mt_group  mt_groups[MT_GROUP_ROWS];
struct mt_keyset mt_keysets[MT_KEYSET_ROWS];

_Static_assert(MT_ROOMS < 32u, "a bit for each room and one for the hot water");
static uint32_t bit_of(unsigned spot) {
    return spot == MT_WATER_AT                           ? 1u << MT_ROOMS
           : spot >= MT_ROOMS_AT && spot < MT_DEVICES_AT ? 1u << (spot - MT_ROOMS_AT)
                                                         : 0u;
}

/* --- The tables ------------------------------------------------------------------- */
/* The rows are for all apps, as few use groups. One app has at most as many as the standard
 * asks for, so that two can use groups in full. `mt_groups` and `mt_keysets` are walked by the
 * place of a row. */
static struct mt_group *group_find(uint8_t app, uint16_t id) {
    for (unsigned i = 0; i < MT_GROUP_ROWS; i++) {
        if (mt_groups[i].id == id && mt_groups[i].app == app && id != 0u) {
            return &mt_groups[i];
        }
    }
    return NULL;
}
static struct mt_group *group_new(uint8_t app) {
    struct mt_group *g = NULL;
    unsigned         n = 0;
    for (unsigned i = 0; i < MT_GROUP_ROWS; i++) {
        n += mt_groups[i].id != 0u && mt_groups[i].app == app;
        g = g == NULL && mt_groups[i].id == 0u ? &mt_groups[i] : g;
    }
    return n < MT_GROUPS ? g : NULL;
}

static struct mt_keyset *set_find(uint8_t app, uint16_t id) {
    for (unsigned i = 0; i < MT_KEYSET_ROWS; i++) {
        if (mt_keysets[i].id == id && mt_keysets[i].app == app && id != 0u) {
            return &mt_keysets[i];
        }
    }
    return NULL;
}
static struct mt_keyset *set_new(uint8_t app) {
    struct mt_keyset *k = NULL;
    unsigned          n = 0;
    for (unsigned i = 0; i < MT_KEYSET_ROWS; i++) {
        n += mt_keysets[i].id != 0u && mt_keysets[i].app == app;
        k = k == NULL && mt_keysets[i].id == 0u ? &mt_keysets[i] : k;
    }
    return n < MT_KEYSETS ? k : NULL;
}

/* A group with neither a key nor a room leaves its place to another. */
static void changed(uint8_t app) {
    for (unsigned i = 0; i < MT_GROUP_ROWS; i++) {
        if (mt_groups[i].set == 0u && mt_groups[i].members == 0u) {
            memset(&mt_groups[i], 0, sizeof mt_groups[i]);
        }
    }
    mt_touch(0, MT_C_GROUPS);
    mt_keep_app(app);
    matter_port_groups_changed();
}

void mt_group_spot_free(unsigned spot) {
    for (unsigned i = 0; i < MT_GROUP_ROWS; i++) {
        struct mt_group *g = &mt_groups[i];
        if ((g->members & bit_of(spot)) != 0u) {
            uint8_t app = g->app;
            g->members &= ~bit_of(spot);
            changed(app);
        }
    }
}

/* The address of a group, where its messages go to: of the app's network and the group. */
bool matter_group_address(unsigned i, uint8_t ip[16]) {
    for (unsigned k = 0; k < MT_GROUP_ROWS; k++) {
        const struct mt_group *g = &mt_groups[k];
        if (g->members == 0u || set_find(g->app, g->set) == NULL || i-- != 0u) {
            continue;
        }
        static const uint8_t first[5] = {0xFF, 0x35, 0x00, 0x40, 0xFD};
        memcpy(ip, first, sizeof first);
        for (unsigned b = 0; b < 8u; b++) {
            ip[5u + b] = (uint8_t)(mt_apps[g->app].fabric >> (56u - 8u * b));
        }
        ip[13] = 0;
        ip[14] = (uint8_t)(g->id >> 8);
        ip[15] = (uint8_t)g->id;
        return true;
    }
    return false;
}

/* --- Who sent what already -------------------------------------------------------- */
/* Nobody answers, so there is no agreeing on a first number: the first message of a sender is
 * believed, and after that each number once, as the standard's "trust first" has it. A sender
 * numbers its messages to all groups in one row, whatever the key. */
#define SENDERS 4u /* of one app; there are rows for two that use it in full */
static struct sender {
    uint64_t node; /* 0: free */
    uint32_t max, seen;
} senders[2u * SENDERS];
static uint8_t sender_app[2u * SENDERS];
static uint8_t full; /* the log has it: a bit for each app */

/* With all of them in use a new one is not heard. To forget another one for it would let
 * anybody send that one's old messages again. `note`: it counts as heard from now on. */
static bool is_new(uint8_t app, uint64_t node, uint32_t ctr, bool note) {
    unsigned at = 2u * SENDERS, n = 0;
    for (unsigned i = 0; i < 2u * SENDERS; i++) {
        struct sender *s = &senders[i];
        if (s->node == 0u) {
            at = i;
        } else if (sender_app[i] == app) {
            n++;
            if (s->node == node) {
                struct sender is = *s;
                bool          ok = mt_counter_is_new(&is.max, &is.seen, ctr);
                *s               = note ? is : *s;
                return ok;
            }
        }
    }
    if (n >= SENDERS || at == 2u * SENDERS) {
        if ((full & 1u << app) == 0u) {
            full |= (uint8_t)(1u << app);
            matter_port_log("too many senders to groups, app", mt_apps[app].index);
        }
        return false;
    }
    if (note) {
        /* All before it count as seen: they could be old ones, sent again by someone else. */
        senders[at]    = (struct sender){.node = node, .max = ctr, .seen = UINT32_MAX};
        sender_app[at] = app;
    }
    return true;
}

void mt_groups_forget(uint8_t app) {
    for (unsigned i = 0; i < MT_GROUP_ROWS; i++) {
        if (mt_groups[i].app == app) {
            memset(&mt_groups[i], 0, sizeof mt_groups[i]);
        }
    }
    for (unsigned i = 0; i < MT_KEYSET_ROWS; i++) {
        if (mt_keysets[i].app == app) {
            mt_wipe(&mt_keysets[i], sizeof mt_keysets[i]);
        }
    }
    for (unsigned i = 0; i < 2u * SENDERS; i++) {
        if (sender_app[i] == app) {
            memset(&senders[i], 0, sizeof senders[i]);
        }
    }
    full = 0;
    mt_touch(0, MT_C_GROUPS);
    matter_port_groups_changed();
}

/* --- Opening a message ------------------------------------------------------------ */
#define F_PRIVATE 0x80u /* the counter, the sender and the group are hidden */
#define HIDDEN    14u

/* A look only: it costs little, so that others' messages do not cost more. */
static bool is_ours(const uint8_t *p, size_t n) {
    if (n < MT_GROUP_HEAD + 6u + MT_TAG || n > MT_GROUP_MAX || p[0] != MT_GROUP_FLAGS
        || (p[3] & ~F_PRIVATE) != 1u) {
        return false;
    }
    for (unsigned i = 0; i < MT_KEYSET_ROWS; i++) {
        const struct mt_keyset *k = &mt_keysets[i];
        for (unsigned e = 0; k->id != 0u && e < k->n; e++) {
            if (k->hash[e] == (p[1] | p[2] << 8)) {
                return true;
            }
        }
    }
    return false;
}

static uint64_t get(const uint8_t *p, unsigned n) {
    uint64_t v = 0;
    while (n-- > 0u) {
        v = v << 8 | p[n];
    }
    return v;
}

/* Hiding is done as encrypting is, without the proof. So it is undone the same way. */
static bool uncover(const uint8_t key[MT_KEY], uint8_t *m, size_t n) {
    uint8_t part[HIDDEN + MT_TAG], cover[MT_KEY], no[13] = {m[2], m[1]};
    memcpy(no + 2, m + n - 11u, 11);
    memcpy(part, m + 4, HIDDEN);
    mt_hkdf(key, MT_KEY, NULL, 0, "PrivacyKey", cover, MT_KEY);
    bool ok = mt_seal(cover, no, NULL, 0, part, HIDDEN);
    memcpy(m + 4, part, HIDDEN);
    return ok;
}

/* With this key: true if it is a message for a group of the app's that has this key. */
static bool open_with(const struct mt_keyset *k, unsigned e, uint8_t *m, size_t n) {
    if ((m[3] & F_PRIVATE) != 0u && !uncover(k->key[e], m, n)) {
        return false;
    }
    const struct mt_group *g = group_find(k->app, (uint16_t)get(m + 16, 2));
    if (g == NULL || g->set != k->id || g->members == 0u) {
        return false;
    }
    uint8_t no[13];
    no[0] = m[3];
    memcpy(no + 1, m + 4, 12); /* the counter and the sender */
    return mt_unseal(
        k->key[e], no, m, MT_GROUP_HEAD, m + MT_GROUP_HEAD, n - MT_GROUP_HEAD - MT_TAG);
}

/* Opens it into `m`, and gives its app. The number that says which key it is has two bytes only,
 * so that two keys, of two apps too, can have the same: each is tried on a copy. */
static uint8_t open_into(uint8_t m[MT_GROUP_MAX], const uint8_t *p, size_t n, bool note) {
    if (!is_ours(p, n)) {
        return MT_NO_APP;
    }
    for (unsigned i = 0; i < MT_KEYSET_ROWS * MT_EPOCHS; i++) {
        const struct mt_keyset *k = &mt_keysets[i / MT_EPOCHS];
        unsigned                e = i % MT_EPOCHS;
        if (k->id == 0u || e >= k->n || k->hash[e] != (p[1] | p[2] << 8)
            || mt_app_is_leaving(k->app)) {
            continue;
        }
        memcpy(m, p, n);
        if (open_with(k, e, m, n)) {
            uint64_t node = get(m + 8, 8);
            bool     ok   = node != 0u && is_new(k->app, node, (uint32_t)get(m + 4, 4), note);
            return ok ? k->app : MT_NO_APP;
        }
    }
    return MT_NO_APP;
}

/* On their own, so that pairing does not carry their stack. */
__attribute__((noinline)) bool mt_group_would_open(const uint8_t *p, size_t n) {
    uint8_t m[MT_GROUP_MAX];
    return open_into(m, p, n, false) != MT_NO_APP;
}

__attribute__((noinline)) bool mt_group_open(uint8_t *p, size_t n) {
    uint8_t m[MT_GROUP_MAX], app = open_into(m, p, n, true);
    if (app == MT_NO_APP) {
        return false;
    }
    memcpy(p, m, n);
    struct mt_session *s = &mt_sessions[MT_GROUP_SESSION];
    memset(s, 0, sizeof *s);
    s->state = MT_GROUP;
    s->app   = app;
    s->peer  = get(m + 16, 2);
    return true;
}

bool mt_group_has(unsigned spot) {
    const struct mt_session *s = &mt_sessions[MT_GROUP_SESSION];
    const struct mt_group   *g = group_find(s->app, (uint16_t)s->peer);
    return g != NULL && (g->members & bit_of(spot)) != 0u;
}

/* What a group can be told, by a command or by writing: to set thermostats and to switch. A
 * schedule is written step by step by one app, and each step needs an answer. */
bool mt_group_may(uint32_t cluster, uint32_t id) {
    return cluster == 0x0006u || (cluster == 0x0201u && id != MT_ATOMIC && id != MT_SCHEDULES);
}

/* --- Group Key Management, of the bridge itself ------------------------------------ */
const uint16_t mt_keys_a[4] = {0 | MT_IS_LIST | MT_WRITE(MT_MANAGE) | MT_TELLS(MT_C_GROUPS),
                               1 | MT_IS_LIST | MT_TELLS(MT_C_GROUPS),
                               2,
                               3};
const uint8_t  mt_keys_c[4] = {0, 1, 3, 4}, mt_keys_g[2] = {2, 5};

enum mt_status mt_keys(const struct mt_ask *a, uint16_t id, int tag, unsigned i) {
    if (id >= 2u) { /* the key for connecting counts as one */
        mt_put_uint(a->w, tag, id == 2u ? MT_GROUPS : MT_KEYSETS + 1u);
        return MT_S_OK;
    }
    for (unsigned k = 0; k < MT_GROUP_ROWS; k++) {
        const struct mt_group *g = &mt_groups[k];
        if (g->id == 0u || (id == 0u ? g->set == 0u : g->members == 0u)
            || (a->own_only && g->app != a->session->app) || i-- != 0u) {
            continue;
        }
        mt_put_start(a->w, tag, MT_STRUCT);
        mt_put_uint(a->w, 1, g->id);
        if (id == 0u) {
            mt_put_uint(a->w, 2, g->set);
        } else {
            mt_put_start(a->w, 2, MT_ARRAY);
            for (unsigned spot = MT_ROOMS_AT; spot < MT_SPOTS; spot++) {
                if ((g->members & bit_of(spot)) != 0u && mt_endpoint_at(spot) != MT_ANY_EP) {
                    mt_put_uint(a->w, MT_ANON, mt_endpoint_at(spot));
                }
            }
            mt_put_end(a->w);
        }
        mt_put_uint(a->w, 254, mt_apps[g->app].index);
        mt_put_end(a->w);
        return MT_S_OK;
    }
    return MT_S_END;
}

/* A group uses this key set. The place of a group is the same in both lists. */
static enum mt_status map_add(uint8_t app, const struct mt_reader *v) {
    struct mt_reader r;
    uint16_t         id = 0, set = 0;
    if (v->type != MT_STRUCT || !mt_enter(v, &r)) {
        return MT_S_CONSTRAINT;
    }
    while (mt_next(&r)) {
        if ((r.tag == 1 || r.tag == 2) && !mt_is_uint(&r, 0xFFFF)) {
            return MT_S_CONSTRAINT;
        }
        id  = r.tag == 1 ? (uint16_t)r.value : id;
        set = r.tag == 2 ? (uint16_t)r.value : set;
    }
    if (r.bad || id == 0u || set == 0u) {
        return MT_S_CONSTRAINT; /* set 0 is the key for connecting */
    }
    struct mt_group *g = group_find(app, id);
    if (g == NULL) {
        g = group_new(app);
    }
    if (g == NULL || (g->id == id && g->set != 0u && g->set != set)) {
        return MT_S_EXHAUSTED; /* no more groups, or no more key sets for this one */
    }
    if (g->id != id || g->set != set) {
        *g = (struct mt_group){id, set, g->id == id ? g->members : 0u, app};
        changed(app);
    } else if (mt_keep_result(app) == MT_S_FAILURE) {
        return MT_S_FAILURE; /* it is there, but was not kept */
    }
    return MT_S_OK;
}

enum mt_status mt_keys_write(const struct mt_ask *a, uint16_t id, const struct mt_reader *v) {
    uint8_t          app = a->session->app;
    struct mt_reader r;
    enum mt_status   s = MT_S_OK;
    (void)id;
    if (app >= MT_APPS) {
        return MT_S_DENIED;
    }
    if (a->append) {
        /* It needs no turn: what it can add ends soon, and to add it again it has to go first. */
        return map_add(app, v);
    }
    if (v->type != MT_ARRAY || !mt_enter(v, &r)) {
        return MT_S_WRONG_TYPE;
    }
    if (!mt_keep_groups_have_turn()) {
        return MT_S_BUSY;
    }
    /* Those with rooms keep their place, and their rooms. */
    for (unsigned i = 0; i < MT_GROUP_ROWS; i++) {
        mt_groups[i].set = mt_groups[i].app == app ? 0u : mt_groups[i].set;
    }
    changed(app);
    while (s == MT_S_OK && mt_next(&r)) {
        s = map_add(app, &r);
    }
    return s == MT_S_OK && r.bad ? MT_S_CONSTRAINT : s;
}

/* Up to three keys, each good from a later time than the one before. The bridge need not know
 * the time: it takes messages with any of them. */
static enum mt_status set_read(struct mt_command *c, struct mt_keyset *k) {
    struct mt_reader in, r, keys[MT_EPOCHS], from[MT_EPOCHS];
    uint64_t         id = UINT64_MAX, policy = UINT64_MAX;
    for (unsigned i = 0; i < MT_EPOCHS; i++) {
        keys[i].type = from[i].type = MT_NULL;
    }
    if (!mt_field(c, 0, &in) || in.type != MT_STRUCT || !mt_enter(&in, &r)) {
        return MT_S_INVALID_COMMAND;
    }
    while (mt_next(&r)) {
        if (r.tag == 0 && mt_is_uint(&r, 0xFFFF)) {
            id = r.value;
        } else if (r.tag == 1 && r.type == MT_UINT) {
            policy = r.value;
        } else if (r.tag >= 2 && r.tag < 2 + 2 * (int)MT_EPOCHS) {
            *(r.tag % 2 == 0 ? &keys[r.tag / 2 - 1] : &from[r.tag / 2 - 1]) = r;
        }
    }
    if (r.bad || id == UINT64_MAX || policy == UINT64_MAX) {
        return MT_S_INVALID_COMMAND;
    }
    if (policy != 0u) { /* 1: to ask a sender for its number, which is not offered */
        return policy == 1u ? MT_S_INVALID_COMMAND : MT_S_CONSTRAINT;
    }
    memset(k, 0, sizeof *k);
    k->id  = (uint16_t)id;
    k->app = c->ask.session->app;
    for (unsigned i = 0; i < MT_EPOCHS; i++) {
        bool none = keys[i].type == MT_NULL;
        if (none != (from[i].type == MT_NULL) || (none && i == 0u)) {
            return MT_S_INVALID_COMMAND;
        }
        if (none) {
            continue;
        }
        if (from[i].type != MT_UINT || keys[i].type != MT_BYTES || k->n != i
            || from[i].value <= (i == 0u ? 0u : k->from[i - 1u])) {
            return MT_S_INVALID_COMMAND;
        }
        if (keys[i].len != MT_KEY) {
            return MT_S_CONSTRAINT;
        }
        /* Only what is made from the key is kept, which is what opens messages. */
        uint8_t hash[2];
        mt_hkdf(keys[i].data,
                MT_KEY,
                mt_apps[c->ask.session->app].compressed,
                8,
                "GroupKey v1.0",
                k->key[i],
                MT_KEY);
        mt_hkdf(k->key[i], MT_KEY, NULL, 0, "GroupKeyHash", hash, 2);
        k->hash[i] = (uint16_t)(hash[0] << 8 | hash[1]);
        k->from[i] = from[i].value;
        k->n++;
    }
    return MT_S_OK;
}

static enum mt_status set_write(struct mt_command *c, uint8_t app) {
    struct mt_keyset k, *to;
    enum mt_status   s = set_read(c, &k);
    if (s == MT_S_OK) {
        to = set_find(app, k.id);
        to = to != NULL ? to : set_new(app);
        if (k.id == 0u || to == NULL) {
            s = MT_S_EXHAUSTED; /* the key for connecting stays the one that it paired with */
        } else if (memcmp(to, &k, sizeof k) != 0) {
            if (mt_keep_groups_have_turn()) {
                memcpy(to, &k, sizeof k);
                changed(app);
            } else {
                s = MT_S_BUSY;
            }
        }
    }
    mt_wipe(&k, sizeof k);
    return s;
}

static enum mt_status set_remove(uint8_t app, uint16_t id) {
    struct mt_keyset *k = set_find(app, id);
    if (k == NULL) {
        return id == 0u ? MT_S_INVALID_COMMAND : MT_S_NOT_FOUND;
    }
    if (!mt_keep_groups_have_turn()) {
        return MT_S_BUSY;
    }
    mt_wipe(k, sizeof *k);
    for (unsigned i = 0; i < MT_GROUP_ROWS; i++) {
        struct mt_group *g = &mt_groups[i];
        g->set             = g->app == app && g->set == id ? 0u : g->set;
    }
    changed(app);
    return MT_S_OK;
}

static void set_put(struct mt_writer *w, uint16_t id, const struct mt_keyset *k) {
    mt_put_start(w, 0, MT_STRUCT);
    mt_put_uint(w, 0, id);
    mt_put_uint(w, 1, 0);
    for (int i = 0; i < (int)MT_EPOCHS; i++) { /* the keys themselves are never told */
        mt_put_null(w, 2 + 2 * i);
        if (k == NULL ? i == 0 : i < k->n) {
            mt_put_uint(w, 3 + 2 * i, k == NULL ? 0u : k->from[i]);
        } else {
            mt_put_null(w, 3 + 2 * i);
        }
    }
    mt_put_end(w);
}

enum mt_status mt_keys_do(struct mt_command *c, uint8_t command) {
    uint8_t          app = c->ask.session->app;
    struct mt_reader r;
    if (app >= MT_APPS) {
        return MT_S_FAILURE; /* a connection that is still pairing */
    }
    if (mt_rx.step != 0u) {
        return mt_keep_result(app); /* of what the pass before changed */
    }
    if (command == 4u) {
        mt_put_start(c->ask.w, 0, MT_ARRAY);
        mt_put_uint(c->ask.w, MT_ANON, 0);
        for (unsigned i = 0; i < MT_KEYSET_ROWS; i++) {
            if (mt_keysets[i].id != 0u && mt_keysets[i].app == app) {
                mt_put_uint(c->ask.w, MT_ANON, mt_keysets[i].id);
            }
        }
        mt_put_end(c->ask.w);
        c->answer = 5;
        return MT_S_OK;
    }
    enum mt_status s;
    if (command == 0u) {
        s = set_write(c, app);
    } else if (!mt_field(c, 0, &r) || !mt_is_uint(&r, 0xFFFF)) {
        s = MT_S_INVALID_COMMAND;
    } else if (command == 3u) {
        s = set_remove(app, (uint16_t)r.value);
    } else {
        const struct mt_keyset *k = set_find(app, (uint16_t)r.value);
        if (r.value != 0u && k == NULL) {
            return MT_S_NOT_FOUND;
        }
        set_put(c->ask.w, (uint16_t)r.value, k);
        c->answer = 2;
        return MT_S_OK;
    }
    return s == MT_S_OK ? MT_S_AGAIN : s;
}

/* --- Groups, of a room or the hot water ------------------------------------------- */
const uint16_t mt_groups_a[1] = {0};
const uint8_t  mt_groups_c[6] = {0, 1, 2, 3, 4, 5}, mt_groups_g[4] = {0, 1, 2, 3};

enum mt_status mt_groups_read(const struct mt_ask *a, uint16_t id, int tag, unsigned i) {
    (void)id;
    (void)i;
    mt_put_uint(a->w, tag, 0); /* a group's name is not kept */
    return MT_S_OK;
}

static enum mt_status member_add(uint8_t app, unsigned spot, uint16_t id) {
    struct mt_group *g = group_find(app, id);
    if (g == NULL || set_find(app, g->set) == NULL) {
        return MT_S_DENIED; /* it has no key yet */
    }
    if ((g->members & bit_of(spot)) != 0u) {
        return MT_S_OK;
    }
    if (!mt_keep_groups_have_turn()) {
        return MT_S_BUSY;
    }
    g->members |= bit_of(spot);
    changed(app);
    return MT_S_OK;
}

/* id 0: out of all of them. */
static enum mt_status member_remove(uint8_t app, unsigned spot, uint16_t id) {
    bool is = false;
    for (unsigned i = 0; i < MT_GROUP_ROWS; i++) {
        const struct mt_group *g = &mt_groups[i];
        is |= g->app == app && (id == 0u || g->id == id) && (g->members & bit_of(spot)) != 0u;
    }
    if (!is) {
        return id == 0u ? MT_S_OK : MT_S_NOT_FOUND;
    }
    if (!mt_keep_groups_have_turn()) {
        return MT_S_BUSY;
    }
    for (unsigned i = 0; i < MT_GROUP_ROWS; i++) {
        struct mt_group *g = &mt_groups[i];
        if (g->app == app && (id == 0u || g->id == id)) {
            g->members &= ~bit_of(spot);
        }
    }
    changed(app);
    return MT_S_OK;
}

/* Those of the list that it is in, or all if the list is empty. */
static enum mt_status membership(struct mt_command *c, uint8_t app, unsigned spot) {
    struct mt_reader list, r;
    if (!mt_field(c, 0, &list) || list.type != MT_ARRAY) {
        return MT_S_INVALID_COMMAND;
    }
    mt_put_null(c->ask.w, 0); /* how many more it could be in is not told */
    mt_put_start(c->ask.w, 1, MT_ARRAY);
    for (unsigned i = 0; i < MT_GROUP_ROWS; i++) {
        const struct mt_group *g   = &mt_groups[i];
        bool                   any = false, is = false;
        (void)mt_enter(&list, &r);
        while (mt_next(&r)) {
            any = true;
            is |= r.type == MT_UINT && r.value == g->id;
        }
        if (g->app == app && (g->members & bit_of(spot)) != 0u && (is || !any)) {
            mt_put_uint(c->ask.w, MT_ANON, g->id);
        }
    }
    mt_put_end(c->ask.w);
    c->answer = 2;
    return MT_S_OK;
}

enum mt_status mt_groups_do(struct mt_command *c, uint8_t command) {
    const struct mt_session *s    = c->ask.session;
    unsigned                 spot = c->ask.spot;
    uint8_t                  app  = s->app;
    struct mt_reader         r, name;
    enum mt_status           st    = MT_S_OK;
    bool                     looks = command == 1u || command == 2u;
    if (app >= MT_APPS || (!looks && !mt_may(s, mt_endpoint_at(spot), 0x0004, MT_MANAGE))) {
        return MT_S_DENIED;
    }
    if (command == 2u) {
        return membership(c, app, spot);
    }
    if (command == 4u) {
        st = mt_rx.step != 0u ? mt_keep_result(app) : member_remove(app, spot, 0);
        return mt_rx.step == 0u && st == MT_S_OK ? MT_S_AGAIN : st;
    }
    if (!mt_field(c, 0, &r) || !mt_is_uint(&r, 0xFFFF)
        || ((command == 0u || command == 5u)
            && (!mt_field(c, 1, &name) || name.type != MT_STRING))) {
        return MT_S_INVALID_COMMAND;
    }
    uint16_t id = (uint16_t)r.value;
    if (id == 0u || ((command == 0u || command == 5u) && name.len > 16u)) {
        st = MT_S_CONSTRAINT;
    } else if (command == 1u) {
        const struct mt_group *g = group_find(app, id);
        st = g != NULL && (g->members & bit_of(spot)) != 0u ? MT_S_OK : MT_S_NOT_FOUND;
    } else if (command != 5u) {
        st = mt_rx.step != 0u ? mt_keep_result(app)
             : command == 0u  ? member_add(app, spot, id)
                              : member_remove(app, spot, id);
        if (st == MT_S_AGAIN || (mt_rx.step == 0u && st == MT_S_OK)) {
            return MT_S_AGAIN;
        }
    }
    if (command == 5u) {
        return st; /* only while it shows itself, which nothing here can */
    }
    mt_put_uint(c->ask.w, 0, (uint64_t)st);
    mt_put_uint(c->ask.w, 1, id);
    if (command == 1u) {
        mt_put_string(c->ask.w, 2, "");
    }
    c->answer = command;
    return MT_S_OK;
}
