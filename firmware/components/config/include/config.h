/* config.h — Saad (design doc, section 6). Do not change without updating the doc. */
#pragma once
#include <stdint.h>
#include "esp_err.h"

typedef struct { uint16_t min, max; } pot_cal_t;
typedef struct { uint16_t left_us, centre_us, right_us; } servo_cal_t;

esp_err_t   config_load(void);
pot_cal_t   config_get_pot_cal(int idx);   /* 0 pan, 1 zoom, 2 radio */
esp_err_t   config_set_pot_cal(int idx, pot_cal_t cal);
servo_cal_t config_get_servo_cal(void);
esp_err_t   config_set_servo_cal(servo_cal_t cal);
uint8_t     config_lookup_card(uint32_t uid); /* 255 if unknown */
esp_err_t   config_set_card(uint32_t uid, uint8_t card_type);

/* ADDED (not in the doc's section 6 yet): lists the registry for the card page.
 * Copies up to max entries into uids[] / types[] and returns how many. */
uint8_t     config_get_cards(uint32_t *uids, uint8_t *types, uint8_t max);
