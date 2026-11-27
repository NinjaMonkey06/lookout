/*
 * web.c — STUB. Saad replaces it with the esp_http_server pages (design doc, section 10).
 */
#include "web.h"
#include "esp_log.h"

static const char *TAG = "web(stub)";

esp_err_t web_start(void)
{
    ESP_LOGW(TAG, "using STUB web: no HTTP server yet");
    return ESP_OK;
}
