/* Attacks on Matter, from the security review of step M7: what an app that was removed, one
 * that is only a guest, and anyone else on the home network try. Each test runs in a process
 * of its own, so that one does not disturb the next: test_matter_attacks [name's start]. */
#define MATTER_MAIN matter_main
#include "test_matter.c"

static const struct matter_addr evil = {{0xfe, 0x80, [15] = 0x66}, 40000};
static const struct matter_addr far  = {{0x20, 0x01, 0x0d, 0xb8, [15] = 0x77}, 40000};

/* An unencrypted message of someone who is not paired. */
static uint32_t evil_ctr = 1;
static size_t
plain(uint8_t *m, uint64_t source, uint16_t exch, uint8_t op, const uint8_t *p, size_t n) {
    memset(m, 0, 26);
    m[0] = 4;
    put_le(m + 4, evil_ctr++, 4);
    put_le(m + 8, source, 8);
    m[16] = 5; /* it begins, and wants an answer */
    m[17] = op;
    put_le(m + 18, exch, 2);
    memcpy(m + 22, p, n);
    return 22u + n;
}
/* 9 bytes that are nothing. */
static const uint8_t junk[9] = {0xF0, 0, 0, 0, 1, 2, 3, 4, 5};

/* The bridge on a busy network: before each pass there is another datagram. */
static void flooded(unsigned passes, uint32_t ms_each) {
    for (unsigned i = 0; i < passes; i++) {
        (void)matter_receive(&evil, junk, sizeof junk);
        (void)matter_poll(now);
        now += ms_each;
    }
}
static int remove_index(unsigned index) {
    uint8_t          m[8];
    struct mt_writer w;
    mt_writer_init(&w, m, sizeof m);
    mt_put_uint(&w, 0, index);
    return result(command(0x3E, 10, m, w.n));
}
static void one_app(void) {
    start_anew();
    crowd_at = 0;
    window_open();
    pair_and_connect();
}
static void two_apps(void) {
    one_app();
    pair_another(1111, 1);
}

/* A1. An app that was removed by another one does nothing from then on. */
static void a1_removed_acts_no_more(void) {
    two_apps();
    unsigned index = mt_apps[1].index;
    be(0);
    CHECK_EQ(remove_index(index), 0);
    unsigned was = home_sent;
    be(1);
    CHECK(write_int(2, THERMOSTAT, TARGET, 2450) != 0u);
    CHECK_EQ(home_sent, was);
}
/* Nor does it connect once more. */
static void a3_removed_does_not_connect(void) {
    two_apps();
    unsigned index = mt_apps[1].index;
    be(0);
    CHECK_EQ(remove_index(index), 0);
    be(1);
    CHECK(!connect(true));
    CHECK_EQ(matter_apps_count(), 2); /* its two seconds are not over */
}
/* A2. Also if it keeps the bridge busy. */
static void a2_nor_while_it_floods(void) {
    two_apps();
    unsigned index = mt_apps[1].index;
    be(0);
    CHECK_EQ(remove_index(index), 0);
    flooded(60000, 1); /* a minute */
    CHECK_EQ(matter_apps_count(), 1);
    be(1);
    unsigned was = home_sent;
    deaf         = true;
    (void)write_int(2, THERMOSTAT, TARGET, 2450);
    deaf = false;
    CHECK_EQ(home_sent, was);
}
/* B1. A window shuts in time, also while someone sends nonsense. */
static void b1_window_shuts_in_a_flood(void) {
    start_anew();
    window_open();
    flooded(100000, 10);
    CHECK(!matter_window_is_open());
}
/* B2. So does a pairing that is not finished. */
static void b2_pairing_ends_in_a_flood(void) {
    start_anew();
    window_open();
    new_app();
    CHECK(pase(code_of(code_text)));
    CHECK_EQ(arm(60), 0);
    flooded(120000, 1);
    CHECK(!mt_failsafe.armed);
}
/* B3. Apps still hear of changes. */
static void b3_reports_in_a_flood(void) {
    one_app();
    CHECK(subscribe(60) != 0u);
    CHECK(home_do("temp 1 2110"));
    unsigned n = news.count;
    flooded(30000, 1);
    CHECK(news.count > n);
}
/* C1. The window that an app opened goes with it, whoever removes it. */
static void c1_window_goes_with_its_app(void) {
    two_apps();
    unsigned index = mt_apps[1].index;
    be(1);
    size_t n = window_fields(7654321, 900, 97, 1000);
    CHECK_EQ(command_timed(0x3C, 0, window_buf, n).status, 0);
    be(0);
    CHECK_EQ(remove_index(index), 0);
    now += 3000;
    settle();
    CHECK_EQ(matter_apps_count(), 1);
    CHECK(!matter_window_is_open());
    be(2);
    new_app();
    CHECK(!pase(7654321));
    if (mt_failsafe.armed) {
        CHECK_EQ(arm(60), 0);
        CHECK(attest_and_request());
        CHECK_EQ(result(certificates_give(true)), 0);
        CHECK(connect(true));
        CHECK_EQ(result(command(0x30, 4, NULL, 0)), 0);
    }
}
/* C2. Nor does someone finish who has begun to pair with its code. */
static void c2_pairing_goes_with_its_window(void) {
    for (unsigned by = 0; by < 2u; by++) { /* removed by an app, and by the one that pairs */
        two_apps();
        unsigned index = mt_apps[1].index;
        be(1);
        size_t n = window_fields(7654321, 900, 97, 1000);
        CHECK_EQ(command_timed(0x3C, 0, window_buf, n).status, 0);
        be(2);
        new_app();
        CHECK(pase(7654321));
        CHECK_EQ(arm(60), 0);
        be(by == 0u ? 0 : 2);
        CHECK_EQ(remove_index(index), 0);
        CHECK(by != 0u || !mt_failsafe.armed);
        now += 3000;
        settle();
        CHECK(!mt_failsafe.armed && !matter_window_is_open());
        CHECK_EQ(matter_apps_count(), 1);
    }
}
/* D. Whoever only has the code does not control the home for good. */
static void d_setup_connection_ends(void) {
    start_anew();
    page = bridge_apps_get();
    page_open();
    new_app();
    CHECK(pase(code_of(code_text)));
    for (unsigned i = 0; i < 100u && arm(900) == 0; i++) {
        now += 800000; /* 22 hours in all */
        settle();
    }
    unsigned was = home_sent;
    CHECK(write_int(2, THERMOSTAT, TARGET, 2450) != 0u);
    CHECK_EQ(home_sent, was);
    CHECK(!mt_failsafe.armed);
    /* And while it goes on, with no window to see, the owner can end it either way. */
    for (unsigned stop = 0; stop < 2u; stop++) {
        page_open();
        new_app();
        now += 800000;
        settle();
        CHECK(pase(code_of(code_text)));
        CHECK_EQ(arm(600), 0);
        CHECK_EQ(page->window_open(), BRIDGE_BUSY);
        now += 200000;
        settle();
        CHECK(mt_failsafe.armed);
        CHECK_EQ(page_left(), 0);
        if (stop != 0u) {
            page->window_close();
        } else {
            CHECK_EQ(page->window_open(), BRIDGE_OK);
        }
        settle();
        CHECK(!mt_failsafe.armed);
        CHECK(stop != 0u || page_left() != 0u);
        CHECK(write_int(2, THERMOSTAT, TARGET, 2450) != 0u);
        CHECK_EQ(home_sent, was);
        page->window_close();
        settle();
    }
}
/* E1. A pairing is of the one that armed it. */
static void e1_pairing_is_ones_own(void) {
    two_apps();
    be(0);
    CHECK_EQ(command_timed(0x3C, 0, window_buf, window_fields(4242, 900, 97, 1000)).status, 0);
    be(2);
    new_app();
    CHECK(pase(4242));
    CHECK_EQ(arm(60), 0);
    CHECK(attest_and_request());
    uint8_t key[MT_PRIV];
    memcpy(key, mt_failsafe.key, sizeof key);
    /* An app that is there already asks for a key in the middle of it. */
    be(1);
    uint8_t          m[40], nonce[32] = {1};
    struct mt_writer w;
    mt_writer_init(&w, m, sizeof m);
    mt_put_bytes(&w, 0, nonce, 32);
    CHECK(command(0x3E, 4, m, w.n).status != 0u);
    CHECK_MEM(mt_failsafe.key, key, sizeof key);
    be(2);
    CHECK_EQ(result(certificates_give(true)), 0);
}
/* E2. An app that the owner removes while it pairs a second one over its own
 * connection takes that one along. */
static void e2_second_self_goes_too(void) {
    one_app();
    page        = bridge_apps_get();
    uint16_t id = page_id(0);
    CHECK_EQ(arm(600), 0);
    struct app old = app;
    /* the second one's certificates, over the first one's connection */
    struct app next;
    new_app();
    next = app;
    app  = old;
    memcpy(app.root, next.root, sizeof app.root);
    memcpy(app.root_pub, next.root_pub, sizeof app.root_pub);
    memcpy(app.rcac, next.rcac, sizeof app.rcac);
    app.rcac_n = next.rcac_n;
    memcpy(app.ipk, next.ipk, sizeof app.ipk);
    CHECK(attest_and_request());
    int added = result(certificates_give(true));
    CHECK_EQ(added, 0);
    CHECK_EQ(page->remove(id), BRIDGE_OK);
    settle();
    CHECK_EQ(page_count(), 0);
    app           = next;
    app.plain_ctr = old.plain_ctr + 100u;
    CHECK(!connect(true));
}
/* The app sends its message again and again. How long until it is let in, in ms. */
static bool our_turn(void) {
    return mt_shake.next != 0u && mt_shake.peer == 0x1122334455667788u;
}
static uint32_t turn_after(bool again, uint8_t *m, size_t n) {
    uint8_t  mine[MATTER_MTU];
    size_t   mine_n = message_n;
    uint32_t t      = now;
    memcpy(mine, message, mine_n);
    while (!our_turn() && now - t < 300000u) {
        now += 1000;
        settle();
        if (again) { /* the other one too, with a new number each time */
            put_le(m + 4, evil_ctr++, 4);
            put_le(m + 18, evil_ctr, 2);
            (void)matter_receive(&evil, m, n);
            settle();
        }
        (void)matter_receive(&us, mine, mine_n);
        settle();
    }
    return now - t;
}
/* F1. One datagram of someone who is not paired does not keep an app out. */
static void f1_bad_sigma1_holds_nothing(void) {
    for (unsigned again = 0; again < 2u; again++) {
        one_app();
        uint8_t m[100];
        size_t  n = plain(m, 0x6666, 77, MT_OP_SIGMA1, (const uint8_t *)"\x15\x18", 2);
        CHECK(matter_receive(&evil, m, n));
        settle();
        deaf = true;
        (void)connect(true);
        deaf       = false;
        uint32_t t = turn_after(again != 0u, m, n);
        CHECK(t < 5000u);
    }
}
/* F4. The same with an app's own first message, heard on the network. Not to be had
 * for less than a listener, and the standard has no remedy: for the numbers. */
static size_t plain_again(uint8_t *m, size_t n) {
    put_le(m + 4, evil_ctr++, 4);
    put_le(m + 18, evil_ctr, 2);
    return n;
}
static void f4_sigma1_heard_and_repeated(void) {
    one_app();
    deaf = true;
    (void)connect(true);
    deaf = false;
    uint8_t m[MATTER_MTU];
    size_t  n = 0;
    now += 60000;
    settle();
    deaf = true;
    (void)connect(true); /* message[] now has the acknowledgement's predecessor */
    deaf = false;
    n    = message_n;
    memcpy(m, message, n);
    now += 60000;
    settle();
    put_le(m + 8, 0x6666, 8);
    put_le(m + 4, 1, 4);
    unsigned before = sent_count;
    CHECK(matter_receive(&evil, m, n));
    for (unsigned i = 0; i < 400u; i++) {
        settle();
        now += 100;
    }
    CHECK(sent_count - before <= 5u);
    /* Sent every second, it still does not keep an app out. */
    CHECK(matter_receive(&evil, m, plain_again(m, n)));
    settle();
    deaf = true;
    (void)connect(true);
    deaf = false;
    CHECK(turn_after(true, m, n) < 6000u);
}
/* F2. The bridge does not say more than it is asked, to an address that anyone can
 * pretend to have. */
static void f2_reflection(void) {
    one_app();
    now += 60000;
    settle();
    uint8_t  m[100];
    size_t   n      = plain(m, 0x6666, 77, MT_OP_SIGMA1, (const uint8_t *)"\x15\x18", 2);
    unsigned before = sent_count;
    CHECK(matter_receive(&far, m, n));
    for (unsigned i = 0; i < 300u; i++) {
        settle();
        now += 100;
    }
    CHECK(sent_count - before <= 1u);
}
/* F3. With the window open, one request holds it. */
static void f3_silent_one_gives_way(void) {
    start_anew();
    window_open();
    struct mt_writer w;
    uint8_t          b[80], m[120], r[32] = {9};
    mt_writer_init(&w, b, sizeof b);
    mt_put_start(&w, MT_ANON, MT_STRUCT);
    mt_put_bytes(&w, 1, r, 32);
    mt_put_uint(&w, 2, 7);
    mt_put_uint(&w, 3, 0);
    mt_put_bool(&w, 4, false);
    mt_put_end(&w);
    size_t n = plain(m, 0x6666, 78, MT_OP_PBKDF_REQ, b, w.n);
    CHECK(matter_receive(&evil, m, n));
    settle();
    new_app();
    deaf = true;
    (void)pase(code_of(code_text));
    deaf       = false;
    uint32_t t = turn_after(false, NULL, 0);
    CHECK(t < 6000u);
    matter_window_close();
    now += 70000;
    settle();
    window_open();
    CHECK(matter_receive(&evil, m, plain(m, 0x6666, 79, MT_OP_PBKDF_REQ, b, w.n)));
    settle();
    deaf = true;
    (void)pase(code_of(code_text));
    deaf = false;
    t    = turn_after(true, m, n);
    CHECK(t < 6000u);
}

/* G. A guess of the code that stops after the bridge's proof counts too. */
static bool guess(uint32_t code) {
    uint8_t          m[200], random[32], w0[MT_PRIV], w1[MT_PRIV], hash[MT_HASH];
    uint8_t          x[MT_PRIV], X[MT_POINT], Y[MT_POINT], t[MT_POINT], Z[MT_POINT], V[MT_POINT];
    uint8_t          proof[MT_HASH], want[MT_HASH], k[MT_HASH], kc[32], salt[32];
    size_t           op, salt_n = 0;
    struct mt_writer w;
    struct mt_reader r, in;
    mbedtls_sha256_context h;
    matter_port_random(random, sizeof random);
    app.peer = app.node = 0;
    mt_writer_init(&w, m, sizeof m);
    mt_put_start(&w, MT_ANON, MT_STRUCT);
    mt_put_bytes(&w, 1, random, 32);
    mt_put_uint(&w, 2, 77);
    mt_put_uint(&w, 3, 0);
    mt_put_bool(&w, 4, false);
    mt_put_end(&w);
    mbedtls_sha256_init(&h);
    (void)mbedtls_sha256_starts(&h, 0);
    (void)mbedtls_sha256_update(&h, (const uint8_t *)"CHIP PAKE V1 Commissioning", 26);
    (void)mbedtls_sha256_update(&h, m, w.n);
    const uint8_t *p = say(false, true, 0, MT_OP_PBKDF_REQ, m, w.n, &op);
    if (p == NULL || op != MT_OP_PBKDF_RESP) {
        return false;
    }
    (void)mbedtls_sha256_update(&h, p, message_n);
    (void)mbedtls_sha256_finish(&h, hash);
    CHECK(mt_open(&r, p, message_n, MT_STRUCT));
    while (mt_next(&r)) {
        if (r.tag == 4 && mt_enter(&r, &in)) {
            while (mt_next(&in)) {
                if (in.tag == 2) {
                    salt_n = in.len;
                    memcpy(salt, in.data, in.len);
                }
            }
        }
    }
    CHECK(mt_spake_secrets(code, salt, salt_n, 1000, w0, w1));
    CHECK(mt_p256_key(x, X) && mt_p256_mul(w0, mt_spake_m, t) && mt_p256_add(X, t, false, X));
    mt_writer_init(&w, m, sizeof m);
    mt_put_start(&w, MT_ANON, MT_STRUCT);
    mt_put_bytes(&w, 1, X, MT_POINT);
    mt_put_end(&w);
    p = say(false, false, 0, MT_OP_PAKE1, m, w.n, &op);
    if (p == NULL || op != MT_OP_PAKE2) {
        return false;
    }
    CHECK(mt_open(&r, p, message_n, MT_STRUCT) && mt_next(&r) && r.len == MT_POINT);
    memcpy(Y, r.data, MT_POINT);
    CHECK(mt_next(&r) && r.len == MT_HASH);
    memcpy(proof, r.data, MT_HASH);
    CHECK(mt_p256_mul(w0, mt_spake_n, t) && mt_p256_add(Y, t, true, t) && mt_p256_mul(x, t, Z)
          && mt_p256_mul(w1, t, V));
    (void)mbedtls_sha256_starts(&h, 0);
    hash_part(&h, hash, 32);
    hash_part(&h, "", 0);
    hash_part(&h, "", 0);
    hash_part(&h, mt_spake_m, MT_POINT);
    hash_part(&h, mt_spake_n, MT_POINT);
    hash_part(&h, X, MT_POINT);
    hash_part(&h, Y, MT_POINT);
    hash_part(&h, Z, MT_POINT);
    hash_part(&h, V, MT_POINT);
    hash_part(&h, w0, MT_PRIV);
    (void)mbedtls_sha256_finish(&h, k);
    mt_hkdf(k, 16, NULL, 0, "ConfirmationKeys", kc, 32);
    mt_hmac(kc + 16, 16, X, MT_POINT, want);
    /* "I give up": the bridge takes the next one at once. */
    static const uint8_t status[8] = {1, 0, 0, 0, 0, 0, 2, 0};
    deaf                           = true;
    (void)say(false, false, 0, MT_OP_STATUS, status, sizeof status, &op);
    deaf = false;
    return memcmp(want, proof, MT_HASH) == 0;
}
static void g_guesses_count(void) {
    start_anew();
    window_open();
    new_app();
    uint32_t right = code_of(code_text);
    unsigned n     = 0;
    for (; n < 60u && matter_window_is_open(); n++) {
        CHECK(!guess(right ^ (n + 1u)));
    }
    CHECK_EQ(n, 20); /* the standard's number */
    CHECK(!matter_window_is_open());

    /* Someone who mistypes is not shut out by it, once the code was right. */
    window_open();
    right = code_of(code_text);
    for (n = 0; n < 19u; n++) {
        CHECK(!guess(right ^ (n + 1u)));
    }
    CHECK(matter_window_is_open());
    CHECK(pase(right));
    CHECK_EQ(arm(0), 0); /* it gives up, and the count begins anew */
    now += 1000;
    settle();
    CHECK(!guess(right ^ 1u));
    CHECK(matter_window_is_open());
}
/* I. A message heard on the network and sent again from elsewhere does not move the
 * connection there. */
static void i_replay_moves_nothing(void) {
    one_app();
    CHECK_EQ(read_all(0, 0x28, 2), 1);
    uint8_t copy[MATTER_MTU];
    CHECK(read_begin(0, 0x28, 2, &(size_t){0}) != NULL);
    memcpy(copy, message, sizeof copy);
    /* say() leaves the answer's length in message_n; what it sent is 26 + paths */
    unsigned si = 0;
    while (mt_sessions[si].state != MT_CASE) {
        si++;
    }
    for (size_t n = 26; n < 100u; n++) {
        (void)matter_receive(&evil, copy, n);
        settle();
    }
    CHECK_EQ(mt_sessions[si].addr.port, us.port);
}
/* J. An app cannot wear the flash out with its own records. */
static void j_flash_wear(void) {
    one_app();
    unsigned n = 0;
    while (n < 100u && label((n & 1u) != 0u ? "A" : "B") == 0) {
        n++;
    }
    CHECK(n >= 10u && n <= 20u);
    CHECK_EQ(write_rules(1, 0, 0, 0), MT_S_BUSY);
    uint8_t mine[MT_POINT];
    memcpy(mine, csr_pub, sizeof mine);
    CHECK_EQ(arm(60), 0);
    CHECK(attest_and_request());
    CHECK_EQ(certificates_give(true).status, MT_S_BUSY);
    CHECK_EQ(arm(0), 0);
    memcpy(csr_pub, mine, sizeof mine);
    CHECK(connect(true)); /* nothing else is kept from it */
    CHECK_EQ(write_int(2, THERMOSTAT, TARGET, 2150), 0);
    now += 600000;
    settle();
    CHECK(connect(true));
    CHECK_EQ(label("C"), 0);
    CHECK(label("D") != 0);
}

/* L1. An app that leaves cannot finish something that brings it back. */
static void l1_leaving_app_stays_away(void) {
    one_app();
    CHECK_EQ(arm(60), 0);
    unsigned index = mt_apps[0].index;
    CHECK_EQ(remove_index(index), 0);
    (void)label("Back");
    (void)command(0x30, 4, NULL, 0);
    (void)write_rules(2, MT_VIEW, 5, 0);
    CHECK_EQ(records[0][0].n, 0);
    restart();
    CHECK_EQ(matter_apps_count(), 0);
}

/* K. The owner removes an app while the flash fails. It has no rights any more, but it
 * would come back with a restart, so the page has it again until it is erased. */
static void k_page_removal_fails(void) {
    one_app();
    CHECK_EQ(label("Old phone"), 0);
    page        = bridge_apps_get();
    uint16_t id = page_id(0);
    broken      = true;
    CHECK_EQ(page->remove(id), BRIDGE_OK);
    CHECK_EQ(page_count(), 0);
    settle();
    CHECK_EQ(matter_apps_count(), 0);
    CHECK(!connect(true));
    CHECK_EQ(page_count(), 1);
    CHECK_EQ(page_id(0), id);
    struct bridge_app a;
    CHECK(page->get(0, &a) && strcmp(a.name, "Old phone") == 0);
    for (unsigned i = 1; i < MT_APPS; i++) {
        mt_apps[i].index = (uint8_t)(100u + i);
    }
    CHECK_EQ(page->window_open(), BRIDGE_FULL); /* its place is not free yet */
    memset(&mt_apps[1], 0, sizeof mt_apps - sizeof mt_apps[0]);
    CHECK_EQ(page->window_open(), BRIDGE_OK);
    page->window_close();
    CHECK_EQ(page->remove(id), BRIDGE_OK); /* tried again, and still there */
    settle();
    CHECK_EQ(page_count(), 1);
    broken = false;
    CHECK_EQ(page->remove(id), BRIDGE_OK);
    settle();
    CHECK_EQ(page_count(), 0);
    CHECK_EQ(page->remove(id), BRIDGE_NO_APP);
    restart();
    CHECK_EQ(matter_apps_count(), 0);
}
/* K2. The same with the power cut k records later. */
static void k2_page_removal_power(void) {
    for (unsigned k = 0; k < 4u; k++) {
        one_app();
        page   = bridge_apps_get();
        budget = k;
        CHECK_EQ(page->remove(page_id(0)), BRIDGE_OK);
        settle();
        budget = UINT32_MAX;
        restart();
        CHECK(k == 0u || (matter_apps_count() == 0u && records_of(0) == 0u));
    }
}
/* M1. An app that may only look can do nothing else, whichever way it asks. */
static void m1_view_only(void) {
    one_app();
    CHECK(subscribe(60) != 0u);
    mt_rules[0][0].privilege = MT_VIEW;
    unsigned was             = home_sent;
    CHECK_EQ(write_int(2, THERMOSTAT, TARGET, 2450), MT_S_DENIED);
    CHECK_EQ(write_int(MT_ANY_EP, THERMOSTAT, TARGET, 2450), 0xFFFF);
    CHECK_EQ(write_name(2, "X"), MT_S_DENIED);
    CHECK_EQ(write_rules(1, 0, 0, 0), MT_S_DENIED);
    static const uint8_t up[] = {0x24, 0, 0, 0x20, 1, 10};
    CHECK_EQ(command_at(2, THERMOSTAT, 0, up, sizeof up).status, MT_S_DENIED);
    unsigned              wrong      = 0;
    static const uint32_t clusters[] = {
        0x30, 0x3C, 0x3E, 0x3F, 0x1F, 0x28, THERMOSTAT, BOOST, MODES};
    for (unsigned e = 0; e < 8u; e++) {
        for (unsigned c = 0; c < 8u; c++) {
            for (unsigned id = 0; id < 16u; id++) {
                struct answer a = command_timed(clusters[c], id, NULL, 0);
                (void)a;
                a = command_at((uint16_t)e, clusters[c], id, NULL, 0);
                wrong += a.status == 0u;
            }
        }
    }
    CHECK_EQ(wrong, 0);
    CHECK_EQ(home_sent, was);
    CHECK(!mt_failsafe.armed && !matter_window_is_open());
    CHECK_EQ(matter_apps_count(), 1);
}
/* M2. Removed by another one half way through a list of rules, a long read and a timed
 * request; then its place is given to a new app, which has nothing of it. */
static void m2_removed_half_way(void) {
    two_apps();
    unsigned index = mt_apps[1].index;
    be(1);
    CHECK_EQ(write_parts(true, true, 0, 0, true), 0);
    struct app half = app;
    be(0);
    CHECK_EQ(remove_index(index), 0);
    now += 2500;
    settle();
    CHECK_EQ(matter_apps_count(), 1);
    CHECK_EQ(subs_count(), 0);
    CHECK_EQ(records_of(1), 0);
    for (unsigned i = 0; i < MT_READS; i++) {
        CHECK(mt_reads[i].exch == NULL);
    }
    pair_another(2222, 2);
    CHECK_EQ(matter_apps_count(), 2);
    struct mt_rule was = mt_rules[1][0];
    app                = half;
    CHECK_EQ(write_parts(false, false, 1, MT_ADMIN, false), 0xFFFF);
    CHECK_EQ(rules_count(1), 1);
    CHECK_MEM(&was, &mt_rules[1][0], sizeof was);
    CHECK(write_int(2, THERMOSTAT, TARGET, 2450) != 0u);
    CHECK_EQ(home_sent, 0);
}
/* N1. Random and damaged questions over mDNS, each in memory of just its size. */
static void n1_mdns_random(void) {
    one_app();
    window_open();
    static const uint8_t good[] =
        "\0\1\0\0\0\2\0\0\0\0\0\0\x08_matterc\x04_udp\x05local\0\0\x0c\0\1\xc0\x0c\0\xff\0\1";
    for (unsigned i = 0; i < 60000u; i++) {
        size_t   n = (i & 1u) != 0u ? sizeof good - 1u : 12u + dice(200);
        uint8_t *p = malloc(n);
        if ((i & 1u) != 0u) {
            memcpy(p, good, n);
            for (unsigned k = dice(6) + 1u; k > 0u; k--) {
                p[dice((uint32_t)n)] = (uint8_t)dice(256);
            }
            n -= dice(20);
        } else {
            matter_port_random(p, n);
            p[2] = 0;
            p[4] = 0;
        }
        matter_mdns_receive(&evil, p, n);
        free(p);
        if (i % 64u == 0u) {
            settle();
            now += 50;
        }
    }
    CHECK(connect(true));
}
/* N2. The first messages of pairing and connecting, damaged. */
static unsigned n2_part, n2_parts = 1; /* test_matter_attacks <part> <parts> */
static unsigned exchanges_taken(void) {
    unsigned n = 0;
    for (unsigned i = 0; i < MT_EXCHANGES; i++) {
        n += mt_exchanges[i].used;
    }
    return n;
}
static void n2_first_messages_damaged(void) {
    one_app();
    window_open();
    uint8_t m[2][MATTER_MTU];
    size_t  n[2];
    deaf = true;
    (void)connect(true);
    memcpy(m[0], message, n[0] = message_n);
    now += 70000;
    settle();
    (void)pase(code_of(code_text));
    memcpy(m[1], message, n[1] = message_n);
    deaf = false;
    now += 70000;
    settle();
    const unsigned taken = exchanges_taken();
    /* Each part has messages of its own, and dice of its own for the damage. */
    random_state += n2_part;
    for (unsigned i = 20000u / n2_parts * n2_part, end = i + 20000u / n2_parts; i < end; i++) {
        uint8_t  c[MATTER_MTU];
        unsigned w = i & 1u;
        memcpy(c, m[w], n[w]);
        put_le(c + 4, 1000000u + i, 4);
        put_le(c + 18, i, 2);
        for (unsigned k = dice(5); k > 0u; k--) {
            c[16u + dice((uint32_t)n[w] - 16u)] = (uint8_t)dice(256);
        }
        (void)matter_receive(&evil, c, n[w] - (dice(3) == 0u ? dice(40) : 0u));
        settle();
        now += 70000;
        settle();
        if (!matter_window_is_open()) {
            window_open();
        }
    }
    /* A place lost only now and then shows too, though a part has fewer messages. */
    CHECK_EQ(exchanges_taken(), taken);
    CHECK_EQ(matter_apps_count(), 1);
    CHECK(connect(true));
    CHECK_EQ(read_all(0, 0x28, 2), 1);
}
/* N3. The clock's 32 bits run over, 49 days after a start. */
static void n3_clock_wraps(void) {
    now = 0xFFFFFFFFu - 40000u;
    one_app();
    page = bridge_apps_get();
    CHECK(subscribe(60) != 0u);
    uint32_t t     = now;
    unsigned heard = 0;
    while (now - t < 400000u) {
        heard += hear(70000) >= 0;
        now += 1000;
    }
    CHECK(now < 1000000u && heard >= 5u);
    window_open();
    now += 901000;
    settle();
    CHECK(!matter_window_is_open());
    CHECK_EQ(remove_index(mt_apps[0].index), 0);
    now += 2500;
    settle();
    CHECK_EQ(matter_apps_count(), 0);
}

/* --- Everything that leaves the bridge is searched for its secrets --- */
static unsigned    searched, opened, leaks;
static const char *last_leak;
static void find(const uint8_t *m, size_t n, const void *secret, size_t k, const char *what) {
    static const uint8_t none[32];
    if (memcmp(secret, none, k < 32u ? k : 32u) != 0 && memmem(m, n, secret, k) != NULL) {
        leaks++;
        last_leak = what;
    }
}
static void search(const uint8_t *m, size_t n) {
    for (unsigned a = 0; a < MT_APPS; a++) {
        if (records[a][MATTER_RECORD_CREDS].n > MT_CREDS_HEAD) {
            find(m, n, records[a][MATTER_RECORD_CREDS].p + 4, MT_PRIV, "an app's private key");
        }
        find(m, n, mt_apps[a].ipk, MT_KEY, "a group key");
        find(m, n, mt_apps[a].ipk_used, MT_KEY, "a derived group key");
    }
    find(m, n, mt_failsafe.key, MT_PRIV, "the new private key");
    for (unsigned i = 0; i < MT_SESSIONS; i++) {
        if (mt_sessions[i].state >= MT_PASE) {
            find(m, n, mt_sessions[i].in, MT_KEY, "a connection's key");
            find(m, n, mt_sessions[i].out, MT_KEY, "a connection's key");
            find(m, n, mt_sessions[i].challenge, MT_KEY, "a challenge");
        }
    }
    if (strlen(code_text) > 8u) {
        find(m, n, code_text, 11, "the code");
    }
}
static void search_sent(bool from_mdns, const uint8_t *d, size_t n) {
    searched++;
    search(d, n);
    if (!from_mdns && get_le(d + 1, 2) != 0u) {
        for (unsigned i = 0; i < MT_SESSIONS; i++) {
            uint8_t            m[MATTER_MTU], no[13] = {0};
            struct mt_session *s = &mt_sessions[i];
            if (s->state < MT_PASE || s->peer_id != get_le(d + 1, 2)) {
                continue;
            }
            memcpy(m, d, n);
            memcpy(no + 1, m + 4, 4);
            put_le(no + 5, s->state == MT_CASE ? mt_apps[s->app].node : 0u, 8);
            if (mt_unseal(s->out, no, m, 8, m + 8, n - 8u - MT_TAG)) {
                opened++;
                search(m + 8, n - 8u);
            }
        }
    }
}
/* S. A whole life of two apps, everything read, and nothing secret in it. */
static void s_nothing_secret_leaves(void) {
    sees = search_sent;
    two_apps();
    for (unsigned i = 0; i < 2u; i++) {
        be(i);
        CHECK(read_all(MT_ANY_EP, MT_ANY, MT_ANY) > 80u);
        CHECK(read_all(0, 0x3E, MT_ANY) != 0u);
        CHECK(read_all(0, 0x3F, MT_ANY) != 0u);
        CHECK(subscribe(60) != 0u);
    }
    window_open();
    CHECK(read_all(MT_ANY_EP, MT_ANY, MT_ANY) > 80u);
    now += 1000000;
    settle();
    CHECK_EQ(leaks, 0);
    if (last_leak != NULL) {
        printf("  %s went out\n", last_leak);
    }
    CHECK(opened > 40u && searched > opened);
    sees = NULL;
    /* the search itself works */
    memcpy(big, mt_apps[0].ipk, MT_KEY);
    search(big, 100);
    CHECK_EQ(leaks, 1);
}

/* A4. An app that another one removes has a second self half way in. */
static void a4_second_self_in_two_seconds(void) {
    two_apps();
    unsigned index = mt_apps[1].index;
    be(1);
    CHECK_EQ(arm(600), 0);
    struct app old = app, next;
    new_app();
    next = app;
    app  = old;
    memcpy(app.root, next.root, sizeof app.root);
    memcpy(app.root_pub, next.root_pub, sizeof app.root_pub);
    memcpy(app.rcac, next.rcac, sizeof app.rcac);
    app.rcac_n = next.rcac_n;
    memcpy(app.ipk, next.ipk, sizeof app.ipk);
    CHECK(attest_and_request());
    CHECK_EQ(result(certificates_give(true)), 0);
    be(0);
    CHECK_EQ(remove_index(index), 0);
    crowd_at      = 1;
    crowd[0].app  = app;
    app           = next;
    app.plain_ctr = 70000;
    memcpy(csr_pub, crowd[1].pub, MT_POINT);
    acted   = true; /* it may well be refused */
    bool in = connect(true);
    CHECK(!in || result(command(0x30, 4, NULL, 0)) != 0);
    now += 3000;
    settle();
    CHECK_EQ(matter_apps_count(), 1);
}

static size_t pbkdf(uint8_t *m, uint16_t exch) {
    struct mt_writer w;
    uint8_t          b[80], r[32] = {9};
    mt_writer_init(&w, b, sizeof b);
    mt_put_start(&w, MT_ANON, MT_STRUCT);
    mt_put_bytes(&w, 1, r, 32);
    mt_put_uint(&w, 2, 7);
    mt_put_uint(&w, 3, 0);
    mt_put_bool(&w, 4, false);
    mt_put_end(&w);
    return plain(m, 0x6666, exch, MT_OP_PBKDF_REQ, b, w.n);
}
/* W. The window shuts in time, whoever keeps asking. */
static void w_window_shuts_in_time(void) {
    start_anew();
    page = bridge_apps_get();
    page_open();
    uint8_t            m[120];
    struct matter_addr from = evil;
    for (unsigned i = 0; i < 1000u; i++) { /* one small packet every 4.1 s */
        from.ip[14] = (uint8_t)(i & 1u);
        size_t n    = pbkdf(m, (uint16_t)i);
        (void)matter_receive(&from, m, n);
        settle();
        now += 4100;
        settle();
    }
    CHECK(!matter_window_is_open());
    page->window_close();
    settle();
    CHECK(!matter_window_is_open());
}
/* H2. An app asks for many devices that it knows in one go, and this one is the last. */
static void h2_many_known_devices(void) {
    one_app();
    now += 20000;
    settle();
    for (unsigned others = 10; others <= 20u; others += 5u) {
        uint8_t m[MATTER_MTU] = {0};
        size_t  n             = 12;
        uint8_t c[8];
        char    name[34];
        memcpy(c, mt_apps[0].compressed, 8);
        for (unsigned i = 0; i <= others; i++) {
            for (unsigned k = 0; k < 8u; k++) {
                snprintf(name + 2u * k, 3, "%02X", c[k]);
            }
            snprintf(name + 16,
                     18,
                     "-%016llX",
                     (unsigned long long)(i == others ? mt_apps[0].node : 0x77000u + i));
            m[n++] = 33;
            memcpy(m + n, name, 33);
            n += 33;
            if (i == 0u) {
                memcpy(m + n, "\x07_matter\x04_tcp\x05local", 20);
                n += 20;
            } else {
                m[n++] = 0xC0;
                m[n++] = 12 + 34;
            }
            m[n++] = 0;
            m[n++] = 33;
            m[n++] = 0;
            m[n++] = 1;
        }
        m[5]   = (uint8_t)(others + 1u);
        told.n = 0;
        matter_mdns_receive(&us, m, n);
        settle();
        now += 200;
        settle();
        CHECK(told.n != 0u);
    }
}
/* J2. An app that used its writes up leaves none for the next one in its place. */
static void j2_budget_of_the_next(void) {
    one_app();
    while (label("A") == 0 && label("B") == 0) {
    }
    CHECK_EQ(remove_index(mt_apps[0].index), 0);
    now += 3000;
    settle();
    CHECK_EQ(matter_apps_count(), 0);
    window_open();
    pair_and_connect();
    CHECK_EQ(label("New"), 0);
    CHECK_EQ(write_rules(2, MT_VIEW, 5, 0), 0);
}
/* J3. Nor with the names of zones, which the framework keeps. */
static void j3_zone_names(void) {
    one_app();
    char     name[4] = "A0";
    unsigned n       = 0;
    while (n < 100u && write_name(2, name) == 0u) {
        n++;
        name[0] = (char)('A' + n % 26u);
        name[1] = (char)('0' + n / 26u);
    }
    CHECK(n >= 10u && n <= 20u);
}
/* X. Two apps removed on the page, while a message of a third one waits. */
static void x_two_goodbyes(void) {
    two_apps();
    pair_another(3333, 2);
    page = bridge_apps_get();
    be(2);
    unsigned was = home_sent;
    /* the message is there, and not looked at yet */
    CHECK_EQ(page->remove(page_id(0)), BRIDGE_OK);
    CHECK_EQ(page->remove(page_id(0)), BRIDGE_OK);
    CHECK_EQ(write_int(2, THERMOSTAT, TARGET, 2450), 0);
    CHECK_EQ(home_sent, was + 1u);
    settle();
    CHECK_EQ(matter_apps_count(), 1);
}

/* X. An app takes out four others at once. Each is said to be gone on the network, which is put
 * together where messages come in. One that waits there then is still carried out, and who asks for
 * the app that stays hears of it. */
static char     left[5][34]; /* as the network knows them; the last one stays */
static unsigned heard[5];
static void     goodbye_is_right(bool mdns, const uint8_t *d, size_t n) {
    if (!mdns) {
        return;
    }
    /* The head, the service, 10 bytes of the first record and the app; then the list by app. */
    const uint8_t *ttl = d + 12 + 20 + 4, *name = ttl + 6 + 1, *list = name + 33 + 20 + 3;
    unsigned       i = 0;
    CHECK(n > 120u);
    while (i < 5u && memcmp(name, left[i], 33) != 0) {
        i++;
    }
    CHECK(i < 5u && memcmp(list, left[i], 16) == 0);
    CHECK_EQ(get_le(ttl, 4) == 0u, i < 4u);
    heard[i % 5u]++;
}
static void x_four_goodbyes(void) {
    static const uint32_t codes[] = {2222, 3333, 4444, 5555};
    one_app();
    for (unsigned i = 0; i < 4u; i++) {
        pair_another(codes[i], i + 1u);
    }
    for (unsigned i = 0; i < 5u; i++) { /* all that is said about the last pairing */
        now += 2000;
        settle();
    }
    CHECK_EQ(matter_apps_count(), 5);
    for (unsigned i = 0; i < 5u; i++) {
        for (unsigned k = 0; k < 8u; k++) {
            (void)snprintf(left[i] + 2u * k, 3, "%02X", mt_apps[i].compressed[k]);
        }
        mt_apps[i].node += 4u - i; /* else all have the same */
        (void)snprintf(left[i] + 16, 18, "-%016llX", (unsigned long long)mt_apps[i].node);
    }
    for (unsigned i = 0; i < 4u; i++) {
        CHECK_EQ(remove_index(mt_apps[i].index), 0);
    }
    unsigned was = home_sent;
    sees         = goodbye_is_right;
    now += 2000;
    deaf = hasty = true;
    (void)write_int(2, THERMOSTAT, TARGET, 2450);
    deaf = hasty = false;
    for (unsigned i = 0; i < 20u && matter_apps_count() > 1u; i++) {
        (void)matter_poll(now);
    }
    CHECK_EQ(heard[0] + heard[1] + heard[2] + heard[3], 0); /* the message is there still */
    uint8_t              ask[70]  = {0, 7, 0, 0, 0, 1, [12] = 33};
    static const uint8_t rest[24] = "\x07_matter\x04_tcp\x05local\0\0\x21\0\x01";
    memcpy(ask + 13, left[4], 33);
    memcpy(ask + 46, rest, sizeof rest);
    matter_mdns_receive(&us, ask, sizeof ask);
    settle();
    sees = NULL;
    CHECK_EQ(home_sent, was + 1u);
    for (unsigned i = 0; i < 5u; i++) {
        CHECK_EQ(heard[i], 1);
    }
    CHECK_EQ(matter_apps_count(), 1);
}

/* P. No way round the limit on writes: an app that pairs itself again and again over its
 * own connection, */
static struct app second_begin(struct app *old) {
    CHECK_EQ(arm(600), 0);
    *old = app;
    struct app next;
    new_app();
    next = app;
    app  = *old;
    memcpy(app.root, next.root, sizeof app.root);
    memcpy(app.root_pub, next.root_pub, sizeof app.root_pub);
    memcpy(app.rcac, next.rcac, sizeof app.rcac);
    app.rcac_n = next.rcac_n;
    memcpy(app.ipk, next.ipk, sizeof app.ipk);
    return next;
}
static void p1_pairing_itself_again(void) {
    one_app();
    unsigned done = 0, writes = 0;
    for (unsigned k = 0; k < 40u; k++) {
        struct app old;
        struct app next = second_begin(&old);
        if (!attest_and_request())
            break;
        struct answer a = certificates_give(true);
        if (a.status != 0u) {
            break;
        }
        unsigned was      = mt_failsafe.from;
        unsigned oldindex = mt_apps[was].index;
        uint32_t plain    = app.plain_ctr;
        app               = next;
        app.plain_ctr     = plain + 70000;
        if (!connect(true)) {
            break;
        }
        if (result(command(0x30, 4, NULL, 0)) != 0) {
            break;
        }
        CHECK_EQ(remove_index(oldindex), 0);
        for (unsigned j = 0; j < 4u; j++) { /* one is left for the next root */
            char name[8];
            snprintf(name, sizeof name, "N%u", writes);
            if (write_name(2, name) != 0u)
                break;
            writes++;
            now += 2200;
            settle();
        }
        now += 3000;
        settle();
        CHECK_EQ(matter_apps_count(), 1);
        done++;
    }
    CHECK(done >= 10u && done <= 20u && writes <= 20u);
}
/* root certificates over a window that it opened, */
static void p2_roots_over_a_window(void) {
    one_app();
    unsigned n = 0;
    size_t   w = window_fields(4242, 900, 97, 1000);
    for (unsigned k = 0; k < 60u; k++) {
        be(0);
        if (!matter_window_is_open() && command_timed(0x3C, 0, window_buf, w).status != 0)
            break;
        be(1);
        new_app();
        if (!pase(4242) || arm(60) != 0 || !attest_and_request())
            break;
        struct mt_writer x;
        mt_writer_init(&x, big, sizeof big);
        mt_put_bytes(&x, 0, app.rcac, app.rcac_n);
        if (command(0x3E, 11, big, x.n).status != 0)
            break;
        n++;
        (void)arm(0);
        settle();
        now += 1000;
        settle();
    }
    CHECK(n >= 10u && n <= 20u);
    CHECK_EQ(arm(0), 0);
    now += 1000;
    settle();
    /* The owner's own window lets one in all the same. */
    be(0);
    page = bridge_apps_get();
    page_open();
    be(2);
    pair_as(code_of(code_text));
    CHECK_EQ(matter_apps_count(), 2);
}
/* and names over the setup code. */
static void p3_names_over_a_code(void) {
    one_app();
    unsigned n = 0, all = 0;
    size_t   w = window_fields(4242, 900, 97, 1000);
    for (unsigned k = 0; k < 3u; k++) {
        be(0);
        CHECK_EQ(command_timed(0x3C, 0, window_buf, w).status, 0);
        be(1);
        new_app();
        CHECK(pase(4242));
        CHECK_EQ(arm(900), 0);
        char name[8];
        for (n = 0; n < 400u; n++) {
            snprintf(name, sizeof name, "N%u", n);
            if (write_name(2, name) != 0u)
                break;
            now += 2200;
            settle();
        }
        all += n;
        (void)arm(0);
        settle();
        be(0);
        (void)command_timed(0x3C, 2, NULL, 0);
        settle();
        if (n == 0)
            break;
    }
    CHECK(all >= 10u && all <= 20u);
}
/* R3. "Add an app" does not say yes when an app that is there holds the place. */
static void r3_add_while_an_app_holds(void) {
    one_app();
    page = bridge_apps_get();
    page_open();
    now += 890000;
    settle();
    CHECK(connect(true));
    CHECK_EQ(arm(900), 0);
    now += 12000;
    settle();
    CHECK_EQ(page->window_open(), BRIDGE_BUSY);
    settle();
    CHECK_EQ(arm(0), 0);
    now += 1000;
    settle();
    CHECK_EQ(page->window_open(), BRIDGE_OK);
    settle();
    CHECK(page_left() != 0u);
}

static const struct {
    const char *name;
    void (*run)(void);
} tests[] = {
#define T(f) {#f, f}
    T(a1_removed_acts_no_more),
    T(a2_nor_while_it_floods),
    T(a3_removed_does_not_connect),
    T(c2_pairing_goes_with_its_window),
    T(b1_window_shuts_in_a_flood),
    T(b2_pairing_ends_in_a_flood),
    T(b3_reports_in_a_flood),
    T(c1_window_goes_with_its_app),
    T(d_setup_connection_ends),
    T(e1_pairing_is_ones_own),
    T(e2_second_self_goes_too),
    T(f1_bad_sigma1_holds_nothing),
    T(f4_sigma1_heard_and_repeated),
    T(f2_reflection),
    T(f3_silent_one_gives_way),
    T(g_guesses_count),
    T(i_replay_moves_nothing),
    T(j_flash_wear),
    T(l1_leaving_app_stays_away),
    T(k_page_removal_fails),
    T(k2_page_removal_power),
    T(m1_view_only),
    T(m2_removed_half_way),
    T(s_nothing_secret_leaves),
    T(a4_second_self_in_two_seconds),
    T(w_window_shuts_in_time),
    T(h2_many_known_devices),
    T(j2_budget_of_the_next),
    T(j3_zone_names),
    T(x_two_goodbyes),
    T(x_four_goodbyes),
    T(p1_pairing_itself_again),
    T(p2_roots_over_a_window),
    T(p3_names_over_a_code),
    T(r3_add_while_an_app_holds),
    T(n1_mdns_random),
    T(n2_first_messages_damaged),
    T(n3_clock_wraps),
};

/* All of them, those whose name starts with a word, or one part of so many: N2 takes
 * most of the time and is shared out, and part 0 has all others too. */
int main(int argc, char **argv) {
    int bad = 0;
    if (argc == 3) {
        n2_part  = (unsigned)atoi(argv[1]);
        n2_parts = (unsigned)atoi(argv[2]);
        if (n2_part >= n2_parts || 20000u % n2_parts != 0u) {
            printf("usage: test_matter_attacks [<name> | <part from 0> <parts>]\n");
            return 2;
        }
    }
    for (unsigned i = 0; i < sizeof tests / sizeof tests[0]; i++) {
        if (argc == 2 && strncmp(argv[1], tests[i].name, strlen(argv[1])) != 0) {
            continue;
        }
        if (n2_part != 0u && tests[i].run != n2_first_messages_damaged) {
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
        printf("%s %s\n", status == 0 ? "ok    " : "FAILED", tests[i].name);
        bad += status != 0;
    }
    return bad;
}
