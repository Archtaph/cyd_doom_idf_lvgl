/*
 * File     : xpt2046.h
 * Platform : ESP32-2432S028R CYD / ESP-IDF
 * Author   : Daniel Fridman (Schermaiolo)
 *
 * Raw XPT2046 resistive-touch sampling for the CYD board.
 *
 * The driver returns raw controller coordinates. Screen calibration belongs to
 * the higher-level input layer.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

/* One filtered raw XPT2046 sample. */
typedef struct {
    uint16_t x;          /* Raw 12-bit controller X sample. */
    uint16_t y;          /* Raw 12-bit controller Y sample. */
    bool pressed;        /* True while active-low T_IRQ is asserted. */
} xpt2046_sample_t;

/* Initialize the XPT2046 software-SPI GPIO interface. */
esp_err_t xpt2046_init(void);

/*
 * Read one filtered raw touch sample.
 *
 * The coordinates are not calibrated to the 320x240 screen. A successful call
 * with no active touch returns ESP_OK with `pressed == false`.
 */
esp_err_t xpt2046_read_raw(xpt2046_sample_t *sample);
