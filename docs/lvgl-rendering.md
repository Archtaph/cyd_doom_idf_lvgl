<!--
File   : lvgl-rendering.md
Author : Daniel Fridman (Schermaiolo)
-->

# LVGL Doom Rendering Path

This document describes the Doom-through-LVGL rendering path used by the project.

## The key property

Doom reaches the panel through the **registered LVGL display flush callback**.

The project does not deinitialize LVGL when gameplay starts and it does not call a separate direct-Doom presentation path from `I_FinishUpdate_e32()`. Instead:

1. GBADoom finishes a frame.
2. `I_FinishUpdate_e32()` passes the indexed framebuffer and converted palette to `lvgl_port_present_indexed8_scaled()`.
3. `lvgl_port_present_indexed8_scaled()` publishes those pointers, invalidates the full-screen Doom LVGL object and calls `lv_refr_now()`.
4. LVGL enters the display's registered `flush_cb`.
5. The first flush callback for that full-screen refresh calls `st7789_blit_indexed8_scaled()`.
6. Any additional LVGL partial callbacks for the same invalidation only call `lv_display_flush_ready()` because the complete Doom frame has already been committed.

LVGL therefore keeps ownership of the refresh/flush lifecycle while the low-level driver scales the indexed frame directly into small DMA buffers.

<p align="center">
  <img src="https://raw.githubusercontent.com/schermaiolo/cyd_doom_idf_lvgl/main/media/gameplay.gif" alt="Doom gameplay">
</p>

---

## GBADoom framebuffer representation

The non-GBA renderer supplies a 120x160 framebuffer of 16-bit elements. Each element contains the same 8-bit palette index in both bytes:

```text
uint16_t pixel = index | (index << 8)
```

Therefore the same allocation can be viewed as a 240x160 byte stream:

```text
120 x 160 x 2 bytes = 38,400 bytes
240 x 160 x 1 byte  = 38,400 bytes
```

The port uses the byte view directly.

---

## Frame path

```text
GBADoom: 120 x 160 uint16_t allocation
                  |
                  | reinterpret bytes
                  v
           240 x 160 I8
                  |
                  | publish src + stride + palette
                  v
lvgl_port_present_indexed8_scaled()
                  |
                  | lv_obj_invalidate()
                  | lv_refr_now()
                  v
           LVGL flush_cb()
                  |
                  | first flush area starts at (0, 0)
                  v
st7789_blit_indexed8_scaled()
                  |
                  | nearest-neighbor source sampling
                  | horizontal source mirror
                  | palette lookup
                  v
      two 5120-byte RGB565 DMA buffers
                  |
                  v
              ST7789
```

---

## Palette conversion

GBADoom supplies RGB888 palette data. When a palette is supplied for a frame, `doom_port.c` rebuilds a 256-entry RGB565 lookup table. The stored 16-bit values are byte-ordered so their in-memory bytes already match the ST7789 SPI wire order.

Gameplay therefore does not run a full-screen RGB888/RGB565 conversion pass before every refresh. Palette lookup happens while each small DMA chunk is filled.

---

## Scaling

The indexed driver performs nearest-neighbor scaling from the 240x160 byte view to the 320x240 logical display. The call also requests a horizontal source mirror because the GBADoom byte-stream representation is reversed relative to the logical landscape image on this target.

The transform is an explicit driver argument rather than a Doom-specific global inside the LCD driver.

---

## LVGL launcher path

The launcher uses the same `flush_cb`, but no Doom frame is published yet. In that case LVGL renders RGB565_SWAPPED into a 320x8 partial buffer:

```text
LVGL widgets
    |
    v
320 x 8 RGB565_SWAPPED draw buffer
    |
    | mirror each row for CYD landscape mapping
    v
st7789_blit_rgb565_wire()
    |
    v
ST7789 DMA
```

`st7789_blit_rgb565_wire()` copies the LVGL-owned partial buffer into driver-owned DMA memory before queueing SPI work, so LVGL's draw buffer can be released safely when the call returns.

---

## Buffer ownership

There are three distinct buffer classes:

- GBADoom framebuffer: one 38.4 KiB indexed allocation owned by the Doom platform layer.
- LVGL launcher draw buffer: one 5120-byte DMA-capable partial buffer owned by `lvgl_port`.
- ST7789 transfer storage: two 5120-byte DMA-capable ping-pong buffers owned by `st7789`.

No 320x240 RGB565 framebuffer is allocated for gameplay.

---

## Author

Daniel Fridman (Schermaiolo)
Embedded Software Engineer

## License

Project-specific code is licensed under GPL-2.0-or-later. See the root [`LICENSE`](../LICENSE). Third-party code and game data retain their own terms.
