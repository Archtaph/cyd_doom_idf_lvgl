/*
 * File     : gba_functions.h
 * Platform : ESP32-2432S028R CYD / ESP-IDF
 * Author   : Daniel Fridman (Schermaiolo)
 *
 * ESP32 overlay for GBADoom's save/load helpers.
 *
 * The local include directory is searched before the GBADoom include directory.
 * We include the upstream header with its SRAM
 * helpers temporarily renamed, then expose ESP32-safe replacements under the
 * names expected by the engine.
 */

#pragma once

#define SaveSRAM gbadoom_upstream_SaveSRAM
#define LoadSRAM gbadoom_upstream_LoadSRAM

#include_next "gba_functions.h"

#undef SaveSRAM
#undef LoadSRAM

void doom_sram_save(
    const byte *src,
    unsigned int size,
    unsigned int offset);

void doom_sram_load(
    byte *dst,
    unsigned int size,
    unsigned int offset);

/* Forward an upstream save request to the ESP32 save backend. */
inline static void SaveSRAM(
    const byte *src,
    unsigned int size,
    unsigned int offset)
{
    doom_sram_save(src, size, offset);
}

/* Forward an upstream load request to the ESP32 save backend. */
inline static void LoadSRAM(
    byte *dst,
    unsigned int size,
    unsigned int offset)
{
    doom_sram_load(dst, size, offset);
}
