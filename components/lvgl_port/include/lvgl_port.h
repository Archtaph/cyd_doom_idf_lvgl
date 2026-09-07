/*
 * File     : lvgl_port.h
 * Platform : ESP32-2432S028R CYD / ESP-IDF
 * Author   : Daniel Fridman (Schermaiolo)
 *
 * Shared LVGL/ST7789 runtime used by the launcher and Doom.
 *
 * LVGL owns the display object throughout the launcher-to-game transition.
 * The launcher uses a small partial RGB565 buffer. During gameplay Doom
 * publishes its indexed-I8 framebuffer and palette, invalidates a full-screen
 * LVGL object, and the LVGL flush callback commits the frame through the
 * ST7789 indexed scaler/DMA transport.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#define LVGL_PORT_DRAW_LINES          8
#define LVGL_PORT_DRAW_BUFFER_BYTES   (320 * LVGL_PORT_DRAW_LINES * 2)

/* Initialize the ST7789 and one partial-buffer LVGL display. */
esp_err_t lvgl_port_init(void);

/* Return true while the shared LVGL display runtime is initialized. */
bool lvgl_port_is_ready(void);

/* Run LVGL's timer handler once. */
uint32_t lvgl_port_handler(void);

/*
 * Replace the launcher screen with the full-screen Doom LVGL surface.
 *
 * The LVGL display object and draw buffer remain allocated.  Doom later
 * publishes frame data with lvgl_port_present_indexed8_scaled().
 */
esp_err_t lvgl_port_prepare_doom_surface(void);

/*
 * Present one indexed-I8 Doom frame through LVGL's real refresh/flush path.
 *
 * The source pointers are valid for the synchronous lv_refr_now() call.  The
 * first flush callback of the full-screen refresh sends the complete frame with
 * the ST7789 indexed nearest-neighbor scaler; subsequent partial callbacks only
 * complete LVGL's refresh bookkeeping for that same frame.
 */
esp_err_t lvgl_port_present_indexed8_scaled(
    const uint8_t *src,
    int src_width,
    int src_height,
    size_t stride,
    const uint16_t palette_wire[256]);

