<!--
File   : memory-model.md
Author : Daniel Fridman (Schermaiolo)
-->

# Memory and Task Model

The target is a classic ESP32 without PSRAM, so allocation order and buffer lifetime are part of the renderer design.

## Early GBADoom zone reservation

`app_main()` calls `doom_port_prepare_memory()` before mounting the SD card and before creating the launcher/Doom task. That function enters GBADoom's `Z_Init()` allocator so the engine can reserve its large contiguous internal-RAM zone before smaller allocations fragment the heap.

```text
reset
  |
  +-- reserve GBADoom zone
  +-- mount optional SD card
  +-- allocate Doom task stack
  +-- initialize LVGL / launcher
  `-- allocate Doom framebuffer later at gameplay start
```

## One launcher/Doom task

The UI and game execute sequentially on the same FreeRTOS task:

- stack: 24 KiB
- priority: 2
- core: 1

The launcher returns only when gameplay is requested, then the same task enters GBADoom. This avoids reserving a launcher stack and a gameplay stack at the same time.

## Doom framebuffer

The framebuffer allocation is:

```text
120 x 160 x sizeof(uint16_t) = 38,400 bytes
```

GBADoom duplicates its palette index into both bytes of each 16-bit pixel. The ESP32 renderer reinterprets the allocation as a 240x160 indexed-I8 stream rather than expanding it into another image.

## LVGL draw buffer

LVGL uses partial rendering with:

```text
320 pixels x 8 lines x 2 bytes = 5120 bytes
```

Only one LVGL draw buffer is allocated because the display callback copies launcher pixels into ST7789-owned DMA buffers before returning the buffer to LVGL.

## ST7789 DMA buffers

The LCD driver owns two ping-pong buffers:

```text
2 x 5120 bytes = 10,240 bytes
```

During indexed Doom presentation the CPU fills one buffer with scaled/palette-converted pixels while queued SPI DMA can own the other. A buffer is never overwritten while its transaction is in flight.

## Why there is no full-screen RGB565 gameplay buffer

A 320x240 RGB565 framebuffer would require:

```text
320 x 240 x 2 = 153,600 bytes
```

That allocation is avoided. RGB565 pixels exist only in the small DMA chunks sent to the LCD.

## Save storage

The partition table reserves 32 KiB at `0x110000` under the `sram` name, but persistence is not implemented. `doom_sram.c` returns zero-filled save data and ignores writes so GBADoom never consumes uninitialized data while the persistent backend is absent.

---

## Author

Daniel Fridman (Schermaiolo)
Embedded Software Engineer

## License

Project-specific code is licensed under GPL-2.0-or-later. See the root [`LICENSE`](../LICENSE). Third-party code and game data retain their own terms.
