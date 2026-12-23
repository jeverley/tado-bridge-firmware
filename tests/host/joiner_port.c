/* The new devices as src/board/server_port.c gives them to the server's
 * connection: the real queue (src/pair_found.c) behind server_port.h, for the
 * tests of what uses it. */
#include "pair_found.h"
#include "server/server_port.h"

#include <string.h>

bool server_port_joiner_peek(struct server_port_joiner *out) {
    struct pair_found_report r;
    if (!out || !pair_found_peek(&r)) {
        return !out && pair_found_peek(NULL);
    }
    memcpy(out->ipv6, r.ipv6, sizeof out->ipv6);
    memcpy(out->key, r.key, sizeof out->key);
    out->has_key = r.has_key;
    return true;
}

void server_port_joiner_pop(void) {
    pair_found_pop();
}

bool server_port_joiner_is_waiting(const uint8_t ipv6[16], bool but_oldest) {
    return pair_found_unsent(ipv6, but_oldest);
}
