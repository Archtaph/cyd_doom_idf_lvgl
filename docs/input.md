<!--
File   : input.md
Author : Daniel Fridman (Schermaiolo)
-->

# Input

The project contains two input backends and merges their logical key masks before posting GBADoom events.

The default board configuration is:

```c
#define BOARD_INPUT_ENABLE_CONTROLLER 1
#define BOARD_INPUT_ENABLE_TOUCH      0
```

---

## Funduino Joystick Shield V1.A

The physical controller is the default input device.

Wiring:

| Input | ESP32 |
|---|---:|
| X axis | GPIO35 / ADC1_CH7 |
| Y axis | GPIO27 / ADC2_CH7 |
| K button | GPIO22, active low |

The input driver samples both analog axes several times, measures center during initialization and exposes raw values plus the measured center. Doom applies a 500-count dead zone around that center.

The tested physical wiring, including the separate soldered GPIO35 lead from P3 used because the available connector did not expose that signal, is documented in [`hardware.md`](hardware.md#tested-prototype-wiring).

### Gameplay mapping

K input is pressing down the analog stick.

- X axis: left/right movement
- Y axis: up/down movement
- K while gameplay is active: GBADoom `B` / fire
- K while a menu is active: GBADoom `A` / menu enter/use

The K mapping is chosen on the button's press edge and latched until release. This prevents one held physical press from changing meaning when a menu opens or closes.

### Launcher mapping

On the main launcher screen:

- up/down chooses PLAY or the WAD-browser action
- K activates the selected action

In the WAD browser:

- left/right selects the previous/next WAD
- up/down selects INSTALL or BACK
- K activates the selected action

<p align="center">
  <img src="https://raw.githubusercontent.com/schermaiolo/cyd_doom_idf_lvgl/main/media/launcher.jpg" alt="Basic launcher">
</p>

## Optional touch backend

The XPT2046 driver and calibrated 320x240 mapping remain in the project, but touch is disabled by default.

When enabled, the gameplay mapper provides virtual zones for:

- D-pad movement
- MENU
- MAP
- USE
- FIRE

Because the panel is resistive single-touch hardware, it is not a replacement for independent simultaneous physical controls. The controller and touch paths are nevertheless merged correctly: releasing one source does not release a logical key still held by the other source.

---

## Author

Daniel Fridman (Schermaiolo)
Embedded Software Engineer

## License

Project-specific code is licensed under GPL-2.0-or-later. See the root [`LICENSE`](../LICENSE). Third-party code and game data retain their own terms.
