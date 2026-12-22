/* The status page's TCP port and the image's facts on the bridge
 * (src/status/status_page.h). As src/local/coordinator/coord_update_port.c, lwIP's
 * callbacks only record what happened, and the net task's pass does the
 * work.
 *
 * The page is the least important connection: its listener has lwIP's lowest
 * priority, which its connections take over. So one can never push another
 * out when all are in use, and gives way to the server's, the local protocol's or the
 * update's. */
#include "status_page.h"

#include "build_id.h"
#include "log.h"

#include "local/local.h"
#include "session.h"

#include "lwip/tcp.h"

#include <string.h>

#define PAGE_MS    20000u /* for the request and the whole answer */
#define PAGE_CHUNK 400u
_Static_assert(PAGE_CHUNK >= 2u * STATUS_PAGE_LINE_MAX, "a header or a line always fits");

static struct {
    struct tcp_pcb            *pcb;
    struct status_page_request req;
    unsigned                   at; /* the next line */
    uint32_t                   since_ms;
    bool                       used, timed, asked, header, gone;
} page;
static uint64_t up_ms;

static err_t on_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err) {
    (void)arg;
    if (p == NULL) {
        page.gone = page.gone || !page.asked; /* a client may close its side once it asked */
        return ERR_OK;
    }
    for (const struct pbuf *q = p; q && err == ERR_OK && !page.asked; q = q->next) {
        page.asked = status_page_input(&page.req, q->payload, q->len);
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

static err_t on_accept(void *arg, struct tcp_pcb *pcb, err_t err) {
    (void)arg;
    if (err != ERR_OK || pcb == NULL) {
        return ERR_VAL;
    }
    if (page.used) {
        tcp_abort(pcb); /* one at a time */
        return ERR_ABRT;
    }
    page.used = true;
    page.pcb  = pcb;
    tcp_recv(pcb, on_recv);
    tcp_err(pcb, on_err);
    return ERR_OK;
}

static void open_port(void) {
    struct tcp_pcb *pcb = tcp_new_ip_type(IPADDR_TYPE_V4);
    struct tcp_pcb *l   = NULL;
    if (pcb && tcp_bind(pcb, IP_ANY_TYPE, STATUS_PAGE_TCP_PORT) == ERR_OK) {
        tcp_setprio(pcb, TCP_PRIO_MIN);
        l = tcp_listen_with_backlog(pcb, 1);
    }
    if (l == NULL) {
        if (pcb) {
            tcp_abort(pcb);
        }
        LOG("status: port %u not opened: no status page", (unsigned)STATUS_PAGE_TCP_PORT);
        return;
    }
    tcp_accept(l, on_accept);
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
}

/* The next piece, once the one before it has arrived. True at the end. */
static bool send_some(void) {
    char     b[PAGE_CHUNK];
    size_t   n  = 0, k;
    unsigned at = page.at;
    if (tcp_sndqueuelen(page.pcb) != 0) {
        return false;
    }
    if (!page.header) {
        const char *h = status_page_header(&page.req);
        n             = strlen(h);
        memcpy(b, h, n);
    }
    bool end = page.req.other;
    while (!end && sizeof b - n >= STATUS_PAGE_LINE_MAX) {
        k = status_page_next(&at, b + n);
        n += k;
        end = k == 0;
    }
    if (n != 0) {
        if (tcp_write(page.pcb, b, (u16_t)n, TCP_WRITE_FLAG_COPY) != ERR_OK) {
            return false; /* no memory now: the same piece in a later pass */
        }
        (void)tcp_output(page.pcb);
    }
    page.header = true;
    page.at     = at;
    return end;
}

void status_page_poll(uint32_t now_ms) {
    static bool     started;
    static uint32_t last_ms;
    if (!started) {
        started = true;
        last_ms = now_ms;
        up_ms   = now_ms;
        open_port();
    }
    up_ms += now_ms - last_ms; /* the tick count starts again after 49 days */
    last_ms = now_ms;
    if (!page.used) {
        return;
    }
    if (!page.timed) {
        page.timed    = true;
        page.since_ms = now_ms;
    }
    if (page.gone || now_ms - page.since_ms >= PAGE_MS) {
        close_page(true);
    } else if (page.asked && send_some()) {
        close_page(false);
    }
}

void status_page_port_image(struct status_page_image *out) {
    out->build = build_id;
    out->up_s  = (uint32_t)(up_ms / 1000u);
#if LOCAL_CONFIGURABLE
    char     rule[LOCAL_TIME_ZONE_MAX];
    uint32_t t;
    out->server    = "with no server";
    out->schedules = local_schedule_count() == 0             ? "none set"
                     : local_time_zone_get(rule) != LOCAL_OK ? "waiting for the time zone"
                     : !session_unix_time(&t)                ? "waiting for the time"
                                                             : "running";
    switch (local_zones_ready()) {
        case LOCAL_OK:
            out->configure = "possible, for zones whose devices' offsets are known";
            break;
        case LOCAL_UNKNOWN_KIND:
            out->configure = "refused, a device's kind is not known";
            break;
        case LOCAL_WALL:
            out->configure = "refused, a wall thermostat does not drive the boiler";
            break;
        default:
            out->configure = "refused, not enough is known of what drives the boiler";
            break;
    }
#else
    out->server    = SERVER_MODE_TADO ? "beside tado's cloud" : "beside its own server";
    out->configure = "done through the server";
    out->schedules = NULL;
#endif
}
