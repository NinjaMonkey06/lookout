/*
 * rfid.c - Saad. RC522 reader over SPI, tap detection, card registry lookup (design doc, sections 6, 10).
 *
 * A minimal RC522 driver written on the ESP-IDF SPI master driver (as in Lab 6), so there is no
 * third-party library to learn or debug. Wiring (section 3): SCK 5, MOSI 18, MISO 19, SDA/CS 14, RST 32.
 *
 * One task polls every 100 ms. Each poll:
 *   1. checks the reader is alive (version register + a register read-back). If not: rfid_ok() goes
 *      false, an error is logged ONCE, and nothing is read, so there can be no fake taps. When the
 *      reader answers again it is re-initialised and rfid_ok() goes true.
 *   2. looks for a card: WUPA, anti-collision + select (one or two cascade levels), then HALT.
 *      Halting the card after every read and waking it with WUPA on the next poll is what lets us see
 *      a card that is HELD on the reader on every poll. (A card left selected would only answer once.)
 *   3. turns "card seen" into taps.
 *
 * A tap counts once: the same card must be absent for at least 300 ms before it counts again. A
 * different card counts immediately. Polling every 100 ms means one or two missed reads of a held
 * card (shorter than 300 ms) do not create a second tap.
 *
 * UID: 4-byte cards use the 4 bytes as they are (first byte = most significant). 7-byte cards use their
 * last 4 bytes. Unknown cards (not in the registry) are counted as taps with card type 255 and their UID
 * is logged, so it can be copied into the registry.
 */
#include <string.h>
#include "rfid.h"
#include "config.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"

static const char *TAG = "rfid";

/* ---------- Pins (section 3) ---------- */
#define PIN_SCK    5
#define PIN_MOSI   18
#define PIN_MISO   19
#define PIN_CS     14
#define PIN_RST    32

/* ---------- Timing ---------- */
#define POLL_MS            100
#define TAP_ABSENT_US      (300 * 1000)     /* same card must be gone this long before it counts again */
#define TRANSCEIVE_MAX_US  (36 * 1000)      /* give up waiting for a card's answer after 36 ms */
#define DEAD_POLLS         3                /* reader silent for this many polls in a row = rfid_ok false */

#define CARD_UNKNOWN       255

/* ---------- RC522 registers ---------- */
#define REG_COMMAND        0x01
#define REG_COM_IRQ        0x04
#define REG_ERROR          0x06
#define REG_FIFO_DATA      0x09
#define REG_FIFO_LEVEL     0x0A
#define REG_CONTROL        0x0C
#define REG_BIT_FRAMING    0x0D
#define REG_COLL           0x0E
#define REG_MODE           0x11
#define REG_TX_CONTROL     0x14
#define REG_TX_ASK         0x15
#define REG_MOD_WIDTH      0x24
#define REG_RF_CFG         0x26
#define REG_T_MODE         0x2A
#define REG_T_PRESCALER    0x2B
#define REG_T_RELOAD_H     0x2C
#define REG_T_RELOAD_L     0x2D
#define REG_VERSION        0x37

/* RC522 commands */
#define CMD_IDLE           0x00
#define CMD_TRANSCEIVE     0x0C
#define CMD_SOFT_RESET     0x0F

/* Card commands */
#define PICC_WUPA          0x52
#define PICC_HLTA          0x50
#define PICC_SEL_CL1       0x93
#define PICC_SEL_CL2       0x95
#define PICC_CASCADE_TAG   0x88

static spi_device_handle_t s_spi;

/* ---------- Shared with the getters (any task): guarded by s_lock ---------- */
static SemaphoreHandle_t s_lock;
static uint8_t  s_tap_count;
static uint8_t  s_last_card;
static uint32_t s_last_uid;
static bool     s_ok;

/* =====================================================================
 * RC522 register access
 * ===================================================================== */

static uint8_t reg_read(uint8_t reg)
{
    uint8_t tx[2] = { (uint8_t)(0x80 | ((reg << 1) & 0x7E)), 0x00 };
    uint8_t rx[2] = { 0, 0 };
    spi_transaction_t t = { .length = 16, .tx_buffer = tx, .rx_buffer = rx };
    if (spi_device_polling_transmit(s_spi, &t) != ESP_OK) return 0x00;
    return rx[1];
}

static void reg_write(uint8_t reg, uint8_t value)
{
    uint8_t tx[2] = { (uint8_t)((reg << 1) & 0x7E), value };
    spi_transaction_t t = { .length = 16, .tx_buffer = tx };
    spi_device_polling_transmit(s_spi, &t);
}

static void reg_set_bits(uint8_t reg, uint8_t mask)   { reg_write(reg, reg_read(reg) | mask); }
static void reg_clear_bits(uint8_t reg, uint8_t mask) { reg_write(reg, reg_read(reg) & (uint8_t)~mask); }

/* Several bytes into the FIFO in one SPI transaction (the address byte stays the FIFO register). */
static void fifo_write(const uint8_t *data, uint8_t len)
{
    uint8_t tx[1 + 16];
    if (len > 16) len = 16;
    tx[0] = (uint8_t)((REG_FIFO_DATA << 1) & 0x7E);
    memcpy(&tx[1], data, len);
    spi_transaction_t t = { .length = (size_t)(1 + len) * 8, .tx_buffer = tx };
    spi_device_polling_transmit(s_spi, &t);
}

/* =====================================================================
 * Chip start-up and health
 * ===================================================================== */

static void rc522_hard_reset(void)
{
    gpio_set_level(PIN_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(PIN_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(50));
}

static void rc522_init_regs(void)
{
    reg_write(REG_COMMAND, CMD_SOFT_RESET);
    vTaskDelay(pdMS_TO_TICKS(50));

    reg_write(REG_T_MODE, 0x80);        /* timer starts automatically at the end of a transmission */
    reg_write(REG_T_PRESCALER, 0xA9);   /* 25 us per timer tick */
    reg_write(REG_T_RELOAD_H, 0x03);
    reg_write(REG_T_RELOAD_L, 0xE8);    /* 1000 ticks = 25 ms answer timeout */
    reg_write(REG_TX_ASK, 0x40);        /* 100% ASK modulation */
    reg_write(REG_MODE, 0x3D);          /* CRC preset 0x6363 (ISO 14443-3 type A) */
    reg_write(REG_RF_CFG, 0x70);        /* maximum receiver gain: helps with breadboard wiring */

    if ((reg_read(REG_TX_CONTROL) & 0x03) != 0x03) {
        reg_set_bits(REG_TX_CONTROL, 0x03);          /* antenna on */
    }
}

/* Is a chip answering? Version register 0x00 or 0xFF means no, and a register that was just written
 * must read back the same value. Both together catch an unplugged reader or lost 3.3 V. */
static bool rc522_alive(uint8_t *version_out)
{
    uint8_t v = reg_read(REG_VERSION);
    if (version_out) *version_out = v;
    if (v == 0x00 || v == 0xFF) return false;
    reg_write(REG_MOD_WIDTH, 0x26);                  /* its default value, so harmless */
    return reg_read(REG_MOD_WIDTH) == 0x26;
}

/* =====================================================================
 * Talking to a card
 * ===================================================================== */

typedef enum { PICC_OK, PICC_TIMEOUT, PICC_ERROR } picc_status_t;

/* ISO 14443-3 CRC_A (checked against the known values 50 00 -> 57 CD and 08 -> B6 DD). */
static void crc_a(const uint8_t *data, int len, uint8_t out[2])
{
    uint16_t crc = 0x6363;
    for (int i = 0; i < len; i++) {
        uint8_t b = data[i] ^ (uint8_t)(crc & 0xFF);
        b = (uint8_t)(b ^ (b << 4));
        crc = (uint16_t)((crc >> 8) ^ ((uint16_t)b << 8) ^ ((uint16_t)b << 3) ^ ((uint16_t)b >> 4));
    }
    out[0] = (uint8_t)(crc & 0xFF);
    out[1] = (uint8_t)(crc >> 8);
}

/* Send tx_len bytes to the card and collect the answer.
 * rx_len: in = buffer size, out = number of bytes received. tx_last_bits: valid bits in the last
 * byte sent (0 = all 8; 7 for the WUPA short frame). */
static picc_status_t transceive(const uint8_t *tx, uint8_t tx_len, uint8_t tx_last_bits,
                                uint8_t *rx, uint8_t *rx_len, uint8_t *rx_last_bits)
{
    reg_write(REG_COMMAND, CMD_IDLE);
    reg_write(REG_COM_IRQ, 0x7F);                    /* clear all interrupt flags */
    reg_write(REG_FIFO_LEVEL, 0x80);                 /* flush the FIFO */
    fifo_write(tx, tx_len);
    reg_write(REG_BIT_FRAMING, tx_last_bits & 0x07);
    reg_write(REG_COMMAND, CMD_TRANSCEIVE);
    reg_set_bits(REG_BIT_FRAMING, 0x80);             /* StartSend */

    int64_t deadline = esp_timer_get_time() + TRANSCEIVE_MAX_US;
    for (;;) {
        uint8_t irq = reg_read(REG_COM_IRQ);
        if (irq & 0x30) break;                       /* RxIRq or IdleIRq: the answer is in */
        if (irq & 0x01) return PICC_TIMEOUT;         /* TimerIRq: the card did not answer */
        if (esp_timer_get_time() > deadline) return PICC_TIMEOUT;
    }

    if (reg_read(REG_ERROR) & 0x13) return PICC_ERROR;   /* buffer overflow, parity or protocol error */

    uint8_t n = reg_read(REG_FIFO_LEVEL);
    if (n > *rx_len) return PICC_ERROR;
    for (uint8_t i = 0; i < n; i++) rx[i] = reg_read(REG_FIFO_DATA);
    *rx_len = n;
    if (rx_last_bits) *rx_last_bits = reg_read(REG_CONTROL) & 0x07;
    return PICC_OK;
}

/* Wake a card: WUPA works on cards in IDLE and in HALT state. True if one answered. */
static bool picc_wake(void)
{
    reg_clear_bits(REG_COLL, 0x80);                  /* clear all bits received after a collision */
    uint8_t cmd = PICC_WUPA;
    uint8_t atqa[2];
    uint8_t n = sizeof atqa;
    uint8_t last = 0;
    return transceive(&cmd, 1, 7, atqa, &n, &last) == PICC_OK && n == 2 && last == 0;
}

/* One cascade level: anti-collision (get 4 UID bytes + check byte), then select. */
static bool picc_select_level(uint8_t sel, uint8_t uid4[4], uint8_t *sak)
{
    uint8_t tx[9];
    uint8_t rx[5];
    uint8_t n = sizeof rx;

    tx[0] = sel;
    tx[1] = 0x20;                                    /* NVB: only the two header bytes sent */
    if (transceive(tx, 2, 0, rx, &n, NULL) != PICC_OK || n != 5) return false;
    if ((uint8_t)(rx[0] ^ rx[1] ^ rx[2] ^ rx[3]) != rx[4]) return false;   /* check byte */

    tx[0] = sel;
    tx[1] = 0x70;                                    /* NVB: all 7 bytes follow */
    memcpy(&tx[2], rx, 5);
    crc_a(tx, 7, &tx[7]);
    uint8_t resp[3];
    n = sizeof resp;
    if (transceive(tx, 9, 0, resp, &n, NULL) != PICC_OK || n != 3) return false;

    memcpy(uid4, rx, 4);
    *sak = resp[0];
    return true;
}

/* Tell the card to halt. A halted card does not answer, so a timeout is the normal outcome. */
static void picc_halt(void)
{
    uint8_t tx[4] = { PICC_HLTA, 0x00, 0, 0 };
    crc_a(tx, 2, &tx[2]);
    uint8_t rx[1];
    uint8_t n = sizeof rx;
    transceive(tx, 4, 0, rx, &n, NULL);
}

/* Look for one card. Returns true and its UID if a card was read completely. */
static bool picc_read_uid(uint32_t *uid_out)
{
    if (!picc_wake()) return false;                  /* no card in the field (the normal case) */

    uint8_t u1[4], sak;
    if (!picc_select_level(PICC_SEL_CL1, u1, &sak)) return false;

    uint32_t uid;
    if (u1[0] == PICC_CASCADE_TAG) {
        /* 7-byte UID: first level gave 0x88 + 3 bytes, the second level gives the other 4. */
        uint8_t u2[4];
        if (!picc_select_level(PICC_SEL_CL2, u2, &sak)) return false;
        if (u2[0] == PICC_CASCADE_TAG) return false; /* 10-byte UIDs are not supported */
        uid = ((uint32_t)u2[0] << 24) | ((uint32_t)u2[1] << 16) | ((uint32_t)u2[2] << 8) | u2[3];
    } else {
        uid = ((uint32_t)u1[0] << 24) | ((uint32_t)u1[1] << 16) | ((uint32_t)u1[2] << 8) | u1[3];
    }

    picc_halt();                                     /* so the next WUPA finds it again */
    *uid_out = uid;
    return true;
}

/* =====================================================================
 * The polling task
 * ===================================================================== */

static void set_ok(bool ok)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_ok = ok;
    xSemaphoreGive(s_lock);
}

static void register_tap(uint32_t uid)
{
    uint8_t card = config_lookup_card(uid);
    if (card == CARD_UNKNOWN) {
        ESP_LOGW(TAG, "unknown card UID %08lX (register it on the web page, or add it to DEFAULT_CARDS in config.c)",
                 (unsigned long)uid);
    } else {
        ESP_LOGI(TAG, "tap: UID %08lX -> card type %u", (unsigned long)uid, card);
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_tap_count++;                                   /* uint8_t: wraps at 255 on its own */
    s_last_card = card;
    s_last_uid = uid;
    xSemaphoreGive(s_lock);
}

static void rfid_task(void *arg)
{
    bool     reader_ok = s_ok;          /* what we last told the rest of the system */
    int      silent_polls = 0;
    bool     have_card = false;         /* a card has been seen at least once */
    uint32_t last_uid_seen = 0;
    int64_t  last_seen_us = 0;
    TickType_t wake = xTaskGetTickCount();

    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(POLL_MS));

        uint8_t version = 0;
        if (!rc522_alive(&version)) {
            if (++silent_polls >= DEAD_POLLS && reader_ok) {
                reader_ok = false;
                set_ok(false);
                ESP_LOGE(TAG, "RC522 stopped answering (version 0x%02X): check its wiring and 3.3 V", version);
            }
            continue;                       /* no reading, so no fake taps */
        }

        if (!reader_ok) {
            /* The reader is back (or answered for the first time after a failed start): set it up again. */
            rc522_hard_reset();
            rc522_init_regs();
            reader_ok = true;
            set_ok(true);
            ESP_LOGI(TAG, "RC522 answering again (version 0x%02X)", version);
        }
        silent_polls = 0;

        uint32_t uid;
        if (!picc_read_uid(&uid)) continue;

        int64_t now = esp_timer_get_time();
        bool new_tap = !have_card || uid != last_uid_seen || (now - last_seen_us) >= TAP_ABSENT_US;
        have_card = true;
        last_uid_seen = uid;
        last_seen_us = now;                 /* still there: keeps a held card from counting again */
        if (new_tap) register_tap(uid);
    }
}

/* =====================================================================
 * Public API
 * ===================================================================== */

esp_err_t rfid_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    if (s_lock == NULL) return ESP_ERR_NO_MEM;

    gpio_config_t rst = { .pin_bit_mask = 1ULL << PIN_RST, .mode = GPIO_MODE_OUTPUT };
    esp_err_t err = gpio_config(&rst);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "gpio_config(RST) failed: %s", esp_err_to_name(err));
        return err;
    }

    spi_bus_config_t bus = {
        .sclk_io_num = PIN_SCK, .mosi_io_num = PIN_MOSI, .miso_io_num = PIN_MISO,
        .quadwp_io_num = -1, .quadhd_io_num = -1,
    };
    err = spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_DISABLED);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "spi_bus_initialize failed: %s", esp_err_to_name(err));
        return err;
    }
    spi_device_interface_config_t dev = {
        .clock_speed_hz = 1000000,          /* 1 MHz: slow and safe for breadboard wires */
        .mode = 0,
        .spics_io_num = PIN_CS,
        .queue_size = 1,
    };
    err = spi_bus_add_device(SPI2_HOST, &dev, &s_spi);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "spi_bus_add_device failed: %s", esp_err_to_name(err));
        return err;
    }

    rc522_hard_reset();
    rc522_init_regs();
    uint8_t version = 0;
    bool alive = rc522_alive(&version);
    s_ok = alive;

    if (xTaskCreate(rfid_task, "rfid", 4096, NULL, 4, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }

    if (!alive) {
        /* The task keeps running and will set everything up when the reader answers. */
        ESP_LOGE(TAG, "RC522 is not answering (version 0x%02X): check its wiring and 3.3 V", version);
        return ESP_ERR_NOT_FOUND;
    }
    ESP_LOGI(TAG, "RC522 ready (version 0x%02X), polling every %d ms", version, POLL_MS);
    return ESP_OK;
}

uint8_t rfid_get_tap_count(void)
{
    if (s_lock == NULL) return 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    uint8_t v = s_tap_count;
    xSemaphoreGive(s_lock);
    return v;
}

uint8_t rfid_get_last_card(void)
{
    if (s_lock == NULL) return 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    uint8_t v = s_last_card;
    xSemaphoreGive(s_lock);
    return v;
}

uint32_t rfid_get_last_uid(void)
{
    if (s_lock == NULL) return 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    uint32_t v = s_last_uid;
    xSemaphoreGive(s_lock);
    return v;
}

bool rfid_ok(void)
{
    if (s_lock == NULL) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool v = s_ok;
    xSemaphoreGive(s_lock);
    return v;
}
