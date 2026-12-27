/* The new devices as the framework gives them to the server's connection: the
 * real queue (src/pair_found.c) behind bridge_server.h, for the tests of what
 * uses it. */
#include "bridge_server.h"
#include "pair_found.h"

#include <string.h>

bool bridge_server_joiner_peek(struct bridge_joiner *out) {
    struct pair_found_report r;
    if (!out || !pair_found_peek(&r)) {
        return !out && pair_found_peek(NULL);
    }
    memcpy(out->ipv6, r.ipv6, sizeof out->ipv6);
    memcpy(out->key, r.key, sizeof out->key);
    out->has_key = r.has_key;
    return true;
}

void bridge_server_joiner_pop(void) {
    pair_found_pop();
}

bool bridge_server_joiner_is_waiting(const uint8_t ipv6[16], bool but_oldest) {
    return pair_found_unsent(ipv6, but_oldest);
}
