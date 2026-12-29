/* Messages to a group of zones: the keys and the groups that an app sets up, what a message to
 * them does, and that a wrong, an old or a forbidden one does nothing. Each test runs in a
 * process of its own: test_matter_group [name's start]. */
#ifndef MATTER_MAIN
#define MATTER_MAIN matter_main
#include "test_matter.c"
#endif

enum { KEYS = 0x3F, GROUPS = 4, CONTROL = 0x100, GROUP = 0x4001 };
static uint8_t           field[400];
static struct mt_writer  fw;
static struct mt_writer *fields(void) {
    mt_writer_init(&fw, field, sizeof field);
    return &fw;
}

/* The one row that an app has here; one that is all 0 if it has none. */
static struct mt_group *group_of(uint8_t a) {
    static struct mt_group none;
    for (unsigned i = 0; i < MT_GROUP_ROWS; i++) {
        if (mt_groups[i].id != 0u && mt_groups[i].app == a) {
            return &mt_groups[i];
        }
    }
    return &none;
}
static struct mt_keyset *set_of(uint8_t a) {
    static struct mt_keyset none;
    for (unsigned i = 0; i < MT_KEYSET_ROWS; i++) {
        if (mt_keysets[i].id != 0u && mt_keysets[i].app == a) {
            return &mt_keysets[i];
        }
    }
    return &none;
}

/* --- What an app does to set up ----------------------------------------------------------- */
static uint8_t epoch[3][16];
static void    epochs(void) {
    for (unsigned i = 0; i < 48u; i++) {
        epoch[i / 16u][i % 16u] = (uint8_t)i;
    }
}
struct set {
    unsigned id, policy, n, len;
    uint64_t from[3];
};
static unsigned set_write(struct set s) {
    struct mt_writer *w = fields();
    mt_put_start(w, 0, MT_STRUCT);
    mt_put_uint(w, 0, s.id);
    mt_put_uint(w, 1, s.policy);
    for (unsigned i = 0; i < 3u; i++) {
        if (i < s.n) {
            mt_put_bytes(w, (int)(2u + 2u * i), epoch[i], s.len != 0u ? s.len : 16u);
            mt_put_uint(w, (int)(3u + 2u * i), s.from[i]);
        } else {
            mt_put_null(w, (int)(2u + 2u * i));
            mt_put_null(w, (int)(3u + 2u * i));
        }
    }
    mt_put_end(w);
    return command(KEYS, 0, field, w->n).status;
}
static unsigned set_one(unsigned id) {
    return set_write((struct set){.id = id, .n = 1, .from = {1}});
}
static struct answer with_id(uint16_t endpoint, uint32_t cluster, uint32_t id, unsigned v) {
    struct mt_writer *w = fields();
    mt_put_uint(w, 0, v);
    return command_at(endpoint, cluster, id, field, w->n);
}
/* The whole map: pairs of a group and its key set. */
static unsigned map_write(unsigned n, const uint16_t (*pairs)[2]) {
    struct mt_writer *w = fields();
    mt_put_start(w, 2, MT_ARRAY);
    for (unsigned i = 0; i < n; i++) {
        mt_put_start(w, MT_ANON, MT_STRUCT);
        mt_put_uint(w, 1, pairs[i][0]);
        mt_put_uint(w, 2, pairs[i][1]);
        mt_put_uint(w, 254, 1);
        mt_put_end(w);
    }
    mt_put_end(w);
    return write_raw(0, KEYS, 0, w);
}
static unsigned map_one(uint16_t group, uint16_t set) {
    const uint16_t pair[1][2] = {{group, set}};
    return map_write(1, pair);
}
static int add(uint16_t endpoint, unsigned group) {
    struct mt_writer *w = fields();
    mt_put_uint(w, 0, group);
    mt_put_string(w, 1, "Downstairs");
    struct answer a = command_at(endpoint, GROUPS, 0, field, w->n);
    return a.command == 0u ? result(a) : -(int)a.status;
}
static int take_out(uint16_t endpoint, unsigned group) {
    return result(with_id(endpoint, GROUPS, 3, group));
}
/* This app's rule for everything, and one for a group; endpoint 0: everywhere. */
static unsigned rule_for_group(unsigned may, unsigned group, uint16_t endpoint) {
    struct mt_writer w;
    mt_writer_init(&w, rules_buf, sizeof rules_buf);
    mt_put_start(&w, 2, MT_ARRAY);
    put_rule(&w, MT_ANON, MT_ADMIN, app.node, 0);
    if (may != 0u) {
        mt_put_start(&w, MT_ANON, MT_STRUCT);
        mt_put_uint(&w, 1, may);
        mt_put_uint(&w, 2, MT_AUTH_GROUP);
        mt_put_start(&w, 3, MT_ARRAY);
        mt_put_uint(&w, MT_ANON, group);
        mt_put_end(&w);
        if (endpoint == 0u) {
            mt_put_null(&w, 4);
        } else {
            mt_put_start(&w, 4, MT_ARRAY);
            mt_put_start(&w, MT_ANON, MT_STRUCT);
            mt_put_null(&w, 0);
            mt_put_uint(&w, 1, endpoint);
            mt_put_null(&w, 2);
            mt_put_end(&w);
            mt_put_end(&w);
        }
        mt_put_uint(&w, 254, 1);
        mt_put_end(&w);
    }
    mt_put_end(&w);
    return write_raw(0, 0x1F, 0, &w);
}

/* --- A sender ------------------------------------------------------------------------------ */
static struct {
    uint64_t       node, fabric; /* the compressed one */
    uint32_t       ctr;
    uint16_t       group;
    const uint8_t *epoch;
    uint8_t        security, bits; /* beside those of a group; of the inner head */
    bool           silent;         /* the bridge does not work on it yet */
} from;
static uint8_t gm[1400];
static size_t  gm_n;

static size_t seal(uint8_t *m, uint8_t op, const uint8_t *p, size_t n) {
    uint8_t salt[8], key[16], hash[2], cover[16], no[13];
    for (unsigned i = 0; i < 8u; i++) {
        salt[i] = (uint8_t)(from.fabric >> (56u - 8u * i));
    }
    mt_hkdf(from.epoch, 16, salt, 8, "GroupKey v1.0", key, 16);
    mt_hkdf(key, 16, NULL, 0, "GroupKeyHash", hash, 2);
    m[0] = 6;
    m[1] = hash[1];
    m[2] = hash[0];
    m[3] = (uint8_t)(1u | from.security);
    put_le(m + 4, from.ctr, 4);
    put_le(m + 8, from.node, 8);
    put_le(m + 16, from.group, 2);
    m[18] = (uint8_t)(1u | from.bits);
    m[19] = op;
    put_le(m + 20, 77, 2);
    put_le(m + 22, 1, 2);
    memcpy(m + 24, p, n);
    no[0] = m[3];
    memcpy(no + 1, m + 4, 12);
    CHECK(mt_seal(key, no, m, 18, m + 18, 6u + n));
    n += 40u;
    if ((from.security & 0x80u) != 0u) {
        uint8_t part[14 + 16];
        mt_hkdf(key, 16, NULL, 0, "PrivacyKey", cover, 16);
        no[0] = hash[0];
        no[1] = hash[1];
        memcpy(no + 2, m + n - 11u, 11);
        memcpy(part, m + 4, 14);
        CHECK(mt_seal(cover, no, NULL, 0, part, 14));
        memcpy(m + 4, part, 14);
    }
    return n;
}
/* Everything that leaves the bridge, acknowledgements too. */
static unsigned left_the_bridge;
static void     count(bool mdns, const uint8_t *p, size_t n) {
    (void)p;
    (void)n;
    left_the_bridge += !mdns;
}
static void again(void) {
    left_the_bridge = 0;
    sees            = count;
    (void)matter_receive(&us, gm, gm_n);
    if (!from.silent) {
        settle();
        CHECK_EQ(left_the_bridge, 0);
    }
    sees = NULL;
}
static void send_group(uint8_t op, const struct mt_writer *w) {
    CHECK(!w->full);
    if (overhears != NULL) {
        overhears(true, 1, op, w->p, w->n);
    }
    gm_n = seal(gm, op, w->p, w->n);
    from.ctr++;
    again();
}
static struct mt_writer gw;
static uint8_t          g_buf[1300];
static void             path_without_endpoint(int tag, uint32_t cluster, uint32_t id, int first) {
    mt_put_start(&gw, tag, MT_LIST);
    mt_put_uint(&gw, first, cluster);
    mt_put_uint(&gw, first + 1, id);
    mt_put_end(&gw);
}
static uint16_t only_for; /* the endpoint, which a message to a group does not have */
static void     group_command(uint32_t cluster, uint32_t id, const uint8_t *p, size_t n) {
    mt_writer_init(&gw, g_buf, sizeof g_buf);
    mt_put_start(&gw, MT_ANON, MT_STRUCT);
    mt_put_bool(&gw, 0, true);
    mt_put_bool(&gw, 1, false);
    mt_put_start(&gw, 2, MT_ARRAY);
    mt_put_start(&gw, MT_ANON, MT_STRUCT);
    if (only_for != 0u) {
        mt_put_start(&gw, 0, MT_LIST);
        mt_put_uint(&gw, 0, only_for);
        mt_put_uint(&gw, 1, cluster);
        mt_put_uint(&gw, 2, id);
        mt_put_end(&gw);
    } else {
        path_without_endpoint(0, cluster, id, 1);
    }
    mt_put_start(&gw, 1, MT_STRUCT);
    mt_put_raw(&gw, p, n);
    mt_put_end(&gw);
    mt_put_end(&gw);
    mt_put_end(&gw);
    mt_put_uint(&gw, 255, 12);
    mt_put_end(&gw);
    send_group(8, &gw);
}
static void group_warmer(int tenths) {
    struct mt_writer *w = fields();
    mt_put_uint(w, 0, 0);
    mt_put_int(w, 1, tenths);
    group_command(THERMOSTAT, 0, field, w->n);
}
static void group_write(uint32_t cluster, uint32_t id, int32_t v) {
    mt_writer_init(&gw, g_buf, sizeof g_buf);
    mt_put_start(&gw, MT_ANON, MT_STRUCT);
    mt_put_bool(&gw, 0, true);
    mt_put_bool(&gw, 1, false);
    mt_put_start(&gw, 2, MT_ARRAY);
    mt_put_start(&gw, MT_ANON, MT_STRUCT);
    path_without_endpoint(1, cluster, id, 3);
    if (cluster == THERMOSTAT && id == MODE) {
        mt_put_uint(&gw, 2, (uint32_t)v);
    } else {
        mt_put_int(&gw, 2, v);
    }
    mt_put_end(&gw);
    mt_put_end(&gw);
    mt_put_bool(&gw, 3, false);
    mt_put_uint(&gw, 255, 12);
    mt_put_end(&gw);
    send_group(6, &gw);
}
static bool both_at(int c100) {
    return zone(1)->target_c100 == c100 && zone(2)->target_c100 == c100;
}

static void sender_is(uint64_t node, unsigned a) {
    memset(&from, 0, sizeof from);
    from.node   = node;
    from.group  = GROUP;
    from.ctr    = 1000;
    from.epoch  = epoch[0];
    from.fabric = 0;
    for (unsigned i = 0; i < 8u; i++) {
        from.fabric = from.fabric << 8 | mt_apps[a].compressed[i];
    }
}
/* An app, and both zones and the hot water in one group. */
static uint16_t water;
static void     an_app(void) {
    epochs();
    start_anew();
    crowd_at = 0;
    window_open();
    pair_and_connect();
    facts_n = 0;
    CHECK(read_all(MT_ANY_EP, ABOUT, MT_ANY) != 0u);
    water = named("Hot water");
    CHECK(water != 0u);
}
static void set_up(void) {
    CHECK_EQ(set_one(42), 0);
    CHECK_EQ(map_one(GROUP, 42), 0);
    CHECK_EQ(add(2, GROUP), 0);
    CHECK_EQ(add(3, GROUP), 0);
    CHECK_EQ(add(water, GROUP), 0);
    CHECK_EQ(rule_for_group(MT_OPERATE, GROUP, 0), 0);
    sender_is(OURS, crowd_at);
}

/* --- Tests ----------------------------------------------------------------------------------- */
/* The standard's own SDK gives these for this network and these keys. */
static void known_values(void) {
    static const uint8_t network[8]  = {0x87, 0xe1, 0xb0, 0x04, 0xe2, 0x35, 0xa1, 0x30},
                         keys[2][16] = {{0xc5,
                                         0xf2,
                                         0x69,
                                         0x01,
                                         0x87,
                                         0x11,
                                         0x51,
                                         0x50,
                                         0xc3,
                                         0x56,
                                         0xad,
                                         0x93,
                                         0xb3,
                                         0x85,
                                         0xbb,
                                         0x0f},
                                        {0xae,
                                         0xd9,
                                         0x56,
                                         0x95,
                                         0xf3,
                                         0x75,
                                         0xd2,
                                         0xce,
                                         0x78,
                                         0x55,
                                         0x6a,
                                         0x41,
                                         0x73,
                                         0x0c,
                                         0x3f,
                                         0x43}},
                         cover[16]   = {0xf5,
                                        0xce,
                                        0x81,
                                        0x88,
                                        0x1d,
                                        0x11,
                                        0x18,
                                        0xc5,
                                        0xc8,
                                        0x91,
                                        0xc9,
                                        0x06,
                                        0x0b,
                                        0xc7,
                                        0x70,
                                        0x09};
    uint8_t              got[16];
    an_app();
    memcpy(mt_apps[0].compressed, network, 8);
    memset(epoch[0], 0, 16);
    CHECK_EQ(set_write((struct set){.id = 1, .n = 3, .from = {1, 2, 3}}), 0);
    const struct mt_keyset *k = set_of(0);
    CHECK(k->id == 1u && k->n == 3u);
    CHECK_EQ(k->hash[0], 0x479e);
    CHECK_EQ(k->hash[1], 0xa512);
    CHECK_EQ(k->hash[2], 0xd800);
    CHECK(memcmp(k->key, keys, sizeof keys) == 0);
    mt_hkdf(k->key[0], 16, NULL, 0, "PrivacyKey", got, 16);
    CHECK(memcmp(got, cover, 16) == 0);
}

static void to_all_zones(void) {
    an_app();
    set_up();
    CHECK(write_int(2, THERMOSTAT, TARGET, 1900) == 0u
          && write_int(3, THERMOSTAT, TARGET, 1900) == 0u);
    unsigned was = home_sent;
    group_write(THERMOSTAT, TARGET, 2100);
    CHECK(both_at(2100));
    CHECK_EQ(home_sent, was + 2u);
    CHECK(bridge_hot_water_get()->on); /* it has its own target */
    group_warmer(5);
    CHECK(both_at(2150));
    CHECK_EQ(home_sent, was + 4u);
    group_write(THERMOSTAT, MODE, 0); /* the standard asks more for this */
    CHECK_EQ(home_sent, was + 4u);
    CHECK_EQ(rule_for_group(MT_MANAGE, GROUP, 0), 0);
    group_write(THERMOSTAT, MODE, 0); /* the hot water too */
    CHECK(!bridge_hot_water_get()->on && !zone(1)->heat && !zone(2)->heat);
    group_write(THERMOSTAT, MODE, 4);
    CHECK(bridge_hot_water_get()->on && zone(1)->heat && zone(2)->heat);
    CHECK_EQ(home_sent, was + 10u);
    group_command(BOOST, 1, NULL, 0); /* not for a group */
    CHECK_EQ(home_sent, was + 10u);
    /* One leaves. */
    CHECK_EQ(take_out(3, GROUP), 0);
    group_write(THERMOSTAT, TARGET, 1800);
    CHECK_EQ(zone(1)->target_c100, 1800);
    CHECK_EQ(zone(2)->target_c100, 2150);
    /* A value that no zone takes, a command that there is not, and none of the devices. */
    was = home_sent;
    group_write(THERMOSTAT, TARGET, 9900);
    group_write(THERMOSTAT, 0x7777, 1);
    group_command(THERMOSTAT, 0x77, NULL, 0);
    CHECK_EQ(home_sent, was);
    /* The app's own connection goes on as before. */
    CHECK_EQ(write_int(3, THERMOSTAT, TARGET, 1700), 0);
    CHECK_EQ(zone(2)->target_c100, 1700);
}

/* All sixteen zones and the hot water by one message. */
static void full_house(void) {
    char line[24];
    an_app();
    for (unsigned i = 3; i <= 16u; i++) {
        snprintf(line, sizeof line, "zone %u Zone %u", i, i);
        CHECK(home_do(line));
    }
    settle();
    set_up();
    for (unsigned i = 2; i < MT_SPOTS; i++) {
        if (i < MT_DEVICES_AT && i > 3u) {
            CHECK_EQ(add(mt_endpoint_at(i), GROUP), 0);
        }
    }
    CHECK_EQ(group_of(0)->members, 0x1FFFF);
    unsigned was = home_sent;
    group_write(THERMOSTAT, TARGET, 2200);
    CHECK_EQ(home_sent, was + 16u);
    for (unsigned i = 1; i <= 16u; i++) {
        CHECK_EQ(zone(i)->target_c100, 2200);
    }
    /* Every zone in every group is within what may be kept in ten minutes. */
    CHECK_EQ(set_one(43), 0);
    const uint16_t map[4][2] = {{GROUP, 42}, {7, 43}, {8, 43}, {9, 42}};
    CHECK_EQ(map_write(4, map), 0);
    for (unsigned g = 7; g <= 9u; g++) {
        for (unsigned i = MT_ZONES_AT; i < MT_DEVICES_AT; i++) {
            CHECK_EQ(add(mt_endpoint_at(i), g), 0);
        }
        CHECK_EQ(add(water, g), 0);
    }
}

/* Only what a rule lets the group do, and where. */
static void only_by_a_rule(void) {
    an_app();
    set_up();
    CHECK_EQ(rule_for_group(0, 0, 0), 0);
    unsigned was = home_sent;
    group_write(THERMOSTAT, TARGET, 2300); /* the app's own rule does not count */
    group_warmer(5);
    CHECK_EQ(home_sent, was);
    CHECK_EQ(rule_for_group(MT_VIEW, GROUP, 0), 0);
    group_write(THERMOSTAT, TARGET, 2300);
    CHECK_EQ(home_sent, was);
    CHECK_EQ(rule_for_group(MT_OPERATE, GROUP + 1, 0), 0);
    group_write(THERMOSTAT, TARGET, 2300);
    CHECK_EQ(home_sent, was);
    CHECK_EQ(rule_for_group(MT_OPERATE, GROUP, 3), 0);
    group_write(THERMOSTAT, TARGET, 2300);
    CHECK_EQ(home_sent, was + 1u);
    CHECK_EQ(zone(2)->target_c100, 2300);
    /* Of a group's number no node has its rights. */
    CHECK_EQ(rule_for_group(MT_MANAGE, 5, 0), 0);
    struct mt_session s = {.state = MT_CASE, .app = 0, .peer = 5};
    CHECK(!mt_may(&s, 2, THERMOSTAT, MT_VIEW));
    s.state = MT_GROUP;
    CHECK(mt_may(&s, 2, THERMOSTAT, MT_MANAGE));
    s.peer = OURS;
    CHECK(!mt_may(&s, 2, THERMOSTAT, MT_VIEW));
    CHECK_EQ(rule_for_group(MT_ADMIN, GROUP, 0), MT_S_CONSTRAINT);
}

/* The most that a group may do, and still not more than thermostats and switches. */
static void nothing_else(void) {
    an_app();
    set_up();
    CHECK_EQ(rule_for_group(MT_MANAGE, GROUP, 0), 0);
    unsigned        was = home_sent;
    struct mt_group g[MT_GROUP_ROWS];
    memcpy(g, mt_groups, sizeof g);
    group_command(GROUPS, 4, NULL, 0); /* all out of their groups */
    group_command(KEYS, 4, NULL, 0);
    struct mt_writer *w = fields();
    mt_put_uint(w, 0, 0);
    mt_put_start(w, 1, MT_ARRAY);
    mt_put_uint(w, MT_ANON, 0x51);
    mt_put_end(w);
    mt_put_uint(w, 2, 9000);
    group_command(THERMOSTAT, 0xFE, field, w->n);
    group_write(THERMOSTAT, 0x51, 1);
    group_write(KEYS, 0, 1);
    group_write(0x1F, 0, 1);
    CHECK_EQ(home_sent, was);
    CHECK(memcmp(g, mt_groups, sizeof g) == 0);
    /* Asking for a report, or anything else that wants an answer. */
    static const uint8_t none[] = {0x15, 0x18};
    struct mt_writer     r      = {.p = (uint8_t *)(uintptr_t)none, .n = sizeof none};
    for (unsigned op = 0; op < 16u; op++) {
        send_group((uint8_t)op, &r);
    }
    /* With an endpoint: it is for one, not for the group. */
    mt_writer_init(&gw, g_buf, sizeof g_buf);
    mt_put_start(&gw, MT_ANON, MT_STRUCT);
    mt_put_bool(&gw, 0, true);
    mt_put_bool(&gw, 1, false);
    mt_put_start(&gw, 2, MT_ARRAY);
    mt_put_start(&gw, MT_ANON, MT_STRUCT);
    put_path(&gw, 1, 2, THERMOSTAT, TARGET);
    mt_put_int(&gw, 2, 2400);
    mt_put_end(&gw);
    mt_put_end(&gw);
    mt_put_end(&gw);
    send_group(6, &gw);
    only_for = 2;
    group_warmer(5);
    only_for = 0;
    CHECK_EQ(home_sent, was);
    /* And it wants an acknowledgement, which would tell that the bridge is there. */
    from.bits = 4;
    group_write(THERMOSTAT, TARGET, 2400);
    from.bits     = 0;
    from.security = 0x40;
    group_write(THERMOSTAT, TARGET, 2400);
    from.security = 0x20;
    group_write(THERMOSTAT, TARGET, 2400);
    CHECK_EQ(home_sent, was);
    from.security = 0;
    group_write(THERMOSTAT, TARGET, 2400);
    CHECK_EQ(home_sent, was + 2u);
}

static void once_only(void) {
    an_app();
    set_up();
    from.ctr = 5000;
    group_write(THERMOSTAT, TARGET, 2100);
    CHECK(both_at(2100));
    uint8_t first[200];
    size_t  first_n = gm_n;
    memcpy(first, gm, gm_n);
    group_write(THERMOSTAT, TARGET, 1700);
    CHECK(both_at(1700));
    unsigned was = home_sent;
    again();
    memcpy(gm, first, first_n);
    gm_n = first_n;
    again();
    CHECK_EQ(home_sent, was);
    from.ctr = 4999; /* before the first that was heard */
    group_write(THERMOSTAT, TARGET, 2200);
    from.ctr = 100;
    group_write(THERMOSTAT, TARGET, 2200);
    CHECK_EQ(home_sent, was);
    /* Out of order, but each is new. */
    from.ctr = 5010;
    group_write(THERMOSTAT, TARGET, 1800);
    CHECK(both_at(1800));
    from.ctr = 5005;
    group_write(THERMOSTAT, TARGET, 1900);
    CHECK(both_at(1900));
    from.ctr = 5005;
    group_write(THERMOSTAT, TARGET, 2000);
    CHECK(both_at(1900));
    /* The number goes round. */
    from.node = 0x99;
    from.ctr  = 0xFFFFFFFF;
    group_write(THERMOSTAT, TARGET, 2000);
    CHECK(both_at(2000));
    from.ctr = 0;
    group_write(THERMOSTAT, TARGET, 2050);
    from.ctr = 1;
    group_write(THERMOSTAT, TARGET, 2100);
    CHECK(both_at(2100));
    from.ctr = 0xFFFFFFFF;
    group_write(THERMOSTAT, TARGET, 2200);
    CHECK(both_at(2100));
}

/* Changed anywhere, or under another key, it does nothing, and its number is not taken as heard. */
static void proven(void) {
    an_app();
    set_up();
    from.ctr = 9000;
    group_write(THERMOSTAT, TARGET, 2100);
    unsigned was = home_sent;
    for (unsigned hidden = 0; hidden < 2u; hidden++) {
        uint8_t whole[200];
        from.security = hidden != 0u ? 0x80 : 0;
        from.group    = GROUP + 9; /* of a group that is not there, to have what is in it */
        group_write(THERMOSTAT, TARGET, 2200);
        from.group = GROUP;
        from.ctr   = 9100u + hidden;
        size_t n   = seal(whole, 6, gw.p, gw.n);
        for (size_t i = 0; i < n; i++) {
            for (unsigned bit = 0; bit < 8u; bit++) {
                memcpy(gm, whole, n);
                gm[i] ^= (uint8_t)(1u << bit);
                gm_n = n;
                again();
            }
        }
        for (size_t i = 0; i < n; i++) {
            memcpy(gm, whole, n);
            gm_n = i;
            again();
        }
        CHECK_EQ(home_sent, was);
        memcpy(gm, whole, n);
        gm_n = n;
        again();
        CHECK(both_at(2200));
        CHECK_EQ(home_sent, was + 2u);
        was = home_sent;
    }
    from.ctr   = 9200;
    from.epoch = epoch[1];
    group_write(THERMOSTAT, TARGET, 2000);
    from.epoch = epoch[0];
    from.fabric ^= 1u;
    group_write(THERMOSTAT, TARGET, 2000);
    from.fabric ^= 1u;
    from.node = 0;
    group_write(THERMOSTAT, TARGET, 2000);
    CHECK_EQ(home_sent, was);
}

/* The counter, the sender and the group can be hidden. */
static void hidden(void) {
    an_app();
    set_up();
    from.security = 0x80;
    group_write(THERMOSTAT, TARGET, 2100);
    CHECK(both_at(2100));
    unsigned was = home_sent;
    again();
    CHECK_EQ(home_sent, was);
    from.security = 0;
    from.ctr--; /* the same number in the open */
    group_write(THERMOSTAT, TARGET, 2200);
    CHECK_EQ(home_sent, was);
}

/* A new key beside the old one, then the old one goes. */
static void new_keys(void) {
    an_app();
    set_up();
    CHECK_EQ(set_write((struct set){.id = 42, .n = 2, .from = {1, 2}}), 0);
    group_write(THERMOSTAT, TARGET, 2100);
    CHECK(both_at(2100));
    from.epoch = epoch[1];
    group_write(THERMOSTAT, TARGET, 2200);
    CHECK(both_at(2200));
    memcpy(epoch[0], epoch[2], 16);
    CHECK_EQ(set_one(42), 0);
    unsigned was = home_sent;
    group_write(THERMOSTAT, TARGET, 2300);
    CHECK_EQ(home_sent, was);
    from.epoch = epoch[2];
    group_write(THERMOSTAT, TARGET, 2300);
    CHECK(both_at(2300));
    /* Without its key set the group hears nothing, and its zones stay in it. */
    CHECK_EQ(with_id(0, KEYS, 3, 42).status, 0);
    was = home_sent;
    group_write(THERMOSTAT, TARGET, 2400);
    CHECK_EQ(home_sent, was);
    uint8_t ip[16];
    CHECK(!matter_group_address(0, ip));
    CHECK_EQ(add(2, GROUP), MT_S_DENIED);
    CHECK_EQ(set_one(42), 0);
    CHECK_EQ(map_one(GROUP, 42), 0);
    from.epoch = epoch[0];
    group_write(THERMOSTAT, TARGET, 2400);
    CHECK(both_at(2400));
}

/* A group listens to its own key set only, also when the app has another. */
static void another_set(void) {
    an_app();
    set_up();
    memcpy(epoch[0], epoch[1], 16);
    CHECK_EQ(set_one(43), 0);
    unsigned was = home_sent;
    group_write(THERMOSTAT, TARGET, 2250);
    CHECK_EQ(home_sent, was);
    CHECK_EQ(map_one(GROUP, 43), 0);
    group_write(THERMOSTAT, TARGET, 2250);
    CHECK(both_at(2250));
}

static void sets(void) {
    an_app();
    CHECK_EQ(set_write((struct set){.id = 1, .n = 0}), MT_S_INVALID_COMMAND);
    CHECK_EQ(set_write((struct set){.id = 1, .n = 1, .from = {0}}), MT_S_INVALID_COMMAND);
    CHECK_EQ(set_write((struct set){.id = 1, .n = 2, .from = {2, 2}}), MT_S_INVALID_COMMAND);
    CHECK_EQ(set_write((struct set){.id = 1, .n = 1, .from = {1}, .len = 15}), MT_S_CONSTRAINT);
    CHECK_EQ(set_write((struct set){.id = 1, .n = 1, .from = {1}, .policy = 1}),
             MT_S_INVALID_COMMAND);
    CHECK_EQ(set_write((struct set){.id = 1, .n = 1, .from = {1}, .policy = 2}), MT_S_CONSTRAINT);
    CHECK_EQ(set_one(0), MT_S_EXHAUSTED);
    CHECK_EQ(set_of(0)->id, 0);
    CHECK_EQ(set_one(1), 0);
    CHECK_EQ(set_write((struct set){.id = 0xFFFF, .n = 3, .from = {5, 6, 7}}), 0);
    CHECK_EQ(set_one(3), MT_S_EXHAUSTED);
    CHECK_EQ(set_one(1), 0); /* it is there: no new place */
    /* The first times are told, the keys never. */
    struct answer a = with_id(0, KEYS, 1, 0xFFFF);
    CHECK_EQ(a.command, 2);
    struct mt_reader in;
    unsigned         n = 0;
    CHECK(mt_next(&a.fields) && mt_enter(&a.fields, &in));
    while (mt_next(&in)) {
        if (in.tag >= 2) {
            CHECK_EQ(in.type, in.tag % 2 == 0 ? MT_NULL : MT_UINT);
            CHECK(in.tag % 2 == 0 || in.value == 5u + (unsigned)(in.tag - 3) / 2u);
        }
        n++;
    }
    CHECK_EQ(n, 8);
    CHECK_EQ(with_id(0, KEYS, 1, 0).command, 2);
    CHECK_EQ(with_id(0, KEYS, 1, 9).status, MT_S_NOT_FOUND);
    a = command(KEYS, 4, NULL, 0);
    CHECK(a.command == 5u && mt_next(&a.fields) && mt_enter(&a.fields, &in));
    CHECK(mt_next(&in) && in.value == 0u && mt_next(&in) && in.value == 1u && mt_next(&in)
          && in.value == 0xFFFFu && !mt_next(&in));
    CHECK_EQ(with_id(0, KEYS, 3, 0).status, MT_S_INVALID_COMMAND);
    CHECK_EQ(with_id(0, KEYS, 3, 9).status, MT_S_NOT_FOUND);
    CHECK_EQ(with_id(0, KEYS, 3, 1).status, 0);
    CHECK_EQ(with_id(0, KEYS, 1, 1).status, MT_S_NOT_FOUND);
    CHECK_EQ(command(KEYS, 0, NULL, 0).status, MT_S_INVALID_COMMAND);
    CHECK_EQ(command(KEYS, 3, NULL, 0).status, MT_S_INVALID_COMMAND);
}

static void maps_and_members(void) {
    an_app();
    CHECK_EQ(add(2, GROUP), MT_S_DENIED); /* the group has no key */
    CHECK_EQ(map_one(GROUP, 42), 0);
    CHECK_EQ(add(2, GROUP), MT_S_DENIED); /* nor is there one */
    CHECK_EQ(set_one(42), 0);
    CHECK_EQ(add(2, GROUP), 0);
    CHECK_EQ(add(2, GROUP), 0); /* it is in it */
    CHECK_EQ(add(2, 0), MT_S_CONSTRAINT);
    CHECK_EQ(add(4, GROUP), -(int)MT_S_NO_CLUSTER); /* a TRV is in no group: its zone is */
    CHECK_EQ(result(with_id(2, GROUPS, 1, GROUP)), 0);
    CHECK_EQ(result(with_id(3, GROUPS, 1, GROUP)), MT_S_NOT_FOUND);
    CHECK_EQ(take_out(3, GROUP), MT_S_NOT_FOUND);
    CHECK_EQ(map_one(GROUP, 0), MT_S_CONSTRAINT);
    CHECK_EQ(map_one(0, 42), MT_S_CONSTRAINT);
    const uint16_t five[5][2]  = {{1, 42}, {2, 42}, {3, 42}, {4, 42}, {5, 42}},
                   twice[2][2] = {{1, 42}, {1, 43}};
    CHECK_EQ(map_write(2, twice), MT_S_EXHAUSTED);
    /* A map that is too long: those that fit, beside the one with a zone. */
    CHECK_EQ(map_write(5, five), MT_S_EXHAUSTED);
    CHECK_EQ(map_write(3, five), 0);
    CHECK_EQ(result(with_id(2, GROUPS, 1, GROUP)), 0);
    facts_n = 0;
    CHECK_EQ(read_all(0, KEYS, MT_ANY) > 4u, 1);
    CHECK_EQ(fact(0, KEYS, 0)->items, 3);
    CHECK_EQ(fact(0, KEYS, 1)->items, 1);
    CHECK_EQ(is_now(0, KEYS, 2), MT_GROUPS);
    CHECK_EQ(is_now(0, KEYS, 3), MT_KEYSETS + 1u);
    /* Out of all of them. */
    CHECK_EQ(add(2, 1), 0);
    CHECK_EQ(add(3, 1), 0);
    struct mt_writer *w = fields();
    mt_put_start(w, 0, MT_ARRAY);
    mt_put_end(w);
    struct answer    a = command_at(2, GROUPS, 2, field, w->n);
    struct mt_reader in;
    unsigned         n = 0;
    CHECK(a.command == 2u && mt_next(&a.fields) && a.fields.type == MT_NULL && mt_next(&a.fields)
          && mt_enter(&a.fields, &in));
    while (mt_next(&in)) {
        n++;
    }
    CHECK_EQ(n, 2);
    CHECK_EQ(command_at(2, GROUPS, 4, NULL, 0).status, 0);
    CHECK_EQ(result(with_id(2, GROUPS, 1, 1)), MT_S_NOT_FOUND);
    CHECK_EQ(result(with_id(3, GROUPS, 1, 1)), 0);
    w = fields();
    mt_put_uint(w, 0, 2);
    mt_put_string(w, 1, "");
    CHECK_EQ(command_at(2, GROUPS, 5, field, w->n).status, 0); /* nothing shows itself */
    CHECK_EQ(result(with_id(2, GROUPS, 1, 2)), MT_S_NOT_FOUND);
    w = fields();
    mt_put_uint(w, 0, 2);
    mt_put_string(w, 1, "More than sixteen");
    CHECK_EQ(result(command_at(2, GROUPS, 0, field, w->n)), MT_S_CONSTRAINT);
    /* Who may only operate looks, and changes nothing. */
    struct mt_rule was       = mt_rules[0][0];
    mt_rules[0][0].privilege = MT_OPERATE;
    CHECK_EQ(result(with_id(3, GROUPS, 1, 1)), 0);
    CHECK_EQ(add(2, 2), -(int)MT_S_DENIED);
    CHECK_EQ(with_id(3, GROUPS, 3, 1).status, MT_S_DENIED);
    CHECK_EQ(command_at(3, GROUPS, 4, NULL, 0).status, MT_S_DENIED);
    CHECK_EQ(set_one(50), MT_S_DENIED);
    CHECK_EQ(map_one(1, 42), MT_S_DENIED);
    mt_rules[0][0] = was;
}

/* The list of what to join, and that the network is told of each change of it. */
static void addresses(void) {
    uint8_t ip[16], more[16];
    an_app();
    CHECK(!matter_group_address(0, ip));
    unsigned was = groups_told;
    set_up();
    CHECK(groups_told > was);
    CHECK(matter_group_address(0, ip) && !matter_group_address(1, more));
    CHECK(memcmp(ip, "\xff\x35\x00\x40\xfd", 5) == 0 && ip[13] == 0u && ip[14] == 0x40u
          && ip[15] == 0x01u);
    for (unsigned i = 0; i < 8u; i++) {
        CHECK_EQ(ip[5u + i], (uint8_t)(mt_apps[0].fabric >> (56u - 8u * i)));
    }
    was = groups_told;
    CHECK_EQ(command_at(2, GROUPS, 4, NULL, 0).status, 0);
    CHECK_EQ(command_at(3, GROUPS, 4, NULL, 0).status, 0);
    CHECK(matter_group_address(0, ip)); /* the hot water is in it */
    CHECK_EQ(command_at(water, GROUPS, 4, NULL, 0).status, 0);
    CHECK(!matter_group_address(0, ip) && groups_told > was);
}

static void after_a_restart(void) {
    an_app();
    set_up();
    group_write(THERMOSTAT, TARGET, 2100);
    CHECK(both_at(2100));
    struct mt_group  was     = *group_of(0);
    struct mt_keyset was_k   = *set_of(0);
    unsigned         told_of = groups_told;
    restart();
    CHECK(memcmp(&was, group_of(0), sizeof was) == 0
          && memcmp(&was_k, set_of(0), sizeof was_k) == 0);
    CHECK(groups_told > told_of);
    uint8_t ip[16];
    CHECK(matter_group_address(0, ip));
    group_write(THERMOSTAT, TARGET, 2200); /* also before the app connects */
    CHECK(both_at(2200));
    CHECK(connect(true));
    /* A record of another length or version is none, and the app is gone with it. */
    records[0][0].n--;
    restart();
    CHECK_EQ(matter_apps_count(), 0);
    CHECK_EQ(set_of(0)->id, 0);
}

/* What has its answer is kept, whenever the power goes; and without storage it is an error. */
static void power_cut(void) {
    unsigned kept = 0;
    for (unsigned k = 0; k < 3u; k++) {
        an_app();
        CHECK_EQ(set_one(42), 0);
        CHECK_EQ(map_one(GROUP, 42), 0);
        busy    = 2;
        budget  = k;
        int got = add(2, GROUP);
        budget  = UINT32_MAX;
        busy    = 0;
        restart();
        CHECK_EQ(matter_apps_count(), 1);
        bool is = group_of(0)->members != 0u;
        CHECK(got != 0 || is);
        kept += is;
    }
    CHECK(kept > 0u && kept < 3u);
    /* The same for the map, which is written and not a command. */
    for (unsigned k = 0; k < 3u; k++) {
        an_app();
        CHECK_EQ(set_one(42), 0);
        busy         = 2;
        budget       = k;
        unsigned got = map_one(GROUP, 42);
        budget       = UINT32_MAX;
        busy         = 0;
        restart();
        CHECK(got != 0u || group_of(0)->set == 42u);
        CHECK(got == 0u || k < 2u);
    }
    an_app();
    busy   = 2;
    budget = 0;
    CHECK(set_one(42) != 0u);
    CHECK(map_one(GROUP, 42) != 0u);
    budget = UINT32_MAX;
    busy   = 0;
}

/* A zone that goes leaves its groups, so that the next one in its place is in none. */
static void gone_zone(void) {
    an_app();
    set_up();
    CHECK(home_do("gone 2"));
    settle();
    CHECK_EQ(group_of(0)->members, 1u << 16 | 1u);
    CHECK(home_do("zone 4 Attic") && home_do("valve 4 4"));
    settle();
    int16_t was = zone(4)->target_c100;
    group_write(THERMOSTAT, TARGET, 2350);
    CHECK_EQ(zone(1)->target_c100, 2350);
    CHECK_EQ(zone(4)->target_c100, was);
    restart();
    CHECK_EQ(group_of(0)->members, 1u << 16 | 1u);
}

/* Two apps, each with its group of the same number. */
static void two_apps(void) {
    an_app();
    set_up();
    pair_another(1111, 1);
    CHECK_EQ(set_one(42), 0);
    CHECK_EQ(map_one(GROUP, 42), 0);
    CHECK_EQ(add(3, GROUP), 0);
    CHECK_EQ(rule_for_group(MT_OPERATE, GROUP, 0), 0);
    uint8_t a[16], b[16];
    CHECK(matter_group_address(0, a)
          && matter_group_address(1, b)); /* of the same network number here */
    sender_is(OURS, 1);
    int16_t was = zone(1)->target_c100;
    group_write(THERMOSTAT, TARGET, 2250);
    CHECK_EQ(zone(1)->target_c100, was); /* it is in the first app's group only */
    CHECK_EQ(zone(2)->target_c100, 2250);
    /* All are told, or only an app's own if it asks for those. */
    facts_n = 0;
    CHECK(read_all(0, KEYS, 1) != 0u);
    CHECK_EQ(fact(0, KEYS, 1)->items, 2);
    for (uint16_t id = 0; id < 2u; id++) {
        struct mt_session who = {.state = MT_CASE, .app = 1};
        struct mt_writer  out;
        uint8_t           text[200];
        mt_writer_init(&out, text, sizeof text);
        const struct mt_ask ask = {.session = &who, .own_only = true, .w = &out};
        CHECK_EQ(mt_keys(&ask, id, MT_ANON, 0), MT_S_OK);
        CHECK_EQ(mt_keys(&ask, id, MT_ANON, 1), MT_S_END);
    }
    /* The two bytes that say which key it is can be the same for two apps. Here the first app's
     * key set says it has the second's: the second still gets its message, hidden or not. */
    set_of(0)->hash[0] = set_of(1)->hash[0];
    group_write(THERMOSTAT, TARGET, 2150);
    CHECK_EQ(zone(2)->target_c100, 2150);
    from.security = 0x80;
    group_write(THERMOSTAT, TARGET, 2050);
    CHECK_EQ(zone(2)->target_c100, 2050);
    from.security = 0;
    /* The app goes, and with it its groups. */
    be(0);
    struct mt_writer *w = fields();
    mt_put_uint(w, 0, mt_apps[1].index);
    CHECK_EQ(result(command(0x3E, 10, field, w->n)), 0);
    unsigned n = home_sent;
    group_write(THERMOSTAT, TARGET, 1950);
    CHECK_EQ(home_sent, n);
    now += 5000;
    settle();
    CHECK_EQ(set_of(1)->id, 0);
    CHECK(!matter_group_address(1, b));
}

/* Two apps have all that one can have, and a third one is told that there is no room. All of it
 * is there after a restart, each app with its own. */
static void full_tables(void) {
    an_app();
    pair_another(1111, 1);
    be(0);
    pair_another(2222, 2);
    const uint16_t map[4][2] = {{1, 42}, {2, 43}, {3, 42}, {4, 43}};
    for (unsigned a = 0; a < 2u; a++) {
        be(a);
        CHECK_EQ(set_write((struct set){.id = 42, .n = 3, .from = {1, 2, 3}}), 0);
        CHECK_EQ(set_write((struct set){.id = 43, .n = 3, .from = {4, 5, 6}}), 0);
        CHECK_EQ(set_one(44), MT_S_EXHAUSTED);
        CHECK_EQ(map_write(4, map), 0);
        CHECK_EQ(map_one(5, 42), 0); /* in place of the four */
        CHECK_EQ(map_write(4, map), 0);
        for (unsigned g = 1; g <= 4u; g++) {
            CHECK_EQ(add(2u + a, g), 0);
        }
        CHECK_EQ(rule_for_group(MT_OPERATE, 1, 0), 0);
        for (unsigned g = 2; g <= 4u; g++) {
            mt_rules[a][1].subjects[g - 1u] = g;
        }
        mt_keep_app((uint8_t)a);
        settle();
    }
    be(2);
    CHECK_EQ(set_one(42), MT_S_EXHAUSTED);
    CHECK_EQ(map_one(1, 42), MT_S_EXHAUSTED);
    CHECK_EQ(mt_groups[0].id != 0u && mt_groups[MT_GROUP_ROWS - 1u].id != 0u, 1);
    for (unsigned round = 0; round < 2u; round++) {
        for (unsigned a = 0; a < 2u; a++) {
            sender_is(0x700u + round, a);
            from.epoch = epoch[2];
            for (unsigned g = 1; g <= 4u; g++) {
                from.group    = (uint16_t)g;
                int16_t other = zone(2u - a)->target_c100;
                int     to    = (int)(1500u + 100u * a + 10u * g + round);
                to -= to % 10;
                group_write(THERMOSTAT, TARGET, to);
                CHECK_EQ(zone(1u + a)->target_c100, to);
                CHECK_EQ(zone(2u - a)->target_c100, other);
            }
        }
        restart();
        CHECK_EQ(matter_apps_count(), 3);
    }
    /* One goes, and the third one has its zone. */
    be(0);
    CHECK(connect(true));
    struct mt_writer *w = fields();
    mt_put_uint(w, 0, mt_apps[1].index);
    CHECK_EQ(result(command(0x3E, 10, field, w->n)), 0);
    now += 5000;
    settle();
    be(2);
    CHECK(connect(true));
    CHECK_EQ(set_one(42), 0);
    CHECK_EQ(map_one(1, 42), 0);
    CHECK_EQ(add(3, 1), 0);
    be(0); /* the first one's are as they were */
    unsigned n = 0;
    for (unsigned i = 0; i < MT_GROUP_ROWS; i++) {
        n += mt_groups[i].app == 0u && mt_groups[i].members == 1u;
    }
    CHECK_EQ(n, 4);
    /* A record of a wrong length is none, and one with more keys than there can be. Whose its
     * rows are is not taken from it. */
    static uint8_t whole[sizeof records];
    uint8_t       *rec = records[0][0].p, *end = rec + records[0][0].n;
    end[-2 * (int)sizeof(struct mt_keyset) + (int)offsetof(struct mt_keyset, app)] = 2;
    end[-2 * (int)sizeof(struct mt_keyset) - 1]                                    = 2;
    restart();
    CHECK_EQ(matter_apps_count(), 2);
    for (unsigned a = 0, k = 0; a < 3u; a++, k = 0) {
        n = 0;
        for (unsigned i = 0; i < MT_GROUP_ROWS; i++) {
            n += mt_groups[i].app == a && mt_groups[i].id != 0u;
            k += i < MT_KEYSET_ROWS && mt_keysets[i].app == a && mt_keysets[i].id != 0u;
        }
        CHECK_EQ(n, a == 0u ? 4 : a == 2u ? 1 : 0);
        CHECK_EQ(k, a == 0u ? 2 : a == 2u ? 1 : 0);
    }
    /* What one takes away is its own. */
    be(0);
    CHECK(connect(true));
    CHECK_EQ(with_id(0, KEYS, 3, 42).status, 0);
    n = 0;
    for (unsigned i = 0; i < MT_GROUP_ROWS; i++) {
        n += mt_groups[i].app == 2u && mt_groups[i].set == 42u;
    }
    CHECK_EQ(n, 1);
    CHECK_EQ(set_one(42), 0);
    memcpy(whole, records, sizeof records);
    CHECK_EQ(records[0][0].p[2], 2);
    records[0][0].p[2] = 3;
    records[0][0].n += sizeof(struct mt_keyset);
    restart();
    CHECK_EQ(matter_apps_count(), 1);
    for (unsigned less = 1; less < 8u; less++) {
        memcpy(records, whole, sizeof records);
        records[0][0].n -= less;
        restart();
        CHECK_EQ(matter_apps_count(), 1);
    }
}

/* While a long read is being answered a message to a group waits its turn, as nobody sends it
 * again. There are four places. A fifth one is lost, and so is one that is of no key here. */
static void while_others_talk(void) {
    an_app();
    set_up();
    unsigned was = home_sent;
    from.silent  = true;
    for (unsigned i = 0; i < 6u; i++) {
        group_write(THERMOSTAT, TARGET, 2100 + 50 * (int)i);
    }
    settle();
    CHECK_EQ(home_sent, was + 10u); /* one at work and four that wait, for two zones */
    CHECK(both_at(2300));
}

/* Somebody presses a button four times while an app connects, when the bridge works for more than a
 * second on one message. Whenever that is, each press counts, once, also if the network brings it
 * twice. */
static void four_presses(void) {
    from.silent = true;
    for (unsigned i = 0; i < 4u; i++) {
        group_warmer(1);
        (void)matter_receive(&us, gm, gm_n);
    }
    from.silent = false;
}
static void while_one_connects(void) {
    an_app();
    set_up();
    for (unsigned pass = 0; pass < 16u; pass++) {
        CHECK(home_do("target 1 1000") && home_do("target 2 1000"));
        owner_does  = four_presses;
        owner_after = pass;
        CHECK(connect(true));
        settle();
        CHECK(owner_does == NULL);
        CHECK(both_at(1040));
        now += 20000;
        settle();
    }
}

/* Five at once, and the network brings each of them twice. */
static void each_twice(void) {
    an_app();
    set_up();
    CHECK(home_do("target 1 1000") && home_do("target 2 1000"));
    from.silent = true;
    for (unsigned i = 0; i < 5u; i++) {
        group_warmer(1);
        (void)matter_receive(&us, gm, gm_n);
    }
    from.silent = false;
    settle();
    CHECK(both_at(1050));
}

/* What apps ask for has one place, so that three are left for messages to a group. */
static void one_place_for_requests(void) {
    an_app();
    set_up();
    CHECK(home_do("target 1 1000") && home_do("target 2 1000"));
    unsigned was = home_sent;
    names        = 5;
    keep_busy();
    deaf = hasty = from.silent = true;
    (void)write_int(2, THERMOSTAT, TARGET, 1700);
    CHECK(message_n > 64u && matter_receive(&us, message, message_n)); /* it is kept, once */
    (void)write_int(2, THERMOSTAT, TARGET, 1800);
    CHECK(!matter_receive(&us, message, message_n));
    for (unsigned i = 0; i < 3u; i++) {
        group_write(THERMOSTAT, TARGET, 1900 + 10 * (int)i);
    }
    deaf = hasty = from.silent = false;
    settle();
    CHECK_EQ(home_sent - was, 1u + 3u * 2u);
    CHECK(both_at(1920));
    names = 0;
}

/* Four senders for each app. A fifth is not heard, as another one's old messages would work again
 * if it took its place. */
static void many_senders(void) {
    static uint8_t old_ones[8][200];
    size_t         old_n_of[8];
    an_app();
    set_up();
    pair_another(1111, 1);
    CHECK_EQ(set_one(42), 0);
    CHECK_EQ(map_one(GROUP, 42), 0);
    CHECK_EQ(add(3, GROUP), 0);
    CHECK_EQ(rule_for_group(MT_OPERATE, GROUP, 0), 0);
    for (unsigned a = 0; a < 2u; a++) {
        sender_is(0, a);
        for (unsigned i = 0; a == 0u && i < 9u; i++) { /* none of the other app's places */
            from.node = 0x100u + (i < 4u ? i : 0x200u + i);
            from.ctr  = 100;
            group_write(THERMOSTAT, TARGET, 1500 + 50 * (int)i);
            CHECK_EQ(zone(2)->target_c100, 1500 + 50 * (int)(i < 4u ? i : 3u));
        }
        for (unsigned i = 0; i < 4u; i++) {
            from.node = 0x100u + i;
            from.ctr  = 500;
            group_write(THERMOSTAT, TARGET, 2000 + 50 * (int)i);
            CHECK_EQ(zone(2)->target_c100, 2000 + 50 * (int)i);
            memcpy(old_ones[4u * a + i], gm, gm_n);
            old_n_of[4u * a + i] = gm_n;
        }
    }
    unsigned was = home_sent;
    for (unsigned i = 0; i < 12u; i++) {
        from.node = 0x200u + i;
        group_write(THERMOSTAT, TARGET, 2300);
    }
    for (unsigned round = 0; round < 3u; round++) {
        for (unsigned i = 0; i < 8u; i++) {
            memcpy(gm, old_ones[i], old_n_of[i]);
            gm_n = old_n_of[i];
            again();
        }
    }
    CHECK_EQ(home_sent, was);
    from.node = 0x102; /* one of the four */
    from.ctr  = 501;
    group_write(THERMOSTAT, TARGET, 2300);
    CHECK_EQ(zone(2)->target_c100, 2300);
    /* An app that comes in the place of one that went begins with none. */
    be(0);
    struct mt_writer *w = fields();
    mt_put_uint(w, 0, mt_apps[1].index);
    CHECK_EQ(result(command(0x3E, 10, field, w->n)), 0);
    now += 5000;
    settle();
    pair_another(2222, 2);
    CHECK_EQ(set_one(42), 0);
    CHECK_EQ(map_one(GROUP, 42), 0);
    CHECK_EQ(add(3, GROUP), 0);
    CHECK_EQ(rule_for_group(MT_OPERATE, GROUP, 0), 0);
    sender_is(0x300, 1);
    group_write(THERMOSTAT, TARGET, 1950);
    CHECK_EQ(zone(2)->target_c100, 1950);
}

/* Taking the keys away and giving them back does not make old messages new. */
static void same_keys_again(void) {
    an_app();
    set_up();
    group_write(THERMOSTAT, TARGET, 2100);
    CHECK(both_at(2100));
    CHECK_EQ(with_id(0, KEYS, 3, 42).status, 0);
    CHECK_EQ(set_one(42), 0);
    CHECK_EQ(map_one(GROUP, 42), 0);
    unsigned was = home_sent;
    again();
    CHECK_EQ(home_sent, was);
    group_write(THERMOSTAT, TARGET, 2200);
    CHECK(both_at(2200));
}

/* What an app asks for while another message is being worked on waits too, whatever its head names.
 * So does a message to a group, and neither keeps the other out. With no place left, the one to a
 * group takes that of the other, as the app sends its own again. */
static void request_while_busy(void) {
    static const uint8_t heads[] = {0, 1, 4, 5};
    enum { ALONE, AFTER_GROUP, BEFORE_GROUP, BEFORE_FOUR, AFTER_SHORT, WAYS };
    an_app();
    set_up();
    for (unsigned i = 0; i < WAYS * sizeof heads; i++) {
        unsigned way = i / sizeof heads;
        int      to  = 1800 + 10 * (int)i;
        CHECK(home_do("target 1 1000") && home_do("target 2 1000"));
        names = heads[i % sizeof heads];
        keep_busy();
        from.silent = true;
        if (way == AFTER_GROUP) {
            group_write(THERMOSTAT, TARGET, 2300);
        }
        deaf = hasty = true;
        if (way == AFTER_SHORT) { /* which has places of its own, and leaves the long one */
            uint8_t head = names;
            names        = 0;
            (void)write_int(2, THERMOSTAT, TARGET, 1700);
            names = head;
        }
        (void)write_int(2, THERMOSTAT, TARGET, to);
        CHECK_EQ(zone(1)->target_c100, 1000);
        deaf = hasty  = false;
        unsigned more = way == BEFORE_GROUP ? 1u : way == BEFORE_FOUR ? 4u : 0u, was = home_sent;
        for (unsigned k = more; k-- > 0u;) {
            group_write(THERMOSTAT, TARGET, 2300 + 10 * (int)k);
        }
        from.silent = false;
        settle();
        /* The last one stays. A short one has a place of its own, and is worked on first. */
        CHECK_EQ(zone(1)->target_c100, more != 0u ? 2300 : to);
        if (more != 0u) { /* two zones for each, and the app's own */
            CHECK_EQ(home_sent - was, 2u * more + (way == BEFORE_GROUP || names == 0u));
        }
        CHECK_EQ(zone(2)->target_c100, way == ALONE || way == AFTER_SHORT ? 1000 : 2300);
        names = 0;
        now += 40000;
        settle();
    }
}

static unsigned acks; /* on their own */
static void     count_acks(bool mdns, const uint8_t *data, size_t n) {
    (void)data;
    acks += !mdns && n == 34u;
}
/* An app that reads a lot says after each part that it wants the next one. That is heard at once,
 * also while the bridge is busy and both places for short messages are taken. */
static void more_while_busy(void) {
    static const uint8_t no_more[] = {0x15, 0x24, 0, 1, 0x24, 0xFF, 12, 0x18};
    size_t               op;
    sees = count_acks;
    an_app();
    pair_another(1111, 1);
    be(0);
    CHECK(read_begin(MT_ANY_EP, MT_ANY, MT_ANY, &op) != NULL);
    struct mt_read *k = mt_reads;
    while (k->exch == NULL) {
        k++;
    }
    for (unsigned i = 0; i < 4u; i++) {
        uint8_t spot = k->spot, cluster = k->cluster, attribute = k->attribute;
        CHECK(!k->ready && !k->done);
        keep_busy();
        deaf = hasty = true;
        be(1);
        (void)say(true, false, 1, 1, all_right, sizeof all_right, &op); /* of nothing any more */
        (void)say(true, false, 1, 1, all_right, sizeof all_right, &op);
        be(0);
        unsigned was = acks;
        if (i == 3u) {
            (void)say(true, false, 1, 1, no_more, sizeof no_more, &op);
            CHECK(!k->ready); /* any other word takes its turn, or comes again */
            CHECK_EQ(acks, was);
        }
        (void)say(true, false, 1, 1, all_right, sizeof all_right, &op);
        CHECK(k->ready);
        CHECK_EQ(acks, was + 1u); /* the app hears that it need not say it again */
        k->ready = false;
        CHECK(!matter_receive(&us, message, message_n)); /* and once is all it counts */
        CHECK(!k->ready);
        k->ready = true;
        deaf = hasty = false;
        settle();
        CHECK(k->exch != NULL
              && (k->spot != spot || k->cluster != cluster || k->attribute != attribute));
        app.theirs = mt_sessions[k->exch->session].tx_ctr - 1u;
    }
    sees = NULL;
}

/* Somebody moves a slider while the bridge is busy: the last target stays. A third short message
 * is not kept, and the app sends it again: here at once when the bridge is free. */
static void slider_while_busy(void) {
    an_app();
    set_up();
    for (unsigned i = 0; i < 300u; i++) { /* the count of what came goes round */
        unsigned way = i % 4u, last = way == 3u ? 1900 : 2000;
        CHECK(home_do("target 1 1000"));
        keep_busy();
        deaf = hasty = from.silent = true;
        if (way == 2u) {
            group_write(THERMOSTAT, TARGET, 2100);
        } else {
            names = way == 1u ? 5 : 0;
            (void)write_int(2, THERMOSTAT, TARGET, 2100);
            names = 0;
        }
        (void)write_int(2, THERMOSTAT, TARGET, 2000);
        if (way == 3u) {
            (void)write_int(2, THERMOSTAT, TARGET, 1900);
        }
        hasty = from.silent = false;
        settle();
        if (way == 3u) {
            (void)matter_receive(&us, message, message_n);
            settle();
        }
        deaf = false;
        /* The answers wait for the app's word, and it has gone. So the third has to wait for them.
         */
        for (unsigned k = 0; k < 12u; k++) {
            now += 10000;
            settle();
        }
        CHECK_EQ(zone(1)->target_c100, last);
    }
}

/* The power went when one app's new rows were written, and not yet that another one had given them
 * up. There are more groups in the records than places: the last app loses its groups, and
 * keeps its keys. */
static void more_than_places(void) {
    const uint16_t map[4][2] = {{1, 42}, {2, 42}, {3, 42}, {4, 42}};
    an_app();
    pair_another(1111, 1);
    be(0);
    pair_another(2222, 2);
    static uint8_t old[sizeof records[1]];
    for (unsigned a = 1; a < 3u; a++) {
        be(a);
        CHECK_EQ(set_one(42), 0);
        CHECK_EQ(map_write(4, map), 0);
    }
    memcpy(old, &records[1], sizeof old);
    be(1);
    CHECK(connect(true));
    CHECK_EQ(map_write(0, NULL), 0);
    be(0);
    CHECK(connect(true));
    CHECK_EQ(set_one(42), 0);
    CHECK_EQ(map_write(4, map), 0);
    memcpy(&records[1], old, sizeof old);
    struct mt_keyset was = *set_of(2);
    restart();
    CHECK_EQ(matter_apps_count(), 3);
    CHECK(group_of(0)->id != 0u && group_of(1)->id != 0u && group_of(2)->id == 0u);
    CHECK(memcmp(&was, set_of(2), sizeof was) == 0);
}

/* Forged messages that name a key which is here, and old ones, take the place of no real one. */
static void forged_while_busy(void) {
    uint8_t old_one[200], forged[200];
    an_app();
    set_up();
    group_write(THERMOSTAT, TARGET, 1700);
    const size_t n = gm_n;
    memcpy(old_one, gm, n);
    memcpy(forged, gm, n);
    forged[n - 1u] ^= 1u;
    forged[4] ^= 0x40u;
    for (unsigned i = 0; i < 20u; i++) {
        from.silent = true;
        group_warmer(1); /* it is being worked on */
        for (unsigned k = 0; k < 3u; k++) {
            CHECK(!matter_receive(&us, forged, n));
            CHECK(!matter_receive(&us, old_one, n));
        }
        group_write(THERMOSTAT, TARGET, 1800 + 10 * (int)i);
        from.silent = false;
        settle();
        CHECK(both_at(1800 + 10 * (int)i));
    }
}

/* An app that changes its groups without end wears nothing out, and is told to wait. */
static void not_without_end(void) {
    an_app();
    set_up();
    unsigned n = 0;
    while (n < 400u && take_out(2, GROUP) == 0 && add(2, GROUP) == 0) {
        n++;
    }
    CHECK(n > 40u && n < 61u);
    CHECK(map_one(GROUP, 42) == MT_S_BUSY
          && set_write((struct set){.id = 42, .n = 2, .from = {1, 2}}) == MT_S_BUSY);
    group_write(THERMOSTAT, TARGET, 2100); /* what there is still works */
    CHECK_EQ(zone(2)->target_c100, 2100);
    now += 11u * 60000u;
    settle();
    CHECK(connect(true));
    CHECK_EQ(add(2, GROUP), 0);
}

#ifndef GROUP_IN_ANOTHER
#define T(name) {#name, name}
static const struct {
    const char *name;
    void (*run)(void);
} tests[] = {
    T(known_values),     T(to_all_zones),
    T(full_house),       T(only_by_a_rule),
    T(nothing_else),     T(once_only),
    T(proven),           T(hidden),
    T(new_keys),         T(sets),
    T(another_set),      T(addresses),
    T(maps_and_members), T(after_a_restart),
    T(power_cut),        T(gone_zone),
    T(two_apps),         T(while_others_talk),
    T(many_senders),     T(request_while_busy),
    T(full_tables),      T(slider_while_busy),
    T(more_while_busy),  T(more_than_places),
    T(same_keys_again),  T(forged_while_busy),
    T(not_without_end),  T(while_one_connects),
    T(each_twice),       T(one_place_for_requests),
};

int main(int argc, char **argv) {
    int bad = 0;
    for (unsigned i = 0; i < sizeof tests / sizeof tests[0]; i++) {
        if (argc > 1 && strncmp(argv[1], tests[i].name, strlen(argv[1])) != 0) {
            continue;
        }
        fflush(stdout);
        pid_t p = fork();
        if (p == 0) {
            alarm(90);
            remember();
            matter_init(now);
            tests[i].run();
            fflush(stdout);
            _exit(TEST_REPORT(tests[i].name) != 0);
        }
        int status = 1;
        (void)waitpid(p, &status, 0);
        bad += status != 0;
    }
    return bad;
}
#endif
