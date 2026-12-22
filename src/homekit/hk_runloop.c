/* The ADK's run loop, timers and clock on the net task
 * (src/homekit/hk_runloop.h). */
#include "hk_runloop.h"

#include "HAPPlatform.h"

#include <string.h>

/* --- Clock --------------------------------------------------------------------- */
/* The 32-bit millisecond count extended to 64 bits. The net task reads it
 * at least every POLL_MS (src/net.c), far more often than every 49 days, so
 * no wrap is missed. Never backwards, as HAPPlatformClock.h requires. */
static uint32_t clock_last;
static uint64_t clock_high;

HAPTime HAPPlatformClockGetCurrent(void) {
    uint32_t ms = hk_runloop_port_ms();
    if (ms < clock_last) {
        clock_high += (uint64_t)1 << 32;
    }
    clock_last = ms;
    return clock_high | ms;
}

/* --- Timers -------------------------------------------------------------------- */
struct timer {
    HAPPlatformTimerRef      id; /* 0: free */
    HAPTime                  deadline;
    uint32_t                 order; /* registration order */
    HAPPlatformTimerCallback cb;
    void                    *ctx;
};

static struct timer timers[HK_TIMERS];
static uint32_t     next_order;
static uintptr_t    next_id = 1;

HAPError HAPPlatformTimerRegister(HAPPlatformTimerRef     *timer,
                                  HAPTime                  deadline,
                                  HAPPlatformTimerCallback callback,
                                  void                    *context) {
    HAPPrecondition(timer);
    HAPPrecondition(callback);
    for (size_t i = 0; i < HK_TIMERS; i++) {
        if (timers[i].id == 0) {
            timers[i] = (struct timer){.id       = next_id,
                                       .deadline = deadline,
                                       .order    = next_order++,
                                       .cb       = callback,
                                       .ctx      = context};
            *timer    = next_id;
            next_id++;
            if (next_id == 0) {
                next_id = 1; /* 0 means "no timer" to the ADK */
            }
            return kHAPError_None;
        }
    }
    *timer = 0;
    return kHAPError_OutOfResources;
}

void HAPPlatformTimerDeregister(HAPPlatformTimerRef timer) {
    HAPPrecondition(timer);
    for (size_t i = 0; i < HK_TIMERS; i++) {
        if (timers[i].id == timer) {
            timers[i].id = 0;
            return;
        }
    }
    HAPFatalError(); /* the ADK deregisters only timers that have not fired */
}

/* The due timer that fires first, registered before `limit`, or -1. */
static int due_timer(HAPTime now, uint32_t limit) {
    int best = -1;
    for (size_t i = 0; i < HK_TIMERS; i++) {
        const struct timer *t = &timers[i];
        if (t->id == 0 || t->deadline > now || (int32_t)(t->order - limit) >= 0) {
            continue;
        }
        if (best < 0 || t->deadline < timers[best].deadline
            || (t->deadline == timers[best].deadline
                && (int32_t)(t->order - timers[best].order) < 0)) {
            best = (int)i;
        }
    }
    return best;
}

uint32_t hk_runloop_next_ms(void) {
    HAPTime now  = HAPPlatformClockGetCurrent();
    HAPTime next = UINT64_MAX;
    for (size_t i = 0; i < HK_TIMERS; i++) {
        if (timers[i].id != 0 && timers[i].deadline < next) {
            next = timers[i].deadline;
        }
    }
    if (next == UINT64_MAX) {
        return UINT32_MAX;
    }
    if (next <= now) {
        return 0;
    }
    return next - now >= UINT32_MAX ? UINT32_MAX - 1u : (uint32_t)(next - now);
}

unsigned hk_runloop_timers(void) {
    unsigned n = 0;
    for (size_t i = 0; i < HK_TIMERS; i++) {
        n += timers[i].id != 0;
    }
    return n;
}

/* --- Callbacks ------------------------------------------------------------------ */
struct callback {
    HAPPlatformRunLoopCallback cb;
    size_t                     size;
    _Alignas(8) uint8_t ctx[HK_CALLBACK_CTX];
};

static struct callback queue[HK_CALLBACKS];
static unsigned        q_head, q_count;

HAPError HAPPlatformRunLoopScheduleCallback(HAPPlatformRunLoopCallback callback,
                                            void                      *context,
                                            size_t                     contextSize) {
    HAPPrecondition(callback);
    HAPPrecondition(!contextSize || context);
    if (contextSize > HK_CALLBACK_CTX) {
        return kHAPError_OutOfResources;
    }
    hk_runloop_port_lock();
    bool ok = q_count < HK_CALLBACKS;
    if (ok) {
        struct callback *c = &queue[(q_head + q_count) % HK_CALLBACKS];
        c->cb              = callback;
        c->size            = contextSize;
        if (contextSize) {
            memcpy(c->ctx, context, contextSize);
        }
        q_count++;
    }
    hk_runloop_port_unlock();
    if (!ok) {
        return kHAPError_OutOfResources;
    }
    hk_runloop_port_wake();
    return kHAPError_None;
}

unsigned hk_runloop_callbacks(void) {
    hk_runloop_port_lock();
    unsigned n = q_count;
    hk_runloop_port_unlock();
    return n;
}

/* --- Loop ------------------------------------------------------------------------ */
void hk_runloop_poll(void) {
    HAPTime  now   = HAPPlatformClockGetCurrent();
    uint32_t limit = next_order;
    for (int i; (i = due_timer(now, limit)) >= 0;) {
        struct timer t = timers[i];
        timers[i].id   = 0; /* fired: the ADK must not deregister it */
        t.cb(t.id, t.ctx);
    }

    /* Only the callbacks queued before this call: one that queues another
     * does not keep the net task here. */
    hk_runloop_port_lock();
    unsigned n = q_count;
    hk_runloop_port_unlock();
    while (n--) {
        struct callback c;
        hk_runloop_port_lock();
        c      = queue[q_head];
        q_head = (q_head + 1u) % HK_CALLBACKS;
        q_count--;
        hk_runloop_port_unlock();
        c.cb(c.size ? c.ctx : NULL, c.size);
    }
}

void HAPPlatformRunLoopRun(void) {
    HAPFatalError(); /* the net task runs the loop: hk_runloop_poll() */
}

void HAPPlatformRunLoopStop(void) {
    HAPFatalError();
}
