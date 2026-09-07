/*
 * File     : lvgl_port.c
 * Platform : ESP32-2432S028R CYD / ESP-IDF
 * Author   : Daniel Fridman (Schermaiolo)
 *
 * Shared low-memory LVGL display runtime for launcher and Doom.
 */

#include "lvgl_port.h"

#include <stdint.h>

#include "board_config.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "st7789.h"

static const char *TAG = "lvgl_port";

static bool s_initialized = false;
static bool s_doom_surface_ready = false;

static uint8_t *s_draw_buffer = NULL;
static lv_display_t *s_display = NULL;
static lv_obj_t *s_doom_screen = NULL;

/*
 * Current Doom frame exposed to the synchronous LVGL flush callback.
 *
 * Doom owns the indexed framebuffer and doom_port owns the converted RGB565
 * palette.  Both remain valid for the complete lv_refr_now() call.
 */
static const uint8_t *s_doom_src = NULL;
static const uint16_t *s_doom_palette_wire = NULL;
static int s_doom_src_width = 0;
static int s_doom_src_height = 0;
static size_t s_doom_src_stride = 0;
static uint8_t s_present_yield_counter = 0;

/* Return LVGL's millisecond tick from the ESP32 monotonic timer. */
static uint32_t tick_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000ULL);
}

/* Mirror launcher rows for the tested CYD landscape orientation. */
static void mirror_rgb565_rows(
    uint8_t *pixels,
    int width,
    int height)
{
    uint16_t *buffer = (uint16_t *)pixels;

    for (int y = 0; y < height; y++) {
        uint16_t *row = buffer + ((size_t)y * (size_t)width);

        for (int left = 0, right = width - 1;
             left < right;
             left++, right--) {

            const uint16_t tmp = row[left];
            row[left] = row[right];
            row[right] = tmp;
        }
    }
}

/* Return true while a valid indexed Doom frame is published to the flush path. */
static bool doom_frame_is_available(void)
{
    return
        s_doom_surface_ready &&
        s_doom_src != NULL &&
        s_doom_palette_wire != NULL &&
        s_doom_src_width > 0 &&
        s_doom_src_height > 0 &&
        s_doom_src_stride >= (size_t)s_doom_src_width;
}

/*
 * LVGL display flush callback shared by the launcher and gameplay.
 *
 * Launcher pixels arrive in LVGL's RGB565_SWAPPED draw buffer and are copied
 * to the panel as ordinary partial updates.  During gameplay, a full-screen
 * invalidation still enters this callback through LVGL; the first callback of
 * that refresh commits the complete indexed-I8 Doom frame through the ST7789
 * scaler/DMA path. LVGL may issue more partial callbacks for the
 * same invalidation, so those callbacks only release their buffers.
 */
static void flush_cb(
    lv_display_t *display,
    const lv_area_t *area,
    uint8_t *pixels)
{
    if (doom_frame_is_available()) {
        const bool first_flush_of_frame =
            area->x1 == 0 &&
            area->y1 == 0;

        if (first_flush_of_frame) {
            const esp_err_t err =
                st7789_blit_indexed8_scaled(
                    0,
                    0,
                    BOARD_LCD_WIDTH,
                    BOARD_LCD_HEIGHT,
                    s_doom_src,
                    s_doom_src_width,
                    s_doom_src_height,
                    s_doom_src_stride,
                    s_doom_palette_wire,
                    true);

            if (err != ESP_OK) {
                ESP_LOGE(
                    TAG,
                    "Doom LVGL flush failed: %s",
                    esp_err_to_name(err));
            }
        }

        lv_display_flush_ready(display);
        return;
    }

    const int width = area->x2 - area->x1 + 1;
    const int height = area->y2 - area->y1 + 1;
    const size_t bytes =
        (size_t)width * (size_t)height * sizeof(uint16_t);

    mirror_rgb565_rows(
        pixels,
        width,
        height);

    const esp_err_t err =
        st7789_blit_rgb565_wire(
            area->x1,
            area->y1,
            width,
            height,
            pixels,
            bytes);

    if (err != ESP_OK) {
        ESP_LOGE(
            TAG,
            "LVGL flush failed: %s",
            esp_err_to_name(err));
    }

    /* The ST7789 call is synchronous with respect to LVGL buffer ownership. */
    lv_display_flush_ready(display);
}

/* Clear every gameplay-specific pointer while preserving the LVGL runtime. */
static void reset_doom_surface_state(void)
{
    s_doom_surface_ready = false;
    s_doom_screen = NULL;
    s_doom_src = NULL;
    s_doom_palette_wire = NULL;
    s_doom_src_width = 0;
    s_doom_src_height = 0;
    s_doom_src_stride = 0;
    s_present_yield_counter = 0;
}

/* Initialize LVGL, the ST7789 transport, partial draw buffer, and display flush callback. */
esp_err_t lvgl_port_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }

    ESP_RETURN_ON_ERROR(
        st7789_init(),
        TAG,
        "display initialization failed");

    s_draw_buffer =
        heap_caps_malloc(
            LVGL_PORT_DRAW_BUFFER_BYTES,
            MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);

    if (s_draw_buffer == NULL) {
        (void)st7789_deinit();
        return ESP_ERR_NO_MEM;
    }

    lv_init();
    lv_tick_set_cb(tick_ms);

    s_display =
        lv_display_create(
            BOARD_LCD_WIDTH,
            BOARD_LCD_HEIGHT);

    if (s_display == NULL) {
        lv_deinit();
        heap_caps_free(s_draw_buffer);
        s_draw_buffer = NULL;
        (void)st7789_deinit();
        return ESP_ERR_NO_MEM;
    }

    /* ST7789 expects the high RGB565 byte first on the SPI wire. */
    lv_display_set_color_format(
        s_display,
        LV_COLOR_FORMAT_RGB565_SWAPPED);

    lv_display_set_buffers(
        s_display,
        s_draw_buffer,
        NULL,
        LVGL_PORT_DRAW_BUFFER_BYTES,
        LV_DISPLAY_RENDER_MODE_PARTIAL);

    lv_display_set_flush_cb(
        s_display,
        flush_cb);

    reset_doom_surface_state();
    s_initialized = true;

    ESP_LOGI(
        TAG,
        "LVGL display ready: partial buffer=%u bytes (%u lines)",
        (unsigned)LVGL_PORT_DRAW_BUFFER_BYTES,
        (unsigned)LVGL_PORT_DRAW_LINES);

    return ESP_OK;
}

/* Report whether the shared LVGL display runtime is initialized. */
bool lvgl_port_is_ready(void)
{
    return s_initialized && s_display != NULL;
}

/* Run one LVGL timer-handler iteration for the launcher. */
uint32_t lvgl_port_handler(void)
{
    if (!lvgl_port_is_ready()) {
        return 0;
    }

    return lv_timer_handler();
}

/*
 * Replace launcher widgets with the opaque gameplay surface while keeping the
 * LVGL display alive.
 */
esp_err_t lvgl_port_prepare_doom_surface(void)
{
    if (!lvgl_port_is_ready()) {
        return ESP_ERR_INVALID_STATE;
    }

    if (s_doom_surface_ready) {
        return ESP_OK;
    }

    /*
     * Keep LVGL alive while recreating the ST7789 transport for the Doom
     * handoff. Doom resets the transport once more after the SD card is released.
     */
    ESP_RETURN_ON_ERROR(
        st7789_deinit(),
        TAG,
        "failed to release ST7789 before Doom handoff");

    ESP_RETURN_ON_ERROR(
        st7789_init(),
        TAG,
        "failed to reinitialize ST7789 for Doom handoff");

    lv_obj_t *launcher_screen = lv_screen_active();

    /*
     * Doom only needs an opaque screen that LVGL can invalidate.  The actual
     * game pixels are supplied by flush_cb() after the engine publishes its I8
     * framebuffer and palette.
     */
    s_doom_screen = lv_obj_create(NULL);
    if (s_doom_screen == NULL) {
        return ESP_ERR_NO_MEM;
    }

    lv_obj_remove_flag(s_doom_screen, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(s_doom_screen, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(s_doom_screen, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_doom_screen, LV_OPA_COVER, 0);

    lv_screen_load(s_doom_screen);

    if (launcher_screen != NULL && launcher_screen != s_doom_screen) {
        lv_obj_delete(launcher_screen);
    }

    /*
     * Paint the handoff screen before a Doom frame is published.  The normal
     * launcher flush path is used here because doom_frame_is_available() is
     * still false.
     */
    lv_obj_invalidate(s_doom_screen);
    lv_refr_now(s_display);

    s_doom_surface_ready = true;

    ESP_LOGI(TAG, "Doom LVGL surface ready");
    return ESP_OK;
}

/*
 * Expose one indexed Doom frame, invalidate the gameplay surface, and force
 * the real LVGL refresh/flush path.
 */
esp_err_t lvgl_port_present_indexed8_scaled(
    const uint8_t *src,
    int src_width,
    int src_height,
    size_t stride,
    const uint16_t palette_wire[256])
{
    if (!s_doom_surface_ready ||
        s_doom_screen == NULL ||
        src == NULL ||
        palette_wire == NULL) {

        return ESP_ERR_INVALID_STATE;
    }

    if (src_width <= 0 ||
        src_height <= 0 ||
        stride < (size_t)src_width) {

        return ESP_ERR_INVALID_ARG;
    }

    /*
     * Publish the frame for the synchronous refresh.  LVGL performs a normal
     * full-screen invalidation and enters flush_cb(); no second Doom
     * framebuffer or converted full-screen image is allocated.
     */
    s_doom_src = src;
    s_doom_src_width = src_width;
    s_doom_src_height = src_height;
    s_doom_src_stride = stride;
    s_doom_palette_wire = palette_wire;

    lv_obj_invalidate(s_doom_screen);
    lv_refr_now(s_display);

    /* Keep the idle task/watchdog healthy without delaying every frame. */
    s_present_yield_counter++;
    if (s_present_yield_counter >= 8U) {
        s_present_yield_counter = 0;
        vTaskDelay(1);
    }

    return ESP_OK;
}
