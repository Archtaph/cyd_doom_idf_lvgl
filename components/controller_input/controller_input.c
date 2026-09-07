/*
 * File     : controller_input.c
 * Platform : ESP32-2432S028R CYD / ESP-IDF
 * Author   : Daniel Fridman (Schermaiolo)
 *
 * Funduino Joystick Shield V1.A backend for the ESP32 CYD.
 */

#include "controller_input.h"

#include <stdint.h>

#include "board_config.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"

/* ESP32 fixed ADC routing for the two verified CYD expansion pins. */
#define CONTROLLER_X_ADC_UNIT        ADC_UNIT_1
#define CONTROLLER_X_ADC_CHANNEL     ADC_CHANNEL_7  /* GPIO35 */
#define CONTROLLER_Y_ADC_UNIT        ADC_UNIT_2
#define CONTROLLER_Y_ADC_CHANNEL     ADC_CHANNEL_7  /* GPIO27 */

#define CONTROLLER_AVERAGE_SAMPLES   4
#define CONTROLLER_CENTER_SAMPLES    16

/*
 * The shield can present a bogus ADC value for a short time after power-up.
 * Do not permanently disable the controller because of one early sample.
 */
#define CONTROLLER_CENTER_MIN_RAW       700
#define CONTROLLER_CENTER_MAX_RAW       3400
#define CONTROLLER_CENTER_FALLBACK_RAW  2048
#define CONTROLLER_CENTER_RETRIES       30
#define CONTROLLER_CENTER_RETRY_MS      100

static const char *TAG = "controller_input";

static adc_oneshot_unit_handle_t s_adc1;
static adc_oneshot_unit_handle_t s_adc2;
static bool s_ready;
static int s_x_center;
static int s_y_center;

/* Average several ADC samples so joystick movement is less sensitive to conversion noise. */
static esp_err_t read_average(
    adc_oneshot_unit_handle_t handle,
    adc_channel_t channel,
    int sample_count,
    int *value)
{
    if (handle == NULL || value == NULL || sample_count <= 0) {
        return ESP_ERR_INVALID_ARG;
    }

    int64_t sum = 0;

    for (int i = 0; i < sample_count; i++) {
        int raw = 0;
        const esp_err_t err =
            adc_oneshot_read(handle, channel, &raw);

        if (err != ESP_OK) {
            return err;
        }

        sum += raw;
    }

    *value = (int)(sum / sample_count);
    return ESP_OK;
}

/* Release ADC units after a partial initialization failure or shutdown path. */
static void cleanup_adc(void)
{
    if (s_adc2 != NULL) {
        (void)adc_oneshot_del_unit(s_adc2);
        s_adc2 = NULL;
    }

    if (s_adc1 != NULL) {
        (void)adc_oneshot_del_unit(s_adc1);
        s_adc1 = NULL;
    }

    s_ready = false;
}

/*
 * Initialize both joystick ADC channels, the pushbutton GPIO, and startup
 * center calibration.
 */
esp_err_t controller_input_init(void)
{
    if (s_ready) {
        return ESP_OK;
    }

    adc_oneshot_unit_init_cfg_t adc1_cfg = {
        .unit_id = CONTROLLER_X_ADC_UNIT,
        .ulp_mode = ADC_ULP_MODE_DISABLE,
    };

    esp_err_t err =
        adc_oneshot_new_unit(&adc1_cfg, &s_adc1);

    if (err != ESP_OK) {
        return err;
    }

    adc_oneshot_unit_init_cfg_t adc2_cfg = {
        .unit_id = CONTROLLER_Y_ADC_UNIT,
        .ulp_mode = ADC_ULP_MODE_DISABLE,
    };

    err = adc_oneshot_new_unit(&adc2_cfg, &s_adc2);
    if (err != ESP_OK) {
        cleanup_adc();
        return err;
    }

    const adc_oneshot_chan_cfg_t channel_cfg = {
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };

    err = adc_oneshot_config_channel(
        s_adc1,
        CONTROLLER_X_ADC_CHANNEL,
        &channel_cfg);

    if (err != ESP_OK) {
        cleanup_adc();
        return err;
    }

    err = adc_oneshot_config_channel(
        s_adc2,
        CONTROLLER_Y_ADC_CHANNEL,
        &channel_cfg);

    if (err != ESP_OK) {
        cleanup_adc();
        return err;
    }

    const gpio_config_t key_cfg = {
        .pin_bit_mask = 1ULL << BOARD_CONTROLLER_PIN_KEY,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };

    err = gpio_config(&key_cfg);
    if (err != ESP_OK) {
        cleanup_adc();
        return err;
    }

    /*
     * The analog shield is powered directly from the CYD.  On this board the
     * first GPIO35 conversion can occasionally be near zero even though the
     * stick settles near mid-scale shortly afterwards.  Wait for a sane pair
     * of center readings instead of treating that transient as a hard fault.
     *
     * Keep the stick centered while the launcher appears.
     */
    bool center_measured = false;
    int last_x = CONTROLLER_CENTER_FALLBACK_RAW;
    int last_y = CONTROLLER_CENTER_FALLBACK_RAW;

    for (int attempt = 0; attempt < CONTROLLER_CENTER_RETRIES; attempt++) {
        err = read_average(
            s_adc1,
            CONTROLLER_X_ADC_CHANNEL,
            CONTROLLER_CENTER_SAMPLES,
            &last_x);

        if (err == ESP_OK) {
            err = read_average(
                s_adc2,
                CONTROLLER_Y_ADC_CHANNEL,
                CONTROLLER_CENTER_SAMPLES,
                &last_y);
        }

        if (err != ESP_OK) {
            cleanup_adc();
            return err;
        }

        if (last_x >= CONTROLLER_CENTER_MIN_RAW &&
            last_x <= CONTROLLER_CENTER_MAX_RAW &&
            last_y >= CONTROLLER_CENTER_MIN_RAW &&
            last_y <= CONTROLLER_CENTER_MAX_RAW) {

            s_x_center = last_x;
            s_y_center = last_y;
            center_measured = true;
            break;
        }

        if (attempt == 0) {
            ESP_LOGW(
                TAG,
                "startup ADC not settled yet: X=%d Y=%d; waiting for joystick",
                last_x,
                last_y);
        }

        vTaskDelay(pdMS_TO_TICKS(CONTROLLER_CENTER_RETRY_MS));
    }

    if (!center_measured) {
        /*
         * Do not make the launcher unusable because calibration failed.  The
         * observed Funduino centers are close enough to half-scale that 2048
         * plus the existing 500-count dead zone is a safe fallback.
         */
        s_x_center = CONTROLLER_CENTER_FALLBACK_RAW;
        s_y_center = CONTROLLER_CENTER_FALLBACK_RAW;

        ESP_LOGW(
            TAG,
            "center still invalid after %d ms (X=%d Y=%d); "
            "using fallback center=%d",
            CONTROLLER_CENTER_RETRIES * CONTROLLER_CENTER_RETRY_MS,
            last_x,
            last_y,
            CONTROLLER_CENTER_FALLBACK_RAW);
    }

    s_ready = true;

    ESP_LOGI(
        TAG,
        "Funduino ready: X=GPIO%d center=%d, Y=GPIO%d center=%d, K=GPIO%d%s",
        BOARD_CONTROLLER_PIN_X,
        s_x_center,
        BOARD_CONTROLLER_PIN_Y,
        s_y_center,
        BOARD_CONTROLLER_PIN_KEY,
        center_measured ? "" : " (fallback center)");

    return ESP_OK;
}

/* Report whether controller initialization completed successfully. */
bool controller_input_is_ready(void)
{
    return s_ready;
}

/* Read one filtered controller sample using the calibrated startup center values. */
esp_err_t controller_input_read(controller_input_sample_t *sample)
{
    if (sample == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t err = read_average(
        s_adc1,
        CONTROLLER_X_ADC_CHANNEL,
        CONTROLLER_AVERAGE_SAMPLES,
        &sample->x_raw);

    if (err != ESP_OK) {
        return err;
    }

    err = read_average(
        s_adc2,
        CONTROLLER_Y_ADC_CHANNEL,
        CONTROLLER_AVERAGE_SAMPLES,
        &sample->y_raw);

    if (err != ESP_OK) {
        return err;
    }

    sample->x_center = s_x_center;
    sample->y_center = s_y_center;
    sample->key_pressed =
        gpio_get_level(BOARD_CONTROLLER_PIN_KEY) == 0;

    return ESP_OK;
}
