/* The message queue (src/msgq.h) with its writer and its reader running at the
 * same time, as on a processor with two cores. Built with the thread sanitizer,
 * which reports any byte that one side may use before the other has published
 * it, also on a computer where that would never show. */
#include "msgq.h"
#include "test.h"

#include <pthread.h>
#include <sched.h>

#define MESSAGES 30000u

static uint8_t     store[256];
static struct msgq q;

/* Message i has a length and bytes that follow from i alone. */
static size_t make(uint32_t i, uint8_t out[64]) {
    size_t n = 4u + i % 57u;
    for (size_t k = 0; k < n; k++) {
        out[k] = (uint8_t)(i * 7u + k);
    }
    memcpy(out, &i, 4);
    return n;
}

static void *writer(void *arg) {
    (void)arg;
    uint8_t m[64];
    for (uint32_t i = 0; i < MESSAGES; i++) {
        const size_t n = make(i, m);
        while (msgq_room(&q) < n) {
            sched_yield();
        }
        if (!msgq_put(&q, m, 3, m + 3, n - 3u)) {
            return "refused though there was room";
        }
    }
    return NULL;
}

int main(void) {
    msgq_init(&q, store, sizeof store);
    pthread_t t;
    CHECK_EQ(pthread_create(&t, NULL, writer, NULL), 0);
    unsigned wrong = 0;
    for (uint32_t i = 0; i < MESSAGES; i++) {
        uint8_t got[64], want[64];
        size_t  n;
        while ((n = msgq_peek(&q, got, sizeof got)) == 0) {
            sched_yield();
        }
        wrong += n != make(i, want) || memcmp(got, want, n) != 0;
        msgq_pop(&q);
    }
    void *why = NULL;
    CHECK_EQ(pthread_join(t, &why), 0);
    CHECK(why == NULL);
    CHECK_EQ(wrong, 0);
    CHECK_EQ(msgq_peek(&q, store, 0), 0);
    return TEST_REPORT("test_msgq");
}
