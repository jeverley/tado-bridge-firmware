/* The config page on port 80 (bridge/include/config_page.h). It is served by the bridge's task,
 * which alone may read the framework, so no call here waits. One client at a time, as on the IB01
 * (src/web/web_tcp.c); the next one waits in line. */
#include "config_page.h"
#include "network.h"

#include "esp_log.h"
#include "lwip/sockets.h"

#include <errno.h>
#include <string.h>

#define TAG         "web"
#define PORT        80u
#define PAGE_MS     20000u  /* for the request, and for the client to take some more */
#define PAGE_MAX_MS 300000u /* for all of it: the listener's log can be 4 MB */
#define PAGE_CHUNK  1024u
#define CHUNKS      16u    /* in one pass */
#define AGAIN_MS    10000u /* until the port is tried again */
_Static_assert(PAGE_CHUNK >= PAGE_OUT_MAX, "a piece always fits");

static int listener = -1;

static struct {
    int                        s; /* -1: no client */
    struct config_page_request req;
    unsigned                   at; /* the next piece */
    uint32_t                   since_ms, moved_ms;
    size_t                     n, sent; /* of b */
    char                       b[PAGE_CHUNK];
    bool                       heard, asked, end;
    bool                       kept; /* open since an earlier request */
} page = {.s = -1};

static bool would_wait(void) {
    return errno == EAGAIN || errno == EWOULDBLOCK;
}

static void open_port(uint32_t now_ms) {
    static bool              tried;
    static uint32_t          last_ms;
    const struct sockaddr_in at = {
        .sin_family = AF_INET,
        .sin_port   = htons(PORT),
        .sin_addr   = {.s_addr = htonl(INADDR_ANY)},
    };
    if (tried && now_ms - last_ms < AGAIN_MS) {
        return;
    }
    tried       = true;
    last_ms     = now_ms;
    const int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s >= 0 && bind(s, (const struct sockaddr *)&at, sizeof at) == 0 && listen(s, 1) == 0
        && fcntl(s, F_SETFL, O_NONBLOCK) == 0) {
        listener = s;
        return;
    }
    ESP_LOGW(TAG, "port %u not opened: no config page yet", PORT);
    if (s >= 0) {
        close(s);
    }
}

static void begin(int s, uint32_t now_ms, bool kept) {
    memset(&page, 0, sizeof page);
    page.s        = s;
    page.since_ms = page.moved_ms = now_ms;
    page.kept                     = kept;
}

static void finish(void) {
    close(page.s);
    page.s = -1;
}

/* What the client sends: its request, and then nothing that matters. False if
 * it is gone. */
static bool receive(void) {
    uint8_t b[512];
    /* A block of an update takes three of these: all in one pass. */
    for (unsigned i = 0; i < 4u; i++) {
        const ssize_t n = recv(page.s, b, sizeof b, MSG_DONTWAIT);
        if (n < 0) {
            return would_wait();
        }
        if (n == 0) {
            return page.asked; /* it may close its side once it asked */
        }
        page.heard = true;
        page.asked = config_page_input(&page.req, b, (size_t)n);
        if (page.asked) {
            break;
        }
    }
    return true;
}

static void fill(void) {
    page.n = page.sent = 0;
    while (!page.end && sizeof page.b - page.n >= PAGE_OUT_MAX) {
        const size_t k = config_page_next(&page.req, &page.at, page.b + page.n);
        page.n += k;
        page.end = k == 0;
    }
}

/* False if it failed or all is sent. *moved: the client took some. */
static bool send_some(bool *moved) {
    if (page.sent == page.n) {
        if (page.end) {
            return false;
        }
        fill();
    }
    if (page.sent == page.n) {
        return true; /* the end came with nothing left to send */
    }
    const ssize_t k = send(page.s, page.b + page.sent, page.n - page.sent, MSG_DONTWAIT);
    if (k < 0) {
        return would_wait();
    }
    page.sent += (size_t)k;
    *moved = true;
    return true;
}

/* Another client is at the door. One that asks again and again must not keep it out. */
static bool other_waits(void) {
    fd_set         set;
    struct timeval none = {0};
    FD_ZERO(&set);
    FD_SET(listener, &set);
    return select(listener + 1, &set, NULL, NULL, &none) > 0;
}

void web_socket_poll(uint32_t now_ms) {
    if (listener < 0) {
        open_port(now_ms);
        return;
    }
    if (page.s >= 0 && !receive()) {
        finish();
    }
    if (page.s < 0 || !page.heard) {
        /* One that said nothing yet gives way, as a browser may open one to spare. So does one that
         * is kept open and has nothing on its way. */
        const int s = accept(listener, NULL, NULL);
        if (s >= 0) {
            if (page.s >= 0) {
                finish();
            }
            const int on = 1; /* the header and what follows it go out at once */
            (void)setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
            begin(s, now_ms, false);
        }
    }
    if (page.s < 0) {
        return;
    }
    if (page.asked && config_page_waits(&page.req)) {
        page.moved_ms = now_ms;
        return;
    }
    const uint32_t wait_ms = page.kept && !page.heard ? PAGE_KEEP_MS : PAGE_MS;
    bool goes_on = now_ms - page.moved_ms < wait_ms && now_ms - page.since_ms < PAGE_MAX_MS;
    bool moved   = page.asked;
    for (unsigned i = 0; i < CHUNKS && goes_on && moved; i++) {
        moved   = false;
        goes_on = send_some(&moved);
        if (moved) {
            page.moved_ms = now_ms;
        }
    }
    if (!goes_on && page.end && page.sent == page.n && config_page_keeps(&page.req)
        && !other_waits()) {
        begin(page.s, now_ms, true);
    } else if (!goes_on) {
        finish();
    }
}
