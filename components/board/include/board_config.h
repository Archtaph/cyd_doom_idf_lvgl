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
#define BOARD_BUTTON_ADC_SAMPLES        4U
#endif

/*
 * CALIBRATED (実測確定: 未押下 + 単押し3種 + 2ボタン同時押し3種 = 全7範囲)
 * 12-bit ADC raw threshold windows (0..4095, GPIO4 / ADC2_CH0, 12dB attenuation).
 *
 * Measured hardware values (pull-down ladder: idle near 0):
 *   - None         (未押下)  : 0
 *   - Red          (赤)      : 600..700   (center 650)
 *   - Yellow       (黄)      : 1500
 *   - Yellow + Red (黄+赤)   : 1800..1900 (center 1850)
 *   - Green        (緑)      : 2300
 *   - Green + Red  (緑+赤)   : 2400..2500 (center 2450)
 *   - Yellow+Green (黄+緑)   : 2600..2700 (center 2650)
 *   - All 3 buttons(3つ全部) : 2700..2800 (unclassified / >= 2701)
 *
 * Notes:
 *   - All 7 ranges are partitioned at midpoints of adjacent measured values
 *     with no overlap:
 *       NONE 0..300, RED 301..1075, YELLOW 1076..1675,
 *       YELLOW_RED 1676..2075, GREEN 2076..2375, GREEN_RED 2376..2550,
 *       YELLOW_GREEN 2551..2700.
 *   - Values >= 2701 (including pressing all 3 buttons at 2700..2800) are
 *     treated as unclassified.
 *   - CAUTION: Green alone (~2300) and Green+Red (~2400..2500) are close in
 *     ADC value, so misclassification between GREEN and GREEN_RED may occur
 *     depending on noise, press stability, or hardware variance.
 *   - To re-calibrate on another board/wiring, monitor serial "ADC cal: raw=..."
 *     / "ADC unclassified level: raw=..." at 115200 bps and adjust MIN/MAX
 *     below (or set MIN/MAX to -1 to disable a chord).
 */

/* --- Calibrated (実測確定): 7 non-overlapping ranges in ascending ADC order --- */
#ifndef BOARD_BUTTON_ADC_NONE_MIN
#define BOARD_BUTTON_ADC_NONE_MIN           0      /* 確定: 未押下 (実測: 0) */
#endif
#ifndef BOARD_BUTTON_ADC_NONE_MAX
#define BOARD_BUTTON_ADC_NONE_MAX           300    /* 確定: 0と赤下端600の中点 */
#endif

#ifndef BOARD_BUTTON_ADC_RED_MIN
#define BOARD_BUTTON_ADC_RED_MIN            301    /* 確定: 赤 (実測: 600..700, 中心650) */
#endif
#ifndef BOARD_BUTTON_ADC_RED_MAX
#define BOARD_BUTTON_ADC_RED_MAX            1075   /* 確定: 650と1500の中点 */
#endif

#ifndef BOARD_BUTTON_ADC_YELLOW_MIN
#define BOARD_BUTTON_ADC_YELLOW_MIN         1076   /* 確定: 黄 (実測: 1500) */
#endif
#ifndef BOARD_BUTTON_ADC_YELLOW_MAX
#define BOARD_BUTTON_ADC_YELLOW_MAX         1675   /* 確定: 1500と黄+赤1850の中点 */
#endif

#ifndef BOARD_BUTTON_ADC_YELLOW_RED_MIN
#define BOARD_BUTTON_ADC_YELLOW_RED_MIN     1676   /* 確定: 黄+赤 (実測: 1800..1900, 中心1850) */
#endif
#ifndef BOARD_BUTTON_ADC_YELLOW_RED_MAX
#define BOARD_BUTTON_ADC_YELLOW_RED_MAX     2075   /* 確定: 黄+赤1850と緑2300の中点 */
#endif

#ifndef BOARD_BUTTON_ADC_GREEN_MIN
#define BOARD_BUTTON_ADC_GREEN_MIN          2076   /* 確定: 緑 (実測: 2300) */
#endif
#ifndef BOARD_BUTTON_ADC_GREEN_MAX
#define BOARD_BUTTON_ADC_GREEN_MAX          2375   /* 確定: 緑2300と緑+赤2450の中点 (近接のため誤判定注意) */
#endif

#ifndef BOARD_BUTTON_ADC_GREEN_RED_MIN
#define BOARD_BUTTON_ADC_GREEN_RED_MIN      2376   /* 確定: 緑+赤 (実測: 2400..2500 / 緑単独2300と近接のため誤判定注意) */
#endif
#ifndef BOARD_BUTTON_ADC_GREEN_RED_MAX
#define BOARD_BUTTON_ADC_GREEN_RED_MAX      2550   /* 確定: 緑+赤2450と黄+緑2650の中点 */
#endif

#ifndef BOARD_BUTTON_ADC_YELLOW_GREEN_MIN
#define BOARD_BUTTON_ADC_YELLOW_GREEN_MIN   2551   /* 確定: 黄+緑 (実測: 2600..2700, 中心2650) */
#endif
#ifndef BOARD_BUTTON_ADC_YELLOW_GREEN_MAX
#define BOARD_BUTTON_ADC_YELLOW_GREEN_MAX   2700   /* 確定: 2701以上は未分類 (3つ全部 2700..2800 を含む) */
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
#define BOARD_BUTTON_DEBOUNCE_MS         12U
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

/*
 * Hold-state hysteresis, unclassified drift tolerance, and menu chord hold:
 *   - While a button is stably held, widen its ADC acceptance window without
 *     encroaching on NONE (0..300) or adjacent measured chord levels.
 *   - GREEN's upper hysteresis stays below measured GREEN+RED (2400..2500);
 *     short GREEN->GREEN+RED drift (< MENU_HOLD_MS) is additionally absorbed
 *     by the gesture state machine so right-turn stays uninterrupted.
 *   - Transient UNCLASSIFIED readings during a hold do not drop to NONE until
 *     UNCLASSIFIED_HOLD_MS elapses (explicit NONE releases immediately).
 *   - GREEN+RED toggles the menu only after holding >= MENU_HOLD_MS (400ms).
 */
#ifndef BOARD_BUTTON_ADC_HOLD_HYST
#define BOARD_BUTTON_ADC_HOLD_HYST            50
#endif

#ifndef BOARD_BUTTON_ADC_GREEN_HOLD_HYST
#define BOARD_BUTTON_ADC_GREEN_HOLD_HYST      20
#endif

#ifndef BOARD_BUTTON_ADC_GREEN_RED_HOLD_HYST
#define BOARD_BUTTON_ADC_GREEN_RED_HOLD_HYST  15
#endif

#ifndef BOARD_BUTTON_UNCLASSIFIED_HOLD_MS
#define BOARD_BUTTON_UNCLASSIFIED_HOLD_MS     500U
#endif

#ifndef BOARD_BUTTON_MENU_HOLD_MS
#define BOARD_BUTTON_MENU_HOLD_MS             400U
#endif
