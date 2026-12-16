/*
 * File     : main.c
 * Platform : Classic ESP32 (ESP-WROOM-32, no PSRAM) / ESP-IDF
 * Upstream : Daniel Fridman (Schermaiolo) — schermaiolo/cyd_doom_idf_lvgl
 *
 * Direct-boot ESP-IDF application bootstrap for GBADoom on classic ESP32 with
 * a GMT130-V1.0 240x240 ST7789 LCD and an OPEN-SMART analog 3-button board.
 *
 * Reserves GBADoom's contiguous zone in internal RAM before creating the
 * pinned Doom task, then boots straight into Doom without LVGL or SD card.
 */

#include <stddef.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"

#include "doom_port.h"

#define DOOM_TASK_STACK_BYTES    (24 * 1024)
#define DOOM_TASK_PRIORITY       2
#define DOOM_TASK_CORE           1

static const char *TAG = "doom_main";

static void doom_task(void *arg)
{
    (void)arg;

    ESP_LOGI(TAG, "starting Doom directly");
    doom_port_run();

    /* GBADoom's normal main loop is not expected to return. */
    ESP_LOGE(TAG, "Doom task returned unexpectedly");
    vTaskDelete(NULL);
}

void app_main(void)
{
    /*
     * Reserve GBADoom's contiguous zone before task stack and driver
     * allocations can fragment internal RAM.
     */
    doom_port_prepare_memory();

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
        return;
    }

    ESP_LOGI(
        TAG,
        "Doom task created on core %d with %u-byte stack",
        DOOM_TASK_CORE,
        (unsigned)DOOM_TASK_STACK_BYTES);
}
