/*
 * main.c — app_main does the start-up order and nothing else (design doc, section 6).
 *
 * Order: config_load -> inputs_init -> rfid_init -> outputs_init -> net_init -> link_start -> web_start
 *
 * If one init fails we log it and keep going: the doc says inputs and rfid must keep working
 * when Wi-Fi is down, so a net failure should not stop the rest of the controller.
 */
#include "esp_err.h"
#include "esp_log.h"

#include "config.h"
#include "inputs.h"
#include "rfid.h"
#include "outputs.h"
#include "net.h"
#include "link.h"
#include "web.h"

static const char *TAG = "main";

/* Log the result of one init step. Errors are reported, never silently ignored. */
static void report(const char *step, esp_err_t err)
{
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "%s: ok", step);
    } else {
        ESP_LOGE(TAG, "%s failed: %s", step, esp_err_to_name(err));
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "Lookout controller starting");

    report("config_load",  config_load());
    report("inputs_init",  inputs_init());
    report("rfid_init",    rfid_init());
    report("outputs_init", outputs_init());
    report("net_init",     net_init(link_on_packet));   /* link handles every received packet */
    report("link_start",   link_start());
    report("web_start",    web_start());

    ESP_LOGI(TAG, "start-up done");
    /* app_main returns; the tasks and timers created above keep running. */
}
