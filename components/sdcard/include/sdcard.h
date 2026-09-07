/*
 * File     : sdcard.h
 * Platform : ESP32-2432S028R CYD / ESP-IDF
 * Author   : Daniel Fridman (Schermaiolo)
 *
 * Onboard CYD microSD card service using ESP-IDF SDSPI + FATFS.
 */

#pragma once

#include <stdbool.h>

#include "esp_err.h"

#define SDCARD_MOUNT_POINT "/sdcard"

/* Mount the onboard card at SDCARD_MOUNT_POINT. */
esp_err_t sdcard_mount(void);

/* Unmount the card and release the SPI3 host. */
void sdcard_unmount(void);

/* Return true while the FAT filesystem is mounted. */
bool sdcard_is_mounted(void);

