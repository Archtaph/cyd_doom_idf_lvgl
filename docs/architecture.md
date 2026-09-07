<!--
File   : architecture.md
Author : Daniel Fridman (Schermaiolo)
-->

# Architecture

The project separates the upstream game engine from the ESP-IDF platform and board code. The important design constraint is the classic ESP32's limited internal RAM: the renderer must avoid a second full-screen RGB565 framebuffer while still allowing LVGL to own the display lifecycle.

---

## Design rules

1. Keep the GBADoom source snapshot isolated under `third_party/gbadoom`.
2. Keep board GPIO and geometry in one board component.
3. Reserve GBADoom's large contiguous zone before the task stack and UI allocations fragment internal RAM.
4. Keep one Doom framebuffer and convert indexed pixels only while filling small LCD DMA buffers.
5. Keep the launcher and gameplay on the same long-lived LVGL display object and flush callback.
6. Release microSD resources before the final gameplay display transport lifetime.

---

## Component boundaries

### `board`

Single source for verified display, touch, SD-card and Funduino GPIO definitions plus input feature switches.

### `st7789`

Owns the LCD SPI device and two DMA buffers. It provides:

- panel initialization and landscape/BGR configuration
- address-window programming
- RGB565 wire-order blits for normal LVGL partial refreshes
- indexed-I8 palette lookup and nearest-neighbor scaling for Doom
- optional horizontal source mirroring required by the GBADoom framebuffer view

The driver does not include GBADoom headers and does not own Doom state.

### `lvgl_port`

Owns the shared LVGL runtime and registered display flush callback.

The launcher uses a small partial RGB565 draw buffer. During Doom, the same callback recognizes that an indexed frame has been published and sends the full frame through `st7789_blit_indexed8_scaled()` on the first callback of each full-screen invalidation.

### `launcher`

Builds the LVGL user interface, polls the enabled input devices, scans the SD-card WAD directory and starts WAD installation. When PLAY is selected it replaces the launcher screen with the persistent Doom LVGL surface rather than deinitializing LVGL.

### `sdcard`

Mounts and unmounts the onboard card with ESP-IDF SDSPI/FATFS. It does not contain WAD policy.

### `wad_manager`

Browses `/sdcard/cyd-doom/wads`, validates candidate IWADs, writes the raw flash WAD partition and CRC32-verifies the completed installation.

### `controller_input`

Reads the Funduino shield's two analog axes and active-low button. It exposes raw averaged values plus the center point measured at startup.

### `xpt2046` + `touch_input`

`xpt2046` handles low-level raw resistive-touch samples. `touch_input` applies the CYD-specific landscape calibration. Touch is currently compiled in but disabled by the board feature switch.

### `doom_port`

Implements the ESP-IDF platform hooks expected by GBADoom:

- zone reservation/startup ordering
- flash-mapped IWAD setup
- framebuffer allocation
- RGB888 to wire-ready RGB565 palette conversion
- LVGL frame presentation
- timing and logging hooks
- merged gameplay input
- safe non-persistent save stubs

---

## Application lifecycle

```text
app_main()
  |
  +-- doom_port_prepare_memory()
  |     `-- Z_Init(): reserve GBADoom zone early
  |
  +-- sdcard_mount()                  optional
  |
  `-- create 24 KiB task on core 1
         |
         `-- launcher_run()
               |
               +-- lvgl_port_init()
               |     +-- ST7789 init
               |     +-- LVGL init
               |     `-- 5120-byte partial draw buffer
               |
               +-- optional WAD browse/install
               |
               `-- lvgl_port_prepare_doom_surface()
                     +-- cold-reset ST7789 transport
                     `-- keep LVGL display + flush callback alive

         SD unmount
               |
               v
         doom_port_run()
               |
               +-- mmap IWAD from raw flash partition
               +-- recreate ST7789 transport
               +-- allocate 38.4 KiB Doom framebuffer
               +-- initialize enabled gameplay input
               +-- InitGlobals()
               `-- D_DoomMain()
```

## Why the SD card is released before gameplay

The SD card is only needed by the launcher. Doom executes against a flash-mapped WAD, so keeping FATFS/SDSPI active would retain resources that are no longer useful. `main.c` unmounts the card before `doom_port_run()` enters the final gameplay lifetime.

## Why LVGL remains alive

The launcher and Doom use the same LVGL display owner. `lvgl_port_prepare_doom_surface()` deletes the launcher screen and loads an opaque gameplay screen, but the LVGL display object and `flush_cb` remain registered. This gives one explicit presentation lifecycle from UI to game.

See [`lvgl-rendering.md`](lvgl-rendering.md) for the frame-level details.

---

## Author

Daniel Fridman (Schermaiolo)
Embedded Software Engineer

## License

Project-specific code is licensed under GPL-2.0-or-later. See the root [`LICENSE`](../LICENSE). Third-party code and game data retain their own terms.
