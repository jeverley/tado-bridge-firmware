/* The listener (docs/debug-log.md, part 1): turns frames of a tado network that
 * another bridge runs into lines of text. It decrypts, drops repeated frames and
 * leaves out keys and sign-ins. It explains nothing and has no way to send.
 *
 * A message is a line. One that comes in parts is a line for each, "part 7 96/300|text":
 * its number, how much of it that makes, and the text to put together, which the config
 * page does (config.html). So no message is ever held here.
 *
 * Hardware independent, one caller, no allocation: tests/host/test_listen.c. */
#ifndef LISTEN_H
#define LISTEN_H

#include "ccm.h"
#include "mac.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* What has to stay over a restart. Never logged or shown. */
struct listen_secret {
    uint8_t key[CCM_KEY_LEN];
    uint8_t bridge[MAC_EUI_LEN]; /* the tado bridge's address, as on the air */
    bool    has_bridge;
};

enum listen_key_state {
    LISTEN_KEY_NONE,
    LISTEN_KEY_FOUND,  /* has opened nothing yet since the start */
    LISTEN_KEY_IN_USE, /* has opened a frame */
};

struct listen_counts {
    uint32_t frames;     /* all that arrived */
    uint32_t damaged;    /* bad checksum */
    uint32_t messages;   /* begun */
    uint32_t repeats;    /* the same frame again */
    uint32_t no_key;     /* could not be tried, as there is no key */
    uint32_t wrong_key;  /* neither the network's key nor the pairing key opens it */
    uint32_t incomplete; /* messages of which a part is missing */
    uint32_t cut;        /* lines that were too long */
    uint32_t wake;       /* wake-up signals */
    uint32_t other;      /* advertisements, answers of the radio and the like */
    uint32_t wrapped;    /* pairings whose key only the device can read */
};

/* Forgets everything. saved: from an earlier run, or NULL. */
void listen_init(const struct listen_secret *saved);

/* A frame from the radio, as the chip gives it: without its length and status bytes.
 * when: how the line begins. now_ms: any clock that does not jump. */
void listen_frame(const uint8_t *frame, size_t len, bool crc_ok, const char *when, uint32_t now_ms);

/* Provided by the caller: a finished line, without a line end. */
void listen_line(const char *line, size_t len);

enum listen_key_state       listen_key_state(void);
const struct listen_counts *listen_counts(void);

/* True once each time there is something new to save. */
bool listen_secret_take(struct listen_secret *out);

#endif
