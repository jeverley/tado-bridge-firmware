/* The update's TCP port (src/update_direct/coord_update_port.h), as
 * src/status/status_tcp.c does the page's: lwIP's callbacks only record what
 * happened, and the work is done in the net task's pass. */
#include "coord_update_port.h"

#include "coord_update.h"

#include "fwupd_task.h"
#include "log.h"
#include "rng.h"
#include "watchdog.h"

#include "lwip/tcp.h"

#include <string.h>

/* Received and not yet taken: the tool sends a block and waits, so more
 * than this is no tool of ours, and lwIP keeps it back. */
#define RX_PBUFS 2u

/* 128 hex digits, "" for none (cmake/CMakeLists.txt). As text in the image,
 * where the tool looks for it before it sends one. */
static const char __attribute__((used)) key_hex[] = UPDATE_KEY;
static uint8_t                          key[COORD_UPDATE_KEY];

static struct {
    struct tcp_pcb *pcb;
    struct pbuf    *rx;
    uint16_t        rx_off;
    bool            used, opened, gone;
} conn;

/* --- lwIP callbacks ------------------------------------------------------------- */
static err_t on_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err) {
    (void)arg;
    (void)pcb;
    if (p == NULL) {
        conn.gone = true; /* its FIN: the tool never closes with an answer due */
        return ERR_OK;
    }
    if (err != ERR_OK) {
        pbuf_free(p);
        return ERR_OK;
    }
    if ((conn.rx ? pbuf_clen(conn.rx) : 0u) + pbuf_clen(p) > RX_PBUFS) {
        return ERR_MEM; /* offered again later */
    }
    if (conn.rx) {
        pbuf_cat(conn.rx, p);
    } else {
        conn.rx     = p;
        conn.rx_off = 0;
    }
    return ERR_OK;
}

static void on_err(void *arg, err_t err) {
    (void)arg;
    (void)err;
    conn.pcb  = NULL; /* already freed by lwIP */
    conn.gone = true;
}

static err_t on_accept(void *arg, struct tcp_pcb *pcb, err_t err) {
    (void)arg;
    if (err != ERR_OK || pcb == NULL) {
        return ERR_VAL;
    }
    if (conn.used) {
        tcp_abort(pcb); /* one at a time */
        return ERR_ABRT;
    }
    conn.used = true;
    conn.pcb  = pcb;
    tcp_recv(pcb, on_recv);
    tcp_err(pcb, on_err);
    tcp_nagle_disable(pcb);
    return ERR_OK;
}

/* --- Port ------------------------------------------------------------------------ */
bool coord_update_port_send(const uint8_t *p, size_t n) {
    if (conn.pcb == NULL || tcp_write(conn.pcb, p, (u16_t)n, TCP_WRITE_FLAG_COPY) != ERR_OK) {
        return false;
    }
    (void)tcp_output(conn.pcb);
    return true;
}

void coord_update_port_random(uint8_t *out, size_t n) {
    rng_bytes(out, n);
}

bool coord_update_port_verify(const uint8_t sig[COORD_UPDATE_SIG], const uint8_t *m, size_t n) {
    watchdog_make_room(WDG_NET, 100); /* hundreds of ms of P-256 */
    return coord_update_verify(key, sig, m, n);
}

bool coord_update_port_submit(uint32_t num, bool more, const uint8_t *data, size_t len) {
    return fwupd_task_submit(num, more, data, len, true);
}

bool coord_update_port_result(enum fwupd_rc *rc, char *why, size_t cap) {
    return fwupd_task_result(rc, why, cap);
}

void coord_update_port_abort(void) {
    fwupd_task_abort();
}

size_t coord_update_port_status(char *out, size_t cap) {
    return fwupd_status_text(out, cap);
}

void coord_update_port_running(uint8_t id[FWIMG_ID_LEN]) {
    struct fwupd_info in;
    fwupd_info(&in);
    memcpy(id, in.run_id, FWIMG_ID_LEN);
}

void coord_update_port_note(const char *text) {
    LOG("update: port %u: %s", (unsigned)COORD_UPDATE_TCP_PORT, text);
}

/* --- Net task -------------------------------------------------------------------- */
static void close_conn(void) {
    coord_update_closed();
    if (conn.pcb) {
        tcp_recv(conn.pcb, NULL);
        tcp_err(conn.pcb, NULL);
        if (tcp_close(conn.pcb) != ERR_OK) {
            tcp_abort(conn.pcb);
        }
    }
    if (conn.rx) {
        pbuf_free(conn.rx);
    }
    memset(&conn, 0, sizeof conn);
}

static void take_rx(uint32_t now_ms) {
    while (conn.rx) {
        struct pbuf *p = conn.rx;
        size_t       n = coord_update_input(
            (const uint8_t *)p->payload + conn.rx_off, (size_t)(p->len - conn.rx_off), now_ms);
        if (conn.pcb) {
            tcp_recved(conn.pcb, (u16_t)n);
        }
        conn.rx_off = (uint16_t)(conn.rx_off + n);
        if (conn.rx_off < p->len) {
            return;
        }
        conn.rx = p->next;
        if (conn.rx) {
            pbuf_ref(conn.rx);
        }
        pbuf_free(p); /* p alone: its next keeps the reference taken above */
        conn.rx_off = 0;
    }
}

static uint8_t digit(char c) {
    return (uint8_t)(c <= '9' ? c - '0' : c - 'a' + 10);
}

static void open_port(void) {
    if (sizeof key_hex != 2u * COORD_UPDATE_KEY + 1u) {
        LOG("update: built without UPDATE_KEY: this image takes no update, only the debug probe "
            "can replace it");
        return;
    }
    for (unsigned i = 0; i < COORD_UPDATE_KEY; i++) {
        key[i] = (uint8_t)(digit(key_hex[2u * i]) << 4 | digit(key_hex[2u * i + 1u]));
    }
    if (!coord_update_key_ok(key)) {
        LOG("update: UPDATE_KEY is no key of upload.py's: this image takes no update, only the "
            "debug probe can replace it");
        return;
    }
    struct tcp_pcb *pcb = tcp_new_ip_type(IPADDR_TYPE_V4);
    if (pcb == NULL || tcp_bind(pcb, IP_ANY_TYPE, COORD_UPDATE_TCP_PORT) != ERR_OK) {
        LOG("update: port %u not opened: no update possible", (unsigned)COORD_UPDATE_TCP_PORT);
        return;
    }
    /* As HomeKit's connections (src/homekit/hk_tcp.c), which half-open ones
     * here would end otherwise, and above the status page's. */
    tcp_setprio(pcb, LOCAL_TCP_PRIO); /* src/lwipopts.h */
    struct tcp_pcb *l = tcp_listen_with_backlog(pcb, 1);
    if (l == NULL) {
        LOG("update: port %u not opened: no update possible", (unsigned)COORD_UPDATE_TCP_PORT);
        return;
    }
    tcp_accept(l, on_accept);
    LOG("update: port %u takes updates signed with the owner's key %.8s...",
        (unsigned)COORD_UPDATE_TCP_PORT,
        key_hex);
}

void coord_update_port_poll(uint32_t now_ms) {
    static bool started;
    if (!started) {
        started = true;
        open_port();
    }
    if (conn.used && !conn.opened) {
        conn.opened = true;
        coord_update_open(now_ms);
    }
    bool end = coord_update_poll(now_ms); /* also takes the result a closed one left behind */
    if (!conn.used) {
        return;
    }
    take_rx(now_ms);
    if (end || coord_update_poll(now_ms) || conn.gone) {
        close_conn();
    }
}
