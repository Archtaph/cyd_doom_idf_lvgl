/*
 * File     : board_config.h
 * Platform : Classic ESP32 (ESP-WROOM-32, no PSRAM, 4MB Flash) / ESP-IDF
 * Upstream : Daniel Fridman (Schermaiolo) — schermaiolo/cyd_doom_idf_lvgl
 *
 * Pin mapping, display geometry, SPI speed, scaling mode, and analog 3-button
 * input configuration for:
 *   - Classic ESP32 dev board (ESP-WROOM-32, all wiring on right-side header
 *     pins only: LCD + analog button SIG on GPIO4 / ADC2_CH0)
 *   - GMT130-V1.0 1.3" IPS 240x240 ST7789 LCD (no CS pin, RES=GPIO2, BLK=3V3)
 *   - OPEN-SMART Analog Button (3-pin GND/VCC/SIG resistor-ladder 3-button board)
 */

#pragma once

#include "driver/gpio.h"
#include "driver/spi_common.h"
#include "esp_adc/adc_oneshot.h"

/* -------------------------------------------------------------------------- */
/* ST7789 240x240 IPS LCD (GMT130-V1.0, CS-less)                              */
/* -------------------------------------------------------------------------- */

/*
 * Use VSPI (SPI3_HOST) with its native IOMUX pins (SCLK=GPIO18, MOSI=GPIO23).
 * Native IOMUX routing is required on classic ESP32 to support 80 MHz SPI.
 */
#define BOARD_LCD_SPI_HOST       SPI3_HOST

#define BOARD_LCD_PIN_SCLK       GPIO_NUM_18
#define BOARD_LCD_PIN_MOSI       GPIO_NUM_23
#define BOARD_LCD_PIN_CS         GPIO_NUM_NC   /* GMT130-V1.0 has no CS pin */
#define BOARD_LCD_PIN_DC         GPIO_NUM_21
#define BOARD_LCD_PIN_RST        GPIO_NUM_2    /* Strapping pin: high-Z LCD RES input, driven after boot */
#define BOARD_LCD_PIN_BL         GPIO_NUM_NC   /* BLK wired directly to 3V3 */

/* Physical panel dimensions. */
#define BOARD_LCD_WIDTH          240
#define BOARD_LCD_HEIGHT         240

/*
 * SPI clock switch:
 *   0 (default) : 40 MHz
 *   1           : 80 MHz (verified on hardware over VSPI IOMUX pins 18/23)
 */
#ifndef BOARD_LCD_SPI_80MHZ
#define BOARD_LCD_SPI_80MHZ      0
#endif

#if BOARD_LCD_SPI_80MHZ
#define BOARD_LCD_SPI_CLOCK_HZ   (80 * 1000 * 1000)
#else
#define BOARD_LCD_SPI_CLOCK_HZ   (40 * 1000 * 1000)
#endif

/*
 * GBADoom (240x160) presentation mode on the 240x240 panel:
 *   0 (default) : Fullscreen stretch (240x160 -> 240x240)
 *   1           : Letterbox 1:1 (240x160 centered vertically, 40px black bars)
 */
#ifndef BOARD_LCD_LETTERBOX
#define BOARD_LCD_LETTERBOX      0
#endif

/*
 * GMT130-V1.0 (CS-less ST7789 IPS) controller parameters.
 *
 * - CS-less ST7789 panels require SPI Mode 3 (CPOL=1, CPHA=1) so the clock
 *   idles high and stays synchronized without a hardware CS edge.
 * - IPS ST7789 panels normally require display inversion (INVON = 0x21).
 * - For 180-degree rotation on 240x240 ST7789 (240x320 GRAM), set:
 *     BOARD_LCD_MADCTL=0xC0, BOARD_LCD_Y_OFFSET=80
 */
#ifndef BOARD_LCD_SPI_MODE
#define BOARD_LCD_SPI_MODE       3
#endif

#ifndef BOARD_LCD_INVERT_COLORS
#define BOARD_LCD_INVERT_COLORS  1
#endif

#ifndef BOARD_LCD_MADCTL
#define BOARD_LCD_MADCTL         0x00
#endif

#ifndef BOARD_LCD_X_OFFSET
#define BOARD_LCD_X_OFFSET       0
#endif

#ifndef BOARD_LCD_Y_OFFSET
#define BOARD_LCD_Y_OFFSET       0
#endif

#ifndef BOARD_LCD_MIRROR_X
#define BOARD_LCD_MIRROR_X       0
#endif

/* -------------------------------------------------------------------------- */
/* OPEN-SMART Analog Button (3-pin GND/VCC/SIG resistor ladder on GPIO4)      */
/* -------------------------------------------------------------------------- */

/*
 * Wiring (right-side header pins only):
 *   Button board GND -> ESP32 GND
 *   Button board VCC -> ESP32 3V3
 *   Button board SIG -> ESP32 GPIO4 (ADC2_CH0)
 *
 * Note: Wi-Fi is unused in this firmware, so ADC2 is available without conflict.
 */
#define BOARD_BUTTON_ADC_PIN            GPIO_NUM_4
#define BOARD_BUTTON_ADC_UNIT           ADC_UNIT_2
#define BOARD_BUTTON_ADC_CHANNEL        ADC_CHANNEL_0
#define BOARD_BUTTON_ADC_ATTEN          ADC_ATTEN_DB_12
#define BOARD_BUTTON_ADC_BITWIDTH       ADC_BITWIDTH_DEFAULT

/* Number of ADC oneshot samples averaged per poll (trimmed mean when >= 4). */
#ifndef BOARD_BUTTON_ADC_SAMPLES
#define BOARD_BUTTON_ADC_SAMPLES        8U
#endif

/*
 * PROVISIONAL (UNMEASURED / 仮置き) 12-bit ADC raw threshold windows (0..4095).
 *
 * IMPORTANT:
 *   Actual resistor-ladder voltages for this OPEN-SMART board have NOT been
 *   measured on hardware yet. The ranges below are provisional placeholders
 *   assuming pull-up idle near 3V3 (~4095) and distinct non-overlapping bands
 *   for each single button and 2-button simultaneous press.
 *
 * Calibration workflow:
 *   1. Flash and open serial monitor (115200 bps).
 *   2. Observe "ADC cal: raw=..." / "ADC unclassified level: raw=..." logs
 *      for idle, Green, Yellow, Red, and each 2-button simultaneous press.
 *   3. Update the MIN/MAX windows below (or set MIN/MAX to -1 to disable a
 *      combination if the resistor ladder cannot distinguish that chord).
 *      If the board idles near 0 (pull-down), adjust all ranges accordingly.
 */
#ifndef BOARD_BUTTON_ADC_NONE_MIN
#define BOARD_BUTTON_ADC_NONE_MIN           3700
#endif
#ifndef BOARD_BUTTON_ADC_NONE_MAX
#define BOARD_BUTTON_ADC_NONE_MAX           4095
#endif

#ifndef BOARD_BUTTON_ADC_GREEN_MIN
#define BOARD_BUTTON_ADC_GREEN_MIN          2600
#endif
#ifndef BOARD_BUTTON_ADC_GREEN_MAX
#define BOARD_BUTTON_ADC_GREEN_MAX          3200
#endif

#ifndef BOARD_BUTTON_ADC_YELLOW_MIN
#define BOARD_BUTTON_ADC_YELLOW_MIN         1700
#endif
#ifndef BOARD_BUTTON_ADC_YELLOW_MAX
#define BOARD_BUTTON_ADC_YELLOW_MAX         2200
#endif

#ifndef BOARD_BUTTON_ADC_YELLOW_GREEN_MIN
#define BOARD_BUTTON_ADC_YELLOW_GREEN_MIN   1350
#endif
#ifndef BOARD_BUTTON_ADC_YELLOW_GREEN_MAX
#define BOARD_BUTTON_ADC_YELLOW_GREEN_MAX   1650
#endif

#ifndef BOARD_BUTTON_ADC_RED_MIN
#define BOARD_BUTTON_ADC_RED_MIN            900
#endif
#ifndef BOARD_BUTTON_ADC_RED_MAX
#define BOARD_BUTTON_ADC_RED_MAX            1300
#endif

#ifndef BOARD_BUTTON_ADC_GREEN_RED_MIN
#define BOARD_BUTTON_ADC_GREEN_RED_MIN      450
#endif
#ifndef BOARD_BUTTON_ADC_GREEN_RED_MAX
#define BOARD_BUTTON_ADC_GREEN_RED_MAX      800
#endif

#ifndef BOARD_BUTTON_ADC_YELLOW_RED_MIN
#define BOARD_BUTTON_ADC_YELLOW_RED_MIN     0
#endif
#ifndef BOARD_BUTTON_ADC_YELLOW_RED_MAX
#define BOARD_BUTTON_ADC_YELLOW_RED_MAX     350
#endif

/*
 * Serial calibration logging:
 *   - Periodically prints averaged ADC raw values every INTERVAL_MS.
 *   - Prints immediately when the raw value shifts by >= DELTA counts or
 *     when the classified/debounced button state changes.
 *   - Unclassified levels are always logged even if CAL_LOG_ENABLE is 0.
 */
#ifndef BOARD_BUTTON_ADC_CAL_LOG_ENABLE
#define BOARD_BUTTON_ADC_CAL_LOG_ENABLE         1
#endif

#ifndef BOARD_BUTTON_ADC_CAL_LOG_INTERVAL_MS
#define BOARD_BUTTON_ADC_CAL_LOG_INTERVAL_MS    1000U
#endif

#ifndef BOARD_BUTTON_ADC_CAL_LOG_DELTA
#define BOARD_BUTTON_ADC_CAL_LOG_DELTA          40
#endif

/* Debounce and gesture timing (milliseconds / confirmation polls). */
#ifndef BOARD_BUTTON_DEBOUNCE_MS
#define BOARD_BUTTON_DEBOUNCE_MS         25U
#endif

#ifndef BOARD_BUTTON_DEBOUNCE_SAMPLES
#define BOARD_BUTTON_DEBOUNCE_SAMPLES    2U
#endif

#ifndef BOARD_BUTTON_CHORD_WINDOW_MS
#define BOARD_BUTTON_CHORD_WINDOW_MS     70U
#endif

#ifndef BOARD_BUTTON_LONG_PRESS_MS
#define BOARD_BUTTON_LONG_PRESS_MS       280U
#endif

#ifndef BOARD_BUTTON_PULSE_MS
#define BOARD_BUTTON_PULSE_MS            90U
#endif

#ifndef BOARD_BUTTON_MENU_PULSE_MS
#define BOARD_BUTTON_MENU_PULSE_MS       45U
#endif

#ifndef BOARD_BUTTON_MENU_REPEAT_DELAY_MS
#define BOARD_BUTTON_MENU_REPEAT_DELAY_MS 420U
#endif

#ifndef BOARD_BUTTON_MENU_REPEAT_MS
#define BOARD_BUTTON_MENU_REPEAT_MS      180U
#endif
