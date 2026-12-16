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
 *   Physical layout on board (left -> center -> right):
 *     Left = Red, Center = Yellow, Right = Green
 *
 *   Gameplay controls:
 *     Red (left)              : Turn left  (KEYD_LEFT)
 *     Green (right)           : Turn right (KEYD_RIGHT)
 *     Yellow (center short)   : Toggle move forward (KEYD_UP)
 *     Yellow (center long)    : Fire while held     (KEYD_B)
 *     Yellow + Red (C+L)      : Open door / Use     (KEYD_A)
 *     Yellow + Green (C+R)    : Cycle weapon up     (KEYD_A + KEYD_R)
 *     Green + Red (R+L >=400ms): Open menu          (KEYD_START)
 *
 *   Menu controls (when _g->menuactive || _g->messageToPrint):
 *     Red (left)              : Cursor up           (KEYD_UP, with auto-repeat)
 *     Green (right)           : Cursor down         (KEYD_DOWN, with auto-repeat)
 *     Yellow (center)         : Confirm / Enter     (KEYD_A)
 *     Green + Red (short)     : Back to parent menu (KEYD_B)
 *     Green + Red (>=400ms)   : Close menu          (KEYD_START)
 *
 *   Notes:
 *     - All 7 threshold windows (idle, 3 single-press, 3 two-button chords)
 *       in board_config.h are calibrated from hardware measurements; values
 *       >= 2701 (including pressing all 3 buttons) are unclassified.
 *     - Green alone (~2300) and Green+Red (~2400..2500) are close in voltage.
 *       Hold-state hysteresis, unclassified drift tolerance, and the 400ms
 *       hold requirement on Green+Red prevent accidental turn dropouts or
 *       spurious menu opens while keeping Yellow+Red / Yellow+Green immediate.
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

static bool s_menu_chord_active;
static uint32_t s_menu_chord_start_ms;
static bool s_menu_chord_from_menu;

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

static void clear_menu_chord(void)
{
    s_menu_chord_active = false;
    s_menu_chord_start_ms = 0U;
    s_menu_chord_from_menu = false;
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

static bool in_hysteresis_window(
    int raw,
    int min_v,
    int max_v,
    int low_margin,
    int high_margin)
{
    if (min_v < 0 || max_v < min_v) {
        return false;
    }

    int lo = min_v - low_margin;
    const int hi = max_v + high_margin;

    /* Never let a held-button hysteresis window encroach on explicit NONE. */
    if (BOARD_BUTTON_ADC_NONE_MIN >= 0 &&
        BOARD_BUTTON_ADC_NONE_MAX >= BOARD_BUTTON_ADC_NONE_MIN &&
        lo <= BOARD_BUTTON_ADC_NONE_MAX) {
        lo = BOARD_BUTTON_ADC_NONE_MAX + 1;
    }

    return (raw >= lo) && (raw <= hi);
}

static bool classify_adc_with_hysteresis(
    int adc_raw,
    uint8_t held_mask,
    uint8_t *out_mask)
{
    /* Explicit release (NONE window) always wins immediately. */
    if (in_adc_window(adc_raw, BOARD_BUTTON_ADC_NONE_MIN, BOARD_BUTTON_ADC_NONE_MAX)) {
        if (out_mask != NULL) {
            *out_mask = 0U;
        }
        return true;
    }

    switch (held_mask & DOOM_BTN_MASK_VALID) {
        case DOOM_BTN_RED:
            if (in_hysteresis_window(
                    adc_raw,
                    BOARD_BUTTON_ADC_RED_MIN,
                    BOARD_BUTTON_ADC_RED_MAX,
                    0,
                    BOARD_BUTTON_ADC_HOLD_HYST)) {
                if (out_mask != NULL) {
                    *out_mask = DOOM_BTN_RED;
                }
                return true;
            }
            break;

        case DOOM_BTN_YELLOW:
            if (in_hysteresis_window(
                    adc_raw,
                    BOARD_BUTTON_ADC_YELLOW_MIN,
                    BOARD_BUTTON_ADC_YELLOW_MAX,
                    BOARD_BUTTON_ADC_HOLD_HYST,
                    BOARD_BUTTON_ADC_HOLD_HYST)) {
                if (out_mask != NULL) {
                    *out_mask = DOOM_BTN_YELLOW;
                }
                return true;
            }
            break;

        case DOOM_BTN_GREEN:
            if (in_hysteresis_window(
                    adc_raw,
                    BOARD_BUTTON_ADC_GREEN_MIN,
                    BOARD_BUTTON_ADC_GREEN_MAX,
                    BOARD_BUTTON_ADC_HOLD_HYST,
                    BOARD_BUTTON_ADC_GREEN_HOLD_HYST)) {
                if (out_mask != NULL) {
                    *out_mask = DOOM_BTN_GREEN;
                }
                return true;
            }
            break;

        case (DOOM_BTN_GREEN | DOOM_BTN_RED):
            if (in_hysteresis_window(
                    adc_raw,
                    BOARD_BUTTON_ADC_GREEN_RED_MIN,
                    BOARD_BUTTON_ADC_GREEN_RED_MAX,
                    BOARD_BUTTON_ADC_GREEN_RED_HOLD_HYST,
                    BOARD_BUTTON_ADC_GREEN_RED_HOLD_HYST)) {
                if (out_mask != NULL) {
                    *out_mask = (uint8_t)(DOOM_BTN_GREEN | DOOM_BTN_RED);
                }
                return true;
            }
            break;

        default:
            break;
    }

    return doom_input_classify_adc(adc_raw, out_mask);
}

/*
 * Whole-state debouncer for resistor-ladder analog levels:
 *   - Requires the same classified state to persist across both
 *     BOARD_BUTTON_DEBOUNCE_SAMPLES consecutive polls and
 *     BOARD_BUTTON_DEBOUNCE_MS elapsed milliseconds before committing.
 *   - While a button is stably held, transient unclassified levels are held
 *     through for up to BOARD_BUTTON_UNCLASSIFIED_HOLD_MS so brief ADC drift
 *     does not interrupt turning, firing, or forward-toggle presses. Explicit
 *     NONE or another valid button still commits after normal debounce.
 */
static uint8_t debounce_state(
    uint8_t raw_state,
    uint32_t now_ms,
    bool *out_unclassified_dropped)
{
    if (out_unclassified_dropped != NULL) {
        *out_unclassified_dropped = false;
    }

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

    if (s_cand_state == DOOM_BTN_UNCLASSIFIED) {
        const uint32_t drop_ms =
            (s_stable_mask != 0U)
            ? (uint32_t)BOARD_BUTTON_UNCLASSIFIED_HOLD_MS
            : (uint32_t)BOARD_BUTTON_DEBOUNCE_MS;

        if (s_cand_count >= min_samples && elapsed_ms >= drop_ms) {
            if (s_stable_mask != 0U) {
                s_stable_mask = 0U;
                s_stable_since_ms = s_cand_since_ms;
                if (out_unclassified_dropped != NULL) {
                    *out_unclassified_dropped = true;
                }
            }
        }
        return s_stable_mask;
    }

    if (s_cand_count >= min_samples && elapsed_ms >= BOARD_BUTTON_DEBOUNCE_MS) {
        if (s_cand_state != s_stable_mask) {
            s_stable_mask = s_cand_state;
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
    clear_menu_chord();

    apply_keys(0);
}

void doom_input_step(
    uint8_t raw_mask,
    uint32_t now_ms,
    bool menu_mode,
    bool title_mode,
    bool in_level)
{
    bool unclassified_dropped = false;
    const uint8_t stable = debounce_state(raw_mask, now_ms, &unclassified_dropped);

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
     * If a prolonged unclassified reading forced a fail-safe drop to NONE,
     * discard any in-progress gesture without firing short-tap actions.
     */
    if (unclassified_dropped) {
        s_use_chord_active = false;
        clear_single_gesture();
        clear_menu_chord();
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
        clear_menu_chord();
        if (stable != 0U) {
            s_wait_all_release = true;
        }
    }

    uint16_t held_keys = 0;

    if (s_wait_all_release) {
        if (s_use_chord_active) {
            const bool use_still_held =
                ((stable & (DOOM_BTN_YELLOW | DOOM_BTN_RED)) ==
                 (DOOM_BTN_YELLOW | DOOM_BTN_RED)) &&
                ((stable & DOOM_BTN_GREEN) == 0U);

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
            clear_menu_chord();
        }
    }
    else {
        const unsigned pressed_count = count_bits3(stable);
        const bool is_green_red_only =
            (stable == (uint8_t)(DOOM_BTN_GREEN | DOOM_BTN_RED));

        /*
         * If a GREEN+RED chord ended before BOARD_BUTTON_MENU_HOLD_MS:
         *   - In menu mode (when initiated as a menu chord, not Green repeat
         *     drift), fire Back (KEYD_B). If one finger lingered, wait for full
         *     release so the lingering button does not move the menu cursor.
         *   - On direct release to NONE, clear single-gesture state so an
         *     aborted GREEN+RED press does not emit a stray turn nudge.
         */
        if (s_menu_chord_active && !is_green_red_only) {
            const bool resolve_menu_back = menu_mode && s_menu_chord_from_menu;
            clear_menu_chord();

            if (resolve_menu_back && pressed_count < 2U) {
                trigger_pulse(
                    KEY_MASK(KEYD_B),
                    now_ms,
                    BOARD_BUTTON_MENU_PULSE_MS);
                clear_single_gesture();
                if (stable != 0U) {
                    s_wait_all_release = true;
                }
            }
            else if (stable == 0U) {
                clear_single_gesture();
            }
        }

        if (s_wait_all_release) {
            /* Short-press menu Back transitioned to wait-for-release above. */
        }
        else if (pressed_count >= 2U) {
            if ((stable & (DOOM_BTN_YELLOW | DOOM_BTN_RED)) ==
                (DOOM_BTN_YELLOW | DOOM_BTN_RED)) {
                /* Yellow + Red (center + left): Open door / Use in gameplay. */
                clear_single_gesture();
                clear_menu_chord();

                if (title_mode) {
                    trigger_pulse(
                        KEY_MASK(KEYD_START),
                        now_ms,
                        BOARD_BUTTON_MENU_PULSE_MS);
                    s_wait_all_release = true;
                }
                else if (menu_mode) {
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
            else if ((stable & (DOOM_BTN_YELLOW | DOOM_BTN_GREEN)) ==
                     (DOOM_BTN_YELLOW | DOOM_BTN_GREEN)) {
                /* Yellow + Green (center + right): cycle weapon up (KEYD_A + KEYD_R). */
                clear_single_gesture();
                clear_menu_chord();

                if (!menu_mode && !title_mode) {
                    trigger_pulse(
                        KEY_MASK(KEYD_A) | KEY_MASK(KEYD_R),
                        now_ms,
                        BOARD_BUTTON_PULSE_MS);
                }
                s_wait_all_release = true;
            }
            else if (is_green_red_only) {
                /*
                 * Green + Red (right + left):
                 *   - Hold >= BOARD_BUTTON_MENU_HOLD_MS (400ms): toggle menu
                 *     (KEYD_START).
                 *   - Short press (< 400ms) in menu: Back (KEYD_B), resolved on
                 *     release above.
                 *   - While holding Green (turning in gameplay, or down-repeat
                 *     in menu), keep Green gesture state alive across brief
                 *     drift into the adjacent GREEN+RED ADC band.
                 */
                const bool green_turn_drift =
                    (!menu_mode && !title_mode &&
                     s_single_btn == DOOM_BTN_GREEN);
                const bool green_menu_repeat_drift =
                    (menu_mode &&
                     s_single_btn == DOOM_BTN_GREEN &&
                     s_menu_repeat_fired);

                if (!green_turn_drift && !green_menu_repeat_drift) {
                    clear_single_gesture();
                }

                if (!s_menu_chord_active) {
                    s_menu_chord_active = true;
                    s_menu_chord_start_ms = s_stable_since_ms;
                    s_menu_chord_from_menu =
                        (menu_mode && !green_menu_repeat_drift);
                }

                const uint32_t chord_held_ms =
                    (uint32_t)(now_ms - s_menu_chord_start_ms);

                if (chord_held_ms >= BOARD_BUTTON_MENU_HOLD_MS) {
                    s_forward_toggle = false;
                    trigger_pulse(
                        KEY_MASK(KEYD_START),
                        now_ms,
                        BOARD_BUTTON_MENU_PULSE_MS);
                    clear_single_gesture();
                    clear_menu_chord();
                    s_wait_all_release = true;
                }
                else if (green_turn_drift && s_turn_hold_fired) {
                    held_keys |= KEY_MASK(KEYD_RIGHT);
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
                            (s_single_btn == DOOM_BTN_RED)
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
                if (s_single_btn == DOOM_BTN_RED) {
                    if (held_ms >= BOARD_BUTTON_CHORD_WINDOW_MS) {
                        s_turn_hold_fired = true;
                        held_keys |= KEY_MASK(KEYD_LEFT);
                    }
                }
                else if (s_single_btn == DOOM_BTN_GREEN) {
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
                            (s_single_btn == DOOM_BTN_RED)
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
                        (s_single_btn == DOOM_BTN_RED)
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
    const bool classified =
        classify_adc_with_hysteresis(adc_raw, s_stable_mask, &classified_mask);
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
