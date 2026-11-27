/* rfid.h — Saad (design doc, section 6). Do not change without updating the doc. */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

esp_err_t rfid_init(void);
uint8_t   rfid_get_tap_count(void);        /* +1 per new tap */
uint8_t   rfid_get_last_card(void);        /* card_type of the latest tap */
uint32_t  rfid_get_last_uid(void);         /* for the registry page */
bool      rfid_ok(void);
