/* inputs.h — Saad (design doc, section 6). Do not change without updating the doc. */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

esp_err_t inputs_init(void);
uint16_t  inputs_get_pan(void);            /* 0–1000, filtered + calibrated */
uint16_t  inputs_get_zoom(void);
uint16_t  inputs_get_radio(void);
uint8_t   inputs_get_pause_count(void);    /* +1 per debounced press */
bool      inputs_ok(void);
void      inputs_get_raw(uint16_t raw[3]); /* pan, zoom, radio; for calibration */
