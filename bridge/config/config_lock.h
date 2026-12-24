#ifndef CONFIG_LOCK_H
#define CONFIG_LOCK_H

/* Who may use the config page (docs/config-page.md "Unlocking"). A browser asks and gets a key,
 * which counts from a short press of the bridge's button. One browser at a time.
 *
 * If a second one asks while the first waits, neither gets in. Then, and after a wait that nobody
 * answered, there is a rest: no browser can ask and a press does nothing. Without it a stranger's
 * browser could ask at once again, and get the press that the owner meant for their own.
 *
 * All of it is kept in RAM alone. Every call takes the time and lets what is over run out first,
 * and config_lock_poll() does it on every pass, so that the clock's wrap cannot bring anything
 * back.
 */

#include <stdbool.h>
#include <stdint.h>

#define LOCK_KEY_LEN     16u
#define LOCK_WAIT_MS     (2u * 60000u)
#define LOCK_REST_MS     30000u
#define LOCK_IDLE_MS     (10u * 60000u) /* without a change */
#define LOCK_UNLOCKED_MS (60u * 60000u) /* at most */

enum config_lock_state {
    LOCK_LOCKED,
    LOCK_WAITING, /* for the press */
    LOCK_UNLOCKED,
    LOCK_IN_USE, /* another browser has it */
    LOCK_CLASH,  /* two asked at once */
    LOCK_REST,   /* ask again in half a minute */
};

/* LOCK_WAITING, and the key; else why not. */
enum config_lock_state config_lock_ask(uint32_t now_ms, uint8_t key[LOCK_KEY_LEN]);
/* How it stands for the browser with this key. */
enum config_lock_state config_lock_get(uint32_t now_ms, const uint8_t key[LOCK_KEY_LEN]);
void                   config_lock_press(uint32_t now_ms);
/* The browser with the key is done, or no longer waits. */
void config_lock_close(uint32_t now_ms, const uint8_t key[LOCK_KEY_LEN]);
/* A change was made. */
void config_lock_changed(uint32_t now_ms);
void config_lock_poll(uint32_t now_ms);
/* A browser waits for the press. */
bool config_lock_is_waiting(void);

#endif
