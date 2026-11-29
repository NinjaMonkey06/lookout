/*
 * config.c - Saad. Calibration and the card registry, stored in NVS (design doc, sections 6 and 10).
 *
 * What is stored (namespace "lookout"):
 *   pot_cal    3 x { min, max }                 raw 12-bit ADC range of PAN, ZOOM, RADIO
 *   servo_cal  { left_us, centre_us, right_us }  servo pulse widths for wind -100, 0, +100
 *   n_cards + cards   the card registry: up to MAX_CARDS entries of UID -> card type (1..3)
 *
 * First boot (or a damaged entry): defaults are used and written back, so the next boot loads them.
 *
 * Start-up rule (section 6): config_load calls nvs_flash_init() BEFORE anything else, erasing and
 * retrying on ESP_ERR_NVS_NO_FREE_PAGES or ESP_ERR_NVS_NEW_VERSION_FOUND. Wi-Fi needs NVS and no
 * other component initialises it.
 *
 * Thread safety: the web handlers (set) and the rfid / inputs / outputs tasks (get) call in here
 * from different tasks, so all shared data is guarded by one mutex. Every getter returns a COPY.
 */
#include <string.h>
#include "config.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "config";

#define NVS_NAMESPACE "lookout"
#define KEY_POT "pot_cal"
#define KEY_SERVO "servo_cal"
#define KEY_NCARDS "n_cards"
#define KEY_CARDS "cards"

#define ADC_MAX 4095     /* 12-bit ADC */
#define SERVO_MIN_US 500      /* never command a pulse outside the SG90's safe range */
#define SERVO_MAX_US 2500
#define MAX_CARDS 16

#define CARD_UNKNOWN 255
#define CARD_FIRST 1        /* ground crew */
#define CARD_LAST 3        /* air tanker  */

typedef struct {
    uint32_t uid;
    uint8_t  type;
} card_entry_t;

/* ---------------------------------------------------------------------------------------------
 * Cards that are ALWAYS known, in addition to whatever is saved in NVS.
 * Handy for tonight, before the web page exists: tap a card, copy the UID from the serial log
 * ("rfid: unknown card UID 1234ABCD") and add a line here. Types: 1 ground crew, 2 helicopter,
 * 3 air tanker. The list ends with a { 0, 0 } entry; leave that in.
 * A card assigned from the web page later is stored in NVS and wins over this list.
 * ------------------------------------------------------------------------------------------- */
static const card_entry_t DEFAULT_CARDS[] = {
    { 0x115C1A2E, 1 },
    { 0x137F3339, 2 },
    { 0xE24EAFAB, 3 },
    { 0, 0 }
};

static SemaphoreHandle_t s_lock;
static pot_cal_t   s_pot[3]  = { {0, ADC_MAX}, {0, ADC_MAX}, {0, ADC_MAX} };
static servo_cal_t s_servo   = { 1000, 1500, 2000 };
static card_entry_t s_cards[MAX_CARDS];
static uint8_t     s_n_cards = 0;

static void lock(void)   { if (s_lock) xSemaphoreTake(s_lock, portMAX_DELAY); }
static void unlock(void) { if (s_lock) xSemaphoreGive(s_lock); }



static bool pot_cal_valid(pot_cal_t c)
{
    return c.min < c.max && c.max <= ADC_MAX;
}

static bool servo_cal_valid(servo_cal_t c)
{
    if (c.left_us < SERVO_MIN_US || c.left_us > SERVO_MAX_US) return false;
    if (c.centre_us < SERVO_MIN_US || c.centre_us > SERVO_MAX_US) return false;
    if (c.right_us < SERVO_MIN_US || c.right_us > SERVO_MAX_US) return false;
    bool ascending  = c.left_us < c.centre_us && c.centre_us < c.right_us;
    bool descending = c.left_us > c.centre_us && c.centre_us > c.right_us;
    return ascending || descending;
}



static esp_err_t save_blob(const char *key, const void *data, size_t len)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_blob(h, key, data, len);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

static esp_err_t save_pot_locked(void)   { return save_blob(KEY_POT, s_pot, sizeof s_pot); }
static esp_err_t save_servo_locked(void) { return save_blob(KEY_SERVO, &s_servo, sizeof s_servo); }

static esp_err_t save_cards_locked(void)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_u8(h, KEY_NCARDS, s_n_cards);
    if (err == ESP_OK) err = nvs_set_blob(h, KEY_CARDS, s_cards, sizeof s_cards);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}

static bool load_blob(nvs_handle_t h, const char *key, void *out, size_t expected)
{
    size_t len = expected;
    return nvs_get_blob(h, key, out, &len) == ESP_OK && len == expected;
}

static int find_card_locked(uint32_t uid)
{
    for (int i = 0; i < s_n_cards; i++) {
        if (s_cards[i].uid == uid) return i;
    }
    return -1;
}



esp_err_t config_load(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS needs erasing (%s)", esp_err_to_name(err));
        err = nvs_flash_erase();
        if (err == ESP_OK) err = nvs_flash_init();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_flash_init failed: %s", esp_err_to_name(err));
        return err;
    }

    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutex();
        if (s_lock == NULL) return ESP_ERR_NO_MEM;
    }

    nvs_handle_t h;
    err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_open failed: %s (running on defaults, nothing will be saved)", esp_err_to_name(err));
        return err;
    }

    lock();
    bool need_save = false;

    pot_cal_t pots[3];
    if (load_blob(h, KEY_POT, pots, sizeof pots) &&
        pot_cal_valid(pots[0]) && pot_cal_valid(pots[1]) && pot_cal_valid(pots[2])) {
        memcpy(s_pot, pots, sizeof s_pot);
    } else {
        ESP_LOGW(TAG, "no valid pot calibration saved: using defaults (0..%d)", ADC_MAX);
        need_save = true;
    }

    servo_cal_t servo;
    if (load_blob(h, KEY_SERVO, &servo, sizeof servo) && servo_cal_valid(servo)) {
        s_servo = servo;
    } else {
        ESP_LOGW(TAG, "no valid servo calibration saved: using defaults (%u/%u/%u us)",
                 s_servo.left_us, s_servo.centre_us, s_servo.right_us);
        need_save = true;
    }

    uint8_t n = 0;
    card_entry_t cards[MAX_CARDS];
    if (nvs_get_u8(h, KEY_NCARDS, &n) == ESP_OK && n <= MAX_CARDS &&
        load_blob(h, KEY_CARDS, cards, sizeof cards)) {
        memcpy(s_cards, cards, sizeof s_cards);
        s_n_cards = n;
    } else {
        s_n_cards = 0;
        need_save = true;
    }
    nvs_close(h);

    for (int i = 0; DEFAULT_CARDS[i].uid != 0; i++) {
        if (find_card_locked(DEFAULT_CARDS[i].uid) < 0 && s_n_cards < MAX_CARDS) {
            s_cards[s_n_cards++] = DEFAULT_CARDS[i];
            need_save = true;
        }
    }

    if (need_save) {
        esp_err_t e1 = save_pot_locked();
        esp_err_t e2 = save_servo_locked();
        esp_err_t e3 = save_cards_locked();
        if (e1 != ESP_OK || e2 != ESP_OK || e3 != ESP_OK) {
            ESP_LOGE(TAG, "could not write defaults to NVS (%s %s %s)",
                     esp_err_to_name(e1), esp_err_to_name(e2), esp_err_to_name(e3));
        }
    }

    ESP_LOGI(TAG, "loaded: pan %u..%u, zoom %u..%u, radio %u..%u; servo %u/%u/%u us; %u card(s)",
             s_pot[0].min, s_pot[0].max, s_pot[1].min, s_pot[1].max, s_pot[2].min, s_pot[2].max,
             s_servo.left_us, s_servo.centre_us, s_servo.right_us, s_n_cards);
    unlock();
    return ESP_OK;
}

pot_cal_t config_get_pot_cal(int idx)
{
    if (idx < 0 || idx > 2) return (pot_cal_t){0, ADC_MAX};
    lock();
    pot_cal_t c = s_pot[idx];
    unlock();
    return c;
}

esp_err_t config_set_pot_cal(int idx, pot_cal_t cal)
{
    if (idx < 0 || idx > 2 || !pot_cal_valid(cal)) return ESP_ERR_INVALID_ARG;   /* old values kept */

    lock();
    pot_cal_t old = s_pot[idx];
    s_pot[idx] = cal;
    esp_err_t err = save_pot_locked();
    if (err != ESP_OK) s_pot[idx] = old;       /* could not save: keep the old values */
    unlock();
    if (err != ESP_OK) ESP_LOGE(TAG, "saving pot calibration failed: %s", esp_err_to_name(err));
    return err;
}

servo_cal_t config_get_servo_cal(void)
{
    lock();
    servo_cal_t c = s_servo;
    unlock();
    return c;
}

esp_err_t config_set_servo_cal(servo_cal_t cal)
{
    if (!servo_cal_valid(cal)) return ESP_ERR_INVALID_ARG;   /* old values kept */

    lock();
    servo_cal_t old = s_servo;
    s_servo = cal;
    esp_err_t err = save_servo_locked();
    if (err != ESP_OK) s_servo = old;
    unlock();
    if (err != ESP_OK) ESP_LOGE(TAG, "saving servo calibration failed: %s", esp_err_to_name(err));
    return err;
}

uint8_t config_lookup_card(uint32_t uid)
{
    lock();
    int i = find_card_locked(uid);
    uint8_t type = (i >= 0) ? s_cards[i].type : CARD_UNKNOWN;
    unlock();
    return type;
}

uint8_t config_get_cards(uint32_t *uids, uint8_t *types, uint8_t max)
{
    if (uids == NULL || types == NULL) return 0;
    lock();
    uint8_t n = (s_n_cards < max) ? s_n_cards : max;
    for (uint8_t i = 0; i < n; i++) {
        uids[i]  = s_cards[i].uid;
        types[i] = s_cards[i].type;
    }
    unlock();
    return n;
}

esp_err_t config_set_card(uint32_t uid, uint8_t card_type)
{
    if (uid == 0 || card_type < CARD_FIRST || card_type > CARD_LAST) return ESP_ERR_INVALID_ARG;

    lock();
    esp_err_t err;
    int i = find_card_locked(uid);
    if (i >= 0) {
        uint8_t old = s_cards[i].type;
        s_cards[i].type = card_type;
        err = save_cards_locked();
        if (err != ESP_OK) s_cards[i].type = old;
    } else if (s_n_cards < MAX_CARDS) {
        s_cards[s_n_cards].uid = uid;
        s_cards[s_n_cards].type = card_type;
        s_n_cards++;
        err = save_cards_locked();
        if (err != ESP_OK) s_n_cards--;
    } else {
        err = ESP_ERR_NO_MEM;                  /* registry full */
    }
    unlock();

    if (err == ESP_OK) {
        ESP_LOGI(TAG, "card %08lX -> type %u", (unsigned long)uid, card_type);
    } else {
        ESP_LOGE(TAG, "could not register card %08lX: %s", (unsigned long)uid, esp_err_to_name(err));
    }
    return err;
}