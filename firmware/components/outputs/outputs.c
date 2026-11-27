/*
 * outputs.c — STUB written by Ahmad so net/link can be tested before the real driver exists.
 * Saad replaces this whole file with the real servo / LED / buzzer driver (design doc, section 10).
 *
 * Instead of driving hardware it prints a log line whenever a value CHANGES
 * (Unity sends at 20 Hz, so logging every call would flood the monitor).
 *
 * The "last value" variables are only used to decide whether to print, so a race between
 * two tasks could at worst print a line twice. The real driver must protect its state properly.
 */
#include "outputs.h"
#include "esp_log.h"

static const char *TAG = "outputs(stub)";

static int8_t  last_wind     = 0;
static uint8_t last_strength = 0;
static uint8_t last_static   = 255;  /* 255 = "never set", so the first value is printed */
static bool    last_alarm    = false;
static bool    last_active   = false;
static bool    last_disc     = false;

esp_err_t outputs_init(void)
{
    ESP_LOGW(TAG, "using STUB outputs: log lines instead of servo, LEDs and buzzers");
    return ESP_OK;
}

void outputs_set_wind(int8_t wind)
{
    /* Wind changes rarely in the game, but print only bigger jumps in case it is noisy. */
    if (wind - last_wind > 5 || last_wind - wind > 5) {
        ESP_LOGI(TAG, "wind -> %d", wind);
        last_wind = wind;
    }
}

void outputs_set_strength(uint8_t n)
{
    if (n != last_strength) {
        ESP_LOGI(TAG, "LED bar -> %u", n);
        last_strength = n;
    }
}

void outputs_set_static(uint8_t level)
{
    /* Print only in steps of 10 so turning the radio knob does not flood the log. */
    if (level / 10 != last_static / 10) {
        ESP_LOGI(TAG, "radio static -> %u", level);
        last_static = level;
    }
}

void outputs_play_cue(uint8_t cue_id)
{
    ESP_LOGI(TAG, "FX cue %u (1 sent, 2 denied, 3 fire out, 4 failed)", cue_id);
}

void outputs_set_alarm(bool on)
{
    if (on != last_alarm) {
        ESP_LOGI(TAG, "alarm -> %s", on ? "ON" : "off");
        last_alarm = on;
    }
}

void outputs_set_active(bool active)
{
    if (active != last_active) {
        ESP_LOGI(TAG, "active -> %s", active ? "yes" : "no (silent, LEDs off)");
        last_active = active;
    }
}

void outputs_set_disconnected(bool on)
{
    if (on != last_disc) {
        ESP_LOGI(TAG, "disconnected mode -> %s", on ? "ON (blink, centre, silence)" : "off");
        last_disc = on;
    }
}
