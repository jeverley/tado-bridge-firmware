#include "config/config_lock.h"

#include "board_interface.h"

#include <string.h>

static struct {
    enum config_lock_state state;     /* LOCKED, WAITING, UNLOCKED or REST */
    bool                   clash;     /* why it rests */
    uint32_t               since_ms;  /* of the state */
    uint32_t               change_ms; /* the last change, or the press */
    uint8_t                key[LOCK_KEY_LEN];
} lock;

static void enter(enum config_lock_state state, uint32_t now_ms) {
    lock.state    = state;
    lock.since_ms = now_ms;
    if (state == LOCK_LOCKED) {
        memset(&lock, 0, sizeof lock);
    }
}

void config_lock_poll(uint32_t now_ms) {
    const uint32_t in = now_ms - lock.since_ms;
    if (lock.state == LOCK_WAITING && in >= LOCK_WAIT_MS) {
        enter(LOCK_REST, now_ms);
    } else if ((lock.state == LOCK_REST && in >= LOCK_REST_MS)
               || (lock.state == LOCK_UNLOCKED
                   && (in >= LOCK_UNLOCKED_MS || now_ms - lock.change_ms >= LOCK_IDLE_MS))) {
        enter(LOCK_LOCKED, now_ms);
    }
}

/* In the same time for every key, so that the time tells nothing of it. */
static bool is_key(const uint8_t key[LOCK_KEY_LEN]) {
    uint8_t other = 0;
    for (unsigned i = 0; i < LOCK_KEY_LEN; i++) {
        other |= (uint8_t)(key[i] ^ lock.key[i]);
    }
    return lock.state != LOCK_LOCKED && other == 0;
}

enum config_lock_state config_lock_ask(uint32_t now_ms, uint8_t key[LOCK_KEY_LEN]) {
    config_lock_poll(now_ms);
    switch (lock.state) {
        case LOCK_UNLOCKED:
            return LOCK_IN_USE;
        case LOCK_REST:
            return LOCK_REST;
        case LOCK_WAITING:
            enter(LOCK_REST, now_ms);
            lock.clash = true;
            return LOCK_CLASH;
        default:
            enter(LOCK_WAITING, now_ms);
            board_random_get(lock.key, sizeof lock.key);
            memcpy(key, lock.key, sizeof lock.key);
            return LOCK_WAITING;
    }
}

enum config_lock_state config_lock_get(uint32_t now_ms, const uint8_t key[LOCK_KEY_LEN]) {
    config_lock_poll(now_ms);
    if (!is_key(key)) {
        return LOCK_LOCKED;
    }
    if (lock.state == LOCK_REST) {
        return lock.clash ? LOCK_CLASH : LOCK_LOCKED;
    }
    return lock.state;
}

void config_lock_press(uint32_t now_ms) {
    config_lock_poll(now_ms);
    if (lock.state == LOCK_WAITING) {
        enter(LOCK_UNLOCKED, now_ms);
        lock.change_ms = now_ms;
    }
}

void config_lock_close(uint32_t now_ms, const uint8_t key[LOCK_KEY_LEN]) {
    config_lock_poll(now_ms);
    if (is_key(key) && lock.state != LOCK_REST) {
        /* One that waited cannot ask again at once either, and so for ever. */
        enter(lock.state == LOCK_WAITING ? LOCK_REST : LOCK_LOCKED, now_ms);
    }
}

void config_lock_changed(uint32_t now_ms) {
    lock.change_ms = now_ms;
}

bool config_lock_is_waiting(void) {
    return lock.state == LOCK_WAITING;
}
