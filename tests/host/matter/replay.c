/* Plays a record of tap.c again: replay <record>. It prints a sum over all
 * frames that went out, which is the same on every machine, and with what the
 * heap took at most. With REPLAY_OUT set it writes the frames there. */
#include "home.h"
#include "node.h"

#include <stdio.h>
#include <stdlib.h>

static uint32_t sum = 2166136261u;
static unsigned frames;
static FILE    *to;

void node_out(const uint8_t *frame, size_t n) {
    for (size_t i = 0; i < n; i++) {
        sum = (sum ^ frame[i]) * 16777619u;
    }
    frames++;
    if (to != NULL) {
        uint16_t k = (uint16_t)n;
        fwrite(&k, 2, 1, to);
        fwrite(frame, 1, n, to);
    }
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
    abort();
}

int main(int argc, char **argv) {
    FILE    *f = argc > 1 ? fopen(argv[1], "rb") : NULL;
    uint32_t t;
    uint64_t seed;
    if (f == NULL || fread(&t, 4, 1, f) != 1 || fread(&seed, 8, 1, f) != 1) {
        return 2;
    }
    to = getenv("REPLAY_OUT") != NULL ? fopen(getenv("REPLAY_OUT"), "wb") : NULL;
    uint32_t len;
    size_t   room;
    void    *all = node_storage(&room);
    if (fread(&len, 4, 1, f) != 1 || len > room || fread(all, 1, len, f) != len) {
        return 2;
    }
    node_init(t, seed);
    static uint8_t frame[2048];
    uint16_t       n;
    unsigned       steps = 0;
    while (fread(&t, 4, 1, f) == 1 && fread(&n, 2, 1, f) == 1
           && (n & (NODE_LINE - 1u)) < sizeof frame
           && fread(frame, 1, n & (NODE_LINE - 1u), f) == (n & (NODE_LINE - 1u))) {
        if ((n & NODE_LINE) != 0u) {
            frame[n & (NODE_LINE - 1u)] = 0;
            (void)home_do((const char *)frame);
            continue;
        }
        node_step(t, frame, n);
        steps++;
    }
    printf("steps %u, frames out %u, sum %08x, heap at most %u\n",
           steps,
           frames,
           sum,
           (unsigned)node_heap_peak());
    return 0;
}
