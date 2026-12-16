/*
 * File     : st7789.h
 * Platform : Classic ESP32 / ESP-IDF (GMT130-V1.0 240x240 ST7789 IPS)
 * Upstream : Daniel Fridman (Schermaiolo) — schermaiolo/cyd_doom_idf_lvgl
 *
 * ST7789 LCD interface used by the direct-boot ESP32 Doom port.
 *
 * The implementation owns the LCD SPI device and two ping-pong DMA buffers.
 * Higher-level code supplies indexed Doom frames (plus a preconverted wire
 * palette), raw RGB565 wire blocks, or solid-rect/text primitives for startup
 * error reporting without LVGL.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

/* Initialize the ST7789 panel, SPI device and DMA buffers. */
esp_err_t st7789_init(void);

/* Return true if the ST7789 driver has been initialized. */
bool st7789_is_initialized(void);

/* Release the ST7789 SPI device, bus and DMA storage. */
esp_err_t st7789_deinit(void);

/*
 * Scale and present an 8-bit indexed image with nearest-neighbor sampling.
 *
 * mirror_x reverses source columns before scaling. The LCD driver remains
 * independent of GBADoom framebuffer layout.
 */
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
    bool mirror_x);

/*
 * Present an RGB565 buffer whose bytes are already ordered for the LCD wire.
 */
esp_err_t st7789_blit_rgb565_wire(
    int x,
    int y,
    int width,
    int height,
    const void *pixels,
    size_t bytes);

/*
 * Fill a rectangle with a native host-order RGB565 color (0xRRRRRGGGGGGBBBBB).
 */
esp_err_t st7789_fill_rect(
    int x,
    int y,
    int width,
    int height,
    uint16_t color_rgb565);

/*
 * Draw ASCII text using an embedded 5x7 bitmap font (no LVGL dependency).
 * Supports '\n' line breaks and integer scale in [1..3].
 */
esp_err_t st7789_draw_text(
    int x,
    int y,
    const char *text,
    uint16_t fg_rgb565,
    uint16_t bg_rgb565,
    int scale);
