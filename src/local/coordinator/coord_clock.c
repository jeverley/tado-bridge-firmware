/* The time with no server (src/local/coordinator/coord_clock.h). */
#include "coord_clock.h"

#include <string.h>

static bool     known;
static uint32_t base_s, base_ms;

void coord_clock_reset(void) {
    known = false;
}

bool coord_clock_set(uint32_t unix_s, uint32_t now_ms) {
    if (unix_s < COORD_CLOCK_MIN) {
        return false;
    }
    base_s  = unix_s;
    base_ms = now_ms;
    known   = true;
    return true;
}

bool coord_clock_get(uint32_t now_ms, uint32_t *unix_s) {
    if (!known) {
        return false;
    }
    /* The base moves along by whole seconds, so the uptime may wrap. */
    uint32_t s = (now_ms - base_ms) / 1000u;
    base_s += s;
    base_ms += s * 1000u;
    *unix_s = base_s;
    return true;
}

/* RFC 4330 4: leap indicator, version and mode; stratum; the originate
 * timestamp at 24, transmit at 40. */
#define LI_VN_MODE_CLIENT 0x23u /* no warning, version 4, client */
#define MODE_SERVER       4u
#define LI_NO_TIME        3u
#define STRATUM_MAX       15u
#define AT_ORIGINATE      24u
#define AT_TRANSMIT       40u
#define NTP_TO_UNIX       2208988800u /* 1900 to 1970 */

void coord_sntp_request(uint8_t out[COORD_SNTP_LEN], const uint8_t nonce[COORD_SNTP_NONCE]) {
    memset(out, 0, COORD_SNTP_LEN);
    out[0] = LI_VN_MODE_CLIENT;
    memcpy(out + AT_TRANSMIT, nonce, COORD_SNTP_NONCE);
}

bool coord_sntp_reply(const uint8_t *p,
                      size_t         n,
                      const uint8_t  nonce[COORD_SNTP_NONCE],
                      uint32_t      *unix_s) {
    if (n < COORD_SNTP_LEN || (p[0] & 7u) != MODE_SERVER || p[0] >> 6 == LI_NO_TIME || p[1] == 0
        || p[1] > STRATUM_MAX || memcmp(p + AT_ORIGINATE, nonce, COORD_SNTP_NONCE) != 0) {
        return false;
    }
    const uint8_t *t = p + AT_TRANSMIT;
    uint32_t       s = (uint32_t)t[0] << 24 | (uint32_t)t[1] << 16 | (uint32_t)t[2] << 8 | t[3];
    /* Modulo 2^32, so it also holds after the seconds wrap in 2036. */
    *unix_s = s - NTP_TO_UNIX;
    return s != 0;
}

uint32_t coord_sntp_wait_ms(unsigned unanswered) {
    if (unanswered == 0) {
        return 3600000u;
    }
    return 15000u << (unanswered > 7u ? 6u : unanswered - 1u);
}
