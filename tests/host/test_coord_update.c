/* The update with no server (src/update_direct/coord_update.h): signatures,
 * replays, limits, and whole updates on the flash and bootloader models of
 * test_fwupd.c, which is part of this program. The signature check is the
 * firmware's (coord_update_sig.c).
 *
 * --serve IMAGE PORT-FILE SPEED: a bridge on a local TCP port that starts
 * from IMAGE, for test_direct_tool.sh and the real tool. Its clock runs SPEED
 * times as fast. An image's public key is at KEY_AT in it, and one with
 * "CRASH" at CRASH_AT restarts before it does anything. */
#define main fwupd_model_main
int fwupd_model_main(int argc, char **argv);
#define send send_block /* not the sockets' */
#include "test_fwupd.c"
#undef send
#undef main

#include "board_interface.h"
#include "update_direct/coord_update.h"

#include "mbedtls/ecdh.h"
#include "mbedtls/ecdsa.h"
#include "mbedtls/sha256.h"

#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

/* mbedTLS's allocator (src/mbed_heap.c on the bridge). */
void *tls_calloc(size_t n, size_t size);
void  tls_free(void *p);
void *tls_calloc(size_t n, size_t size) {
    return calloc(n, size);
}
void tls_free(void *p) {
    free(p);
}

#define KEY_AT   0x400u
#define CRASH_AT 0x440u

/* --- Port ------------------------------------------------------------------------ */
static uint8_t  sent[1024];
static size_t   sent_n;
static bool     send_fails;
static int      sock = -1;
static uint32_t clock_ms;
static uint8_t  nonce_seed;
static unsigned submits, aborts;

static struct {
    bool          full, hold;
    enum fwupd_rc rc;
    char          why[96];
} task;

bool coord_update_port_send(const uint8_t *p, size_t n) {
    if (send_fails) {
        return false;
    }
    if (sock >= 0) {
        return send(sock, p, n, MSG_NOSIGNAL) == (ssize_t)n;
    }
    CHECK(sent_n + n <= sizeof sent);
    memcpy(sent + sent_n, p, n);
    sent_n += n;
    return true;
}
void coord_update_port_random(uint8_t *out, size_t n) {
    nonce_seed++;
    for (size_t i = 0; i < n; i++) {
        out[i] = (uint8_t)(nonce_seed * 31u + i);
    }
}
bool coord_update_port_verify(const uint8_t sig[COORD_UPDATE_SIG], const uint8_t *msg, size_t n) {
    return coord_update_verify(intf + APP_OFF + KEY_AT, sig, msg, n);
}
/* The board under the real bridge/core/manage.c. */
bool board_update_block(uint32_t num, bool more, const uint8_t *data, size_t len, bool signed_in) {
    CHECK(!task.full && signed_in);
    submits++;
    task.full = true;
    task.rc   = fwupd_block(num, more, data, len, true, clock_ms);
    snprintf(task.why, sizeof task.why, "%s", fwupd_why());
    return true;
}
bool board_update_is_busy(void) {
    return task.full;
}
bool board_update_result_take(enum bridge_update_result *rc, char *why, size_t cap) {
    if (!task.full || task.hold) {
        return false;
    }
    *rc = (enum bridge_update_result)task.rc; /* the same, as src/board/core.c checks */
    snprintf(why, cap, "%s", task.why);
    task.full = false;
    return true;
}
void board_update_cancel(void) {
    aborts++;
    fwupd_abort();
}
size_t board_update_status_get(char *out, size_t cap) {
    return fwupd_status_text(out, cap);
}
void board_info_get(struct bridge_info *out) {
    struct fwupd_info in;
    fwupd_info(&in);
    memset(out, 0, sizeof *out);
    memcpy(out->run_id, in.run_id, FWIMG_ID_LEN);
}
void board_restart(void) {}
bool board_pairing_request(bool open, uint32_t secs) {
    (void)open;
    (void)secs;
    return false;
}
bool board_pairing_withdraw(void) {
    return false;
}
bool board_pairing_result_take(enum bridge_pairing_result *rc, uint32_t *secs) {
    (void)rc;
    (void)secs;
    return false;
}
bool board_pairing_is_open(void) {
    return false;
}
void coord_update_port_note(const char *text) {
    if (sock >= 0) {
        printf("bridge: %s\n", text);
    }
}

/* --- A tool in C ------------------------------------------------------------------ */
static uint8_t           pk[COORD_UPDATE_KEY];
static mbedtls_ecp_group curve;
static mbedtls_mpi       sk;

/* For the signature's k and blinding; no secret here. */
static int rng(void *ctx, unsigned char *out, size_t n) {
    (void)ctx;
    for (size_t i = 0; i < n; i++) {
        out[i] = (unsigned char)rand();
    }
    return 0;
}

static void make_key(void) {
    mbedtls_ecp_point q;
    uint8_t           b[1u + COORD_UPDATE_KEY];
    size_t            n = 0;
    mbedtls_ecp_group_init(&curve);
    mbedtls_ecp_point_init(&q);
    mbedtls_mpi_init(&sk);
    CHECK_EQ(mbedtls_ecp_group_load(&curve, MBEDTLS_ECP_DP_SECP256R1), 0);
    CHECK_EQ(mbedtls_ecdh_gen_public(&curve, &sk, &q, rng, NULL), 0);
    CHECK_EQ(mbedtls_ecp_point_write_binary(
                 &curve, &q, MBEDTLS_ECP_PF_UNCOMPRESSED, &n, b, sizeof b),
             0);
    CHECK_EQ(n, sizeof b);
    memcpy(pk, b + 1, sizeof pk);
    mbedtls_ecp_point_free(&q);
}

static void key_image(uint8_t *img, uint32_t size, uint32_t seed) {
    make_image(img, size, seed);
    memcpy(img + KEY_AT, pk, sizeof pk);
}

static void hdr_of(const uint8_t *img, uint32_t size, uint8_t raw[FWIMG_HDR_LEN]) {
    uint8_t b[FWUPD_BLOCK];
    block0(img, size, b);
    memcpy(raw, b, FWIMG_HDR_LEN);
}

/* A new connection; its random number into n. */
static void dial(uint8_t n[32]) {
    sent_n = 0;
    coord_update_open(clock_ms);
    CHECK(sent_n == 36 && memcmp(sent, "TBU1", 4) == 0);
    memcpy(n, sent + 4, 32);
    sent_n = 0;
}

static void sign(uint8_t req[132], uint8_t cmd, const uint8_t *n, const uint8_t *hdr) {
    uint8_t msg[104] = {'T', 'B', 'U', '1', cmd};
    memcpy(msg + 8, n, 32);
    memcpy(msg + 40, hdr, 64);
    memset(req, 0, 132);
    req[0] = cmd;
    memcpy(req + 4, hdr, 64);
    uint8_t     hash[32];
    mbedtls_mpi r, s;
    mbedtls_mpi_init(&r);
    mbedtls_mpi_init(&s);
    CHECK_EQ(mbedtls_sha256(msg, sizeof msg, hash, 0), 0);
    CHECK_EQ(mbedtls_ecdsa_sign(&curve, &r, &s, &sk, hash, sizeof hash, rng, NULL), 0);
    CHECK_EQ(mbedtls_mpi_write_binary(&r, req + 68, 32), 0);
    CHECK_EQ(mbedtls_mpi_write_binary(&s, req + 100, 32), 0);
    mbedtls_mpi_free(&r);
    mbedtls_mpi_free(&s);
}

/* The one answer sent since the last call; -1: none. */
static int answered(void) {
    if (sent_n == 0) {
        return -1;
    }
    CHECK_EQ(sent_n, 2u + sent[1]);
    sent_n = 0;
    return sent[0];
}

static int ask(uint8_t cmd, const uint8_t *hdr) {
    uint8_t n[32], req[132];
    dial(n);
    sign(req, cmd, n, hdr);
    CHECK_EQ(coord_update_input(req, sizeof req, clock_ms), sizeof req);
    (void)coord_update_poll(clock_ms);
    return answered();
}

static void fresh(uint32_t size) {
    reset_models();
    m.net_on = true;
    key_image(img_a, size, 1);
    install_int(img_a, size);
    app_boot(clock_ms);
    submits = aborts = 0;
}

static void test_signature(void) {
    uint8_t h[64], n[32], req[132], old[132];
    fresh(8192);
    key_image(img_b, 9000, 2);
    hdr_of(img_b, 9000, h);
    /* Any byte of the request changed: refused, closed, nothing written. */
    for (unsigned i = 0; i < 132u; i += (i < 8u || i > 124u) ? 1u : 7u) {
        dial(n);
        sign(req, 'U', n, h);
        req[i] ^= 0x10;
        CHECK_EQ(coord_update_input(req, sizeof req, clock_ms), sizeof req);
        CHECK_EQ(answered(), COORD_UPDATE_REFUSED);
        CHECK(coord_update_poll(clock_ms));
        CHECK_EQ(coord_update_input(req, sizeof req, clock_ms), 0); /* no second try */
        coord_update_closed();
    }
    /* A good request of an earlier connection. */
    dial(n);
    sign(old, 'U', n, h);
    coord_update_closed();
    dial(n);
    CHECK_EQ(coord_update_input(old, sizeof old, clock_ms), sizeof old);
    CHECK_EQ(answered(), COORD_UPDATE_REFUSED);
    coord_update_closed();
    CHECK_EQ(submits, 0);
    CHECK_EQ(m.app_programs + m.app_erases, 0);
    /* Signed, but no command, or no header. */
    CHECK_EQ(ask('X', h), COORD_UPDATE_REFUSED);
    coord_update_closed();
    memset(h, 0, sizeof h);
    CHECK_EQ(ask('U', h), COORD_UPDATE_REFUSED);
    coord_update_closed();
    CHECK_EQ(submits, 0);
    CHECK(!coord_update_signed_in());
}

/* RFC 6979 A.2.5 (P-256, SHA-256), and what must never pass. */
static void test_verify(void) {
    static const uint8_t key[64] = {
        0x60, 0xfe, 0xd4, 0xba, 0x25, 0x5a, 0x9d, 0x31, 0xc9, 0x61, 0xeb, 0x74, 0xc6,
        0x35, 0x6d, 0x68, 0xc0, 0x49, 0xb8, 0x92, 0x3b, 0x61, 0xfa, 0x6c, 0xe6, 0x69,
        0x62, 0x2e, 0x60, 0xf2, 0x9f, 0xb6, 0x79, 0x03, 0xfe, 0x10, 0x08, 0xb8, 0xbc,
        0x99, 0xa4, 0x1a, 0xe9, 0xe9, 0x56, 0x28, 0xbc, 0x64, 0xf2, 0xf1, 0xb2, 0x0c,
        0x2d, 0x7e, 0x9f, 0x51, 0x77, 0xa3, 0xc2, 0x94, 0xd4, 0x46, 0x22, 0x99};
    static const uint8_t good[64] = {
        0xef, 0xd4, 0x8b, 0x2a, 0xac, 0xb6, 0xa8, 0xfd, 0x11, 0x40, 0xdd, 0x9c, 0xd4,
        0x5e, 0x81, 0xd6, 0x9d, 0x2c, 0x87, 0x7b, 0x56, 0xaa, 0xf9, 0x91, 0xc3, 0x4d,
        0x0e, 0xa8, 0x4e, 0xaf, 0x37, 0x16, 0xf7, 0xcb, 0x1c, 0x94, 0x2d, 0x65, 0x7c,
        0x41, 0xd4, 0x36, 0xc7, 0xa1, 0xb6, 0xe2, 0x9f, 0x65, 0xf3, 0xe9, 0x00, 0xdb,
        0xb9, 0xaf, 0xf4, 0x06, 0x4d, 0xc4, 0xab, 0x2f, 0x84, 0x3a, 0xcd, 0xa8};
    static const uint8_t order[32] = {0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00,
                                      0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
                                      0xbc, 0xe6, 0xfa, 0xad, 0xa7, 0x17, 0x9e, 0x84,
                                      0xf3, 0xb9, 0xca, 0xc2, 0xfc, 0x63, 0x25, 0x51};
    static const uint8_t none[64];
    const uint8_t       *m = (const uint8_t *)"sample";
    uint8_t              k[64], s[64];
    CHECK(coord_update_key_ok(key));
    CHECK(coord_update_verify(key, good, m, 6));
    CHECK(!coord_update_verify(key, good, m, 5));
    /* r and s of 0 or the curve's order, alone and together. */
    CHECK(!coord_update_verify(key, none, m, 6));
    for (unsigned i = 0; i < 4u; i++) {
        memcpy(s, good, sizeof s);
        memcpy(s + 32u * (i & 1u), i & 2u ? order : none, 32);
        CHECK(!coord_update_verify(key, s, m, 6));
    }
    memcpy(s, order, 32);
    memcpy(s + 32, order, 32);
    CHECK(!coord_update_verify(key, s, m, 6));
    /* Not on the curve: no key, whatever the signature. */
    CHECK(!coord_update_key_ok(none));
    CHECK(!coord_update_verify(none, none, m, 6));
    CHECK(!coord_update_verify(none, good, m, 6));
    memcpy(k, key, sizeof k);
    k[63] ^= 1u;
    CHECK(!coord_update_key_ok(k));
    CHECK(!coord_update_verify(k, good, m, 6));
    memset(k, 0xff, sizeof k);
    CHECK(!coord_update_key_ok(k));
}

static void test_limits(void) {
    uint8_t h[64], n[32], req[132];
    fresh(8192);
    key_image(img_b, 9000, 2);
    hdr_of(img_b, 9000, h);
    /* No request, or a part of one, in 10 s. */
    dial(n);
    sign(req, 'U', n, h);
    CHECK_EQ(coord_update_input(req, 100, clock_ms), 100);
    clock_ms += COORD_UPDATE_REQUEST_MS - 1u;
    CHECK(!coord_update_poll(clock_ms));
    clock_ms++;
    CHECK(coord_update_poll(clock_ms));
    coord_update_closed();
    CHECK_EQ(aborts, 0);
    /* No block in 30 s, however long the update task took before. */
    task.hold = true;
    CHECK_EQ(ask('U', h), -1);
    CHECK_EQ(coord_update_input(img_b, 1024, clock_ms), 0);
    clock_ms += 100000u;
    CHECK(!coord_update_poll(clock_ms));
    task.hold = false;
    CHECK(!coord_update_poll(clock_ms));
    CHECK_EQ(answered(), COORD_UPDATE_OK);
    clock_ms += COORD_UPDATE_BLOCK_MS;
    CHECK(coord_update_poll(clock_ms));
    CHECK_EQ(aborts, 1);
    coord_update_closed();
    CHECK_EQ(aborts, 1);
    /* Closed while the update task has a block: the next connection waits
     * for that block's result, and does not take it for its own. */
    task.hold = true;
    CHECK_EQ(ask('U', h), -1);
    coord_update_closed();
    CHECK_EQ(aborts, 2);
    unsigned s = submits;
    CHECK_EQ(ask('U', h), -1);
    CHECK_EQ(submits, s);
    task.hold = false;
    CHECK(!coord_update_poll(clock_ms));
    CHECK_EQ(submits, s + 1u);
    CHECK_EQ(answered(), -1);
    CHECK(!coord_update_poll(clock_ms));
    CHECK_EQ(answered(), COORD_UPDATE_OK);
    coord_update_closed();
    CHECK_EQ(aborts, 3);
    /* Another sender has the turn: refused at once, and nothing of it lost. */
    uint32_t other = bridge_update_begin(clock_ms);
    CHECK(other != 0);
    s = submits;
    CHECK_EQ(ask('U', h), COORD_UPDATE_REFUSED);
    CHECK(coord_update_poll(clock_ms));
    coord_update_closed();
    CHECK(bridge_update_is_held(other));
    CHECK(submits == s && aborts == 3u);
    bridge_update_cancel(other);
    CHECK_EQ(ask('U', h), COORD_UPDATE_OK);
    /* It loses its turn while a block is out: closed, not waiting for ever. */
    CHECK_EQ(coord_update_input(img_b, 1024, clock_ms), 1024);
    CHECK(bridge_update_begin(clock_ms + BRIDGE_UPDATE_SILENT_MS) != 0);
    CHECK(coord_update_poll(clock_ms));
    coord_update_closed();
    clock_ms += 2u * BRIDGE_UPDATE_SILENT_MS;
    CHECK_EQ(ask('U', h), COORD_UPDATE_OK);
    /* The connection fails under an answer. */
    CHECK_EQ(coord_update_input(img_b, 1024, clock_ms), 1024);
    send_fails = true;
    CHECK(coord_update_poll(clock_ms));
    send_fails = false;
    coord_update_closed();
    CHECK_EQ(state().state, FWIMG_BOOT_NONE);
}

/* Blocks in pieces of `piece` bytes; the last answer. */
static int feed(const uint8_t *img, uint32_t size, uint32_t piece) {
    int last = -1;
    for (uint32_t off = 0; off < size;) {
        uint32_t k    = size - off < piece ? size - off : piece;
        size_t   used = coord_update_input(img + off, k, clock_ms);
        off += (uint32_t)used;
        bool end = coord_update_poll(clock_ms);
        int  a   = answered();
        last     = a >= 0 ? a : last;
        if (end) {
            break;
        }
    }
    return last;
}

static void test_update(void) {
    static const uint32_t piece[] = {1024, 1460, 7, 5000};
    uint8_t               h[64], ha[64];
    for (unsigned i = 0; i < 4u; i++) {
        const uint32_t size = 9000;
        fresh(8192);
        key_image(img_b, size, 2);
        hdr_of(img_b, size, h);
        hdr_of(img_a, 8192, ha);
        CHECK_EQ(ask('U', h), COORD_UPDATE_OK);
        /* One byte changed on the way: stored, found, never marked. */
        img_b[5000] ^= 1u;
        CHECK_EQ(feed(img_b, size, piece[i]), COORD_UPDATE_REFUSED);
        coord_update_closed();
        CHECK_EQ(state().state, FWIMG_BOOT_NONE);
        img_b[5000] ^= 1u;
        CHECK_EQ(ask('U', h), COORD_UPDATE_OK);
        CHECK_EQ(feed(img_b, size, piece[i]), COORD_UPDATE_DONE);
        CHECK(coord_update_poll(clock_ms));
        coord_update_closed();
        CHECK_EQ(state().state, FWIMG_BOOT_PENDING);
        CHECK_EQ(boot(), BOOTCTL_JUMP);
        CHECK(int_is(img_b, size));
        app_boot(clock_ms);
        /* The status alone, or a sign-in for the old image: not yet. */
        if (!coord_update_signed_in()) {
            uint8_t none[64] = {0};
            CHECK_EQ(ask('S', none), COORD_UPDATE_OK);
            coord_update_closed();
            CHECK_EQ(ask('S', ha), COORD_UPDATE_OK);
            coord_update_closed();
            CHECK(!coord_update_signed_in());
        }
        CHECK_EQ(ask('S', h), COORD_UPDATE_OK);
        CHECK(coord_update_poll(clock_ms));
        coord_update_closed();
        CHECK(coord_update_signed_in());
        CHECK_EQ(ticks(&clock_ms, 70000, coord_update_signed_in()), FWUPD_EV_CONFIRMED);
        CHECK_EQ(state().state, FWIMG_BOOT_CONFIRMED);
    }
}

/* --- A bridge for the real tool ------------------------------------------------- */
/* In a child for each start, as a restart clears the RAM; the flash models
 * are shared through files. */
static void flash_file(const char *path, bool save) {
    FILE *f = fopen(path, save ? "wb" : "rb");
    if (f == NULL) {
        exit(2);
    }
    size_t n = save ? fwrite(ext, 1, sizeof ext, f) + fwrite(intf, 1, sizeof intf, f)
                    : fread(ext, 1, sizeof ext, f) + fread(intf, 1, sizeof intf, f);
    if (n != sizeof ext + sizeof intf || fclose(f) != 0) {
        exit(2);
    }
}

static uint32_t real_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
}

static int serve(const char *image, const char *port_file, uint32_t speed) {
    char               flash[512];
    struct sockaddr_in a  = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t          al = sizeof a;
    snprintf(flash, sizeof flash, "%s.flash", port_file);
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (access(flash, F_OK) != 0) {
        reset_models();
        size_t n = read_file(image, img_a, sizeof img_a);
        install_int(img_a, (uint32_t)n);
    } else {
        flash_file(flash, false);
        FILE    *f = fopen(port_file, "r");
        unsigned p = 0;
        if (f == NULL || fscanf(f, "%u", &p) != 1) {
            return 2;
        }
        fclose(f);
        a.sin_port = htons((uint16_t)p);
    }
    m.net_on = true;
    CHECK_EQ(boot(), BOOTCTL_JUMP);
    flash_file(flash, true);
    bool crash = memcmp(intf + APP_OFF + CRASH_AT, "CRASH", 5) == 0;
    printf("bridge: started, boot state %s%s\n",
           fwupd_state_name(state().state),
           crash ? ", crashes" : "");
    if (crash) {
        usleep(100000);
        return 10;
    }
    clock_ms   = real_ms() * speed;
    nonce_seed = (uint8_t)getpid();
    app_boot(clock_ms);
    int l = socket(AF_INET, SOCK_STREAM, 0), one = 1;
    setsockopt(l, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (bind(l, (struct sockaddr *)&a, sizeof a) != 0 || listen(l, 1) != 0
        || getsockname(l, (struct sockaddr *)&a, &al) != 0) {
        return 2;
    }
    char tmp[520];
    snprintf(tmp, sizeof tmp, "%s.new", port_file);
    FILE *f = fopen(tmp, "w");
    if (f == NULL) {
        return 2;
    }
    fprintf(f, "%u\n", (unsigned)ntohs(a.sin_port));
    fclose(f);
    rename(tmp, port_file);
    uint8_t rx[4096];
    size_t  rx_n = 0;
    for (;;) {
        struct pollfd p = {.fd = sock >= 0 ? sock : l, .events = POLLIN};
        (void)poll(&p, 1, 2);
        /* The connection's own limits at the real pace. */
        uint32_t t    = real_ms();
        bool     gone = false;
        if (sock < 0 && p.revents) {
            sock = accept(l, NULL, NULL);
            coord_update_open(t);
        } else if (p.revents && rx_n < sizeof rx) {
            ssize_t n = recv(sock, rx + rx_n, sizeof rx - rx_n, 0);
            gone      = n <= 0;
            rx_n += n > 0 ? (size_t)n : 0u;
        }
        bool end = coord_update_poll(t);
        if (sock >= 0) {
            size_t used = coord_update_input(rx, rx_n, t);
            memmove(rx, rx + used, rx_n - used);
            rx_n -= used;
            if (end || coord_update_poll(t) || gone) {
                coord_update_closed();
                close(sock);
                sock = -1;
                rx_n = 0;
            }
        }
        /* The update task's clock moves in its ticks of 1 s alone. */
        while (t * speed - clock_ms >= 1000u) {
            clock_ms += 1000u;
            enum fwupd_event e = fwupd_tick(clock_ms, coord_update_signed_in());
            if (e != FWUPD_EV_NONE) {
                printf("bridge: %s\n", fwupd_why());
            }
            if (e == FWUPD_EV_RESTART) {
                flash_file(flash, true);
                return 10;
            }
        }
    }
}

int main(int argc, char **argv) {
    if (argc == 5 && strcmp(argv[1], "--serve") == 0) {
        return serve(argv[2], argv[3], (uint32_t)strtoul(argv[4], NULL, 0));
    }
    if (argc > 1) {
        return fwupd_model_main(argc, argv);
    }
    make_key();
    test_verify();
    test_signature();
    test_limits();
    test_update();
    mbedtls_mpi_free(&sk);
    mbedtls_ecp_group_free(&curve);
    return TEST_REPORT("test_coord_update");
}
