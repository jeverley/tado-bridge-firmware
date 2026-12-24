/* The status page and the set-up page on port 80 (bridge/include/setup_page.h). They are served by
 * the bridge's task, which alone may read the framework, so no call here waits. One client at a
 * time, as on the IB01 (src/status/status_tcp.c); the next one waits in line. */
#include "network.h"
#include "setup_page.h"

#include "esp_log.h"
#include "lwip/sockets.h"

#include <errno.h>
#include <string.h>

#define TAG        "status"
#define PORT       80u
#define PAGE_MS    20000u /* for the request and the whole answer */
#define PAGE_CHUNK 400u
#define AGAIN_MS   10000u /* until the port is tried again */
_Static_assert(PAGE_CHUNK >= SETUP_PAGE_PIECE_MAX, "a piece always fits");

static int listener = -1;

static struct {
    int                       s; /* -1: no client */
    struct setup_page_request req;
    unsigned                  at; /* the next piece */
    uint32_t                  since_ms;
    size_t                    n, sent; /* of b */
    char                      b[PAGE_CHUNK];
    bool                      heard, asked, end;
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
    page.heard = true;
    page.asked = page.asked || setup_page_input(&page.req, b, (size_t)n);
    return true;
}

static void fill(void) {
    page.n = page.sent = 0;
    while (!page.end && sizeof page.b - page.n >= SETUP_PAGE_PIECE_MAX) {
        const size_t k = setup_page_next(&page.req, &page.at, page.b + page.n);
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
    if (page.s >= 0 && !receive()) {
        finish();
    }
    if (page.s < 0 || !page.heard) {
        /* One that said nothing yet gives way, as a browser may open one to spare. */
        const int s = accept(listener, NULL, NULL);
        if (s >= 0) {
            if (page.s >= 0) {
                finish();
            }
            memset(&page, 0, sizeof page);
            page.s        = s;
            page.since_ms = now_ms;
        }
    }
    if (page.s < 0) {
        return;
    }
    if (now_ms - page.since_ms >= PAGE_MS || (page.asked && !send_some())) {
        finish();
    }
}
