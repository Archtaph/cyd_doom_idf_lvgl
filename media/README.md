<!--
File   : README.md
Author : Daniel Fridman (Schermaiolo)
-->

# Media

This directory contains the photos and GIFs used by the README and project documentation.

## Included media

| File | Content | Used in |
|---|---|---|
| `cyd.jpg` | ESP32 Cheap Yellow Display board | root `README.md` |
| `funduino.jpg` | Funduino Joystick Shield V1.A | root `README.md` |
| `gameplay.gif` | Doom gameplay through the LVGL renderer | root `README.md`, `docs/getting-started.md`, `docs/lvgl-rendering.md` |
| `launcher.gif` | launcher and Doom handoff | `docs/getting-started.md` |
| `launcher.jpg` | launcher still | `docs/input.md` |
| `wiring.jpg` | complete CYD-to-Funduino wiring | `docs/hardware.md` |
| `gpio35-p3-before.jpg` | P3 area before the GPIO35 lead was added | `docs/hardware.md` |
| `gpio35-p3-solder.jpg` | GPIO35 lead soldered to P3 | `docs/hardware.md` |
| `wad_menu.jpg` | WAD selection screen | `docs/wad-management.md` |

The prototype used one CYD expansion cable for 3.3 V, GND, GPIO27 and GPIO22. GPIO35 / ADC1_CH7, needed by the joystick X axis, was taken from P3 with a separate soldered lead because the available cable did not expose that signal.

---

## Author

Daniel Fridman (Schermaiolo)
Embedded Software Engineer

## License

Project documentation and project-specific media are distributed under the repository license unless a specific media file states otherwise. Third-party material retains its own terms.
