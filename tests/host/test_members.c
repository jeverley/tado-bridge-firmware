/* Host tests for bridge/core/members.c: the devices of our network, which a message
 * to a device is checked against, and which of them are neighbours. Addresses
 * are made up. */
#include "members.h"

#include "test.h"

#include <stdint.h>

static void addr(uint8_t a[16], uint8_t last) {
    static const uint8_t base[16] = {
        0xFE, 0x80, 0, 0, 0, 0, 0, 0, 0x02, 0x1b, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00};
    memcpy(a, base, 16);
    a[15] = last;
}

static void test_members(void) {
    struct members s;
    uint8_t        a[16], b[16], g[16];
    members_init(&s);
    addr(a, 1);
    addr(b, 2);
    CHECK(!members_has(&s, a));
    members_heard(&s, a, 1000u);
    CHECK(members_has(&s, a));
    CHECK(!members_has(&s, b));

    /* Only link-local addresses: a global one is ignored and never found,
     * even with the identifier of a member. */
    memcpy(g, a, 16);
    g[0] = 0x20;
    g[1] = 0x01;
    CHECK(!members_has(&s, g));
    addr(g, 3);
    g[7] = 1; /* fe80:0:0:1::/64 is not fe80::/64 */
    members_heard(&s, g, 1000u);
    CHECK(!members_has(&s, g));
    g[7] = 0;
    CHECK(!members_has(&s, g));

    /* Full: one device more than MEMBERS_MAX takes the place of the one
     * heard longest ago; hearing a member again keeps it. The clock wraps
     * on the way. */
    members_init(&s);
    uint32_t t0 = 0xFFFFFF00u;
    for (uint8_t i = 0; i < MEMBERS_MAX; i++) {
        addr(a, (uint8_t)(10u + i));
        members_heard(&s, a, t0 + i * 10u); /* 10 oldest, 10 + MEMBERS_MAX - 1 newest */
    }
    addr(a, 10);
    members_heard(&s, a, t0 + 5000u); /* 10 heard again: 11 is the oldest now */
    addr(b, 99);
    /* members_heard_left() names the one that left (#65 review nit 2): a
     * member heard again, or a new one with room, pushes nobody out. */
    uint8_t left[8] = {0};
    addr(a, 12);
    CHECK(!members_heard_left(&s, a, t0 + 5500u, left));
    CHECK(members_heard_left(&s, b, t0 + 6000u, left));
    addr(a, 11);
    CHECK_MEM(left, a + 8, 8);
    CHECK(!members_heard_left(&s, b, t0 + 6001u, left));
    CHECK(members_has(&s, b));
    addr(a, 10);
    CHECK(members_has(&s, a));
    addr(a, 11);
    CHECK(!members_has(&s, a));
    struct members e;
    members_init(&e);
    CHECK(!members_heard_left(&e, a, 1u, left));
    g[7] = 1;
    CHECK(!members_heard_left(&e, g, 1u, left)); /* not link-local: ignored */
    g[7] = 0;
    for (uint8_t i = 2; i < MEMBERS_MAX; i++) {
        addr(a, (uint8_t)(10u + i));
        CHECK(members_has(&s, a));
    }

    /* The zeroed static of src/server/session.c is the empty set, as after
     * members_init(). */
    static struct members z;
    addr(a, 0);
    CHECK(!members_has(&z, a));
    memset(a + 8, 0, 8); /* fe80:: with identifier 0: no used entry matches */
    CHECK(!members_has(&z, a));
}

/* Neighbours are the members heard since the boot and in the last hour;
 * leaving them does not end the membership. */
static void test_neighbours(void) {
    struct members s;
    uint8_t        a[16], b[16];
    members_init(&s);
    addr(a, 1);
    addr(b, 2);
    uint32_t t = 0xFFFFF000u; /* the clock wraps on the way */
    members_heard(&s, a, t);  /* from the device list */
    CHECK(members_has(&s, a));
    CHECK_EQ(members_neighbours(&s), 0);
    CHECK(!members_expire(&s, 1000u, t + 5000u)); /* no neighbour to lose */
    CHECK(members_heard_neighbour(&s, a, t + 5000u));
    CHECK(!members_heard_neighbour(&s, a, t + 6000u));
    CHECK(members_heard_neighbour(&s, b, t + 6500u));
    CHECK_EQ(members_neighbours(&s), 2);
    CHECK(!members_expire(&s, 1000u, t + 6999u));
    CHECK(members_expire(&s, 1000u, t + 7000u));
    CHECK_EQ(members_neighbours(&s), 1);
    CHECK(members_has(&s, a)); /* still ours */
    CHECK(members_heard_neighbour(&s, a, t + 8000u));
    uint8_t far[16] = {0x20, 0x01};
    CHECK(!members_heard_neighbour(&s, far, t));

    /* A full set: the newcomer does not take over the mark of the one that
     * left. */
    members_init(&s);
    for (uint8_t i = 0; i < MEMBERS_MAX; i++) {
        addr(a, (uint8_t)(100u + i));
        CHECK(members_heard_neighbour(&s, a, 1000u + i));
    }
    members_heard(&s, b, 2000u);
    CHECK_EQ(members_neighbours(&s), MEMBERS_MAX - 1u);
    CHECK(members_heard_neighbour(&s, b, 2001u));
    CHECK_EQ(members_neighbours(&s), MEMBERS_MAX);
}

int main(void) {
    test_members();
    test_neighbours();
    return TEST_REPORT(TEST_NAME);
}
