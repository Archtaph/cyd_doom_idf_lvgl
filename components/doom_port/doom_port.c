/*
 * File     : doom_port.c
 * Platform : ESP32-2432S028R CYD / ESP-IDF
 * Author   : Daniel Fridman (Schermaiolo)
 *
 * Platform adaptation layer between upstream GBADoom and ESP-IDF.
 *
 * This file implements the video, timing, logging, error and startup hooks
 * expected by GBADoom. Hardware-specific work is delegated to separate ESP-IDF
 * components so the upstream engine can remain unmodified.
 */

/*
 * GBADoom headers MUST come before ESP-IDF headers.
 *
 * GBADoom defines false/true as enum constants. Some modern
 * system headers define them as macros, so parsing GBADoom first
 * prevents that compatibility problem.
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
#include "controller_input.h"

#include <stdbool.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"

#include "lvgl_port.h"
#include "st7789.h"
#include "touch_input.h"


#define DOOM_TICRATE 35U

#define DOOM_BUFFER_WIDTH_SHORTS   120
#define DOOM_BUFFER_WIDTH_BYTES    240
#define DOOM_BUFFER_HEIGHT         160

#define DOOM_BUFFER_BYTES \
    (DOOM_BUFFER_WIDTH_SHORTS * \
     DOOM_BUFFER_HEIGHT * \
     sizeof(uint16_t))

static const char *TAG = "doom_port";

static uint16_t *s_doom_framebuffer = NULL;

static uint16_t s_doom_palette_wire[256];

static bool s_zone_initialized = false;


/*
 * Implemented by doom_wad.c.
 */
esp_err_t doom_wad_init(void);

/* Reserve GBADoom zone memory early, before launcher allocations can fragment internal RAM. */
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
/* Pixel / palette conversion                                                 */
/* -------------------------------------------------------------------------- */

/* Swap one RGB565 value into the byte order expected by the SPI wire stream. */
static uint16_t doom_rgb565_swap_bytes(
    uint16_t value)
{
    return (uint16_t)(
        (value >> 8) |
        (value << 8));
}


/* Convert one 24-bit Doom palette entry to native RGB565. */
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


/* Convert one 24-bit Doom palette entry directly to ST7789 wire-order RGB565. */
static uint16_t doom_rgb888_to_wire565(
    uint8_t red,
    uint8_t green,
    uint8_t blue)
{
    /*
     * Pre-swap once for the ST7789 wire.  LVGL owns the refresh/flush
     * lifecycle, while its Doom flush callback passes this lookup table to
     * the indexed ST7789 scaler/DMA transport.
     */
    return doom_rgb565_swap_bytes(
        doom_rgb888_to_rgb565(
            red,
            green,
            blue));
}


/* -------------------------------------------------------------------------- */
/* Video platform hooks                                                       */
/* -------------------------------------------------------------------------- */

/* Initialize the platform video state used by the GBADoom engine. */
void I_InitScreen_e32(void)
{
    ESP_LOGI(
        TAG,
        "initializing Doom display backend");

    if (!lvgl_port_is_ready()) {
        I_Error(
            "I_InitScreen_e32: LVGL display runtime is not ready");
    }

    /*
     * Recreate only the LCD transport after the launcher has released the SD
     * card.  LVGL's display object and draw buffer remain alive, but the panel
     * and SPI/DMA resources receive a cold initialization before gameplay.
     */
    ESP_LOGI(TAG, "reinitializing ST7789 for Doom gameplay");

    esp_err_t err = st7789_deinit();
    if (err != ESP_OK) {
        I_Error(
            "I_InitScreen_e32: ST7789 deinit failed: %s",
            esp_err_to_name(err));
    }

    err = st7789_init();
    if (err != ESP_OK) {
        I_Error(
            "I_InitScreen_e32: ST7789 reinit failed: %s",
            esp_err_to_name(err));
    }


    /*
     * Allocate the only Doom framebuffer immediately.
     *
     * I_PreInitGraphics() runs before the main Doom initialization so the
     * 38.4 KiB buffer is secured before
     * later engine allocations fragment the remaining ESP32 heap.
     */
    I_CreateBackBuffer_e32();


    ESP_LOGI(
        TAG,
        "Doom display backend ready");
}


/* Allocate the single indexed 240x160 Doom framebuffer from internal memory. */
void I_CreateBackBuffer_e32(void)
{
    if (s_doom_framebuffer != NULL) {
        return;
    }


    const uint32_t caps =
        MALLOC_CAP_INTERNAL |
        MALLOC_CAP_8BIT;

    s_doom_framebuffer =
        heap_caps_malloc(
            DOOM_BUFFER_BYTES,
            caps);


    if (s_doom_framebuffer == NULL) {
        I_Error(
            "I_CreateBackBuffer_e32: "
            "failed to allocate %u-byte framebuffer",
            (unsigned)DOOM_BUFFER_BYTES);
    }


    memset(
        s_doom_framebuffer,
        0,
        DOOM_BUFFER_BYTES);


    ESP_LOGI(
        TAG,
        "Doom framebuffer allocated: %u bytes",
        (unsigned)DOOM_BUFFER_BYTES);
}


/* Expose the indexed framebuffer through the pointer type expected by GBADoom. */
unsigned short *I_GetBackBuffer(void)
{
    return s_doom_framebuffer;
}


/* GBADoom uses one framebuffer on this port, so front and back pointers are identical. */
unsigned short *I_GetFrontBuffer(void)
{
    /*
     * Single-buffer architecture.
     *
     * A second 38.4 KiB framebuffer is avoided. Display transmission is already
     * overlapped with the ST7789 driver's small ping-pong DMA buffers.
     */
    return s_doom_framebuffer;
}


/* Return the native GBADoom framebuffer width. */
int I_GetVideoWidth_e32(void)
{
    return DOOM_BUFFER_WIDTH_SHORTS;
}


/* Return the native GBADoom framebuffer height. */
int I_GetVideoHeight_e32(void)
{
    return DOOM_BUFFER_HEIGHT;
}


/* Convert the active Doom PLAYPAL palette once into the RGB565 wire format used by the LCD path. */
void I_SetPallete_e32(
    const byte *palette)
{
    if (palette == NULL) {
        return;
    }


    for (int i = 0;
         i < 256;
         i++) {

        const uint8_t red =
            palette[i * 3 + 0];

        const uint8_t green =
            palette[i * 3 + 1];

        const uint8_t blue =
            palette[i * 3 + 2];


        s_doom_palette_wire[i] =
            doom_rgb888_to_wire565(
                red,
                green,
                blue);
    }
}


/*
 * Present the completed indexed Doom frame through LVGL invalidation and the
 * registered flush callback.
 */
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

        I_Error(
            "unexpected Doom framebuffer: %ux%u",
            width,
            height);
    }

    /* Rebuild the wire-order palette when GBADoom supplies one for the frame. */
    if (palette != NULL) {
        I_SetPallete_e32(palette);
    }

    /*
     * GBADoom's non-GBA renderer stores each palette index in
     * both bytes of a uint16_t pixel:
     *
     *     index | (index << 8)
     *
     * Therefore its 120x160 uint16_t framebuffer is also a
     * 240x160 byte-index stream.
     *
     * That is exactly the input format of the scaler we already
     * validated on hardware.
     */
    const esp_err_t err =
        lvgl_port_present_indexed8_scaled(
            src_buffer,
            DOOM_BUFFER_WIDTH_BYTES,
            DOOM_BUFFER_HEIGHT,
            DOOM_BUFFER_WIDTH_BYTES,
            s_doom_palette_wire);

    if (err != ESP_OK) {
        I_Error(
            "Doom frame presentation failed: %s",
            esp_err_to_name(err));
    }
}


/* -------------------------------------------------------------------------- */
/* Input                                                                      */
/* -------------------------------------------------------------------------- */

/* Poll the ESP32 input layer from the engine video/input cadence. */
void I_ProcessKeyEvents(void)
{
    doom_input_poll();

    /*
     * Keep Doom on its static title screen instead of entering the
     * classic attract-mode demo playback. D_StartTitle() still gets to
     * install TITLEPIC once; after that we prevent the page timer from
     * advancing into DEMO1/DEMO2/DEMO3.
     *
     * Starting or loading a real game changes gamestate away from
     * GS_DEMOSCREEN, so normal gameplay is unaffected.
     */
    if (_g->gamestate == GS_DEMOSCREEN) {
        _g->advancedemo = false;
        _g->pagetic = (int)(DOOM_TICRATE * 30U);
    }
}


/* -------------------------------------------------------------------------- */
/* Timing                                                                     */
/* -------------------------------------------------------------------------- */

/* Convert the monotonic ESP timer to Doom 35 Hz tics. */
static uint32_t doom_port_get_tics(void)
{
    const uint64_t us =
        (uint64_t)esp_timer_get_time();

    return (uint32_t)(
        (us * DOOM_TICRATE) /
        1000000ULL);
}


/*
 * Platform hook declared by i_system_e32.h.
 */
int I_GetTime_e32(void)
{
    return (int)doom_port_get_tics();
}


/*
 * r_hotpath.iwram.c uses clock() on non-GBA builds.
 *
 * CMake compiles that one upstream file with:
 *
 *     clock=doom_port_clock
 *
 * <time.h> therefore declares this function for that translation
 * unit without requiring any GBADoom source modification.
 */
clock_t doom_port_clock(void)
{
    const uint64_t us =
        (uint64_t)esp_timer_get_time();

    return (clock_t)(
        (us * (uint64_t)CLOCKS_PER_SEC) /
        1000000ULL);
}


/* -------------------------------------------------------------------------- */
/* System                                                                     */
/* -------------------------------------------------------------------------- */

/* Handle the upstream quit request without tearing down ESP-IDF runtime state unexpectedly. */
void I_Quit_e32(void)
{
    ESP_LOGI(
        TAG,
        "Doom requested restart");

    esp_restart();
}


/* Log a fatal GBADoom platform error and stop the gameplay task. */
void I_Error(
    const char *error,
    ...)
{
    char buffer[256];

    va_list args;

    va_start(
        args,
        error);

    vsnprintf(
        buffer,
        sizeof(buffer),
        error,
        args);

    va_end(args);


    ESP_LOGE(
        TAG,
        "DOOM FATAL: %s",
        buffer);

    abort();
}


/* -------------------------------------------------------------------------- */
/* Logging                                                                    */
/* -------------------------------------------------------------------------- */

/* Route the upstream logging function through ESP-IDF logging. */
int lprintf(
    OutputLevels level,
    const char *format,
    ...)
{
    char buffer[256];

    va_list args;

    va_start(
        args,
        format);

    vsnprintf(
        buffer,
        sizeof(buffer),
        format,
        args);

    va_end(args);


    switch (level) {

        case LO_FATAL:
        case LO_ERROR:

            ESP_LOGE(
                TAG,
                "%s",
                buffer);

            break;


        case LO_WARN:

            ESP_LOGW(
                TAG,
                "%s",
                buffer);

            break;


        default:

            ESP_LOGI(
                TAG,
                "%s",
                buffer);

            break;
    }


    return 0;
}


/* -------------------------------------------------------------------------- */
/* Engine startup                                                             */
/* -------------------------------------------------------------------------- */

/* Finalize hardware resources, map the IWAD, initialize GBADoom, and enter the engine main loop. */
void doom_port_run(void)
{
    ESP_LOGI(TAG, "starting GBADoom");

    /*
     * The WAD remains in flash.
     *
     * No multi-megabyte WAD copy is made into internal RAM.
     */
    const esp_err_t wad_err =
        doom_wad_init();

    if (wad_err != ESP_OK) {
        I_Error(
            "unable to initialize IWAD: %s",
            esp_err_to_name(wad_err));
    }


    ESP_LOGI(
        TAG,
        "save backend: non-persistent "
        "(empty reads, writes ignored)");


    /*
     * The zone must already have been reserved by app_main() before the Doom
     * task stack and display resources could fragment internal RAM.
     */
    if (!s_zone_initialized) {
        I_Error(
            "Doom zone was not initialized before task creation");
    }


    /*
     * Initializes ST7789, DMA buffers and our single 38.4 KiB
     * Doom framebuffer.
     */
    I_PreInitGraphics();

    ESP_LOGI(
        TAG,
        "Doom renderer: LVGL flush -> indexed-I8 ST7789/DMA");

    esp_err_t touch_err = ESP_ERR_NOT_SUPPORTED;
    esp_err_t controller_err = ESP_ERR_NOT_SUPPORTED;

    if (BOARD_INPUT_ENABLE_TOUCH) {
        /*
         * Touch uses its own software-SPI bus.  Keep it optional so the
         * physical controller can be tested without any touch activity.
         */
        touch_err = touch_input_init();

        if (touch_err != ESP_OK) {
            I_Error(
                "touch initialization failed: %s",
                esp_err_to_name(touch_err));
        }
    }

    if (BOARD_INPUT_ENABLE_CONTROLLER) {
        /*
         * launcher_run() normally initialized and calibrated this already.
         * controller_input_init() is idempotent, so Doom can safely call it
         * again and retain the same center calibration.
         */
        controller_err = controller_input_init();

        if (controller_err != ESP_OK) {
            ESP_LOGW(
                TAG,
                "physical controller unavailable: %s",
                esp_err_to_name(controller_err));
        }
    }

    doom_input_reset();

    if (controller_err == ESP_OK && touch_err == ESP_OK) {
        ESP_LOGI(TAG, "touch + physical joystick controls enabled");
    }
    else if (controller_err == ESP_OK) {
        ESP_LOGI(TAG, "physical joystick controls enabled (touch disabled)");
    }
    else if (touch_err == ESP_OK) {
        ESP_LOGI(TAG, "touch controls enabled");
    }
    else {
        ESP_LOGW(TAG, "no gameplay input backend is available");
    }

    /*
     * GBADoom stores most engine/game globals inside its zone.
     */
    InitGlobals();


    ESP_LOGI(TAG, "entering D_DoomMain()");

    /* D_DoomMain() initializes the engine and normally never returns. */
    D_DoomMain();


    I_Error(
        "D_DoomMain returned unexpectedly");
}
