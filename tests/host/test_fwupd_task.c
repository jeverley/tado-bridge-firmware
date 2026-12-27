/* Host test for src/fwupd_task.c, the real file: the order in which the update
 * task sees blocks, cancels and results when the net task comes in between at
 * the worst moment. The net task has the higher priority, so it runs wherever
 * the update task is woken or waits; here that is the test's own code. */
#include "fwupd_task.h"

#include "image_desc.h"
#include "radio.h"
#include "server/session.h"
#include "test.h"

#include "FreeRTOS.h"
#include "task.h"

#include <setjmp.h>
#include <string.h>

static jmp_buf  out;
static unsigned stops; /* passes without work */
static uint32_t clock_ms;
static char     seen[128]; /* what reached the update logic, in order */
static void (*fn)(void *);
/* The net task's turn: when the update task waits, while it stores a block, and
 * when it has a result, and as it carries a cancel out. */
static void (*at_wait)(void), (*at_block)(void), (*at_result)(void), (*at_cancel)(void);

static void once(void (**f)(void)) {
    void (*g)(void) = *f;
    *f              = NULL;
    if (g) {
        g();
    }
}
static void note(const char *what) {
    strncat(seen, what, sizeof seen - strlen(seen) - 1u);
}

/* --- Kernel ------------------------------------------------------------------------- */
static struct shim_task {
    int unused;
} task_update, task_net;
TaskHandle_t xTaskCreateStatic(void (*f)(void *), const char *name, uint32_t words, void *arg,
                               unsigned prio, StackType_t *stack, StaticTask_t *tcb) {
    (void)name, (void)words, (void)arg, (void)prio, (void)stack, (void)tcb;
    fn = f;
    return &task_update;
}
TaskHandle_t xTaskGetCurrentTaskHandle(void) {
    return &task_net;
}
BaseType_t xTaskNotifyGive(TaskHandle_t t) {
    CHECK(t == &task_update);
    return pdTRUE;
}
BaseType_t xTaskNotify(TaskHandle_t t, uint32_t bits, eNotifyAction how) {
    (void)bits, (void)how;
    CHECK(t == &task_net);
    once(&at_result);
    return pdTRUE;
}
uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t ticks) {
    (void)clear, (void)ticks;
    if (at_wait) {
        once(&at_wait);
        return 1;
    }
    if (++stops > 2u) {
        longjmp(out, 1);
    }
    return 0;
}
void vTaskDelay(TickType_t t) {
    (void)t;
}
unsigned long uxTaskGetStackHighWaterMark(TaskHandle_t t) {
    (void)t;
    return 0;
}
TickType_t xTaskGetTickCount(void) {
    return clock_ms;
}
void scb_reset_system(void) {}

/* --- The rest of the firmware ------------------------------------------------------------ */
const struct fwimg_desc image_desc = {.fw_version = 7};
uint32_t                image_size(void) {
    return 1024;
}
bool session_ready(void) {
    return true;
}
bool radio_up(void) {
    return true;
}
bool radio_update_op(struct fwupd_op *op) {
    (void)op;
    return true;
}
void *heap_borrow(size_t n) {
    (void)n;
    return NULL;
}
void heap_give_back(void *p) {
    (void)p;
}
void log_printf(const char *fmt, ...) {
    (void)fmt;
}
void fwupd_init(const uint8_t *image, uint32_t size, uint32_t fw_version, uint32_t now_ms) {
    (void)image, (void)size, (void)fw_version, (void)now_ms;
}
enum fwupd_rc fwupd_block(
    uint32_t num, bool more, const uint8_t *data, size_t len, bool session_ok, uint32_t now_ms) {
    (void)more, (void)len, (void)session_ok, (void)now_ms;
    char b[8];
    snprintf(b, sizeof b, "%c%u ", data[0], (unsigned)num);
    note(b);
    once(&at_block);
    return FWUPD_CONTINUE;
}
void fwupd_abort(void) {
    note("cancel ");
    once(&at_cancel);
}
void fwupd_info(struct fwupd_info *in) {
    memset(in, 0, sizeof *in);
}
const char *fwupd_why(void) {
    return "stored";
}
enum fwupd_event fwupd_tick(uint32_t now_ms, bool ok) {
    (void)now_ms, (void)ok;
    return FWUPD_EV_NONE;
}
bool fwupd_slots_refresh(void) {
    return false;
}
const char *fwupd_state_name(uint8_t s) {
    (void)s;
    return "";
}
void fwupd_hex(char *o, const uint8_t *p, size_t n) {
    (void)p, (void)n;
    *o = 0;
}

/* --- Tests ---------------------------------------------------------------------------------- */
static void run(void) {
    seen[0] = 0;
    stops   = 0;
    if (!setjmp(out)) {
        fn(NULL);
    }
}
static enum fwupd_rc rc;
static char          why[40];
static void          a0(void) {
    CHECK(fwupd_task_submit(0, true, (const uint8_t *)"a", 1, true));
}
static void a5(void) {
    CHECK(fwupd_task_submit(5, true, (const uint8_t *)"a", 1, true));
}
static void collect(void) {
    CHECK(fwupd_task_result(&rc, why, sizeof why));
}
static void b0(void) {
    CHECK(!fwupd_task_submit(0, true, (const uint8_t *)"b", 1, true)); /* a's outcome first */
    collect();
    CHECK(fwupd_task_submit(0, true, (const uint8_t *)"b", 1, true));
}
static void a0_cancelled(void) {
    a0();
    fwupd_task_abort();
}

static void test_plain(void) {
    at_wait   = a0;
    at_result = NULL;
    run();
    CHECK(strcmp(seen, "a0 ") == 0);
    collect();
    CHECK(rc == FWUPD_CONTINUE && strcmp(why, "stored") == 0);
    CHECK(!fwupd_task_busy());
}

/* Cancelled before the update task got to it: it never starts a transfer. */
static void test_cancel_before(void) {
    at_wait = a0_cancelled;
    run();
    CHECK(strcmp(seen, "cancel ") == 0);
    collect();
    CHECK(rc == FWUPD_REFUSED);
    /* And the next sender's block 0 is not taken for it. */
    at_wait   = a0_cancelled;
    at_result = b0;
    run();
    CHECK(strcmp(seen, "cancel b0 ") == 0);
    collect();
    CHECK(rc == FWUPD_CONTINUE);
}

/* Cancelled while it is stored: the transfer ends after it, and before the
 * first block of the next sender, however soon that comes. */
static void test_cancel_during(void) {
    at_wait   = a5;
    at_block  = fwupd_task_abort;
    at_result = b0;
    run();
    CHECK(strcmp(seen, "a5 cancel b0 ") == 0);
    collect();
    CHECK(rc == FWUPD_CONTINUE);
}

/* While one cancel is carried out, a second sender comes and goes and a third
 * one sends: the second cancel is not taken for the third one's block. */
static void cancel_b0(void) {
    collect();
    fwupd_task_abort();
    CHECK(fwupd_task_submit(0, true, (const uint8_t *)"b", 1, true));
}
static void test_cancel_twice(void) {
    at_wait   = a5;
    at_block  = fwupd_task_abort;
    at_cancel = cancel_b0;
    run();
    CHECK(strcmp(seen, "a5 cancel cancel b0 ") == 0);
    collect();
    CHECK(rc == FWUPD_CONTINUE);
}

int main(void) {
    fwupd_task_create();
    test_plain();
    test_cancel_before();
    test_cancel_during();
    test_cancel_twice();
    return TEST_REPORT("test_fwupd_task");
}
