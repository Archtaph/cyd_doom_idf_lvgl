/*
 * File     : doom_wad.c
 * Platform : ESP32-2432S028R CYD / ESP-IDF
 * Author   : Daniel Fridman (Schermaiolo)
 *
 * Validate and memory-map the Doom IWAD from its dedicated flash partition.
 *
 * GBADoom normally links its WAD as a generated C array. On the ESP32 the WAD
 * stays in flash and is mapped into the data address space, avoiding a copy that
 * would be impossible on a no-PSRAM target.
 */

#include "doom_iwad.h"

#include <inttypes.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "esp_err.h"
#include "esp_log.h"
#include "esp_partition.h"

#define DOOM_WAD_SUBTYPE \
    ((esp_partition_subtype_t)0x41)

static const char *TAG = "doom_wad";

const unsigned char *doom_iwad = NULL;
unsigned int doom_iwad_len = 0;

static esp_partition_mmap_handle_t s_wad_map_handle;

/* Decode an unaligned little-endian 32-bit WAD field. */
static uint32_t read_le32(const uint8_t *p)
{
    return
        ((uint32_t)p[0]) |
        ((uint32_t)p[1] << 8) |
        ((uint32_t)p[2] << 16) |
        ((uint32_t)p[3] << 24);
}

/* Validate and map the installed IWAD partition for GBADoom. */
esp_err_t doom_wad_init(void)
{
    const esp_partition_t *part =
        esp_partition_find_first(
            ESP_PARTITION_TYPE_DATA,
            DOOM_WAD_SUBTYPE,
            "wad");

    if (part == NULL) {
        ESP_LOGE(TAG, "partition 'wad' not found");
        return ESP_ERR_NOT_FOUND;
    }

    const void *mapped = NULL;

    esp_err_t err =
        esp_partition_mmap(
            part,
            0,
            part->size,
            ESP_PARTITION_MMAP_DATA,
            &mapped,
            &s_wad_map_handle);

    if (err != ESP_OK) {
        ESP_LOGE(
            TAG,
            "esp_partition_mmap failed: %s",
            esp_err_to_name(err));
        return err;
    }

    const uint8_t *wad =
        (const uint8_t *)mapped;

    /*
     * WAD header:
     *   0..3   identification ("IWAD")
     *   4..7   number of lumps
     *   8..11  directory offset
     */
    if (part->size < 12 ||
        memcmp(wad, "IWAD", 4) != 0) {

        ESP_LOGE(TAG, "partition does not contain an IWAD");
        esp_partition_munmap(s_wad_map_handle);
        return ESP_ERR_INVALID_RESPONSE;
    }

    const uint32_t num_lumps =
        read_le32(&wad[4]);

    const uint32_t directory_offset =
        read_le32(&wad[8]);

    /* Each directory record is file position, size and an 8-byte name. */
    if (directory_offset > part->size ||
        num_lumps > (part->size - directory_offset) / 16U) {

        ESP_LOGE(TAG, "invalid IWAD directory");
        esp_partition_munmap(s_wad_map_handle);
        return ESP_ERR_INVALID_SIZE;
    }

    size_t used_bytes =
        directory_offset +
        ((size_t)num_lumps * 16U);

    /* Validate every lump and calculate the actual WAD payload length. */
    for (uint32_t i = 0; i < num_lumps; i++) {
        const uint8_t *entry =
            &wad[
                directory_offset +
                ((size_t)i * 16U)];

        const uint32_t file_pos =
            read_le32(&entry[0]);

        const uint32_t size =
            read_le32(&entry[4]);

        const uint64_t end =
            (uint64_t)file_pos +
            (uint64_t)size;

        if (end > part->size) {
            ESP_LOGE(
                TAG,
                "lump %" PRIu32 " extends outside WAD partition",
                i);

            esp_partition_munmap(s_wad_map_handle);
            return ESP_ERR_INVALID_SIZE;
        }

        if ((size_t)end > used_bytes) {
            used_bytes = (size_t)end;
        }
    }

    doom_iwad =
        (const unsigned char *)mapped;

    doom_iwad_len =
        (unsigned int)used_bytes;

    ESP_LOGI(
        TAG,
        "partition=%u bytes, WAD=%u bytes, lumps=%u",
        (unsigned)part->size,
        doom_iwad_len,
        (unsigned)num_lumps);

    /* GBADoom keeps direct pointers into the mapped WAD for its lifetime. */
    return ESP_OK;
}
