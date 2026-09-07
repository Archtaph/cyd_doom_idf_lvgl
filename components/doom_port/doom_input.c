/*
 * File     : doom_input.c
 * Platform : ESP32-2432S028R CYD / ESP-IDF
 * Author   : Daniel Fridman (Schermaiolo)
 *
 * Merge calibrated touch and Funduino joystick input into GBADoom keys.
 *
 * Input sources own independent key masks and are ORed before transitions are
 * posted.  This matters when, for example, the physical joystick holds FIRE
 * while the touchscreen also touches FIRE: releasing either source alone must
 * not release a key still held by the other source.
 */

/* GBADoom headers must be parsed before ESP-IDF headers. */
#include "doomtype.h"
#include "doomdef.h"
#include "d_event.h"
#include "d_main.h"
#include "global_data.h"

#include "doom_input.h"

#include <stdbool.h>
#include <stdint.h>

#include "board_config.h"
#include "controller_input.h"
#include "touch_input.h"

/* -------------------------------------------------------------------------- */
/* Virtual-touch geometry                                                     */
/* -------------------------------------------------------------------------- */

#define DPAD_RIGHT_EDGE          176
#define DPAD_LEFT_THRESHOLD      60
#define DPAD_RIGHT_THRESHOLD     116
#define DPAD_UP_THRESHOLD        122
#define DPAD_DOWN_THRESHOLD      178

#define TOP_STRIP_HEIGHT         48
#define MENU_RIGHT_EDGE          96
#define MAP_LEFT_EDGE            224

#define ACTION_SPLIT_Y           144

/* -------------------------------------------------------------------------- */
/* Physical joystick tuning                                                   */
/* -------------------------------------------------------------------------- */

/*
 * About 12% of a 12-bit ADC range.  The center is measured at startup, so this
 * is only the neutral dead zone around the real potentiometer center.
 */
#define JOYSTICK_DEADZONE_RAW    500

#define KEY_MASK(key) \
    ((uint16_t)(1U << (unsigned)(key)))


static uint16_t s_touch_keys_held;
static uint16_t s_controller_keys_held;
static uint16_t s_posted_keys_held;

/*
 * The Funduino K switch doubles as MENU ENTER while a Doom menu is open and
 * FIRE during gameplay.  Latch the logical key for the whole physical press
 * so a menu selection that closes the menu cannot turn the same held press
 * into an immediate FIRE event.
 */
static bool s_controller_k_was_pressed;
static int s_controller_k_latched_key = KEYD_B;

/* -------------------------------------------------------------------------- */
/* GBADoom event generation                                                   */
/* -------------------------------------------------------------------------- */

/* Post one GBADoom key event only when a logical key changes state. */
static void post_key(
    evtype_t type,
    int key)
{
    event_t event = {
        .type = type,
        .data1 = key,
        .data2 = 0,
        .data3 = 0,
    };

    D_PostEvent(&event);
}

/* Merge all enabled physical input sources before updating the engine key state. */
static void apply_merged_keys(void)
{
    static const int keys[] = {
        KEYD_UP,
        KEYD_DOWN,
        KEYD_LEFT,
        KEYD_RIGHT,
        KEYD_A,
        KEYD_B,
        KEYD_START,
        KEYD_SELECT,
    };

    const uint16_t new_keys =
        s_touch_keys_held |
        s_controller_keys_held;

    for (unsigned i = 0;
         i < sizeof(keys) / sizeof(keys[0]);
         i++) {

        const int key = keys[i];
        const uint16_t bit = KEY_MASK(key);
        const bool was_down =
            (s_posted_keys_held & bit) != 0;
        const bool is_down =
            (new_keys & bit) != 0;

        if (was_down == is_down) {
            continue;
        }

        post_key(
            is_down ? ev_keydown : ev_keyup,
            key);
    }

    s_posted_keys_held = new_keys;
}

/* -------------------------------------------------------------------------- */
/* Touch source                                                               */
/* -------------------------------------------------------------------------- */

/* Translate one calibrated touch point into the virtual Doom control bitmask. */
static uint16_t touch_zone_to_keys(
    int x,
    int y)
{
    if (y < TOP_STRIP_HEIGHT) {
        if (x < MENU_RIGHT_EDGE) {
            return KEY_MASK(KEYD_START);
        }

        if (x >= MAP_LEFT_EDGE) {
            return KEY_MASK(KEYD_SELECT);
        }

        return 0;
    }

    if (x < DPAD_RIGHT_EDGE) {
        uint16_t keys = 0;

        if (x < DPAD_LEFT_THRESHOLD) {
            keys |= KEY_MASK(KEYD_LEFT);
        }
        else if (x > DPAD_RIGHT_THRESHOLD) {
            keys |= KEY_MASK(KEYD_RIGHT);
        }

        if (y < DPAD_UP_THRESHOLD) {
            keys |= KEY_MASK(KEYD_UP);
        }
        else if (y > DPAD_DOWN_THRESHOLD) {
            keys |= KEY_MASK(KEYD_DOWN);
        }

        return keys;
    }

    return
        y < ACTION_SPLIT_Y
        ? KEY_MASK(KEYD_A)
        : KEY_MASK(KEYD_B);
}

/* Poll the optional touch backend and update its contribution to the merged key state. */
static void poll_touch(void)
{
    touch_input_sample_t sample;

    if (touch_input_read(&sample) != ESP_OK) {
        return;
    }

    uint16_t keys = 0;

    if (sample.pressed) {
        keys = touch_zone_to_keys(sample.x, sample.y);
    }

    if (keys == s_touch_keys_held) {
        return;
    }

    s_touch_keys_held = keys;
}

/* -------------------------------------------------------------------------- */
/* Physical Funduino source                                                   */
/* -------------------------------------------------------------------------- */

/* Translate the Funduino analog axes and pushbutton into Doom movement/action keys. */
static uint16_t controller_sample_to_keys(
    const controller_input_sample_t *sample)
{
    uint16_t keys = 0;

    /* Funduino at 3.3 V: left is low X, right is high X. */
    if (sample->x_raw < sample->x_center - JOYSTICK_DEADZONE_RAW) {
        keys |= KEY_MASK(KEYD_LEFT);
    }
    else if (sample->x_raw > sample->x_center + JOYSTICK_DEADZONE_RAW) {
        keys |= KEY_MASK(KEYD_RIGHT);
    }

    /* Funduino at 3.3 V: down is low Y, up is high Y. */
    if (sample->y_raw < sample->y_center - JOYSTICK_DEADZONE_RAW) {
        keys |= KEY_MASK(KEYD_DOWN);
    }
    else if (sample->y_raw > sample->y_center + JOYSTICK_DEADZONE_RAW) {
        keys |= KEY_MASK(KEYD_UP);
    }

    /*
     * GBADoom uses A as menu-enter/use and B as fire/menu-back.  Therefore K
     * cannot be hard-wired to B: in a menu that would go back instead of
     * selecting the highlighted entry.  Choose the logical key on the press
     * edge and keep it latched until release.
     */
    if (sample->key_pressed) {
        if (!s_controller_k_was_pressed) {
            const bool menu_active =
                _g != NULL && _g->menuactive;

            s_controller_k_latched_key =
                menu_active ? KEYD_A : KEYD_B;
            s_controller_k_was_pressed = true;

        }

        keys |= KEY_MASK(s_controller_k_latched_key);
    }
    else {
        s_controller_k_was_pressed = false;
        s_controller_k_latched_key = KEYD_B;
    }

    return keys;
}

/* Poll the physical joystick backend and update its contribution to the merged key state. */
static void poll_controller(void)
{
    if (!controller_input_is_ready()) {
        if (s_controller_keys_held != 0) {
            s_controller_keys_held = 0;
        }
        return;
    }

    controller_input_sample_t sample;
    const esp_err_t err = controller_input_read(&sample);

    if (err != ESP_OK) {
        if (s_controller_keys_held != 0) {
            s_controller_keys_held = 0;
        }
        return;
    }

    const uint16_t keys =
        controller_sample_to_keys(&sample);

    if (keys == s_controller_keys_held) {
        return;
    }

    s_controller_keys_held = keys;
}

/* -------------------------------------------------------------------------- */
/* Public API                                                                 */
/* -------------------------------------------------------------------------- */

/* Release all logical keys before entering a new gameplay session. */
void doom_input_reset(void)
{
    s_touch_keys_held = 0;
    s_controller_keys_held = 0;
    s_controller_k_was_pressed = false;
    s_controller_k_latched_key = KEYD_B;
    apply_merged_keys();
}

/* Poll every enabled input source once for the current Doom frame. */
void doom_input_poll(void)
{
    if (BOARD_INPUT_ENABLE_TOUCH) {
        poll_touch();
    }
    else {
        s_touch_keys_held = 0;
    }

    if (BOARD_INPUT_ENABLE_CONTROLLER) {
        poll_controller();
    }
    else {
        s_controller_keys_held = 0;
    }

    apply_merged_keys();
}
