/* The devices of our network. See members.h. */
#include "members.h"

#include "board_interface.h"

#include <string.h>

_Static_assert(MEMBERS_MAX <= 64u, "a bit for each slot");

static int find(const uint8_t ipv6[16], struct board_device *d) {
    static const uint8_t ll[8] = {0xFE, 0x80, 0, 0, 0, 0, 0, 0};
    for (unsigned i = 0; memcmp(ipv6, ll, sizeof ll) == 0 && i < MEMBERS_MAX; i++) {
        if (board_device_get(i, d) && memcmp(d->iid, ipv6 + 8, 8) == 0) {
            return (int)i;
        }
    }
    return -1;
}

bool members_has(const uint8_t ipv6[16]) {
    struct board_device d;
    return find(ipv6, &d) >= 0;
}

#if !defined BRIDGE_COORDINATOR || !BRIDGE_COORDINATOR
/* --- When each was last heard ---------------------------------------------------- */
void members_init(struct members *s) {
    memset(s, 0, sizeof *s);
}

/* Slot i still holds the device that was heard as a neighbour. */
static bool is_neighbour(const struct members *s, unsigned i, bool gen) {
    return (s->neighbour >> i & 1u) && (s->gen >> i & 1u) == gen;
}

static int heard(struct members *s, const uint8_t ipv6[16], uint32_t now_ms, bool *was) {
    struct board_device d;
    int                 i = find(ipv6, &d);
    if (i < 0) {
        return -1;
    }
    const uint64_t bit = (uint64_t)1 << i;
    *was               = is_neighbour(s, (unsigned)i, d.gen);
    if (!*was) {
        s->neighbour &= ~bit; /* the slot's last device's */
    }
    s->gen         = d.gen ? s->gen | bit : s->gen & ~bit;
    s->heard_ms[i] = now_ms;
    return i;
}

void members_heard(struct members *s, const uint8_t ipv6[16], uint32_t now_ms) {
    bool was;
    (void)heard(s, ipv6, now_ms, &was);
}

bool members_heard_neighbour(struct members *s, const uint8_t ipv6[16], uint32_t now_ms) {
    bool was;
    int  i = heard(s, ipv6, now_ms, &was);
    if (i < 0 || was) {
        return false;
    }
    s->neighbour |= (uint64_t)1 << i;
    return true;
}

bool members_expire(struct members *s, uint32_t max_ms, uint32_t now_ms) {
    bool gone = false;
    for (unsigned i = 0; i < MEMBERS_MAX; i++) {
        struct board_device d;
        /* Not heard, or its slot has gone to another device, or the list to
         * another network. */
        if ((s->neighbour >> i & 1u)
            && (now_ms - s->heard_ms[i] >= max_ms || !board_device_get(i, &d)
                || !is_neighbour(s, i, d.gen))) {
            s->neighbour &= ~((uint64_t)1 << i);
            gone = true;
        }
    }
    return gone;
}

bool members_neighbour_get(const struct members *s, unsigned i, uint8_t iid[8]) {
    struct board_device d;
    if (i >= MEMBERS_MAX || !(s->neighbour >> i & 1u) || !board_device_get(i, &d)
        || !is_neighbour(s, i, d.gen)) {
        return false;
    }
    memcpy(iid, d.iid, 8);
    return true;
}

unsigned members_neighbours(const struct members *s) {
    unsigned n = 0;
    for (uint64_t b = s->neighbour; b; b &= b - 1u) {
        n++;
    }
    return n;
}
#endif
