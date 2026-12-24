#include "setup/setup_lock.h"

#include "board_interface.h"

#include <string.h>

static struct {
    enum setup_lock_state state;     /* LOCKED, WAITING, UNLOCKED or REST */
    bool                  clash;     /* why it rests */
    uint32_t              since_ms;  /* of the state */
    uint32_t              change_ms; /* the last change, or the press */
    uint8_t               key[SETUP_KEY_LEN];
} lock;

static void enter(enum setup_lock_state state, uint32_t now_ms) {
    lock.state    = state;
    lock.since_ms = now_ms;
    if (state == SETUP_LOCKED) {
        memset(&lock, 0, sizeof lock);
    }
}

void setup_lock_poll(uint32_t now_ms) {
    const uint32_t in = now_ms - lock.since_ms;
    if (lock.state == SETUP_WAITING && in >= SETUP_LOCK_WAIT_MS) {
        enter(SETUP_REST, now_ms);
    } else if ((lock.state == SETUP_REST && in >= SETUP_LOCK_REST_MS)
               || (lock.state == SETUP_UNLOCKED
                   && (in >= SETUP_LOCK_UNLOCKED_MS
                       || now_ms - lock.change_ms >= SETUP_LOCK_IDLE_MS))) {
        enter(SETUP_LOCKED, now_ms);
    }
}

/* In the same time for every key, so that the time tells nothing of it. */
static bool is_key(const uint8_t key[SETUP_KEY_LEN]) {
    uint8_t other = 0;
    for (unsigned i = 0; i < SETUP_KEY_LEN; i++) {
        other |= (uint8_t)(key[i] ^ lock.key[i]);
    }
    return lock.state != SETUP_LOCKED && other == 0;
}

enum setup_lock_state setup_lock_ask(uint32_t now_ms, uint8_t key[SETUP_KEY_LEN]) {
    setup_lock_poll(now_ms);
    switch (lock.state) {
        case SETUP_UNLOCKED:
            return SETUP_IN_USE;
        case SETUP_REST:
            return SETUP_REST;
        case SETUP_WAITING:
            enter(SETUP_REST, now_ms);
            lock.clash = true;
            return SETUP_CLASH;
        default:
            enter(SETUP_WAITING, now_ms);
            board_random_get(lock.key, sizeof lock.key);
            memcpy(key, lock.key, sizeof lock.key);
            return SETUP_WAITING;
    }
}

enum setup_lock_state setup_lock_get(uint32_t now_ms, const uint8_t key[SETUP_KEY_LEN]) {
    setup_lock_poll(now_ms);
    if (!is_key(key)) {
        return SETUP_LOCKED;
    }
    if (lock.state == SETUP_REST) {
        return lock.clash ? SETUP_CLASH : SETUP_LOCKED;
    }
    return lock.state;
}

void setup_lock_press(uint32_t now_ms) {
    setup_lock_poll(now_ms);
    if (lock.state == SETUP_WAITING) {
        enter(SETUP_UNLOCKED, now_ms);
        lock.change_ms = now_ms;
    }
}

void setup_lock_close(uint32_t now_ms, const uint8_t key[SETUP_KEY_LEN]) {
    setup_lock_poll(now_ms);
    if (is_key(key) && lock.state != SETUP_REST) {
        /* One that waited cannot ask again at once either, and so for ever. */
        enter(lock.state == SETUP_WAITING ? SETUP_REST : SETUP_LOCKED, now_ms);
    }
}

void setup_lock_changed(uint32_t now_ms) {
    lock.change_ms = now_ms;
}

bool setup_lock_is_waiting(void) {
    return lock.state == SETUP_WAITING;
}
