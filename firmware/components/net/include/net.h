/* net.h — Ahmad (design doc, section 6). Do not change without updating the doc. */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

typedef struct { uint32_t sent, received, lost, rtt_ms; bool connected; } net_stats_t;
typedef void (*net_rx_cb_t)(const uint8_t *data, size_t len);

esp_err_t net_init(net_rx_cb_t on_packet);
esp_err_t net_send(const uint8_t *data, size_t len); /* broadcast or peer */
void      net_get_stats(net_stats_t *out);
bool      net_connected(void);
