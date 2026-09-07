/*
 * File     : main.c
 * Platform : ESP32-2432S028R CYD / ESP-IDF
 * Author   : Daniel Fridman (Schermaiolo)
 *
 * ESP-IDF application bootstrap for the CYD GBADoom port.
 *
 * The application reserves GBADoom's large contiguous zone before creating
 * the gameplay task, mounts the optional SD card for the launcher, then runs
 * the LVGL launcher and Doom sequentially on one dedicated task stack.
 */

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_err.h"
#include "esp_log.h"

#include "doom_port.h"
#include "launcher.h"
#include "sdcard.h"

#define DOOM_TASK_STACK_BYTES    (24 * 1024)
#define DOOM_TASK_PRIORITY       2
#define DOOM_TASK_CORE           1

static const char *TAG = "cyd_main";

/*
 * Run the launcher, release SD-card resources, then enter GBADoom.
 *
 * launcher_run() returns only after the user requests gameplay.  Keeping the
 * launcher and Doom on the same task avoids reserving two large stacks at the
 * same time on the no-PSRAM ESP32 target.
 */
static void doom_task(void *arg)
{
    (void)arg;

    const esp_err_t launcher_err = launcher_run();

    if (launcher_err != ESP_OK) {
        ESP_LOGE(
            TAG,
            "launcher failed: %s",
            esp_err_to_name(launcher_err));

        if (sdcard_is_mounted()) {
            sdcard_unmount();
        }

        vTaskDelete(NULL);
        return;
    }

    /*
     * The SD card uses SPI3 only while the launcher is active.  Doom executes
     * from the flash-mapped IWAD, so release storage before the final display
     * transport initialization performed by the Doom platform layer.
     */
    if (sdcard_is_mounted()) {
        sdcard_unmount();
    }

    ESP_LOGI(TAG, "launcher complete; starting Doom");
    doom_port_run();

    /* GBADoom's normal main loop is not expected to return. */
    ESP_LOGE(TAG, "Doom task returned unexpectedly");
    vTaskDelete(NULL);
}

/* Reserve Doom memory first, mount optional storage, then create the pinned gameplay task. */
void app_main(void)
{
    /*
     * Reserve GBADoom's contiguous zone before the task stack and launcher
     * allocations can fragment internal RAM.
     */
    doom_port_prepare_memory();

    /*
     * The launcher can install a WAD from microSD, but gameplay still works
     * without a card when a valid IWAD is already present in flash.
     */
    const esp_err_t sd_err = sdcard_mount();

    if (sd_err != ESP_OK) {
        ESP_LOGW(
            TAG,
            "microSD unavailable; launcher will continue without it");
    }

    TaskHandle_t doom_task_handle = NULL;

    const BaseType_t task_result =
        xTaskCreatePinnedToCore(
            doom_task,
            "doom",
            DOOM_TASK_STACK_BYTES,
            NULL,
            DOOM_TASK_PRIORITY,
            &doom_task_handle,
            DOOM_TASK_CORE);

    if (task_result != pdPASS) {
        ESP_LOGE(TAG, "failed to create Doom task");

        if (sdcard_is_mounted()) {
            sdcard_unmount();
        }

        return;
    }

    ESP_LOGI(
        TAG,
        "launcher/Doom task created on core %d with %u-byte stack",
        DOOM_TASK_CORE,
        (unsigned)DOOM_TASK_STACK_BYTES);
}
