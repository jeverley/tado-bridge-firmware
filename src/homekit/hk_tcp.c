/* The ADK's TCP stream manager (HAPPlatformTCPStreamManager.h) on lwIP's raw
 * API, in the net task, the only lwIP context (src/lwipopts.h).
 *
 * lwIP's callbacks only record what happened: a connection waiting to be
 * accepted, data received, the peer's close, an error. hk_tcp_poll(), run
 * from the net task's loop after lwIP's input, hands the events to the ADK,
 * so its callbacks are never invoked from inside lwIP or synchronously from
 * the call that registered them, as the interface requires.
 *
 * Received data is held as lwIP's pbufs until the ADK reads it. A stream
 * holds at most HK_TCP_RX_PBUFS of them: beyond that the receive callback
 * refuses the segment (ERR_MEM) and lwIP offers it again later, so a slow
 * controller cannot take the receive pool that the cloud session needs.
 *
 * The port stays open in lwIP once opened. The ADK closes and opens its
 * listener when the list of devices changes, and lwIP refuses to open a port
 * again for the two minutes a connection the bridge closed stays in
 * TIME_WAIT. While the ADK has it closed, a new connection is refused. */
#include "hk_tcp.h"

#include "lwip/tcp.h"

#include <string.h>

#define HK_TCP_RX_PBUFS 2u

struct stream {
    struct tcp_pcb                   *pcb; /* NULL: free, or closed by lwIP */
    bool                              used;
    struct pbuf                      *rx; /* received, not yet read */
    uint16_t                          rx_off;
    bool                              peer_closed; /* FIN received */
    bool                              failed;      /* lwIP freed the pcb (err callback) */
    HAPPlatformTCPStreamEvent         interests;
    HAPPlatformTCPStreamEventCallback cb;
    void                             *ctx;
};

struct HAPPlatformTCPStreamManager {
    struct tcp_pcb                      *listener; /* open since the first start */
    uint16_t                             port;
    HAPPlatformTCPStreamListenerCallback accept_cb; /* NULL: closed by the ADK */
    void                                *accept_ctx;
    struct tcp_pcb *pending[HK_TCP_STREAMS]; /* accepted by lwIP, not yet by the ADK */
    unsigned        n_pending;
    struct stream   streams[HK_TCP_STREAMS];
    bool            closed; /* a stream closed since the last pass began */
};

static HAPPlatformTCPStreamManager manager;

HAPPlatformTCPStreamManagerRef hk_tcp_manager(uint16_t port) {
    manager.port = port;
    return &manager;
}

static struct stream *stream_of(HAPPlatformTCPStreamRef ref) {
    HAPPrecondition(ref >= 1 && ref <= HK_TCP_STREAMS);
    struct stream *s = &manager.streams[ref - 1];
    HAPPrecondition(s->used);
    return s;
}

static unsigned rx_count(const struct pbuf *p) {
    return p ? pbuf_clen(p) : 0u;
}

/* --- lwIP callbacks ------------------------------------------------------------ */
static err_t on_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err) {
    struct stream *s = arg;
    (void)pcb;
    if (p == NULL) {
        s->peer_closed = true;
        return ERR_OK;
    }
    if (err != ERR_OK || s->failed) {
        pbuf_free(p);
        return ERR_OK;
    }
    if (rx_count(s->rx) + pbuf_clen(p) > HK_TCP_RX_PBUFS) {
        return ERR_MEM; /* lwIP keeps it and offers it again */
    }
    if (s->rx) {
        pbuf_cat(s->rx, p);
    } else {
        s->rx     = p;
        s->rx_off = 0;
    }
    return ERR_OK;
}

static void on_err(void *arg, err_t err) {
    struct stream *s = arg;
    (void)err;
    s->pcb    = NULL; /* already freed by lwIP */
    s->failed = true;
}

static void pending_gone(const struct tcp_pcb *gone) {
    for (unsigned i = 0; i < manager.n_pending; i++) {
        if (manager.pending[i] == gone) {
            memmove(&manager.pending[i],
                    &manager.pending[i + 1],
                    (manager.n_pending - i - 1u) * sizeof manager.pending[0]);
            manager.n_pending--;
            return;
        }
    }
}

static void pending_err(void *arg, err_t err) {
    (void)err;
    pending_gone(arg);
}

/* Before the ADK accepts the connection: refuse, so lwIP holds the data
 * and offers it again once on_recv() is in place. One that closes while it
 * waits is let go: lwIP tells of the close only once, and the ADK would
 * hold its place for a client that has left. */
static err_t pending_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err) {
    (void)arg;
    (void)err;
    if (p != NULL) {
        return ERR_MEM;
    }
    pending_gone(pcb);
    tcp_err(pcb, NULL);
    tcp_recv(pcb, NULL);
    if (tcp_close(pcb) != ERR_OK) {
        tcp_abort(pcb);
        return ERR_ABRT;
    }
    return ERR_OK;
}

static err_t on_accept(void *arg, struct tcp_pcb *pcb, err_t err) {
    (void)arg;
    if (err != ERR_OK || pcb == NULL) {
        return ERR_VAL;
    }
    if (manager.accept_cb == NULL || manager.n_pending == HK_TCP_STREAMS) {
        tcp_abort(pcb);
        return ERR_ABRT;
    }
    tcp_arg(pcb, pcb);
    tcp_err(pcb, pending_err);
    tcp_recv(pcb, pending_recv);
    manager.pending[manager.n_pending++] = pcb;
    return ERR_OK;
}

/* --- Listener ------------------------------------------------------------------ */
HAPNetworkPort HAPPlatformTCPStreamManagerGetListenerPort(HAPPlatformTCPStreamManagerRef m) {
    HAPPrecondition(m == &manager);
    return m->port;
}

bool HAPPlatformTCPStreamManagerIsListenerOpen(HAPPlatformTCPStreamManagerRef m) {
    HAPPrecondition(m == &manager);
    return m->accept_cb != NULL;
}

void HAPPlatformTCPStreamManagerOpenListener(HAPPlatformTCPStreamManagerRef       m,
                                             HAPPlatformTCPStreamListenerCallback callback,
                                             void                                *context) {
    HAPPrecondition(m == &manager);
    HAPPrecondition(!m->accept_cb);
    HAPPrecondition(callback);
    m->accept_cb  = callback;
    m->accept_ctx = context;
    if (m->listener) {
        return;
    }
    struct tcp_pcb *pcb = tcp_new_ip_type(IPADDR_TYPE_V4);
    if (pcb == NULL) {
        HAPFatalError(); /* MEMP_NUM_TCP_PCB counts the listener (src/lwipopts.h) */
    }
    if (tcp_bind(pcb, IP_ANY_TYPE, m->port) != ERR_OK) {
        HAPFatalError();
    }
    /* The server's connection goes first: when every control block is taken,
     * lwIP ends one of lower priority for it. A connection takes the
     * listener's priority from its first SYN, so half-open ones, which
     * anyone on the network can leave behind, cannot keep the bridge from
     * reconnecting. It is the one idle for longest that ends, which may be a
     * controller's own; the controller then connects again. */
    tcp_setprio(pcb, LOCAL_TCP_PRIO); /* src/lwipopts.h */
    struct tcp_pcb *l = tcp_listen_with_backlog(pcb, HK_TCP_STREAMS);
    if (l == NULL) {
        HAPFatalError();
    }
    tcp_accept(l, on_accept);
    m->listener = l;
}

void HAPPlatformTCPStreamManagerCloseListener(HAPPlatformTCPStreamManagerRef m) {
    HAPPrecondition(m == &manager);
    HAPPrecondition(m->accept_cb);
    while (m->n_pending) {
        struct tcp_pcb *pcb = m->pending[--m->n_pending];
        tcp_err(pcb, NULL); /* tcp_abort() calls it, and it would edit this list */
        tcp_abort(pcb);
    }
    m->accept_cb = NULL;
}

HAPError HAPPlatformTCPStreamManagerAcceptTCPStream(HAPPlatformTCPStreamManagerRef m,
                                                    HAPPlatformTCPStreamRef       *tcpStream) {
    HAPPrecondition(m == &manager);
    HAPPrecondition(tcpStream);
    if (m->n_pending == 0) {
        return kHAPError_Unknown;
    }
    for (unsigned i = 0; i < HK_TCP_STREAMS; i++) {
        struct stream *s = &m->streams[i];
        if (s->used) {
            continue;
        }
        struct tcp_pcb *pcb = m->pending[0];
        memmove(&m->pending[0], &m->pending[1], (m->n_pending - 1u) * sizeof m->pending[0]);
        m->n_pending--;
        *s = (struct stream){.pcb = pcb, .used = true};
        tcp_arg(pcb, s);
        tcp_err(pcb, on_err);
        tcp_recv(pcb, on_recv);
        tcp_nagle_disable(pcb); /* HAP's responses are small and wanted at once */
        *tcpStream = (HAPPlatformTCPStreamRef)(i + 1u);
        return kHAPError_None;
    }
    return kHAPError_Unknown; /* every stream in use: the ADK closes idle ones first */
}

/* --- Streams --------------------------------------------------------------------- */
void HAPPlatformTCPStreamCloseOutput(HAPPlatformTCPStreamManagerRef m,
                                     HAPPlatformTCPStreamRef        ref) {
    HAPPrecondition(m == &manager);
    struct stream *s = stream_of(ref);
    if (s->pcb) {
        (void)tcp_shutdown(s->pcb, 0, 1);
    }
}

void HAPPlatformTCPStreamClose(HAPPlatformTCPStreamManagerRef m, HAPPlatformTCPStreamRef ref) {
    HAPPrecondition(m == &manager);
    struct stream *s = stream_of(ref);
    if (s->pcb) {
        tcp_arg(s->pcb, NULL);
        tcp_recv(s->pcb, NULL);
        tcp_err(s->pcb, NULL);
        if (tcp_close(s->pcb) != ERR_OK) {
            tcp_abort(s->pcb);
        }
    }
    if (s->rx) {
        pbuf_free(s->rx);
    }
    *s        = (struct stream){0};
    m->closed = true;
}

void HAPPlatformTCPStreamUpdateInterests(HAPPlatformTCPStreamManagerRef    m,
                                         HAPPlatformTCPStreamRef           ref,
                                         HAPPlatformTCPStreamEvent         interests,
                                         HAPPlatformTCPStreamEventCallback callback,
                                         void                             *context) {
    HAPPrecondition(m == &manager);
    struct stream *s = stream_of(ref);
    s->interests     = interests;
    s->cb            = callback;
    s->ctx           = context;
}

HAPError HAPPlatformTCPStreamRead(HAPPlatformTCPStreamManagerRef m,
                                  HAPPlatformTCPStreamRef        ref,
                                  void                          *bytes,
                                  size_t                         maxBytes,
                                  size_t                        *numBytes) {
    HAPPrecondition(m == &manager);
    HAPPrecondition(bytes && numBytes);
    struct stream *s = stream_of(ref);
    *numBytes        = 0;
    if (s->rx == NULL) {
        if (s->failed) {
            return kHAPError_Unknown;
        }
        return s->peer_closed ? kHAPError_None : kHAPError_Busy;
    }
    uint8_t *out = bytes;
    size_t   n   = 0;
    while (s->rx && n < maxBytes) {
        struct pbuf *p    = s->rx;
        size_t       left = p->len - s->rx_off;
        size_t       k    = left < maxBytes - n ? left : maxBytes - n;
        memcpy(out + n, (const uint8_t *)p->payload + s->rx_off, k);
        n += k;
        s->rx_off = (uint16_t)(s->rx_off + k);
        if (s->rx_off == p->len) {
            s->rx = p->next;
            if (s->rx) {
                pbuf_ref(s->rx);
            }
            pbuf_free(p); /* frees p alone: its next keeps the reference taken above */
            s->rx_off = 0;
        }
    }
    if (s->pcb) {
        tcp_recved(s->pcb, (u16_t)n);
    }
    *numBytes = n;
    return kHAPError_None;
}

HAPError HAPPlatformTCPStreamWrite(HAPPlatformTCPStreamManagerRef m,
                                   HAPPlatformTCPStreamRef        ref,
                                   const void                    *bytes,
                                   size_t                         maxBytes,
                                   size_t                        *numBytes) {
    HAPPrecondition(m == &manager);
    HAPPrecondition(bytes && numBytes);
    struct stream *s = stream_of(ref);
    *numBytes        = 0;
    if (s->pcb == NULL) {
        return kHAPError_Unknown;
    }
    size_t room = tcp_sndbuf(s->pcb);
    size_t n    = maxBytes < room ? maxBytes : room;
    if (n > 0xFFFFu) {
        n = 0xFFFFu;
    }
    if (n == 0) {
        return kHAPError_Busy;
    }
    err_t e = tcp_write(s->pcb, bytes, (u16_t)n, TCP_WRITE_FLAG_COPY);
    if (e == ERR_MEM) {
        return kHAPError_Busy; /* lwIP's heap is full for now (MEM_SIZE) */
    }
    if (e != ERR_OK) {
        return kHAPError_Unknown;
    }
    (void)tcp_output(s->pcb);
    *numBytes = n;
    return kHAPError_None;
}

/* --- Net task ------------------------------------------------------------------- */
static bool stream_free(void) {
    for (unsigned i = 0; i < HK_TCP_STREAMS; i++) {
        if (!manager.streams[i].used) {
            return true;
        }
    }
    return false;
}

bool hk_tcp_poll(void) {
    bool more = false;
    /* The ADK frees a closed stream's session from a timer after this pass,
     * and turns away a connection it is handed before that. */
    const bool wait = manager.closed;
    manager.closed  = false;
    /* With every stream in use a connection waits until the ADK closes one.
     * That is no reason for another pass at once: the net task would not
     * sleep, and the housekeeping task below it could not kick the watchdog. */
    if (manager.n_pending && manager.accept_cb && stream_free()) {
        if (!wait) {
            manager.accept_cb(&manager, manager.accept_ctx);
        }
        more = true;
    }
    for (unsigned i = 0; i < HK_TCP_STREAMS; i++) {
        struct stream *s = &manager.streams[i];
        if (!s->used || s->cb == NULL) {
            continue;
        }
        HAPPlatformTCPStreamEvent ev = {
            .hasBytesAvailable =
                s->interests.hasBytesAvailable && (s->rx || s->peer_closed || s->failed),
            .hasSpaceAvailable =
                s->interests.hasSpaceAvailable && (s->failed || (s->pcb && tcp_sndbuf(s->pcb) > 0)),
        };
        if (ev.hasBytesAvailable || ev.hasSpaceAvailable) {
            s->cb(&manager, (HAPPlatformTCPStreamRef)(i + 1u), ev, s->ctx);
            more |= ev.hasBytesAvailable && s->used && s->rx != NULL;
        }
    }
    return more;
}
