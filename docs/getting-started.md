<!--
File   : getting-started.md
Author : Daniel Fridman (Schermaiolo)
-->

# Getting Started

This guide covers the exact build and boot flow used by this project: ESP-IDF firmware in the `factory` partition and a Doom IWAD in the separate raw `wad` partition.

---

## 1. Prerequisites

The dependency lock records the following environment:

- ESP-IDF 6.2.0
- target: `esp32`
- LVGL 9.5.0 from the ESP Component Registry
- Python 3
- `esptool` for direct WAD-partition flashing

The board configuration assumes a 4 MiB classic ESP32 CYD without PSRAM.

---

## 2. Get the source

For a Git checkout, initialize the upstream engine submodule:

```bash
git submodule update --init --recursive
```

The expected submodule path is:

```text
third_party/gbadoom
```

Project ESP-IDF code does not patch the upstream GBADoom files directly. Platform replacements and compile-time adaptations live under `components/doom_port`.

---

## 3. Build the firmware

```bash
idf.py set-target esp32
idf.py reconfigure
idf.py build
```

The project uses `partitions.csv` and the LVGL configuration in `sdkconfig.defaults`.

---

## 4. Put an IWAD in flash

Doom reads its IWAD from the raw `wad` partition at offset `0x118000`. There are two supported workflows.

### Option A — install from microSD

Create this directory on the card:

```text
/cyd-doom/wads/
```

Copy a compatible `.wad` file into it. The launcher can browse the directory and install a selected IWAD into flash. The source is validated before the existing flash WAD is erased, then the written data is CRC32-verified.

### Option B — generate the development WAD

The repository contains `tools/build_flash_wad.py`, which reconstructs the shareware IWAD already embedded in the GBADoom source snapshot and trims it to fit this project's WAD partition.

```bash
python tools/build_flash_wad.py
```

The generated file is:

```text
doom1_cyd.wad
```

Flash it separately:

```bash
python -m esptool --chip esp32 -p /dev/ttyUSB0 -b 921600 \
    write-flash 0x118000 doom1_cyd.wad
```

The generated WAD is ignored by Git.

---

## 5. Flash and monitor firmware

```bash
idf.py -p /dev/ttyUSB0 flash monitor
```

At boot, the application reserves GBADoom's large internal-RAM zone before creating the 24 KiB launcher/Doom task stack. The microSD card is optional when a valid IWAD is already installed in flash.

---

## 6. Launcher controls

The default input configuration enables the external Funduino joystick and disables touch.

On the launcher:

- joystick up/down changes the current action
- joystick left/right changes the selected WAD in the WAD browser
- joystick pushbutton activates the selected action

Keep the joystick approximately centered while the launcher starts because its center point is measured during controller initialization.

<p align="center">
  <img src="https://raw.githubusercontent.com/schermaiolo/cyd_doom_idf_lvgl/main/media/launcher.gif" alt="Basic launcher and Doom handoff">
</p>

---

## 7. Entering Doom

When PLAY is selected, the launcher:

1. cold-resets the ST7789 transport while keeping LVGL alive;
2. replaces the launcher UI with an opaque LVGL Doom surface;
3. keeps the LVGL display object and registered flush callback alive;
4. releases the microSD SPI resources;
5. performs the final ST7789 transport reset for gameplay;
6. memory-maps the IWAD from flash and starts the GBADoom main loop.

Gameplay frames then travel through the LVGL invalidation/flush path described in [`lvgl-rendering.md`](lvgl-rendering.md).

<p align="center">
  <img src="https://raw.githubusercontent.com/schermaiolo/cyd_doom_idf_lvgl/main/media/gameplay.gif" alt="Doom gameplay rendered through LVGL">
</p>

---

## Author

Daniel Fridman (Schermaiolo)
Embedded Software Engineer

## License

Project-specific code is licensed under GPL-2.0-or-later. See the root [`LICENSE`](../LICENSE). Third-party code and game data retain their own terms.
