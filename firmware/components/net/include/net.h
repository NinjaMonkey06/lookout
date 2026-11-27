/* net.h — Ahmad (design doc, section 6). Do not change without updating the doc. */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

/* rtt_ms: running average; rtt_min_ms: lowest sample seen (approximates the network round trip).
 * Both are application-level (section 5): they include up to 50 ms of Unity's send interval.
 * PROPOSED: rtt_min_ms is not in the doc's net.h yet. */
typedef struct { uint32_t sent, received, lost, rtt_ms, rtt_min_ms; bool connected; } net_stats_t;
typedef void (*net_rx_cb_t)(const uint8_t *data, size_t len);

esp_err_t net_init(net_rx_cb_t on_packet);
esp_err_t net_send(const uint8_t *data, size_t len); /* broadcast or peer */
void      net_get_stats(net_stats_t *out);
bool      net_connected(void);
