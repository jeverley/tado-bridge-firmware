/* The joiner report. See joiner_report.h. */
#include "joiner_report.h"

#include "mbedtls/platform_util.h"

#include <string.h>

/* --- Order of the copies (net task only) --------------------------------------- */
static struct {
    struct server_port_joiner r;
    uint32_t                  due_ms;
} sec[JOINER_REPORT_SECONDS];
static unsigned sec_first, sec_n;

enum joiner_report_next joiner_report_next(uint32_t now_ms) {
    if (sec_n < JOINER_REPORT_SECONDS && server_port_joiner_peek(NULL)) {
        return JOINER_REPORT_NEXT_FIRST;
    }
    if (sec_n != 0u && (int32_t)(now_ms - sec[sec_first].due_ms) >= 0) {
        return JOINER_REPORT_NEXT_SECOND;
    }
    return JOINER_REPORT_NEXT_NONE;
}

void joiner_report_first_done(bool second, uint32_t due_ms) {
    if (second && sec_n < JOINER_REPORT_SECONDS) {
        unsigned i = (sec_first + sec_n) % JOINER_REPORT_SECONDS;
        if (server_port_joiner_peek(&sec[i].r)) {
            sec[i].due_ms = due_ms;
            sec_n++;
        }
    }
    server_port_joiner_pop();
}

bool joiner_report_second_peek(struct server_port_joiner *r) {
    if (sec_n == 0u) {
        return false;
    }
    *r = sec[sec_first].r;
    return true;
}

void joiner_report_second_done(void) {
    if (sec_n == 0u) {
        return;
    }
    mbedtls_platform_zeroize(&sec[sec_first], sizeof sec[0]);
    sec_first = (sec_first + 1u) % JOINER_REPORT_SECONDS;
    sec_n--;
}

/* --- The request and its answer ---------------------------------------------- */
size_t joiner_report_build(uint8_t                         *out,
                           size_t                           cap,
                           uint16_t                         mid,
                           const uint8_t                    token[JOINER_REPORT_TOKEN_LEN],
                           const uint8_t                   *session,
                           const char                      *serial,
                           const struct server_port_joiner *r) {
    char   seg[PAIR_REQUEST_SEGMENT_MAX];
    size_t sl = pair_request_segment(serial, seg);
    if (sl == 0u) {
        mbedtls_platform_zeroize(out, cap);
        return 0u;
    }
    uint8_t p[JOINER_REPORT_PAYLOAD_MAX];
    size_t  pl = 0;
    p[pl++]    = JOINER_REPORT_TAG_IPV6;
    p[pl++]    = 16u;
    memcpy(p + pl, r->ipv6, 16);
    pl += 16u;
    if (r->has_key) {
        p[pl++] = JOINER_REPORT_TAG_KEY;
        p[pl++] = SERVER_PORT_KEY_LEN;
        memcpy(p + pl, r->key, SERVER_PORT_KEY_LEN);
        pl += SERVER_PORT_KEY_LEN;
    }
    struct coap_writer w;
    coap_begin(&w, out, cap, COAP_CON, COAP_POST, mid, token, JOINER_REPORT_TOKEN_LEN);
    coap_option(&w, COAP_OPT_URI_PATH, "d", 1);
    coap_option(&w, COAP_OPT_URI_PATH, "I", 1);
    coap_option(&w, COAP_OPT_URI_PATH, seg, sl);
    coap_option(&w, COAP_OPT_URI_PATH, "pair", 4);
    coap_option(&w, COAP_OPT_URI_PATH, "found", 5);
    /* Option 12 = 42 between Uri-Path and 2048, as stock (capture B, B1). */
    uint8_t cf = COAP_CF_OCTET_STREAM;
    coap_option(&w, COAP_OPT_CONTENT_FORMAT, &cf, 1);
    if (session) {
        coap_option(&w, COAP_OPT_SESSION, session, JOINER_REPORT_SESSION_LEN);
    }
    coap_payload(&w, p, pl);
    mbedtls_platform_zeroize(p, sizeof p);
    if (w.overflow) {
        mbedtls_platform_zeroize(out, cap);
        return 0u;
    }
    return w.len;
}

/* One-byte tag, one-byte length, value, as tanoclo writes it
 * (handlers.js:200-203): a value of 16 bytes under tag 0x06. */
static bool has_key(const uint8_t *p, size_t n) {
    size_t i = 0;
    while (n - i >= 2u && n - i - 2u >= p[i + 1u]) {
        if (p[i] == JOINER_REPORT_TAG_KEY && p[i + 1u] == 16u) {
            return true;
        }
        i += 2u + p[i + 1u];
    }
    return false;
}

enum joiner_report_answer joiner_report_answer(const struct coap_msg *m) {
    if (m->type == COAP_RST || (m->code >> 5) >= 4u) {
        return JOINER_REPORT_ANS_REFUSED;
    }
    if (m->code == 0u) {
        return JOINER_REPORT_ANS_EMPTY;
    }
    if ((m->code >> 5) == 2u && has_key(m->payload, m->payload_len)) {
        return JOINER_REPORT_ANS_KEY;
    }
    return (m->code >> 5) == 2u ? JOINER_REPORT_ANS_NO_KEY : JOINER_REPORT_ANS_REFUSED;
}

/* --- Retransmission --------------------------------------------------------------- */
void joiner_report_tx_start(struct joiner_report_tx *tx,
                            uint16_t                 mid,
                            const uint8_t            token[JOINER_REPORT_TOKEN_LEN],
                            uint32_t                 now_ms,
                            uint32_t                 rnd) {
    tx->active = true;
    tx->mid    = mid;
    memcpy(tx->token, token, JOINER_REPORT_TOKEN_LEN);
    tx->sends    = 1u;
    tx->first_ms = now_ms;
    tx->last_ms  = now_ms;
    /* ACK_TIMEOUT to ACK_TIMEOUT * ACK_RANDOM_FACTOR (RFC 7252 4.2). */
    tx->timeout_ms = JOINER_REPORT_ACK_TIMEOUT_MS + rnd % (JOINER_REPORT_ACK_TIMEOUT_MS / 2u + 1u);
}

enum joiner_report_due joiner_report_tx_due(struct joiner_report_tx *tx, uint32_t now_ms) {
    if (!tx->active || now_ms - tx->last_ms < tx->timeout_ms) {
        return JOINER_REPORT_WAIT;
    }
    if (tx->sends >= JOINER_REPORT_SENDS) {
        tx->active = false;
        return JOINER_REPORT_GIVE_UP;
    }
    tx->sends++;
    tx->last_ms = now_ms;
    tx->timeout_ms *= 2u;
    return JOINER_REPORT_RESEND;
}

bool joiner_report_tx_match(const struct joiner_report_tx *tx, const struct coap_msg *m) {
    if (!tx->active || m->mid != tx->mid) {
        return false;
    }
    if (m->type == COAP_RST || (m->type == COAP_ACK && m->code == 0u && m->tkl == 0u)) {
        return true; /* a Reset, or an empty ACK: neither carries a token */
    }
    return m->type == COAP_ACK && m->tkl == JOINER_REPORT_TOKEN_LEN
           && memcmp(m->token, tx->token, JOINER_REPORT_TOKEN_LEN) == 0;
}
