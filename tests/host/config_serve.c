/* The config page in a browser on this computer, over the real framework and a made-up home. Not a
 * test. It listens on 127.0.0.1 alone, on the port in its argument, else 8080. A line each on stdin:
 *   (nothing)  the bridge's button, pressed briefly
 *   new        the same devices, none of them in a zone yet
 *   none       nothing paired
 *   ten        ten zones on one receiver, and a sensor and two thermostats in none
 *   tado       a home taken over from tado, with a receiver
 *   receiver   a wireless receiver pairs, two at most
 *   valve      a valve pairs, and thermostat: a wall thermostat
 *   mute       a valve pairs and says nothing yet; again, and it speaks
 *   silent     a valve of the server's home, not heard yet
 *   app        an app pairs with the code that shows
 *   hand       someone changes the first zone at its device
 *   tank       someone switches the hot water at its device
 *   boiler     the boiler has a tank and takes 60 C at most
 *   listen     it listens to another bridge in place of its own home; again, and it stops
 *   deaf       the devices stop reading what they are told; again, and they go on
 * Built by matter/build.sh its apps are the real ones: Matter runs on the tap interface in the second
 * argument, and "app" does nothing. */
#define ZONE_RANDOM_MAIN zone_random_main
int zone_random_main(int argc, char **argv);
/* A device that is removed leaves the network, as on the bridge. */
#define board_device_remove board_device_remove_stub
/* The bridge's commands and its schedules go to the devices (bridge/command.c). */
#define COMMAND_IS_REAL
#define command_schedule_write command_schedule_write_stub
#include "test_zone_random.c"
#undef board_device_remove
#undef command_schedule_write

#include "bridge_apps.h"
#include "bridge_listener.h"
#include "config_page.h"
#include "coordinator/manual.h"
#include "coordinator/schedule.h"
#include "coordinator/utc_clock.h"

#include <arpa/inet.h>
#include <poll.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static uint64_t leaving;
bool            board_device_remove(const uint8_t iid[8]) {
    for (uint8_t d = 1; d < BRIDGE_DEVICES_MAX; d++) {
        const bool here = d < DEVICES ? devices[d].here : !(port_gone >> d & 1u);
        if (here && memcmp(slot_ids[d], iid + 3, DEVICE_SLOT_ID_LEN) == 0) {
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

/* A made-up listener, on with the line "listen". It hears a message each second. */
static bool     listening;
static char     heard_log[1u << 20];
static uint64_t heard_n;
static uint32_t heard_lines, heard_ms;
static bool     listener_is_on(void) {
    return listening;
}
/* An update: only its length is checked. Then the bridge has just started again. */
static struct {
    uint32_t next;
    bool     out, more;
} update;
uint32_t bridge_update_begin(uint32_t ms) {
    return 1;
}
bool bridge_update_is_held(uint32_t ticket) {
    return ticket == 1u;
}
bool bridge_update_block(uint32_t ticket, uint32_t ms, uint32_t num, bool more, const uint8_t *data, size_t len, bool in) {
    update.next    = num;
    update.more    = more;
    update.out     = true;
    return true;
}
bool bridge_update_result_take(uint32_t ticket, enum bridge_update_result *rc, char *why, size_t cap) {
    if (!update.out) {
        return false;
    }
    update.out = false;
    *rc        = update.more ? BRIDGE_UPDATE_CONTINUE : BRIDGE_UPDATE_DONE;
    if (!update.more) {
        printf("An update of %u blocks.\n", update.next + 1u);
        info_up_s = 3;
    }
    return true;
}
static enum bridge_rc listener_set(bool on) {
    listening = on;
    return BRIDGE_OK;
}
static enum bridge_rc listener_forget(void) {
    return BRIDGE_OK;
}
static void listener_status(struct bridge_listener_status *s) {
    *s = (struct bridge_listener_status){.key = heard_lines > 3u ? BRIDGE_LISTENER_KEY_IN_USE : BRIDGE_LISTENER_KEY_NONE,
                                         .is_receiving = true, .has_heard = true, .heard_s = 3, .messages = heard_lines, .repeats = 7};
}
static void listener_range(bool all, uint64_t *from, uint64_t *to) {
    *from = all || heard_n < 8000u ? 0 : heard_n - 8000u;
    *to   = heard_n;
}
static size_t listener_read(uint64_t *at, char *text, size_t cap) {
    const size_t n = heard_n - *at < cap ? (size_t)(heard_n - *at) : cap;
    memcpy(text, heard_log + *at, n);
    *at += n;
    return n;
}
static void listener_poll(void) {
    if (listening && ms() - heard_ms > 1000u && heard_n < sizeof heard_log - 200u) {
        heard_ms = ms();
        heard_n += (uint64_t)sprintf(heard_log + heard_n, "2026-12-27 14:02:11.40  valve-3f21 > bridge  CON PUT d/VA0123456789/sen  mid=%04x tok=07  0162=0b3a 0135=0200\n", ++heard_lines);
    }
}
static const struct bridge_listener listener = {listener_is_on, listener_set, listener_forget, listener_status, listener_range, listener_read};

uint32_t bridge_ms_get(void) {
    return ms();
}
void bridge_log(const char *fmt, ...) {
    (void)fmt;
}

/* The device answers at once that it has what it was sent. */
static void confirm(void) {
    static unsigned seen;
    struct coap_msg p;
    uint8_t         a[16];
    if (sent.n != seen && coap_parse(sent.b, sent.len, &p) && p.code != 0x01u) {
        const uint8_t ack[4] = {0x60, 0x44, (uint8_t)(p.mid >> 8), (uint8_t)p.mid};
        addr(a, sent.iid[7]);
        (void)exchange_reply_receive(a, ack, sizeof ack, uptime_s);
    }
    seen = sent.n;
}

/* Each zone and the hot water tell their state once, and the schedules run by this computer's
 * clock. */
static void schedules_run(void) {
    struct exchange_program p;
    uint8_t                 dev;
    for (unsigned i = 0; i < BRIDGE_ZONES_MAX; i++) {
        const struct bridge_zone *z = bridge_zone_slot_get(i);
        if (z->used && z->measuring != BRIDGE_DEVICE_NONE && !exchange_program_get(z->zone, &p)) {
            cloud_zone_write(z->measuring, z->zone, 0);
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
    confirm();
    manual_poll(ms(), &utc);
    confirm();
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

static void home_make(bool zones) {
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
    if (zones) {
        CHECK_EQ(zone_config_create("Lounge", 6, &z), ZONE_CONFIG_OK);
        CHECK_EQ(zone_config_device_set(1, z), ZONE_CONFIG_OK);
        CHECK_EQ(zone_config_create("Bedroom", 2, &z), ZONE_CONFIG_OK);
        CHECK_EQ(zone_config_create("Bath <b>&amp;</b>", 3, &z), ZONE_CONFIG_OK);
    }
}

/* Beside the devices of devices[]: valves 10 to 17. */
static void home_ten(void) {
    static char serial[8][13];
    char        name[8];
    uint8_t     z;
    home_make(false);
    for (uint8_t i = 0; i < 8u; i++) {
        port_gone &= ~((uint64_t)1 << (i + 10u));
        snprintf(serial[i], sizeof serial[i], "VA12345679%02u", i);
        is_new(i + 10u, serial[i]);
        system_offset_set(i + 10u, 0);
    }
    for (uint8_t i = 0; i < 10u; i++) {
        snprintf(name, sizeof name, "Zone %c", 'A' + i);
        CHECK_EQ(zone_config_create(name, i < 2u ? i + 1u : i + 8u, &z), ZONE_CONFIG_OK);
    }
}

/* Slots 20 on are for devices that pair by a line on stdin. */
static void one_pairs(const char *kind, bool speaks, bool pairs) {
    static char    serial[40][13];
    static uint8_t next;
    static uint8_t mute;
    uint8_t        i = mute != 0 && speaks && kind[0] == 'V' ? mute : 20u + next++ % 40u;
    port_gone &= ~((uint64_t)1 << i);
    snprintf(serial[i - 20u], sizeof serial[0], "%s99887766%02u", kind, i);
    if (pairs && i != mute) {
        zone_config_device_paired(i);
    }
    if (speaks) {
        is_new(i, serial[i - 20u]);
        system_offset_set(i, 0);
    }
    mute = !speaks && pairs ? i : i == mute ? 0 : mute;
}

static void home_tado(void) {
    memset(devices, 0, sizeof devices);
    start_relay();
    for (uint8_t d = 1; d < 5u; d++) {
        devices[d].here = devices[d].known = true;
    }
    ports();
}

static uint32_t ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
}

static int kept = -1; /* open for the next request */
static void serve(int s) {
    struct config_page_request r = {0};
    uint8_t                   b[2048];
    char                      piece[PAGE_OUT_MAX];
    unsigned                  at = 0;
    ssize_t                   n;
    size_t                    k;
    const struct timeval      wait = {.tv_sec = 1};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
    while ((n = recv(s, b, sizeof b, 0)) > 0) {
        if (config_page_input(&r, b, (size_t)n)) {
            while (config_page_waits(&r)) {
            }
            while ((k = config_page_next(&r, &at, piece)) != 0
                   && send(s, piece, k, MSG_NOSIGNAL) == (ssize_t)k) {
            }
            if (config_page_keeps(&r)) {
                kept = s;
                return;
            }
            break;
        }
    }
    close(s);
}

int main(int argc, char **argv) {
    info_takes_updates = true;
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
    setvbuf(stdin, NULL, _IONBF, 0); /* poll() is to see each line */
    memset(schedule_flash, 0xFF, sizeof schedule_flash);
    schedule_store_boot(true);
    schedule_boot();
    manual_boot();
    home_make(true);
#if MATTER
    matter_start(argc > 2 ? argv[2] : "tap0");
#else
    bridge_apps_set(&protocol);
#endif
    bridge_listener_set(&listener);
    printf("http://127.0.0.1:%u/\n", ntohs(at.sin_port));
    fflush(stdout);
    for (;;) {
        uptime_s = ms() / 1000u;
        confirm();
        struct pollfd p[] = {{.fd = l, .events = POLLIN}, {.fd = 0, .events = POLLIN}, {.fd = -1, .events = POLLIN}, {.fd = kept, .events = POLLIN}};
#if MATTER
        p[2].fd = tap;
        (void)poll(p, 4, matter_wait());
        matter_step();
#else
        (void)poll(p, 4, 100);
#endif
        config_page_poll(ms());
        listener_poll();
        if (p[1].revents) {
            if (fgets(line, sizeof line, stdin) == NULL) {
                return t_failed != 0;
            }
            if (strcmp(line, "new\n") == 0 || strcmp(line, "none\n") == 0) {
                home_make(false);
                for (uint8_t d = 1; line[1] == 'o' && d < DEVICES; d++) {
                    leaving |= (uint64_t)devices[d].here << d;
                }
            } else if (strcmp(line, "ten\n") == 0) {
                home_ten();
            } else if (strcmp(line, "tado\n") == 0) {
                home_tado();
#if !MATTER
            } else if (strcmp(line, "app\n") == 0 && window_at != 0 && apps_n < 5u) {
                apps[apps_n++] = (struct bridge_app){(uint16_t)++app_id, "New app"};
                window_at      = 0;
#endif
            } else if (strcmp(line, "receiver\n") == 0) {
                const uint8_t d = devices[FIRST_CONTROLLER].here ? FIRST_CONTROLLER + 1u : FIRST_CONTROLLER;
                devices[d].here = devices[d].known = true;
                port_gone &= ~((uint64_t)1 << d);
                zone_config_device_paired(d);
                is_new(d, serials[d]);
                one_reports(d);
            } else if (strcmp(line, "valve\n") == 0 || strcmp(line, "thermostat\n") == 0) {
                one_pairs(line[0] == 'v' ? "VA" : "RU", true, true);
            } else if (strcmp(line, "mute\n") == 0) {
                static bool mute;
                mute = !mute;
                one_pairs("VA", !mute, true);
            } else if (strcmp(line, "silent\n") == 0) {
                one_pairs("VA", false, false);
            } else if (strcmp(line, "hand\n") == 0) {
                const uint8_t z = bridge_zone_slot_get(0)->zone;
                (void)bridge_command_send(z, BRIDGE_COMMAND_TARGET, 2350);
            } else if (strcmp(line, "tank\n") == 0) {
                (void)bridge_command_send(0, BRIDGE_COMMAND_HOT_WATER, !bridge_hot_water_get()->on);
            } else if (strcmp(line, "boiler\n") == 0) {
                number(FIRST_WALL, 0x03, "h/7/hvac/config", 0x0471, 6000);
                number(FIRST_WALL, 0x03, "h/7/hvac/config", 0x046C, 1);
            } else if (strcmp(line, "listen\n") == 0) {
                listening = !listening;
            } else if (strcmp(line, "deaf\n") == 0) {
                deaf = !deaf;
            } else {
                config_page_press();
                config_page_poll(ms());
            }
        }
        if (p[3].revents) {
            const int s = kept;
            kept        = -1;
            serve(s);
        }
        if (p[0].revents) {
            if (kept >= 0) {
                close(kept);
                kept = -1;
            }
            serve(accept(l, NULL, NULL));
        }
        for (uint8_t d = 1; d < BRIDGE_DEVICES_MAX; d++) {
            if (leaving >> d & 1u) {
                if (d < DEVICES) {
                    devices[d].here = false;
                }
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
