#ifndef NODE_H
#define NODE_H

/* The Matter stack over the bridge's own lwIP options and glue
 * (src/matter/matter_lwip.c), with an Ethernet port that its user makes.
 * Everything in it follows from the seed and the steps: the same ones give
 * the same frames, on this computer and on a Cortex-M4 (replay.c). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The user's: a frame that goes out, and a line for the log. */
void node_out(const uint8_t *frame, size_t n);
void node_log(const char *what, unsigned long value);

void node_init(uint32_t now, uint64_t seed);
/* A frame that came in, or n = 0 for a timer, and one step of the stack. */
void node_step(uint32_t now, const uint8_t *frame, size_t n);
/* Milliseconds until the next step. */
uint32_t node_next(uint32_t now);
/* The code that the config page shows, once an app may pair, which it may while
 * there is none; else empty. */
extern char node_code[];

/* All that is stored, to be put back before node_init(), and how often it was
 * written. */
void           *node_storage(size_t *n);
extern unsigned node_writes;

/* In a record, the length of a line for the home (home.h) in place of a frame. */
#define NODE_LINE 0x8000u

/* What mbedTLS took of the heap at most, since the last call. */
size_t node_heap_peak(void);

#endif
