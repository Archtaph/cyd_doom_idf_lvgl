/*
 * File     : touch_input.h
 * Platform : ESP32-2432S028R CYD / ESP-IDF
 * Author   : Daniel Fridman (Schermaiolo)
 *
 * Calibrated 320x240 touch input shared by the launcher and Doom.
 */

#pragma once

#include <stdbool.h>

#include "esp_err.h"

typedef struct {
    bool pressed;
    int x;
    int y;
} touch_input_sample_t;

/* Initialize the underlying XPT2046 controller. */
esp_err_t touch_input_init(void);

/* Read one calibrated landscape touch sample. */
esp_err_t touch_input_read(touch_input_sample_t *sample);
