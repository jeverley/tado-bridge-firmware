/* Host tests for the ADK's run loop, timers and clock on the net task
 * (src/homekit/hk_runloop.h): timers fire in deadline order and, on equal
 * deadlines, in registration order; never from Register, never twice, not
 * after Deregister; one registered by a callback waits for the next poll;
 * the pool's limit; the clock across the 32-bit wrap; callbacks with their
 * context copied, in order, bounded, one queued by a callback deferred. */
#include "hk_runloop.h"

#include "HAPPlatform.h"

#include "test.h"

static uint32_t now_ms;
static unsigned locks, wakes;

uint32_t hk_runloop_port_ms(void) {
    return now_ms;
}
void hk_runloop_port_lock(void) {
    CHECK_EQ(locks, 0);
    locks++;
}
void hk_runloop_port_unlock(void) {
    CHECK_EQ(locks, 1);
    locks--;
}
void hk_runloop_port_wake(void) {
    wakes++;
}

static char     fired[64];
static unsigned n_fired;

static void on_timer(HAPPlatformTimerRef t, void *ctx) {
    (void)t;
    fired[n_fired++] = *(const char *)ctx;
}

static HAPPlatformTimerRef chained;
static void                on_timer_chain(HAPPlatformTimerRef t, void *ctx) {
    on_timer(t, ctx);
    static const char c = 'z';
    /* Already due, but registered during the poll: the next poll fires it. */
    CHECK(HAPPlatformTimerRegister(&chained, 0, on_timer, (void *)&c) == kHAPError_None);
}

static void test_timers(void) {
    static const char a = 'a', b = 'b', c = 'c', d = 'd', e = 'e';
    HAPPlatformTimerRef ta, tb, tc, td, te;
    now_ms = 1000;
    CHECK_EQ(hk_runloop_next_ms(), UINT32_MAX);
    CHECK(HAPPlatformTimerRegister(&tc, 1300, on_timer, (void *)&c) == kHAPError_None);
    CHECK(HAPPlatformTimerRegister(&ta, 1100, on_timer, (void *)&a) == kHAPError_None);
    CHECK(HAPPlatformTimerRegister(&tb, 1100, on_timer, (void *)&b) == kHAPError_None);
    CHECK(HAPPlatformTimerRegister(&td, 900, on_timer, (void *)&d) == kHAPError_None); /* already due */
    CHECK(HAPPlatformTimerRegister(&te, 1200, on_timer, (void *)&e) == kHAPError_None);
    CHECK(ta && tb && tc && td && te && ta != tb);
    CHECK_EQ(n_fired, 0); /* never from Register */
    CHECK_EQ(hk_runloop_next_ms(), 0);

    HAPPlatformTimerDeregister(te);
    hk_runloop_poll();
    CHECK_EQ(n_fired, 1);
    CHECK_EQ(fired[0], 'd');
    CHECK_EQ(hk_runloop_next_ms(), 100);

    now_ms = 1300;
    hk_runloop_poll();
    CHECK_EQ(n_fired, 4);
    CHECK(fired[1] == 'a' && fired[2] == 'b' && fired[3] == 'c'); /* e deregistered */
    hk_runloop_poll();
    CHECK_EQ(n_fired, 4); /* never twice */
    CHECK_EQ(hk_runloop_timers(), 0);

    /* A timer registered by a callback waits for the next poll. */
    static const char y = 'y';
    HAPPlatformTimerRef ty;
    CHECK(HAPPlatformTimerRegister(&ty, 1300, on_timer_chain, (void *)&y) == kHAPError_None);
    hk_runloop_poll();
    CHECK_EQ(n_fired, 5);
    CHECK_EQ(fired[4], 'y');
    hk_runloop_poll();
    CHECK_EQ(n_fired, 6);
    CHECK_EQ(fired[5], 'z');

    /* The pool's limit. */
    HAPPlatformTimerRef many[HK_TIMERS + 1];
    for (unsigned i = 0; i < HK_TIMERS; i++) {
        CHECK(HAPPlatformTimerRegister(&many[i], 5000, on_timer, (void *)&a) == kHAPError_None);
    }
    CHECK(HAPPlatformTimerRegister(&many[HK_TIMERS], 5000, on_timer, (void *)&a)
          == kHAPError_OutOfResources);
    CHECK_EQ(many[HK_TIMERS], 0);
    for (unsigned i = 0; i < HK_TIMERS; i++) {
        HAPPlatformTimerDeregister(many[i]);
    }
    CHECK_EQ(hk_runloop_timers(), 0);
}

static void test_clock(void) {
    now_ms      = 0xFFFFFF00u;
    HAPTime t0  = HAPPlatformClockGetCurrent();
    now_ms      = 0x00000100u; /* wrapped */
    HAPTime t1  = HAPPlatformClockGetCurrent();
    CHECK(t1 > t0);
    CHECK_EQ(t1 - t0, 0x200);
    /* A timer across the wrap. */
    static const char w = 'w';
    HAPPlatformTimerRef tw;
    CHECK(HAPPlatformTimerRegister(&tw, t1 + 50, on_timer, (void *)&w) == kHAPError_None);
    unsigned before = n_fired;
    now_ms += 49;
    hk_runloop_poll();
    CHECK_EQ(n_fired, before);
    now_ms += 1;
    hk_runloop_poll();
    CHECK_EQ(n_fired, before + 1);
}

static char     got[16];
static unsigned n_got;

static void on_cb(void *ctx, size_t size) {
    CHECK(ctx != NULL && size == 4);
    got[n_got++] = ((const char *)ctx)[0];
}

static void on_cb_requeue(void *ctx, size_t size) {
    CHECK(ctx == NULL && size == 0);
    got[n_got++] = '!';
    char k[4] = {'r', 0, 0, 0};
    CHECK(HAPPlatformRunLoopScheduleCallback(on_cb, k, sizeof k) == kHAPError_None);
}

static void test_callbacks(void) {
    char k[4] = {'1', 0, 0, 0};
    CHECK(HAPPlatformRunLoopScheduleCallback(on_cb, k, sizeof k) == kHAPError_None);
    k[0] = '2'; /* the context was copied */
    CHECK(HAPPlatformRunLoopScheduleCallback(on_cb, k, sizeof k) == kHAPError_None);
    CHECK(wakes == 2 && n_got == 0);
    uint8_t big[HK_CALLBACK_CTX + 1] = {0};
    CHECK(HAPPlatformRunLoopScheduleCallback(on_cb, big, sizeof big) == kHAPError_OutOfResources);
    hk_runloop_poll();
    CHECK(n_got == 2 && got[0] == '1' && got[1] == '2');

    CHECK(HAPPlatformRunLoopScheduleCallback(on_cb_requeue, NULL, 0) == kHAPError_None);
    hk_runloop_poll();
    CHECK(n_got == 3 && got[2] == '!');
    CHECK_EQ(hk_runloop_callbacks(), 1);
    hk_runloop_poll();
    CHECK(n_got == 4 && got[3] == 'r');

    for (unsigned i = 0; i < HK_CALLBACKS; i++) {
        CHECK(HAPPlatformRunLoopScheduleCallback(on_cb, k, sizeof k) == kHAPError_None);
    }
    CHECK(HAPPlatformRunLoopScheduleCallback(on_cb, k, sizeof k) == kHAPError_OutOfResources);
    hk_runloop_poll();
    CHECK_EQ(n_got, 4 + HK_CALLBACKS);
    CHECK_EQ(hk_runloop_callbacks(), 0);
}

int main(void) {
    test_timers();
    test_clock();
    test_callbacks();
    CHECK_EQ(locks, 0);
    return TEST_REPORT("test_hk_runloop");
}
