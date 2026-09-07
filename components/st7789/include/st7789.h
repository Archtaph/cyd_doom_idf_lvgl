/*
 * File     : st7789.h
 * Platform : ESP32-2432S028R CYD / ESP-IDF
 * Author   : Daniel Fridman (Schermaiolo)
 *
 * ST7789 LCD interface used by the CYD Doom port.
 *
 * The implementation owns the LCD SPI device and its DMA buffers. Higher-level
 * code supplies RGB565 colors or indexed pixels plus a preconverted palette.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

/* Initialize the ST7789 panel, SPI device and DMA buffers. */
esp_err_t st7789_init(void);

/*
 * Release the ST7789 SPI device, bus and DMA storage.
 *
 * Used by Doom to recreate the panel transport after launcher/SD-card
 * teardown, while the LVGL display object itself remains alive.
 */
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
 *
 * This path is used by LVGL with LV_COLOR_FORMAT_RGB565_SWAPPED, so the
 * rendered buffer can be transmitted without a per-pixel conversion pass.
 */
esp_err_t st7789_blit_rgb565_wire(
    int x,
    int y,
    int width,
    int height,
    const void *pixels,
    size_t bytes);
