/*
 * File     : controller_input.h
 * Platform : ESP32-2432S028R CYD / ESP-IDF
 * Author   : Daniel Fridman (Schermaiolo)
 *
 * Native ESP-IDF input backend for the Funduino Joystick Shield V1.A.
 *
 * The joystick is read as two analog axes plus the integrated active-low
 * pushbutton. The module exposes raw ADC values and a measured center point;
 * Doom converts them to digital directions.
 */

#pragma once

#include <stdbool.h>

#include "esp_err.h"

typedef struct {
    int x_raw;
    int y_raw;
    int x_center;
    int y_center;
    bool key_pressed;
} controller_input_sample_t;

/*
 * Initialize both ADC units, configure the joystick button and measure center.
 * Keep the stick released and approximately centered while the launcher starts.
 * A half-scale fallback is used if the analog outputs have not settled yet.
 */
esp_err_t controller_input_init(void);

/* Return true after successful hardware initialization. */
bool controller_input_is_ready(void);

/* Read averaged raw axes and the joystick pushbutton. */
esp_err_t controller_input_read(controller_input_sample_t *sample);
