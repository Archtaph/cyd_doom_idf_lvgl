/*
 * File     : doom_input.c
 * Platform : Classic ESP32 / ESP-IDF (OPEN-SMART Analog 3-Button / ADC2_CH0)
 * Upstream : Daniel Fridman (Schermaiolo) — schermaiolo/cyd_doom_idf_lvgl
 *
 * 3-button resistor-ladder analog input scheme for GBADoom:
 *   Hardware (OPEN-SMART Analog Button, right-side header pins only):
 *     GND -> ESP32 GND
 *     VCC -> ESP32 3V3
 *     SIG -> ESP32 GPIO4 (ADC2_CH0; Wi-Fi is unused so ADC2 has no conflict)
 *
 *   Gameplay controls:
 *     Green               : Turn left  (KEYD_LEFT)
 *     Red                 : Turn right (KEYD_RIGHT)
 *     Yellow (short press): Toggle move forward (KEYD_UP)
 *     Yellow (long press) : Fire while held     (KEYD_B)
 *     Green + Red         : Open door / Use     (KEYD_A)
 *     Yellow + Green      : Menu                (KEYD_START)
 *     Yellow + Red        : Cycle weapon up     (KEYD_A + KEYD_R)
 *
 *   Menu controls (when _g->menuactive || _g->messageToPrint):
 *     Green               : Cursor up           (KEYD_UP, with auto-repeat)
 *     Red                 : Cursor down         (KEYD_DOWN, with auto-repeat)
 *     Yellow              : Confirm / Enter     (KEYD_A)
 *     Yellow + Green      : Close menu          (KEYD_START)
 *     Green + Red         : Back to parent menu (KEYD_B)
 *
 *   Notes:
 *     - All 7 threshold windows (idle, 3 single-press, 3 two-button chords)
 *       in board_config.h are calibrated from hardware measurements; values
 *       >= 2701 (including pressing all 3 buttons) are unclassified.
 *     - Green alone (~2300) and Green+Red (~2400..2500) are close in voltage,
 *       so misclassification between GREEN and GREEN_RED may occur depending
 *       on noise or press stability.
 *     - Any level outside all configured windows is reported over serial as an
 *       unclassified level for diagnostics/re-calibration.
 */

/* GBADoom headers must be parsed before ESP-IDF headers. */
#include "doomtype.h"
#include "doomdef.h"
#include "d_event.h"
#include "d_main.h"
#include "global_data.h"

#include "doom_input.h"

#include <limits.h>
#include <stdbool.h>
#include <stdint.h>

#include "board_config.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"

#define DOOM_BTN_MASK_VALID \
    ((uint8_t)(DOOM_BTN_GREEN | DOOM_BTN_YELLOW | DOOM_BTN_RED))

#define KEY_MASK(key) \
    ((uint16_t)(1U << (unsigned)(key)))

static const char *TAG = "doom_input";

static adc_oneshot_unit_handle_t s_adc_handle = NULL;
static bool s_adc_initialized = false;

/* Whole-state debouncer for single-wire analog resistor-ladder levels. */
static uint8_t s_cand_state;
static uint32_t s_cand_since_ms;
static uint16_t s_cand_count;
static uint8_t s_stable_mask;
static uint32_t s_stable_since_ms;

/* Calibration and unclassified-level serial diagnostic state. */
static bool s_cal_log_valid;
static int s_cal_log_raw;
static uint8_t s_cal_log_cand;
static uint8_t s_cal_log_stable;
static uint32_t s_cal_log_ms;

static bool s_unclass_log_valid;
static int s_unclass_log_raw;
static uint32_t s_unclass_log_ms;

static bool s_read_err_log_valid;
static uint32_t s_read_err_log_ms;

/* Logical key & gesture state. */
static uint16_t s_posted_keys_held;
static uint16_t s_pulse_keys;
static uint32_t s_pulse_until_ms;

static bool s_forward_toggle;
static bool s_wait_all_release;
static bool s_use_chord_active;

static uint8_t s_single_btn;
static uint32_t s_single_start_ms;
static bool s_yellow_long_fired;
static bool s_turn_hold_fired;
static bool s_menu_repeat_fired;
static uint32_t s_menu_last_repeat_ms;

static bool s_prev_menu_mode;
static bool s_prev_title_mode;

/* -------------------------------------------------------------------------- */
/* Helpers                                                                    */
/* -------------------------------------------------------------------------- */

static int iabs_diff(int a, int b)
{
    return (a >= b) ? (a - b) : (b - a);
}

static bool in_adc_window(int raw, int min_v, int max_v)
{
    return (min_v >= 0) && (max_v >= min_v) && (raw >= min_v) && (raw <= max_v);
}

static const char *btn_state_name(uint8_t state)
{
    if (state == DOOM_BTN_UNCLASSIFIED) {
        return "UNCLASSIFIED";
    }

    switch (state & DOOM_BTN_MASK_VALID) {
        case 0U:
            return "NONE";
        case DOOM_BTN_GREEN:
            return "GREEN";
        case DOOM_BTN_YELLOW:
            return "YELLOW";
        case DOOM_BTN_RED:
            return "RED";
        case (DOOM_BTN_GREEN | DOOM_BTN_RED):
            return "GREEN+RED";
        case (DOOM_BTN_YELLOW | DOOM_BTN_GREEN):
            return "YELLOW+GREEN";
        case (DOOM_BTN_YELLOW | DOOM_BTN_RED):
            return "YELLOW+RED";
        case (DOOM_BTN_GREEN | DOOM_BTN_YELLOW | DOOM_BTN_RED):
            return "GREEN+YELLOW+RED";
        default:
            return "UNKNOWN";
    }
}

static unsigned count_bits3(uint8_t mask)
{
    unsigned count = 0;
    if (mask & DOOM_BTN_GREEN) {
        count++;
    }
    if (mask & DOOM_BTN_YELLOW) {
        count++;
    }
    if (mask & DOOM_BTN_RED) {
        count++;
    }
    return count;
}

static void clear_single_gesture(void)
{
    s_single_btn = 0;
    s_single_start_ms = 0;
    s_yellow_long_fired = false;
    s_turn_hold_fired = false;
    s_menu_repeat_fired = false;
    s_menu_last_repeat_ms = 0;
}

/* -------------------------------------------------------------------------- */
/* GBADoom event posting                                                      */
/* -------------------------------------------------------------------------- */

static void post_key(evtype_t type, int key)
{
    event_t event = {
        .type = type,
        .data1 = key,
        .data2 = 0,
        .data3 = 0,
    };

    D_PostEvent(&event);
}

static void apply_keys(uint16_t new_keys)
{
    static const int keys[] = {
        KEYD_UP,
        KEYD_DOWN,
        KEYD_LEFT,
        KEYD_RIGHT,
        KEYD_A,
        KEYD_B,
        KEYD_L,
        KEYD_R,
        KEYD_START,
        KEYD_SELECT,
    };

    for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        const int key = keys[i];
        const uint16_t bit = KEY_MASK(key);
        const bool was_down = (s_posted_keys_held & bit) != 0U;
        const bool is_down = (new_keys & bit) != 0U;

        if (was_down == is_down) {
            continue;
        }

        post_key(is_down ? ev_keydown : ev_keyup, key);
    }

    s_posted_keys_held = new_keys;
}

/*
 * Schedule a timed logical key pulse. If any of those keys are already posted
 * down (for example rapid menu tapping), release them first so the engine sees
 * a fresh ev_keydown edge on the same poll.
 */
static void trigger_pulse(uint16_t keys, uint32_t now_ms, uint32_t duration_ms)
{
    const uint16_t overlap = s_posted_keys_held & keys;
    if (overlap != 0U) {
        apply_keys((uint16_t)(s_posted_keys_held & (uint16_t)(~overlap)));
    }

    s_pulse_keys |= keys;
    s_pulse_until_ms = now_ms + duration_ms;
}

/* -------------------------------------------------------------------------- */
/* ADC sampling, classification, debounce, and calibration logging            */
/* -------------------------------------------------------------------------- */

static esp_err_t read_adc_averaged(int *out_raw)
{
    if (out_raw == NULL || s_adc_handle == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    const unsigned sample_count =
        (BOARD_BUTTON_ADC_SAMPLES > 0U) ? (unsigned)BOARD_BUTTON_ADC_SAMPLES : 1U;

    int64_t sum = 0;
    int min_val = INT_MAX;
    int max_val = INT_MIN;

    for (unsigned i = 0; i < sample_count; i++) {
        int raw = 0;
        const esp_err_t err =
            adc_oneshot_read(s_adc_handle, BOARD_BUTTON_ADC_CHANNEL, &raw);
        if (err != ESP_OK) {
            return err;
        }

        sum += raw;
        if (raw < min_val) {
            min_val = raw;
        }
        if (raw > max_val) {
            max_val = raw;
        }
    }

    if (sample_count >= 4U) {
        const int64_t trimmed_sum = sum - (int64_t)min_val - (int64_t)max_val;
        const int64_t denom = (int64_t)(sample_count - 2U);
        *out_raw = (int)((trimmed_sum + (denom / 2)) / denom);
    }
    else {
        const int64_t denom = (int64_t)sample_count;
        *out_raw = (int)((sum + (denom / 2)) / denom);
    }

    return ESP_OK;
}

bool doom_input_classify_adc(int adc_raw, uint8_t *out_mask)
{
    uint8_t mask = 0;
    bool matched = false;

    if (in_adc_window(adc_raw, BOARD_BUTTON_ADC_NONE_MIN, BOARD_BUTTON_ADC_NONE_MAX)) {
        mask = 0U;
        matched = true;
    }
    else if (in_adc_window(adc_raw, BOARD_BUTTON_ADC_GREEN_MIN, BOARD_BUTTON_ADC_GREEN_MAX)) {
        mask = DOOM_BTN_GREEN;
        matched = true;
    }
    else if (in_adc_window(adc_raw, BOARD_BUTTON_ADC_YELLOW_MIN, BOARD_BUTTON_ADC_YELLOW_MAX)) {
        mask = DOOM_BTN_YELLOW;
        matched = true;
    }
    else if (in_adc_window(adc_raw, BOARD_BUTTON_ADC_RED_MIN, BOARD_BUTTON_ADC_RED_MAX)) {
        mask = DOOM_BTN_RED;
        matched = true;
    }
    else if (in_adc_window(adc_raw, BOARD_BUTTON_ADC_GREEN_RED_MIN, BOARD_BUTTON_ADC_GREEN_RED_MAX)) {
        mask = (uint8_t)(DOOM_BTN_GREEN | DOOM_BTN_RED);
        matched = true;
    }
    else if (in_adc_window(adc_raw, BOARD_BUTTON_ADC_YELLOW_GREEN_MIN, BOARD_BUTTON_ADC_YELLOW_GREEN_MAX)) {
        mask = (uint8_t)(DOOM_BTN_YELLOW | DOOM_BTN_GREEN);
        matched = true;
    }
    else if (in_adc_window(adc_raw, BOARD_BUTTON_ADC_YELLOW_RED_MIN, BOARD_BUTTON_ADC_YELLOW_RED_MAX)) {
        mask = (uint8_t)(DOOM_BTN_YELLOW | DOOM_BTN_RED);
        matched = true;
    }

    if (out_mask != NULL) {
        *out_mask = matched ? mask : 0U;
    }
    return matched;
}

/*
 * Whole-state debouncer for resistor-ladder analog levels:
 *   - Requires the same classified state to persist across both
 *     BOARD_BUTTON_DEBOUNCE_SAMPLES consecutive polls and
 *     BOARD_BUTTON_DEBOUNCE_MS elapsed milliseconds before committing.
 *   - Transient unclassified levels during press/release edges are ignored
 *     until they persist past debounce, at which point the stable state falls
 *     back safely to NONE (0) so no button remains stuck held.
 */
static uint8_t debounce_state(uint8_t raw_state, uint32_t now_ms)
{
    const uint8_t normalized =
        (raw_state == DOOM_BTN_UNCLASSIFIED)
        ? DOOM_BTN_UNCLASSIFIED
        : (uint8_t)(raw_state & DOOM_BTN_MASK_VALID);

    if (s_cand_count == 0U || normalized != s_cand_state) {
        s_cand_state = normalized;
        s_cand_since_ms = now_ms;
        s_cand_count = 1U;
    }
    else if (s_cand_count < UINT16_MAX) {
        s_cand_count++;
    }

    const uint16_t min_samples =
        (BOARD_BUTTON_DEBOUNCE_SAMPLES > 0U)
        ? (uint16_t)BOARD_BUTTON_DEBOUNCE_SAMPLES
        : 1U;

    const uint32_t elapsed_ms = (uint32_t)(now_ms - s_cand_since_ms);

    if (s_cand_count >= min_samples && elapsed_ms >= BOARD_BUTTON_DEBOUNCE_MS) {
        const uint8_t next_stable =
            (s_cand_state == DOOM_BTN_UNCLASSIFIED) ? 0U : s_cand_state;
        if (next_stable != s_stable_mask) {
            s_stable_mask = next_stable;
            s_stable_since_ms = s_cand_since_ms;
        }
    }

    return s_stable_mask;
}

static void log_adc_diagnostics(
    int adc_raw,
    bool classified,
    uint8_t cand_state,
    uint8_t stable_mask,
    uint32_t now_ms)
{
    if (!classified) {
        const bool entered_unclass =
            (!s_unclass_log_valid) ||
            (s_cal_log_valid && s_cal_log_cand != DOOM_BTN_UNCLASSIFIED);
        const bool value_shifted =
            s_unclass_log_valid &&
            (iabs_diff(adc_raw, s_unclass_log_raw) >= BOARD_BUTTON_ADC_CAL_LOG_DELTA);
        const bool periodic_due =
            s_unclass_log_valid &&
            ((uint32_t)(now_ms - s_unclass_log_ms) >= BOARD_BUTTON_ADC_CAL_LOG_INTERVAL_MS);

        if (entered_unclass || value_shifted || periodic_due) {
            ESP_LOGW(
                TAG,
                "ADC unclassified level: raw=%d (stable=%s)",
                adc_raw,
                btn_state_name(stable_mask));

            s_unclass_log_valid = true;
            s_unclass_log_raw = adc_raw;
            s_unclass_log_ms = now_ms;

            s_cal_log_valid = true;
            s_cal_log_raw = adc_raw;
            s_cal_log_cand = DOOM_BTN_UNCLASSIFIED;
            s_cal_log_stable = stable_mask;
            s_cal_log_ms = now_ms;
        }
        return;
    }

#if BOARD_BUTTON_ADC_CAL_LOG_ENABLE
    const bool first_log = !s_cal_log_valid;
    const bool value_shifted =
        s_cal_log_valid &&
        (iabs_diff(adc_raw, s_cal_log_raw) >= BOARD_BUTTON_ADC_CAL_LOG_DELTA);
    const bool state_changed =
        s_cal_log_valid &&
        (cand_state != s_cal_log_cand || stable_mask != s_cal_log_stable);
    const bool periodic_due =
        s_cal_log_valid &&
        ((uint32_t)(now_ms - s_cal_log_ms) >= BOARD_BUTTON_ADC_CAL_LOG_INTERVAL_MS);

    if (first_log || value_shifted || state_changed || periodic_due) {
        ESP_LOGI(
            TAG,
            "ADC cal: raw=%d classified=%s stable=%s",
            adc_raw,
            btn_state_name(cand_state),
            btn_state_name(stable_mask));

        s_cal_log_valid = true;
        s_cal_log_raw = adc_raw;
        s_cal_log_cand = cand_state;
        s_cal_log_stable = stable_mask;
        s_cal_log_ms = now_ms;
    }
#else
    (void)adc_raw;
    (void)cand_state;
    (void)stable_mask;
    (void)now_ms;
#endif
}

/* -------------------------------------------------------------------------- */
/* Public API                                                                 */
/* -------------------------------------------------------------------------- */

esp_err_t doom_input_init(void)
{
    if (s_adc_initialized) {
        return ESP_OK;
    }

    const adc_oneshot_unit_init_cfg_t unit_cfg = {
        .unit_id = BOARD_BUTTON_ADC_UNIT,
        .ulp_mode = ADC_ULP_MODE_DISABLE,
    };

    esp_err_t err = adc_oneshot_new_unit(&unit_cfg, &s_adc_handle);
    if (err != ESP_OK) {
        ESP_LOGE(
            TAG,
            "ADC oneshot unit init failed (unit=%d): %s",
            (int)BOARD_BUTTON_ADC_UNIT,
            esp_err_to_name(err));
        return err;
    }

    const adc_oneshot_chan_cfg_t chan_cfg = {
        .atten = BOARD_BUTTON_ADC_ATTEN,
        .bitwidth = BOARD_BUTTON_ADC_BITWIDTH,
    };

    err = adc_oneshot_config_channel(
        s_adc_handle,
        BOARD_BUTTON_ADC_CHANNEL,
        &chan_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(
            TAG,
            "ADC channel config failed (GPIO%d, ch=%d): %s",
            (int)BOARD_BUTTON_ADC_PIN,
            (int)BOARD_BUTTON_ADC_CHANNEL,
            esp_err_to_name(err));
        (void)adc_oneshot_del_unit(s_adc_handle);
        s_adc_handle = NULL;
        return err;
    }

    s_adc_initialized = true;

    ESP_LOGI(
        TAG,
        "OPEN-SMART analog 3-button initialized: SIG=GPIO%d (ADC%d_CH%d), "
        "samples=%u, debounce=%ums/%u, cal_log=%s (calibrated)",
        (int)BOARD_BUTTON_ADC_PIN,
        (int)BOARD_BUTTON_ADC_UNIT + 1,
        (int)BOARD_BUTTON_ADC_CHANNEL,
        (unsigned)BOARD_BUTTON_ADC_SAMPLES,
        (unsigned)BOARD_BUTTON_DEBOUNCE_MS,
        (unsigned)BOARD_BUTTON_DEBOUNCE_SAMPLES,
        BOARD_BUTTON_ADC_CAL_LOG_ENABLE ? "ON" : "OFF");

    return ESP_OK;
}

void doom_input_reset(void)
{
    s_cand_state = 0U;
    s_cand_since_ms = 0U;
    s_cand_count = 0U;
    s_stable_mask = 0U;
    s_stable_since_ms = 0U;

    s_cal_log_valid = false;
    s_cal_log_raw = 0;
    s_cal_log_cand = 0U;
    s_cal_log_stable = 0U;
    s_cal_log_ms = 0U;

    s_unclass_log_valid = false;
    s_unclass_log_raw = 0;
    s_unclass_log_ms = 0U;

    s_read_err_log_valid = false;
    s_read_err_log_ms = 0U;

    s_pulse_keys = 0;
    s_pulse_until_ms = 0;
    s_forward_toggle = false;
    s_wait_all_release = false;
    s_use_chord_active = false;
    s_prev_menu_mode = false;
    s_prev_title_mode = false;
    clear_single_gesture();

    apply_keys(0);
}

void doom_input_step(
    uint8_t raw_mask,
    uint32_t now_ms,
    bool menu_mode,
    bool title_mode,
    bool in_level)
{
    const uint8_t stable = debounce_state(raw_mask, now_ms);

    /* Expire active timed pulses. */
    if (s_pulse_keys != 0U &&
        (int32_t)(now_ms - s_pulse_until_ms) >= 0) {
        s_pulse_keys = 0;
    }

    /* Reset forward toggle whenever leaving active level gameplay. */
    if (!in_level || menu_mode || title_mode) {
        s_forward_toggle = false;
    }

    /*
     * When transitioning between title/menu/gameplay while buttons remain held
     * (e.g., confirming "NEW GAME" with Yellow), wait until all buttons are
     * released before interpreting them in the new mode.
     */
    if (menu_mode != s_prev_menu_mode || title_mode != s_prev_title_mode) {
        s_prev_menu_mode = menu_mode;
        s_prev_title_mode = title_mode;
        s_use_chord_active = false;
        clear_single_gesture();
        if (stable != 0U) {
            s_wait_all_release = true;
        }
    }

    uint16_t held_keys = 0;

    if (s_wait_all_release) {
        if (s_use_chord_active) {
            const bool use_still_held =
                ((stable & (DOOM_BTN_GREEN | DOOM_BTN_RED)) ==
                 (DOOM_BTN_GREEN | DOOM_BTN_RED)) &&
                ((stable & DOOM_BTN_YELLOW) == 0U);

            if (use_still_held && !menu_mode && !title_mode) {
                held_keys |= KEY_MASK(KEYD_A);
            }
            else {
                s_use_chord_active = false;
            }
        }

        if (stable == 0U) {
            s_wait_all_release = false;
            s_use_chord_active = false;
            clear_single_gesture();
        }
    }
    else {
        const unsigned pressed_count = count_bits3(stable);

        if (pressed_count >= 2U) {
            clear_single_gesture();

            if ((stable & (DOOM_BTN_YELLOW | DOOM_BTN_GREEN)) ==
                (DOOM_BTN_YELLOW | DOOM_BTN_GREEN)) {
                /* Yellow + Green (or all 3): open/close menu. */
                s_forward_toggle = false;
                trigger_pulse(
                    KEY_MASK(KEYD_START),
                    now_ms,
                    BOARD_BUTTON_MENU_PULSE_MS);
                s_wait_all_release = true;
            }
            else if ((stable & (DOOM_BTN_YELLOW | DOOM_BTN_RED)) ==
                     (DOOM_BTN_YELLOW | DOOM_BTN_RED)) {
                /* Yellow + Red: cycle weapon up (GBADoom uses KEYD_A + KEYD_R). */
                if (!menu_mode && !title_mode) {
                    trigger_pulse(
                        KEY_MASK(KEYD_A) | KEY_MASK(KEYD_R),
                        now_ms,
                        BOARD_BUTTON_PULSE_MS);
                }
                s_wait_all_release = true;
            }
            else if ((stable & (DOOM_BTN_GREEN | DOOM_BTN_RED)) ==
                     (DOOM_BTN_GREEN | DOOM_BTN_RED)) {
                /* Green + Red: Use / Open door in gameplay, Back in menu. */
                if (menu_mode) {
                    trigger_pulse(
                        KEY_MASK(KEYD_B),
                        now_ms,
                        BOARD_BUTTON_MENU_PULSE_MS);
                    s_wait_all_release = true;
                }
                else if (title_mode) {
                    trigger_pulse(
                        KEY_MASK(KEYD_START),
                        now_ms,
                        BOARD_BUTTON_MENU_PULSE_MS);
                    s_wait_all_release = true;
                }
                else {
                    s_use_chord_active = true;
                    s_wait_all_release = true;
                    held_keys |= KEY_MASK(KEYD_A);
                    trigger_pulse(
                        KEY_MASK(KEYD_A),
                        now_ms,
                        BOARD_BUTTON_PULSE_MS);
                }
            }
        }
        else if (pressed_count == 1U) {
            if (s_single_btn != stable) {
                s_single_btn = stable;
                s_single_start_ms = s_stable_since_ms;
                s_yellow_long_fired = false;
                s_turn_hold_fired = false;
                s_menu_repeat_fired = false;
                s_menu_last_repeat_ms = now_ms;
            }

            const uint32_t held_ms = now_ms - s_single_start_ms;

            if (title_mode) {
                if (held_ms >= BOARD_BUTTON_CHORD_WINDOW_MS) {
                    trigger_pulse(
                        KEY_MASK(KEYD_START),
                        now_ms,
                        BOARD_BUTTON_MENU_PULSE_MS);
                    clear_single_gesture();
                    s_wait_all_release = true;
                }
            }
            else if (menu_mode) {
                if (held_ms >= BOARD_BUTTON_CHORD_WINDOW_MS) {
                    if (s_single_btn == DOOM_BTN_YELLOW) {
                        trigger_pulse(
                            KEY_MASK(KEYD_A),
                            now_ms,
                            BOARD_BUTTON_MENU_PULSE_MS);
                        clear_single_gesture();
                        s_wait_all_release = true;
                    }
                    else {
                        const int nav_key =
                            (s_single_btn == DOOM_BTN_GREEN)
                            ? KEYD_UP
                            : KEYD_DOWN;

                        if (!s_menu_repeat_fired) {
                            trigger_pulse(
                                KEY_MASK(nav_key),
                                now_ms,
                                BOARD_BUTTON_MENU_PULSE_MS);
                            s_menu_repeat_fired = true;
                            s_menu_last_repeat_ms = now_ms;
                        }
                        else if (held_ms >= BOARD_BUTTON_MENU_REPEAT_DELAY_MS &&
                                 (uint32_t)(now_ms - s_menu_last_repeat_ms) >= BOARD_BUTTON_MENU_REPEAT_MS) {
                            trigger_pulse(
                                KEY_MASK(nav_key),
                                now_ms,
                                BOARD_BUTTON_MENU_PULSE_MS);
                            s_menu_last_repeat_ms = now_ms;
                        }
                    }
                }
            }
            else {
                /* Active gameplay (or intermission/finale). */
                if (s_single_btn == DOOM_BTN_GREEN) {
                    if (held_ms >= BOARD_BUTTON_CHORD_WINDOW_MS) {
                        s_turn_hold_fired = true;
                        held_keys |= KEY_MASK(KEYD_LEFT);
                    }
                }
                else if (s_single_btn == DOOM_BTN_RED) {
                    if (held_ms >= BOARD_BUTTON_CHORD_WINDOW_MS) {
                        s_turn_hold_fired = true;
                        held_keys |= KEY_MASK(KEYD_RIGHT);
                    }
                }
                else if (s_single_btn == DOOM_BTN_YELLOW) {
                    if (held_ms >= BOARD_BUTTON_LONG_PRESS_MS) {
                        s_yellow_long_fired = true;
                        held_keys |= KEY_MASK(KEYD_B);
                    }
                }
            }
        }
        else {
            /* All buttons released: resolve any pending short tap. */
            if (s_single_btn != 0U) {
                if (title_mode) {
                    trigger_pulse(
                        KEY_MASK(KEYD_START),
                        now_ms,
                        BOARD_BUTTON_MENU_PULSE_MS);
                }
                else if (menu_mode) {
                    if (s_single_btn == DOOM_BTN_YELLOW) {
                        trigger_pulse(
                            KEY_MASK(KEYD_A),
                            now_ms,
                            BOARD_BUTTON_MENU_PULSE_MS);
                    }
                    else if (!s_menu_repeat_fired) {
                        const int nav_key =
                            (s_single_btn == DOOM_BTN_GREEN)
                            ? KEYD_UP
                            : KEYD_DOWN;
                        trigger_pulse(
                            KEY_MASK(nav_key),
                            now_ms,
                            BOARD_BUTTON_MENU_PULSE_MS);
                    }
                }
                else if (in_level &&
                         s_single_btn == DOOM_BTN_YELLOW &&
                         !s_yellow_long_fired) {
                    /* Short press of Yellow toggles continuous forward movement. */
                    s_forward_toggle = !s_forward_toggle;
                }
                else if (in_level &&
                         (s_single_btn == DOOM_BTN_GREEN ||
                          s_single_btn == DOOM_BTN_RED) &&
                         !s_turn_hold_fired) {
                    /* Quick single-button tap nudges turn left/right cleanly. */
                    const int turn_key =
                        (s_single_btn == DOOM_BTN_GREEN)
                        ? KEYD_LEFT
                        : KEYD_RIGHT;
                    trigger_pulse(
                        KEY_MASK(turn_key),
                        now_ms,
                        BOARD_BUTTON_MENU_PULSE_MS);
                }
                else if (!in_level &&
                         s_single_btn == DOOM_BTN_YELLOW &&
                         !s_yellow_long_fired) {
                    /* On intermission/finale screens, tapping Yellow advances. */
                    trigger_pulse(
                        KEY_MASK(KEYD_A),
                        now_ms,
                        BOARD_BUTTON_PULSE_MS);
                }

                clear_single_gesture();
            }
        }
    }

    uint16_t new_keys = (uint16_t)(s_pulse_keys | held_keys);
    if (in_level && !menu_mode && !title_mode && s_forward_toggle) {
        new_keys |= KEY_MASK(KEYD_UP);
    }

    apply_keys(new_keys);
}

void doom_input_step_adc(
    int adc_raw,
    uint32_t now_ms,
    bool menu_mode,
    bool title_mode,
    bool in_level)
{
    uint8_t classified_mask = 0U;
    const bool classified = doom_input_classify_adc(adc_raw, &classified_mask);
    const uint8_t cand_state =
        classified ? classified_mask : DOOM_BTN_UNCLASSIFIED;

    doom_input_step(cand_state, now_ms, menu_mode, title_mode, in_level);
    log_adc_diagnostics(adc_raw, classified, cand_state, s_stable_mask, now_ms);
}

void doom_input_poll(void)
{
    if (!s_adc_initialized) {
        return;
    }

    const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
    int adc_raw = 0;
    const esp_err_t err = read_adc_averaged(&adc_raw);
    if (err != ESP_OK) {
        if (!s_read_err_log_valid ||
            (uint32_t)(now_ms - s_read_err_log_ms) >= BOARD_BUTTON_ADC_CAL_LOG_INTERVAL_MS) {
            ESP_LOGW(
                TAG,
                "ADC read failed on GPIO%d (ADC%d_CH%d): %s",
                (int)BOARD_BUTTON_ADC_PIN,
                (int)BOARD_BUTTON_ADC_UNIT + 1,
                (int)BOARD_BUTTON_ADC_CHANNEL,
                esp_err_to_name(err));
            s_read_err_log_valid = true;
            s_read_err_log_ms = now_ms;
        }
        return;
    }

    const bool menu_mode =
        (_g != NULL) && (_g->menuactive || _g->messageToPrint);
    const bool title_mode =
        (_g != NULL) && (_g->gamestate == GS_DEMOSCREEN) && !menu_mode;
    const bool in_level =
        (_g != NULL) && (_g->gamestate == GS_LEVEL);

    doom_input_step_adc(adc_raw, now_ms, menu_mode, title_mode, in_level);
}
