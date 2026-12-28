/* The listener's log: whole lines in a fixed piece of memory, the oldest going first.
 * A place in it is a count of bytes since the start, so a reader sees whether what it
 * wants next is still there. Not locked: the caller does that. tests/host/test_listen.c. */
#ifndef LOG_RING_H
#define LOG_RING_H

#include <stddef.h>
#include <stdint.h>

struct log_ring {
    char    *b;
    size_t   cap;
    uint64_t begin, end; /* of the lines that are there */
};

void log_ring_init(struct log_ring *r, char *memory, size_t cap);

/* Adds a line and its end. One that does not fit at all is left out. */
void log_ring_add(struct log_ring *r, const char *line, size_t len);

/* Where the last n lines begin. */
uint64_t log_ring_last(const struct log_ring *r, unsigned n);

/* Where the first line at or after a place begins. */
uint64_t log_ring_line(const struct log_ring *r, uint64_t at);

/* Up to cap bytes from *at, which moves on; 0 at the end. If they are gone already it
 * goes on with the oldest line. */
size_t log_ring_read(const struct log_ring *r, uint64_t *at, char *out, size_t cap);

#endif
