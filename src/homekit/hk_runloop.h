#ifndef HK_RUNLOOP_H
#define HK_RUNLOOP_H

/* The ADK's run loop, timers and clock (HAPPlatformRunLoop.h,
 * HAPPlatformTimer.h, HAPPlatformClock.h) on the net task. lwIP is NO_SYS
 * and the net task is its only context (src/lwipopts.h), so HomeKit runs
 * there too, between the net task's other steps, and needs no task, stack
 * or lock of its own: hk_runloop_poll() fires the timers that are due and
 * the callbacks scheduled since the last call.
 *
 * HAPPlatformRunLoopScheduleCallback() may be called from any task (the
 * radio task's zone values, later stages), so the callback queue is
 * guarded by hk_runloop_port_lock(). Timers are the net task's alone.
 *
 * HAPPlatformRunLoopRun() and HAPPlatformRunLoopStop() are for a platform
 * where HomeKit owns its thread; neither is called here.
 *
 * Hardware independent (tests/host/test_hk_runloop.c): time through
 * hk_runloop_port_ms(), the lock through hk_runloop_port_lock(). */

#include <stdbool.h>
#include <stdint.h>

/* Timers alive at once. The ADK's IP server keeps a few per connection
 * (idle, pair setup, events) and some of its own. */
#define HK_TIMERS 16u
/* Callbacks queued at once, and the largest context each may carry. */
#define HK_CALLBACKS    8u
#define HK_CALLBACK_CTX 32u

/* --- Port ------------------------------------------------------------------- */
/* Milliseconds since boot, wrapping at 2^32 (the FreeRTOS tick at 1 kHz). */
uint32_t hk_runloop_port_ms(void);
void     hk_runloop_port_lock(void);
void     hk_runloop_port_unlock(void);
/* Wake the net task: a callback was queued from another task. */
void hk_runloop_port_wake(void);

/* --- Net task ------------------------------------------------------------------- */
/* Fires the due timers (in deadline order, registration order on equal
 * deadlines; a timer registered by a callback waits for the next call) and
 * the queued callbacks. */
void hk_runloop_poll(void);
/* Milliseconds until the next timer is due (0: due now), or UINT32_MAX
 * without timers. For the net task's wait. */
uint32_t hk_runloop_next_ms(void);
/* Timers registered and callbacks queued now. */
unsigned hk_runloop_timers(void);
unsigned hk_runloop_callbacks(void);

#endif
