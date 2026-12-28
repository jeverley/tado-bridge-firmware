/* Host tests for the transmit gate, src/txgate.c (#17): our network's channel and
 * no other, and the frame rules. That the registers of the chip give the channel
 * they should is test_cc110l.c's. */
#include "txgate.h"

#include "mac.h"

#include "test.h"
#include "vectors_freedo.h"

#define N(a) (sizeof(a) / sizeof((a)[0]))

/* The network of these tests, and a channel that is not its. */
#define NET_CH   16u
#define OTHER_CH 26u
#define check(ch, own_, pan_, f, n, answered, flags) \
    txgate_check_frame(                              \
        &(struct txgate_net){.pan = (pan_), .channel = NET_CH}, ch, own_, f, n, answered, flags)

/* Whatever our network's channel, that one passes and no other; no channel is
 * special (fork owner, 2026-12-28). */
static void test_channel(void) {
    for (unsigned net = 0; net < 256; net++) {
        struct txgate_net n   = {.pan = MAC_PAN_TADO, .channel = (uint8_t)net};
        bool              may = net >= 10 && net <= 27;
        CHECK_EQ(txgate_channel_allowed((uint8_t)net), may);
        for (unsigned ch = 0; ch < 256; ch++) {
            CHECK_EQ(txgate_check_channel(&n, (uint8_t)ch),
                     !may        ? TXGATE_NO_NETWORK
                     : ch > 49   ? TXGATE_OFF_PLAN
                     : ch == net ? TXGATE_OK
                                 : TXGATE_OTHER_CHANNEL);
        }
    }
    /* No network and a radio on no channel: the same number, and refused. */
    struct txgate_net none = {.pan = MAC_PAN_NONE, .channel = TXGATE_NO_CHANNEL};
    CHECK_EQ(txgate_check_channel(&none, TXGATE_NO_CHANNEL), TXGATE_NO_NETWORK);
    /* A new network is where tado's own bridge would be. */
    CHECK_EQ(TXGATE_NEW_CHANNEL, 26);
}

/* A set of our own frames: wire addresses from the freedo vectors. */
static struct ccm_key key;
static uint8_t        own[8], peer[8];
/* freedo's test joiner (tado/pair_window_test.go:13), wire order: the
 * source of the Beacon Request below. */
static const uint8_t joiner[8] = {0x0b, 0xb1, 0xce, 0xfa, 0x07, 0xc5, 0x1b, 0x00};

static void test_ack_rule(void) {
    for (size_t i = 0; i < N(v_ack); i++) {
        const uint8_t *me  = v_ack[i].own.p;
        const uint8_t *hdr = v_ack[i].data_hdr.p; /* uplink addressed to me */
        const uint8_t *ack = v_ack[i].ack.p;

        CHECK_EQ(check(NET_CH, me, MAC_PAN_TADO, ack, MAC_ACK_LEN, hdr, 0), TXGATE_OK);
        /* The Enhanced ACK carries no PAN: rule 6 does not apply. */
        CHECK_EQ(check(NET_CH, me, MAC_PAN_NONE, ack, MAC_ACK_LEN, hdr, 0), TXGATE_OK);
        /* Without the frame it answers. */
        CHECK_EQ(check(NET_CH, me, MAC_PAN_TADO, ack, MAC_ACK_LEN, NULL, 0), TXGATE_NO_ANSWER);

        /* The answered frame is addressed to someone else: one bit of the
         * destination differs, in any of its 8 bytes. */
        for (unsigned b = 0; b < 8; b++) {
            uint8_t h[MAC_HDR_LEN];
            memcpy(h, hdr, sizeof h);
            h[3 + b] ^= 0x01;
            CHECK_EQ(check(NET_CH, me, MAC_PAN_TADO, ack, MAC_ACK_LEN, h, 0), TXGATE_NOT_FOR_US);
            /* Even with an ACK built for that other destination as source. */
            uint8_t other[8], fake[MAC_ACK_LEN];
            memcpy(other, h + 3, 8);
            mac_build_enh_ack(fake, h[2], ack + 3, other, 0);
            CHECK(check(NET_CH, me, MAC_PAN_TADO, fake, MAC_ACK_LEN, h, 0) != TXGATE_OK);
        }
        /* The answered frame is not a unicast Data frame. */
        static const uint8_t fcfs[][2] = {
            {0x49, 0xE8}, {0x59, 0xE8}, {0x42, 0xEE}, {0x25, 0xCD}, {0x0B, 0xE8}, {0x18, 0xEC}};
        for (size_t k = 0; k < N(fcfs); k++) {
            uint8_t h[MAC_HDR_LEN];
            memcpy(h, hdr, sizeof h);
            h[0] = fcfs[k][0];
            h[1] = fcfs[k][1];
            CHECK_EQ(check(NET_CH, me, MAC_PAN_TADO, ack, MAC_ACK_LEN, h, 0), TXGATE_NOT_FOR_US);
        }
        /* The ACK does not match the answered frame: any byte but the phase. */
        for (unsigned b = 2; b < MAC_ACK_LEN; b++) {
            uint8_t bad[MAC_ACK_LEN];
            memcpy(bad, ack, sizeof bad);
            bad[b] ^= 0x20;
            CHECK_EQ(check(NET_CH, me, MAC_PAN_TADO, bad, MAC_ACK_LEN, hdr, 0),
                     TXGATE_WRONG_ANSWER);
        }
        /* On another channel, on none for certain, and without a network. */
        CHECK_EQ(check(OTHER_CH, me, MAC_PAN_TADO, ack, MAC_ACK_LEN, hdr, 0), TXGATE_OTHER_CHANNEL);
        CHECK_EQ(check(TXGATE_NO_CHANNEL, me, MAC_PAN_TADO, ack, MAC_ACK_LEN, hdr, 0),
                 TXGATE_OFF_PLAN);
        struct txgate_net none = {.pan = MAC_PAN_NONE, .channel = TXGATE_NO_CHANNEL};
        CHECK_EQ(txgate_check_frame(&none, NET_CH, me, ack, MAC_ACK_LEN, hdr, 0),
                 TXGATE_NO_NETWORK);
    }
}

static void test_frame_rules(void) {
    uint8_t              f[MAC_FRAME_MAX], dgram[40] = {0x7E, 0x33, 0xF0};
    static const uint8_t zero[8];

    /* Wake-up (to the joiner's short address, its first two wire bytes
     * swapped as src/csl.c send_wake() builds it). */
    static const uint8_t short_addr[2] = {0xb1, 0x0b};
    mac_build_wakeup(f, MAC_PAN_TADO, 7, short_addr, 100);
    CHECK_EQ(check(NET_CH, own, MAC_PAN_TADO, f, MAC_WAKE_LEN, NULL, 0), TXGATE_OK);
    CHECK_EQ(check(OTHER_CH, own, MAC_PAN_TADO, f, MAC_WAKE_LEN, NULL, 0), TXGATE_OTHER_CHANNEL);
    CHECK_EQ(check(NET_CH, zero, MAC_PAN_TADO, f, MAC_WAKE_LEN, NULL, 0), TXGATE_NO_IDENTITY);
    CHECK_EQ(check(NET_CH, own, MAC_PAN_TADO, f, MAC_WAKE_LEN - 1, NULL, 0), TXGATE_BAD_LENGTH);
    f[2] = 0xFF; /* another PAN */
    CHECK_EQ(check(NET_CH, own, MAC_PAN_TADO, f, MAC_WAKE_LEN, NULL, 0), TXGATE_BAD_PAN);
    /* Rule 6 (#43): the PAN is our network's, whichever it is; none without
     * a network. */
    static const uint16_t pans[] = {0x0000u, 0x4E43u, 0xABCCu, 0xFFFDu};
    for (size_t i = 0; i < N(pans); i++) {
        mac_build_wakeup(f, pans[i], 7, short_addr, 100);
        CHECK_EQ(check(NET_CH, own, pans[i], f, MAC_WAKE_LEN, NULL, 0), TXGATE_OK);
        CHECK_EQ(check(NET_CH, own, MAC_PAN_TADO, f, MAC_WAKE_LEN, NULL, 0), TXGATE_BAD_PAN);
        CHECK_EQ(check(NET_CH, own, MAC_PAN_NONE, f, MAC_WAKE_LEN, NULL, 0), TXGATE_BAD_PAN);
        CHECK_EQ(check(OTHER_CH, own, pans[i], f, MAC_WAKE_LEN, NULL, 0), TXGATE_OTHER_CHANNEL);
    }
    mac_build_wakeup(f, MAC_PAN_TADO, 7, short_addr, 100);
    CHECK_EQ(check(NET_CH, own, 0x4E43u, f, MAC_WAKE_LEN, NULL, 0), TXGATE_BAD_PAN);
    static const uint16_t unusable[] = {0xFFFFu, 0xFFFEu};
    for (size_t i = 0; i < N(unusable); i++) {
        mac_build_wakeup(f, unusable[i], 7, short_addr, 100);
        CHECK_EQ(check(NET_CH, own, unusable[i], f, MAC_WAKE_LEN, NULL, 0), TXGATE_BAD_PAN);
    }

    /* Unicast Data from us (to the joiner; test_any_device covers any other destination). */
    size_t n = mac_build_data(&key, f, sizeof f, false, 1, joiner, own, 5, dgram, sizeof dgram);
    CHECK(n > 0);
    CHECK_EQ(check(NET_CH, own, MAC_PAN_TADO, f, n, NULL, 0), TXGATE_OK);
    CHECK_EQ(check(NET_CH, own, MAC_PAN_TADO, f, n, NULL, TXGATE_PAIRING), TXGATE_OK);
    CHECK_EQ(check(OTHER_CH, own, MAC_PAN_TADO, f, n, NULL, 0), TXGATE_OTHER_CHANNEL);
    CHECK_EQ(check(NET_CH, own, MAC_PAN_TADO, f, MAC_FRAME_MAX + 1, NULL, 0), TXGATE_BAD_LENGTH);
    CHECK_EQ(check(NET_CH, own, MAC_PAN_TADO, f, 20, NULL, 0), TXGATE_BAD_LENGTH);
    /* Data frames carry no PAN: not affected by rule 6. */
    CHECK_EQ(check(NET_CH, own, MAC_PAN_NONE, f, n, NULL, 0), TXGATE_OK);
    /* Somebody else's source address (for example a replayed frame). */
    for (unsigned b = 0; b < 5; b++) {
        uint8_t bad[MAC_FRAME_MAX];
        memcpy(bad, f, n);
        bad[11 + b] ^= 0x40;
        CHECK_EQ(check(NET_CH, own, MAC_PAN_TADO, bad, n, NULL, 0), TXGATE_NOT_OUR_SRC);
    }
    n = mac_build_data(&key, f, sizeof f, true, 1, own, own, 5, dgram, sizeof dgram);
    CHECK_EQ(check(NET_CH, own, MAC_PAN_TADO, f, n, NULL, 0), TXGATE_MALFORMED);
    /* A device's uplink, as received, cannot be sent by us. */
    n = mac_build_data(&key, f, sizeof f, false, 1, own, peer, 5, dgram, sizeof dgram);
    CHECK_EQ(check(NET_CH, own, MAC_PAN_TADO, f, n, NULL, 0), TXGATE_NOT_OUR_SRC);

    /* Broadcast from us. */
    n = mac_build_broadcast(&key, f, sizeof f, false, 3, own, 9, dgram, 20);
    CHECK_EQ(check(NET_CH, own, MAC_PAN_TADO, f, n, NULL, 0), TXGATE_OK);
    CHECK_EQ(check(NET_CH, own, MAC_PAN_TADO, f, n, NULL, TXGATE_PAIRING), TXGATE_OK);
    n = mac_build_broadcast(&key, f, sizeof f, true, 3, peer, 9, dgram, 20);
    CHECK_EQ(check(NET_CH, own, MAC_PAN_TADO, f, n, NULL, 0), TXGATE_NOT_OUR_SRC);

    /* Classes a coordinator never sends. */
    uint8_t req[27] = {0x0B, 0xE8, 1, 0xFF, 0xFF, 0xFF, 0xFF};
    memcpy(req + 7, peer, 8);
    CHECK_EQ(check(NET_CH, own, MAC_PAN_TADO, req, sizeof req, NULL, 0), TXGATE_BAD_CLASS);
    uint8_t junk[20] = {0x61, 0x88};
    CHECK_EQ(check(NET_CH, own, MAC_PAN_TADO, junk, sizeof junk, NULL, 0), TXGATE_BAD_CLASS);

    /* Enhanced Beacon (#19): pairing flag, and the request
     * it answers. freedo's request and beacon (tado/beacon_test.go:62, 90),
     * sealed as on air: the beacon's source is in the clear for its first
     * three bytes only. */
    static const uint8_t bridge[8] = {0x09, 0xa1, 0xce, 0xfa, 0x07, 0xc5, 0x1b, 0x00};
    static const uint8_t ebr[27]   = {
        0x0b, 0xe8, 0x7b, 0xff, 0xff, 0xff, 0xff, 0x0b, 0xb1, 0xce, 0xfa, 0x07, 0xc5, 0x1b,
        0x00, 0x04, 0x58, 0x14, 0x63, 0xf9, 0x01, 0x47, 0xed, 0x74, 0xca, 0xf1, 0xbd,
    };
    uint8_t eb[32] = {
        0x18, 0xec, 0x59, 0xcd, 0xab, 0x0b, 0xb1, 0xce, 0xfa, 0x07, 0xc5,
        0x1b, 0x00, 0x09, 0xa1, 0xce, 0x08, 0x5a, 0x08, 0x64, 0xb7, 0x71,
        0x9c, 0x19, 0xe3, 0x42, 0x85, 0xc9, 0xcd, 0xed, 0x7e, 0xc2,
    };
    CHECK_EQ(check(NET_CH, bridge, MAC_PAN_TADO, eb, sizeof eb, ebr, TXGATE_PAIRING), TXGATE_OK);
    CHECK_EQ(check(NET_CH, bridge, MAC_PAN_TADO, eb, sizeof eb, ebr, 0), TXGATE_NOT_PAIRING);
    CHECK_EQ(check(NET_CH, bridge, MAC_PAN_TADO, eb, sizeof eb, NULL, TXGATE_PAIRING),
             TXGATE_NO_ANSWER);
    CHECK_EQ(check(NET_CH, bridge, MAC_PAN_TADO, eb, sizeof eb, eb, TXGATE_PAIRING),
             TXGATE_WRONG_ANSWER);
    CHECK_EQ(check(NET_CH, bridge, MAC_PAN_TADO, eb, 31, ebr, TXGATE_PAIRING), TXGATE_BAD_LENGTH);
    /* A request of ours: no beacon to ourselves. */
    uint8_t mine[27];
    memcpy(mine, ebr, sizeof mine);
    memcpy(mine + 7, bridge, 8);
    memcpy(eb + 5, bridge, 8);
    CHECK_EQ(check(NET_CH, bridge, MAC_PAN_TADO, eb, sizeof eb, mine, TXGATE_PAIRING),
             TXGATE_WRONG_ANSWER);
    memcpy(eb + 5, ebr + 7, 8);
    eb[6] ^= 1; /* beacon for a device that did not ask */
    CHECK_EQ(check(NET_CH, bridge, MAC_PAN_TADO, eb, sizeof eb, ebr, TXGATE_PAIRING),
             TXGATE_WRONG_ANSWER);
    eb[6] ^= 1;
    eb[14] ^= 1; /* not from us */
    CHECK_EQ(check(NET_CH, bridge, MAC_PAN_TADO, eb, sizeof eb, ebr, TXGATE_PAIRING),
             TXGATE_NOT_OUR_SRC);
    eb[14] ^= 1;
    eb[3] ^= 1; /* another PAN */
    CHECK_EQ(check(NET_CH, bridge, MAC_PAN_TADO, eb, sizeof eb, ebr, TXGATE_PAIRING),
             TXGATE_BAD_PAN);
    /* ...which passes as our network's PAN (rule 6, #43; the gate does not
     * check the MIC), and never without a network. */
    CHECK_EQ(check(NET_CH, bridge, MAC_PAN_TADO ^ 1u, eb, sizeof eb, ebr, TXGATE_PAIRING),
             TXGATE_OK);
    eb[3] ^= 1;
    CHECK_EQ(check(NET_CH, bridge, MAC_PAN_NONE, eb, sizeof eb, ebr, TXGATE_PAIRING),
             TXGATE_BAD_PAN);
    CHECK_EQ(check(NET_CH, bridge, 0xFFFEu, eb, sizeof eb, ebr, TXGATE_PAIRING), TXGATE_BAD_PAN);
    eb[3] = 0xFF;
    eb[4] = 0xFF;
    CHECK_EQ(check(NET_CH, bridge, MAC_PAN_NONE, eb, sizeof eb, ebr, TXGATE_PAIRING),
             TXGATE_BAD_PAN);
    eb[3] = 0xCD;
    eb[4] = 0xAB;
    uint8_t ebr2[27];
    memcpy(ebr2, ebr, sizeof ebr2);
    ebr2[4] = 0xCD; /* a request to one PAN only is not a joiner's */
    CHECK_EQ(check(NET_CH, bridge, MAC_PAN_TADO, eb, sizeof eb, ebr2, TXGATE_PAIRING),
             TXGATE_WRONG_ANSWER);
    CHECK_EQ(check(NET_CH, bridge, MAC_PAN_TADO, eb, sizeof eb, ebr, TXGATE_PAIRING), TXGATE_OK);

    /* Pairing on any other channel of the plan is refused. */
    for (unsigned ch = 0; ch <= 49; ch++) {
        n = mac_build_broadcast(&key, f, sizeof f, true, 3, own, 9, dgram, 20);
        CHECK_EQ(check((uint8_t)ch, own, MAC_PAN_TADO, f, n, NULL, TXGATE_PAIRING) == TXGATE_OK,
                 ch == NET_CH);
    }

    for (int v = TXGATE_OK; v <= TXGATE_BAD_PAN; v++) {
        CHECK(strcmp(txgate_reason((enum txgate_verdict)v), "?") != 0);
    }
}

/* Unicast Data, wake-up frames and beacons may go to any device: which ones are
 * ours is not the gate's to know. */
static void test_any_device(void) {
    uint8_t f[MAC_FRAME_MAX], dgram[40] = {0x7E, 0x33, 0xF0};

    /* Data: to the joiner, to the freedo vectors' device, and to the
     * joiner with any one bit of any byte changed; under either key, Frame Pending or not. */
    for (unsigned pend = 0; pend < 2; pend++) {
        size_t n =
            mac_build_data(&key, f, sizeof f, pend != 0, 1, joiner, own, 5, dgram, sizeof dgram);
        CHECK_EQ(check(NET_CH, own, MAC_PAN_TADO, f, n, NULL, 0), TXGATE_OK);
        CHECK_EQ(check(NET_CH, own, MAC_PAN_TADO, f, n, NULL, TXGATE_PAIRING), TXGATE_OK);
        n = mac_build_data(&key, f, sizeof f, pend != 0, 1, peer, own, 5, dgram, sizeof dgram);
        CHECK_EQ(check(NET_CH, own, MAC_PAN_TADO, f, n, NULL, 0), TXGATE_OK);
        CHECK_EQ(check(NET_CH, own, MAC_PAN_TADO, f, n, NULL, TXGATE_PAIRING), TXGATE_OK);
        for (unsigned b = 0; b < 8; b++) {
            for (unsigned bit = 0; bit < 8; bit++) {
                uint8_t to[8];
                memcpy(to, joiner, 8);
                to[b] ^= (uint8_t)(1u << bit);
                n = mac_build_data(
                    &key, f, sizeof f, pend != 0, 1, to, own, 5, dgram, sizeof dgram);
                CHECK(n > 0);
                if (memcmp(to, own, 8) != 0) {
                    CHECK_EQ(check(NET_CH, own, MAC_PAN_TADO, f, n, NULL, 0), TXGATE_OK);
                }
            }
        }
    }

    /* Wake-up: the joiner's short address and ff ff (a broadcast's train),
     * and any other. */
    static const uint8_t mine[2] = {0xb1, 0x0b}, bcast[2] = {0xFF, 0xFF};
    mac_build_wakeup(f, MAC_PAN_TADO, 7, mine, 100);
    CHECK_EQ(check(NET_CH, own, MAC_PAN_TADO, f, MAC_WAKE_LEN, NULL, 0), TXGATE_OK);
    mac_build_wakeup(f, MAC_PAN_TADO, 7, bcast, 0);
    CHECK_EQ(check(NET_CH, own, MAC_PAN_TADO, f, MAC_WAKE_LEN, NULL, TXGATE_PAIRING), TXGATE_OK);
    static const uint8_t others[][2] = {
        {0x0b, 0xb1}, /* the joiner's bytes in the other order */
        {0xb1, 0x0a},
        {0xb0, 0x0b},
        {0x12, 0x34},
        {0xFF, 0xFE},
        {0x00, 0x00},
    };
    for (size_t k = 0; k < N(others); k++) {
        mac_build_wakeup(f, MAC_PAN_TADO, 7, others[k], 100);
        CHECK_EQ(check(NET_CH, own, MAC_PAN_TADO, f, MAC_WAKE_LEN, NULL, 0), TXGATE_OK);
    }
    /* The device of the freedo vectors: its short address as csl.c builds it. */
    uint8_t ps[2] = {peer[1], peer[0]};
    mac_build_wakeup(f, MAC_PAN_TADO, 7, ps, 100);
    CHECK_EQ(check(NET_CH, own, MAC_PAN_TADO, f, MAC_WAKE_LEN, NULL, 0), TXGATE_OK);

    /* Beacon: freedo's request from the joiner passes (test_frame_rules),
     * and so does the same request from another device, with the beacon
     * addressed to it. */
    static const uint8_t bridge[8] = {0x09, 0xa1, 0xce, 0xfa, 0x07, 0xc5, 0x1b, 0x00};
    uint8_t              ebr[27]   = {
        0x0b, 0xe8, 0x7b, 0xff, 0xff, 0xff, 0xff, 0x0b, 0xb1, 0xce, 0xfa, 0x07, 0xc5, 0x1b,
        0x00, 0x04, 0x58, 0x14, 0x63, 0xf9, 0x01, 0x47, 0xed, 0x74, 0xca, 0xf1, 0xbd,
    };
    uint8_t eb[32] = {
        0x18, 0xec, 0x59, 0xcd, 0xab, 0x0b, 0xb1, 0xce, 0xfa, 0x07, 0xc5,
        0x1b, 0x00, 0x09, 0xa1, 0xce, 0x08, 0x5a, 0x08, 0x64, 0xb7, 0x71,
        0x9c, 0x19, 0xe3, 0x42, 0x85, 0xc9, 0xcd, 0xed, 0x7e, 0xc2,
    };
    CHECK_EQ(check(NET_CH, bridge, MAC_PAN_TADO, eb, sizeof eb, ebr, TXGATE_PAIRING), TXGATE_OK);
    for (unsigned b = 0; b < 8; b++) {
        ebr[7 + b] ^= 0x10;
        eb[5 + b] ^= 0x10;
        CHECK_EQ(check(NET_CH, bridge, MAC_PAN_TADO, eb, sizeof eb, ebr, TXGATE_PAIRING),
                 TXGATE_OK);
        ebr[7 + b] ^= 0x10;
        eb[5 + b] ^= 0x10;
    }
    CHECK_EQ(check(NET_CH, bridge, MAC_PAN_TADO, eb, sizeof eb, ebr, TXGATE_PAIRING), TXGATE_OK);

    /* Broadcasts and our Enhanced ACK are not unicast of ours: unchanged. */
    size_t n = mac_build_broadcast(&key, f, sizeof f, true, 3, own, 9, dgram, 20);
    CHECK_EQ(check(NET_CH, own, MAC_PAN_TADO, f, n, NULL, TXGATE_PAIRING), TXGATE_OK);
    CHECK_EQ(check(NET_CH,
                   v_ack[0].own.p,
                   MAC_PAN_TADO,
                   v_ack[0].ack.p,
                   MAC_ACK_LEN,
                   v_ack[0].data_hdr.p,
                   0),
             TXGATE_OK);
}

int main(void) {
    ccm_set_key(&key, v_key.p);
    memcpy(own, v_ack[0].own.p, 8);
    memcpy(peer, v_ack[0].peer.p, 8);
    test_channel();
    test_ack_rule();
    test_frame_rules();
    test_any_device();
    return TEST_REPORT(TEST_NAME);
}
