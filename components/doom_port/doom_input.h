/*
 * File     : doom_input.h
 * Platform : Classic ESP32 / ESP-IDF (OPEN-SMART Analog 3-Button / ADC2_CH0)
 * Upstream : Daniel Fridman (Schermaiolo) — schermaiolo/cyd_doom_idf_lvgl
 *
 * Input translation between an OPEN-SMART Analog Button board (3-pin
 * GND/VCC/SIG resistor ladder on GPIO4 / ADC2_CH0) and GBADoom key events,
 * including multi-sample ADC averaging, threshold classification, state
 * debouncing, short/long press handling, simultaneous chord detection,
 * serial calibration logging, and menu navigation.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

/* Physical button bitmask constants (active-high logical bit when pressed). */
#define DOOM_BTN_GREEN          (1U << 0)
#define DOOM_BTN_YELLOW         (1U << 1)
#define DOOM_BTN_RED            (1U << 2)

/* Sentinel state used when an ADC level falls outside all configured windows. */
#define DOOM_BTN_UNCLASSIFIED   (1U << 7)

/* Initialize ESP-IDF ADC oneshot unit/channel for the analog button board. */
esp_err_t doom_input_init(void);

/* Release all logical keys and reset debounce/chord/toggle/logging state. */
void doom_input_reset(void);

/* Sample the analog button ADC, classify/debounce it, and post GBADoom events. */
void doom_input_poll(void);

/*
 * Classify an averaged 12-bit ADC raw reading into a button bitmask using the
 * provisional/calibrated threshold windows in board_config.h.
 * Returns true if matched (setting *out_mask to 0..7), or false if unclassified.
 */
bool doom_input_classify_adc(int adc_raw, uint8_t *out_mask);

/*
 * Step the input state machine directly from an averaged ADC raw value.
 * Handles classification, calibration/unclassified serial logging, debouncing,
 * and gesture resolution. Exposed for deterministic host-side testing.
 */
void doom_input_step_adc(
    int adc_raw,
    uint32_t now_ms,
    bool menu_mode,
    bool title_mode,
    bool in_level);

/*
 * Step the input state machine with an explicit raw button mask (or
 * DOOM_BTN_UNCLASSIFIED) and timestamp. Exposed for host-side testing.
 */
void doom_input_step(
    uint8_t raw_mask,
    uint32_t now_ms,
    bool menu_mode,
    bool title_mode,
    bool in_level);
