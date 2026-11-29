/*
 * web.c - Saad. HTTP server on port 80 (design doc, sections 6 and 10).
 *
 * One page (index.html, embedded in the firmware) with live readings, pot and servo calibration,
 * the card registry and the network statistics. The page polls GET /status twice a second.
 *
 * Endpoints
 *   GET  /            the page
 *   GET  /status      everything the page shows, as JSON
 *   POST /cal/pot     idx=0..2 & min & max            -> config_set_pot_cal
 *   POST /cal/servo   left & centre & right (us)      -> config_set_servo_cal
 *   POST /servo/test  us=500..2500  or  w=-100|0|100  -> needle test, held 4 s
 *   POST /card        uid=<hex> & type=1..3           -> config_set_card
 *
 * Bad values are answered with a 400 and a plain-text reason, and the old values are kept
 * (config_set_* refuse invalid calibration, design doc test 11).
 *
 * The esp_http_server runs every handler in one task, one request at a time, so the handlers
 * need no locking of their own. Every function they call is already thread-safe.
 */
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "esp_http_server.h"
#include "esp_log.h"

#include "web.h"
#include "config.h"
#include "inputs.h"
#include "rfid.h"
#include "outputs.h"
#include "net.h"

static const char *TAG = "web";

#define MAX_CARDS_LISTED   16
#define BODY_MAX           128

/* index.html, embedded by EMBED_TXTFILES in CMakeLists.txt (a 0 byte is added at the end). */
extern const char index_html_start[] asm("_binary_index_html_start");

/* ---------- Small helpers ---------- */

/* Answer with an error status and a plain-text reason. Returns ESP_OK: the request was handled. */
static esp_err_t reply_error(httpd_req_t *req, const char *status, const char *text)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, text);
}

static esp_err_t reply_ok(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, "OK");
}

/* Read the whole (small) POST body into buf, null-terminated. Returns false if it is empty,
 * too big or cut off. */
static bool read_body(httpd_req_t *req, char *buf, size_t size)
{
    size_t len = req->content_len;
    if (len == 0 || len >= size) {
        return false;
    }
    size_t got = 0;
    int timeouts = 0;
    while (got < len) {
        int r = httpd_req_recv(req, buf + got, len - got);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) {
            if (++timeouts > 3) return false;
            continue;
        }
        if (r <= 0) {
            return false;
        }
        got += (size_t)r;
    }
    buf[got] = '\0';
    return true;
}

/* Find key in a form-encoded body and parse it as a whole number in [lo, hi]. */
static bool body_long(const char *body, const char *key, long lo, long hi, long *out)
{
    char v[16];
    if (httpd_query_key_value(body, key, v, sizeof v) != ESP_OK) return false;
    char *end = NULL;
    long x = strtol(v, &end, 10);
    if (end == v || *end != '\0' || x < lo || x > hi) return false;
    *out = x;
    return true;
}

/* Find key and parse it as 1..8 hex digits, non-zero. */
static bool body_uid(const char *body, const char *key, uint32_t *out)
{
    char v[16];
    if (httpd_query_key_value(body, key, v, sizeof v) != ESP_OK) return false;
    size_t n = strlen(v);
    if (n == 0 || n > 8) return false;
    char *end = NULL;
    unsigned long x = strtoul(v, &end, 16);
    if (end == v || *end != '\0' || x == 0) return false;
    *out = (uint32_t)x;
    return true;
}

/* Append printf-style text to buf at *pos, never past size. */
static void append(char *buf, size_t size, size_t *pos, const char *fmt, ...)
{
    if (*pos >= size) return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf + *pos, size - *pos, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    *pos += (size_t)n;
    if (*pos >= size) *pos = size - 1;     /* truncated: keep the terminator */
}

/* ---------- GET / ---------- */

static esp_err_t index_get(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html");
    return httpd_resp_send(req, index_html_start, HTTPD_RESP_USE_STRLEN);
}

/* ---------- GET /status ---------- */

static esp_err_t status_get(httpd_req_t *req)
{
    uint16_t raw[3];
    inputs_get_raw(raw);

    net_stats_t ns;
    net_get_stats(&ns);

    pot_cal_t   p[3] = { config_get_pot_cal(0), config_get_pot_cal(1), config_get_pot_cal(2) };
    servo_cal_t s    = config_get_servo_cal();

    uint32_t uids[MAX_CARDS_LISTED];
    uint8_t  types[MAX_CARDS_LISTED];
    uint8_t  n_cards = config_get_cards(uids, types, MAX_CARDS_LISTED);

    char buf[1400];
    size_t pos = 0;
    append(buf, sizeof buf, &pos,
           "{\"raw\":[%u,%u,%u],\"val\":[%u,%u,%u],"
           "\"pot\":[[%u,%u],[%u,%u],[%u,%u]],\"servo\":[%u,%u,%u],"
           "\"pause\":%u,\"taps\":%u,\"card\":%u,\"uid\":\"%08lX\",\"rfid\":%s,\"inputs\":%s,"
           "\"net\":{\"sent\":%lu,\"recv\":%lu,\"lost\":%lu,\"rtt\":%lu,\"rttmin\":%lu,\"conn\":%s},"
           "\"cards\":[",
           (unsigned)raw[0], (unsigned)raw[1], (unsigned)raw[2],
           (unsigned)inputs_get_pan(), (unsigned)inputs_get_zoom(), (unsigned)inputs_get_radio(),
           (unsigned)p[0].min, (unsigned)p[0].max, (unsigned)p[1].min, (unsigned)p[1].max,
           (unsigned)p[2].min, (unsigned)p[2].max,
           (unsigned)s.left_us, (unsigned)s.centre_us, (unsigned)s.right_us,
           (unsigned)inputs_get_pause_count(), (unsigned)rfid_get_tap_count(),
           (unsigned)rfid_get_last_card(), (unsigned long)rfid_get_last_uid(),
           rfid_ok() ? "true" : "false", inputs_ok() ? "true" : "false",
           (unsigned long)ns.sent, (unsigned long)ns.received, (unsigned long)ns.lost,
           (unsigned long)ns.rtt_ms, (unsigned long)ns.rtt_min_ms,
           ns.connected ? "true" : "false");
    for (uint8_t i = 0; i < n_cards; i++) {
        append(buf, sizeof buf, &pos, "%s[\"%08lX\",%u]", i ? "," : "",
               (unsigned long)uids[i], (unsigned)types[i]);
    }
    append(buf, sizeof buf, &pos, "]}");

    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, buf, (ssize_t)pos);
}

/* ---------- POST handlers ---------- */

static esp_err_t cal_pot_post(httpd_req_t *req)
{
    char body[BODY_MAX];
    long idx, lo, hi;
    if (!read_body(req, body, sizeof body) ||
        !body_long(body, "idx", 0, 2, &idx) ||
        !body_long(body, "min", 0, 65535, &lo) ||
        !body_long(body, "max", 0, 65535, &hi)) {
        return reply_error(req, "400 Bad Request", "Rejected: pot, min and max must be whole numbers. Old values kept.");
    }
    pot_cal_t cal = { .min = (uint16_t)lo, .max = (uint16_t)hi };
    esp_err_t err = config_set_pot_cal((int)idx, cal);
    if (err == ESP_ERR_INVALID_ARG) {
        return reply_error(req, "400 Bad Request", "Rejected: min must be below max, and max at most 4095. Old values kept.");
    }
    if (err != ESP_OK) {
        return reply_error(req, "500 Internal Server Error", "Could not save to flash. Old values kept.");
    }
    return reply_ok(req);
}

static esp_err_t cal_servo_post(httpd_req_t *req)
{
    char body[BODY_MAX];
    long l, c, r;
    if (!read_body(req, body, sizeof body) ||
        !body_long(body, "left", 0, 65535, &l) ||
        !body_long(body, "centre", 0, 65535, &c) ||
        !body_long(body, "right", 0, 65535, &r)) {
        return reply_error(req, "400 Bad Request", "Rejected: left, centre and right must be whole numbers. Old values kept.");
    }
    servo_cal_t cal = { .left_us = (uint16_t)l, .centre_us = (uint16_t)c, .right_us = (uint16_t)r };
    esp_err_t err = config_set_servo_cal(cal);
    if (err == ESP_ERR_INVALID_ARG) {
        return reply_error(req, "400 Bad Request",
                           "Rejected: each value must be 500 to 2500 us, and centre must lie between left and right. Old values kept.");
    }
    if (err != ESP_OK) {
        return reply_error(req, "500 Internal Server Error", "Could not save to flash. Old values kept.");
    }
    return reply_ok(req);
}

static esp_err_t servo_test_post(httpd_req_t *req)
{
    char body[BODY_MAX];
    long v;
    if (!read_body(req, body, sizeof body)) {
        return reply_error(req, "400 Bad Request", "Rejected: empty request.");
    }
    if (body_long(body, "us", 500, 2500, &v)) {
        outputs_servo_test_us((uint16_t)v);
    } else if (body_long(body, "w", -100, 100, &v)) {
        outputs_servo_test((int8_t)v);
    } else {
        return reply_error(req, "400 Bad Request", "Rejected: give us (500 to 2500) or w (-100 to 100).");
    }
    return reply_ok(req);
}

static esp_err_t card_post(httpd_req_t *req)
{
    char body[BODY_MAX];
    uint32_t uid;
    long type;
    if (!read_body(req, body, sizeof body) ||
        !body_uid(body, "uid", &uid) ||
        !body_long(body, "type", 1, 3, &type)) {
        return reply_error(req, "400 Bad Request", "Rejected: the UID must be 1 to 8 hex digits and the type 1, 2 or 3.");
    }
    esp_err_t err = config_set_card(uid, (uint8_t)type);
    if (err == ESP_ERR_NO_MEM) {
        return reply_error(req, "400 Bad Request", "Rejected: the card registry is full (16 cards).");
    }
    if (err != ESP_OK) {
        return reply_error(req, "500 Internal Server Error", "Could not save to flash.");
    }
    return reply_ok(req);
}

/* Browsers ask for this on every visit; answer quietly instead of logging a 404. */
static esp_err_t favicon_get(httpd_req_t *req)
{
    httpd_resp_set_status(req, "204 No Content");
    return httpd_resp_send(req, NULL, 0);
}

/* ---------- Start-up ---------- */

esp_err_t web_start(void)
{
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size = 6144;              /* the status handler keeps a 1.4 KB buffer on the stack */
    cfg.max_uri_handlers = 8;
    cfg.lru_purge_enable = true;        /* phones open many connections; drop the oldest when full */

    httpd_handle_t server = NULL;
    esp_err_t err = httpd_start(&server, &cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "httpd_start failed: %s", esp_err_to_name(err));
        return err;
    }

    static const httpd_uri_t uris[] = {
        { .uri = "/",            .method = HTTP_GET,  .handler = index_get },
        { .uri = "/status",      .method = HTTP_GET,  .handler = status_get },
        { .uri = "/favicon.ico", .method = HTTP_GET,  .handler = favicon_get },
        { .uri = "/cal/pot",     .method = HTTP_POST, .handler = cal_pot_post },
        { .uri = "/cal/servo",   .method = HTTP_POST, .handler = cal_servo_post },
        { .uri = "/servo/test",  .method = HTTP_POST, .handler = servo_test_post },
        { .uri = "/card",        .method = HTTP_POST, .handler = card_post },
    };
    for (size_t i = 0; i < sizeof uris / sizeof uris[0]; i++) {
        err = httpd_register_uri_handler(server, &uris[i]);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "registering %s failed: %s", uris[i].uri, esp_err_to_name(err));
            return err;
        }
    }

    ESP_LOGI(TAG, "HTTP server on port %d (open the controller's IP in a browser)", cfg.server_port);
    return ESP_OK;
}
