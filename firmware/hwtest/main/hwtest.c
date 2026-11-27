/*
 * hwtest.c — throwaway wiring check for the Lookout controller (design doc, section 9, "sanity test").
 *
 * Uses the pin table from section 3. One loop, ticking every 50 ms:
 *   - prints the 3 raw pot values and the PAUSE button every 200 ms
 *   - chases the 5 strength LEDs (one lit at a time, left to right)
 *   - sweeps the servo slowly between 1000 and 2000 us
 *   - beeps the RADIO buzzer, then the FX buzzer, alternating every 1.5 s
 *   - reads the RC522 version register every 2 s (0x91/0x92 = genuine, 0x88/0x12 = clone,
 *     0x00 or 0xFF = not answering: check wiring and 3.3 V)
 *
 * This is NOT the real firmware: it polls in one task and has no ISRs, which is fine for a test.
 */
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_idf_version.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_adc/adc_oneshot.h"

static const char *TAG = "hwtest";

/* ---------- Pin table (design doc, section 3) ---------- */
#define PIN_PAUSE       4
#define PIN_SPI_SCK     5
#define PIN_SPI_MOSI    18
#define PIN_SPI_MISO    19
#define PIN_RC522_CS    14
#define PIN_RC522_RST   32
#define PIN_SERVO       27
#define PIN_BUZ_RADIO   13
#define PIN_BUZ_FX      21
static const int LED_PINS[5] = {25, 26, 33, 16, 17};   /* LED 1 (leftmost) .. LED 5 */

/* Pots on ADC1: GPIO34 = channel 6 (PAN), GPIO39 = channel 3 (RADIO), GPIO36 = channel 0 (ZOOM) */
#define ADC_CH_PAN      ADC_CHANNEL_6
#define ADC_CH_ZOOM     ADC_CHANNEL_0
#define ADC_CH_RADIO    ADC_CHANNEL_3

/* ADC_ATTEN_DB_12 replaced ADC_ATTEN_DB_11 (same thing, 0–3.3 V range) in ESP-IDF 5.2 */
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 2, 0)
#define POT_ATTEN ADC_ATTEN_DB_12
#else
#define POT_ATTEN ADC_ATTEN_DB_11
#endif

/* ---------- LEDC: servo on timer 0 (50 Hz), both buzzers on timer 1 (2 kHz) ---------- */
#define SERVO_TIMER     LEDC_TIMER_0
#define SERVO_CHANNEL   LEDC_CHANNEL_0
#define SERVO_RES_BITS  14                    /* 2^14 = 16384 steps per 20 ms period */
#define BUZ_TIMER       LEDC_TIMER_1
#define BUZ_CH_RADIO    LEDC_CHANNEL_1
#define BUZ_CH_FX       LEDC_CHANNEL_2
#define BUZ_RES_BITS    10                    /* 1024 steps; 512 = 50% duty = loudest square wave */

static adc_oneshot_unit_handle_t adc;
static spi_device_handle_t rc522;

/* Log a failed setup call. The test keeps going so the other parts can still be checked. */
static void check(const char *what, esp_err_t err)
{
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "%s failed: %s", what, esp_err_to_name(err));
    }
}

/* ---------- Setup ---------- */

static void setup_adc(void)
{
    adc_oneshot_unit_init_cfg_t unit_cfg = { .unit_id = ADC_UNIT_1 };
    check("adc unit", adc_oneshot_new_unit(&unit_cfg, &adc));

    adc_oneshot_chan_cfg_t ch_cfg = { .atten = POT_ATTEN, .bitwidth = ADC_BITWIDTH_12 };
    check("adc pan",   adc_oneshot_config_channel(adc, ADC_CH_PAN,   &ch_cfg));
    check("adc zoom",  adc_oneshot_config_channel(adc, ADC_CH_ZOOM,  &ch_cfg));
    check("adc radio", adc_oneshot_config_channel(adc, ADC_CH_RADIO, &ch_cfg));
}

static void setup_gpio(void)
{
    gpio_config_t btn = {
        .pin_bit_mask = 1ULL << PIN_PAUSE,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,     /* button to GND: reads 1 released, 0 pressed */
    };
    check("button", gpio_config(&btn));

    uint64_t mask = 0;
    for (int i = 0; i < 5; i++) {
        mask |= 1ULL << LED_PINS[i];
    }
    gpio_config_t leds = { .pin_bit_mask = mask, .mode = GPIO_MODE_OUTPUT };
    check("leds", gpio_config(&leds));
}

static void setup_ledc(void)
{
    ledc_timer_config_t servo_timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = SERVO_RES_BITS,
        .timer_num = SERVO_TIMER,
        .freq_hz = 50,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    check("servo timer", ledc_timer_config(&servo_timer));

    ledc_channel_config_t servo_ch = {
        .gpio_num = PIN_SERVO,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = SERVO_CHANNEL,
        .timer_sel = SERVO_TIMER,
        .duty = 0,
        .hpoint = 0,
    };
    check("servo channel", ledc_channel_config(&servo_ch));

    ledc_timer_config_t buz_timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = BUZ_RES_BITS,
        .timer_num = BUZ_TIMER,
        .freq_hz = 2000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    check("buzzer timer", ledc_timer_config(&buz_timer));

    ledc_channel_config_t radio_ch = {
        .gpio_num = PIN_BUZ_RADIO, .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = BUZ_CH_RADIO, .timer_sel = BUZ_TIMER, .duty = 0, .hpoint = 0,
    };
    check("radio buzzer", ledc_channel_config(&radio_ch));

    ledc_channel_config_t fx_ch = {
        .gpio_num = PIN_BUZ_FX, .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = BUZ_CH_FX, .timer_sel = BUZ_TIMER, .duty = 0, .hpoint = 0,
    };
    check("fx buzzer", ledc_channel_config(&fx_ch));
}

static void setup_rc522(void)
{
    /* Reset pin: pulse low, then hold high (high = reader running). */
    gpio_config_t rst = { .pin_bit_mask = 1ULL << PIN_RC522_RST, .mode = GPIO_MODE_OUTPUT };
    check("rc522 rst", gpio_config(&rst));
    gpio_set_level(PIN_RC522_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(PIN_RC522_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(50));

    spi_bus_config_t bus = {
        .sclk_io_num = PIN_SPI_SCK,
        .mosi_io_num = PIN_SPI_MOSI,
        .miso_io_num = PIN_SPI_MISO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
    };
    check("spi bus", spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_DISABLED));

    spi_device_interface_config_t dev = {
        .clock_speed_hz = 1000000,   /* 1 MHz: slow and safe for breadboard wires */
        .mode = 0,
        .spics_io_num = PIN_RC522_CS,
        .queue_size = 1,
    };
    check("spi device", spi_bus_add_device(SPI2_HOST, &dev, &rc522));
}

/* ---------- Helpers ---------- */

/* Servo pulse width in microseconds -> LEDC duty (period is 20 000 us). */
static void servo_write_us(uint32_t us)
{
    uint32_t duty = us * (1u << SERVO_RES_BITS) / 20000;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, SERVO_CHANNEL, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, SERVO_CHANNEL);
}

static void buzzer(ledc_channel_t ch, bool on)
{
    ledc_set_duty(LEDC_LOW_SPEED_MODE, ch, on ? (1u << (BUZ_RES_BITS - 1)) : 0);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, ch);
}

/* Read one RC522 register. Address byte for a read: 1 (read bit) | reg << 1 | 0. */
static uint8_t rc522_read_reg(uint8_t reg)
{
    uint8_t tx[2] = { (uint8_t)(0x80 | ((reg << 1) & 0x7E)), 0x00 };
    uint8_t rx[2] = { 0, 0 };
    spi_transaction_t t = { .length = 16, .tx_buffer = tx, .rx_buffer = rx };
    if (spi_device_polling_transmit(rc522, &t) != ESP_OK) {
        return 0x00;
    }
    return rx[1];    /* the register value comes back during the second byte */
}

static int read_pot(adc_channel_t ch)
{
    int value = -1;
    if (adc_oneshot_read(adc, ch, &value) != ESP_OK) {
        return -1;
    }
    return value;
}

/* ---------- Main loop ---------- */

void app_main(void)
{
    ESP_LOGI(TAG, "Lookout hardware test starting");
    setup_adc();
    setup_gpio();
    setup_ledc();
    setup_rc522();

    uint32_t tick = 0;              /* one tick = 50 ms */
    int servo_us = 1000;
    int servo_step = 25;            /* 25 us per tick: full sweep in 2 s */
    ledc_channel_t beeping = BUZ_CH_RADIO;

    while (1) {
        /* Pots and button, every 200 ms */
        if (tick % 4 == 0) {
            printf("PAN %4d  ZOOM %4d  RADIO %4d  PAUSE %s\n",
                   read_pot(ADC_CH_PAN), read_pot(ADC_CH_ZOOM), read_pot(ADC_CH_RADIO),
                   gpio_get_level(PIN_PAUSE) == 0 ? "PRESSED" : "-");
        }

        /* LED chase, one step every 300 ms */
        if (tick % 6 == 0) {
            int lit = (tick / 6) % 5;
            for (int i = 0; i < 5; i++) {
                gpio_set_level(LED_PINS[i], i == lit);
            }
        }

        /* Servo sweep between 1000 and 2000 us */
        servo_us += servo_step;
        if (servo_us >= 2000 || servo_us <= 1000) {
            servo_step = -servo_step;
        }
        servo_write_us(servo_us);

        /* Buzzers: 150 ms beep every 1.5 s, alternating RADIO and FX */
        if (tick % 30 == 0) {
            buzzer(beeping, true);
            printf("beep: %s buzzer\n", beeping == BUZ_CH_RADIO ? "RADIO (GPIO 13)" : "FX (GPIO 21)");
        } else if (tick % 30 == 3) {
            buzzer(beeping, false);
            beeping = (beeping == BUZ_CH_RADIO) ? BUZ_CH_FX : BUZ_CH_RADIO;
        }

        /* RC522 version register (0x37), every 2 s */
        if (tick % 40 == 0) {
            uint8_t v = rc522_read_reg(0x37);
            printf("RC522 version 0x%02X  %s\n", v,
                   (v == 0x00 || v == 0xFF) ? "<- NOT ANSWERING, check wiring/3.3 V" : "(ok)");
        }

        tick++;
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}
