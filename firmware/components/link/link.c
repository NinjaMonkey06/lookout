/*
 * link.c — Ahmad. SKELETON ONLY: compiles, does nothing yet. Written next session.
 *
 * Plan (design doc, sections 5, 6 and 9):
 *   - packed structs for the 22-byte type-1 and 19-byte type-2 packets
 *   - 20 ms esp_timer notifies a send task: fill a type-1 packet from inputs_* / rfid_*, net_send it
 *   - link_on_packet: apply a type-2 packet to outputs_*; play a cue only when cue_count changes
 *   - call outputs_set_disconnected when net_connected() changes
 */
#include "link.h"
#include "esp_log.h"

static const char *TAG = "link";

esp_err_t link_start(void)
{
    ESP_LOGW(TAG, "link not implemented yet (skeleton)");
    return ESP_OK;
}

void link_on_packet(const uint8_t *data, size_t len)
{
    (void)data;
    (void)len;
}
