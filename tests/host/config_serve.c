/* The config page in a browser on this computer, over the real framework and a made-up home. Not a
 * test. It listens on 127.0.0.1 alone, on the port in its argument, else 8080. A line each on stdin:
 *   (nothing)  the bridge's button, pressed briefly
 *   new        the same devices, none of them in a room yet
 *   none       nothing paired
 *   app        an app pairs with the code that shows
 *   deaf       the devices stop reading what they are told; again, and they go on */
#define ZONE_RANDOM_MAIN zone_random_main
int zone_random_main(int argc, char **argv);
/* A device that is removed leaves the network, as on the bridge. */
#define board_device_remove board_device_remove_stub
#include "test_zone_random.c"
#undef board_device_remove

#include "bridge_apps.h"
#include "config_page.h"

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

/* A made-up protocol: two apps to begin with, five at most, and a code that is made in a second. */
static uint32_t          ms(void);
static struct bridge_app apps[5] = {{1, "Home <b>one</b>"}, {2, ""}};
static unsigned          apps_n = 2, app_id = 2;
static uint32_t          window_at;
static uint32_t          apps_window(char code[BRIDGE_APP_CODE_MAX]) {
    const uint32_t s = (ms() - window_at) / 1000u;
    strcpy(code, s < 1u ? "" : "1234-567-8901");
    return window_at != 0 && s < 900u ? 900u - s : 0u;
}
static enum bridge_rc apps_open(void) {
    if (apps_n == 5u) {
        return BRIDGE_FULL;
    }
    window_at = ms();
    return BRIDGE_OK;
}
static void apps_close(void) {
    window_at = 0;
}
static bool apps_at(unsigned i, struct bridge_app *a) {
    if (i < apps_n) {
        *a = apps[i];
    }
    return i < apps_n;
}
static enum bridge_rc apps_remove(uint16_t id) {
    for (unsigned i = 0; i < apps_n; i++) {
        if (apps[i].id == id) {
            memmove(&apps[i], &apps[i + 1u], (--apps_n - i) * sizeof apps[0]);
            return BRIDGE_OK;
        }
    }
    return BRIDGE_NO_APP;
}
static const struct bridge_apps protocol = {"Matter", apps_window, apps_open, apps_close, apps_at, apps_remove};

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
    struct config_page_request r = {0};
    uint8_t                   b[512];
    char                      piece[PAGE_PIECE_MAX];
    unsigned                  at = 0;
    ssize_t                   n;
    size_t                    k;
    const struct timeval      wait = {.tv_sec = 1};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
    while ((n = recv(s, b, sizeof b, 0)) > 0) {
        if (config_page_input(&r, b, (size_t)n)) {
            while ((k = config_page_next(&r, &at, piece)) != 0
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
        perror("config_serve");
        return 1;
    }
    home_make(true);
    bridge_apps_set(&protocol);
    printf("http://127.0.0.1:%u/\n", ntohs(at.sin_port));
    fflush(stdout);
    for (;;) {
        struct pollfd p[] = {{.fd = l, .events = POLLIN}, {.fd = 0, .events = POLLIN}};
        (void)poll(p, 2, 100);
        config_page_poll(ms());
        if (p[1].revents) {
            if (fgets(line, sizeof line, stdin) == NULL) {
                return t_failed != 0;
            }
            if (strcmp(line, "new\n") == 0 || strcmp(line, "none\n") == 0) {
                home_make(false);
                for (uint8_t d = 1; line[1] == 'o' && d < DEVICES; d++) {
                    leaving |= (uint64_t)devices[d].here << d;
                }
            } else if (strcmp(line, "app\n") == 0 && window_at != 0 && apps_n < 5u) {
                apps[apps_n++] = (struct bridge_app){(uint16_t)++app_id, "New app"};
                window_at      = 0;
            } else if (strcmp(line, "deaf\n") == 0) {
                deaf = !deaf;
            } else {
                config_page_press();
                config_page_poll(ms());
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
