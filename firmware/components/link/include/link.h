/* link.h — Ahmad (design doc, section 6). Do not change without updating the doc. */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"

esp_err_t link_start(void);

void      link_on_packet(const uint8_t *data, size_t len); /* app_main passes this to net_init; applies one type-2 packet */
