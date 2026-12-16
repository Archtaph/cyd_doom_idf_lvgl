/*
 * File     : st7789.c
 * Platform : Classic ESP32 / ESP-IDF (GMT130-V1.0 240x240 ST7789 IPS)
 * Upstream : Daniel Fridman (Schermaiolo) — schermaiolo/cyd_doom_idf_lvgl
 *
 * ST7789 SPI/DMA display backend adapted for GMT130-V1.0 (240x240 IPS, CS-less)
 * on classic ESP32 VSPI (SPI3_HOST: SCLK=GPIO18, MOSI=GPIO23, DC=GPIO21,
 * RES=GPIO2, BLK=3V3).
 *
 * The driver owns the LCD SPI device and two DMA-capable line buffers. Pixel
 * conversion is performed while the alternate buffer can still be in flight,
 * overlapping CPU work with SPI transmission without a second framebuffer.
 */

#include "st7789.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "board_config.h"

#include "driver/gpio.h"
#include "driver/spi_master.h"

#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "st7789";
static bool s_initialized = false;

#define ST7789_DMA_LINES         8
#define ST7789_DMA_BUFFER_BYTES \
    (BOARD_LCD_WIDTH * ST7789_DMA_LINES * sizeof(uint16_t))

/* ST7789 commands used by this driver. */
#define ST7789_CMD_SWRESET       0x01
#define ST7789_CMD_SLPOUT        0x11
#define ST7789_CMD_NORON         0x13
#define ST7789_CMD_INVOFF        0x20
#define ST7789_CMD_INVON         0x21
#define ST7789_CMD_DISPON        0x29
#define ST7789_CMD_CASET         0x2A
#define ST7789_CMD_RASET         0x2B
#define ST7789_CMD_RAMWR         0x2C
#define ST7789_CMD_MADCTL        0x36
#define ST7789_CMD_COLMOD        0x3A
#define ST7789_CMD_RAMCTRL       0xB0

static spi_device_handle_t s_spi = NULL;

#define ST7789_DMA_BUFFER_COUNT  2

static uint8_t *s_dma_storage = NULL;
static uint16_t s_scale_colmap[BOARD_LCD_WIDTH];

static uint8_t *s_dma_buffers[ST7789_DMA_BUFFER_COUNT] = {
    NULL,
    NULL,
};

static spi_transaction_t s_dma_transactions[ST7789_DMA_BUFFER_COUNT];

static bool s_dma_in_flight[ST7789_DMA_BUFFER_COUNT] = {
    false,
    false,
};

static size_t s_dma_in_flight_count = 0;

/* Runtime helpers for optional GPIOs (GPIO_NUM_NC is an enum, not a macro). */
static inline bool st7789_has_cs(void)
{
    return BOARD_LCD_PIN_CS != GPIO_NUM_NC;
}

static inline bool st7789_has_rst(void)
{
    return BOARD_LCD_PIN_RST != GPIO_NUM_NC;
}

static inline bool st7789_has_bl(void)
{
    return BOARD_LCD_PIN_BL != GPIO_NUM_NC;
}

static inline uint64_t st7789_gpio_bit(gpio_num_t pin)
{
    if (pin < 0 || (int)pin >= 64) {
        return 0ULL;
    }
    return 1ULL << ((unsigned)pin & 63U);
}

static inline uint16_t st7789_rgb565_to_wire(uint16_t color_rgb565)
{
    return (uint16_t)((color_rgb565 >> 8) | (color_rgb565 << 8));
}

/* -------------------------------------------------------------------------- */
/* Minimal 5x7 ASCII bitmap font (0x20..0x7E) for standalone error screens    */
/* -------------------------------------------------------------------------- */

static const uint8_t s_font5x7[95][5] = {
    { 0x00, 0x00, 0x00, 0x00, 0x00 }, /* 0x20 ' ' */
    { 0x00, 0x00, 0x5F, 0x00, 0x00 }, /* 0x21 '!' */
    { 0x00, 0x07, 0x00, 0x07, 0x00 }, /* 0x22 '"' */
    { 0x14, 0x7F, 0x14, 0x7F, 0x14 }, /* 0x23 '#' */
    { 0x24, 0x2A, 0x7F, 0x2A, 0x12 }, /* 0x24 '$' */
    { 0x23, 0x13, 0x08, 0x64, 0x62 }, /* 0x25 '%' */
    { 0x36, 0x49, 0x55, 0x22, 0x50 }, /* 0x26 '&' */
    { 0x00, 0x05, 0x03, 0x00, 0x00 }, /* 0x27 ''' */
    { 0x00, 0x1C, 0x22, 0x41, 0x00 }, /* 0x28 '(' */
    { 0x00, 0x41, 0x22, 0x1C, 0x00 }, /* 0x29 ')' */
    { 0x14, 0x08, 0x3E, 0x08, 0x14 }, /* 0x2A '*' */
    { 0x08, 0x08, 0x3E, 0x08, 0x08 }, /* 0x2B '+' */
    { 0x00, 0x50, 0x30, 0x00, 0x00 }, /* 0x2C ',' */
    { 0x08, 0x08, 0x08, 0x08, 0x08 }, /* 0x2D '-' */
    { 0x00, 0x60, 0x60, 0x00, 0x00 }, /* 0x2E '.' */
    { 0x20, 0x10, 0x08, 0x04, 0x02 }, /* 0x2F '/' */
    { 0x3E, 0x51, 0x49, 0x45, 0x3E }, /* 0x30 '0' */
    { 0x00, 0x42, 0x7F, 0x40, 0x00 }, /* 0x31 '1' */
    { 0x42, 0x61, 0x51, 0x49, 0x46 }, /* 0x32 '2' */
    { 0x21, 0x41, 0x45, 0x4B, 0x31 }, /* 0x33 '3' */
    { 0x18, 0x14, 0x12, 0x7F, 0x10 }, /* 0x34 '4' */
    { 0x27, 0x45, 0x45, 0x45, 0x39 }, /* 0x35 '5' */
    { 0x3C, 0x4A, 0x49, 0x49, 0x30 }, /* 0x36 '6' */
    { 0x01, 0x71, 0x09, 0x05, 0x03 }, /* 0x37 '7' */
    { 0x36, 0x49, 0x49, 0x49, 0x36 }, /* 0x38 '8' */
    { 0x06, 0x49, 0x49, 0x29, 0x1E }, /* 0x39 '9' */
    { 0x00, 0x36, 0x36, 0x00, 0x00 }, /* 0x3A ':' */
    { 0x00, 0x56, 0x36, 0x00, 0x00 }, /* 0x3B ';' */
    { 0x08, 0x14, 0x22, 0x41, 0x00 }, /* 0x3C '<' */
    { 0x14, 0x14, 0x14, 0x14, 0x14 }, /* 0x3D '=' */
    { 0x00, 0x41, 0x22, 0x14, 0x08 }, /* 0x3E '>' */
    { 0x02, 0x01, 0x51, 0x09, 0x06 }, /* 0x3F '?' */
    { 0x32, 0x49, 0x79, 0x41, 0x3E }, /* 0x40 '@' */
    { 0x7E, 0x11, 0x11, 0x11, 0x7E }, /* 0x41 'A' */
    { 0x7F, 0x49, 0x49, 0x49, 0x36 }, /* 0x42 'B' */
    { 0x3E, 0x41, 0x41, 0x41, 0x22 }, /* 0x43 'C' */
    { 0x7F, 0x41, 0x41, 0x22, 0x1C }, /* 0x44 'D' */
    { 0x7F, 0x49, 0x49, 0x49, 0x41 }, /* 0x45 'E' */
    { 0x7F, 0x09, 0x09, 0x09, 0x01 }, /* 0x46 'F' */
    { 0x3E, 0x41, 0x49, 0x49, 0x7A }, /* 0x47 'G' */
    { 0x7F, 0x08, 0x08, 0x08, 0x7F }, /* 0x48 'H' */
    { 0x00, 0x41, 0x7F, 0x41, 0x00 }, /* 0x49 'I' */
    { 0x20, 0x40, 0x41, 0x3F, 0x01 }, /* 0x4A 'J' */
    { 0x7F, 0x08, 0x14, 0x22, 0x41 }, /* 0x4B 'K' */
    { 0x7F, 0x40, 0x40, 0x40, 0x40 }, /* 0x4C 'L' */
    { 0x7F, 0x02, 0x0C, 0x02, 0x7F }, /* 0x4D 'M' */
    { 0x7F, 0x04, 0x08, 0x10, 0x7F }, /* 0x4E 'N' */
    { 0x3E, 0x41, 0x41, 0x41, 0x3E }, /* 0x4F 'O' */
    { 0x7F, 0x09, 0x09, 0x09, 0x06 }, /* 0x50 'P' */
    { 0x3E, 0x41, 0x51, 0x21, 0x5E }, /* 0x51 'Q' */
    { 0x7F, 0x09, 0x19, 0x29, 0x46 }, /* 0x52 'R' */
    { 0x46, 0x49, 0x49, 0x49, 0x31 }, /* 0x53 'S' */
    { 0x01, 0x01, 0x7F, 0x01, 0x01 }, /* 0x54 'T' */
    { 0x3F, 0x40, 0x40, 0x40, 0x3F }, /* 0x55 'U' */
    { 0x1F, 0x20, 0x40, 0x20, 0x1F }, /* 0x56 'V' */
    { 0x3F, 0x40, 0x38, 0x40, 0x3F }, /* 0x57 'W' */
    { 0x63, 0x14, 0x08, 0x14, 0x63 }, /* 0x58 'X' */
    { 0x07, 0x08, 0x70, 0x08, 0x07 }, /* 0x59 'Y' */
    { 0x61, 0x51, 0x49, 0x45, 0x43 }, /* 0x5A 'Z' */
    { 0x00, 0x7F, 0x41, 0x41, 0x00 }, /* 0x5B '[' */
    { 0x02, 0x04, 0x08, 0x10, 0x20 }, /* 0x5C '\' */
    { 0x00, 0x41, 0x41, 0x7F, 0x00 }, /* 0x5D ']' */
    { 0x04, 0x02, 0x01, 0x02, 0x04 }, /* 0x5E '^' */
    { 0x40, 0x40, 0x40, 0x40, 0x40 }, /* 0x5F '_' */
    { 0x00, 0x01, 0x02, 0x04, 0x00 }, /* 0x60 '`' */
    { 0x20, 0x54, 0x54, 0x54, 0x78 }, /* 0x61 'a' */
    { 0x7F, 0x48, 0x44, 0x44, 0x38 }, /* 0x62 'b' */
    { 0x38, 0x44, 0x44, 0x44, 0x20 }, /* 0x63 'c' */
    { 0x38, 0x44, 0x44, 0x48, 0x7F }, /* 0x64 'd' */
    { 0x38, 0x54, 0x54, 0x54, 0x18 }, /* 0x65 'e' */
    { 0x08, 0x7E, 0x09, 0x01, 0x02 }, /* 0x66 'f' */
    { 0x0C, 0x52, 0x52, 0x52, 0x3E }, /* 0x67 'g' */
    { 0x7F, 0x08, 0x04, 0x04, 0x78 }, /* 0x68 'h' */
    { 0x00, 0x44, 0x7D, 0x40, 0x00 }, /* 0x69 'i' */
    { 0x20, 0x40, 0x44, 0x3D, 0x00 }, /* 0x6A 'j' */
    { 0x7F, 0x10, 0x28, 0x44, 0x00 }, /* 0x6B 'k' */
    { 0x00, 0x41, 0x7F, 0x40, 0x00 }, /* 0x6C 'l' */
    { 0x7C, 0x04, 0x18, 0x04, 0x78 }, /* 0x6D 'm' */
    { 0x7C, 0x08, 0x04, 0x04, 0x78 }, /* 0x6E 'n' */
    { 0x38, 0x44, 0x44, 0x44, 0x38 }, /* 0x6F 'o' */
    { 0x7C, 0x14, 0x14, 0x14, 0x08 }, /* 0x70 'p' */
    { 0x08, 0x14, 0x14, 0x18, 0x7C }, /* 0x71 'q' */
    { 0x7C, 0x08, 0x04, 0x04, 0x08 }, /* 0x72 'r' */
    { 0x48, 0x54, 0x54, 0x54, 0x20 }, /* 0x73 's' */
    { 0x04, 0x3F, 0x44, 0x40, 0x20 }, /* 0x74 't' */
    { 0x3C, 0x40, 0x40, 0x20, 0x7C }, /* 0x75 'u' */
    { 0x1C, 0x20, 0x40, 0x20, 0x1C }, /* 0x76 'v' */
    { 0x3C, 0x40, 0x30, 0x40, 0x3C }, /* 0x77 'w' */
    { 0x44, 0x28, 0x10, 0x28, 0x44 }, /* 0x78 'x' */
    { 0x0C, 0x50, 0x50, 0x50, 0x3C }, /* 0x79 'y' */
    { 0x44, 0x64, 0x54, 0x4C, 0x44 }, /* 0x7A 'z' */
    { 0x00, 0x08, 0x36, 0x41, 0x00 }, /* 0x7B '{' */
    { 0x00, 0x00, 0x7F, 0x00, 0x00 }, /* 0x7C '|' */
    { 0x00, 0x41, 0x36, 0x08, 0x00 }, /* 0x7D '}' */
    { 0x10, 0x08, 0x08, 0x10, 0x08 }, /* 0x7E '~' */
};

/* Queue one driver-owned DMA buffer and record which ping-pong slot is in flight. */
static esp_err_t st7789_dma_queue_buffer(
    size_t buffer_index,
    size_t len,
    bool keep_cs)
{
    if (buffer_index >= ST7789_DMA_BUFFER_COUNT ||
        len == 0 ||
        len > ST7789_DMA_BUFFER_BYTES) {

        return ESP_ERR_INVALID_ARG;
    }

    if (s_dma_in_flight[buffer_index]) {
        ESP_LOGE(
            TAG,
            "DMA buffer %u queued while still owned by DMA",
            (unsigned)buffer_index);

        return ESP_ERR_INVALID_STATE;
    }

    gpio_set_level(BOARD_LCD_PIN_DC, 1);

    spi_transaction_t *transaction = &s_dma_transactions[buffer_index];

    memset(transaction, 0, sizeof(*transaction));

    transaction->length = len * 8;
    transaction->tx_buffer = s_dma_buffers[buffer_index];

    if (keep_cs && st7789_has_cs()) {
        transaction->flags |= SPI_TRANS_CS_KEEP_ACTIVE;
    }

    esp_err_t err =
        spi_device_queue_trans(
            s_spi,
            transaction,
            portMAX_DELAY);

    if (err == ESP_OK) {
        s_dma_in_flight[buffer_index] = true;
        s_dma_in_flight_count++;
    }

    return err;
}

/* Wait for the oldest queued LCD DMA transaction to finish. */
static esp_err_t st7789_dma_wait_one(void)
{
    if (s_dma_in_flight_count == 0) {
        return ESP_ERR_INVALID_STATE;
    }

    spi_transaction_t *completed = NULL;

    esp_err_t err =
        spi_device_get_trans_result(
            s_spi,
            &completed,
            portMAX_DELAY);

    if (err != ESP_OK) {
        return err;
    }

    for (size_t i = 0; i < ST7789_DMA_BUFFER_COUNT; i++) {
        if (completed == &s_dma_transactions[i]) {
            if (!s_dma_in_flight[i]) {
                ESP_LOGE(
                    TAG,
                    "completion for buffer %u not marked in flight",
                    (unsigned)i);

                return ESP_ERR_INVALID_STATE;
            }

            s_dma_in_flight[i] = false;
            s_dma_in_flight_count--;
            return ESP_OK;
        }
    }

    ESP_LOGE(TAG, "unknown SPI transaction returned");
    return ESP_ERR_INVALID_STATE;
}

/* Ensure a specific DMA ping-pong buffer is no longer owned by SPI before reusing it. */
static esp_err_t st7789_dma_wait_buffer(size_t buffer_index)
{
    if (buffer_index >= ST7789_DMA_BUFFER_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }

    while (s_dma_in_flight[buffer_index]) {
        ESP_RETURN_ON_ERROR(
            st7789_dma_wait_one(),
            TAG,
            "DMA completion wait failed");
    }

    return ESP_OK;
}

/* Wait until all queued LCD DMA transactions have completed. */
static esp_err_t st7789_dma_drain(void)
{
    while (s_dma_in_flight_count > 0) {
        ESP_RETURN_ON_ERROR(
            st7789_dma_wait_one(),
            TAG,
            "DMA drain failed");
    }

    return ESP_OK;
}

/*
 * Send one SPI transaction.
 *
 * dc_level:
 *   false -> command
 *   true  -> data
 */
static esp_err_t st7789_tx(
    const void *data,
    size_t len,
    bool dc_level,
    bool keep_cs)
{
    if (data == NULL || len == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    gpio_set_level(BOARD_LCD_PIN_DC, dc_level ? 1 : 0);

    spi_transaction_t transaction = {
        .length = len * 8,
        .flags = (keep_cs && st7789_has_cs())
            ? SPI_TRANS_CS_KEEP_ACTIVE
            : 0,
    };

    /* Small controller transfers fit in spi_transaction_t::tx_data. */
    if (len <= sizeof(transaction.tx_data)) {
        memcpy(transaction.tx_data, data, len);
        transaction.flags |= SPI_TRANS_USE_TXDATA;
    }
    else {
        transaction.tx_buffer = data;
    }

    return spi_device_polling_transmit(s_spi, &transaction);
}

/* Send one command byte to the ST7789 controller. */
static esp_err_t st7789_command(uint8_t command)
{
    return st7789_tx(&command, sizeof(command), false, false);
}

/* Send one ST7789 command followed by its data payload. */
static esp_err_t st7789_command_data(
    uint8_t command,
    const uint8_t *data,
    size_t len)
{
    ESP_RETURN_ON_ERROR(
        st7789_command(command),
        TAG,
        "command 0x%02X failed",
        command);

    if (len == 0) {
        return ESP_OK;
    }

    return st7789_tx(data, len, true, false);
}

/* Program the ST7789 column/row address window (with panel GRAM offset). */
static esp_err_t st7789_set_window(
    int x0,
    int y0,
    int x1,
    int y1)
{
    const int wx0 = x0 + BOARD_LCD_X_OFFSET;
    const int wy0 = y0 + BOARD_LCD_Y_OFFSET;
    const int wx1 = x1 + BOARD_LCD_X_OFFSET;
    const int wy1 = y1 + BOARD_LCD_Y_OFFSET;

    uint8_t column_data[4] = {
        (uint8_t)((wx0 >> 8) & 0xFF),
        (uint8_t)(wx0 & 0xFF),
        (uint8_t)((wx1 >> 8) & 0xFF),
        (uint8_t)(wx1 & 0xFF),
    };

    uint8_t row_data[4] = {
        (uint8_t)((wy0 >> 8) & 0xFF),
        (uint8_t)(wy0 & 0xFF),
        (uint8_t)((wy1 >> 8) & 0xFF),
        (uint8_t)(wy1 & 0xFF),
    };

    ESP_RETURN_ON_ERROR(
        st7789_command_data(ST7789_CMD_CASET, column_data, sizeof(column_data)),
        TAG,
        "CASET failed");

    ESP_RETURN_ON_ERROR(
        st7789_command_data(ST7789_CMD_RASET, row_data, sizeof(row_data)),
        TAG,
        "RASET failed");

    return ESP_OK;
}

/*
 * Reset and program ST7789 controller registers for GMT130-V1.0 (240x240 IPS).
 *
 * Performing hardware reset AFTER spi_bus_initialize() guarantees that any
 * pin glitch during SPI setup is cleared and the CS-less ST7789 shift register
 * starts cleanly synchronized at bit 0.
 */
static esp_err_t st7789_program_panel_state(void)
{
    if (st7789_has_rst()) {
        gpio_set_level(BOARD_LCD_PIN_RST, 1);
        vTaskDelay(pdMS_TO_TICKS(10));
        gpio_set_level(BOARD_LCD_PIN_RST, 0);
        vTaskDelay(pdMS_TO_TICKS(20));
        gpio_set_level(BOARD_LCD_PIN_RST, 1);
        vTaskDelay(pdMS_TO_TICKS(120));
    }

    ESP_RETURN_ON_ERROR(
        st7789_command(ST7789_CMD_SWRESET),
        TAG,
        "software reset failed");

    vTaskDelay(pdMS_TO_TICKS(150));

    ESP_RETURN_ON_ERROR(
        st7789_command(ST7789_CMD_SLPOUT),
        TAG,
        "sleep-out failed");

    vTaskDelay(pdMS_TO_TICKS(120));

    /* RGB565 / 16 bits per pixel. */
    const uint8_t colmod = 0x55;

    ESP_RETURN_ON_ERROR(
        st7789_command_data(ST7789_CMD_COLMOD, &colmod, sizeof(colmod)),
        TAG,
        "COLMOD failed");

    const uint8_t madctl = (uint8_t)BOARD_LCD_MADCTL;

    ESP_RETURN_ON_ERROR(
        st7789_command_data(ST7789_CMD_MADCTL, &madctl, sizeof(madctl)),
        TAG,
        "MADCTL failed");

    /* Big-endian RAM interface configuration used by this SPI path. */
    const uint8_t ramctrl[2] = { 0x00, 0xF0 };

    ESP_RETURN_ON_ERROR(
        st7789_command_data(ST7789_CMD_RAMCTRL, ramctrl, sizeof(ramctrl)),
        TAG,
        "RAMCTRL failed");

    /* IPS panels (GMT130-V1.0) require INVON (0x21) for normal colors. */
    ESP_RETURN_ON_ERROR(
        st7789_command(BOARD_LCD_INVERT_COLORS ? ST7789_CMD_INVON : ST7789_CMD_INVOFF),
        TAG,
        "inversion setting failed");

    ESP_RETURN_ON_ERROR(
        st7789_command(ST7789_CMD_NORON),
        TAG,
        "normal-display-mode failed");

    vTaskDelay(pdMS_TO_TICKS(10));

    ESP_RETURN_ON_ERROR(
        st7789_command(ST7789_CMD_DISPON),
        TAG,
        "display-on failed");

    vTaskDelay(pdMS_TO_TICKS(20));

    return ESP_OK;
}

/* Initialize LCD GPIO, VSPI, DMA buffers, and the ST7789 controller state. */
esp_err_t st7789_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }

    ESP_LOGI(
        TAG,
        "initializing ST7789 (%dx%d): host=%d MOSI=%d SCLK=%d CS=%d DC=%d RST=%d BL=%d mode=%d",
        BOARD_LCD_WIDTH,
        BOARD_LCD_HEIGHT,
        (int)BOARD_LCD_SPI_HOST,
        (int)BOARD_LCD_PIN_MOSI,
        (int)BOARD_LCD_PIN_SCLK,
        (int)BOARD_LCD_PIN_CS,
        (int)BOARD_LCD_PIN_DC,
        (int)BOARD_LCD_PIN_RST,
        (int)BOARD_LCD_PIN_BL,
        BOARD_LCD_SPI_MODE);

    uint64_t pin_mask =
        st7789_gpio_bit(BOARD_LCD_PIN_DC) |
        st7789_gpio_bit(BOARD_LCD_PIN_RST) |
        st7789_gpio_bit(BOARD_LCD_PIN_BL);

    gpio_config_t io_cfg = {
        .pin_bit_mask = pin_mask,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };

    ESP_RETURN_ON_ERROR(
        gpio_config(&io_cfg),
        TAG,
        "GPIO configuration failed");

    if (st7789_has_bl()) {
        gpio_set_level(BOARD_LCD_PIN_BL, 0);
    }
    if (st7789_has_rst()) {
        gpio_set_level(BOARD_LCD_PIN_RST, 1);
    }
    gpio_set_level(BOARD_LCD_PIN_DC, 1);

    spi_bus_config_t bus_config = {
        .mosi_io_num = BOARD_LCD_PIN_MOSI,
        .miso_io_num = -1,
        .sclk_io_num = BOARD_LCD_PIN_SCLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .data4_io_num = -1,
        .data5_io_num = -1,
        .data6_io_num = -1,
        .data7_io_num = -1,
        .max_transfer_sz = ST7789_DMA_BUFFER_BYTES,
    };

    ESP_RETURN_ON_ERROR(
        spi_bus_initialize(
            BOARD_LCD_SPI_HOST,
            &bus_config,
            SPI_DMA_CH_AUTO),
        TAG,
        "SPI bus initialization failed");

    const size_t dma_storage_bytes =
        ST7789_DMA_BUFFER_BYTES * ST7789_DMA_BUFFER_COUNT;

    s_dma_storage = heap_caps_malloc(
        dma_storage_bytes,
        MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);

    if (s_dma_storage == NULL) {
        ESP_LOGE(
            TAG,
            "failed to allocate %u-byte DMA storage",
            (unsigned)dma_storage_bytes);
        (void)spi_bus_free(BOARD_LCD_SPI_HOST);
        return ESP_ERR_NO_MEM;
    }

    s_dma_buffers[0] = s_dma_storage;
    s_dma_buffers[1] = s_dma_storage + ST7789_DMA_BUFFER_BYTES;

    spi_device_interface_config_t device_config = {
        .clock_speed_hz = BOARD_LCD_SPI_CLOCK_HZ,
        .mode = BOARD_LCD_SPI_MODE,
        .spics_io_num = (int)BOARD_LCD_PIN_CS,
        .queue_size = ST7789_DMA_BUFFER_COUNT,
    };

    esp_err_t err = spi_bus_add_device(
        BOARD_LCD_SPI_HOST,
        &device_config,
        &s_spi);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "failed to add ST7789 SPI device: %s", esp_err_to_name(err));
        heap_caps_free(s_dma_storage);
        s_dma_storage = NULL;
        s_dma_buffers[0] = NULL;
        s_dma_buffers[1] = NULL;
        (void)spi_bus_free(BOARD_LCD_SPI_HOST);
        return err;
    }

    err = st7789_program_panel_state();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "panel configuration failed: %s", esp_err_to_name(err));
        (void)spi_bus_remove_device(s_spi);
        s_spi = NULL;
        heap_caps_free(s_dma_storage);
        s_dma_storage = NULL;
        s_dma_buffers[0] = NULL;
        s_dma_buffers[1] = NULL;
        (void)spi_bus_free(BOARD_LCD_SPI_HOST);
        return err;
    }

    if (st7789_has_bl()) {
        gpio_set_level(BOARD_LCD_PIN_BL, 1);
    }

    ESP_LOGI(
        TAG,
        "ST7789 initialized at %d MHz, SPI mode %d, async DMA, buffers=%u, chunk=%u bytes",
        BOARD_LCD_SPI_CLOCK_HZ / 1000000,
        BOARD_LCD_SPI_MODE,
        (unsigned)ST7789_DMA_BUFFER_COUNT,
        (unsigned)ST7789_DMA_BUFFER_BYTES);

    s_initialized = true;
    return ESP_OK;
}

bool st7789_is_initialized(void)
{
    return s_initialized;
}

/* Drain outstanding transfers and release LCD SPI/DMA resources cleanly. */
esp_err_t st7789_deinit(void)
{
    if (!s_initialized) {
        return ESP_OK;
    }

    ESP_LOGI(TAG, "deinitializing ST7789");

    if (s_dma_in_flight_count > 0) {
        ESP_RETURN_ON_ERROR(
            st7789_dma_drain(),
            TAG,
            "failed to drain DMA during display deinit");
    }

    if (st7789_has_bl()) {
        gpio_set_level(BOARD_LCD_PIN_BL, 0);
    }

    if (s_spi != NULL) {
        ESP_RETURN_ON_ERROR(
            spi_bus_remove_device(s_spi),
            TAG,
            "failed to remove ST7789 SPI device");
        s_spi = NULL;
    }

    ESP_RETURN_ON_ERROR(
        spi_bus_free(BOARD_LCD_SPI_HOST),
        TAG,
        "failed to free ST7789 SPI bus");

    if (s_dma_storage != NULL) {
        heap_caps_free(s_dma_storage);
        s_dma_storage = NULL;
    }

    s_dma_buffers[0] = NULL;
    s_dma_buffers[1] = NULL;
    memset(s_dma_transactions, 0, sizeof(s_dma_transactions));
    s_dma_in_flight[0] = false;
    s_dma_in_flight[1] = false;
    s_dma_in_flight_count = 0;
    s_initialized = false;

    return ESP_OK;
}

/* Scale indexed source pixels directly into DMA chunks without allocating an RGB565 framebuffer. */
esp_err_t st7789_blit_indexed8_scaled(
    int x,
    int y,
    int dst_width,
    int dst_height,
    const uint8_t *src,
    int src_width,
    int src_height,
    size_t stride,
    const uint16_t palette_wire[256],
    bool mirror_x)
{
    if (src == NULL ||
        palette_wire == NULL ||
        src_width <= 0 ||
        src_height <= 0 ||
        dst_width <= 0 ||
        dst_height <= 0) {

        return ESP_ERR_INVALID_ARG;
    }

    if (stride < (size_t)src_width) {
        return ESP_ERR_INVALID_ARG;
    }

    if (dst_width > BOARD_LCD_WIDTH ||
        x < 0 ||
        y < 0 ||
        x + dst_width > BOARD_LCD_WIDTH ||
        y + dst_height > BOARD_LCD_HEIGHT) {

        return ESP_ERR_INVALID_ARG;
    }

    if (s_dma_storage == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    const bool direct_x = (dst_width == src_width) && !mirror_x;

    if (!direct_x) {
        for (int dst_x = 0; dst_x < dst_width; dst_x++) {
            const uint16_t mapped_x = (uint16_t)(
                ((uint32_t)dst_x * (uint32_t)src_width) /
                (uint32_t)dst_width);

            s_scale_colmap[dst_x] =
                mirror_x
                ? (uint16_t)(src_width - 1 - mapped_x)
                : mapped_x;
        }
    }

    ESP_RETURN_ON_ERROR(
        st7789_set_window(
            x,
            y,
            x + dst_width - 1,
            y + dst_height - 1),
        TAG,
        "scaled indexed blit set-window failed");

    ESP_RETURN_ON_ERROR(
        spi_device_acquire_bus(s_spi, portMAX_DELAY),
        TAG,
        "scaled indexed blit acquire failed");

    uint8_t ramwr = ST7789_CMD_RAMWR;

    esp_err_t err = st7789_tx(&ramwr, sizeof(ramwr), false, true);
    if (err != ESP_OK) {
        spi_device_release_bus(s_spi);
        return err;
    }

    size_t output_y = 0;
    size_t buffer_index = 0;

    while (output_y < (size_t)dst_height) {
        err = st7789_dma_wait_buffer(buffer_index);
        if (err != ESP_OK) {
            spi_device_release_bus(s_spi);
            return err;
        }

        size_t rows = (size_t)dst_height - output_y;
        if (rows > ST7789_DMA_LINES) {
            rows = ST7789_DMA_LINES;
        }

        uint16_t *dst = (uint16_t *)s_dma_buffers[buffer_index];
        size_t dst_index = 0;

        for (size_t row = 0; row < rows; row++) {
            const size_t dst_y = output_y + row;
            const size_t src_y =
                (dst_height == src_height)
                ? dst_y
                : ((dst_y * (size_t)src_height) / (size_t)dst_height);

            const uint8_t *src_row = src + (src_y * stride);

            if (direct_x) {
                for (int dst_x = 0; dst_x < dst_width; dst_x++) {
                    dst[dst_index++] = palette_wire[src_row[dst_x]];
                }
            }
            else {
                for (int dst_x = 0; dst_x < dst_width; dst_x++) {
                    dst[dst_index++] = palette_wire[src_row[s_scale_colmap[dst_x]]];
                }
            }
        }

        const size_t transfer_bytes =
            rows * (size_t)dst_width * sizeof(uint16_t);

        output_y += rows;

        const bool keep_cs = output_y < (size_t)dst_height;

        err = st7789_dma_queue_buffer(buffer_index, transfer_bytes, keep_cs);
        if (err != ESP_OK) {
            spi_device_release_bus(s_spi);
            return err;
        }

        buffer_index ^= 1U;
    }

    err = st7789_dma_drain();
    spi_device_release_bus(s_spi);
    return err;
}

/* Copy an RGB565 wire-order block into driver-owned DMA storage and transmit it. */
esp_err_t st7789_blit_rgb565_wire(
    int x,
    int y,
    int width,
    int height,
    const void *pixels,
    size_t bytes)
{
    if (pixels == NULL || width <= 0 || height <= 0) {
        return ESP_ERR_INVALID_ARG;
    }

    const size_t expected_bytes =
        (size_t)width * (size_t)height * sizeof(uint16_t);

    if (bytes != expected_bytes || bytes > ST7789_DMA_BUFFER_BYTES) {
        return ESP_ERR_INVALID_ARG;
    }

    if (x < 0 || y < 0 ||
        x + width > BOARD_LCD_WIDTH ||
        y + height > BOARD_LCD_HEIGHT) {
        return ESP_ERR_INVALID_ARG;
    }

    if (s_dma_storage == NULL || s_dma_buffers[0] == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    ESP_RETURN_ON_ERROR(
        st7789_dma_wait_buffer(0),
        TAG,
        "RGB565 wire DMA buffer wait failed");

    memcpy(s_dma_buffers[0], pixels, bytes);

    ESP_RETURN_ON_ERROR(
        st7789_set_window(x, y, x + width - 1, y + height - 1),
        TAG,
        "RGB565 wire blit set-window failed");

    ESP_RETURN_ON_ERROR(
        spi_device_acquire_bus(s_spi, portMAX_DELAY),
        TAG,
        "failed to acquire SPI bus");

    uint8_t ramwr = ST7789_CMD_RAMWR;

    esp_err_t err = st7789_tx(&ramwr, sizeof(ramwr), false, true);

    if (err == ESP_OK) {
        err = st7789_dma_queue_buffer(0, bytes, false);
    }

    if (err == ESP_OK) {
        err = st7789_dma_drain();
    }

    spi_device_release_bus(s_spi);
    return err;
}

/* Fill a rectangle with a solid RGB565 color using driver-owned DMA buffers. */
esp_err_t st7789_fill_rect(
    int x,
    int y,
    int width,
    int height,
    uint16_t color_rgb565)
{
    if (!s_initialized || s_dma_storage == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    if (width <= 0 || height <= 0) {
        return ESP_ERR_INVALID_ARG;
    }

    if (x < 0 || y < 0 ||
        x + width > BOARD_LCD_WIDTH ||
        y + height > BOARD_LCD_HEIGHT) {
        return ESP_ERR_INVALID_ARG;
    }

    const uint16_t wire_color = st7789_rgb565_to_wire(color_rgb565);
    const size_t total_pixels = (size_t)width * (size_t)height;
    const size_t max_chunk_pixels = ST7789_DMA_BUFFER_BYTES / sizeof(uint16_t);
    const size_t fill_pixels =
        total_pixels < max_chunk_pixels ? total_pixels : max_chunk_pixels;

    ESP_RETURN_ON_ERROR(
        st7789_dma_drain(),
        TAG,
        "fill_rect DMA drain failed");

    for (size_t buf = 0; buf < ST7789_DMA_BUFFER_COUNT; buf++) {
        uint16_t *dst = (uint16_t *)s_dma_buffers[buf];
        for (size_t i = 0; i < fill_pixels; i++) {
            dst[i] = wire_color;
        }
    }

    ESP_RETURN_ON_ERROR(
        st7789_set_window(x, y, x + width - 1, y + height - 1),
        TAG,
        "fill_rect set-window failed");

    ESP_RETURN_ON_ERROR(
        spi_device_acquire_bus(s_spi, portMAX_DELAY),
        TAG,
        "fill_rect acquire failed");

    uint8_t ramwr = ST7789_CMD_RAMWR;
    esp_err_t err = st7789_tx(&ramwr, sizeof(ramwr), false, true);
    if (err != ESP_OK) {
        spi_device_release_bus(s_spi);
        return err;
    }

    size_t remaining = total_pixels;
    size_t buffer_index = 0;

    while (remaining > 0) {
        err = st7789_dma_wait_buffer(buffer_index);
        if (err != ESP_OK) {
            spi_device_release_bus(s_spi);
            return err;
        }

        const size_t chunk_pixels =
            remaining < max_chunk_pixels ? remaining : max_chunk_pixels;
        remaining -= chunk_pixels;

        err = st7789_dma_queue_buffer(
            buffer_index,
            chunk_pixels * sizeof(uint16_t),
            remaining > 0);
        if (err != ESP_OK) {
            spi_device_release_bus(s_spi);
            return err;
        }

        buffer_index ^= 1U;
    }

    err = st7789_dma_drain();
    spi_device_release_bus(s_spi);
    return err;
}

/* Draw ASCII text directly to the LCD using the embedded 5x7 font. */
esp_err_t st7789_draw_text(
    int x,
    int y,
    const char *text,
    uint16_t fg_rgb565,
    uint16_t bg_rgb565,
    int scale)
{
    if (!s_initialized || s_dma_storage == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    if (text == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (scale < 1) {
        scale = 1;
    }
    else if (scale > 3) {
        scale = 3;
    }

    const int glyph_w = 6 * scale;
    const int glyph_h = 8 * scale;
    const uint16_t fg_wire = st7789_rgb565_to_wire(fg_rgb565);
    const uint16_t bg_wire = st7789_rgb565_to_wire(bg_rgb565);

    /* Max cell size for scale=3 is 18 * 24 = 432 pixels (864 bytes). */
    uint16_t cell_buf[18 * 24];

    int cur_x = x;
    int cur_y = y;

    for (const char *p = text; *p != '\0'; p++) {
        const unsigned char c = (unsigned char)*p;

        if (c == '\n') {
            cur_x = x;
            cur_y += glyph_h;
            continue;
        }

        if (cur_x + glyph_w > BOARD_LCD_WIDTH) {
            cur_x = x;
            cur_y += glyph_h;
        }

        if (cur_y + glyph_h > BOARD_LCD_HEIGHT) {
            break;
        }

        if (cur_x >= 0 && cur_y >= 0) {
            const uint8_t *cols =
                (c >= 0x20U && c <= 0x7EU)
                ? s_font5x7[c - 0x20U]
                : s_font5x7['?' - 0x20U];

            for (int row = 0; row < 8; row++) {
                for (int col = 0; col < 6; col++) {
                    const bool pixel_on =
                        (col < 5) && (row < 7) &&
                        ((cols[col] & (1U << (unsigned)row)) != 0U);
                    const uint16_t color = pixel_on ? fg_wire : bg_wire;

                    for (int sy = 0; sy < scale; sy++) {
                        const int py = row * scale + sy;
                        uint16_t *dst_row = &cell_buf[py * glyph_w + col * scale];
                        for (int sx = 0; sx < scale; sx++) {
                            dst_row[sx] = color;
                        }
                    }
                }
            }

            ESP_RETURN_ON_ERROR(
                st7789_blit_rgb565_wire(
                    cur_x,
                    cur_y,
                    glyph_w,
                    glyph_h,
                    cell_buf,
                    (size_t)glyph_w * (size_t)glyph_h * sizeof(uint16_t)),
                TAG,
                "draw_text glyph blit failed");
        }

        cur_x += glyph_w;
    }

    return ESP_OK;
}
