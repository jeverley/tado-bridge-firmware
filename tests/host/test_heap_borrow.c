/* Host tests for src/heap_borrow.c, over FreeRTOS's real heap_4.c with the
 * heap size the images have: a buffer is lent only while HEAP_BORROW_KEEP
 * stays free, a short or broken-up heap gives NULL and never reaches the
 * malloc-failed hook, which panics on the bridge. */
#include "heap_borrow.h"

#include "FreeRTOS.h"
#include "task.h"
#include "test.h"

#include <string.h>

static int suspended, max_suspended;
void       vTaskSuspendAll(void) {
    suspended++;
    max_suspended = suspended > max_suspended ? suspended : max_suspended;
}
BaseType_t xTaskResumeAll(void) {
    CHECK(suspended > 0);
    suspended--;
    return pdFALSE;
}

static unsigned failed;
void            vApplicationMallocFailedHook(void) {
    failed++;
}

int main(void) {
    /* Room for it and what is kept: lent, and all of it usable. */
    void *all = pvPortMalloc(64);
    CHECK(all != NULL);
    const size_t start = xPortGetFreeHeapSize();
    uint8_t     *b     = heap_borrow(1536);
    CHECK(b != NULL);
    memset(b, 0xA5, 1536);
    CHECK(xPortGetFreeHeapSize() >= HEAP_BORROW_KEEP && max_suspended >= 1);
    heap_give_back(b);
    CHECK_EQ(xPortGetFreeHeapSize(), start);

    /* Down to the last byte that may be lent: what is kept always stays. */
    for (size_t left = HEAP_BORROW_KEEP + 2048u; left > HEAP_BORROW_KEEP - 2048u; left -= 8u) {
        void *used = pvPortMalloc(start - left);
        CHECK(used != NULL);
        size_t before = xPortGetFreeHeapSize();
        void  *p      = heap_borrow(1024);
        if (p != NULL) {
            CHECK(xPortGetFreeHeapSize() >= HEAP_BORROW_KEEP);
            heap_give_back(p);
        } else {
            CHECK(before < HEAP_BORROW_KEEP + 1024u + 64u);
        }
        CHECK_EQ(xPortGetFreeHeapSize(), before);
        vPortFree(used);
    }

    /* Enough free in all, but in pieces too small. */
    void  *piece[64], *gap[64];
    size_t n = 0;
    while (n < 64u && xPortGetFreeHeapSize() > 1200u) {
        piece[n] = pvPortMalloc(700);
        gap[n]   = pvPortMalloc(16);
        CHECK(piece[n] != NULL && gap[n] != NULL);
        n++;
    }
    void *rest = pvPortMalloc(xPortGetFreeHeapSize() - 64u);
    for (size_t i = 0; i < n; i++) {
        vPortFree(piece[i]);
    }
    CHECK(xPortGetFreeHeapSize() > HEAP_BORROW_KEEP + 2048u);
    CHECK(heap_borrow(1024) == NULL);
    CHECK(rest != NULL);

    CHECK_EQ(failed, 0);
    CHECK_EQ(suspended, 0);
    return TEST_REPORT("test_heap_borrow");
}
