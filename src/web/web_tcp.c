/* The TCP port of the status page or the config page
 * (bridge/include/status_page.h, config_page.h). lwIP's callbacks only record
 * what happened, and the net task's pass does the work.
 *
 * The page is the least important connection: its listener has lwIP's lowest
 * priority, which its connections take over. So one can never push another
 * out when all are in use, and gives way to the server's or the local protocol's. */
#include "web_tcp.h"

#if SERVER_MODE_NONE
#include "config_page.h"
#else
#include "status_page.h"
#endif

#include "log.h"

#include "lwip/tcp.h"

#include <stdio.h>
#include <string.h>

#define PAGE_MS    20000u /* for the request and the whole answer */
#define PAGE_CHUNK 512u

/* What answers a request: the config page with no server, else the status page. */
#if SERVER_MODE_NONE
#define PIECE_MAX PAGE_OUT_MAX
typedef struct config_page_request request_t;
#define request_input config_page_input
#define request_next  config_page_next
#define request_keeps config_page_keeps
#define request_waits config_page_waits
#define KEEP_MS       PAGE_KEEP_MS
#else
#define PIECE_MAX     STATUS_PAGE_LINE_MAX
typedef struct status_page_request request_t;
#define request_input status_page_input
#define KEEP_MS       PAGE_MS
static bool                        request_keeps(const request_t *r) {
    (void)r;
    return false;
}
static bool request_waits(request_t *r) {
    (void)r;
    return false;
}
static size_t request_next(request_t *r, unsigned *at, char *out) {
    if (*at == 0) {
        *at = 1;
        return (size_t)snprintf(out, PIECE_MAX, "%s", status_page_header(r));
    }
    unsigned     line = *at - 1u;
    const size_t n    = r->other ? 0 : status_page_next(&line, out);
    *at               = line + 1u;
    return n;
}
#endif
_Static_assert(PAGE_CHUNK >= PIECE_MAX, "a piece always fits");

static struct {
    struct tcp_pcb *pcb;
    request_t       req;
    unsigned        at; /* the next piece */
    uint32_t        since_ms;
    bool            used, timed, heard, asked, gone;
    bool            kept;   /* open since an earlier request */
    bool            shut;   /* the client closed its side */
    bool            wanted; /* by another client, so it is not kept after this answer */
} page;
static struct tcp_pcb_listen *port;

/* While one asks or is answered, the next is not heard. It tries again by itself after about 1 s,
 * then 3 and 7, and need not know. */
static void port_open(bool is_open) {
    if (port) {
        port->backlog = is_open ? TCP_DEFAULT_LISTEN_BACKLOG : 0;
    }
}

static err_t on_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err) {
    (void)arg;
    if (p == NULL) {
        page.shut = true;
        page.gone = page.gone || !page.asked; /* a client may close its side once it asked */
        return ERR_OK;
    }
    page.heard = true;
    port_open(false);
    for (const struct pbuf *q = p; q && err == ERR_OK && (!page.asked || SERVER_MODE_NONE);
         q                    = q->next) {
        page.asked = request_input(&page.req, q->payload, q->len);
    }
    tcp_recved(pcb, p->tot_len);
    pbuf_free(p);
    return ERR_OK;
}

static void on_err(void *arg, err_t err) {
    (void)arg;
    (void)err;
    page.pcb  = NULL; /* already freed by lwIP */
    page.gone = true;
}

/* For the next request on the same connection. */
static void keep_page(void) {
    struct tcp_pcb *pcb = page.pcb;
    memset(&page, 0, sizeof page);
    page.pcb  = pcb;
    page.used = page.kept = true;
    port_open(true);
}

static void close_page(bool abort) {
    if (page.pcb) {
        tcp_recv(page.pcb, NULL);
        tcp_err(page.pcb, NULL);
        if (abort || tcp_close(page.pcb) != ERR_OK) {
            tcp_abort(page.pcb);
        }
    }
    memset(&page, 0, sizeof page);
    port_open(true);
}

static err_t on_accept(void *arg, struct tcp_pcb *pcb, err_t err) {
    (void)arg;
    if (err != ERR_OK || pcb == NULL) {
        return ERR_VAL;
    }
    /* One at a time. One that said nothing yet gives way, as a browser may open one to spare. So
     * does one that is kept open and has nothing on its way. This one was on its way in when the
     * other began to ask, else it was not heard (port_open()). */
    if (page.used && (page.heard || page.gone)) {
        page.wanted = true;
        tcp_abort(pcb);
        return ERR_ABRT;
    }
    close_page(!page.kept); /* what a kept one was sent must still arrive */
    page.used = true;
    page.pcb  = pcb;
    tcp_nagle_disable(pcb); /* else the second piece waits for the first, send_some() */
    tcp_recv(pcb, on_recv);
    tcp_err(pcb, on_err);
    return ERR_OK;
}

static void open_port(void) {
    struct tcp_pcb *pcb = tcp_new_ip_type(IPADDR_TYPE_V4);
    struct tcp_pcb *l   = NULL;
    if (pcb && tcp_bind(pcb, IP_ANY_TYPE, WEB_TCP_PORT) == ERR_OK) {
        tcp_setprio(pcb, TCP_PRIO_MIN);
        l = tcp_listen(pcb);
    }
    if (l == NULL) {
        if (pcb) {
            tcp_abort(pcb);
        }
        LOG("status: port %u not opened: no page", (unsigned)WEB_TCP_PORT);
        return;
    }
    port = (struct tcp_pcb_listen *)l;
    tcp_accept(l, on_accept);
}

/* The next piece, once at most one is on its way. With two, the client answers at once, and need
 * not be waited for up to 0.2 s for each. True at the end. */
static bool send_some(void) {
    char     b[PAGE_CHUNK];
    size_t   n  = 0, k;
    unsigned at = page.at;
    if (tcp_sndqueuelen(page.pcb) > 1u) {
        return false;
    }
    bool end = false;
    while (!end && sizeof b - n >= PIECE_MAX) {
        k = request_next(&page.req, &at, b + n);
        n += k;
        end = k == 0;
    }
    if (n != 0) {
        if (tcp_write(page.pcb, b, (u16_t)n, TCP_WRITE_FLAG_COPY) != ERR_OK) {
            return false; /* no memory now: the same piece in a later pass */
        }
        (void)tcp_output(page.pcb);
    }
    page.at = at;
    return end;
}

void web_poll(uint32_t now_ms) {
    static bool started;
    if (!started) {
        started = true;
        open_port();
    }
#if SERVER_MODE_NONE
    config_page_poll(now_ms);
#endif
    if (!page.used) {
        return;
    }
    if (!page.timed) {
        page.timed    = true;
        page.since_ms = now_ms;
    }
    if (!page.gone && page.asked && request_waits(&page.req)) {
        page.since_ms = now_ms; /* it is the flash that takes long, not the client */
        return;
    }
    const bool idle = page.kept && !page.heard;
    if (page.gone || now_ms - page.since_ms >= (idle ? KEEP_MS : PAGE_MS)) {
        close_page(!idle);
    } else if (page.asked && send_some()) {
        if (request_keeps(&page.req) && !page.shut && !page.wanted) {
            keep_page();
        } else {
            close_page(false);
        }
    }
}
