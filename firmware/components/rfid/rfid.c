/*
 * rfid.c — STUB written by Ahmad so net/link can be tested before the real driver exists.
 * Saad replaces this whole file with the real RC522 driver (design doc, section 10).
 *
 * Fake behaviour: one "tap" every 10 s, cycling ground crew -> helicopter -> air tanker.
 * Like the inputs stub, everything is computed from the time, so there is no shared state.
 */
#include "rfid.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "rfid(stub)";

#define FAKE_TAP_PERIOD_S 10

/* Number of fake taps since boot (not wrapped). */
static uint32_t taps_since_boot(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000000) / FAKE_TAP_PERIOD_S;
}

esp_err_t rfid_init(void)
{
    ESP_LOGW(TAG, "using STUB rfid: fake tap every %d s (1, 2, 3, 1, ...)", FAKE_TAP_PERIOD_S);
    return ESP_OK;
}

uint8_t rfid_get_tap_count(void)
{
    return (uint8_t)taps_since_boot();          /* wraps at 255 like the real counter */
}

uint8_t rfid_get_last_card(void)
{
    uint32_t n = taps_since_boot();
    if (n == 0) {
        return 0;                               /* 0 = no tap yet */
    }
    return (uint8_t)((n - 1) % 3 + 1);          /* 1 ground, 2 helicopter, 3 air tanker */
}

uint32_t rfid_get_last_uid(void) { return 0xDEADBEEF; }
bool     rfid_ok(void)           { return true; }
