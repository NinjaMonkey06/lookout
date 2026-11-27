/*
 * net.c — Ahmad. Wi-Fi, UDP socket, discovery, sequence checks, heartbeat, stats
 * (design doc, sections 4, 5 and 9).
 *
 * Who runs what:
 *   - Wi-Fi event handler (runs in the default event loop task): only RECORDS events
 *     (got IP / lost Wi-Fi) in shared state. It does not retry or block.
 *   - net task (created here): loops forever on recvfrom() with a 50 ms timeout. After each
 *     packet or timeout it checks the heartbeat and retries Wi-Fi every 2 s if it is down.
 *   - net_send() is called by link's send task (50 Hz).
 *
 * All shared state below is touched by those three tasks, so it is protected by one mutex
 * (task data -> mutex, as in the labs). None of them run in an ISR.
 *
 * Discovery: until Unity answers, packets go to 255.255.255.255:4210 (broadcast).
 * When the first valid game packet arrives we store the sender's IP and send straight to it.
 * 500 ms without a valid packet -> disconnected -> back to broadcasting.
 */
#include <string.h>
#include <errno.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "lwip/sockets.h"
#include "sdkconfig.h"

#include "net.h"
#include "lookout_packets.h"

static const char *TAG = "net";

#define HEARTBEAT_TIMEOUT_US   (500 * 1000)    /* 500 ms (section 4) */
#define WIFI_RETRY_US          (2000 * 1000)   /* retry every 2 s (section 4) */
#define RX_TIMEOUT_MS          50              /* how often the task wakes up with no data */
#define RTT_MAX_VALID_MS       5000            /* ignore nonsense samples */

/* Return the error from an init step, after logging which step failed. */
#define CHECK(call) do {                                                    \
        esp_err_t err_ = (call);                                            \
        if (err_ != ESP_OK) {                                               \
            ESP_LOGE(TAG, "%s failed: %s", #call, esp_err_to_name(err_));   \
            return err_;                                                    \
        }                                                                   \
    } while (0)

static net_rx_cb_t s_rx_cb;          /* link_on_packet, set once in net_init */
static int s_sock = -1;              /* UDP socket bound to port 4211 */

/* ---------- Shared state, protected by s_lock ---------- */
static SemaphoreHandle_t s_lock;
static bool     s_have_ip;           /* Wi-Fi connected and DHCP gave us an address */
static bool     s_wifi_failed;       /* last attempt failed; waiting 2 s before the next one */
static int64_t  s_wifi_failed_us;    /* when that attempt failed */
static bool     s_connected;         /* Unity heard from in the last 500 ms */
static uint32_t s_peer_ip;           /* Unity's IP (network byte order), valid while connected */
static int64_t  s_last_rx_us;        /* time of the last valid game packet */
static bool     s_have_seq;          /* false until the first packet after (re)connect */
static uint32_t s_last_rx_seq;
static net_stats_t s_stats;          /* sent, received, lost, rtt_ms (connected is filled on read) */

static void lock(void)   { xSemaphoreTake(s_lock, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(s_lock); }

/* =====================================================================
 * Wi-Fi events
 * ===================================================================== */

/*
 * Runs in the default event loop task (not an ISR). It only records what happened;
 * the net task does the 2 s retry. The one exception is STA_START, where calling
 * esp_wifi_connect() is the standard ESP-IDF pattern: it only starts the attempt and returns.
 *
 * Wi-Fi sequence: start -> connect attempt -> GOT_IP (success) or DISCONNECTED (failure,
 * or the hotspot went away later). Each DISCONNECTED means "no attempt running now".
 */
static void on_wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        lock();
        bool was_up = s_have_ip;
        s_have_ip = false;
        s_wifi_failed = true;                   /* net task retries 2 s from now */
        s_wifi_failed_us = esp_timer_get_time();
        unlock();
        if (was_up) {
            ESP_LOGW(TAG, "Wi-Fi lost, retrying every 2 s");
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *ev = (ip_event_got_ip_t *)data;
        ESP_LOGI(TAG, "Wi-Fi connected, IP " IPSTR, IP2STR(&ev->ip_info.ip));   /* section 4: print IP */
        lock();
        s_have_ip = true;
        s_wifi_failed = false;
        unlock();
    }
}

/* =====================================================================
 * Receive path (net task)
 * ===================================================================== */

/* Section 5: drop packets with the wrong magic, type, version or length. */
static bool is_valid_game_packet(const uint8_t *buf, int len)
{
    return len == (int)sizeof(lk_game_pkt_t)
        && buf[0] == LK_MAGIC_0 && buf[1] == LK_MAGIC_1
        && buf[2] == LK_TYPE_GAME && buf[3] == LK_VERSION;
}

static void handle_game_packet(const uint8_t *buf, int len, uint32_t from_ip, int64_t now_us)
{
    lk_game_pkt_t pkt;
    memcpy(&pkt, buf, sizeof pkt);          /* copy: buf has no alignment guarantee */

    bool just_connected = false;
    lock();
    if (s_have_seq) {
        /* Newer only if (int32)(seq - last) > 0; this survives the 2^32 wrap-around. */
        int32_t diff = (int32_t)(pkt.h.seq - s_last_rx_seq);
        if (diff <= 0) {
            unlock();
            return;                         /* duplicate or out of order: drop */
        }
        s_stats.lost += (uint32_t)(diff - 1);   /* every skipped number was lost */
    }
    s_have_seq = true;
    s_last_rx_seq = pkt.h.seq;
    s_stats.received++;
    s_last_rx_us = now_us;
    s_peer_ip = from_ip;
    if (!s_connected) {
        s_connected = true;
        just_connected = true;
    }

    /* Round-trip time: Unity echoes back the newest t_ms it got from us. Application-level:
     * it includes up to 50 ms where Unity holds the echo until its next 20 Hz send, so we keep
     * the minimum too, which approximates the pure network round trip (section 5). */
    uint32_t sample = (uint32_t)(now_us / 1000) - pkt.echo_t_ms;
    if (sample < RTT_MAX_VALID_MS) {
        if (s_stats.rtt_min_ms == 0 || sample < s_stats.rtt_min_ms) {
            s_stats.rtt_min_ms = sample;
        }
        if (s_stats.rtt_ms == 0) {
            s_stats.rtt_ms = sample;
        } else {
            /* running average: move 1/8 of the way toward each new sample */
            s_stats.rtt_ms = (uint32_t)((int32_t)s_stats.rtt_ms + ((int32_t)sample - (int32_t)s_stats.rtt_ms) / 8);
        }
    }
    unlock();

    if (just_connected) {
        struct in_addr a = { .s_addr = from_ip };
        ESP_LOGI(TAG, "Unity found at %s, sending direct", inet_ntoa(a));
    }

    s_rx_cb(buf, (size_t)len);              /* link applies it to the outputs (outside our lock) */
}

/* 500 ms without a valid packet -> disconnected, back to broadcasting. */
static void check_heartbeat(int64_t now_us)
{
    bool lost_link = false;
    lock();
    if (s_connected && now_us - s_last_rx_us > HEARTBEAT_TIMEOUT_US) {
        s_connected = false;
        s_have_seq = false;     /* section 5: reset last_seq; Unity may restart with seq 0 */
        s_peer_ip = 0;
        lost_link = true;
    }
    unlock();
    if (lost_link) {
        ESP_LOGW(TAG, "no packet from Unity for 500 ms: disconnected, broadcasting again");
    }
}

/* 2 s after a failed (or dropped) connection, start a new attempt. */
static void retry_wifi(int64_t now_us)
{
    bool try_now = false;
    lock();
    if (s_wifi_failed && now_us - s_wifi_failed_us >= WIFI_RETRY_US) {
        s_wifi_failed = false;      /* an attempt is running again; DISCONNECTED sets it back */
        try_now = true;
    }
    unlock();
    if (try_now) {
        esp_err_t err = esp_wifi_connect();
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "esp_wifi_connect: %s", esp_err_to_name(err));
        }
    }
}

static void net_task(void *arg)
{
    uint8_t buf[64];                         /* bigger than any valid packet, so oversize ones are seen and dropped */
    for (;;) {
        struct sockaddr_in from;
        socklen_t from_len = sizeof from;
        int n = recvfrom(s_sock, buf, sizeof buf, 0, (struct sockaddr *)&from, &from_len);
        int64_t now = esp_timer_get_time();

        if (n > 0 && is_valid_game_packet(buf, n)) {
            handle_game_packet(buf, n, from.sin_addr.s_addr, now);
        }
        /* n < 0 with EAGAIN is just the 50 ms timeout: nothing arrived. */

        check_heartbeat(now);
        retry_wifi(now);
    }
}

/* =====================================================================
 * Public functions (net.h)
 * ===================================================================== */

esp_err_t net_init(net_rx_cb_t on_packet)
{
    if (on_packet == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    s_rx_cb = on_packet;

    s_lock = xSemaphoreCreateMutex();
    if (s_lock == NULL) {
        return ESP_ERR_NO_MEM;
    }

    /* --- Wi-Fi station (NVS was already initialised by config_load) --- */
    CHECK(esp_netif_init());
    CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    CHECK(esp_wifi_init(&init_cfg));
    CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi_event, NULL, NULL));
    CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi_event, NULL, NULL));

    wifi_config_t wifi_cfg = { 0 };
    strlcpy((char *)wifi_cfg.sta.ssid, CONFIG_LOOKOUT_WIFI_SSID, sizeof wifi_cfg.sta.ssid);
    strlcpy((char *)wifi_cfg.sta.password, CONFIG_LOOKOUT_WIFI_PASS, sizeof wifi_cfg.sta.password);
    wifi_cfg.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;   /* section 4: WPA2 hotspot */

    CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_cfg));
    CHECK(esp_wifi_start());                                /* -> WIFI_EVENT_STA_START -> connect */
    /* Wi-Fi power saving delays incoming packets by up to ~100 ms; turn it off for low latency. */
    CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
    ESP_LOGI(TAG, "joining Wi-Fi \"%s\"", CONFIG_LOOKOUT_WIFI_SSID);

    /* --- UDP socket on port 4211 (receive, and send from) --- */
    s_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s_sock < 0) {
        ESP_LOGE(TAG, "socket() failed: errno %d", errno);
        return ESP_FAIL;
    }
    int yes = 1;
    setsockopt(s_sock, SOL_SOCKET, SO_BROADCAST, &yes, sizeof yes);       /* allow 255.255.255.255 */
    struct timeval tv = { .tv_sec = 0, .tv_usec = RX_TIMEOUT_MS * 1000 };
    setsockopt(s_sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);          /* recvfrom wakes every 50 ms */

    struct sockaddr_in local = {
        .sin_family = AF_INET,
        .sin_port = htons(LK_CONTROLLER_PORT),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    if (bind(s_sock, (struct sockaddr *)&local, sizeof local) < 0) {
        ESP_LOGE(TAG, "bind to port %d failed: errno %d", LK_CONTROLLER_PORT, errno);
        return ESP_FAIL;
    }

    if (xTaskCreate(net_task, "net", 4096, NULL, 5, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

esp_err_t net_send(const uint8_t *data, size_t len)
{
    if (s_lock == NULL) {
        return ESP_ERR_INVALID_STATE;       /* net_init failed before creating the mutex */
    }
    lock();
    bool have_ip = s_have_ip;
    bool connected = s_connected;
    uint32_t peer = s_peer_ip;
    unlock();

    if (!have_ip) {
        return ESP_ERR_INVALID_STATE;       /* no Wi-Fi yet: nothing to send through */
    }

    struct sockaddr_in dest = {
        .sin_family = AF_INET,
        .sin_port = htons(LK_GAME_PORT),
        .sin_addr.s_addr = connected ? peer : htonl(INADDR_BROADCAST),   /* direct, or discovery broadcast */
    };
    int n = sendto(s_sock, data, len, 0, (struct sockaddr *)&dest, sizeof dest);
    if (n != (int)len) {
        return ESP_FAIL;
    }

    lock();
    s_stats.sent++;
    unlock();
    return ESP_OK;
}

void net_get_stats(net_stats_t *out)
{
    if (out == NULL) {
        return;
    }
    if (s_lock == NULL) {
        *out = (net_stats_t){0};
        return;
    }
    lock();
    *out = s_stats;
    out->connected = s_connected;
    unlock();
}

bool net_connected(void)
{
    if (s_lock == NULL) {
        return false;
    }
    lock();
    bool c = s_connected;
    unlock();
    return c;
}
