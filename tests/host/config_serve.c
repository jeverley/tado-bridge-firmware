/* The config page in a browser on this computer, over the real framework and a made-up home. Not a
 * test. It listens on 127.0.0.1 alone, on the port in its argument, else 8080. A line each on stdin:
 *   (nothing)  the bridge's button, pressed briefly
 *   new        the same devices, none of them in a room yet
 *   none       nothing paired
 *   app        an app pairs with the code that shows
 *   hand       someone changes the first room at its device
 *   tank       someone switches the hot water at its device
 *   boiler     the boiler has a tank and takes 60 C at most
 *   deaf       the devices stop reading what they are told; again, and they go on
 * Built by matter/build.sh its apps are the real ones: Matter runs on the tap interface in the second
 * argument, and "app" does nothing. */
#define ZONE_RANDOM_MAIN zone_random_main
int zone_random_main(int argc, char **argv);
/* A device that is removed leaves the network, as on the bridge. */
#define board_device_remove board_device_remove_stub
/* The bridge's commands and its schedules go to the devices. */
#define command_send           command_send_stub
#define command_schedule_write command_schedule_write_stub
#include "test_zone_random.c"
#undef board_device_remove
#undef command_send
#undef command_schedule_write

#include "bridge_apps.h"
#include "config_page.h"
#include "coordinator/schedule.h"
#include "coordinator/utc_clock.h"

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

static uint32_t ms(void);
#if MATTER
#include "matter/matter_serve.h"
#else
/* A made-up protocol: two apps to begin with, five at most, and a code that is made in a second. */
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
#endif

/* The device answers at once that it has it. */
static bool confirmed(bool ok) {
    struct coap_msg p;
    uint8_t         a[16];
    if (ok && coap_parse(sent.b, sent.len, &p)) {
        const uint8_t ack[4] = {0x60, 0x44, (uint8_t)(p.mid >> 8), (uint8_t)p.mid};
        addr(a, sent.iid[7]);
        (void)exchange_reply_receive(a, ack, sizeof ack, ms() / 1000u);
    }
    return ok;
}
bool command_schedule_write(uint8_t zone, bool on, int16_t c100, bool resume) {
    return confirmed(exchange_program_set(zone, on, c100, resume, ms() / 1000u));
}
bool command_send(uint8_t zone, enum bridge_command what, int32_t value) {
    return what == BRIDGE_COMMAND_RESUME ? schedule_resume(zone, ms()) == SCHEDULE_OK
                                         : confirmed(exchange_command_send(zone, what, value, ms() / 1000u));
}

/* Each room and the hot water tell their state once, and the schedules run by this computer's clock. */
static void schedules_run(void) {
    struct exchange_program p;
    uint8_t                 dev;
    for (unsigned i = 0; i < BRIDGE_ZONES_MAX; i++) {
        const struct bridge_zone *z = bridge_zone_slot_get(i);
        if (z->used && z->measuring != BRIDGE_DEVICE_NONE && !exchange_program_get(z->zone, &p)) {
            cloud_room_write(z->measuring, z->zone, 0);
        }
    }
    if (bridge_hot_water_device_get(&dev) == BRIDGE_OK && dev != BRIDGE_DEVICE_NONE && !exchange_program_get(0, &p)) {
        struct msg m = {0};
        tlv(&m, 0x6160, 1, 1);
        tlv(&m, 0x6180, 0, 1);
        tlv(&m, 0x6020, 2, 1);
        tlv(&m, 0x61E0, 0, 1);
        tlv(&m, 0x6240, 0, 1);
        tlv(&m, 0x62E0, 0, 1);
        request(&m, 0x03, "z/s", "id=0", (const uint8_t *)"\x05", 1);
        down(dev, &m);
    }
    uint32_t utc = (uint32_t)time(NULL);
    (void)utc_clock_set(utc, ms());
    schedule_poll(ms(), &utc);
    (void)schedule_store_run();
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
    memset(schedule_flash, 0xFF, sizeof schedule_flash);
    schedule_store_boot(true);
    schedule_boot();
    home_make(true);
#if MATTER
    matter_start(argc > 2 ? argv[2] : "tap0");
#else
    bridge_apps_set(&protocol);
#endif
    printf("http://127.0.0.1:%u/\n", ntohs(at.sin_port));
    fflush(stdout);
    for (;;) {
        struct pollfd p[] = {{.fd = l, .events = POLLIN}, {.fd = 0, .events = POLLIN}, {.fd = -1, .events = POLLIN}};
#if MATTER
        p[2].fd = tap;
        (void)poll(p, 3, matter_wait());
        matter_step();
#else
        (void)poll(p, 2, 100);
#endif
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
#if !MATTER
            } else if (strcmp(line, "app\n") == 0 && window_at != 0 && apps_n < 5u) {
                apps[apps_n++] = (struct bridge_app){(uint16_t)++app_id, "New app"};
                window_at      = 0;
#endif
            } else if (strcmp(line, "hand\n") == 0) {
                const uint8_t z = bridge_zone_slot_get(0)->zone;
                (void)command_send(z, BRIDGE_COMMAND_TARGET, 2350);
                (void)zone_target_set(z, 2350); /* as bridge_command_send() */
            } else if (strcmp(line, "tank\n") == 0) {
                (void)bridge_command_send(0, BRIDGE_COMMAND_HOT_WATER, !bridge_hot_water_get()->on);
            } else if (strcmp(line, "boiler\n") == 0) {
                number(FIRST_WALL, 0x03, "h/7/hvac/config", 0x0471, 6000);
                number(FIRST_WALL, 0x03, "h/7/hvac/config", 0x046C, 1);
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
        schedules_run();
        if (ms() - last >= 1000u) {
            last = ms();
            passes(1);
            exchange_poll(ms() / 1000u, false);
        }
        if (!deaf && ms() - read_ms >= 3000u) {
            read_ms = ms();
            for (uint8_t d = 1; d < DEVICES; d++) {
                reads_all(d);
            }
        }
    }
}
