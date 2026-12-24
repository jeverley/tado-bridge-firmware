#ifndef SETUP_LOCK_H
#define SETUP_LOCK_H

/* Who may use the set-up page (docs/setup-page.md "Unlocking"). A browser asks and gets a key,
 * which counts from a short press of the bridge's button. One browser at a time.
 *
 * If a second one asks while the first waits, neither gets in. Then, and after a wait that nobody
 * answered, there is a rest: no browser can ask and a press does nothing. Without it a stranger's
 * browser could ask at once again, and get the press that the owner meant for their own.
 *
 * All of it is kept in RAM alone. Every call takes the time and lets what is over run out first,
 * and setup_lock_poll() does it on every pass, so that the clock's wrap cannot bring anything back.
 */

#include <stdbool.h>
#include <stdint.h>

#define SETUP_KEY_LEN          16u
#define SETUP_LOCK_WAIT_MS     (2u * 60000u)
#define SETUP_LOCK_REST_MS     30000u
#define SETUP_LOCK_IDLE_MS     (10u * 60000u) /* without a change */
#define SETUP_LOCK_UNLOCKED_MS (60u * 60000u) /* at most */

enum setup_lock_state {
    SETUP_LOCKED,
    SETUP_WAITING, /* for the press */
    SETUP_UNLOCKED,
    SETUP_IN_USE, /* another browser has it */
    SETUP_CLASH,  /* two asked at once */
    SETUP_REST,   /* ask again in half a minute */
};

/* SETUP_WAITING, and the key; else why not. */
enum setup_lock_state setup_lock_ask(uint32_t now_ms, uint8_t key[SETUP_KEY_LEN]);
/* How it stands for the browser with this key. */
enum setup_lock_state setup_lock_get(uint32_t now_ms, const uint8_t key[SETUP_KEY_LEN]);
void                  setup_lock_press(uint32_t now_ms);
/* The browser with the key is done, or no longer waits. */
void setup_lock_close(uint32_t now_ms, const uint8_t key[SETUP_KEY_LEN]);
/* A change was made. */
void setup_lock_changed(uint32_t now_ms);
void setup_lock_poll(uint32_t now_ms);
/* A browser waits for the press. */
bool setup_lock_is_waiting(void);

#endif
