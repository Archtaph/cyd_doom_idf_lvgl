/*
 * File     : wad_manager.c
 * Platform : ESP32-2432S028R CYD / ESP-IDF
 * Author   : Daniel Fridman (Schermaiolo)
 *
 * SD -> raw-flash installer for the CYD Doom WAD partition.
 */

#include "wad_manager.h"

#include <dirent.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "esp_partition.h"

#include "sdcard.h"

#define DOOM_WAD_SUBTYPE            ((esp_partition_subtype_t)0x41)
#define WAD_HEADER_BYTES            12U
#define WAD_DIRECTORY_ENTRY_BYTES   16U
#define WAD_COPY_CHUNK_BYTES        4096U
#define WAD_ERASE_CHUNK_BYTES       (64U * 1024U)
#define WAD_PROGRESS_BYTES          (64U * 1024U)

static const char *TAG = "wad_manager";

/* Decode one little-endian 32-bit WAD field without relying on host alignment. */
static uint32_t read_le32(const uint8_t *p)
{
    return
        ((uint32_t)p[0]) |
        ((uint32_t)p[1] << 8) |
        ((uint32_t)p[2] << 16) |
        ((uint32_t)p[3] << 24);
}

/* Check a directory entry for a case-insensitive .wad extension. */
static bool has_wad_extension(const char *name)
{
    if (name == NULL) {
        return false;
    }

    const size_t length = strlen(name);
    if (length < 4) {
        return false;
    }

    const char *ext = &name[length - 4];

    return
        ext[0] == '.' &&
        (ext[1] == 'w' || ext[1] == 'W') &&
        (ext[2] == 'a' || ext[2] == 'A') &&
        (ext[3] == 'd' || ext[3] == 'D');
}

/* Measure a file while restoring its position to the start for subsequent validation. */
static esp_err_t file_size_bytes(
    FILE *file,
    size_t *size)
{
    if (file == NULL || size == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (fseek(file, 0, SEEK_END) != 0) {
        return ESP_FAIL;
    }

    const long end = ftell(file);
    if (end < 0) {
        return ESP_FAIL;
    }

    if (fseek(file, 0, SEEK_SET) != 0) {
        return ESP_FAIL;
    }

    *size = (size_t)end;
    return ESP_OK;
}

/* Compare an 8-byte WAD lump name against a zero-padded ASCII name. */
static bool wad_name_equals(
    const uint8_t entry_name[8],
    const char *wanted)
{
    uint8_t padded[8] = {0};
    const size_t length = strlen(wanted);

    if (length > sizeof(padded)) {
        return false;
    }

    memcpy(padded, wanted, length);
    return memcmp(entry_name, padded, sizeof(padded)) == 0;
}

/*
 * Validate the complete directory before erasing the installed game.
 *
 * Only Doom-1-style IWADs with the minimum lumps required by this no-PSRAM
 * GBADoom build are accepted.  A syntactically valid arbitrary WAD
 * is not necessarily safe for this constrained port.
 */
static esp_err_t validate_iwad(
    FILE *file,
    size_t file_size,
    size_t partition_size)
{
    if (file_size < WAD_HEADER_BYTES || file_size > partition_size) {
        ESP_LOGE(
            TAG,
            "WAD size %u does not fit partition %u",
            (unsigned)file_size,
            (unsigned)partition_size);
        return ESP_ERR_INVALID_SIZE;
    }

    uint8_t header[WAD_HEADER_BYTES];

    if (fread(header, 1, sizeof(header), file) != sizeof(header)) {
        return ESP_FAIL;
    }

    if (memcmp(header, "IWAD", 4) != 0) {
        ESP_LOGE(TAG, "only IWAD files are supported");
        return ESP_ERR_INVALID_RESPONSE;
    }

    const uint32_t num_lumps = read_le32(&header[4]);
    const uint32_t directory_offset = read_le32(&header[8]);

    if (directory_offset > file_size ||
        num_lumps >
            (file_size - directory_offset) /
            WAD_DIRECTORY_ENTRY_BYTES) {

        ESP_LOGE(TAG, "invalid WAD directory");
        return ESP_ERR_INVALID_SIZE;
    }

    if (fseek(file, (long)directory_offset, SEEK_SET) != 0) {
        return ESP_FAIL;
    }

    bool have_playpal = false;
    bool have_colormap = false;
    bool have_pnames = false;
    bool have_texture1 = false;
    bool have_titlepic = false;
    bool have_e1m1 = false;

    uint8_t entry[WAD_DIRECTORY_ENTRY_BYTES];

    for (uint32_t i = 0; i < num_lumps; i++) {
        if (fread(entry, 1, sizeof(entry), file) != sizeof(entry)) {
            return ESP_FAIL;
        }

        const uint32_t file_pos = read_le32(&entry[0]);
        const uint32_t lump_size = read_le32(&entry[4]);
        const uint64_t end =
            (uint64_t)file_pos + (uint64_t)lump_size;

        if (end > file_size) {
            ESP_LOGE(TAG, "lump %u extends outside WAD", (unsigned)i);
            return ESP_ERR_INVALID_SIZE;
        }

        const uint8_t *name = &entry[8];

        have_playpal |= wad_name_equals(name, "PLAYPAL");
        have_colormap |= wad_name_equals(name, "COLORMAP");
        have_pnames |= wad_name_equals(name, "PNAMES");
        have_texture1 |= wad_name_equals(name, "TEXTURE1");
        have_titlepic |= wad_name_equals(name, "TITLEPIC");
        have_e1m1 |= wad_name_equals(name, "E1M1");
    }

    if (!have_playpal ||
        !have_colormap ||
        !have_pnames ||
        !have_texture1 ||
        !have_titlepic ||
        !have_e1m1) {

        ESP_LOGE(
            TAG,
            "IWAD is valid but not compatible with this CYD Doom build");
        return ESP_ERR_NOT_SUPPORTED;
    }

    if (fseek(file, 0, SEEK_SET) != 0) {
        return ESP_FAIL;
    }

    ESP_LOGI(
        TAG,
        "validated IWAD: size=%u lumps=%u",
        (unsigned)file_size,
        (unsigned)num_lumps);

    return ESP_OK;
}

/* Update the installation CRC32 used to verify the copied flash image. */
static uint32_t crc32_update(
    uint32_t crc,
    const uint8_t *data,
    size_t length)
{
    for (size_t i = 0; i < length; i++) {
        crc ^= data[i];

        for (unsigned bit = 0; bit < 8; bit++) {
            const uint32_t mask =
                (uint32_t)-(int32_t)(crc & 1U);

            crc =
                (crc >> 1) ^
                (0xEDB88320U & mask);
        }
    }

    return crc;
}

/* Invoke the optional launcher progress callback only when one was supplied. */
static void report_progress(
    wad_manager_progress_cb_t callback,
    wad_manager_phase_t phase,
    size_t current,
    size_t total,
    void *user_data)
{
    if (callback != NULL) {
        callback(
            phase,
            current,
            total,
            user_data);
    }
}

/* Count installable .wad files in the configured microSD directory. */
esp_err_t wad_manager_count_sd_wads(size_t *count)
{
    if (count == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    *count = 0;

    if (!sdcard_is_mounted()) {
        return ESP_ERR_INVALID_STATE;
    }

    DIR *directory = opendir(WAD_MANAGER_SD_DIRECTORY);
    if (directory == NULL) {
        ESP_LOGW(
            TAG,
            "WAD directory not found: %s",
            WAD_MANAGER_SD_DIRECTORY);
        return ESP_ERR_NOT_FOUND;
    }

    struct dirent *entry = NULL;

    while ((entry = readdir(directory)) != NULL) {
        if (has_wad_extension(entry->d_name)) {
            (*count)++;
        }
    }

    closedir(directory);
    return ESP_OK;
}

/* Return the path, name, and size of the selected WAD using directory-order indexing. */
esp_err_t wad_manager_get_sd_wad(
    size_t index,
    char *name,
    size_t name_size,
    char *path,
    size_t path_size,
    size_t *file_size)
{
    if (name == NULL || name_size == 0 ||
        path == NULL || path_size == 0) {

        return ESP_ERR_INVALID_ARG;
    }

    if (!sdcard_is_mounted()) {
        return ESP_ERR_INVALID_STATE;
    }

    DIR *directory = opendir(WAD_MANAGER_SD_DIRECTORY);
    if (directory == NULL) {
        return ESP_ERR_NOT_FOUND;
    }

    size_t current = 0;
    esp_err_t result = ESP_ERR_NOT_FOUND;
    struct dirent *entry = NULL;

    while ((entry = readdir(directory)) != NULL) {
        if (!has_wad_extension(entry->d_name)) {
            continue;
        }

        if (current++ != index) {
            continue;
        }

        const int name_written =
            snprintf(name, name_size, "%s", entry->d_name);

        const int path_written =
            snprintf(
                path,
                path_size,
                "%s/%s",
                WAD_MANAGER_SD_DIRECTORY,
                entry->d_name);

        if (name_written < 0 ||
            (size_t)name_written >= name_size ||
            path_written < 0 ||
            (size_t)path_written >= path_size) {

            result = ESP_ERR_INVALID_SIZE;
            break;
        }

        if (file_size != NULL) {
            FILE *file = fopen(path, "rb");

            if (file == NULL) {
                result = ESP_FAIL;
                break;
            }

            result = file_size_bytes(file, file_size);
            fclose(file);

            if (result != ESP_OK) {
                break;
            }
        }

        result = ESP_OK;
        break;
    }

    closedir(directory);
    return result;
}

/* Validate an IWAD completely before erasing, copy it to raw flash, and verify the CRC. */
esp_err_t wad_manager_install_from_sd(
    const char *path,
    wad_manager_progress_cb_t progress_cb,
    void *user_data)
{
    if (path == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (!sdcard_is_mounted()) {
        return ESP_ERR_INVALID_STATE;
    }

    const esp_partition_t *partition =
        esp_partition_find_first(
            ESP_PARTITION_TYPE_DATA,
            DOOM_WAD_SUBTYPE,
            "wad");

    if (partition == NULL) {
        ESP_LOGE(TAG, "partition 'wad' not found");
        return ESP_ERR_NOT_FOUND;
    }

    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        ESP_LOGE(TAG, "unable to open %s", path);
        return ESP_FAIL;
    }

    size_t file_size = 0;
    esp_err_t err = file_size_bytes(file, &file_size);

    if (err == ESP_OK) {
        report_progress(
            progress_cb,
            WAD_MANAGER_PHASE_VALIDATING,
            0,
            file_size,
            user_data);

        err =
            validate_iwad(
                file,
                file_size,
                partition->size);
    }

    if (err != ESP_OK) {
        fclose(file);
        return err;
    }

    uint8_t *buffer = malloc(WAD_COPY_CHUNK_BYTES);
    if (buffer == NULL) {
        fclose(file);
        return ESP_ERR_NO_MEM;
    }

    report_progress(
        progress_cb,
        WAD_MANAGER_PHASE_ERASING,
        0,
        partition->size,
        user_data);

    size_t erased = 0;

    while (erased < partition->size) {
        size_t erase_bytes = partition->size - erased;

        if (erase_bytes > WAD_ERASE_CHUNK_BYTES) {
            erase_bytes = WAD_ERASE_CHUNK_BYTES;
        }

        err =
            esp_partition_erase_range(
                partition,
                erased,
                erase_bytes);

        if (err != ESP_OK) {
            ESP_LOGE(
                TAG,
                "WAD partition erase failed at offset %u: %s",
                (unsigned)erased,
                esp_err_to_name(err));
            goto cleanup;
        }

        erased += erase_bytes;

        report_progress(
            progress_cb,
            WAD_MANAGER_PHASE_ERASING,
            erased,
            partition->size,
            user_data);
    }

    if (fseek(file, 0, SEEK_SET) != 0) {
        err = ESP_FAIL;
        goto cleanup;
    }

    uint32_t source_crc = 0xFFFFFFFFU;
    size_t written = 0;

    while (written < file_size) {
        size_t request = file_size - written;
        if (request > WAD_COPY_CHUNK_BYTES) {
            request = WAD_COPY_CHUNK_BYTES;
        }

        const size_t got = fread(buffer, 1, request, file);
        if (got != request) {
            ESP_LOGE(TAG, "SD read failed at offset %u", (unsigned)written);
            err = ESP_FAIL;
            goto cleanup;
        }

        source_crc = crc32_update(source_crc, buffer, got);

        err =
            esp_partition_write(
                partition,
                written,
                buffer,
                got);

        if (err != ESP_OK) {
            ESP_LOGE(
                TAG,
                "flash write failed at offset %u: %s",
                (unsigned)written,
                esp_err_to_name(err));
            goto cleanup;
        }

        written += got;

        if (written == file_size ||
            (written % WAD_PROGRESS_BYTES) < got) {

            report_progress(
                progress_cb,
                WAD_MANAGER_PHASE_WRITING,
                written,
                file_size,
                user_data);
        }
    }

    source_crc ^= 0xFFFFFFFFU;

    uint32_t flash_crc = 0xFFFFFFFFU;
    size_t verified = 0;

    while (verified < file_size) {
        size_t request = file_size - verified;
        if (request > WAD_COPY_CHUNK_BYTES) {
            request = WAD_COPY_CHUNK_BYTES;
        }

        err =
            esp_partition_read(
                partition,
                verified,
                buffer,
                request);

        if (err != ESP_OK) {
            ESP_LOGE(
                TAG,
                "flash verify read failed at offset %u: %s",
                (unsigned)verified,
                esp_err_to_name(err));
            goto cleanup;
        }

        flash_crc = crc32_update(flash_crc, buffer, request);
        verified += request;

        if (verified == file_size ||
            (verified % WAD_PROGRESS_BYTES) < request) {

            report_progress(
                progress_cb,
                WAD_MANAGER_PHASE_VERIFYING,
                verified,
                file_size,
                user_data);
        }
    }

    flash_crc ^= 0xFFFFFFFFU;

    if (flash_crc != source_crc) {
        ESP_LOGE(
            TAG,
            "WAD CRC mismatch: source=%08x flash=%08x",
            (unsigned)source_crc,
            (unsigned)flash_crc);
        err = ESP_ERR_INVALID_CRC;
        goto cleanup;
    }

    ESP_LOGI(
        TAG,
        "installed WAD: %s (%u bytes, CRC32=%08x)",
        path,
        (unsigned)file_size,
        (unsigned)source_crc);

    err = ESP_OK;

cleanup:
    free(buffer);
    fclose(file);
    return err;
}
