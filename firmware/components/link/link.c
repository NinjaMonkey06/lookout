/*
 * link.c — Ahmad. Turns inputs into packets and packets into outputs (design doc, sections 5, 6, 9).
 *
 * Sending (50 Hz):
 *   esp_timer every 20 ms  --notify-->  send task  --builds type-1 packet-->  net_send()
 *   The timer callback only notifies the task (style rule: no real work in callbacks).
 *
 * Receiving:
 *   net task  --valid, in-order type-2 packet-->  link_on_packet()  -->  outputs_*()
 *
 * Connection changes:
 *   - First packet after (re)connect: link_on_packet calls outputs_set_disconnected(false),
 *     then applies the packet.
 *   - The send task notices net_connected() going false and calls outputs_set_disconnected(true).
 *   Both tasks touch the same few variables, so they share one mutex (s_lock).
 *
 * The firmware never decides anything about the game (section 1): it only copies values across.
 */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "link.h"
#include "net.h"
#include "lookout_packets.h"
#include "inputs.h"
#include "rfid.h"
#include "outputs.h"

static const char *TAG = "link";

#define SEND_PERIOD_US  (20 * 1000)    /* 20 ms = 50 Hz (section 4) */
#define HEARTBEAT_US    (500 * 1000)   /* same 500 ms timeout as net (section 4) */

static TaskHandle_t       s_send_task;
static esp_timer_handle_t s_send_timer;
static uint32_t           s_tx_seq;            /* only used by the send task */

/* ---------- Shared between the send task and the net task (link_on_packet), guarded by s_lock ---------- */
static SemaphoreHandle_t s_lock;
static bool    s_outputs_connected;   /* what we last told outputs: false = disconnected mode */
static bool    s_have_cue_baseline;   /* false until the first packet after (re)connect */
static uint8_t s_last_cue_count;
static int64_t s_last_packet_us;      /* when link_on_packet last ran */

/* =====================================================================
 * Sending
 * ===================================================================== */

/* esp_timer callback: only wake the send task. */
static void send_timer_cb(void *arg)
{
    xTaskNotifyGive(s_send_task);
}

static void build_controller_packet(lk_controller_pkt_t *p)
{
    memset(p, 0, sizeof *p);
    p->h.magic[0]   = LK_MAGIC_0;
    p->h.magic[1]   = LK_MAGIC_1;
    p->h.type       = LK_TYPE_CONTROLLER;
    p->h.version    = LK_VERSION;
    p->h.seq        = s_tx_seq++;                       /* wraps at 2^32 on its own */
    p->t_ms         = (uint32_t)(esp_timer_get_time() / 1000);
    p->pan          = inputs_get_pan();
    p->zoom         = inputs_get_zoom();
    p->radio        = inputs_get_radio();
    p->pause_count  = inputs_get_pause_count();
    p->card_count   = rfid_get_tap_count();
    p->card_type    = rfid_get_last_card();
    p->status       = (rfid_ok() ? LK_STATUS_RFID_OK : 0) | (inputs_ok() ? LK_STATUS_INPUTS_OK : 0);
}

static void send_task(void *arg)
{
    bool last_send_ok = true;   /* only log when sending starts or stops failing, not 50 times a second */

    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);        /* sleep until the 20 ms timer fires */

        lk_controller_pkt_t pkt;
        build_controller_packet(&pkt);
        esp_err_t err = net_send((const uint8_t *)&pkt, sizeof pkt);

        if (err != ESP_OK && last_send_ok) {
            ESP_LOGW(TAG, "send failing: %s (normal until Wi-Fi is up)", esp_err_to_name(err));
        } else if (err == ESP_OK && !last_send_ok) {
            ESP_LOGI(TAG, "sending again");
        }
        last_send_ok = (err == ESP_OK);

        /* Lost Unity? Put the outputs in disconnected mode once (blink LEDs, centre servo, silence). */
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (s_outputs_connected && !net_connected()) {
            s_outputs_connected = false;
            outputs_set_disconnected(true);
        }
        xSemaphoreGive(s_lock);
    }
}

/* =====================================================================
 * Receiving (called from the net task)
 * ===================================================================== */

void link_on_packet(const uint8_t *data, size_t len)
{
    /* net already checked magic, type, version, length and sequence. */
    if (s_lock == NULL || len != sizeof(lk_game_pkt_t)) {
        return;                         /* link_start has not run yet */
    }
    lk_game_pkt_t g;
    memcpy(&g, data, sizeof g);

    bool running = (g.game_state == LK_STATE_RUNNING);

    int64_t now = esp_timer_get_time();
    xSemaphoreTake(s_lock, portMAX_DELAY);

    /* Section 5: after every heartbeat timeout, the first packet is the new cue baseline.
     * We check the 500 ms gap here ourselves, so the reset happens even if the send task
     * has not yet noticed the disconnect (it only looks every 20 ms). */
    if (now - s_last_packet_us > HEARTBEAT_US) {
        s_have_cue_baseline = false;
    }
    s_last_packet_us = now;

    if (!s_outputs_connected) {
        /* Section 4: on reconnect, leave disconnected mode, then apply this packet. */
        outputs_set_disconnected(false);
        s_outputs_connected = true;
        s_have_cue_baseline = false;
    }

    /* Section 2: while paused, ended or in the menu, buzzers silent, LEDs off, needle holds.
     * So only pass the values on while running. */
    outputs_set_active(running);
    if (running) {
        outputs_set_wind(g.wind);
        outputs_set_strength(g.strength);
        outputs_set_static(g.static_level);
        outputs_set_alarm(g.alarm != 0);
    }

    /* A cue happens when cue_count changes (!= handles the 255 -> 0 wrap). */
    if (!s_have_cue_baseline) {
        s_last_cue_count = g.cue_count;
        s_have_cue_baseline = true;
    } else if (g.cue_count != s_last_cue_count) {
        s_last_cue_count = g.cue_count;
        if (running) {
            outputs_play_cue(g.cue_id);
        }
    }

    xSemaphoreGive(s_lock);
}

/* =====================================================================
 * Start-up
 * ===================================================================== */

esp_err_t link_start(void)
{
    SemaphoreHandle_t m = xSemaphoreCreateMutex();
    if (m == NULL) {
        return ESP_ERR_NO_MEM;
    }

    /* Not connected yet: outputs start in disconnected mode. */
    s_outputs_connected = false;
    outputs_set_disconnected(true);
    s_lock = m;                         /* set last: from now on link_on_packet may run */

    if (xTaskCreate(send_task, "link_send", 3072, NULL, 5, &s_send_task) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }

    const esp_timer_create_args_t timer_args = {
        .callback = send_timer_cb,
        .name = "link_send",
    };
    esp_err_t err = esp_timer_create(&timer_args, &s_send_timer);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_timer_create failed: %s", esp_err_to_name(err));
        return err;
    }
    err = esp_timer_start_periodic(s_send_timer, SEND_PERIOD_US);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_timer_start_periodic failed: %s", esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(TAG, "sending at 50 Hz");
    return ESP_OK;
}
