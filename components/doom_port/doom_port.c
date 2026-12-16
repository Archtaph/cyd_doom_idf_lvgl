/*
 * File     : doom_port.c
 * Platform : Classic ESP32 / ESP-IDF (GMT130-V1.0 240x240 + 3 buttons)
 * Upstream : Daniel Fridman (Schermaiolo) — schermaiolo/cyd_doom_idf_lvgl
 *
 * Platform adaptation layer between upstream GBADoom and ESP-IDF.
 *
 * Direct-boot configuration without LVGL, microSD, touch, or joystick:
 *   - Initializes the ST7789 240x240 display directly via SPI/DMA
 *   - Validates and memory-maps the flash IWAD partition (displays a clear
 *     error screen on LCD and serial log if missing/corrupt)
 *   - Scales GBADoom's 240x160 indexed framebuffer directly to 240x240
 *     fullscreen (default) or 240x160 centered letterbox
 *   - Drives GBADoom key events from an OPEN-SMART analog 3-button board
 *     (GPIO4 / ADC2_CH0)
 */

/*
 * GBADoom headers MUST come before ESP-IDF headers.
 *
 * GBADoom defines false/true as enum constants. Some modern system headers
 * define them as macros, so parsing GBADoom first prevents that conflict.
 */
#include "doomtype.h"
#include "d_main.h"
#include "global_data.h"
#include "i_system_e32.h"
#include "i_video.h"
#include "lprintf.h"
#include "z_zone.h"

#include "doom_port.h"
#include "doom_input.h"
#include "board_config.h"

#include <stdbool.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"

#include "st7789.h"

#define DOOM_TICRATE               35U

#define DOOM_BUFFER_WIDTH_SHORTS   120
#define DOOM_BUFFER_WIDTH_BYTES    240
#define DOOM_BUFFER_HEIGHT         160

#define DOOM_BUFFER_BYTES \
    (DOOM_BUFFER_WIDTH_SHORTS * \
     DOOM_BUFFER_HEIGHT * \
     sizeof(uint16_t))

/* RGB565 colors for standalone LCD error screens. */
#define DOOM_COLOR_BLACK           0x0000U
#define DOOM_COLOR_WHITE           0xFFFFU
#define DOOM_COLOR_RED_BANNER      0xB000U
#define DOOM_COLOR_YELLOW          0xFFE0U
#define DOOM_COLOR_CYAN            0x07FFU
#define DOOM_COLOR_LIGHT_GRAY      0xC618U
#define DOOM_COLOR_DARK_GRAY       0x8410U

static const char *TAG = "doom_port";

static uint16_t *s_doom_framebuffer = NULL;
static uint16_t s_doom_palette_wire[256];
static bool s_zone_initialized = false;
static uint8_t s_present_yield_counter = 0;

/* Implemented by doom_wad.c. */
esp_err_t doom_wad_init(void);

/* Reserve GBADoom zone memory early, before task allocations fragment internal RAM. */
void doom_port_prepare_memory(void)
{
    if (s_zone_initialized) {
        return;
    }

    Z_Init();
    s_zone_initialized = true;

    ESP_LOGI(TAG, "GBADoom zone reserved in internal RAM");
}

/* -------------------------------------------------------------------------- */
/* Standalone LCD error screens (no LVGL required)                            */
/* -------------------------------------------------------------------------- */

static void doom_port_halt_forever(void)
{
    ESP_LOGE(TAG, "System halted. Reset ESP32 after resolving the error.");
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

static const char *doom_wad_err_reason(esp_err_t err)
{
    switch (err) {
        case ESP_ERR_NOT_FOUND:
            return "Partition 'wad' not found";
        case ESP_ERR_INVALID_RESPONSE:
            return "No IWAD header at 0x118000";
        case ESP_ERR_INVALID_SIZE:
            return "Invalid/corrupt IWAD data";
        default:
            return esp_err_to_name(err);
    }
}

static void doom_port_show_wad_error(esp_err_t wad_err)
{
    const char *reason = doom_wad_err_reason(wad_err);

    ESP_LOGE(TAG, "================================================");
    ESP_LOGE(TAG, "DOOM WAD ERROR: %s (%s)", reason, esp_err_to_name(wad_err));
    ESP_LOGE(TAG, "A valid IWAD must be flashed to partition 'wad' (offset 0x118000).");
    ESP_LOGE(TAG, "1. Generate WAD: python tools/build_flash_wad.py");
    ESP_LOGE(TAG, "2. Flash WAD:    python -m esptool --chip esp32 -p COM6 -b 460800 write_flash 0x118000 doom1_cyd.wad");
    ESP_LOGE(TAG, "3. Reset ESP32.");
    ESP_LOGE(TAG, "================================================");

    if (!st7789_is_initialized()) {
        return;
    }

    (void)st7789_fill_rect(0, 0, BOARD_LCD_WIDTH, BOARD_LCD_HEIGHT, DOOM_COLOR_BLACK);
    (void)st7789_fill_rect(0, 0, BOARD_LCD_WIDTH, 36, DOOM_COLOR_RED_BANNER);
    (void)st7789_draw_text(66, 10, "WAD ERROR", DOOM_COLOR_WHITE, DOOM_COLOR_RED_BANNER, 2);

    (void)st7789_draw_text(8, 46, "NO VALID IWAD IN FLASH!", DOOM_COLOR_YELLOW, DOOM_COLOR_BLACK, 1);
    (void)st7789_draw_text(8, 62, "Reason:", DOOM_COLOR_LIGHT_GRAY, DOOM_COLOR_BLACK, 1);
    (void)st7789_draw_text(8, 74, reason, DOOM_COLOR_WHITE, DOOM_COLOR_BLACK, 1);

    (void)st7789_draw_text(8, 98, "How to flash WAD (0x118000):", DOOM_COLOR_CYAN, DOOM_COLOR_BLACK, 1);
    (void)st7789_draw_text(8, 114, "1. python tools/build_flash_wad.py", DOOM_COLOR_WHITE, DOOM_COLOR_BLACK, 1);
    (void)st7789_draw_text(8, 130, "2. esptool --chip esp32 -p COM6", DOOM_COLOR_WHITE, DOOM_COLOR_BLACK, 1);
    (void)st7789_draw_text(8, 142, "   write_flash 0x118000", DOOM_COLOR_WHITE, DOOM_COLOR_BLACK, 1);
    (void)st7789_draw_text(8, 154, "   doom1_cyd.wad", DOOM_COLOR_WHITE, DOOM_COLOR_BLACK, 1);
    (void)st7789_draw_text(8, 174, "3. Reset ESP32", DOOM_COLOR_WHITE, DOOM_COLOR_BLACK, 1);

    (void)st7789_draw_text(8, 204, "See serial log for details.", DOOM_COLOR_DARK_GRAY, DOOM_COLOR_BLACK, 1);
    (void)st7789_draw_text(8, 220, "System halted.", DOOM_COLOR_DARK_GRAY, DOOM_COLOR_BLACK, 1);
}

static void doom_port_show_fatal_error(const char *message)
{
    if (!st7789_is_initialized()) {
        return;
    }

    (void)st7789_fill_rect(0, 0, BOARD_LCD_WIDTH, BOARD_LCD_HEIGHT, DOOM_COLOR_BLACK);
    (void)st7789_fill_rect(0, 0, BOARD_LCD_WIDTH, 36, DOOM_COLOR_RED_BANNER);
    (void)st7789_draw_text(60, 10, "DOOM FATAL", DOOM_COLOR_WHITE, DOOM_COLOR_RED_BANNER, 2);
    (void)st7789_draw_text(8, 52, message != NULL ? message : "Unknown error", DOOM_COLOR_WHITE, DOOM_COLOR_BLACK, 1);
    (void)st7789_draw_text(8, 212, "See serial log. Reset board.", DOOM_COLOR_DARK_GRAY, DOOM_COLOR_BLACK, 1);
}

/* -------------------------------------------------------------------------- */
/* Pixel / palette conversion                                                 */
/* -------------------------------------------------------------------------- */

static uint16_t doom_rgb565_swap_bytes(uint16_t value)
{
    return (uint16_t)((value >> 8) | (value << 8));
}

static uint16_t doom_rgb888_to_rgb565(
    uint8_t red,
    uint8_t green,
    uint8_t blue)
{
    return
        ((uint16_t)(red   & 0xF8) << 8) |
        ((uint16_t)(green & 0xFC) << 3) |
        ((uint16_t)blue >> 3);
}

static uint16_t doom_rgb888_to_wire565(
    uint8_t red,
    uint8_t green,
    uint8_t blue)
{
    return doom_rgb565_swap_bytes(
        doom_rgb888_to_rgb565(red, green, blue));
}

/* -------------------------------------------------------------------------- */
/* Video platform hooks                                                       */
/* -------------------------------------------------------------------------- */

/* Initialize the direct ST7789 display backend and allocate the Doom framebuffer. */
void I_InitScreen_e32(void)
{
    ESP_LOGI(TAG, "initializing Doom display backend (direct ST7789)");

    const esp_err_t err = st7789_init();
    if (err != ESP_OK) {
        I_Error(
            "I_InitScreen_e32: ST7789 init failed: %s",
            esp_err_to_name(err));
    }

    /*
     * Clear the full 240x240 panel once before gameplay so letterbox mode has
     * clean black bars and no boot garbage remains visible.
     */
    (void)st7789_fill_rect(0, 0, BOARD_LCD_WIDTH, BOARD_LCD_HEIGHT, DOOM_COLOR_BLACK);

    /*
     * Allocate the single 38.4 KiB indexed Doom framebuffer before later
     * engine allocations can fragment internal RAM.
     */
    I_CreateBackBuffer_e32();

    ESP_LOGI(
        TAG,
        "Doom display backend ready: %dx%d %s @ %d MHz",
        BOARD_LCD_WIDTH,
        BOARD_LCD_HEIGHT,
        BOARD_LCD_LETTERBOX ? "letterbox (240x160)" : "fullscreen (240x240)",
        BOARD_LCD_SPI_CLOCK_HZ / 1000000);
}

/* Allocate the single indexed 240x160 Doom framebuffer from internal memory. */
void I_CreateBackBuffer_e32(void)
{
    if (s_doom_framebuffer != NULL) {
        return;
    }

    const uint32_t caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;

    s_doom_framebuffer = heap_caps_malloc(DOOM_BUFFER_BYTES, caps);

    if (s_doom_framebuffer == NULL) {
        I_Error(
            "I_CreateBackBuffer_e32: failed to allocate %u-byte framebuffer",
            (unsigned)DOOM_BUFFER_BYTES);
    }

    memset(s_doom_framebuffer, 0, DOOM_BUFFER_BYTES);

    ESP_LOGI(
        TAG,
        "Doom framebuffer allocated: %u bytes",
        (unsigned)DOOM_BUFFER_BYTES);
}

unsigned short *I_GetBackBuffer(void)
{
    return s_doom_framebuffer;
}

unsigned short *I_GetFrontBuffer(void)
{
    return s_doom_framebuffer;
}

int I_GetVideoWidth_e32(void)
{
    return DOOM_BUFFER_WIDTH_SHORTS;
}

int I_GetVideoHeight_e32(void)
{
    return DOOM_BUFFER_HEIGHT;
}

/* Convert the active Doom PLAYPAL palette once into wire-order RGB565. */
void I_SetPallete_e32(const byte *palette)
{
    if (palette == NULL) {
        return;
    }

    for (int i = 0; i < 256; i++) {
        const uint8_t red = palette[i * 3 + 0];
        const uint8_t green = palette[i * 3 + 1];
        const uint8_t blue = palette[i * 3 + 2];

        s_doom_palette_wire[i] = doom_rgb888_to_wire565(red, green, blue);
    }
}

/* Present the completed indexed 240x160 Doom frame directly to the 240x240 ST7789 LCD. */
void I_FinishUpdate_e32(
    const byte *src_buffer,
    const byte *palette,
    const unsigned int width,
    const unsigned int height)
{
    if (src_buffer == NULL) {
        return;
    }

    if (width != DOOM_BUFFER_WIDTH_SHORTS ||
        height != DOOM_BUFFER_HEIGHT) {

        I_Error("unexpected Doom framebuffer: %ux%u", width, height);
    }

    if (palette != NULL) {
        I_SetPallete_e32(palette);
    }

#if BOARD_LCD_LETTERBOX
    const int dst_x = (BOARD_LCD_WIDTH - DOOM_BUFFER_WIDTH_BYTES) / 2;
    const int dst_y = (BOARD_LCD_HEIGHT - DOOM_BUFFER_HEIGHT) / 2;
    const int dst_w = DOOM_BUFFER_WIDTH_BYTES;
    const int dst_h = DOOM_BUFFER_HEIGHT;
#else
    const int dst_x = 0;
    const int dst_y = 0;
    const int dst_w = BOARD_LCD_WIDTH;
    const int dst_h = BOARD_LCD_HEIGHT;
#endif

    const esp_err_t err = st7789_blit_indexed8_scaled(
        dst_x,
        dst_y,
        dst_w,
        dst_h,
        src_buffer,
        DOOM_BUFFER_WIDTH_BYTES,
        DOOM_BUFFER_HEIGHT,
        DOOM_BUFFER_WIDTH_BYTES,
        s_doom_palette_wire,
        BOARD_LCD_MIRROR_X != 0);

    if (err != ESP_OK) {
        I_Error(
            "Doom frame presentation failed: %s",
            esp_err_to_name(err));
    }

    /* Keep the FreeRTOS idle task and watchdog healthy without stalling every frame. */
    s_present_yield_counter++;
    if (s_present_yield_counter >= 8U) {
        s_present_yield_counter = 0;
        vTaskDelay(1);
    }
}

/* -------------------------------------------------------------------------- */
/* Input                                                                      */
/* -------------------------------------------------------------------------- */

void I_ProcessKeyEvents(void)
{
    doom_input_poll();

    /*
     * Keep Doom on its static title screen instead of entering attract-mode
     * demo playback. Starting a game changes gamestate away from GS_DEMOSCREEN.
     */
    if (_g->gamestate == GS_DEMOSCREEN) {
        _g->advancedemo = false;
        _g->pagetic = (int)(DOOM_TICRATE * 30U);
    }
}

/* -------------------------------------------------------------------------- */
/* Timing                                                                     */
/* -------------------------------------------------------------------------- */

static uint32_t doom_port_get_tics(void)
{
    const uint64_t us = (uint64_t)esp_timer_get_time();
    return (uint32_t)((us * DOOM_TICRATE) / 1000000ULL);
}

int I_GetTime_e32(void)
{
    return (int)doom_port_get_tics();
}

clock_t doom_port_clock(void)
{
    const uint64_t us = (uint64_t)esp_timer_get_time();
    return (clock_t)((us * (uint64_t)CLOCKS_PER_SEC) / 1000000ULL);
}

/* -------------------------------------------------------------------------- */
/* System                                                                     */
/* -------------------------------------------------------------------------- */

void I_Quit_e32(void)
{
    ESP_LOGI(TAG, "Doom requested restart");
    esp_restart();
}

void I_Error(const char *error, ...)
{
    char buffer[256];

    va_list args;
    va_start(args, error);
    vsnprintf(buffer, sizeof(buffer), error, args);
    va_end(args);

    ESP_LOGE(TAG, "DOOM FATAL: %s", buffer);
    doom_port_show_fatal_error(buffer);
    doom_port_halt_forever();
}

/* -------------------------------------------------------------------------- */
/* Logging                                                                    */
/* -------------------------------------------------------------------------- */

int lprintf(OutputLevels level, const char *format, ...)
{
    char buffer[256];

    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);

    switch (level) {
        case LO_FATAL:
        case LO_ERROR:
            ESP_LOGE(TAG, "%s", buffer);
            break;

        case LO_WARN:
            ESP_LOGW(TAG, "%s", buffer);
            break;

        default:
            ESP_LOGI(TAG, "%s", buffer);
            break;
    }

    return 0;
}

/* -------------------------------------------------------------------------- */
/* Engine startup                                                             */
/* -------------------------------------------------------------------------- */

void doom_port_run(void)
{
    ESP_LOGI(TAG, "starting direct-boot GBADoom (240x240 ST7789 + 3 buttons)");

    /*
     * Initialize ST7789 before checking the WAD partition so any missing-WAD
     * error can be displayed clearly on both serial and the 240x240 LCD.
     */
    const esp_err_t lcd_err = st7789_init();
    if (lcd_err != ESP_OK) {
        ESP_LOGE(
            TAG,
            "ST7789 initialization failed: %s",
            esp_err_to_name(lcd_err));
    }

    /*
     * Validate and memory-map the IWAD directly from flash (no RAM copy).
     */
    const esp_err_t wad_err = doom_wad_init();
    if (wad_err != ESP_OK) {
        doom_port_show_wad_error(wad_err);
        doom_port_halt_forever();
    }

    ESP_LOGI(
        TAG,
        "save backend: non-persistent (empty reads, writes ignored)");

    if (!s_zone_initialized) {
        I_Error("Doom zone was not initialized before task creation");
    }

    /* Finalize display state and allocate the single 38.4 KiB framebuffer. */
    I_PreInitGraphics();

    const esp_err_t input_err = doom_input_init();
    if (input_err != ESP_OK) {
        I_Error(
            "3-button input initialization failed: %s",
            esp_err_to_name(input_err));
    }
    doom_input_reset();

    /* GBADoom stores most engine/game globals inside its zone. */
    InitGlobals();

    ESP_LOGI(TAG, "entering D_DoomMain()");
    D_DoomMain();

    I_Error("D_DoomMain returned unexpectedly");
}
