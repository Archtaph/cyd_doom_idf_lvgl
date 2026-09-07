/*
 * File     : board_config.h
 * Platform : ESP32-2432S028R CYD / ESP-IDF
 * Author   : Daniel Fridman (Schermaiolo)
 *
 * Verified pin mapping and display geometry for the ESP32-2432S028R CYD.
 *
 * The project keeps board-specific GPIO assignments in one place so the LCD,
 * touch, storage and input components do not duplicate hardware details.
 */

#pragma once

#include "driver/gpio.h"


/* -------------------------------------------------------------------------- */
/* Input feature switches                                                     */
/* -------------------------------------------------------------------------- */

/* Funduino is the default input. Set touch to 1 to enable XPT2046 input. */
#define BOARD_INPUT_ENABLE_CONTROLLER  1
#define BOARD_INPUT_ENABLE_TOUCH       0

/* -------------------------------------------------------------------------- */
/* ST7789 LCD                                                                 */
/* -------------------------------------------------------------------------- */

#define BOARD_LCD_PIN_MOSI       GPIO_NUM_13
#define BOARD_LCD_PIN_SCLK       GPIO_NUM_14
#define BOARD_LCD_PIN_CS         GPIO_NUM_15
#define BOARD_LCD_PIN_DC         GPIO_NUM_2
#define BOARD_LCD_PIN_BL         GPIO_NUM_21

/*
 * This board does not expose a dedicated LCD reset GPIO to the application.
 * The ST7789 driver therefore uses the controller's software-reset command.
 */

/* Logical landscape geometry used by Doom and the display driver. */
#define BOARD_LCD_WIDTH          320
#define BOARD_LCD_HEIGHT         240

/* -------------------------------------------------------------------------- */
/* XPT2046 resistive touch controller                                         */
/* -------------------------------------------------------------------------- */

/* Touch is wired to a separate SPI pin set from the LCD. */
#define BOARD_TOUCH_PIN_MOSI     GPIO_NUM_32
#define BOARD_TOUCH_PIN_MISO     GPIO_NUM_39
#define BOARD_TOUCH_PIN_SCLK     GPIO_NUM_25
#define BOARD_TOUCH_PIN_CS       GPIO_NUM_33
#define BOARD_TOUCH_PIN_IRQ      GPIO_NUM_36
/* -------------------------------------------------------------------------- */
/* microSD card (SDSPI)                                                       */
/* -------------------------------------------------------------------------- */

/*
 * The onboard card slot uses the ESP32's default VSPI pin set.  The touch
 * controller therefore runs on software SPI so this hardware host remains
 * available for the SD card.
 */
#define BOARD_SD_PIN_MOSI        GPIO_NUM_23
#define BOARD_SD_PIN_MISO        GPIO_NUM_19
#define BOARD_SD_PIN_SCLK        GPIO_NUM_18
#define BOARD_SD_PIN_CS          GPIO_NUM_5

/* -------------------------------------------------------------------------- */
/* External Funduino Joystick Shield V1.A                                    */
/* -------------------------------------------------------------------------- */

/*
 * One CYD expansion cable supplies 3.3 V/GND plus GPIO27 and GPIO22.
 * GPIO35 is taken from P3 with a separate soldered lead.
 *
 * Funduino mapping used by the controller component:
 *   X axis (A0 / X) -> GPIO35 / ADC1_CH7
 *   Y axis (A1 / Y) -> GPIO27 / ADC2_CH7
 *   stick button K  -> GPIO22 (active low)
 */
#define BOARD_CONTROLLER_PIN_X      GPIO_NUM_35
#define BOARD_CONTROLLER_PIN_Y      GPIO_NUM_27
#define BOARD_CONTROLLER_PIN_KEY    GPIO_NUM_22
