/*
 * File     : doom_iwad.h
 * Platform : ESP32-2432S028R CYD / ESP-IDF
 * Author   : Daniel Fridman (Schermaiolo)
 *
 * Runtime IWAD symbols expected by the upstream GBADoom sources.
 *
 * Upstream GBADoom normally links the IWAD as a large generated C array. The
 * ESP32 port instead points these symbols at a memory-mapped flash partition.
 */

#pragma once

extern const unsigned char *doom_iwad;
extern unsigned int doom_iwad_len;
