<!--
File   : README.md
Author : Daniel Fridman (Schermaiolo)
-->

# CYD Doom — ESP-IDF + LVGL

![ESP32](https://img.shields.io/badge/ESP32-CYD-red)
![ESP-IDF](https://img.shields.io/badge/ESP--IDF-6.2.0-darkred)
![LVGL](https://img.shields.io/badge/LVGL-9.5.0-blue)
![Doom](https://img.shields.io/badge/Doom-GBADoom-darkgreen)
![License](https://img.shields.io/badge/License-GPL--2.0--or--later-orange)

A native **ESP-IDF** port of **GBADoom** for the ESP32 Cheap Yellow Display, with LVGL for flushing images, built for the classic ESP32 **without PSRAM**.

The project keeps Doomhack's upstream GBADoom engine in `third_party/gbadoom` and implements the ESP32 board/platform integration as ESP-IDF components. Doom publishes its indexed 8-bit frame to LVGL, invalidates the gameplay surface, and the registered LVGL `flush_cb` sends the frame through the ST7789 indexed scaler and DMA path.

---

### Doom gameplay through LVGL

<p align="center">
  <img src="https://raw.githubusercontent.com/schermaiolo/cyd_doom_idf_lvgl/main/media/gameplay.gif" alt="Doom running on ESP32 CYD through LVGL" width="600">
</p>

---

## Current status

- Native ESP-IDF build
- LVGL 9.5 launcher and persistent display ownership during gameplay
- Working Doom-through-LVGL indexed-I8 presentation path
- ST7789 320x240 landscape output over 40 MHz SPI
- Two 5120-byte DMA buffers for LCD transfers
- One 38.4 KiB GBADoom framebuffer; no second full-screen RGB565 framebuffer
- Flash-mapped IWAD partition
- microSD WAD browser, validation, installation, and CRC32 verification
- Funduino Joystick Shield V1.A input enabled by default
- XPT2046 touch backend retained but disabled by default in `board_config.h`
- No PSRAM dependency

---

## Quick Start

The dependency lock in this tree records:

- ESP-IDF `6.2.0`
- LVGL `9.5.0`

For a normal Git checkout, initialize the GBADoom submodule first:

```bash
git submodule update --init --recursive
```

Then configure and build:

```bash
idf.py reconfigure
idf.py build
```

Flash and monitor (check the port through dmesg):

```bash
idf.py -p /dev/ttyUSB0 flash monitor
```

A valid IWAD must exist in the raw `wad` partition before Doom starts. You can either install one from the launcher's microSD browser or generate the development WAD already supported by this source tree:

```bash
python tools/build_flash_wad.py
python -m esptool --chip esp32 -p /dev/ttyUSB0 -b 921600 \
    write-flash 0x118000 doom1_cyd.wad
```

`doom1_cyd.wad` is a generated local artifact and is ignored by Git.

---

## Hardware

Target board: **ESP32-2432S028R CYD-style board** with a 320x240 ST7789-compatible LCD and 4 MiB flash.

<p align="center">
  <img src="https://raw.githubusercontent.com/schermaiolo/cyd_doom_idf_lvgl/main/media/cyd.jpg" alt="ESP32 Cheap Yellow Display board">
</p>

The current build also expects a **Funduino Joystick Shield V1.A** for the default gameplay controls. The onboard XPT2046 touch controller remains supported in code but is disabled by default.

<p align="center">
  <img src="https://raw.githubusercontent.com/schermaiolo/cyd_doom_idf_lvgl/main/media/funduino.jpg" alt="Funduino Joystick Shield V1.A">
</p>

I only had one CYD expansion cable available, and it did not expose GPIO35, which is needed for the joystick X axis. I therefore soldered a separate lead from P3 to use the analog stick. Stick movement controls Doom movement; pressing the stick is used for fire and menu selection.

See [`docs/hardware.md`](docs/hardware.md) for the complete pin map.

---

## Known limitations

- Save writes are ignored and save reads return zero-filled data; persistent save storage is not implemented yet
- Audio is not implemented
- Touch input is disabled by default; the resistive panel is single-touch, so simultaneous actions such as moving and firing are not available from touch alone
- `tools/build_flash_wad.py` produces a reduced development IWAD; it is not a general-purpose WAD converter.
- The code is tuned for this CYD pinout and display orientation rather than being a generic ESP32 display port.

---

## Rendering path

```text
GBADoom renderer
    |
    |  120 x 160 uint16_t framebuffer
    |  (index duplicated in both bytes)
    v
240 x 160 indexed-I8 byte view
    |
    | lvgl_port_present_indexed8_scaled()
    |   - publish framebuffer + palette
    |   - invalidate Doom LVGL surface
    |   - lv_refr_now()
    v
LVGL display flush callback
    |
    | first flush of the frame
    v
st7789_blit_indexed8_scaled()
    |
    | nearest-neighbor scale + palette lookup
    | two 5120-byte ping-pong DMA buffers
    v
320 x 240 panel
```

LVGL owns the display object and refresh lifecycle. Gameplay reaches the LCD from the registered LVGL flush callback rather than from a separate direct-render path. See [`docs/lvgl-rendering.md`](docs/lvgl-rendering.md).

---

## Repository layout

```text
components/
  board/             CYD pin mapping and feature switches
  controller_input/  Funduino joystick ADC/GPIO input
  doom_port/         GBADoom <-> ESP-IDF platform adaptation
  launcher/          LVGL launcher and WAD-selection UI
  lvgl_port/         shared LVGL display runtime and flush callback
  sdcard/            SDSPI + FATFS mount service
  st7789/             LCD transport, scaling and DMA presentation
  touch_input/       calibrated 320x240 touch coordinates
  wad_manager/       SD-card WAD discovery/install/verification
  xpt2046/           low-level resistive touch driver
main/                 application bootstrap and Doom task
docs/                 design and bring-up documentation
media/                photos, GIFs and optional demo videos
third_party/gbadoom/  upstream GBADoom source
tools/                local WAD preparation utility
```

---


## Documentation

- [`docs/getting-started.md`](docs/getting-started.md) — build, flash, WAD setup and first boot
- [`docs/hardware.md`](docs/hardware.md) — CYD pinout, buses and external controller wiring
- [`docs/architecture.md`](docs/architecture.md) — component boundaries and application lifecycle
- [`docs/lvgl-rendering.md`](docs/lvgl-rendering.md) — the final LVGL I8 renderer and flush path
- [`docs/memory-model.md`](docs/memory-model.md) — no-PSRAM memory strategy, task stack and DMA ownership
- [`docs/wad-management.md`](docs/wad-management.md) — flash mapping and microSD WAD installation
- [`docs/input.md`](docs/input.md) — Funduino controls and optional touch backend
- [`docs/troubleshooting.md`](docs/troubleshooting.md) — focused bring-up checks
- [`docs/third-party.md`](docs/third-party.md) — GBADoom snapshot and licensing boundaries
- [`media/README.md`](media/README.md) — media filenames, captions and intended placements

---

## Upstream and licensing

The engine source is based on the `doomhack/GBADoom` checkout recorded by this project. GBADoom contains PrBoom-derived files licensed under **GNU GPL version 2 or, at your option, any later version**.

Project code in this repository is released under **GPL-2.0-or-later**; see [`LICENSE`](LICENSE). Third-party code and Doom game data retain their own copyright and licensing terms and are not relicensed by this repository. See [`docs/third-party.md`](docs/third-party.md).

---

## Author

Daniel Fridman (Schermaiolo)
Embedded Software Engineer

---

## Credits

Big thanks to doomhack for the GBADoom port.

---

## License

This project is licensed under GPL-2.0-or-later. See [`LICENSE`](LICENSE).
