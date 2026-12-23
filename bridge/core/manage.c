/* Managing the bridge (bridge_manage.h), and what a server's connection asks
 * of it (bridge_server.h). The board does the work, for one request at a time.
 * What is here is whose request that is. */
#include "bridge_manage.h"

#include "board_interface.h"
#include "bridge_server.h"

static uint32_t ticket_new(void) {
    static uint32_t last;
    last++;
    return last ? last : ++last;
}

/* --- Pairing window ---------------------------------------------------------------- */
static uint32_t pairing; /* the ticket of the request the radio has, 0 for none */
/* The outcome that its caller had not collected when the next request came. */
static struct {
    uint32_t                   ticket;
    enum bridge_pairing_result rc;
    uint32_t                   secs;
} pairing_kept;

uint32_t bridge_pairing_request(bool open, uint32_t secs) {
    enum bridge_pairing_result rc;
    uint32_t                   left = 0;
    if (pairing && board_pairing_result_take(&rc, &left)) {
        pairing_kept.ticket = pairing;
        pairing_kept.rc     = rc;
        pairing_kept.secs   = left;
        pairing             = 0;
    }
    if (pairing || (open && secs == 0) || !board_pairing_request(open, secs)) {
        return 0;
    }
    pairing = ticket_new();
    return pairing;
}

bool bridge_pairing_is_known(uint32_t ticket) {
    return ticket && (ticket == pairing || ticket == pairing_kept.ticket);
}

bool bridge_pairing_withdraw(uint32_t ticket) {
    if (!ticket || ticket != pairing || !board_pairing_withdraw()) {
        return false;
    }
    pairing = 0;
    return true;
}

bool bridge_pairing_result_take(uint32_t ticket, enum bridge_pairing_result *rc, uint32_t *secs) {
    if (!ticket) {
        return false;
    }
    if (ticket == pairing_kept.ticket) {
        *rc                 = pairing_kept.rc;
        *secs               = pairing_kept.secs;
        pairing_kept.ticket = 0;
        return true;
    }
    if (ticket != pairing || !board_pairing_result_take(rc, secs)) {
        return false;
    }
    pairing = 0;
    return true;
}

bool bridge_pairing_is_open(void) {
    return board_pairing_is_open();
}

/* --- Updates --------------------------------------------------------------------------- */
static struct {
    uint32_t ticket;  /* whose turn it is, 0 for nobody's */
    uint32_t block;   /* whose block the board has, 0 for none */
    uint32_t last_ms; /* the turn began, or its last block came */
} update;

bool bridge_update_is_busy(void) {
    enum bridge_update_result rc;
    if (update.block && update.block != update.ticket && board_update_result_take(&rc, NULL, 0)) {
        update.block = 0; /* its sender has gone: nobody else gets the outcome */
    }
    return board_update_is_busy();
}

uint32_t bridge_update_begin(uint32_t now_ms) {
    if (update.ticket) {
        enum bridge_update_result rc;
        if (now_ms - update.last_ms < BRIDGE_UPDATE_SILENT_MS) {
            return 0;
        }
        if (update.block == update.ticket) {
            if (!board_update_result_take(&rc, NULL, 0)) {
                return 0; /* the flash is slow, not the sender */
            }
            update.block = 0; /* its sender never came back for it */
        }
        bridge_update_cancel(update.ticket);
    }
    update.ticket  = ticket_new();
    update.last_ms = now_ms;
    return update.ticket;
}

bool bridge_update_is_held(uint32_t ticket) {
    return ticket && ticket == update.ticket;
}

bool bridge_update_block(uint32_t       ticket,
                         uint32_t       now_ms,
                         uint32_t       num,
                         bool           more,
                         const uint8_t *data,
                         size_t         len,
                         bool           signed_in) {
    if (!bridge_update_is_held(ticket) || bridge_update_is_busy()
        || !board_update_block(num, more, data, len, signed_in)) {
        return false;
    }
    update.block   = ticket;
    update.last_ms = now_ms;
    return true;
}

bool bridge_update_result_take(uint32_t                   ticket,
                               enum bridge_update_result *rc,
                               char                      *why,
                               size_t                     cap) {
    if (!bridge_update_is_held(ticket) || ticket != update.block
        || !board_update_result_take(rc, why, cap)) {
        return false;
    }
    update.block = 0;
    if (*rc == BRIDGE_UPDATE_DONE) {
        update.ticket = 0;
    }
    return true;
}

void bridge_update_cancel(uint32_t ticket) {
    if (bridge_update_is_held(ticket)) {
        update.ticket = 0;
        board_update_cancel();
    }
}

size_t bridge_update_status_get(char *out, size_t cap) {
    return board_update_status_get(out, cap);
}

/* --- The bridge itself ------------------------------------------------------------------ */
void bridge_info_get(struct bridge_info *out) {
    board_info_get(out);
}

void bridge_restart(void) {
    board_restart();
}

/* --- For a server --------------------------------------------------------------------- */
#if !BRIDGE_COORDINATOR
enum bridge_identity_state bridge_server_identity_get(const struct store_id **out) {
    return board_identity_get(out);
}

bool bridge_server_network_key_get(uint8_t out[BRIDGE_KEY_LEN]) {
    return board_network_key_get(out);
}

bool bridge_server_joiner_peek(struct bridge_joiner *out) {
    return board_joiner_peek(out);
}

void bridge_server_joiner_pop(void) {
    board_joiner_pop();
}

bool bridge_server_joiner_is_waiting(const uint8_t ipv6[16], bool but_oldest) {
    return board_joiner_is_waiting(ipv6, but_oldest);
}

void bridge_server_light_set(bool on) {
    board_light_set(on);
}
#endif
