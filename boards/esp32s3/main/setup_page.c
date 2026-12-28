/* The page that takes the Wi-Fi details from a phone, while the board has a network of its own for
 * it (network_wifi.c). Nothing else is served then. In a task of ESP-IDF's web server. */
#include "network.h"
#include "settings.h"
#include "wifi_form.h"

#include "esp_http_server.h"
#include "esp_log.h"
#include "mbedtls/platform_util.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#define TAG "setup"

static atomic_bool saved;

static const char HEAD[] =
    "<!DOCTYPE html><html lang=\"en\"><meta charset=\"utf-8\">"
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
    "<title>Bridge Wi-Fi</title><link rel=\"icon\" href=\"data:,\">"
    "<style>:root{color-scheme:light dark}"
    "body{font:16px/1.5 system-ui,sans-serif;max-width:26rem;margin:auto;padding:1rem;"
    "background:light-dark(#fff,#2c2e2e);color:light-dark(#2c2e2e,#f2f2f2)}"
    "input,button{font:inherit;width:100%;padding:.6rem;margin:.3rem 0 1rem;box-sizing:border-box}"
    "button{background:#ffbe00;color:#2c2e2e;border:0;border-radius:.4rem;font-weight:600}"
    "</style><h1>Bridge Wi-Fi</h1>";
static const char FORM[] =
    "<form method=\"post\" action=\"/save\" autocomplete=\"off\"><label>Wi-Fi network name"
    "<input name=\"name\" list=\"found\" required maxlength=\"32\" autocapitalize=\"none\"></label>"
    "<label>Password<input name=\"password\" type=\"password\" maxlength=\"63\"></label>"
    "<button>Save</button><p>The network must use 2.4 GHz. The password is stored on the "
    "bridge unencrypted.</p><datalist id=\"found\">";

static void headers(httpd_req_t *r) {
    (void)httpd_resp_set_type(r, "text/html; charset=utf-8");
    (void)httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    (void)httpd_resp_set_hdr(r,
                             "Content-Security-Policy",
                             "default-src 'none';style-src 'unsafe-inline';img-src data:;"
                             "form-action 'self';frame-ancestors 'none';base-uri 'none'");
}

static esp_err_t form_get(httpd_req_t *r) {
    char name[WIFI_NAME_MAX], option[WIFI_OPTION_MAX];
    headers(r);
    esp_err_t e = httpd_resp_sendstr_chunk(r, HEAD);
    e           = e != ESP_OK ? e : httpd_resp_sendstr_chunk(r, FORM);
    for (unsigned i = 0; e == ESP_OK && network_setup_found_get(i, name); i++) {
        if (wifi_form_option(name, option, sizeof option) != 0) {
            e = httpd_resp_sendstr_chunk(r, option);
        }
    }
    e = e != ESP_OK ? e : httpd_resp_sendstr_chunk(r, "</datalist></form></html>");
    return e != ESP_OK ? e : httpd_resp_send_chunk(r, NULL, 0);
}

static esp_err_t say(httpd_req_t *r, const char *status, const char *text) {
    headers(r);
    esp_err_t e = httpd_resp_set_status(r, status);
    e           = e != ESP_OK ? e : httpd_resp_sendstr_chunk(r, HEAD);
    e           = e != ESP_OK ? e : httpd_resp_sendstr_chunk(r, text);
    return e != ESP_OK ? e : httpd_resp_send_chunk(r, NULL, 0);
}

/* A website that the phone has open could send the form too, but its browser says for whom. */
static bool is_ours(httpd_req_t *r) {
    char origin[80], host[64];
    /* By its address and not by a name, which a website could point at us. */
    if (httpd_req_get_hdr_value_str(r, "Host", host, sizeof host) != ESP_OK
        || strspn(host, "0123456789.:") != strlen(host)) {
        return false;
    }
    if (httpd_req_get_hdr_value_len(r, "Origin") == 0) {
        return true;
    }
    return httpd_req_get_hdr_value_str(r, "Origin", origin, sizeof origin) == ESP_OK
           && strncmp(origin, "http://", 7) == 0 && strcmp(origin + 7, host) == 0;
}

static esp_err_t form_post(httpd_req_t *r) {
    char                  b[WIFI_FORM_MAX];
    struct wifi_details   d;
    enum wifi_form_result rc = WIFI_FORM_BAD;
    size_t                n  = 0;
    if (r->content_len <= sizeof b && is_ours(r)) {
        while (n < r->content_len) {
            const int k = httpd_req_recv(r, b + n, r->content_len - n);
            if (k <= 0) {
                mbedtls_platform_zeroize(b, sizeof b);
                return ESP_FAIL; /* closes the connection */
            }
            n += (size_t)k;
        }
        rc = wifi_form_read(b, n, &d);
    }
    mbedtls_platform_zeroize(b, sizeof b);
    if (rc != WIFI_FORM_OK) {
        return say(r,
                   "400 Bad Request",
                   rc == WIFI_FORM_NAME ? "<p>The network name is not valid. <a href=\"/\">Back</a>"
                   : rc == WIFI_FORM_PASSWORD
                       ? "<p>The password must have 8 to 63 characters. <a href=\"/\">Back</a>"
                       : "<p>The request did not come from this page. <a href=\"/\">Back</a>");
    }
    const bool ok = settings_wifi_set(&d);
    mbedtls_platform_zeroize(&d, sizeof d);
    if (!ok) {
        return say(r, "500 Internal Server Error", "<p>The settings could not be saved.");
    }
    const esp_err_t e = say(
        r,
        "200 OK",
        "<p>Saved. The bridge will restart and connect to your Wi-Fi. Your router will list "
        "it as \"bridge\", with its IP address.<p>If it does not appear, hold the button on the "
        "bridge for 5 seconds, reconnect to its Wi-Fi and check the password.");
    ESP_LOGI(TAG, "Wi-Fi details saved");
    atomic_store(&saved, true);
    return e;
}

esp_err_t setup_page_start(void) {
    static const httpd_uri_t GET  = {.uri = "/", .method = HTTP_GET, .handler = form_get};
    static const httpd_uri_t POST = {.uri = "/save", .method = HTTP_POST, .handler = form_post};
    httpd_handle_t           h    = NULL;
    httpd_config_t           c    = HTTPD_DEFAULT_CONFIG();
    c.stack_size                  = 6144;
    c.core_id                     = 0;
    c.task_priority               = tskIDLE_PRIORITY + 1;
    c.lru_purge_enable            = true;
    esp_err_t e                   = httpd_start(&h, &c);
    e                             = e != ESP_OK ? e : httpd_register_uri_handler(h, &GET);
    return e != ESP_OK ? e : httpd_register_uri_handler(h, &POST);
}

bool setup_page_is_saved(void) {
    return atomic_load(&saved);
}
