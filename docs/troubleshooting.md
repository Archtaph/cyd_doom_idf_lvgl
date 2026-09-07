<!--
File   : troubleshooting.md
Author : Daniel Fridman (Schermaiolo)
-->

# Troubleshooting

This guide covers the common failure points in the current hardware and rendering path.

## Launcher appears, Doom does not start

Check the serial log for WAD mapping errors. A valid IWAD must exist in the raw `wad` partition before GBADoom starts.

If using a microSD card, confirm the path is exactly:

```text
/cyd-doom/wads/
```

and install the WAD from the launcher before selecting gameplay.

## microSD is not detected

Verify the onboard SD wiring expected by `board_config.h`:

```text
MOSI 23
MISO 19
SCLK 18
CS    5
```

The firmware can continue without a mounted card when an IWAD is already present in flash.

## Funduino directions drift or trigger at rest

Keep the stick centered during startup. The controller measures its X/Y center when initialized and Doom applies its dead zone around those measured values.

Also verify:

```text
X -> GPIO35
Y -> GPIO27
K -> GPIO22
```

## Launcher renders but Doom frame is black

The intended gameplay path is:

```text
I_FinishUpdate_e32()
  -> lvgl_port_present_indexed8_scaled()
  -> lv_obj_invalidate()
  -> lv_refr_now()
  -> LVGL flush_cb()
  -> st7789_blit_indexed8_scaled()
```

For a black gameplay frame, check whether:

- `lvgl_port_prepare_doom_surface()` completed before GBADoom frame presentation;
- the indexed source pointer and palette are valid for the synchronous `lv_refr_now()` call;
- the first full-screen flush area begins at `(0, 0)`;
- `st7789_blit_indexed8_scaled()` returns `ESP_OK`.

## Colors are wrong

The project handles two separate ordering details:

- LVGL launcher buffers use `LV_COLOR_FORMAT_RGB565_SWAPPED`.
- Doom palette entries are converted once into RGB565 values whose in-memory bytes are already in ST7789 wire order.

Avoid adding another unconditional byte swap without first identifying which path is affected.

## Image is horizontally reversed

The Doom indexed path requests `mirror_x=true` when calling `st7789_blit_indexed8_scaled()`. The launcher path mirrors each RGB565 row before it is passed to the LCD driver. Both transforms are part of the tested CYD landscape mapping.

## Build cannot find GBADoom headers or sources

For a Git checkout, initialize the submodule:

```bash
git submodule update --init --recursive
```

`components/doom_port/CMakeLists.txt` expects the engine at `third_party/gbadoom`.

---

## Author

Daniel Fridman (Schermaiolo)
Embedded Software Engineer

## License

Project-specific code is licensed under GPL-2.0-or-later. See the root [`LICENSE`](../LICENSE). Third-party code and game data retain their own terms.
