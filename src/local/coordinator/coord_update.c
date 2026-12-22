/* The bridge's update with no server (src/local/coordinator/coord_update.h). */
#include "coord_update.h"

#include <string.h>

#define MAGIC   "TBU1"
#define MAGIC_N 4u
#define CMD_N   4u
#define REQUEST (CMD_N + FWIMG_HDR_LEN + COORD_UPDATE_SIG)
#define TEXT    220u

static enum {
    CLOSED,
    REQUEST_DUE,
    SUBMIT, /* buf holds a block the update task has not taken yet */
    WRITING,
    BLOCK_DUE,
    ENDING,
} state;
static uint8_t  nonce[COORD_UPDATE_NONCE];
static uint8_t  buf[FWUPD_BLOCK];
static size_t   have, want;
static uint32_t num, blocks, size;
static uint32_t since_ms;
static bool     in_task; /* the update task has a block, maybe of a connection that is gone */
static bool     signed_in;

static void answer(enum coord_update_code code, const char *text) {
    uint8_t b[2 + TEXT];
    size_t  n = strlen(text);
    n         = n < TEXT ? n : TEXT;
    b[0]      = (uint8_t)code;
    b[1]      = (uint8_t)n;
    memcpy(b + 2, text, n);
    if (!coord_update_port_send(b, 2u + n) || code != COORD_UPDATE_OK) {
        state = ENDING;
    }
}

static void drop(const char *why) {
    if (state == SUBMIT || state == WRITING || state == BLOCK_DUE) {
        coord_update_port_abort();
    }
    state = ENDING;
    coord_update_port_note(why);
}

void coord_update_open(uint32_t now_ms) {
    uint8_t hello[MAGIC_N + COORD_UPDATE_NONCE];
    coord_update_port_random(nonce, sizeof nonce);
    memcpy(hello, MAGIC, MAGIC_N);
    memcpy(hello + MAGIC_N, nonce, sizeof nonce);
    have     = 0;
    want     = REQUEST;
    since_ms = now_ms;
    state    = coord_update_port_send(hello, sizeof hello) ? REQUEST_DUE : ENDING;
}

static bool signature_ok(void) {
    uint8_t m[MAGIC_N + CMD_N + COORD_UPDATE_NONCE + FWIMG_HDR_LEN];
    memcpy(m, MAGIC, MAGIC_N);
    memcpy(m + MAGIC_N, buf, CMD_N);
    memcpy(m + MAGIC_N + CMD_N, nonce, sizeof nonce);
    memcpy(m + MAGIC_N + CMD_N + sizeof nonce, buf + CMD_N, FWIMG_HDR_LEN);
    return coord_update_port_verify(buf + CMD_N + FWIMG_HDR_LEN, m, sizeof m);
}

static void sign_in(const struct fwimg_hdr *h) {
    uint8_t run[FWIMG_ID_LEN];
    char    text[TEXT + 1u];
    coord_update_port_running(run);
    if (h != NULL && memcmp(h->sha256, run, sizeof run) == 0 && !signed_in) {
        signed_in = true;
        coord_update_port_note("upload.py has signed in with the owner's key");
    }
    (void)coord_update_port_status(text, sizeof text);
    answer(COORD_UPDATE_OK, text);
    state = ENDING;
}

static void request(void) {
    struct fwimg_hdr h;
    const uint8_t    cmd = buf[0];
    if (!signature_ok()) {
        coord_update_port_note("a request with a wrong signature: refused");
        answer(COORD_UPDATE_REFUSED, "the signature does not match this bridge's key");
        return;
    }
    bool named = fwimg_hdr_parse(buf + CMD_N, &h);
    if (cmd == COORD_UPDATE_CMD_SIGN_IN) {
        sign_in(named ? &h : NULL);
        return;
    }
    if (cmd != COORD_UPDATE_CMD_UPDATE || !named) {
        answer(COORD_UPDATE_REFUSED, "not a request this bridge knows");
        return;
    }
    /* Block 0 of the update task: the header, then zeros. */
    memmove(buf, buf + CMD_N, FWIMG_HDR_LEN);
    memset(buf + FWIMG_HDR_LEN, 0, sizeof buf - FWIMG_HDR_LEN);
    size   = h.size;
    blocks = (size + FWUPD_BLOCK - 1u) / FWUPD_BLOCK;
    num    = 0;
    have   = sizeof buf;
    state  = SUBMIT;
}

static void submit(void) {
    if (!in_task && coord_update_port_submit(num, num != blocks, buf, have)) {
        in_task = true;
        state   = WRITING;
    }
}

size_t coord_update_input(const uint8_t *p, size_t n, uint32_t now_ms) {
    size_t used = 0;
    while (used < n && (state == REQUEST_DUE || state == BLOCK_DUE)) {
        size_t k = want - have < n - used ? want - have : n - used;
        memcpy(buf + have, p + used, k);
        have += k;
        used += k;
        if (have < want) {
            break;
        }
        since_ms = now_ms;
        if (state == REQUEST_DUE) {
            request();
        } else {
            state = SUBMIT;
        }
        if (state == SUBMIT) {
            submit();
        }
    }
    return used;
}

static void result(uint32_t now_ms) {
    enum fwupd_rc rc;
    char          why[96];
    if (!in_task || !coord_update_port_result(&rc, why, sizeof why)) {
        return;
    }
    in_task = false;
    if (state != WRITING) {
        return; /* of a connection that is gone */
    }
    if (rc == FWUPD_DONE) {
        answer(COORD_UPDATE_DONE, why);
    } else if (rc != FWUPD_CONTINUE) {
        coord_update_port_abort();
        answer(COORD_UPDATE_REFUSED, why);
    } else {
        uint32_t off = num * FWUPD_BLOCK;
        num++;
        have     = 0;
        want     = size - off < FWUPD_BLOCK ? size - off : FWUPD_BLOCK;
        since_ms = now_ms;
        state    = BLOCK_DUE;
        answer(COORD_UPDATE_OK, why);
        if (state == ENDING) {
            coord_update_port_abort();
        }
    }
}

bool coord_update_poll(uint32_t now_ms) {
    result(now_ms);
    if (state == SUBMIT) {
        submit();
    }
    if (state == REQUEST_DUE && now_ms - since_ms >= COORD_UPDATE_REQUEST_MS) {
        drop("no request within 10 s: closed");
    } else if (state == BLOCK_DUE && now_ms - since_ms >= COORD_UPDATE_BLOCK_MS) {
        drop("no block within 30 s: the update is dropped");
    }
    return state == ENDING;
}

void coord_update_closed(void) {
    if (state == SUBMIT || state == WRITING || state == BLOCK_DUE) {
        drop("the connection closed in the middle: the update is dropped");
    }
    state = CLOSED;
}

bool coord_update_signed_in(void) {
    return signed_in;
}
