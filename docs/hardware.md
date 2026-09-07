<!--
File   : hardware.md
Author : Daniel Fridman (Schermaiolo)
-->

# Hardware

## Target board

The project is configured for an **ESP32-2432S028R / Cheap Yellow Display (CYD)** style board with:

- classic ESP32
- 4 MiB flash
- no PSRAM requirement
- 320x240 logical landscape display
- ST7789-compatible LCD controller
- onboard XPT2046 resistive touch controller
- onboard microSD slot

The tested unit is the dual-USB CYD-style variant.

## LCD pin map

| Signal | GPIO |
|---|---:|
| MOSI | 13 |
| SCLK | 14 |
| CS | 15 |
| DC | 2 |
| backlight | 21 |

The native panel geometry is declared as 240x320. The application uses a 320x240 logical landscape orientation.

The LCD transport uses SPI2 at 40 MHz and two 5120-byte DMA-capable transfer buffers.

The backlight is active high on the tested board. No dedicated LCD reset GPIO is exposed to the application, so the ST7789 driver uses the controller software-reset command during initialization.

## XPT2046 touch pin map

| Signal | GPIO |
|---|---:|
| MOSI | 32 |
| MISO | 39 |
| SCLK | 25 |
| CS | 33 |
| IRQ | 36 |

Touch uses a software-SPI implementation so the hardware SPI host on the standard VSPI pins remains available to the SD card.

The current `board_config.h` setting is:

```c
#define BOARD_INPUT_ENABLE_TOUCH 0
```

The calibrated touch backend remains in the tree and maps raw XPT2046 samples to 320x240 landscape coordinates.

## microSD pin map

| Signal | GPIO |
|---|---:|
| MOSI | 23 |
| MISO | 19 |
| SCLK | 18 |
| CS | 5 |

The card is mounted through ESP-IDF SDSPI/FATFS at:

```text
/sdcard
```

The launcher looks for WAD files below `/sdcard/cyd-doom/wads`.

---

## Funduino Joystick Shield V1.A

The default build enables the physical controller:

```c
#define BOARD_INPUT_ENABLE_CONTROLLER 1
```

Wiring used by the source:

| Funduino signal | ESP32 | Function |
|---|---:|---|
| X / A0 | GPIO35 | ADC1_CH7 |
| Y / A1 | GPIO27 | ADC2_CH7 |
| K | GPIO22 | active-low pushbutton |
| VCC | 3.3 V | supply |
| GND | GND | ground |

### Tested prototype wiring

The tested prototype used this wiring:

- one CYD expansion cable supplied 3.3 V and GND to the shield;
- the same cable exposed GPIO27 for the Y axis and GPIO22 for the stick pushbutton;
- the joystick X axis required GPIO35 / ADC1_CH7;
- the available connector did not expose GPIO35, so GPIO35 was taken from P3 with a separate soldered lead.

The P3 lead is only a wiring workaround for the cable used on the prototype. A harness that already exposes GPIO35 can connect the joystick X axis directly.

<p align="center">
  <img src="https://raw.githubusercontent.com/schermaiolo/cyd_doom_idf_lvgl/main/media/wiring.jpg" alt="Funduino joystick wiring to the CYD">
</p>


The two photos below show that workaround on the tested board, before and after the separate lead was soldered to P3.

| P3 before soldering | GPIO35 lead soldered to P3 |
|---|---|
| ![P3 area before adding the GPIO35 lead](../media/gpio35-p3-before.jpg) | ![GPIO35 lead soldered to P3 for the joystick X axis](../media/gpio35-p3-solder.jpg) |

## Controller startup requirement

The joystick driver measures X/Y center during initialization and uses that center for its digital dead zone. Keep the stick released and approximately centered during launcher startup.

---

## Author

Daniel Fridman (Schermaiolo)
Embedded Software Engineer

## License

Project-specific code is licensed under GPL-2.0-or-later. See the root [`LICENSE`](../LICENSE). Third-party code and game data retain their own terms.
