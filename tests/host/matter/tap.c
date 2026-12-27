/* The Matter stack as a program, on a tap interface, for a real controller to
 * pair with: tap <interface> [<record>]. The record holds every step, for
 * replay.c. It prints the setup code once an app may pair. What it stores is in
 * the file TAP_STORE, if that is given, and is there again at the next start. Each step that takes
 * long on the bridge can be made to take as long here: TAP_STEP_MS. Its home has the rooms that the
 * lines on its standard input make (home.h), and they change as those say. */
#include "home.h"
#include "tap_port.h"

#include <poll.h>
#include <time.h>

static uint32_t tap_now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
}

/* In one go, as the bridge's flash does it. */
static void store(const char *name) {
    size_t n;
    void  *p = node_storage(&n);
    char   t[300];
    snprintf(t, sizeof t, "%s.new", name);
    FILE *f = fopen(t, "wb");
    if (f == NULL || fwrite(p, 1, n, f) != n || fclose(f) != 0 || rename(t, name) != 0) {
        perror(name);
        exit(1);
    }
}

static void keep(FILE *f, const void *p, size_t n) {
    if (f != NULL) {
        fwrite(p, 1, n, f);
    }
}

/* A line for the home, in the record a step of its own. */
static void line_take(FILE *f, char *line) {
    line[strcspn(line, "\r\n")] = '\0';
    uint32_t t                  = tap_now();
    uint16_t n = (uint16_t)strlen(line), k = NODE_LINE | n;
    keep(f, &t, 4);
    keep(f, &k, 2);
    keep(f, line, n);
    printf("%u home: %s: %s\n", t, line, home_do(line) ? "done" : "no");
    fflush(stdout);
}

int main(int argc, char **argv) {
    if (argc < 2) {
        return 2;
    }
    tap_open(argv[1]);
    FILE    *f    = argc > 2 ? fopen(argv[2], "wb") : NULL;
    uint64_t seed = 0;
    FILE    *u    = fopen("/dev/urandom", "rb");
    if (u == NULL || fread(&seed, sizeof seed, 1, u) != 1) {
        return 1;
    }
    fclose(u);
    const char *slow = getenv("TAP_STEP_MS");
    uint32_t    t    = tap_now();
    keep(f, &t, 4);
    keep(f, &seed, 8);
    const char *name = getenv("TAP_STORE");
    size_t      room;
    void       *all = node_storage(&room);
    FILE       *old = name != NULL ? fopen(name, "rb") : NULL;
    uint32_t    len = old != NULL ? (uint32_t)fread(all, 1, room, old) : 0u;
    keep(f, &len, 4);
    keep(f, all, len);
    node_init(t, seed);
    unsigned writes = node_writes;
    bool     told   = false;
    (void)fcntl(0, F_SETFL, O_NONBLOCK);
    for (;;) {
        /* As the bridge's network task, which looks at the home that often. */
        uint32_t      wait = node_next(tap_now());
        struct pollfd p    = {.fd = tap, .events = POLLIN};
        (void)poll(&p, 1, wait > 100u ? 100 : (int)wait);
        char line[200];
        while (fgets(line, sizeof line, stdin) != NULL) {
            line_take(f, line);
        }
        clearerr(stdin);
        static uint8_t frame[2048];
        ssize_t        n = read(tap, frame, sizeof frame);
        uint16_t       k = n > 0 ? (uint16_t)n : 0u;
        t                = tap_now();
        keep(f, &t, 4);
        keep(f, &k, 2);
        keep(f, frame, k);
        node_step(t, frame, k);
        if (name != NULL && writes != node_writes) {
            writes = node_writes;
            store(name);
        }
        if (!told && node_code[0] != '\0') {
            told = true;
            printf("code %s\n", node_code);
            fflush(stdout);
        }
        if (slow != NULL && node_next(t) == 0u) {
            usleep((useconds_t)atoi(slow) * 1000u);
        }
        if (f != NULL) {
            fflush(f);
        }
    }
}
