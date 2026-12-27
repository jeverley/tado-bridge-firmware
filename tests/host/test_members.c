/* Host tests for bridge/core/members.c over a stand-in device list. */
#include "members.h"

#include "board_interface.h"
#include "test.h"

#include <stdint.h>

static struct board_device dev[MEMBERS_MAX];
static bool                used[MEMBERS_MAX];

bool board_device_get(unsigned slot, struct board_device *out) {
    if (slot >= MEMBERS_MAX || !used[slot]) {
        return false;
    }
    *out = dev[slot];
    return true;
}

static void addr(uint8_t a[16], uint8_t last) {
    static const uint8_t base[16] = {
        0xFE, 0x80, 0, 0, 0, 0, 0, 0, 0x02, 0x1b, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00};
    memcpy(a, base, 16);
    a[15] = last;
}

/* As src/devlist.c: another device in a slot flips its generation. */
static void put(unsigned slot, uint8_t last) {
    uint8_t a[16];
    addr(a, last);
    memcpy(dev[slot].iid, a + 8, 8);
    dev[slot].gen = !dev[slot].gen;
    used[slot]    = true;
}

int main(void) {
    static struct members s;
    uint8_t               a[16], b[16], c[16], iid[8];
    addr(a, 1);
    addr(b, 2);
    addr(c, 3);
    members_init(&s);
    CHECK(!members_has(a));
    CHECK(!members_heard_neighbour(&s, a, 1u)); /* not listed */
    CHECK_EQ(members_neighbours(&s), 0);
    put(0, 1);
    put(63, 2);
    CHECK(members_has(a) && members_has(b) && !members_has(c));
    a[7] = 1;
    CHECK(!members_has(a)); /* not fe80::/64 */
    a[7] = 0;

    uint32_t t = 0xFFFFF000u; /* the clock wraps on the way */
    members_heard(&s, a, t);
    CHECK_EQ(members_neighbours(&s), 0);
    CHECK(!members_expire(&s, 1000u, t + 5000u));
    CHECK(members_heard_neighbour(&s, a, t + 5000u));
    CHECK(!members_heard_neighbour(&s, a, t + 6000u));
    CHECK(members_heard_neighbour(&s, b, t + 6500u));
    CHECK_EQ(members_neighbours(&s), 2);
    CHECK(members_neighbour_get(&s, 63, iid));
    CHECK_MEM(iid, b + 8, 8);
    CHECK(!members_expire(&s, 1000u, t + 6999u));
    CHECK(members_expire(&s, 1000u, t + 7000u));
    CHECK_EQ(members_neighbours(&s), 1);
    CHECK(members_has(a));

    /* The slot goes to another device: it is no neighbour until heard, the
     * old one is not ours, and the newcomer does not take its mark over. */
    put(63, 3);
    CHECK(!members_has(b) && members_has(c));
    CHECK(!members_neighbour_get(&s, 63, iid));
    CHECK(members_expire(&s, 100000u, t + 7050u)); /* the next pass sees it */
    CHECK_EQ(members_neighbours(&s), 0);
    put(63, 2);
    put(63, 3); /* twice more: nothing comes back */
    CHECK(!members_neighbour_get(&s, 63, iid));
    members_heard(&s, c, t + 7100u);
    CHECK(!members_neighbour_get(&s, 63, iid));
    CHECK_EQ(members_neighbours(&s), 0);
    CHECK(members_heard_neighbour(&s, c, t + 7200u));
    CHECK(members_neighbour_get(&s, 63, iid));
    CHECK_MEM(iid, c + 8, 8);
    CHECK_EQ(members_neighbours(&s), 1);

    /* The newcomer is heard before a pass has seen the change: the old one's
     * mark is not its own, whichever way it is heard first. */
    put(63, 2);
    CHECK(members_heard_neighbour(&s, b, t + 7210u));
    CHECK_EQ(members_neighbours(&s), 1);
    put(63, 3);
    members_heard(&s, c, t + 7220u);
    CHECK(!members_neighbour_get(&s, 63, iid));
    CHECK_EQ(members_neighbours(&s), 0);
    CHECK(members_heard_neighbour(&s, c, t + 7230u));

    /* Another network: the list is empty, and generations start again. */
    memset(used, 0, sizeof used);
    memset(dev, 0, sizeof dev);
    CHECK(members_expire(&s, 100000u, t + 7300u));
    CHECK_EQ(members_neighbours(&s), 0);

    /* All slots at once. */
    members_init(&s);
    for (unsigned i = 0; i < MEMBERS_MAX; i++) {
        put(i, (uint8_t)(10u + i));
        addr(a, (uint8_t)(10u + i));
        CHECK(members_heard_neighbour(&s, a, i));
    }
    CHECK_EQ(members_neighbours(&s), MEMBERS_MAX);
    return TEST_REPORT(TEST_NAME);
}
