/* For test_emulator.sh: another bridge's network for the listener. In the first run a pairing gives
 * it the key. In the second, on the same flash, it knows the key from the start, and is turned off
 * at the end. All of it is made up. */
#include "pretend_chip.h"

#include "bridge_listener.h"
#include "ccm.h"
#include "coap.h"
#include "listener.h"
#include "log.h"
#include "lowpan.h"
#include "mac.h"
#include "pair.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <string.h>

static const uint8_t bridge[8] = {0x11, 0x22, 1, 0, 0, 0xC5, 0x1B, 0};
static const uint8_t valve[8]  = {0x21, 0x3F, 2, 0, 0, 0xC5, 0x1B, 0};
static const uint8_t key[16]   = {
    's', 'o', 'm', 'e', 'b', 'o', 'd', 'y', ' ', 'e', 'l', 's', 'e', '\'', 's', '!'};
static bool had_key;

/* A message in as many frames as it needs. */
static void say(const struct ccm_key *k,
                const uint8_t         to[8],
                const uint8_t         from[8],
                const uint8_t        *coap,
                size_t                len) {
    static uint8_t  dg[LOWPAN_PKT_MAX], body[LOWPAN_FRAME_MAX], f[MAC_FRAME_MAX];
    static uint32_t counter;
    const size_t    n = lowpan_build_udp_ll(dg, sizeof dg, from, to, 5683, 5683, coap, len);
    configASSERT(n != 0);
    const bool whole = n <= LOWPAN_FRAME_MAX;
    size_t     b;
    for (unsigned i = 0; (b = whole ? (i == 0 ? n : 0) : lowpan_frag_body(dg, n, 7, i, body)) != 0;
         i++) {
        counter++;
        const size_t fl = mac_build_data(
            k, f, sizeof f, false, (uint8_t)counter, to, from, counter, whole ? dg : body, b);
        configASSERT(fl != 0);
        pretend_send(f, fl, true, 50);
    }
}

void pretend_network_play(void) {
    static uint8_t           coap[600], week[400];
    static struct ccm_key    net, pairing, other;
    static const uint8_t     zeros[16];
    static const char *const path[] = {"d", "VA1234567890", "sen"};
    struct coap_writer       w;
    ccm_set_key(&net, key);
    ccm_set_key(&pairing, pair_static_key);
    ccm_set_key(&other, zeros);
    had_key = listen_key_state() != LISTEN_KEY_NONE;
    if (!had_key) {
        const size_t n = pair_build_coap(coap, sizeof coap, 1, (const uint8_t *)"sessions", key);
        say(&pairing, valve, bridge, coap, n);
    }
    coap_begin(&w, coap, sizeof coap, COAP_CON, COAP_PUT, 2, (const uint8_t *)"\x0A", 1);
    for (unsigned i = 0; i < 3u; i++) {
        coap_option(&w, COAP_OPT_URI_PATH, path[i], strlen(path[i]));
    }
    coap_payload(&w, (const uint8_t *)"\x01\x2D\x02\x08\x69\x02\x5E\x04SECR", 12);
    say(&net, bridge, valve, coap, w.len);
    say(&other, bridge, valve, coap, w.len);
    /* A long answer, in parts. */
    for (unsigned i = 0; i < 4u; i++) {
        week[100u * i]      = 0x50;
        week[100u * i + 1u] = (uint8_t)i;
        week[100u * i + 2u] = 97;
    }
    coap_begin(&w, coap, sizeof coap, COAP_ACK, COAP_CONTENT, 2, (const uint8_t *)"\x0A", 1);
    coap_payload(&w, week, sizeof week);
    say(&net, valve, bridge, coap, w.len);
}

bool pretend_network_poll(void) {
    static TickType_t since;
    if (since == 0) {
        since = xTaskGetTickCount() | 1u;
    }
    if (xTaskGetTickCount() - since < pdMS_TO_TICKS(1000)) {
        return false;
    }
    const struct listen_counts *n = listen_counts();
    LOG("network: messages %lu, wrong key %lu, lost %lu",
        (unsigned long)n->messages,
        (unsigned long)n->wrong_key,
        (unsigned long)listen_radio_lost_get());
    pretend_chip_sent_log("network");
    LOG("network: all is heard");
    if (had_key) {
        configASSERT(bridge_listener_get()->is_on_set(false) == BRIDGE_OK);
    }
    return true;
}
