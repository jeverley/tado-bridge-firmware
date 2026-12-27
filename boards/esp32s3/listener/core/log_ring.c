/* The listener's log. See log_ring.h. */
#include "log_ring.h"

void log_ring_init(struct log_ring *r, char *memory, size_t cap) {
    *r = (struct log_ring){.b = memory, .cap = cap};
}

static void add(struct log_ring *r, char c) {
    r->b[r->end++ % r->cap] = c;
}

void log_ring_add(struct log_ring *r, const char *line, size_t len) {
    if (len >= r->cap) {
        return;
    }
    while (r->end - r->begin + len + 1u > r->cap) { /* the oldest line goes */
        while (r->b[r->begin++ % r->cap] != '\n') {
        }
    }
    for (size_t i = 0; i < len; i++) {
        add(r, line[i] == '\n' ? ' ' : line[i]);
    }
    add(r, '\n');
}

uint64_t log_ring_last(const struct log_ring *r, unsigned n) {
    uint64_t at = r->end;
    while (at > r->begin) {
        if (r->b[(at - 1u) % r->cap] == '\n' && n-- == 0) {
            break;
        }
        at--;
    }
    return at;
}

uint64_t log_ring_line(const struct log_ring *r, uint64_t at) {
    if (at <= r->begin) {
        return r->begin;
    }
    while (at < r->end && r->b[(at - 1u) % r->cap] != '\n') {
        at++;
    }
    return at < r->end ? at : r->end;
}

size_t log_ring_read(const struct log_ring *r, uint64_t *at, char *out, size_t cap) {
    size_t n = 0;
    if (*at < r->begin) {
        *at = r->begin;
    }
    while (n < cap && *at < r->end) {
        out[n++] = r->b[(*at)++ % r->cap];
    }
    return n;
}
