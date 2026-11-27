/*
 * config.c — STUB written by Ahmad. Saad replaces it with real NVS storage (design doc, section 10).
 *
 * It does do one real job that must stay in Saad's version: nvs_flash_init().
 * Wi-Fi needs NVS to be initialised, and config_load() is the first thing app_main calls.
 *
 * Everything else uses fixed defaults held in RAM.
 */
#include "config.h"
#include "esp_log.h"
#include "nvs_flash.h"

static const char *TAG = "config(stub)";

static pot_cal_t   pot_cal[3] = { {0, 4095}, {0, 4095}, {0, 4095} };
static servo_cal_t servo_cal  = { 1000, 1500, 2000 };

esp_err_t config_load(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        /* NVS partition is full or from an older layout: wipe it and try again. */
        ESP_LOGW(TAG, "NVS needs erasing (%s)", esp_err_to_name(err));
        err = nvs_flash_erase();
        if (err == ESP_OK) {
            err = nvs_flash_init();
        }
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_flash_init failed: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGW(TAG, "using STUB config: default calibration, empty card registry");
    return ESP_OK;
}

pot_cal_t config_get_pot_cal(int idx)
{
    if (idx < 0 || idx > 2) {
        return (pot_cal_t){0, 4095};
    }
    return pot_cal[idx];
}

esp_err_t config_set_pot_cal(int idx, pot_cal_t cal)
{
    if (idx < 0 || idx > 2 || cal.min >= cal.max) {
        return ESP_ERR_INVALID_ARG;
    }
    pot_cal[idx] = cal;
    return ESP_OK;
}

servo_cal_t config_get_servo_cal(void) { return servo_cal; }

esp_err_t config_set_servo_cal(servo_cal_t cal)
{
    servo_cal = cal;
    return ESP_OK;
}

uint8_t config_lookup_card(uint32_t uid)
{
    (void)uid;
    return 255; /* stub registry is empty: every card is unknown */
}

esp_err_t config_set_card(uint32_t uid, uint8_t card_type)
{
    ESP_LOGI(TAG, "stub: would save card %08lx -> %u", (unsigned long)uid, card_type);
    return ESP_OK;
}
