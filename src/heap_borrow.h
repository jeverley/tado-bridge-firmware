#ifndef HEAP_BORROW_H
#define HEAP_BORROW_H

/* Memory from the FreeRTOS heap for a buffer that is needed only now and
 * then: a new device's messages while its joiner report goes out
 * (bridge/core/uplink_hold.h), and the read buffer of an update (src/fwupd.c).
 *
 * pvPortMalloc() panics when the heap is short (src/hooks.c), and the TLS
 * handshake and HomeKit's pair setup need most of it, so a buffer is lent
 * only while HEAP_BORROW_KEEP bytes stay free besides it. The borrower
 * does without it otherwise. */

#include <stddef.h>

/* What stays free besides the buffers lent: pair setup's 8256 bytes at most
 * (docs/homekit.md "Why this fits the IB01") and about 1 KB. With the
 * server connected about 11.8 KB are free (the lowest measured, 8568 in the
 * handshake, and the 3256 bytes a handshake needs beyond a connection), so
 * one buffer is lent with 1 KB or more to spare, and both at once only just. [I]: to be measured on
 * the bench. */
#if defined(MATTER) && MATTER
/* With Matter: a step of its cryptography, 3456 bytes at most, and 1 KB. */
#define HEAP_BORROW_KEEP 4480u
#else
#define HEAP_BORROW_KEEP 9216u
#endif

/* n bytes, not cleared, or NULL. Any task. */
void *heap_borrow(size_t n);
/* Give back what heap_borrow() returned. */
void heap_give_back(void *p);

#endif
