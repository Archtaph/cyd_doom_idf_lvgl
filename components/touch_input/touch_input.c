/*
 * File     : touch_input.c
 * Platform : ESP32-2432S028R CYD / ESP-IDF
 * Author   : Daniel Fridman (Schermaiolo)
 *
 * Board calibration layer for the CYD XPT2046 touchscreen.
 */

#include "touch_input.h"

#include <stdint.h>

#include "xpt2046.h"

#define TOUCH_RAW_SCREEN_X0      693
#define TOUCH_RAW_SCREEN_X319    3082
#define TOUCH_RAW_SCREEN_Y0      3086
#define TOUCH_RAW_SCREEN_Y239    717

#define TOUCH_SCREEN_WIDTH       320
#define TOUCH_SCREEN_HEIGHT      240

/* Map one raw calibrated touch axis to a bounded display coordinate. */
static int map_axis(
    int value,
    int input_start,
    int input_end,
    int output_max)
{
    const int32_t numerator =
        (int32_t)(value - input_start) * output_max;

    const int32_t denominator =
        input_end - input_start;

    int32_t mapped = numerator / denominator;

    if (mapped < 0) {
        mapped = 0;
    }
    if (mapped > output_max) {
        mapped = output_max;
    }

    return (int)mapped;
}

/* Initialize the raw XPT2046 backend used by the calibrated touch layer. */
esp_err_t touch_input_init(void)
{
    return xpt2046_init();
}

/* Read, orient, and clamp one XPT2046 sample into 320x240 landscape coordinates. */
esp_err_t touch_input_read(touch_input_sample_t *sample)
{
    if (sample == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    xpt2046_sample_t raw;
    const esp_err_t err = xpt2046_read_raw(&raw);
    if (err != ESP_OK) {
        return err;
    }

    sample->pressed = raw.pressed;
    sample->x = 0;
    sample->y = 0;

    if (!sample->pressed) {
        return ESP_OK;
    }

    const int mapped_x =
        map_axis(
            raw.y,
            TOUCH_RAW_SCREEN_X0,
            TOUCH_RAW_SCREEN_X319,
            TOUCH_SCREEN_WIDTH - 1);

    sample->x =
        (TOUCH_SCREEN_WIDTH - 1) - mapped_x;

    sample->y =
        map_axis(
            raw.x,
            TOUCH_RAW_SCREEN_Y0,
            TOUCH_RAW_SCREEN_Y239,
            TOUCH_SCREEN_HEIGHT - 1);

    return ESP_OK;
}
