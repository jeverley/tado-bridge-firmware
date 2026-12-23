/* The joiner report (#41). See pair_found.h. */
#include "pair_found.h"

#include "mbedtls/platform_util.h"

#include <string.h>

/* --- Queue ---------------------------------------------------------------------- */
/* head is written by the poster only, tail by the sender only; a slot is
 * written by the poster, before the release of head that hands it over,
 * and then only by the sender, which wipes it before the release of tail
 * that gives it back. The counters run freely: PAIR_FOUND_QUEUE divides
 * 2^32. */
static struct pair_found_report q[PAIR_FOUND_QUEUE];
static uint32_t                 head, tail, full;

enum pair_found_post pair_found_post(const uint8_t ipv6[16], const uint8_t *key) {
    uint32_t h = head;
    uint32_t t = __atomic_load_n(&tail, __ATOMIC_ACQUIRE);
    /* Slot t is the report being sent (or about to be): not compared. A
     * tail that has moved on meanwhile only means one slot less compared. */
    for (uint32_t i = t + 1u; i - t < h - t; i++) {
        if (memcmp(q[i % PAIR_FOUND_QUEUE].ipv6, ipv6, 16) == 0) {
            return PAIR_FOUND_ALREADY;
        }
    }
    if (h - t >= PAIR_FOUND_QUEUE) {
        __atomic_store_n(&full, full + 1u, __ATOMIC_RELAXED);
        return PAIR_FOUND_FULL;
    }
    struct pair_found_report *r = &q[h % PAIR_FOUND_QUEUE];
    memcpy(r->ipv6, ipv6, 16);
    r->has_key = key != NULL;
    if (key) {
        memcpy(r->key, key, PAIR_FOUND_KEY_LEN);
    } else {
        memset(r->key, 0, PAIR_FOUND_KEY_LEN);
    }
    __atomic_store_n(&head, h + 1u, __ATOMIC_RELEASE);
    return PAIR_FOUND_QUEUED;
}

bool pair_found_peek(struct pair_found_report *r) {
    uint32_t t = tail;
    if (__atomic_load_n(&head, __ATOMIC_ACQUIRE) == t) {
        return false;
    }
    if (r) {
        *r = q[t % PAIR_FOUND_QUEUE];
    }
    return true;
}

void pair_found_pop(void) {
    uint32_t t = tail;
    if (__atomic_load_n(&head, __ATOMIC_ACQUIRE) != t) {
        mbedtls_platform_zeroize(&q[t % PAIR_FOUND_QUEUE], sizeof q[0]);
        __atomic_store_n(&tail, t + 1u, __ATOMIC_RELEASE);
    }
}

uint32_t pair_found_full_count(void) {
    return __atomic_load_n(&full, __ATOMIC_RELAXED);
}

bool pair_found_unsent(const uint8_t ipv6[16], bool first_sent) {
    uint32_t t = tail;
    uint32_t h = __atomic_load_n(&head, __ATOMIC_ACQUIRE);
    /* Slots from tail to head are the poster's no more: read safely. */
    for (uint32_t i = t + (first_sent ? 1u : 0u); i - t < h - t; i++) {
        if (memcmp(q[i % PAIR_FOUND_QUEUE].ipv6, ipv6, 16) == 0) {
            return true;
        }
    }
    return false;
}
