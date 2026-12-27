/* Plays a record of tap.c again on an emulated Cortex-M4, built as the bridge
 * is, and says how much stack each kind of message takes and what the heap
 * takes at most (measure.sh). */
#include "home.h"
#include "node.h"

#include "mt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern const uint8_t record[], record_end[];

static uint32_t sum = 2166136261u;
static unsigned frames;

void node_out(const uint8_t *frame, size_t n) {
    for (size_t i = 0; i < n; i++) {
        sum = (sum ^ frame[i]) * 16777619u;
    }
    frames++;
}
void node_log(const char *what, unsigned long value) {
    printf("node: %s %lu\n", what, value);
}
void *node_malloc(size_t n);
void  node_free(void *p);
void *node_malloc(size_t n) {
    return malloc(n);
}
void node_free(void *p) {
    free(p);
}
int log_printf(const char *f, ...);
int log_printf(const char *f, ...) {
    return printf("lwip: %s\n", f);
}
void fw_panic(const char *what, const char *file, int line) {
    printf("panic: %s, %s:%d\n", what, file, line);
    exit(1);
}

/* The stack below this function, painted before and looked at after a step. */
#define PAINT 3000u
#define COLOR 0xA5A5A5A5u
static uint32_t *base;
static size_t    painted_from; /* what is no longer painted */

static size_t step(uint32_t t, const uint8_t *frame, size_t n) {
    register uint32_t sp __asm("sp");
    uint32_t         *low = (uint32_t *)sp - PAINT;
    if (base != low) {
        base         = low;
        painted_from = 0;
    }
    for (size_t i = painted_from; i < PAINT - 4u; i++) {
        ((volatile uint32_t *)low)[i] = COLOR;
    }
    node_step(t, frame, n);
    size_t i = 0;
    while (i < PAINT && ((volatile uint32_t *)low)[i] == COLOR) {
        i++;
    }
    painted_from = i;
    return (PAINT - i) * 4u;
}

int main(void) {
    const uint8_t *p = record;
    uint32_t       t;
    uint64_t       seed;
    memcpy(&t, p, 4);
    memcpy(&seed, p + 4, 8);
    uint32_t len;
    size_t   room;
    void    *all = node_storage(&room);
    memcpy(&len, p + 12, 4);
    if (len > room) {
        return 2;
    }
    memcpy(all, p + 16, len);
    p += 16u + len;
    node_init(t, seed);
    static struct {
        size_t   stack, heap;
        unsigned op;
    } seen[32];
    size_t   heap  = 0;
    unsigned kinds = 0, steps = 0;
    while (p + 6 <= record_end) {
        uint16_t n;
        memcpy(&t, p, 4);
        memcpy(&n, p + 4, 2);
        if ((n & NODE_LINE) != 0u) {
            char line[200];
            n &= NODE_LINE - 1u;
            memcpy(line, p + 6, n);
            line[n] = '\0';
            (void)home_do(line);
            p += 6u + n;
            continue;
        }
        if (p + 6 + n > record_end) {
            break;
        }
        bool     held = mt_rx.n != 0u;
        unsigned op   = mt_rx.proto << 8 | mt_rx.op;
        (void)node_heap_peak();
        size_t s = step(t, p + 6, n), h = node_heap_peak();
        p += 6u + n;
        steps++;
        if (mt_rx.n != 0u || held) {
            op = mt_rx.proto << 8 | mt_rx.op;
        } else if (n == 0u) {
            op = 0xFFFF; /* no message: timers, the setup code, what is read */
        } else {
            op = mt_rx.proto << 8 | mt_rx.op | 0x1000u;
        }
        unsigned k = 0;
        while (k < kinds && seen[k].op != op) {
            k++;
        }
        if (k == kinds) {
            if (kinds == 32u) {
                continue;
            }
            seen[kinds++].op = op;
        }
        seen[k].stack = s > seen[k].stack ? s : seen[k].stack;
        seen[k].heap  = h > seen[k].heap ? h : seen[k].heap;
        heap          = h > heap ? h : heap;
    }
    for (unsigned k = 0; k < kinds; k++) {
        printf("%04x stack %5u heap %5u\n",
               seen[k].op,
               (unsigned)seen[k].stack,
               (unsigned)seen[k].heap);
    }
    printf("steps %u, frames out %u, sum %08lx, heap at most %u\n",
           steps,
           frames,
           (unsigned long)sum,
           (unsigned)heap);
    return 0;
}
