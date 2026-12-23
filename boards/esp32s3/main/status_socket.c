/* The status page on port 80 (bridge/include/status_page.h). It is served by the
 * bridge's task, which alone may read the framework, so no call here waits.
 * One client at a time, as on the IB01 (src/status/status_tcp.c); the next one
 * waits in line. */
#include "network.h"
#include "status_page.h"

#include "esp_log.h"
#include "lwip/sockets.h"

#include <errno.h>
#include <string.h>

#define TAG        "status"
#define PORT       80u
#define PAGE_MS    20000u /* for the request and the whole answer */
#define PAGE_CHUNK 400u
#define AGAIN_MS   10000u /* until the port is tried again */
_Static_assert(PAGE_CHUNK >= 2u * STATUS_PAGE_LINE_MAX, "a header or a line always fits");

static int listener = -1;

static struct {
    int                        s; /* -1: no client */
    struct status_page_request req;
    unsigned                   at; /* the next line */
    uint32_t                   since_ms;
    size_t                     n, sent; /* of b */
    char                       b[PAGE_CHUNK];
    bool                       asked, header, end;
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
    ESP_LOGW(TAG, "port %u not opened: no status page yet", PORT);
    if (s >= 0) {
        close(s);
    }
}

static void finish(void) {
    close(page.s);
    page.s = -1;
}

/* What the client sends: its request, and then nothing that matters. False if
 * it is gone. */
static bool receive(void) {
    uint8_t       b[128];
    const ssize_t n = recv(page.s, b, sizeof b, MSG_DONTWAIT);
    if (n < 0) {
        return would_wait();
    }
    if (n == 0) {
        return page.asked; /* it may close its side once it asked */
    }
    page.asked = page.asked || status_page_input(&page.req, b, (size_t)n);
    return true;
}

static void fill(void) {
    page.n = page.sent = 0;
    if (!page.header) {
        const char *h = status_page_header(&page.req);
        page.n        = strlen(h);
        memcpy(page.b, h, page.n);
        page.header = true;
        page.end    = page.req.other;
    }
    while (!page.end && sizeof page.b - page.n >= STATUS_PAGE_LINE_MAX) {
        const size_t k = status_page_next(&page.at, page.b + page.n);
        page.n += k;
        page.end = k == 0;
    }
}

/* False if it failed or all is sent. */
static bool send_some(void) {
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
    return true;
}

void status_socket_poll(uint32_t now_ms) {
    if (listener < 0) {
        open_port(now_ms);
        return;
    }
    if (page.s < 0) {
        const int s = accept(listener, NULL, NULL);
        if (s < 0) {
            return;
        }
        memset(&page, 0, sizeof page);
        page.s        = s;
        page.since_ms = now_ms;
    }
    if (now_ms - page.since_ms >= PAGE_MS || !receive() || (page.asked && !send_some())) {
        finish();
    }
}
