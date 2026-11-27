/*
 * inputs.c — STUB written by Ahmad so net/link can be tested before the real driver exists.
 * Saad replaces this whole file with the real ADC + pause-button driver (design doc, section 10).
 *
 * Fake behaviour:
 *   pan   sweeps 0 -> 1000 -> 0 every 20 s (so the camera visibly moves in Unity)
 *   zoom  fixed at 0
 *   radio fixed at 550 (sector 5's channel centre, i.e. tuned in)
 *   pause never pressed
 *
 * Every value is computed from the current time, so there is no shared state
 * and every getter is safe to call from any task.
 */
#include "inputs.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "inputs(stub)";

esp_err_t inputs_init(void)
{
    ESP_LOGW(TAG, "using STUB inputs: pan sweeps, zoom 0, radio 550, no pause presses");
    return ESP_OK;
}

uint16_t inputs_get_pan(void)
{
    uint32_t ms = (uint32_t)(esp_timer_get_time() / 1000) % 20000; /* position in a 20 s cycle */
    if (ms < 10000) {
        return (uint16_t)(ms / 10);              /* first 10 s: 0 -> 1000 */
    }
    return (uint16_t)(1000 - (ms - 10000) / 10); /* next 10 s: 1000 -> 0 */
}

uint16_t inputs_get_zoom(void)        { return 0; }
uint16_t inputs_get_radio(void)       { return 550; }
uint8_t  inputs_get_pause_count(void) { return 0; }
bool     inputs_ok(void)              { return true; }

void inputs_get_raw(uint16_t raw[3])
{
    /* Pretend the raw 12-bit ADC values are the calibrated values scaled up. */
    raw[0] = (uint16_t)(inputs_get_pan()   * 4095 / 1000);
    raw[1] = (uint16_t)(inputs_get_zoom()  * 4095 / 1000);
    raw[2] = (uint16_t)(inputs_get_radio() * 4095 / 1000);
}
