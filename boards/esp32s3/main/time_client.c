/* The time from a time server (network.h), with the same requests and checks
 * as the IB01 (src/board/coord_sntp.h). It has a task of its own, as looking up a
 * name can take seconds. The bridge's task gives the answer to the framework. */
#include "bridge_network.h"
#include "coord_sntp.h"
#include "network.h"

#include "esp_log.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_sntp.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include "sdkconfig.h"

#include <stdatomic.h>
#include <string.h>

#define TAG        "time"
#define ANSWER_MS  5000u
#define REFUSED_MS 60000u
#define STACK      4096u

static TaskHandle_t  task;
static QueueHandle_t answers; /* the latest one, unix seconds */
static atomic_bool   refused; /* the framework did not take it */

/* The server that the router names (DHCP option 42), 0 if none. */
static esp_err_t router_server(void *out) {
    const ip_addr_t *a = esp_sntp_getserver(0);
    *(uint32_t *)out   = a != NULL && IP_IS_V4(a) ? ip_2_ip4(a)->addr : 0;
    return ESP_OK;
}

static uint32_t public_server(void) {
    const struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_DGRAM};
    struct addrinfo      *r     = NULL;
    uint32_t              a     = 0;
    if (getaddrinfo(CONFIG_BRIDGE_TIME_SERVER, NULL, &hints, &r) == 0 && r != NULL) {
        a = ((const struct sockaddr_in *)(const void *)r->ai_addr)->sin_addr.s_addr;
    }
    if (r != NULL) {
        freeaddrinfo(r);
    }
    return a;
}

/* Asks once and waits for the answer. Anything else that arrives is passed
 * over: the socket is connected, and an answer returns the request's nonce. */
static bool ask(uint32_t server, uint32_t *unix_s) {
    const struct sockaddr_in to = {
        .sin_family = AF_INET,
        .sin_port   = htons(CONFIG_BRIDGE_TIME_PORT),
        .sin_addr   = {.s_addr = server},
    };
    uint8_t   nonce[COORD_SNTP_NONCE], b[COORD_SNTP_LEN];
    const int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) {
        return false;
    }
    esp_fill_random(nonce, sizeof nonce);
    coord_sntp_request(b, nonce);
    bool             ok    = connect(s, (const struct sockaddr *)&to, sizeof to) == 0
                             && send(s, b, sizeof b, 0) == (ssize_t)sizeof b;
    bool             got   = false;
    const TickType_t start = xTaskGetTickCount();
    while (ok && !got) {
        const TickType_t gone = xTaskGetTickCount() - start;
        if (gone >= pdMS_TO_TICKS(ANSWER_MS)) {
            break;
        }
        const uint32_t       left = ANSWER_MS - pdTICKS_TO_MS(gone);
        const struct timeval tv   = {.tv_sec = left / 1000u, .tv_usec = left % 1000u * 1000u + 1u};
        (void)setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        const ssize_t n = recv(s, b, sizeof b, 0);
        ok              = n >= 0;
        got             = ok && coord_sntp_reply(b, (size_t)n, nonce, unix_s);
    }
    close(s);
    return got;
}

/* The router's server first, then in turn with the public one, so that
 * neither being silent leaves the bridge without the time. */
static void run(void *arg) {
    (void)arg;
    unsigned unanswered = 0;
    (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY); /* for a network */
    for (;;) {
        uint32_t server = 0, t;
        if (unanswered % 2u == 0) {
            (void)esp_netif_tcpip_exec(router_server, &server);
        }
        if (server == 0) {
            server = public_server();
        }
        if (server != 0 && ask(server, &t)) {
            unanswered = 0;
            (void)xQueueOverwrite(answers, &t);
        } else {
            unanswered++;
            ESP_LOGW(TAG, "no answer from a time server (%u in a row)", unanswered);
        }
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(coord_sntp_wait_ms(unanswered)));
        if (atomic_exchange(&refused, false)) {
            vTaskDelay(pdMS_TO_TICKS(REFUSED_MS));
        }
    }
}

void time_client_start(void) {
    esp_sntp_servermode_dhcp(true); /* only to keep what the router names */
    answers = xQueueCreate(1, sizeof(uint32_t));
    if (answers == NULL
        || xTaskCreatePinnedToCore(run, TAG, STACK, NULL, tskIDLE_PRIORITY + 1, &task, 0)
               != pdPASS) {
        task = NULL;
        ESP_LOGE(TAG, "no memory for the time client");
    }
}

void time_client_ask(void) {
    if (task != NULL) {
        (void)xTaskNotifyGive(task);
    }
}

void time_client_poll(uint32_t now_ms) {
    uint32_t t, was;
    if (task == NULL || xQueueReceive(answers, &t, 0) != pdTRUE) {
        return;
    }
    const bool had = bridge_clock_get(now_ms, &was);
    if (!bridge_clock_set(t, now_ms)) {
        ESP_LOGW(TAG, "the time server has no usable time, asking again");
        atomic_store(&refused, true);
        time_client_ask();
    } else if (!had) {
        ESP_LOGI(TAG, "the time is known (unix %lu)", (unsigned long)t);
    } else if ((int32_t)(was - t) > 2 || (int32_t)(was - t) < -2) {
        ESP_LOGI(TAG, "the clock was %ld s off", (long)(int32_t)(was - t));
    }
}
