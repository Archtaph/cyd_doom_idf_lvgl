/*
 * File     : launcher.h
 * Platform : ESP32-2432S028R CYD / ESP-IDF
 * Author   : Daniel Fridman (Schermaiolo)
 *
 * LVGL front end used to select/install a WAD before GBADoom starts.
 */

#pragma once

#include "esp_err.h"

/* Run the launcher until the user requests gameplay. */
esp_err_t launcher_run(void);
