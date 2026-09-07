/*
 * File     : launcher.c
 * Platform : ESP32-2432S028R CYD / ESP-IDF
 * Author   : Daniel Fridman (Schermaiolo)
 *
 * LVGL front end for launching the installed Doom WAD or installing one from
 * microSD before transferring display ownership to GBADoom.
 */

#include "launcher.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "esp_check.h"
#include "esp_log.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "lvgl.h"

#include "board_config.h"
#include "controller_input.h"
#include "sdcard.h"
#include "lvgl_port.h"
#include "touch_input.h"
#include "wad_manager.h"

#define LAUNCHER_JOYSTICK_DEADZONE_RAW  500

/* Generous touch targets for the resistive XPT2046 panel. */
#define HIT_MAIN_PLAY_X0             35
#define HIT_MAIN_PLAY_X1             285
#define HIT_MAIN_PLAY_Y0             48
#define HIT_MAIN_PLAY_Y1             108

#define HIT_MAIN_WADS_X0             35
#define HIT_MAIN_WADS_X1             285
#define HIT_MAIN_WADS_Y0             109
#define HIT_MAIN_WADS_Y1             168

#define HIT_WADS_PREV_X0             0
#define HIT_WADS_PREV_X1             110
#define HIT_WADS_PREV_Y0             88
#define HIT_WADS_PREV_Y1             150

#define HIT_WADS_NEXT_X0             210
#define HIT_WADS_NEXT_X1             319
#define HIT_WADS_NEXT_Y0             88
#define HIT_WADS_NEXT_Y1             150

#define HIT_WADS_INSTALL_X0          30
#define HIT_WADS_INSTALL_X1          290
#define HIT_WADS_INSTALL_Y0          145
#define HIT_WADS_INSTALL_Y1          202

#define HIT_WADS_BACK_X0             0
#define HIT_WADS_BACK_X1             110
#define HIT_WADS_BACK_Y0             203
#define HIT_WADS_BACK_Y1             239

typedef enum {
    LAUNCHER_SCREEN_MAIN = 0,
    LAUNCHER_SCREEN_WADS,
} launcher_screen_t;

static const char *TAG = "launcher";

static bool s_play_requested = false;
static bool s_install_requested = false;
static bool s_touch_was_pressed = false;
static bool s_controller_key_was_pressed = false;
static int s_controller_x_dir = 0;
static int s_controller_y_dir = 0;
static bool s_controller_secondary_selected = false;

static launcher_screen_t s_screen = LAUNCHER_SCREEN_MAIN;
static size_t s_wad_count = 0;
static size_t s_wad_index = 0;

static lv_obj_t *s_status_label = NULL;
static lv_obj_t *s_wad_name_label = NULL;
static lv_obj_t *s_wad_meta_label = NULL;

static unsigned s_last_progress_percent = 101U;

/* Create one visual launcher button. Input is handled by the launcher polling layer. */
static lv_obj_t *make_button(
    lv_obj_t *parent,
    const char *text,
    int x,
    int y,
    int width,
    int height)
{
    lv_obj_t *button = lv_button_create(parent);
    lv_obj_set_size(button, width, height);
    lv_obj_align(button, LV_ALIGN_TOP_LEFT, x, y);

    /*
     * Buttons are visual objects only.  Input is sampled directly once per
     * scheduler tick so short resistive-panel taps do not depend on LVGL's
     * press/release timing.
     */
    lv_obj_remove_flag(button, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *label = lv_label_create(button);
    lv_label_set_text(label, text);
    lv_obj_center(label);

    return button;
}

/* Update the launcher status line when the label is available. */
static void set_status(const char *text)
{
    if (s_status_label != NULL) {
        lv_label_set_text(s_status_label, text != NULL ? text : "");
    }
}

/* Return true when a calibrated touch point lies inside a launcher hit rectangle. */
static bool point_in_rect(
    int x,
    int y,
    int x0,
    int y0,
    int x1,
    int y1)
{
    return x >= x0 && x <= x1 &&
           y >= y0 && y <= y1;
}


/* Reduce one analog joystick axis to -1, 0, or +1 using the launcher dead zone. */
static int controller_axis_direction(
    int raw,
    int center)
{
    if (raw < center - LAUNCHER_JOYSTICK_DEADZONE_RAW) {
        return -1;
    }

    if (raw > center + LAUNCHER_JOYSTICK_DEADZONE_RAW) {
        return 1;
    }

    return 0;
}

/* Show the action currently selected by the physical controller. */
static void update_controller_hint(void)
{
    if (!controller_input_is_ready() || s_status_label == NULL) {
        return;
    }

    if (s_screen == LAUNCHER_SCREEN_MAIN) {
        set_status(
            s_controller_secondary_selected
                ? "> SELECT WAD FROM SD   K=select"
                : "> PLAY INSTALLED   K=select");
        return;
    }

    set_status(
        s_controller_secondary_selected
            ? "> BACK   X=prev/next K=select"
            : "> INSTALL + PLAY   X=prev/next K=select");
}

/* Build the main PLAY / WAD-selection screen and reset launcher-local selection state. */
static void build_main_screen(void)
{
    s_screen = LAUNCHER_SCREEN_MAIN;
    s_install_requested = false;
    s_controller_secondary_selected = false;

    lv_obj_t *screen = lv_screen_active();
    lv_obj_clean(screen);

    s_status_label = NULL;
    s_wad_name_label = NULL;
    s_wad_meta_label = NULL;

    lv_obj_t *title = lv_label_create(screen);
    lv_label_set_text(title, "CYD DOOM");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 9);

    lv_obj_t *subtitle = lv_label_create(screen);
    lv_label_set_text(subtitle, "Native ESP-IDF + GBADoom");
    lv_obj_align(subtitle, LV_ALIGN_TOP_MID, 0, 29);

    (void)make_button(
        screen,
        "PLAY INSTALLED",
        55,
        55,
        210,
        45);

    (void)make_button(
        screen,
        "SELECT WAD FROM SD",
        55,
        113,
        210,
        45);

    lv_obj_t *sd_label = lv_label_create(screen);
    lv_label_set_text(
        sd_label,
        sdcard_is_mounted()
            ? "microSD: mounted"
            : "microSD: not available");
    lv_obj_align(sd_label, LV_ALIGN_BOTTOM_MID, 0, -29);

    s_status_label = lv_label_create(screen);
    lv_obj_set_width(s_status_label, 300);
    lv_label_set_long_mode(
        s_status_label,
        LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(
        s_status_label,
        LV_TEXT_ALIGN_CENTER,
        0);
    lv_label_set_text(
        s_status_label,
        sdcard_is_mounted()
            ? "Flash WAD ready"
            : "PLAY still uses the installed flash WAD");
    lv_obj_align(s_status_label, LV_ALIGN_BOTTOM_MID, 0, -8);

    update_controller_hint();
}

/* Rescan the selected SD-card WAD metadata and refresh the browser labels. */
static void refresh_wad_selection(void)
{
    if (s_wad_count == 0 ||
        s_wad_name_label == NULL ||
        s_wad_meta_label == NULL) {

        return;
    }

    char name[WAD_MANAGER_NAME_MAX];
    char path[WAD_MANAGER_PATH_MAX];
    size_t file_size = 0;

    const esp_err_t err =
        wad_manager_get_sd_wad(
            s_wad_index,
            name,
            sizeof(name),
            path,
            sizeof(path),
            &file_size);

    if (err != ESP_OK) {
        lv_label_set_text(s_wad_name_label, "Unable to read WAD entry");
        lv_label_set_text(s_wad_meta_label, esp_err_to_name(err));
        return;
    }

    lv_label_set_text(s_wad_name_label, name);

    char metadata[64];
    snprintf(
        metadata,
        sizeof(metadata),
        "%u / %u   %u KiB",
        (unsigned)(s_wad_index + 1U),
        (unsigned)s_wad_count,
        (unsigned)((file_size + 1023U) / 1024U));

    lv_label_set_text(s_wad_meta_label, metadata);
}

/* Build the small WAD browser used to install a game image from microSD. */
static void build_wad_screen(void)
{
    s_screen = LAUNCHER_SCREEN_WADS;
    s_install_requested = false;
    s_controller_secondary_selected = false;

    lv_obj_t *screen = lv_screen_active();
    lv_obj_clean(screen);

    s_status_label = NULL;
    s_wad_name_label = NULL;
    s_wad_meta_label = NULL;

    lv_obj_t *title = lv_label_create(screen);
    lv_label_set_text(title, "SELECT DOOM WAD");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 10);

    s_wad_name_label = lv_label_create(screen);
    lv_obj_set_width(s_wad_name_label, 280);
    lv_label_set_long_mode(
        s_wad_name_label,
        LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(
        s_wad_name_label,
        LV_TEXT_ALIGN_CENTER,
        0);
    lv_obj_align(s_wad_name_label, LV_ALIGN_TOP_MID, 0, 40);

    s_wad_meta_label = lv_label_create(screen);
    lv_obj_align(s_wad_meta_label, LV_ALIGN_TOP_MID, 0, 65);

    (void)make_button(
        screen,
        "< PREV",
        10,
        98,
        95,
        43);

    (void)make_button(
        screen,
        "NEXT >",
        215,
        98,
        95,
        43);

    (void)make_button(
        screen,
        "INSTALL + PLAY",
        55,
        155,
        210,
        43);

    (void)make_button(
        screen,
        "BACK",
        8,
        207,
        88,
        28);

    s_status_label = lv_label_create(screen);
    lv_obj_set_width(s_status_label, 200);
    lv_label_set_long_mode(
        s_status_label,
        LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(
        s_status_label,
        LV_TEXT_ALIGN_RIGHT,
        0);
    lv_obj_align(s_status_label, LV_ALIGN_BOTTOM_RIGHT, -8, -8);

    set_status("IWAD <= flash partition");
    refresh_wad_selection();
    update_controller_hint();
}

/* Validate SD availability, count WAD files, and switch to the browser screen. */
static void open_wad_browser(void)
{
    if (!sdcard_is_mounted()) {
        set_status("microSD is not mounted");
        return;
    }

    const esp_err_t err =
        wad_manager_count_sd_wads(&s_wad_count);

    if (err != ESP_OK) {
        if (err == ESP_ERR_NOT_FOUND) {
            set_status("Create /cyd-doom/wads on SD");
        }
        else {
            set_status("Unable to scan SD WAD folder");
        }
        return;
    }

    if (s_wad_count == 0) {
        set_status("No .wad files in /cyd-doom/wads");
        return;
    }

    s_wad_index = 0;
    build_wad_screen();
}

/* Translate one touch press into the same launcher actions exposed by the controller. */
static void handle_touch_press(int x, int y)
{

    if (s_screen == LAUNCHER_SCREEN_MAIN) {
        if (point_in_rect(
                x, y,
                HIT_MAIN_PLAY_X0,
                HIT_MAIN_PLAY_Y0,
                HIT_MAIN_PLAY_X1,
                HIT_MAIN_PLAY_Y1)) {

            s_play_requested = true;
            return;
        }

        if (point_in_rect(
                x, y,
                HIT_MAIN_WADS_X0,
                HIT_MAIN_WADS_Y0,
                HIT_MAIN_WADS_X1,
                HIT_MAIN_WADS_Y1)) {

            open_wad_browser();
        }

        return;
    }

    if (s_screen != LAUNCHER_SCREEN_WADS || s_wad_count == 0) {
        return;
    }

    if (point_in_rect(
            x, y,
            HIT_WADS_PREV_X0,
            HIT_WADS_PREV_Y0,
            HIT_WADS_PREV_X1,
            HIT_WADS_PREV_Y1)) {

        s_wad_index =
            s_wad_index == 0
                ? s_wad_count - 1U
                : s_wad_index - 1U;

        refresh_wad_selection();
        return;
    }

    if (point_in_rect(
            x, y,
            HIT_WADS_NEXT_X0,
            HIT_WADS_NEXT_Y0,
            HIT_WADS_NEXT_X1,
            HIT_WADS_NEXT_Y1)) {

        s_wad_index =
            (s_wad_index + 1U) % s_wad_count;

        refresh_wad_selection();
        return;
    }

    if (point_in_rect(
            x, y,
            HIT_WADS_INSTALL_X0,
            HIT_WADS_INSTALL_Y0,
            HIT_WADS_INSTALL_X1,
            HIT_WADS_INSTALL_Y1)) {

        s_install_requested = true;
        return;
    }

    if (point_in_rect(
            x, y,
            HIT_WADS_BACK_X0,
            HIT_WADS_BACK_Y0,
            HIT_WADS_BACK_X1,
            HIT_WADS_BACK_Y1)) {

        build_main_screen();
    }
}

/*
 * Poll the calibrated touch driver directly and fire actions on the rising edge
 * of a touch.  This avoids requiring a deliberate hold on the resistive panel.
 */
static void poll_touch(void)
{
    touch_input_sample_t sample;

    const esp_err_t err = touch_input_read(&sample);
    if (err != ESP_OK) {
        return;
    }

    if (sample.pressed && !s_touch_was_pressed) {
        handle_touch_press(sample.x, sample.y);
    }

    s_touch_was_pressed = sample.pressed;
}


/* Execute the action highlighted by the physical controller. */
static void activate_controller_selection(void)
{
    if (s_screen == LAUNCHER_SCREEN_MAIN) {
        if (s_controller_secondary_selected) {
            open_wad_browser();
        }
        else {
            s_play_requested = true;
        }
        return;
    }

    if (s_screen != LAUNCHER_SCREEN_WADS || s_wad_count == 0) {
        return;
    }

    if (s_controller_secondary_selected) {
        build_main_screen();
    }
    else {
        s_install_requested = true;
    }
}

/* Read joystick edges and update launcher selection without auto-repeating held inputs. */
static void poll_controller(void)
{
    if (!controller_input_is_ready()) {
        return;
    }

    controller_input_sample_t sample;
    if (controller_input_read(&sample) != ESP_OK) {
        return;
    }

    const int x_dir =
        controller_axis_direction(sample.x_raw, sample.x_center);
    const int y_dir =
        controller_axis_direction(sample.y_raw, sample.y_center);

    if (s_screen == LAUNCHER_SCREEN_MAIN) {
        if (y_dir != 0 && y_dir != s_controller_y_dir) {
            /* High Y is joystick-up; low Y is joystick-down. */
            s_controller_secondary_selected = y_dir < 0;
            update_controller_hint();
        }
    }
    else if (s_screen == LAUNCHER_SCREEN_WADS && s_wad_count != 0) {
        if (x_dir != 0 && x_dir != s_controller_x_dir) {
            if (x_dir < 0) {
                s_wad_index =
                    s_wad_index == 0
                        ? s_wad_count - 1U
                        : s_wad_index - 1U;
            }
            else {
                s_wad_index = (s_wad_index + 1U) % s_wad_count;
            }

            refresh_wad_selection();
        }

        if (y_dir != 0 && y_dir != s_controller_y_dir) {
            /* Up selects INSTALL; down selects BACK. */
            s_controller_secondary_selected = y_dir < 0;
            update_controller_hint();
        }
    }

    if (sample.key_pressed && !s_controller_key_was_pressed) {
        activate_controller_selection();
    }

    s_controller_x_dir = x_dir;
    s_controller_y_dir = y_dir;
    s_controller_key_was_pressed = sample.key_pressed;
}

/* Convert WAD installation phases into a compact launcher progress message. */
static void install_progress_cb(
    wad_manager_phase_t phase,
    size_t current,
    size_t total,
    void *user_data)
{
    (void)user_data;

    char text[64];

    if (phase == WAD_MANAGER_PHASE_VALIDATING) {
        snprintf(text, sizeof(text), "Validating WAD...");
        s_last_progress_percent = 101U;
    }
    else if (phase == WAD_MANAGER_PHASE_ERASING) {
        const unsigned percent =
            total == 0 ? 0U : (unsigned)((current * 100U) / total);

        snprintf(
            text,
            sizeof(text),
            "Erasing flash... %u%%",
            percent);
    }
    else {
        const unsigned percent =
            total == 0 ? 0U : (unsigned)((current * 100U) / total);

        if (percent == s_last_progress_percent) {
            return;
        }

        s_last_progress_percent = percent;

        snprintf(
            text,
            sizeof(text),
            "%s... %u%%",
            phase == WAD_MANAGER_PHASE_WRITING
                ? "Installing"
                : "Verifying",
            percent);
    }

    set_status(text);

    /* Flush the status before continuing long SD/flash work, then yield. */
    (void)lvgl_port_handler();
    vTaskDelay(1);
}

/* Install the currently selected SD-card IWAD into the dedicated raw flash partition. */
static esp_err_t install_selected_wad(void)
{
    if (s_wad_count == 0) {
        return ESP_ERR_NOT_FOUND;
    }

    char name[WAD_MANAGER_NAME_MAX];
    char path[WAD_MANAGER_PATH_MAX];
    size_t file_size = 0;

    esp_err_t err =
        wad_manager_get_sd_wad(
            s_wad_index,
            name,
            sizeof(name),
            path,
            sizeof(path),
            &file_size);

    if (err != ESP_OK) {
        set_status("Selected WAD disappeared");
        return err;
    }

    ESP_LOGI(
        TAG,
        "installing selected WAD: %s (%u bytes)",
        path,
        (unsigned)file_size);

    s_last_progress_percent = 101U;

    err =
        wad_manager_install_from_sd(
            path,
            install_progress_cb,
            NULL);

    if (err != ESP_OK) {
        char error_text[64];

        snprintf(
            error_text,
            sizeof(error_text),
            "Install failed: %s",
            esp_err_to_name(err));

        set_status(error_text);

        ESP_LOGE(
            TAG,
            "WAD install failed: %s",
            esp_err_to_name(err));

        return err;
    }

    set_status("Installed. Starting Doom...");
    (void)lvgl_port_handler();
    vTaskDelay(1);

    ESP_LOGI(TAG, "WAD installed successfully: %s", name);
    return ESP_OK;
}

/* Initialize the shared LVGL UI and run the launcher until the user requests Doom. */
esp_err_t launcher_run(void)
{
    s_play_requested = false;
    s_install_requested = false;
    s_touch_was_pressed = false;
    s_controller_key_was_pressed = false;
    s_controller_x_dir = 0;
    s_controller_y_dir = 0;
    s_controller_secondary_selected = false;
    s_wad_count = 0;
    s_wad_index = 0;
    s_screen = LAUNCHER_SCREEN_MAIN;

    ESP_RETURN_ON_ERROR(
        lvgl_port_init(),
        TAG,
        "LVGL display initialization failed");

    if (BOARD_INPUT_ENABLE_CONTROLLER) {
        const esp_err_t controller_err = controller_input_init();

        if (controller_err != ESP_OK) {
            ESP_LOGW(
                TAG,
                "physical controller unavailable in launcher: %s",
                esp_err_to_name(controller_err));
        }
    }

    if (BOARD_INPUT_ENABLE_TOUCH) {
        ESP_RETURN_ON_ERROR(
            touch_input_init(),
            TAG,
            "touch initialization failed");
    }
    else {
        ESP_LOGI(TAG, "touch input disabled by BOARD_INPUT_ENABLE_TOUCH=0");
    }

    build_main_screen();

    ESP_LOGI(
        TAG,
        "LVGL launcher ready, draw buffer=%u bytes",
        (unsigned)LVGL_PORT_DRAW_BUFFER_BYTES);

    while (!s_play_requested) {
        if (BOARD_INPUT_ENABLE_CONTROLLER) {
            poll_controller();
        }

        if (BOARD_INPUT_ENABLE_TOUCH) {
            poll_touch();
        }

        if (s_install_requested) {
            s_install_requested = false;

            if (install_selected_wad() == ESP_OK) {
                s_play_requested = true;
            }
        }

        (void)lvgl_port_handler();

        /* One actual scheduler tick keeps IDLE1/watchdog healthy. */
        vTaskDelay(1);
    }

    /*
     * Keep the LVGL display object alive across the handoff.  Doom replaces
     * the launcher screen with a full-screen surface and continues presenting
     * frames through the same LVGL flush callback.
     */
    ESP_RETURN_ON_ERROR(
        lvgl_port_prepare_doom_surface(),
        TAG,
        "failed to prepare LVGL Doom surface");

    ESP_LOGI(
        TAG,
        "launcher released; LVGL remains display owner for Doom");

    return ESP_OK;
}
