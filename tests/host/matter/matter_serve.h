/* For config_serve.c: the Matter stack (node.c) on a tap interface, over the
 * home of that program. What it stores is gone when the program ends. */
#include "matter/home.h"
#include "matter/tap_port.h"

static uint32_t tap_now(void) {
    return ms();
}

void home_reset(void) {}
/* config_serve.c runs its own schedules. */
void home_run(uint32_t now) {
    (void)now;
}

static void matter_start(const char *name) {
    tap_open(name);
    node_init(ms(), ms());
}

static int matter_wait(void) {
    const uint32_t wait = node_next(ms());
    return wait > 100u ? 100 : (int)wait;
}

/* A step that takes long on the bridge can take as long here, as with tap.c. */
static void matter_step(void) {
    static uint8_t frame[2048];
    const ssize_t  n    = read(tap, frame, sizeof frame);
    const char    *slow = getenv("TAP_STEP_MS");
    node_step(ms(), frame, n > 0 ? (size_t)n : 0u);
    if (slow != NULL && node_next(ms()) == 0u) {
        usleep((useconds_t)atoi(slow) * 1000u);
    }
}
