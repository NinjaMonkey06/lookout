/*
 * net.c — Ahmad. SKELETON ONLY: compiles, does nothing yet. Written next session.
 *
 * Plan (design doc, sections 4, 5 and 9):
 *   - Wi-Fi station from CONFIG_LOOKOUT_WIFI_SSID / CONFIG_LOOKOUT_WIFI_PASS, reconnect every 2 s
 *   - UDP socket bound to 4211; receive task with a short timeout so it can check the heartbeat
 *   - discovery: broadcast to 255.255.255.255:4210 until the first valid game packet, then lock onto its IP
 *   - packet validation + sequence check, sent/received/lost counters
 *   - 500 ms heartbeat timeout -> disconnected, back to broadcasting
 *   - RTT running average from echo_t_ms
 */
#include "net.h"
#include "esp_log.h"

static const char *TAG = "net";

static net_rx_cb_t rx_cb = NULL;

esp_err_t net_init(net_rx_cb_t on_packet)
{
    if (on_packet == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    rx_cb = on_packet;
    ESP_LOGW(TAG, "net not implemented yet (skeleton)");
    return ESP_OK;
}

esp_err_t net_send(const uint8_t *data, size_t len)
{
    (void)data;
    (void)len;
    return ESP_ERR_INVALID_STATE; /* nothing to send through yet */
}

void net_get_stats(net_stats_t *out)
{
    if (out != NULL) {
        *out = (net_stats_t){0};
    }
}

bool net_connected(void)
{
    return false;
}
