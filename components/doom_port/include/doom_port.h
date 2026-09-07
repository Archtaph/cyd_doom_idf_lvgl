/*
 * File     : doom_port.h
 * Platform : ESP32-2432S028R CYD / ESP-IDF
 * Author   : Daniel Fridman (Schermaiolo)
 *
 * Public entry points for the GBADoom-to-ESP-IDF platform layer.
 */

#pragma once

/*
 * Reserve GBADoom's contiguous zone before other runtime allocations fragment
 * internal RAM. Call once from app_main() before creating the Doom task.
 */
void doom_port_prepare_memory(void);

/*
 * Initialize the platform backends and enter GBADoom.
 *
 * This function normally does not return.
 */
void doom_port_run(void);
