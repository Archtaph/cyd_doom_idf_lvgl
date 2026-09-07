/*
 * File     : wad_manager.h
 * Platform : ESP32-2432S028R CYD / ESP-IDF
 * Author   : Daniel Fridman (Schermaiolo)
 *
 * Browse and install CYD-compatible Doom IWADs from microSD.
 */

#pragma once

#include <stddef.h>

#include "esp_err.h"

#define WAD_MANAGER_SD_DIRECTORY "/sdcard/cyd-doom/wads"
#define WAD_MANAGER_NAME_MAX     96
#define WAD_MANAGER_PATH_MAX     192

typedef enum {
    WAD_MANAGER_PHASE_VALIDATING = 0,
    WAD_MANAGER_PHASE_ERASING,
    WAD_MANAGER_PHASE_WRITING,
    WAD_MANAGER_PHASE_VERIFYING,
} wad_manager_phase_t;

typedef void (*wad_manager_progress_cb_t)(
    wad_manager_phase_t phase,
    size_t current,
    size_t total,
    void *user_data);

/* Count .wad files in WAD_MANAGER_SD_DIRECTORY. */
esp_err_t wad_manager_count_sd_wads(size_t *count);

/*
 * Return the Nth .wad file found on the SD card.
 *
 * Directory order is used so the launcher can rescan the card instead of
 * keeping a persistent file list in internal RAM.
 */
esp_err_t wad_manager_get_sd_wad(
    size_t index,
    char *name,
    size_t name_size,
    char *path,
    size_t path_size,
    size_t *file_size);

/*
 * Validate and install one IWAD into the raw `wad` flash partition.
 *
 * The source is fully validated before the existing flash WAD is erased.  The
 * completed write is CRC32-verified against flash before success is returned.
 */
esp_err_t wad_manager_install_from_sd(
    const char *path,
    wad_manager_progress_cb_t progress_cb,
    void *user_data);
