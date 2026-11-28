/*
 * outputs.c - Saad. Servo needle, LED bar, RADIO buzzer, FX buzzer (design doc, sections 3, 6, 8, 10).
 *
 * Pins and LEDC (section 3):
 *   servo   GPIO27  LEDC timer 0, channel 0, 50 Hz, 14-bit
 *   RADIO   GPIO13  LEDC timer 1, channel 1 (static engine; its own timer so it has its own frequency)
 *   FX      GPIO21  LEDC timer 2, channel 2 (cues and alarm; its own timer for the same reason)
 *   LEDs    GPIO25, 26, 33, 16, 17 = LED 1 (leftmost) .. LED 5, active high
 *   Both buzzers sit behind a transistor. LEDC duty 0 keeps the pin low, so the buzzer is off.
 *
 * Two esp_timers do all the hardware work, so the setters (called from link's and net's tasks) only
 * copy values into the shared state under a mutex and never touch the hardware:
 *   every 20 ms  servo slewing (max 90 deg/s) and the LED bar, including the disconnected blink
 *   every 5 ms   the RADIO static engine and the FX cue / alarm patterns
 *
 * Modes (section 2):
 *   active == false (paused, ended, menu): buzzers silent, LEDs off, the needle holds its position.
 *   disconnected:                          LEDs blink, needle centres, buzzers silent.
 */
#include <string.h>
#include "outputs.h"
#include "config.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "driver/gpio.h"
#include "driver/ledc.h"

static const char *TAG = "outputs";

/* ---------- Pins ---------- */
#define PIN_SERVO      27
#define PIN_BUZ_RADIO  13
#define PIN_BUZ_FX     21
#define NUM_LEDS       5
static const int LED_PINS[NUM_LEDS] = { 25, 26, 33, 16, 17 };

/* ---------- LEDC ---------- */
#define LEDC_MODE        LEDC_LOW_SPEED_MODE
#define SERVO_TIMER      LEDC_TIMER_0
#define SERVO_CHANNEL    LEDC_CHANNEL_0
#define SERVO_RES_BITS   14                     /* 2^14 steps per 20 ms period */
#define RADIO_TIMER      LEDC_TIMER_1
#define RADIO_CHANNEL    LEDC_CHANNEL_1
#define FX_TIMER         LEDC_TIMER_2
#define FX_CHANNEL       LEDC_CHANNEL_2
#define BUZ_RES_BITS     10
#define BUZ_DUTY_50      (1u << (BUZ_RES_BITS - 1))   /* 50% duty = loudest square wave */

/* ---------- Timing ---------- */
#define SERVO_TICK_MS    20
#define AUDIO_TICK_MS    5
/* 90 deg/s. An SG90 turns roughly 90 degrees per 1000 us of pulse width, so 1000 us/s. */
#define SLEW_US_PER_S    1000
#define SLEW_STEP_US     (SLEW_US_PER_S * SERVO_TICK_MS / 1000)   /* 20 us per tick */
#define BLINK_TICKS      12                                       /* 12 x 20 ms: toggle every 240 ms */
#define SERVO_TEST_MS    4000

/* ---------- RADIO buzzer (section 8) ---------- */
#define RADIO_TONE_HZ    880
#define RADIO_MAX_DUTY   (BUZ_DUTY_50 * 35 / 100)   /* about 17% duty: loudest the static gets. Tune by ear. */
#define CRACKLE_MIN_HZ   300
#define CRACKLE_MAX_HZ   3000
#define BURST_MAX_TICKS  4          /* bursts are 5..20 ms = 1..4 ticks of 5 ms */

/* =====================================================================
 * Shared state (setters write it, the timers read it). Guarded by s_lock.
 * ===================================================================== */
static SemaphoreHandle_t s_lock;
static int8_t   s_wind;
static uint8_t  s_strength;
static uint8_t  s_static;
static bool     s_alarm;
static bool     s_active;               /* false: silent, LEDs off, needle holds */
static bool     s_disconnected = true;  /* power-up state: not connected yet */
static uint8_t  s_pending_cue;          /* 0 = none; consumed by the audio tick */
static bool     s_test_on;              /* servo calibration test override */
static int8_t   s_test_wind;
static int64_t  s_test_until_us;

static esp_timer_handle_t s_servo_timer;
static esp_timer_handle_t s_audio_timer;

/* =====================================================================
 * Servo
 * ===================================================================== */

static int s_pos_us;                    /* where the needle is now (servo tick only) */
static int s_written_us = -1;

static void servo_write_us(int us)
{
    uint32_t duty = (uint32_t)us * (1u << SERVO_RES_BITS) / 20000u;
    ledc_set_duty(LEDC_MODE, SERVO_CHANNEL, duty);
    ledc_update_duty(LEDC_MODE, SERVO_CHANNEL);
    s_written_us = us;
}

/* wind -100..100 -> pulse width, using the calibrated left / centre / right values.
 * Values beyond +-100 (the i8 can hold +-127) are clamped, so the needle never goes past the limits. */
static int wind_to_us(int wind, servo_cal_t c)
{
    if (wind < -100) wind = -100;
    if (wind > 100)  wind = 100;
    if (wind < 0) {
        return (int)c.centre_us + ((int)c.left_us - (int)c.centre_us) * (-wind) / 100;
    }
    return (int)c.centre_us + ((int)c.right_us - (int)c.centre_us) * wind / 100;
}

/* =====================================================================
 * Buzzer helper (one per LEDC timer + channel)
 * ===================================================================== */

typedef struct 
{
    ledc_timer_t   timer;
    ledc_channel_t channel;
    uint32_t       freq;     /* current timer frequency */
    uint32_t       duty;     /* current duty = volume (0 .. BUZ_DUTY_50) */
    bool           on;
} buzzer_t;

static buzzer_t s_radio = { .timer = RADIO_TIMER, .channel = RADIO_CHANNEL };
static buzzer_t s_fx    = { .timer = FX_TIMER,    .channel

/* freq 0 = silent. Only touches the hardware when something changed. */
static void buz_set(buzzer_t *b, uint32_t freq, uint32_t duty)
{
    if (freq == 0 || duty == 0) {
        if (b->on) {
            ledc_set_duty(LEDC_MODE, b->channel, 0);
            ledc_update_duty(LEDC_MODE, b->channel);
            b->on = false;
        }
        return;
    }
    bool changed = (freq != b->freq);
    if (changed) {
        ledc_set_freq(LEDC_MODE, b->timer, freq);
        b->freq = freq;
    }
    if (changed || !b->on || duty != b->duty) {
        ledc_set_duty(LEDC_MODE, b->channel, duty);
        ledc_update_duty(LEDC_MODE, b->channel);
        b->duty = duty;
        b->on = true;
    }
}

/* =====================================================================
 * RADIO static engine (section 8). Runs every 5 ms.
 *   level 0       clean steady tone (about 880 Hz) = tuned in
 *   level 1..99   steady tone, interrupted by crackle bursts; the higher the level, the more bursts
 *   level 100     pure crackle: random 5..20 ms bursts at random 300..3000 Hz with random gaps
 * ===================================================================== */

static bool s_in_burst;
static int  s_burst_left;
static int  s_gap_left;

static void radio_reset(void)
{
    s_in_burst = false;
    s_burst_left = 0;
    s_gap_left = 0;
}

static void radio_tick(bool sound_on, uint8_t level)
{
    if (!sound_on || level == 0) {           /* level 0 = tuned in = silence */
        radio_reset();
        buz_set(&s_radio, 0, 0);
        return;
    }

    /* Volume follows the level, up to RADIO_MAX_DUTY at level 100. */
    uint32_t duty = RADIO_MAX_DUTY * level / 100;
    if (duty == 0) duty = 1;

    /* A burst in progress keeps its frequency until it ends. */
    if (s_in_burst) {
        if (s_burst_left > 0) s_burst_left--;
        if (s_burst_left > 0) return;
        s_in_burst = false;
        s_gap_left = (int)(1 + esp_random() % BURST_MAX_TICKS);   /* silent gap after every burst */
    }

    if (s_gap_left > 0) {
        s_gap_left--;
        buz_set(&s_radio, 0, 0);
        return;
    }

    /* Between bursts: start a new one with a chance that grows with the level
     * (20% per tick at level 1, 100% at level 100). Sparse near a channel, dense midway. */
    float q = 0.2f + 0.8f * (level / 100.0f);
    float r = (float)(esp_random() & 0xFFFF) / 65536.0f;
    if (r < q) {
        s_in_burst = true;
        s_burst_left = (int)(1 + esp_random() % BURST_MAX_TICKS);
        uint32_t freq = CRACKLE_MIN_HZ + esp_random() % (CRACKLE_MAX_HZ - CRACKLE_MIN_HZ + 1);
        buz_set(&s_radio, freq, duty);
    } else {
        buz_set(&s_radio, 0, 0);
    }
}

/*static void radio_tick(bool sound_on, uint8_t level)
{
    if (!sound_on) {
        radio_reset();
        buz_set(&s_radio, 0);
        return;
    }
    if (level == 0) {
        radio_reset();
        buz_set(&s_radio, RADIO_TONE_HZ);
        return;
    }

    // A burst in progress keeps its frequency until it ends. 
    if (s_in_burst) {
        if (s_burst_left > 0) s_burst_left--;
        if (s_burst_left > 0) return;
        s_in_burst = false;
        // Pure crackle has silent gaps between bursts; the blend has the steady tone instead. 
        s_gap_left = (level >= 100) ? (int)(1 + esp_random() % BURST_MAX_TICKS) : 0;
    }

    if (s_gap_left > 0) {
        s_gap_left--;
        buz_set(&s_radio, 0);
        return;
    }

    bool start_burst;
    if (level >= 100) {
        start_burst = true;
    } else {
        // Fraction of time in a burst should be about level/100. With an average burst of 2.5 ticks,
        // the chance to start one on any tick between bursts is f / ((1 - f) * 2.5). 
        float f = level / 100.0f;
        float q = f / ((1.0f - f) * 2.5f);
        if (q > 1.0f) q = 1.0f;
        float r = (float)(esp_random() & 0xFFFF) / 65536.0f;
        start_burst = (r < q);
    }

    if (start_burst) {
        s_in_burst = true;
        s_burst_left = (int)(1 + esp_random() % BURST_MAX_TICKS);
        uint32_t freq = CRACKLE_MIN_HZ + esp_random() % (CRACKLE_MAX_HZ - CRACKLE_MIN_HZ + 1);
        buz_set(&s_radio, freq);
    } else {
        buz_set(&s_radio, RADIO_TONE_HZ);
    }
}*/

/* =====================================================================
 * FX cues and alarm (section 8). Runs every 5 ms.
 * A pattern is a list of { frequency, duration } steps; frequency 0 is a rest.
 * A new cue interrupts the alarm, and the alarm starts again after the cue ends.
 * ===================================================================== 

typedef struct { uint16_t freq; uint16_t ms; } fx_step_t;

static const fx_step_t PAT_CREW_SENT[]   = { {1200, 60}, {1800, 90} };            /* two rising notes, short */
static const fx_step_t PAT_DENIED[]      = { {220, 140} };                        /* one low short blip */
static const fx_step_t PAT_FIRE_OUT[]    = { {900, 70}, {1200, 70}, {1600, 110} };/* three quick rising notes */
static const fx_step_t PAT_CREW_FAILED[] = { {600, 220}, {400, 320} };            /* two slow falling notes */
static const fx_step_t PAT_ALARM[]       = { {1000, 150}, {750, 150}, {0, 1200} };/* two-tone beep every 1.5 s */

typedef struct {
    const fx_step_t *pat;    /* NULL = not playing */
    uint8_t  n;
    uint8_t  idx;
    uint16_t left;           /* ticks left in the current step */
} player_t;

static player_t s_cue;
static player_t s_alarm_player;

static uint16_t ms_to_ticks(uint16_t ms)
{
    uint16_t t = ms / AUDIO_TICK_MS;
    return t ? t : 1;
}

static void player_start(player_t *p, const fx_step_t *pat, uint8_t n)
{
    p->pat = pat;
    p->n = n;
    p->idx = 0;
    p->left = ms_to_ticks(pat[0].ms);
}

/* Advance one tick. Returns true when the pattern has just finished. */
static bool player_step(player_t *p)
{
    if (p->left > 0) p->left--;
    if (p->left > 0) return false;
    p->idx++;
    if (p->idx >= p->n) return true;
    p->left = ms_to_ticks(p->pat[p->idx].ms);
    return false;
}

#define COUNT(a) ((uint8_t)(sizeof(a) / sizeof((a)[0])))

static void fx_start_cue(uint8_t id)
{
    switch (id) {
    case 1: player_start(&s_cue, PAT_CREW_SENT,   COUNT(PAT_CREW_SENT));   break;
    case 2: player_start(&s_cue, PAT_DENIED,      COUNT(PAT_DENIED));      break;
    case 3: player_start(&s_cue, PAT_FIRE_OUT,    COUNT(PAT_FIRE_OUT));    break;
    case 4: player_start(&s_cue, PAT_CREW_FAILED, COUNT(PAT_CREW_FAILED)); break;
    default: return;                       /* unknown cue ids are ignored */
    }
    s_alarm_player.pat = NULL;             /* a cue interrupts the alarm; it restarts after the cue */
}

static void fx_tick(bool sound_on, bool alarm_on, uint8_t new_cue)
{
    if (!sound_on) {
        s_cue.pat = NULL;
        s_alarm_player.pat = NULL;
        buz_set(&s_fx, 0, 0);
        return;
    }

    if (new_cue != 0) fx_start_cue(new_cue);

    if (s_cue.pat != NULL) {
        buz_set(&s_fx, s_cue.pat[s_cue.idx].freq, BUZ_DUTY_50);
        if (player_step(&s_cue)) s_cue.pat = NULL;
        return;
    }

    if (alarm_on) {
        if (s_alarm_player.pat == NULL) player_start(&s_alarm_player, PAT_ALARM, COUNT(PAT_ALARM));
        buz_set(&s_fx, s_alarm_player.pat[s_alarm_player.idx].freq, BUZ_DUTY_50);
        if (player_step(&s_alarm_player)) s_alarm_player.pat = NULL;   /* starts again next tick */
    } else {
        s_alarm_player.pat = NULL;
        buz_set(&s_fx, 0, 0);
    }
}

/* =====================================================================
 * Timers
 * ===================================================================== */

/* Every 20 ms: servo slewing and the LED bar. */
static void servo_led_tick(void *arg)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int8_t  wind   = s_wind;
    uint8_t n      = s_strength;
    bool    active = s_active;
    bool    disc   = s_disconnected;
    bool    test   = s_test_on;
    int8_t  twind  = s_test_wind;
    if (test && esp_timer_get_time() >= s_test_until_us) {
        s_test_on = false;
        test = false;
    }
    xSemaphoreGive(s_lock);

    /* Needle: test override, else centre when disconnected, else the game's wind.
     * While merely inactive the wind simply stops changing, so the needle holds. */
    servo_cal_t cal = config_get_servo_cal();
    int wind_now = test ? twind : (disc ? 0 : wind);
    int target = wind_to_us(wind_now, cal);

    if (s_pos_us < target) {
        s_pos_us += SLEW_STEP_US;
        if (s_pos_us > target) s_pos_us = target;
    } else if (s_pos_us > target) {
        s_pos_us -= SLEW_STEP_US;
        if (s_pos_us < target) s_pos_us = target;
    }
    if (s_pos_us != s_written_us) servo_write_us(s_pos_us);

    /* LED bar. */
    static int  blink_ticks;
    static bool blink_on;
    int lit;
    if (disc) {
        if (++blink_ticks >= BLINK_TICKS) {
            blink_ticks = 0;
            blink_on = !blink_on;
        }
        lit = blink_on ? NUM_LEDS : 0;
    } else {
        blink_ticks = 0;
        blink_on = false;
        lit = active ? n : 0;
    }
    for (int i = 0; i < NUM_LEDS; i++) {
        gpio_set_level(LED_PINS[i], i < lit);
    }
}

/* Every 5 ms: the two buzzers. */
static void audio_tick(void *arg)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool    sound_on = s_active && !s_disconnected;
    uint8_t level    = s_static;
    bool    alarm    = s_alarm;
    uint8_t cue      = s_pending_cue;
    s_pending_cue = 0;
    xSemaphoreGive(s_lock);

    radio_tick(sound_on, level);
    fx_tick(sound_on, alarm, cue);
}

/* =====================================================================
 * Public API
 * ===================================================================== */

esp_err_t outputs_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    if (s_lock == NULL) return ESP_ERR_NO_MEM;

    /* LED bar: plain outputs, all off. */
    uint64_t mask = 0;
    for (int i = 0; i < NUM_LEDS; i++) mask |= 1ULL << LED_PINS[i];
    gpio_config_t leds = { .pin_bit_mask = mask, .mode = GPIO_MODE_OUTPUT };
    esp_err_t err = gpio_config(&leds);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "gpio_config(leds) failed: %s", esp_err_to_name(err));
        return err;
    }
    for (int i = 0; i < NUM_LEDS; i++) gpio_set_level(LED_PINS[i], 0);

    /* LEDC timers: servo 50 Hz, and one timer per buzzer so each can change frequency alone. */
    ledc_timer_config_t servo_timer = {
        .speed_mode = LEDC_MODE, .duty_resolution = SERVO_RES_BITS, .timer_num = SERVO_TIMER,
        .freq_hz = 50, .clk_cfg = LEDC_AUTO_CLK,
    };
    ledc_timer_config_t radio_timer = {
        .speed_mode = LEDC_MODE, .duty_resolution = BUZ_RES_BITS, .timer_num = RADIO_TIMER,
        .freq_hz = RADIO_TONE_HZ, .clk_cfg = LEDC_AUTO_CLK,
    };
    ledc_timer_config_t fx_timer = {
        .speed_mode = LEDC_MODE, .duty_resolution = BUZ_RES_BITS, .timer_num = FX_TIMER,
        .freq_hz = 1000, .clk_cfg = LEDC_AUTO_CLK,
    };
    if ((err = ledc_timer_config(&servo_timer)) != ESP_OK ||
        (err = ledc_timer_config(&radio_timer)) != ESP_OK ||
        (err = ledc_timer_config(&fx_timer)) != ESP_OK) {
        ESP_LOGE(TAG, "ledc_timer_config failed: %s", esp_err_to_name(err));
        return err;
    }
    s_radio.freq = RADIO_TONE_HZ;
    s_fx.freq = 1000;

    ledc_channel_config_t servo_ch = {
        .gpio_num = PIN_SERVO, .speed_mode = LEDC_MODE, .channel = SERVO_CHANNEL,
        .timer_sel = SERVO_TIMER, .duty = 0, .hpoint = 0,
    };
    ledc_channel_config_t radio_ch = {
        .gpio_num = PIN_BUZ_RADIO, .speed_mode = LEDC_MODE, .channel = RADIO_CHANNEL,
        .timer_sel = RADIO_TIMER, .duty = 0, .hpoint = 0,
    };
    ledc_channel_config_t fx_ch = {
        .gpio_num = PIN_BUZ_FX, .speed_mode = LEDC_MODE, .channel = FX_CHANNEL,
        .timer_sel = FX_TIMER, .duty = 0, .hpoint = 0,
    };
    if ((err = ledc_channel_config(&servo_ch)) != ESP_OK ||
        (err = ledc_channel_config(&radio_ch)) != ESP_OK ||
        (err = ledc_channel_config(&fx_ch)) != ESP_OK) {
        ESP_LOGE(TAG, "ledc_channel_config failed: %s", esp_err_to_name(err));
        return err;
    }

    /* Start with the needle on the calibrated centre. */
    s_pos_us = config_get_servo_cal().centre_us;
    servo_write_us(s_pos_us);

    const esp_timer_create_args_t servo_args = { .callback = servo_led_tick, .name = "out_servo" };
    const esp_timer_create_args_t audio_args = { .callback = audio_tick,     .name = "out_audio" };
    if ((err = esp_timer_create(&servo_args, &s_servo_timer)) != ESP_OK ||
        (err = esp_timer_create(&audio_args, &s_audio_timer)) != ESP_OK ||
        (err = esp_timer_start_periodic(s_servo_timer, SERVO_TICK_MS * 1000)) != ESP_OK ||
        (err = esp_timer_start_periodic(s_audio_timer, AUDIO_TICK_MS * 1000)) != ESP_OK) {
        ESP_LOGE(TAG, "starting the output timers failed: %s", esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(TAG, "ready: servo GPIO%d, LEDs, RADIO buzzer GPIO%d, FX buzzer GPIO%d",
             PIN_SERVO, PIN_BUZ_RADIO, PIN_BUZ_FX);
    return ESP_OK;
}

/* The setters only record the value. The timers above do the work. */

void outputs_set_wind(int8_t wind)
{
    if (s_lock == NULL) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_wind = wind;
    xSemaphoreGive(s_lock);
}

void outputs_set_strength(uint8_t n)
{
    if (s_lock == NULL) return;
    if (n > NUM_LEDS) n = NUM_LEDS;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_strength = n;
    xSemaphoreGive(s_lock);
}

void outputs_set_static(uint8_t level)
{
    if (s_lock == NULL) return;
    if (level > 100) level = 100;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_static = level;
    xSemaphoreGive(s_lock);
}

void outputs_play_cue(uint8_t cue_id)
{
    if (s_lock == NULL) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_pending_cue = cue_id;
    xSemaphoreGive(s_lock);
}

void outputs_set_alarm(bool on)
{
    if (s_lock == NULL) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_alarm = on;
    xSemaphoreGive(s_lock);
}

void outputs_set_active(bool active)
{
    if (s_lock == NULL) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_active = active;
    xSemaphoreGive(s_lock);
}

void outputs_set_disconnected(bool on)
{
    if (s_lock == NULL) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_disconnected = on;
    xSemaphoreGive(s_lock);
}

/* Not in the original header: lets the calibration web page show the left, centre and right needle
 * positions even when no game is connected. The needle follows this wind value for 4 seconds
 * (re-send to keep it there), then returns to normal behaviour. */
void outputs_servo_test(int8_t wind)
{
    if (s_lock == NULL) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_test_on = true;
    s_test_wind = wind;
    s_test_until_us = esp_timer_get_time() + (int64_t)SERVO_TEST_MS * 1000;
    xSemaphoreGive(s_lock);
}
