/*
 * File     : xpt2046.c
 * Platform : ESP32-2432S028R CYD / ESP-IDF
 * Author   : Daniel Fridman (Schermaiolo)
 *
 * Native software-SPI XPT2046 resistive-touch driver for the CYD.
 *
 * The CYD routes LCD, touch and microSD to three different SPI pin sets while
 * the classic ESP32 exposes only two general-purpose hardware SPI hosts.  The
 * display and microSD need the bandwidth, so touch is bit-banged on GPIO.
 * Its traffic is small and this keeps the hardware SPI3 host free for
 * the onboard card slot.
 *
 * The driver performs a median-of-three filter and exposes raw 12-bit values.
 * Display calibration remains a higher-level input concern.
 */

#include "xpt2046.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "board_config.h"

#include "driver/gpio.h"

#include "esp_check.h"
#include "esp_log.h"
#include "esp_rom_sys.h"

#define XPT2046_HALF_CLOCK_US     1U

/* 12-bit conversion commands used by the XPT2046. */
#define XPT2046_CMD_X             0xD1
#define XPT2046_CMD_Y             0x91
#define XPT2046_CMD_POWER_DOWN    0x90

static const char *TAG = "xpt2046";
static bool s_initialized = false;

/* Return the median of three samples to reject one touch outlier. */
static uint16_t median3(
    uint16_t a,
    uint16_t b,
    uint16_t c)
{
    if (a > b) {
        const uint16_t t = a;
        a = b;
        b = t;
    }

    if (b > c) {
        const uint16_t t = b;
        b = c;
        c = t;
    }

    if (a > b) {
        const uint16_t t = a;
        a = b;
        b = t;
    }

    return b;
}

/*
 * Transfer one byte using SPI mode 0 on ordinary GPIOs.
 *
 * MOSI changes while the clock is low and MISO is sampled on the rising edge.
 * A conservative clock is sufficient for touch input and keeps this driver
 * independent of the hardware SPI peripherals.
 */
static uint8_t xpt2046_transfer_byte(uint8_t tx)
{
    uint8_t rx = 0;

    for (int bit = 7; bit >= 0; bit--) {
        gpio_set_level(
            BOARD_TOUCH_PIN_MOSI,
            (tx >> bit) & 1U);

        esp_rom_delay_us(XPT2046_HALF_CLOCK_US);

        gpio_set_level(BOARD_TOUCH_PIN_SCLK, 1);
        esp_rom_delay_us(XPT2046_HALF_CLOCK_US);

        rx = (uint8_t)(
            (rx << 1) |
            (gpio_get_level(BOARD_TOUCH_PIN_MISO) & 1));

        gpio_set_level(BOARD_TOUCH_PIN_SCLK, 0);
        esp_rom_delay_us(XPT2046_HALF_CLOCK_US);
    }

    return rx;
}

/*
 * Send one conversion command and return the controller's 12-bit ADC result.
 *
 * CS is controlled by xpt2046_read_raw() so a complete filtered sample keeps
 * the controller selected across all conversions.
 */
static esp_err_t xpt2046_transfer12(
    uint8_t command,
    uint16_t *value)
{
    if (value == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    /* The first received byte overlaps command transmission and is discarded. */
    (void)xpt2046_transfer_byte(command);

    const uint8_t high =
        xpt2046_transfer_byte(0x00);

    const uint8_t low =
        xpt2046_transfer_byte(0x00);

    const uint16_t raw16 =
        ((uint16_t)high << 8) |
        (uint16_t)low;

    /* Busy bit + 12-bit result + trailing padding. */
    *value =
        (raw16 >> 3) & 0x0FFFU;

    return ESP_OK;
}

/* Configure software-SPI GPIO and the active-low touch interrupt input. */
esp_err_t xpt2046_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }

    const gpio_config_t output_config = {
        .pin_bit_mask =
            (1ULL << BOARD_TOUCH_PIN_MOSI) |
            (1ULL << BOARD_TOUCH_PIN_SCLK) |
            (1ULL << BOARD_TOUCH_PIN_CS),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };

    ESP_RETURN_ON_ERROR(
        gpio_config(&output_config),
        TAG,
        "failed to configure touch outputs");

    const gpio_config_t input_config = {
        .pin_bit_mask =
            (1ULL << BOARD_TOUCH_PIN_MISO) |
            (1ULL << BOARD_TOUCH_PIN_IRQ),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };

    ESP_RETURN_ON_ERROR(
        gpio_config(&input_config),
        TAG,
        "failed to configure touch inputs");

    /* SPI mode 0 idle state and deselected controller. */
    gpio_set_level(BOARD_TOUCH_PIN_SCLK, 0);
    gpio_set_level(BOARD_TOUCH_PIN_MOSI, 0);
    gpio_set_level(BOARD_TOUCH_PIN_CS, 1);

    s_initialized = true;

    ESP_LOGI(
        TAG,
        "XPT2046 initialized on software SPI: "
        "MOSI=%d MISO=%d SCLK=%d CS=%d IRQ=%d",
        BOARD_TOUCH_PIN_MOSI,
        BOARD_TOUCH_PIN_MISO,
        BOARD_TOUCH_PIN_SCLK,
        BOARD_TOUCH_PIN_CS,
        BOARD_TOUCH_PIN_IRQ);

    return ESP_OK;
}

/* Read filtered X/Y/pressure samples while preserving raw controller coordinates. */
esp_err_t xpt2046_read_raw(
    xpt2046_sample_t *sample)
{
    if (sample == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }

    memset(sample, 0, sizeof(*sample));

    /*
     * T_IRQ is active-low.  Avoid all software-SPI traffic while the panel is
     * idle; this is cheaper and also leaves the SD hardware bus unaffected.
     */
    const bool pressed =
        gpio_get_level(BOARD_TOUCH_PIN_IRQ) == 0;

    if (!pressed) {
        return ESP_OK;
    }

    gpio_set_level(BOARD_TOUCH_PIN_CS, 0);

    uint16_t xs[3] = {0};
    uint16_t ys[3] = {0};
    esp_err_t err = ESP_OK;

    /* Throw away the first X conversion after changing ADC channels. */
    {
        uint16_t dummy = 0;

        err =
            xpt2046_transfer12(
                XPT2046_CMD_X,
                &dummy);

        if (err != ESP_OK) {
            goto cleanup;
        }
    }

    /* Three X/Y pairs are enough for a small median filter. */
    for (int i = 0; i < 3; i++) {
        err =
            xpt2046_transfer12(
                XPT2046_CMD_X,
                &xs[i]);

        if (err != ESP_OK) {
            goto cleanup;
        }

        err =
            xpt2046_transfer12(
                XPT2046_CMD_Y,
                &ys[i]);

        if (err != ESP_OK) {
            goto cleanup;
        }
    }

    /* Leave the controller powered down so T_IRQ can report the next press. */
    {
        uint16_t ignored = 0;
        err =
            xpt2046_transfer12(
                XPT2046_CMD_POWER_DOWN,
                &ignored);
    }

cleanup:
    gpio_set_level(BOARD_TOUCH_PIN_CS, 1);

    if (err != ESP_OK) {
        return err;
    }

    sample->x =
        median3(xs[0], xs[1], xs[2]);

    sample->y =
        median3(ys[0], ys[1], ys[2]);

    sample->pressed = pressed;

    return ESP_OK;
}
