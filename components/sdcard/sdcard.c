/*
 * File     : sdcard.c
 * Platform : ESP32-2432S028R CYD / ESP-IDF
 * Author   : Daniel Fridman (Schermaiolo)
 *
 * Native ESP-IDF SDSPI/FATFS service for the CYD onboard microSD slot.
 */

#include "sdcard.h"

#include "board_config.h"

#include "driver/sdspi_host.h"
#include "driver/spi_master.h"

#include "esp_log.h"
#include "esp_vfs_fat.h"

#include "sdmmc_cmd.h"

#define SDCARD_SPI_HOST          SPI3_HOST
#define SDCARD_SPI_FREQ_KHZ      10000
#define SDCARD_MAX_OPEN_FILES    6
#define SDCARD_TRANSFER_BYTES    4096

static const char *TAG = "sdcard";

static sdmmc_card_t *s_card = NULL;
static bool s_bus_initialized = false;

/* Initialize SPI3 and mount the onboard microSD card through FATFS. */
esp_err_t sdcard_mount(void)
{
    if (s_card != NULL) {
        return ESP_OK;
    }

    ESP_LOGI(
        TAG,
        "initializing microSD: MOSI=%d MISO=%d SCLK=%d CS=%d",
        BOARD_SD_PIN_MOSI,
        BOARD_SD_PIN_MISO,
        BOARD_SD_PIN_SCLK,
        BOARD_SD_PIN_CS);

    sdmmc_host_t host =
        SDSPI_HOST_DEFAULT();

    /*
     * SPI3 is reserved for the SD card. Touch uses software SPI because the CYD
     * routes it to a different set of pins.
     */
    host.slot = SDCARD_SPI_HOST;
    host.max_freq_khz = SDCARD_SPI_FREQ_KHZ;

    const spi_bus_config_t bus_config = {
        .mosi_io_num = BOARD_SD_PIN_MOSI,
        .miso_io_num = BOARD_SD_PIN_MISO,
        .sclk_io_num = BOARD_SD_PIN_SCLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = SDCARD_TRANSFER_BYTES,
    };

    esp_err_t err =
        spi_bus_initialize(
            host.slot,
            &bus_config,
            SDSPI_DEFAULT_DMA);

    if (err != ESP_OK) {
        ESP_LOGE(
            TAG,
            "failed to initialize SD SPI bus: %s",
            esp_err_to_name(err));
        return err;
    }

    s_bus_initialized = true;

    sdspi_device_config_t slot_config =
        SDSPI_DEVICE_CONFIG_DEFAULT();

    slot_config.gpio_cs = BOARD_SD_PIN_CS;
    slot_config.host_id = host.slot;

    const esp_vfs_fat_sdmmc_mount_config_t mount_config = {
        .format_if_mount_failed = false,
        .max_files = SDCARD_MAX_OPEN_FILES,
        .allocation_unit_size = 16 * 1024,
    };

    err =
        esp_vfs_fat_sdspi_mount(
            SDCARD_MOUNT_POINT,
            &host,
            &slot_config,
            &mount_config,
            &s_card);

    if (err != ESP_OK) {
        ESP_LOGW(
            TAG,
            "microSD mount failed: %s",
            esp_err_to_name(err));

        spi_bus_free(SDCARD_SPI_HOST);
        s_bus_initialized = false;
        s_card = NULL;
        return err;
    }

    ESP_LOGI(
        TAG,
        "filesystem mounted at %s",
        SDCARD_MOUNT_POINT);

    return ESP_OK;
}

/* Unmount FATFS and release the SPI3 bus before Doom gameplay starts. */
void sdcard_unmount(void)
{
    if (s_card != NULL) {
        const esp_err_t err =
            esp_vfs_fat_sdcard_unmount(
                SDCARD_MOUNT_POINT,
                s_card);

        if (err != ESP_OK) {
            ESP_LOGW(
                TAG,
                "microSD unmount failed: %s",
                esp_err_to_name(err));
        }

        s_card = NULL;
    }

    if (s_bus_initialized) {
        const esp_err_t err =
            spi_bus_free(SDCARD_SPI_HOST);

        if (err != ESP_OK) {
            ESP_LOGW(
                TAG,
                "failed to release SD SPI bus: %s",
                esp_err_to_name(err));
        }

        s_bus_initialized = false;
    }
}

/* Report whether a microSD filesystem is currently mounted. */
bool sdcard_is_mounted(void)
{
    return s_card != NULL;
}
