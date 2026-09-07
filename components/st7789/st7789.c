/*
 * File     : st7789.c
 * Platform : ESP32-2432S028R CYD / ESP-IDF
 * Author   : Daniel Fridman (Schermaiolo)
 *
 * ST7789 SPI/DMA display backend for the ESP32-2432S028R CYD.
 *
 * The driver owns the LCD SPI device and two DMA-capable line buffers. Pixel
 * conversion is performed while the alternate buffer can still be in flight,
 * which overlaps CPU work with SPI transmission without a second framebuffer.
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
#include "esp_log.h"
#include "esp_heap_caps.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "st7789";
static bool s_initialized = false;

#define ST7789_SPI_HOST          SPI2_HOST
#define ST7789_SPI_CLOCK_HZ      (40 * 1000 * 1000)

#define ST7789_DMA_LINES         8

#define ST7789_DMA_BUFFER_BYTES  \
    (BOARD_LCD_WIDTH * ST7789_DMA_LINES * sizeof(uint16_t))

/* ST7789 commands used by the current driver. */
#define ST7789_CMD_SWRESET       0x01
#define ST7789_CMD_SLPOUT        0x11
#define ST7789_CMD_DISPON        0x29
#define ST7789_CMD_CASET         0x2A
#define ST7789_CMD_RASET         0x2B
#define ST7789_CMD_RAMWR         0x2C
#define ST7789_CMD_MADCTL        0x36
#define ST7789_CMD_COLMOD        0x3A
#define ST7789_CMD_RAMCTRL       0xB0

#define ST7789_MADCTL_MX         (1U << 6)
#define ST7789_MADCTL_MV         (1U << 5)
#define ST7789_MADCTL_BGR        (1U << 3)

static spi_device_handle_t s_spi = NULL;

#define ST7789_DMA_BUFFER_COUNT 2

static uint8_t *s_dma_storage = NULL;
static uint16_t s_scale_colmap[BOARD_LCD_WIDTH];

static uint8_t *s_dma_buffers[ST7789_DMA_BUFFER_COUNT] = {
    NULL,
    NULL,
};

static spi_transaction_t
    s_dma_transactions[ST7789_DMA_BUFFER_COUNT];

static bool
    s_dma_in_flight[ST7789_DMA_BUFFER_COUNT] = {
        false,
        false,
    };

static size_t s_dma_in_flight_count = 0;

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

    gpio_set_level(
        BOARD_LCD_PIN_DC,
        1);

    spi_transaction_t *transaction =
        &s_dma_transactions[buffer_index];

    memset(
        transaction,
        0,
        sizeof(*transaction));

    transaction->length =
        len * 8;

    transaction->tx_buffer =
        s_dma_buffers[buffer_index];

    if (keep_cs) {
        transaction->flags |=
            SPI_TRANS_CS_KEEP_ACTIVE;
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

    for (size_t i = 0;
         i < ST7789_DMA_BUFFER_COUNT;
         i++) {

        if (completed ==
            &s_dma_transactions[i]) {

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

    ESP_LOGE(
        TAG,
        "unknown SPI transaction returned");

    return ESP_ERR_INVALID_STATE;
}

/* Ensure a specific DMA ping-pong buffer is no longer owned by SPI before reusing it. */
static esp_err_t st7789_dma_wait_buffer(
    size_t buffer_index)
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
 *
 * keep_cs:
 *   keeps chip-select asserted after this transaction.
 *   This is useful while streaming RAM pixel data.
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

    gpio_set_level(
        BOARD_LCD_PIN_DC,
        dc_level ? 1 : 0);

    spi_transaction_t transaction = {
        .length = len * 8,
        .flags = keep_cs
            ? SPI_TRANS_CS_KEEP_ACTIVE
            : 0,
    };

    /* Small controller transfers fit in spi_transaction_t::tx_data. */
    if (len <= sizeof(transaction.tx_data)) {
        memcpy(
            transaction.tx_data,
            data,
            len);

        transaction.flags |= SPI_TRANS_USE_TXDATA;
    }
    else {
        /* Larger transfers use caller-owned storage for the transaction. */
        transaction.tx_buffer = data;
    }

    return spi_device_polling_transmit(
        s_spi,
        &transaction);
}

/* Send one command byte to the ST7789 controller. */
static esp_err_t st7789_command(uint8_t command)
{
    return st7789_tx(
        &command,
        sizeof(command),
        false,
        false);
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

    return st7789_tx(
        data,
        len,
        true,
        false);
}

/* Program the ST7789 column/row address window for the next pixel stream. */
static esp_err_t st7789_set_window(
    int x0,
    int y0,
    int x1,
    int y1)
{
    uint8_t column_data[4] = {
        (uint8_t)((x0 >> 8) & 0xFF),
        (uint8_t)(x0 & 0xFF),

        (uint8_t)((x1 >> 8) & 0xFF),
        (uint8_t)(x1 & 0xFF),
    };

    uint8_t row_data[4] = {
        (uint8_t)((y0 >> 8) & 0xFF),
        (uint8_t)(y0 & 0xFF),

        (uint8_t)((y1 >> 8) & 0xFF),
        (uint8_t)(y1 & 0xFF),
    };

    ESP_RETURN_ON_ERROR(
        st7789_command_data(
            ST7789_CMD_CASET,
            column_data,
            sizeof(column_data)),
        TAG,
        "CASET failed");

    ESP_RETURN_ON_ERROR(
        st7789_command_data(
            ST7789_CMD_RASET,
            row_data,
            sizeof(row_data)),
        TAG,
        "RASET failed");

    return ESP_OK;
}

/*
 * Program the controller registers that define our known LCD presentation.
 *
 * This function only programs controller registers; SPI/DMA resources are
 * owned by st7789_init().
 */
static esp_err_t st7789_program_panel_state(void)
{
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

    /* Landscape logical coordinates, with the panel's BGR color order. */
    const uint8_t madctl =
        ST7789_MADCTL_MV |
        ST7789_MADCTL_MX |
        ST7789_MADCTL_BGR;

    ESP_RETURN_ON_ERROR(
        st7789_command_data(
            ST7789_CMD_MADCTL,
            &madctl,
            sizeof(madctl)),
        TAG,
        "MADCTL failed");

    /* RGB565 / 16 bits per pixel. */
    const uint8_t colmod = 0x55;

    ESP_RETURN_ON_ERROR(
        st7789_command_data(
            ST7789_CMD_COLMOD,
            &colmod,
            sizeof(colmod)),
        TAG,
        "COLMOD failed");

    /* Big-endian RAM interface configuration used by this SPI path. */
    const uint8_t ramctrl[2] = {
        0x00,
        0xF0,
    };

    ESP_RETURN_ON_ERROR(
        st7789_command_data(
            ST7789_CMD_RAMCTRL,
            ramctrl,
            sizeof(ramctrl)),
        TAG,
        "RAMCTRL failed");

    ESP_RETURN_ON_ERROR(
        st7789_command(ST7789_CMD_DISPON),
        TAG,
        "display-on failed");

    vTaskDelay(pdMS_TO_TICKS(20));

    return ESP_OK;
}

/* Initialize LCD GPIO, SPI2, DMA buffers, and the ST7789 controller state. */
esp_err_t st7789_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }

    ESP_LOGI(
        TAG,
        "initializing ST7789: MOSI=%d SCLK=%d CS=%d DC=%d BL=%d",
        BOARD_LCD_PIN_MOSI,
        BOARD_LCD_PIN_SCLK,
        BOARD_LCD_PIN_CS,
        BOARD_LCD_PIN_DC,
        BOARD_LCD_PIN_BL);

    /*
     * Keep the backlight off while configuring the controller.
     */
    gpio_config_t gpio_config1 = {
        .pin_bit_mask =
            (1ULL << BOARD_LCD_PIN_DC) |
            (1ULL << BOARD_LCD_PIN_BL),

        .mode = GPIO_MODE_OUTPUT,

        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };

    ESP_RETURN_ON_ERROR(
        gpio_config(&gpio_config1),
        TAG,
        "GPIO configuration failed");

    gpio_set_level(BOARD_LCD_PIN_BL, 0);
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
            ST7789_SPI_HOST,
            &bus_config,
            SPI_DMA_CH_AUTO),
        TAG,
        "SPI bus initialization failed");

    const size_t dma_storage_bytes =
        ST7789_DMA_BUFFER_BYTES *
        ST7789_DMA_BUFFER_COUNT;

    s_dma_storage = heap_caps_malloc(
        dma_storage_bytes,
        MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);

    if (s_dma_storage == NULL) {
        ESP_LOGE(
            TAG,
            "failed to allocate %u-byte DMA storage",
            (unsigned)dma_storage_bytes);

        return ESP_ERR_NO_MEM;
    }

    s_dma_buffers[0] =
        s_dma_storage;

    s_dma_buffers[1] =
        s_dma_storage + ST7789_DMA_BUFFER_BYTES;

    spi_device_interface_config_t device_config = {
        .clock_speed_hz = ST7789_SPI_CLOCK_HZ,

        /*
         * ST7789 uses SPI mode 0.
         */
        .mode = 0,

        .spics_io_num = BOARD_LCD_PIN_CS,

        /* Two queued transactions match the ping-pong DMA buffers. */
        .queue_size = ST7789_DMA_BUFFER_COUNT,
    };

    ESP_RETURN_ON_ERROR(
        spi_bus_add_device(
            ST7789_SPI_HOST,
            &device_config,
            &s_spi),
        TAG,
        "failed to add ST7789 SPI device");

    /*
     * Program the controller only after the SPI device and DMA resources
     * exist.  Doom later recreates this transport after launcher/SD teardown.
     */
    ESP_RETURN_ON_ERROR(
        st7789_program_panel_state(),
        TAG,
        "panel configuration failed");

    /*
     * Backlight active-high on this board configuration.
     */
    gpio_set_level(BOARD_LCD_PIN_BL, 1);

    ESP_LOGI(
        TAG,
        "ST7789 initialized at %d MHz, async DMA, buffers=%u, chunk=%u bytes",
        ST7789_SPI_CLOCK_HZ / 1000000,
        (unsigned)ST7789_DMA_BUFFER_COUNT,
        (unsigned)ST7789_DMA_BUFFER_BYTES);

    s_initialized = true;
    return ESP_OK;
}

/* Drain outstanding transfers and release LCD SPI/DMA resources cleanly. */
esp_err_t st7789_deinit(void)
{
    if (!s_initialized) {
        return ESP_OK;
    }

    ESP_LOGI(TAG, "deinitializing ST7789");

    /* Finish queued DMA before removing the SPI device. */
    if (s_dma_in_flight_count > 0) {
        ESP_RETURN_ON_ERROR(
            st7789_dma_drain(),
            TAG,
            "failed to drain DMA during display deinit");
    }

    /* Keep the panel dark during transport reinitialization. */
    gpio_set_level(BOARD_LCD_PIN_BL, 0);

    if (s_spi != NULL) {
        ESP_RETURN_ON_ERROR(
            spi_bus_remove_device(s_spi),
            TAG,
            "failed to remove ST7789 SPI device");

        s_spi = NULL;
    }

    ESP_RETURN_ON_ERROR(
        spi_bus_free(ST7789_SPI_HOST),
        TAG,
        "failed to free ST7789 SPI bus");

    if (s_dma_storage != NULL) {
        heap_caps_free(s_dma_storage);
        s_dma_storage = NULL;
    }

    s_dma_buffers[0] = NULL;
    s_dma_buffers[1] = NULL;

    memset(
        s_dma_transactions,
        0,
        sizeof(s_dma_transactions));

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

    /*
     * Precompute destination X -> source X.
     *
     * Precomputing this map avoids a divide inside every output row.
     */
    for (int dst_x = 0;
         dst_x < dst_width;
         dst_x++) {

        s_scale_colmap[dst_x] =
            (uint16_t)(
                ((uint32_t)dst_x *
                 (uint32_t)src_width) /
                (uint32_t)dst_width);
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
        spi_device_acquire_bus(
            s_spi,
            portMAX_DELAY),
        TAG,
        "scaled indexed blit acquire failed");

    uint8_t ramwr = ST7789_CMD_RAMWR;

    esp_err_t err =
        st7789_tx(
            &ramwr,
            sizeof(ramwr),
            false,
            true);

    if (err != ESP_OK) {
        spi_device_release_bus(s_spi);
        return err;
    }

    size_t output_y = 0;
    size_t buffer_index = 0;

    while (output_y < (size_t)dst_height) {

        err =
            st7789_dma_wait_buffer(
                buffer_index);

        if (err != ESP_OK) {
            spi_device_release_bus(s_spi);
            return err;
        }

        size_t rows =
            (size_t)dst_height - output_y;

        if (rows > ST7789_DMA_LINES) {
            rows = ST7789_DMA_LINES;
        }

        uint16_t *dst =
            (uint16_t *)s_dma_buffers[buffer_index];

        size_t dst_index = 0;

        for (size_t row = 0;
             row < rows;
             row++) {

            const size_t dst_y =
                output_y + row;

            /*
             * Destination Y -> source Y.
             */
            const size_t src_y =
                (dst_y * (size_t)src_height) /
                (size_t)dst_height;

            const uint8_t *src_row =
                src +
                src_y * stride;

            for (int dst_x = 0;
                 dst_x < dst_width;
                 dst_x++) {

                const uint16_t mapped_x =
                    s_scale_colmap[dst_x];

                const uint16_t src_x =
                    mirror_x
                    ? (uint16_t)(src_width - 1 - mapped_x)
                    : mapped_x;

                const uint8_t palette_index =
                    src_row[src_x];

                dst[dst_index++] =
                    palette_wire[palette_index];
            }
        }

        const size_t transfer_bytes =
            rows *
            (size_t)dst_width *
            sizeof(uint16_t);

        output_y += rows;

        const bool keep_cs =
            output_y < (size_t)dst_height;

        err =
            st7789_dma_queue_buffer(
                buffer_index,
                transfer_bytes,
                keep_cs);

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

/* Copy an LVGL RGB565 partial buffer into driver-owned DMA storage and transmit it. */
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

    /* Copy the LVGL strip into driver-owned DMA storage before queueing it. */
    ESP_RETURN_ON_ERROR(
        st7789_dma_wait_buffer(0),
        TAG,
        "RGB565 wire DMA buffer wait failed");

    memcpy(s_dma_buffers[0], pixels, bytes);

    ESP_RETURN_ON_ERROR(
        st7789_set_window(
            x,
            y,
            x + width - 1,
            y + height - 1),
        TAG,
        "RGB565 wire blit set-window failed");

    ESP_RETURN_ON_ERROR(
        spi_device_acquire_bus(
            s_spi,
            portMAX_DELAY),
        TAG,
        "failed to acquire SPI bus");

    uint8_t ramwr = ST7789_CMD_RAMWR;

    esp_err_t err =
        st7789_tx(
            &ramwr,
            sizeof(ramwr),
            false,
            true);

    if (err == ESP_OK) {
        err =
            st7789_dma_queue_buffer(
                0,
                bytes,
                false);
    }

    if (err == ESP_OK) {
        err = st7789_dma_drain();
    }

    spi_device_release_bus(s_spi);
    return err;
}
