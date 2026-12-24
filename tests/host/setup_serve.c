/* The set-up page in a browser on this computer, over the real framework and a made-up home. Not a
 * test. It listens on 127.0.0.1 alone, on the port in its argument, else 8080. A line each on stdin:
 *   (nothing)  the bridge's button, pressed briefly
 *   new        the same devices, none of them in a room yet
 *   none       nothing paired
 *   deaf       the devices stop reading what they are told; again, and they go on */
#define ZONE_RANDOM_MAIN zone_random_main
int zone_random_main(int argc, char **argv);
/* A device that is removed leaves the network, as on the bridge. */
#define board_device_remove board_device_remove_stub
#include "test_zone_random.c"
#undef board_device_remove

#include "setup_page.h"

#include <arpa/inet.h>
#include <poll.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static uint64_t leaving;
bool            board_device_remove(const uint8_t iid[8]) {
    for (uint8_t d = 1; d < DEVICES; d++) {
        if (devices[d].here && memcmp(slot_ids[d], iid + 3, DEVICE_SLOT_ID_LEN) == 0) {
            leaving |= (uint64_t)1 << d;
            return true;
        }
    }
    return false;
}

static void one_reports(uint8_t d) {
    char p[32];
    system_offset_set(d, 0);
    snprintf(p, sizeof p, "h/7/c/%u/config", d - 3u);
    if (d == FIRST_WALL) {
        number(d, 0x03, "h/7/hvac/codes", 0x015D, 71);
    }
}

static void home_make(bool rooms) {
    static const uint8_t DEVS[] = {1, 2, 3, 4, 6, 7};
    uint8_t              z;
    memset(devices, 0, sizeof devices);
    start();
    ports();
    for (unsigned i = 0; i < sizeof DEVS; i++) {
        devices[DEVS[i]].here = devices[DEVS[i]].known = true;
        ports();
        is_new(DEVS[i], serials[DEVS[i]]);
        one_reports(DEVS[i]);
    }
    if (rooms) {
        CHECK_EQ(zone_config_create("Lounge", 6, &z), ZONE_CONFIG_OK);
        CHECK_EQ(zone_config_device_set(1, z), ZONE_CONFIG_OK);
        CHECK_EQ(zone_config_create("Bedroom", 2, &z), ZONE_CONFIG_OK);
        CHECK_EQ(zone_config_create("Bath <b>&amp;</b>", 3, &z), ZONE_CONFIG_OK);
    }
}

static uint32_t ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
}

static void serve(int s) {
    struct setup_page_request r = {0};
    uint8_t                   b[512];
    char                      piece[SETUP_PAGE_PIECE_MAX];
    unsigned                  at = 0;
    ssize_t                   n;
    size_t                    k;
    const struct timeval      wait = {.tv_sec = 1};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
    while ((n = recv(s, b, sizeof b, 0)) > 0) {
        if (setup_page_input(&r, b, (size_t)n)) {
            while ((k = setup_page_next(&r, &at, piece)) != 0
                   && send(s, piece, k, MSG_NOSIGNAL) == (ssize_t)k) {
            }
            break;
        }
    }
    close(s);
}

int main(int argc, char **argv) {
    const struct sockaddr_in at  = {.sin_family = AF_INET,
                                    .sin_port   = htons((uint16_t)(argc > 1 ? atoi(argv[1]) : 8080)),
                                    .sin_addr   = {.s_addr = htonl(INADDR_LOOPBACK)}};
    const int                l   = socket(AF_INET, SOCK_STREAM, 0);
    const int                yes = 1;
    bool                     deaf = false;
    uint32_t                 last = ms(), read_ms = last;
    char                     line[32];
    state = 1;
    setsockopt(l, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
    if (bind(l, (const struct sockaddr *)&at, sizeof at) != 0 || listen(l, 8) != 0) {
        perror("setup_serve");
        return 1;
    }
    home_make(true);
    printf("http://127.0.0.1:%u/setup\n", ntohs(at.sin_port));
    fflush(stdout);
    for (;;) {
        struct pollfd p[] = {{.fd = l, .events = POLLIN}, {.fd = 0, .events = POLLIN}};
        (void)poll(p, 2, 100);
        setup_page_poll(ms());
        if (p[1].revents) {
            if (fgets(line, sizeof line, stdin) == NULL) {
                return t_failed != 0;
            }
            if (strcmp(line, "new\n") == 0 || strcmp(line, "none\n") == 0) {
                home_make(false);
                for (uint8_t d = 1; line[1] == 'o' && d < DEVICES; d++) {
                    leaving |= (uint64_t)devices[d].here << d;
                }
            } else if (strcmp(line, "deaf\n") == 0) {
                deaf = !deaf;
            } else {
                setup_page_press();
                setup_page_poll(ms());
            }
        }
        if (p[0].revents) {
            serve(accept(l, NULL, NULL));
        }
        for (uint8_t d = 1; d < DEVICES; d++) {
            if (leaving >> d & 1u) {
                devices[d].here = false;
                leaves(d, true);
            }
        }
        leaving = 0;
        if (ms() - last >= 1000u) {
            last = ms();
            passes(1);
        }
        if (!deaf && ms() - read_ms >= 3000u) {
            read_ms = ms();
            for (uint8_t d = 1; d < DEVICES; d++) {
                reads_all(d);
            }
        }
    }
}
