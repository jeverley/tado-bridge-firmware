#ifndef BRIDGE_LISTENER_H
#define BRIDGE_LISTENER_H

/* The board's listener, for the config page (docs/debug-log.md, part 1): in place of running its
 * own home, the bridge writes down what another tado bridge and its devices say to each other, and
 * sends nothing. A board that has one gives these functions once at its start. The framework's task
 * alone, both ways, and none of them waits. */

#include "bridge.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum bridge_listener_key {
    BRIDGE_LISTENER_KEY_NONE,
    BRIDGE_LISTENER_KEY_WRAPPED, /* none, and a pairing was heard that only the device can read */
    BRIDGE_LISTENER_KEY_FOUND,   /* has opened nothing yet */
    BRIDGE_LISTENER_KEY_IN_USE,
};

struct bridge_listener_status {
    enum bridge_listener_key key;
    bool                     is_receiving; /* the radio runs */
    uint32_t                 messages;     /* written down */
    uint32_t                 repeats, damaged, foreign, incomplete;
    uint32_t                 lost; /* the board was too slow */
    bool                     has_heard;
    uint32_t                 heard_s; /* since the last whole frame of any network, if one was */
};

struct bridge_listener {
    /* Since the start; what is_on_set() changes comes with the restart. */
    bool (*is_on)(void);
    /* Saves it, and restarts the board a moment later. */
    enum bridge_rc (*is_on_set)(bool on);
    enum bridge_rc (*key_forget)(void);
    void (*status_get)(struct bridge_listener_status *out);
    /* The log, as whole lines. Where its last lines begin, or all of it, and where it ends. */
    void (*log_range_get)(bool all, uint64_t *from, uint64_t *to);
    /* Up to cap bytes from *at, which first moves on if those are gone by now. */
    size_t (*log_read)(uint64_t *at, char *out, size_t cap);
};

/* listener stays where it is. */
void                          bridge_listener_set(const struct bridge_listener *listener);
const struct bridge_listener *bridge_listener_get(void); /* NULL for none */

#endif
