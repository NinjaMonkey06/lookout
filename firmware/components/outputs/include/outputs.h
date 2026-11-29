/* outputs.h - Saad (design doc, section 6). Do not change without updating the doc. */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

esp_err_t outputs_init(void);
void outputs_set_wind(int8_t wind);        /* -100..100 -> calibrated angle, slewed */
void outputs_set_strength(uint8_t n);      /* 0-5 */
void outputs_set_static(uint8_t level);    /* 0-100, radio buzzer */
void outputs_play_cue(uint8_t cue_id);     /* FX buzzer, one-shot */
void outputs_set_alarm(bool on);           /* FX buzzer, repeating */
void outputs_set_active(bool active);      /* false: buzzers silent, LEDs off */
void outputs_set_disconnected(bool on);    /* blink LEDs, centre servo, silence */

/* ADDED (not in the doc's section 6 yet): for the calibration web page only. Moves the needle to
 * this wind position for 4 s whatever the game is doing, so left / centre / right can be seen. */
void outputs_servo_test(int8_t wind);

/* ADDED (not in the doc's section 6 yet): calibration page only. Drives the needle to this raw pulse
 * width (500..2500 us, clamped) for 4 s whatever the game is doing; re-send to keep it there. */
void outputs_servo_test_us(uint16_t us);
