/*
 * File     : doom_input.h
 * Platform : ESP32-2432S028R CYD / ESP-IDF
 * Author   : Daniel Fridman (Schermaiolo)
 *
 * Input translation between ESP32 devices and GBADoom key events.
 *
 * The implementation merges XPT2046 touch input with the external Funduino
 * joystick without modifying the upstream engine.
 */

#pragma once

/* Release all keys currently owned by the platform input layer. */
void doom_input_reset(void);

/* Poll supported input devices and post key transitions to GBADoom. */
void doom_input_poll(void);
