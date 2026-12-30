/* An update of the bridge from the config page (docs/coordinator.md "Updating the bridge"): the
 * page's requests as a browser sends them, into the real update logic (src/fwupd.c), with the flash
 * and bootloader models of test_fwupd.c, which is part of this program. */
#define main fwupd_model_main
int fwupd_model_main(int argc, char **argv);
#include "test_fwupd.c"
#undef main

#pragma GCC diagnostic ignored "-Wunused-parameter"
#include "page_stubs.h"

#include "board_interface.h"
#include "bridge_manage.h"

static uint32_t clock_ms;
static unsigned submits;

/* mbedTLS's allocator (src/mbed_heap.c on the bridge). */
void *tls_calloc(size_t n, size_t size);
void  tls_free(void *p);
void *tls_calloc(size_t n, size_t size) {
    return calloc(n, size);
}
void tls_free(void *p) {
    free(p);
}

/* --- The board, under the real bridge/core/manage.c -------------------------------- */
static struct {
    bool          full, hold; /* hold: the flash takes its time */
    enum fwupd_rc rc;
    char          why[96];
} task;

void board_random_get(uint8_t *out, size_t n) {
    static uint8_t x = 1;
    for (size_t i = 0; i < n; i++) {
        out[i] = (uint8_t)(x + 7u * i);
    }
    x++;
}
bool board_update_block(uint32_t num, bool more, const uint8_t *data, size_t len, bool signed_in) {
    CHECK(!task.full && signed_in);
    submits++;
    task.full = true;
    task.rc   = fwupd_block(num, more, data, len, signed_in, clock_ms);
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
    fwupd_abort();
}
size_t board_update_status_get(char *out, size_t cap) {
    return fwupd_status_text(out, cap);
}
void board_info_get(struct bridge_info *out) {
    memset(out, 0, sizeof *out);
}
void board_restart(void) {}
bool board_pairing_request(bool open, uint32_t secs) {
    return false;
}
bool board_pairing_withdraw(void) {
    return false;
}
bool board_pairing_result_take(enum bridge_pairing_result *rc, uint32_t *secs) {
    return false;
}
bool board_pairing_is_open(void) {
    return false;
}

/* --- A browser ----------------------------------------------------------------------- */
static struct config_page_request req;
static char                       said[2048];
static char                       key[33];

static void begin(const char *head, const uint8_t *body, size_t n) {
    memset(&req, 0, sizeof req);
    bool in = config_page_input(&req, (const uint8_t *)head, strlen(head));
    for (size_t off = 0; off < n; off += 100u) { /* as it comes, in pieces */
        in = config_page_input(&req, body + off, n - off < 100u ? n - off : 100u);
    }
    CHECK(in);
    config_page_poll(clock_ms);
}
/* Its code; the text is in said. */
static int finish_request(void) {
    unsigned at = 0;
    size_t   n = 0, k;
    char     piece[PAGE_OUT_MAX];
    while ((k = config_page_next(&req, &at, piece)) != 0) {
        CHECK(n + k < sizeof said);
        memcpy(said + n, piece, k);
        n += k;
    }
    said[n] = '\0';
    CHECK(!config_page_keeps(&req));
    return atoi(said + 9);
}
static int block_code(unsigned at, unsigned last, const uint8_t *p, size_t n, const char *with, const char *host) {
    char head[300];
    snprintf(head, sizeof head, "POST /api/update/%u/%u HTTP/1.1\r\nHost: %s\r\nX-Config-Key: %s\r\nContent-Length: %zu\r\n\r\n",
             at, last, host, with, n);
    begin(head, p, n);
    CHECK(!config_page_waits(&req)); /* the flash is not held here */
    return finish_request();
}
static int block_send(unsigned at, unsigned last, const uint8_t *p, size_t n) {
    return block_code(at, last, p, n, key, "10.0.0.1");
}
static void unlock(void) {
    begin("POST /api/unlock HTTP/1.1\r\nHost: 10.0.0.1\r\nX-Config-Key: none\r\n\r\n", NULL, 0);
    CHECK(!config_page_waits(&req));
    CHECK_EQ(finish_request(), 200);
    const char *k = strstr(said, "\"key\":\"");
    CHECK(k != NULL);
    memcpy(key, k ? k + 7 : "", 32);
    config_page_press();
    config_page_poll(clock_ms);
}
static void lock(void) {
    char head[200];
    snprintf(head, sizeof head, "POST /api/lock HTTP/1.1\r\nHost: 10.0.0.1\r\nX-Config-Key: %s\r\n\r\n", key);
    begin(head, NULL, 0);
    (void)finish_request();
}

/* The file that upload.py body writes: the header's block, then the image (test_upload_tool.sh). */
static uint8_t file[FWUPD_BLOCK + 448u * 1024u];
static size_t  file_make(const uint8_t *img, uint32_t size) {
    block0(img, size, file);
    memcpy(file + FWUPD_BLOCK, img, size);
    return FWUPD_BLOCK + size;
}
static unsigned last_of(size_t n) {
    return (unsigned)((n + FWUPD_BLOCK - 1u) / FWUPD_BLOCK) - 1u;
}
/* All blocks from one on; the last code. */
static int file_send(size_t n, unsigned from) {
    int code = 0;
    for (unsigned i = from; i <= last_of(n); i++) {
        const size_t off = (size_t)i * FWUPD_BLOCK;
        code             = block_send(i, last_of(n), file + off, n - off < FWUPD_BLOCK ? n - off : FWUPD_BLOCK);
        if (code != 204) {
            break;
        }
    }
    return code;
}

static void fresh(void) {
    reset_models();
    m.net_on = true;
    make_image(img_a, 8192, 1);
    install_int(img_a, 8192);
    clock_ms += 2u * BRIDGE_UPDATE_SILENT_MS;
    app_boot(clock_ms);
    submits = 0;
}

/* Kept after a minute with its network up, and nobody has to do anything. */
static void test_kept(void) {
    fresh();
    unlock();
    make_image(img_b, 9000, 2);
    CHECK_EQ(file_send(file_make(img_b, 9000), 0), 204);
    CHECK_EQ(state().state, FWIMG_BOOT_PENDING);
    lock();
    CHECK_EQ(boot(), BOOTCTL_JUMP);
    CHECK(int_is(img_b, 9000));
    app_boot(clock_ms);
    CHECK_EQ(ticks(&clock_ms, 30000, false), FWUPD_EV_NONE); /* no network yet */
    CHECK_EQ(state().state, FWIMG_BOOT_TESTING);
    CHECK_EQ(ticks(&clock_ms, 50000, true), FWUPD_EV_NONE);
    CHECK_EQ(ticks(&clock_ms, 20000, true), FWUPD_EV_CONFIRMED);
    CHECK_EQ(state().state, FWIMG_BOOT_CONFIRMED);
}

/* One that crashes, or never has its network, goes back out after 3 starts. */
static void test_back(void) {
    for (unsigned crash = 0; crash < 2u; crash++) {
        fresh();
        unlock();
        make_image(img_b, 9000, 3);
        CHECK_EQ(file_send(file_make(img_b, 9000), 0), 204);
        lock();
        for (unsigned starts = 0; starts < 3u; starts++) {
            CHECK_EQ(boot(), BOOTCTL_JUMP);
            CHECK(int_is(img_b, 9000));
            if (!crash) {
                app_boot(clock_ms);
                CHECK_EQ(ticks(&clock_ms, 700000, false), FWUPD_EV_RESTART);
            }
        }
        CHECK_EQ(boot(), BOOTCTL_JUMP);
        CHECK(int_is(img_a, 8192));
        CHECK_EQ(state().state, FWIMG_BOOT_ROLLED_BACK);
    }
}

/* Nobody but the unlocked page, by the bridge's address. Nothing is written for others. */
static void test_who(void) {
    fresh();
    make_image(img_b, 9000, 2);
    const size_t n = file_make(img_b, 9000);
    memset(key, '0', 32);
    CHECK_EQ(block_send(0, last_of(n), file, 1024), 403); /* locked */
    CHECK(strstr(said, "\"locked\"") != NULL);
    unlock();
    CHECK_EQ(block_code(0, last_of(n), file, 1024, "none", "10.0.0.1"), 403);
    CHECK_EQ(block_code(0, last_of(n), file, 1024, "00000000000000000000000000000000", "10.0.0.1"), 403);
    CHECK_EQ(block_code(0, last_of(n), file, 1024, key, "a.website"), 403);
    begin("POST /api/update/0/9 HTTP/1.1\r\nHost: 10.0.0.1\r\nContent-Length: 0\r\n\r\n", NULL, 0);
    CHECK(!config_page_waits(&req));
    CHECK_EQ(finish_request(), 403);
    CHECK_EQ(submits, 0);
    CHECK_EQ(m.app_programs + m.app_erases, 0);
    /* Locked in the middle: it goes no further. */
    CHECK_EQ(block_send(0, last_of(n), file, 1024), 204);
    lock();
    CHECK_EQ(block_send(1, last_of(n), file + 1024, 1024), 403);
    CHECK_EQ(submits, 1);
    CHECK_EQ(state().state, FWIMG_BOOT_NONE);
}

static void test_wrong(void) {
    char head[300];
    fresh();
    unlock();
    make_image(img_b, 9000, 2);
    size_t         n    = file_make(img_b, 9000);
    const unsigned last = last_of(n);
    /* No such block. */
    static const char *const PATHS[] = {"0", "0/", "/9", "5/4", "0/65536", "0/9x", "000000/9", "-1/9"};
    for (unsigned i = 0; i < sizeof PATHS / sizeof PATHS[0]; i++) {
        snprintf(head, sizeof head, "POST /api/update/%s HTTP/1.1\r\nHost: 10.0.0.1\r\nX-Config-Key: %s\r\n\r\n", PATHS[i], key);
        begin(head, NULL, 0);
        CHECK(!config_page_waits(&req));
        CHECK_EQ(finish_request(), 404);
    }
    /* Too long, of no length, or of two. */
    static const struct {
        const char *length;
        int         code;
    } LENGTHS[] = {{"Content-Length: 1025", 413}, {"Content-Length: 99999999999", 413}, {"X-Other: 1", 411},
                   {"Transfer-Encoding: chunked", 411}, {"Content-Length: 4\r\nContent-Length: 4", 413}};
    for (unsigned i = 0; i < sizeof LENGTHS / sizeof LENGTHS[0]; i++) {
        snprintf(head, sizeof head, "POST /api/update/0/9 HTTP/1.1\r\nHost: 10.0.0.1\r\nX-Config-Key: %s\r\n%s\r\n\r\n", key, LENGTHS[i].length);
        begin(head, NULL, 0);
        CHECK(!config_page_waits(&req));
        CHECK_EQ(finish_request(), LENGTHS[i].code);
    }
    CHECK_EQ(submits, 0);
    /* The image alone, with no header; one for another place; a block left out. */
    CHECK_EQ(block_send(0, last, img_b, 1024), 400);
    file[16] ^= 1u;
    CHECK_EQ(block_send(0, last, file, 1024), 400);
    file[16] ^= 1u;
    CHECK_EQ(block_send(0, last, file, 1024), 204);
    CHECK_EQ(block_send(2, last, file + 2048, 1024), 409);
    /* A byte changed on the way: stored, found, and not installed. */
    file[5000] ^= 1u;
    CHECK_EQ(file_send(n, 0), 409);
    CHECK(strstr(said, "does not match its SHA-256") != NULL);
    file[5000] ^= 1u;
    CHECK_EQ(state().state, FWIMG_BOOT_NONE);
    /* The one that runs. */
    n = file_make(img_a, 8192);
    CHECK_EQ(block_send(0, last_of(n), file, 1024), 409);
    CHECK(strstr(said, "the one running") != NULL);
    lock();
}

/* A browser that has gone, or sends a block again. */
static void test_again(void) {
    char head[300];
    fresh();
    unlock();
    make_image(img_b, 9000, 2);
    const size_t   n    = file_make(img_b, 9000);
    const unsigned last = last_of(n);
    CHECK_EQ(block_send(0, last, file, 1024), 204);
    snprintf(head, sizeof head, "POST /api/update/1/%u HTTP/1.1\r\nHost: 10.0.0.1\r\nX-Config-Key: %s\r\nContent-Length: 1024\r\n\r\n", last, key);
    task.hold = true;
    begin(head, file + 1024, 1024);
    for (unsigned i = 0; i < 5u; i++) {
        CHECK(config_page_waits(&req));
    }
    CHECK_EQ(submits, 2); /* handed over once */
    /* It has gone. The same block comes again, and waits for the flash before it is handed over. */
    begin(head, file + 1024, 1024);
    CHECK(config_page_waits(&req));
    CHECK_EQ(submits, 2);
    task.hold = false;
    CHECK(!config_page_waits(&req));
    CHECK_EQ(submits, 3);
    CHECK_EQ(finish_request(), 204);
    CHECK_EQ(file_send(n, 2), 204);
    CHECK_EQ(state().state, FWIMG_BOOT_PENDING);
    /* The last answer was lost. */
    CHECK_EQ(file_send(n, last), 204);
    /* The whole again from the start, after half of it. */
    lock();
    fresh();
    unlock();
    CHECK_EQ(block_send(0, last, file, 1024), 204);
    CHECK_EQ(block_send(1, last, file + 1024, 1024), 204);
    CHECK_EQ(file_send(n, 0), 204);
    CHECK_EQ(state().state, FWIMG_BOOT_PENDING);
    lock();
}

/* An upload that takes longer than the page may be left alone. */
static void test_stays_unlocked(void) {
    fresh();
    unlock();
    make_image(img_b, 9000, 2);
    const size_t   n    = file_make(img_b, 9000);
    const unsigned last = last_of(n);
    CHECK_EQ(block_send(0, last, file, 1024), 204);
    for (unsigned i = 1; i <= last; i++) {
        clock_ms += 100000u;
        const size_t off = (size_t)i * 1024u;
        CHECK_EQ(block_send(i, last, file + off, n - off < 1024u ? n - off : 1024u), 204);
    }
    CHECK_EQ(state().state, FWIMG_BOOT_PENDING);
    lock();
}

int main(void) {
    test_kept();
    test_back();
    test_who();
    test_wrong();
    test_again();
    test_stays_unlocked();
    return TEST_REPORT("test_page_update");
}
