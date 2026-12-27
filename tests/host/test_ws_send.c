/* Host test for sending with src/server/ws.c: a message in two parts, as the bridge
 * framework's relay sends it, gives the same bytes as the whole message. The
 * module is included, over a fake TLS that takes nothing. */
#include "../../src/server/ws.c"

#include "test.h"

TickType_t xTaskGetTickCount(void) {
    return 0;
}
void log_printf(const char *fmt, ...) {
    (void)fmt;
}
void rng_bytes(void *to, size_t n) {
    uint8_t *out = to;
    for (size_t i = 0; i < n; i++) {
        out[i] = (uint8_t)(0xA1u + 0x35u * i);
    }
}
/* mbedTLS's allocator (src/mbed_heap.c): not needed here. */
void *tls_calloc(size_t n, size_t size);
void  tls_free(void *p);
void *tls_calloc(size_t n, size_t size) {
    (void)n;
    (void)size;
    return NULL;
}
void tls_free(void *p) {
    (void)p;
}
bool tls_open(const ip_addr_t *ip, uint16_t port, const char *host) {
    (void)ip;
    (void)port;
    (void)host;
    return true;
}
enum tls_state tls_poll(bool *busy) {
    *busy = false;
    return TLS_OPEN;
}
int tls_read(uint8_t *buf, size_t len) {
    (void)buf;
    (void)len;
    return 0;
}
int tls_write(const uint8_t *buf, size_t len) {
    (void)buf;
    (void)len;
    return 0;
}
void tls_close(void) {
}
const char *tls_error(int *code) {
    *code = 0;
    return "";
}

int main(void) {
    static uint8_t msg[WS_TX_MAX + 1u], whole[WS_TX_MAX];
    for (size_t i = 0; i < sizeof msg; i++) {
        msg[i] = (uint8_t)(i * 31u + 7u);
    }
    CHECK(!ws_send_parts(msg, 28, msg + 28, 10)); /* not open */
    CHECK_EQ(tx_len, 0);
    state = WS_OPEN;
    for (size_t n = 28; n <= WS_TX_MAX; n++) {
        tx_len             = 0;
        const bool   ok    = ws_send(msg, n);
        const size_t wrote = tx_len;
        memcpy(whole, tx, wrote);
        CHECK_EQ(ok, n + 8u <= WS_TX_MAX);
        memset(tx, 0, sizeof tx);
        for (size_t at = 27; at <= 29u && at <= n; at++) {
            tx_len = 0;
            CHECK_EQ(ws_send_parts(msg, at, msg + at, n - at), ok);
            CHECK_EQ(tx_len, wrote);
            CHECK(memcmp(tx, whole, wrote) == 0);
        }
    }
    /* Behind another, and one too many: that one leaves no trace. */
    tx_len = 0;
    CHECK(ws_send_parts(msg, 28, msg + 28, 600) && ws_send_parts(msg, 28, msg + 28, 600));
    const size_t full = tx_len;
    CHECK(!ws_send_parts(msg, 28, msg + 28, 600));
    CHECK_EQ(tx_len, full);
    return TEST_REPORT("test_ws_send");
}
