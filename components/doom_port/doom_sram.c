/*
 * File     : doom_sram.c
 * Platform : ESP32-2432S028R CYD / ESP-IDF
 * Author   : Daniel Fridman (Schermaiolo)
 *
 * Safe non-persistent save backend for GBADoom.
 *
 * Upstream non-GBA LoadSRAM() does not initialize its destination buffer. Until
 * persistent storage is implemented, reads therefore return zero-filled data
 * and writes are ignored. The reserved flash partition can later
 * replace these stubs without changing the upstream engine.
 */

#include <string.h>

/* Return zero-filled save data until persistent storage is implemented. */
void doom_sram_load(
    unsigned char *dst,
    unsigned int size,
    unsigned int offset)
{
    (void)offset;
    memset(dst, 0, size);
}

/* Ignore save writes until persistent storage is implemented. */
void doom_sram_save(
    const unsigned char *src,
    unsigned int size,
    unsigned int offset)
{
    (void)src;
    (void)size;
    (void)offset;
}
