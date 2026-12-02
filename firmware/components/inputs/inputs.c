/*
 * inputs.c - Saad. The three pots and the PAUSE button (design doc, sections 3, 6 and 10).
 *
 * Pots (ADC1 one-shot, 12-bit, 0..3.3 V):
 *   PAN   GPIO34 = ADC1 channel 6
 *   ZOOM  GPIO36 = ADC1 channel 0
 *   RADIO GPIO39 = ADC1 channel 3
 *   A 10 ms esp_timer wakes the sampling task (the timer callback only notifies, no work in it).
 *   The task reads all three pots and keeps the average of the last 8 samples per pot.
 *   Getters turn that raw average into 0..1000 using the calibration from config, on every call,
 *   so a new calibration from the web page takes effect immediately.
 *
 * PAUSE button (GPIO4, internal pull-up, button to GND):
 *   Polled by the same 10 ms sampling task, with a "stable for N samples" debounce:
 *   the button only counts as DOWN after 4 low readings in a row (40 ms), and only counts as UP
 *   again after 8 high readings in a row (80 ms). A press is counted once, on the change to DOWN.
 *   Any bounce shorter than that never changes the state, on press or on release, so a single
 *   press can never count twice. The press counter is +1 per press and wraps at 255.
 *
 * Shared data: the averaged pot values (mutex) and the press counter (spinlock) are written by the
 * sampling task and read by other tasks through the getters.
 */
#include "inputs.h"
#include "config.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_idf_version.h"
#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"

static const char *TAG = "inputs";

/* ---------- Pins and constants (section 3) ---------- */
#define PIN_PAUSE        4
#define NUM_POTS         3
#define AVG_SAMPLES      8
#define SAMPLE_PERIOD_US (10 * 1000)        /* 10 ms (section 6) */
#define PRESS_SAMPLES    4                  /* 4 x 10 ms = 40 ms low before a press counts */
#define RELEASE_SAMPLES  8                  /* 8 x 10 ms = 80 ms high before the next press can count */
#define ADC_MAX          4095
#define OUT_MAX          1000

/* Index order everywhere: 0 pan, 1 zoom, 2 radio (same as config_get_pot_cal). */
static const adc_channel_t POT_CHANNEL[NUM_POTS] = { ADC_CHANNEL_6, ADC_CHANNEL_0, ADC_CHANNEL_3 };

/* ADC_ATTEN_DB_12 replaced ADC_ATTEN_DB_11 (same 0..3.3 V range) in ESP-IDF 5.2. */
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 2, 0)
#define POT_ATTEN ADC_ATTEN_DB_12
#else
#define POT_ATTEN ADC_ATTEN_DB_11
#endif

/* ---------- Sampling task data ---------- */
static adc_oneshot_unit_handle_t s_adc;
static esp_timer_handle_t        s_timer;
static TaskHandle_t              s_task;

/* Only touched by sample_once(), which runs in inputs_init (before the task exists) and then
 * only in the sampling task, so it needs no lock. */
static uint16_t s_ring[NUM_POTS][AVG_SAMPLES];
static int      s_ring_idx;
static bool     s_primed[NUM_POTS];

/* Shared with the getters (any task): guarded by s_lock. */
static SemaphoreHandle_t s_lock;
static uint16_t s_avg[NUM_POTS];            /* raw 12-bit averages */
static bool     s_ok;                       /* last sampling cycle read every pot without error */
static bool     s_started;                  /* inputs_init finished successfully */

/* ---------- Button data ---------- */
static portMUX_TYPE  s_btn_mux = portMUX_INITIALIZER_UNLOCKED;
static uint8_t s_pause_count;               /* guarded by s_btn_mux (read by the link task) */
static bool    s_btn_down;                  /* debounced state; only the sampling task uses these two */
static int     s_btn_run;                   /* readings in a row that disagree with s_btn_down */
static void button_poll(void);              /* defined below, called by sample_task */

/* =====================================================================
 * Sampling
 * ===================================================================== */

/* Reads all pots once, updates the averages. Returns true if every read worked. */
static bool sample_once(void)
{
    bool all_ok = true;

    for (int i = 0; i < NUM_POTS; i++) {
        int v = 0;
        if (adc_oneshot_read(s_adc, POT_CHANNEL[i], &v) != ESP_OK) {
            all_ok = false;
            continue;
        }
        if (v < 0) v = 0;
        if (v > ADC_MAX) v = ADC_MAX;

        if (!s_primed[i]) {
            /* First good reading: fill the whole window, so the average starts at the real value
             * instead of ramping up from 0. */
            for (int k = 0; k < AVG_SAMPLES; k++) s_ring[i][k] = (uint16_t)v;
            s_primed[i] = true;
        } else {
            s_ring[i][s_ring_idx] = (uint16_t)v;
        }
    }
    s_ring_idx = (s_ring_idx + 1) % AVG_SAMPLES;

    uint16_t avg[NUM_POTS];
    for (int i = 0; i < NUM_POTS; i++) {
        uint32_t sum = 0;
        for (int k = 0; k < AVG_SAMPLES; k++) sum += s_ring[i][k];
        avg[i] = (uint16_t)(sum / AVG_SAMPLES);
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < NUM_POTS; i++) s_avg[i] = avg[i];
    s_ok = all_ok;
    xSemaphoreGive(s_lock);
    return all_ok;
}

/* esp_timer callback: only wake the sampling task. */
static void timer_cb(void *arg)
{
    xTaskNotifyGive(s_task);
}

static void sample_task(void *arg)
{
    bool last_ok = true;                    /* log only when reading starts or stops failing */
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        bool ok = sample_once();
        button_poll();
        if (!ok && last_ok) {
            ESP_LOGE(TAG, "ADC read failed (inputs_ok is now false)");
        } else if (ok && !last_ok) {
            ESP_LOGI(TAG, "ADC reading again");
        }
        last_ok = ok;
    }
}

/* =====================================================================
 * Pause button (ISR)
 * ===================================================================== */

/* Called every 10 ms by the sampling task. The state only changes after the new level has been
 * read PRESS_SAMPLES (or RELEASE_SAMPLES) times in a row; any reading that agrees with the current
 * state resets the run, so bounce never gets that far. */
static void button_poll(void)
{
    bool low = (gpio_get_level(PIN_PAUSE) == 0);              /* low = button down */
    if (low == s_btn_down) {
        s_btn_run = 0;                                         /* same as before: nothing to do */
        return;
    }
    s_btn_run++;
    if (s_btn_run < (low ? PRESS_SAMPLES : RELEASE_SAMPLES)) return;

    s_btn_down = low;                                          /* the new level is stable: accept it */
    s_btn_run = 0;
    if (low) {
        portENTER_CRITICAL(&s_btn_mux);
        s_pause_count++;                                       /* uint8_t: wraps at 255 on its own */
        portEXIT_CRITICAL(&s_btn_mux);
    }
}

/* =====================================================================
 * Public API
 * ===================================================================== */

esp_err_t inputs_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    if (s_lock == NULL) return ESP_ERR_NO_MEM;

    /* ---- ADC1 one-shot ---- */
    adc_oneshot_unit_init_cfg_t unit_cfg = { .unit_id = ADC_UNIT_1 };
    esp_err_t err = adc_oneshot_new_unit(&unit_cfg, &s_adc);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "adc_oneshot_new_unit failed: %s", esp_err_to_name(err));
        return err;
    }
    adc_oneshot_chan_cfg_t ch_cfg = { .atten = POT_ATTEN, .bitwidth = ADC_BITWIDTH_12 };
    for (int i = 0; i < NUM_POTS; i++) {
        err = adc_oneshot_config_channel(s_adc, POT_CHANNEL[i], &ch_cfg);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "adc channel %d config failed: %s", i, esp_err_to_name(err));
            return err;
        }
    }
    sample_once();                          /* values are valid from the first getter call */

    /* ---- Pause button: input with pull-up, polled by the sampling task (no interrupt) ---- */
    gpio_config_t btn = {
        .pin_bit_mask = 1ULL << PIN_PAUSE,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    err = gpio_config(&btn);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "gpio_config(pause) failed: %s", esp_err_to_name(err));
        return err;
    }
    s_btn_down = (gpio_get_level(PIN_PAUSE) == 0);  /* held at boot: not counted as a press */

    /* ---- 10 ms timer and the sampling task ---- */
    if (xTaskCreate(sample_task, "inputs", 3072, NULL, 5, &s_task) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    const esp_timer_create_args_t timer_args = { .callback = timer_cb, .name = "inputs" };
    err = esp_timer_create(&timer_args, &s_timer);
    if (err == ESP_OK) err = esp_timer_start_periodic(s_timer, SAMPLE_PERIOD_US);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "sampling timer failed: %s", esp_err_to_name(err));
        return err;
    }

    s_started = true;
    ESP_LOGI(TAG, "ready: 3 pots at 100 Hz (8-sample average), pause button on GPIO %d (polled)", PIN_PAUSE);
    return ESP_OK;
}

/* Raw 12-bit average -> 0..1000 with the saved calibration. Clamps outside [min, max]. */
static uint16_t calibrate(int idx, uint16_t raw)
{
    pot_cal_t cal = config_get_pot_cal(idx);
    if (cal.min >= cal.max) {               /* config rejects this, but never divide by zero */
        cal.min = 0;
        cal.max = ADC_MAX;
    }
    if (raw <= cal.min) return 0;
    if (raw >= cal.max) return OUT_MAX;
    return (uint16_t)(((uint32_t)(raw - cal.min) * OUT_MAX) / (cal.max - cal.min));
}

static uint16_t get_calibrated(int idx)
{
    uint16_t raw = 0;
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        raw = s_avg[idx];
        xSemaphoreGive(s_lock);
    }
    return calibrate(idx, raw);
}

uint16_t inputs_get_pan(void)   { return get_calibrated(0); }
uint16_t inputs_get_zoom(void)  { return get_calibrated(1); }
uint16_t inputs_get_radio(void) { return get_calibrated(2); }

uint8_t inputs_get_pause_count(void)
{
    portENTER_CRITICAL(&s_btn_mux);
    uint8_t n = s_pause_count;
    portEXIT_CRITICAL(&s_btn_mux);
    return n;
}

bool inputs_ok(void)
{
    if (!s_started || s_lock == NULL) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool ok = s_ok;
    xSemaphoreGive(s_lock);
    return ok;
}

void inputs_get_raw(uint16_t raw[3])
{
    if (s_lock == NULL) {
        raw[0] = raw[1] = raw[2] = 0;
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < NUM_POTS; i++) raw[i] = s_avg[i];
    xSemaphoreGive(s_lock);
}