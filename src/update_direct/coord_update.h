#ifndef COORD_UPDATE_H
#define COORD_UPDATE_H

/* The bridge's update with no server (SERVER_MODE=none, docs/coordinator.md
 * "Updating the bridge"): tools/update/upload.py connects over the home
 * network and proves with a signature that it is the owner's. What it
 * sends goes to the update task as a server's blocks would
 * (src/fwupd_task.h), so the slots, the checks, the install and the
 * rollback are the ones of src/fwupd.h.
 *
 * One TCP connection at a time, all in turn:
 *   bridge  "TBU1", a random number of 32 bytes, new for each connection
 *   tool    a request of 132 bytes: command, 3 zero bytes, a slot header
 *           (src/fwimg.h, 64 bytes), an ECDSA signature (P-256, SHA-256;
 *           r and s of 32 bytes each) over "TBU1" | command | 3 zero bytes | the random number |
 * header bridge  an answer: enum coord_update_code, a length, that much text tool    after
 * COORD_UPDATE_OK to an update, the image in blocks of 1024 bytes, the last one shorter, each once
 * the one before it was answered; the last answer is COORD_UPDATE_DONE. The header holds the
 * image's SHA-256, so the signature covers every byte of it, and the random number keeps a recorded
 * request from being used again. Nothing is written before the signature is checked.
 *
 * A sign-in names the image the tool expects to run, by its header. That
 * it can be reached this way is what makes a new image good
 * (coord_update_signed_in(), src/server/session.h session_ready()): one that could
 * not be updated any more is not kept.
 *
 * Hardware independent: the connection, the signature check and the update
 * task are behind the port below (coord_update_port.c). Host test
 * tests/host/test_coord_update.c, with the real tool, update logic and
 * bootloader. Net task only. */

#include "fwupd.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define COORD_UPDATE_NONCE 32u
#define COORD_UPDATE_KEY   64u /* a point on P-256: x, y */
#define COORD_UPDATE_SIG   64u

#define COORD_UPDATE_CMD_UPDATE  'U'
#define COORD_UPDATE_CMD_SIGN_IN 'S' /* answered with fwupd_status_text() */

enum coord_update_code {
    COORD_UPDATE_OK      = 0,
    COORD_UPDATE_DONE    = 1, /* the image is stored: the bridge restarts into it */
    COORD_UPDATE_REFUSED = 2, /* the connection ends */
};

#define COORD_UPDATE_REQUEST_MS 10000u /* from the connection to its whole request */
#define COORD_UPDATE_BLOCK_MS   30000u /* for each block */

/* A new connection. */
void coord_update_open(uint32_t now_ms);
/* Bytes from it. Returns how many were taken; the rest is to be offered
 * again, as nothing is taken while a block is being written. */
size_t coord_update_input(const uint8_t *p, size_t n, uint32_t now_ms);
/* In each pass, with or without a connection. True: close it, after what
 * was sent. */
bool coord_update_poll(uint32_t now_ms);
/* It is closed, by either side. A transfer under way is dropped. */
void coord_update_closed(void);
/* The tool has signed in to this image since it started. */
bool coord_update_signed_in(void);

/* --- Signature (coord_update_sig.c) ----------------------------------------------- */
/* The key is a point on the curve: none else can have signed anything. */
bool coord_update_key_ok(const uint8_t key[COORD_UPDATE_KEY]);
/* Several hundred ms on the bridge, like the check of a server's certificate. */
bool coord_update_verify(const uint8_t  key[COORD_UPDATE_KEY],
                         const uint8_t  sig[COORD_UPDATE_SIG],
                         const uint8_t *m,
                         size_t         n);

/* --- Port ------------------------------------------------------------------------ */
bool coord_update_port_send(const uint8_t *p, size_t n); /* all of it, or false */
void coord_update_port_random(uint8_t *out, size_t n);
/* coord_update_verify() with the public key this image was built with. */
bool coord_update_port_verify(const uint8_t sig[COORD_UPDATE_SIG], const uint8_t *m, size_t n);
/* src/fwupd_task.h, and the text of fwupd_status_text(). */
bool   coord_update_port_submit(uint32_t num, bool more, const uint8_t *data, size_t len);
bool   coord_update_port_result(enum fwupd_rc *rc, char *why, size_t cap);
void   coord_update_port_abort(void);
size_t coord_update_port_status(char *out, size_t cap);
void   coord_update_port_running(uint8_t id[FWIMG_ID_LEN]);
void   coord_update_port_note(const char *text); /* for the log */

#endif
