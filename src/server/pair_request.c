/* The server's request for the pairing window. See pair_request.h. */
#include "pair_request.h"

#include "pair_remote.h"

#include <string.h>

bool pair_request_path(const struct coap_msg *m) {
    static const char *const want[4] = {"d", "I", NULL, "pair"};
    size_t                   pos     = 0, vlen;
    unsigned                 num = 0, seg = 0;
    const uint8_t           *val;
    while (coap_next_option(m, &pos, &num, &val, &vlen)) {
        if (num != COAP_OPT_URI_PATH) {
            continue;
        }
        if (seg >= 4u) {
            return false;
        }
        const char *w = want[seg++];
        if (w && (vlen != strlen(w) || memcmp(val, w, vlen) != 0)) {
            return false;
        }
    }
    return seg == 4u;
}

/* The third segment, which pair_request_path() has let through. */
static bool serial_segment(const struct coap_msg *m, const uint8_t **val, size_t *vlen) {
    size_t   pos = 0;
    unsigned num = 0, seg = 0;
    while (coap_next_option(m, &pos, &num, val, vlen)) {
        if (num == COAP_OPT_URI_PATH && seg++ == 2u) {
            return true;
        }
    }
    return false;
}

/* tanoclo: `IB0000FT0100${deviceId.replace(/^IB/, '')}` (device.js:383). */
size_t pair_request_segment(const char *serial, char out[PAIR_REQUEST_SEGMENT_MAX]) {
    size_t n = serial ? strlen(serial) : 0u;
    if (n == 0u || n > PAIR_REQUEST_SERIAL_MAX) {
        return 0u;
    }
    const char *digits = strncmp(serial, "IB", 2) == 0 ? serial + 2 : serial;
    size_t      pl = sizeof PAIR_REQUEST_PREFIX - 1u, dl = strlen(digits);
    memcpy(out, PAIR_REQUEST_PREFIX, pl);
    memcpy(out + pl, digits, dl);
    return pl + dl;
}

static bool ours(const struct coap_msg *m, const char *serial) {
    const uint8_t *v;
    size_t         vl;
    char           seg[PAIR_REQUEST_SEGMENT_MAX];
    size_t         sl = pair_request_segment(serial, seg);
    if (sl == 0u || !serial_segment(m, &v, &vl)) {
        return false;
    }
    return vl == sl && memcmp(v, seg, sl) == 0;
}

/* One-byte tag, one-byte length, value; exactly one duration of 4 bytes. */
static bool duration(const uint8_t *p, size_t n, uint32_t *dur_s) {
    bool   have = false;
    size_t i    = 0;
    while (i < n) {
        if (n - i < 2u || n - i - 2u < p[i + 1u]) {
            return false; /* header or value runs past the end */
        }
        uint8_t        tag = p[i], len = p[i + 1u];
        const uint8_t *v = p + i + 2u;
        if (tag == PAIR_REQUEST_TAG_DUR) {
            if (have || len != 4u) {
                return false;
            }
            *dur_s = (uint32_t)v[0] << 24 | (uint32_t)v[1] << 16 | (uint32_t)v[2] << 8 | v[3];
            have   = true;
        }
        i += 2u + len;
    }
    return have;
}

unsigned pair_request_check(
    const struct coap_msg *m, const char *serial, bool tx_allowed, bool *open, uint32_t *dur_s) {
    *open  = false;
    *dur_s = 0;
    if (!ours(m, serial)) {
        return PAIR_REQUEST_NOT_OURS;
    }
    if (m->code != COAP_POST) {
        return PAIR_REQUEST_METHOD;
    }
    uint32_t d = 0;
    if (!duration(m->payload, m->payload_len, &d)) {
        return PAIR_REQUEST_MALFORMED;
    }
    *dur_s = d;
    if (d > 0u && !tx_allowed) {
        return BRIDGE_PAIRING_RX_ONLY;
    }
    *open = d > 0u;
    return PAIR_REQUEST_FORWARD;
}

static const uint8_t codes[PAIR_REQUEST_RC_COUNT] = {
    [PAIR_REQUEST_FORWARD]       = COAP_INTERNAL,
    [BRIDGE_PAIRING_OPENED]      = COAP_CONTENT,
    [BRIDGE_PAIRING_WAS_OPEN]    = COAP_CONTENT,
    [BRIDGE_PAIRING_CLOSED]      = COAP_CONTENT,
    [BRIDGE_PAIRING_WAS_CLOSED]  = COAP_CONTENT,
    [PAIR_REQUEST_NOT_OURS]      = COAP_NOT_FOUND,
    [PAIR_REQUEST_METHOD]        = COAP_CODE(4, 5),
    [PAIR_REQUEST_MALFORMED]     = COAP_BAD_REQUEST,
    [BRIDGE_PAIRING_RX_ONLY]     = COAP_CODE(5, 1),
    [BRIDGE_PAIRING_SELF_TARGET] = COAP_CODE(5, 1),
    [BRIDGE_PAIRING_NO_FLASH]    = COAP_UNAVAILABLE,
    [BRIDGE_PAIRING_NO_IDENTITY] = COAP_UNAVAILABLE,
    [BRIDGE_PAIRING_RADIO]       = COAP_UNAVAILABLE,
    [BRIDGE_PAIRING_QUEUED]      = COAP_UNAVAILABLE,
    [BRIDGE_PAIRING_NETWORK]     = COAP_UNAVAILABLE,
    [BRIDGE_PAIRING_OPEN_FAILED] = COAP_UNAVAILABLE,
    [BRIDGE_PAIRING_NO_RADIO]    = COAP_UNAVAILABLE,
};

uint8_t pair_request_code(unsigned rc) {
    return rc < PAIR_REQUEST_RC_COUNT ? codes[rc] : COAP_INTERNAL;
}

const char *pair_request_text(unsigned rc) {
    switch (rc) {
        case PAIR_REQUEST_FORWARD:
            return "for the radio task";
        case PAIR_REQUEST_NOT_OURS:
            return "the path names another bridge's serial";
        case PAIR_REQUEST_METHOD:
            return "not a POST";
        case PAIR_REQUEST_MALFORMED:
            return "malformed payload (one TLV 0x01 of 4 bytes, the duration, needed)";
        default:
            return pair_remote_text((enum bridge_pairing_result)rc);
    }
}

/* --- Duplicates ---------------------------------------------------------------- */
void pair_request_key_of(const struct coap_msg *m, uint32_t dur_s, struct pair_request_key *k) {
    memset(k, 0, sizeof *k);
    k->mid   = m->mid;
    k->tkl   = m->tkl <= sizeof k->token ? m->tkl : (uint8_t)sizeof k->token;
    k->dur_s = dur_s;
    memcpy(k->token, m->token, k->tkl);
}

bool pair_request_same(const struct pair_request_key *a, const struct pair_request_key *b) {
    return a->mid == b->mid && a->tkl == b->tkl && a->dur_s == b->dur_s
           && memcmp(a->token, b->token, a->tkl) == 0;
}

bool pair_request_seen_find(const struct pair_request_seen *s,
                            const struct pair_request_key  *k,
                            uint32_t                        now_ms,
                            enum bridge_pairing_result     *rc,
                            uint32_t                       *secs) {
    for (unsigned i = 0; i < PAIR_REQUEST_SEEN; i++) {
        if (s->e[i].used && pair_request_same(&s->e[i].k, k)
            && (uint32_t)(now_ms - s->e[i].at_ms) < PAIR_REQUEST_LIFETIME_MS) {
            *rc   = (enum bridge_pairing_result)s->e[i].rc;
            *secs = s->e[i].secs;
            return true;
        }
    }
    return false;
}

void pair_request_seen_add(struct pair_request_seen      *s,
                           const struct pair_request_key *k,
                           enum bridge_pairing_result     rc,
                           uint32_t                       secs,
                           uint32_t                       now_ms) {
    unsigned i = 0;
    while (i < PAIR_REQUEST_SEEN && !(s->e[i].used && s->e[i].k.mid == k->mid)) {
        i++; /* the same ID again: one entry, the newest request with it */
    }
    if (i == PAIR_REQUEST_SEEN) {
        i       = s->next % PAIR_REQUEST_SEEN;
        s->next = (i + 1u) % PAIR_REQUEST_SEEN;
    }
    s->e[i].used  = true;
    s->e[i].k     = *k;
    s->e[i].rc    = (uint8_t)rc;
    s->e[i].secs  = secs;
    s->e[i].at_ms = now_ms;
}

enum pair_request_sort pair_request_sort(const struct pair_request_seen *s,
                                         const struct pair_request_key  *in_work,
                                         const struct pair_request_key  *k,
                                         uint32_t                        now_ms,
                                         enum bridge_pairing_result     *rc,
                                         uint32_t                       *secs) {
    if (in_work && pair_request_same(k, in_work)) {
        return PAIR_REQUEST_COPY_IN_WORK;
    }
    if (pair_request_seen_find(s, k, now_ms, rc, secs)) {
        return PAIR_REQUEST_COPY_DONE;
    }
    return in_work ? PAIR_REQUEST_WAIT : PAIR_REQUEST_NEW;
}
