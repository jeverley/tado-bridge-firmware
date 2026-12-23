/* Host tests for src/pair_found.c: the queue of devices that have just paired
 * (#41, #62), from the radio task to the net task. Addresses and the key are
 * made up. */
#include "pair_found.h"

#include "test.h"

#include <stdint.h>

static const uint8_t ipv6[16] = {
    0xfe, 0x80, 0, 0, 0, 0, 0, 0, 0x02, 0x1b, 0xc5, 0x00, 0x01, 0x02, 0x03, 0x04};
static const uint8_t ipv6_b[16] = {
    0xfe, 0x80, 0, 0, 0, 0, 0, 0, 0x02, 0x1b, 0xc5, 0x00, 0x09, 0x09, 0x09, 0x09};
static const uint8_t key[16] = {
    0x10, 0x21, 0x32, 0x43, 0x54, 0x65, 0x76, 0x87, 0x98, 0xa9, 0xba, 0xcb, 0xdc, 0xed, 0xfe, 0x0f};

static bool all_zero(const uint8_t *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (b[i] != 0u) {
            return false;
        }
    }
    return true;
}

static void test_queue(void) {
    struct pair_found_report got;
    CHECK(!pair_found_peek(&got) && !pair_found_peek(NULL));
    pair_found_pop(); /* nothing to pop: no effect */
    CHECK(!pair_found_peek(&got));

    CHECK_EQ(pair_found_post(ipv6, key), PAIR_FOUND_QUEUED);
    CHECK(pair_found_peek(NULL)); /* asks alone */
    CHECK(pair_found_peek(&got));
    CHECK_MEM(got.ipv6, ipv6, 16);
    CHECK(got.has_key);
    CHECK_MEM(got.key, key, 16);
    /* The same device again while its report is the one being sent: a
     * second report (it paired again); once more: already waiting. */
    CHECK(pair_found_unsent(ipv6, false) && !pair_found_unsent(ipv6, true));
    CHECK(!pair_found_unsent(ipv6_b, false));
    CHECK_EQ(pair_found_post(ipv6, key), PAIR_FOUND_QUEUED);
    CHECK(pair_found_unsent(ipv6, true));
    CHECK_EQ(pair_found_post(ipv6, NULL), PAIR_FOUND_ALREADY);
    CHECK_EQ(pair_found_post(ipv6_b, NULL), PAIR_FOUND_QUEUED);
    uint8_t c[16];
    memcpy(c, ipv6_b, 16);
    c[15] = 0x0a;
    CHECK_EQ(pair_found_post(c, key), PAIR_FOUND_QUEUED);
    /* Several devices of one window (#62): each its own report, up to
     * PAIR_FOUND_QUEUE (8). */
    CHECK_EQ(PAIR_FOUND_QUEUE, 8);
    for (unsigned i = 4; i < PAIR_FOUND_QUEUE; i++) {
        c[15] = (uint8_t)(0x20 + i);
        CHECK_EQ(pair_found_post(c, key), PAIR_FOUND_QUEUED);
    }
    /* Full at PAIR_FOUND_QUEUE: counted, nothing replaced. */
    c[15] = 0x0b;
    CHECK_EQ(pair_found_full_count(), 0);
    CHECK_EQ(pair_found_post(c, key), PAIR_FOUND_FULL);
    CHECK_EQ(pair_found_full_count(), 1);
    CHECK(pair_found_peek(&got));
    CHECK_MEM(got.ipv6, ipv6, 16); /* still the first */

    /* In order, each until popped; a slot posted without a key has none. */
    pair_found_pop();
    CHECK(pair_found_peek(&got) && memcmp(got.ipv6, ipv6, 16) == 0 && got.has_key);
    pair_found_pop();
    CHECK(pair_found_peek(&got) && memcmp(got.ipv6, ipv6_b, 16) == 0 && !got.has_key);
    CHECK(all_zero(got.key, 16));
    pair_found_pop();
    CHECK(pair_found_peek(&got) && got.ipv6[15] == 0x0a && got.has_key);
    pair_found_pop();
    for (unsigned i = 4; i < PAIR_FOUND_QUEUE; i++) {
        CHECK(pair_found_peek(&got) && got.ipv6[15] == 0x20 + i && got.has_key);
        pair_found_pop();
    }
    CHECK(!pair_found_peek(&got));

    /* Many rounds: the counters run on, the ring wraps; the slots popped
     * hold no key. */
    for (unsigned i = 0; i < 1000u; i++) {
        c[14] = (uint8_t)i;
        CHECK_EQ(pair_found_post(c, key), PAIR_FOUND_QUEUED);
        CHECK(pair_found_peek(&got) && got.ipv6[14] == (uint8_t)i);
        pair_found_pop();
    }
    CHECK(!pair_found_peek(&got));
    CHECK_EQ(pair_found_full_count(), 1);
}

int main(void) {
    test_queue();
    return TEST_REPORT("test_pair_found");
}
