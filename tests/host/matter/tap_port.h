/* For the programs that run the Matter stack (node.c) on a tap interface: what
 * they give it. It needs a clock, tap_now(). */
#include "node.h"

#include <fcntl.h>
#include <linux/if_tun.h>
#include <net/if.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static uint32_t tap_now(void);
static int      tap = -1;

void node_out(const uint8_t *frame, size_t n) {
    if (write(tap, frame, n) < 0) {
        perror("tap");
    }
}

void node_log(const char *what, unsigned long value) {
    printf("%u node: %s %lu\n", tap_now(), what, value);
    fflush(stdout);
}

void *node_malloc(size_t n);
void  node_free(void *p);
void *node_malloc(size_t n) {
    return malloc(n);
}
void node_free(void *p) {
    free(p);
}
int log_printf(const char *f, ...);
int log_printf(const char *f, ...) {
    return printf("lwip: %s\n", f);
}
void fw_panic(const char *what, const char *file, int line) {
    printf("panic: %s, %s:%d\n", what, file, line);
    abort();
}

static void tap_open(const char *name) {
    struct ifreq r = {.ifr_flags = IFF_TAP | IFF_NO_PI};
    strncpy(r.ifr_name, name, IFNAMSIZ - 1);
    tap = open("/dev/net/tun", O_RDWR | O_NONBLOCK);
    if (tap < 0 || ioctl(tap, TUNSETIFF, &r) < 0) {
        perror("tun");
        exit(1);
    }
}
