<!--
File   : README.md
Author : Daniel Fridman (Schermaiolo)
-->

# ESP32 DOOM (240x240 IPS LCD + OPEN-SMART アナログ3ボタン構成 Fork)

本リポジトリは [`schermaiolo/cyd_doom_idf_lvgl`](https://github.com/schermaiolo/cyd_doom_idf_lvgl)（GBADoomベース）をフォークし、**初代ESP32（ESP-WROOM-32・PSRAMなし・Flash 4MB・右側ピンのみ使用）＋ 240x240 ST7789液晶（GMT130-V1.0・CSピンなし）＋ OPEN-SMART Analog Button（3ピン抵抗ラダー3ボタン基板）**向けに移植した版です。

- **直接起動**: SDカード・タッチパネル・ジョイスティック・LVGLランチャーへの依存を外し、電源投入で直接DOOMが起動します（WAD未書き込み時はシリアルと液晶の両方にエラーと対処手順を表示して停止します）。
- **240x240表示**: GBADoomの240x160フレームを240x240全面拡大表示（既定）または240x160レターボックス表示に切替可能。SPIクロックは40MHz既定、80MHz切替対応（VSPI IOMUXピン使用）。
- **アナログ3ボタン操作**: OPEN-SMART Analog Button（抵抗ラダー1本入力）を ESP-IDF `esp_adc` oneshot（`GPIO4 / ADC2_CH0`）でサンプル平均＋状態確定デバウンスして読み取り、短押し/長押し・同時押し（コード）・メニュー操作に対応します。実機校正用のADC生値／未分類レベルシリアル出力を備えます。
- **右側ピン完結**: ブレッドボードの制約に合わせ、液晶・ボタンともにESP32の**右側ヘッダピンのみ**で完結しています（左側ピンは不使用）。
- **ビルド環境**: Windows（VS Code + PlatformIO / `espidf` フレームワーク、`espressif32 @ 6.12.0` / ESP-IDF 5.5 固定）およびネイティブ `idf.py` の両対応。
- **ライセンス・上流帰属**: 上流（`schermaiolo/cyd_doom_idf_lvgl` および `doomhack/GBADoom`）の帰属と **GPL-2.0-or-later** ライセンスをそのまま維持しています（`third_party/gbadoom` サブモジュール本体は未変更）。

---

## 配線表（初代ESP32 右側ピンのみで完結・左側ピン不使用）

### 1. 液晶: GMT130-V1.0（1.3インチ IPS 240x240 / ST7789系 / CSピンなし）

| 液晶ピン | ESP32ピン（右側） | 備考 |
| :--- | :--- | :--- |
| `VCC` | `3V3` | 3.3V電源 |
| `GND` | `GND` | グランド |
| `SCK` (`SCL`) | `GPIO18` | VSPI (`SPI3_HOST`) ネイティブSCLK（80MHz対応） |
| `MOSI` (`SDA`) | `GPIO23` | VSPI (`SPI3_HOST`) ネイティブMOSI（80MHz対応） |
| `DC` | `GPIO21` | Data/Command |
| `RES` (`RST`) | `GPIO2` | ハードウェアリセット（CSなしモジュールのため必須・下記ストラッピング注記参照） |
| `BLK` | `3V3` | 3.3V直結（常時点灯） |
| `CS` | *(なし)* | GMT130-V1.0にはCSピン無し（ソフト設定 `GPIO_NUM_NC` / SPI Mode 3） |

> **GPIO2（液晶 `RES`）に関する注意**:
> `GPIO2` はESP32の起動時ストラッピングピン（シリアル書き込み／ダウンロードモード突入時にLOWが必要）ですが、液晶側の `RES` 入力は高インピーダンスであり、リセット・書き込み時の状態に干渉せず、**コード起動後にESP32側から出力駆動してハードウェアリセットを行う前提**です。
> 万一お使いの液晶モジュール個体で `RES` ラインに強めのプルアップ抵抗が入っており書き込みモードに入れない場合のみ、書き込み中だけ `GPIO2` の配線を外してください。

### 2. ボタン基板: OPEN-SMART Analog Button（3ピン `GND`/`VCC`/`SIG` 抵抗ラダー方式）

| ボタン基板ピン | ESP32ピン（右側） | 備考 |
| :--- | :--- | :--- |
| `GND` | `GND` | グランド |
| `VCC` | `3V3` | 3.3V電源（5Vには接続しないこと） |
| `SIG` | `GPIO4` (`ADC2_CH0`) | 抵抗ラダーのアナログ出力（12-bit ADC / 12dB減衰） |

> **ADC2（`GPIO4 / ADC2_CH0`）に関する注意**:
> ESP32 の `ADC2` は Wi-Fi 使用時に競合する制約がありますが、**本ファームウェアでは Wi-Fi を一切使用しないため `ADC2_CH0`（`GPIO4`）で問題なく読み取れます**。

---

## 3ボタン操作一覧（OPEN-SMART アナログ抵抗ラダー入力）

基板上の物理配置: **左 = 赤 / 中央 = 黄 / 右 = 緑**

| 操作 | ゲーム中 | メニュー内 |
| :--- | :--- | :--- |
| **赤（左）** | 左旋回 | 上移動（長押しでリピート） |
| **緑（右）** | 右旋回 | 下移動（長押しでリピート） |
| **黄（中央・短押し）** | 前進トグル（ON/OFF） | 決定（Enter） |
| **黄（中央・長押し）** | 射撃（押している間連射） | 決定（Enter） |
| **黄 + 赤（中央 + 左 同時押し）** | ドア開け / スイッチ（Use） | — |
| **黄 + 緑（中央 + 右 同時押し）** | 武器切替（次武器へサイクル）※ | — |
| **緑 + 赤（右 + 左 同時押し・短押し）** | — | 1つ前のメニューへ戻る |
| **緑 + 赤（右 + 左 同時押し・長押し 400ms以上）** | メニューを開く | メニューを閉じる |

> - タイトル画面では、いずれかのボタン単押し（または緑+赤 400ms長押し）でメインメニューが開きます。
> - ※ **武器切替（黄+緑、`KEYD_A + KEYD_R`）はドア開け/Use（黄+赤、`KEYD_A`）と `KEYD_A` 信号が重なるため、ドアやスイッチの前で武器切替を行うとドアが開くことがあります（仕様上許容）。**
> - 緑単独（約 `2300`）と緑+赤（`2400〜2500`）の ADC 値が近接しているため、緑長押し旋回中の判定ドリフトによる誤開閉を防ぐ目的で、**メニュー開閉は緑+赤の 400ms 以上長押し**に限定しています。また単押し保持中はヒステリシスと短時間ドリフト耐性により、明確な解放（未押下帯域）や別ボタン確定まで保持を継続します。
> - 同時押しは抵抗ラダーのアナログ電圧が単独押しとは別レベルになる前提で判定します。

### ADCしきい値の校正状況・再校正手順（全7範囲 実測確定済み）

[`components/board/include/board_config.h`](components/board/include/board_config.h) の `BOARD_BUTTON_ADC_*_MIN` / `BOARD_BUTTON_ADC_*_MAX` は、`GPIO4`（12-bit ADC）の実機測定値をもとに、隣接中点区切りで**未押下・単押し3種・2ボタン同時押し3種の全7範囲を確定済み**です。`2701` 以上（3つ全部同時押し `2700〜2800` を含む）は未分類（`UNCLASSIFIED`）として扱われます。

| 状態 | 実測値（12-bit） | 設定しきい値（`MIN`〜`MAX`） | 状態区分 |
| :--- | :--- | :--- | :--- |
| **未押下** (`NONE`) | `0` | `0` 〜 `300` | 実測確定 |
| **赤** (`RED`) | `600〜700` | `301` 〜 `1075` | 実測確定 |
| **黄** (`YELLOW`) | `1500` | `1076` 〜 `1675` | 実測確定 |
| **黄 + 赤** (`YELLOW_RED`) | `1800〜1900` | `1676` 〜 `2075` | 実測確定 |
| **緑** (`GREEN`) | `2300` | `2076` 〜 `2375` | 実測確定 |
| **緑 + 赤** (`GREEN_RED`) | `2400〜2500` | `2376` 〜 `2550` | 実測確定 |
| **黄 + 緑** (`YELLOW_GREEN`) | `2600〜2700` | `2551` 〜 `2700` | 実測確定 |
| **3つ全部**（および `2701` 以上） | `2700〜2800` | `2701` 以上 | 未分類（対象外） |

> **注意（緑単独と緑+赤の近接について）**:
> 緑単独（実測 `2300`）と緑+赤の同時押し（実測 `2400〜2500`）は ADC 値が近接しているため、ノイズ・押し方・個体差によっては `GREEN` と `GREEN_RED` の間で誤判定が生じる可能性があります。

別個体・別配線で値がずれて再校正する場合は以下の手順で調整してください。

1. ファームウェアを書き込み、シリアルモニタ（`115200 bps`）を開きます。
2. 既定で校正ログ（`BOARD_BUTTON_ADC_CAL_LOG_ENABLE = 1`）が有効になっており、平均化後のADC生値が定期的（1秒ごと）および値変化時に即時出力されます。未分類のレベルになった場合は常に警告が出力されます。
   - 通常ログ例: `ADC cal: raw=0 classified=NONE stable=NONE`
   - 未分類ログ例: `ADC unclassified level: raw=2750 (stable=NONE)`
3. 各ボタン／同時押しの `raw` 値をメモし、重複しないように [`components/board/include/board_config.h`](components/board/include/board_config.h) の `BOARD_BUTTON_ADC_*_MIN` / `MAX` を更新して再ビルドします（不要・判別困難な同時押しは `MIN/MAX` を `-1` にして無効化可能）。
4. シリアルの定期ログを止めたい場合は `BOARD_BUTTON_ADC_CAL_LOG_ENABLE` を `0` にしてください（未分類レベルの警告出力は `0` でも継続します）。

---

## 表示モード・SPIクロックの切替Define

[`components/board/include/board_config.h`](components/board/include/board_config.h) のマクロ、または [`platformio.ini`](platformio.ini) の `build_flags` で切り替えられます。

| Define | 既定値 | 説明 |
| :--- | :--- | :--- |
| `BOARD_LCD_LETTERBOX` | `0` | `0`: 240x240全面拡大表示（既定） / `1`: 240x160レターボックス表示（上下黒帯40px） |
| `BOARD_LCD_SPI_80MHZ` | `0` | `0`: 40MHz（既定） / `1`: 80MHz（VSPI IOMUXピン18/23使用、実機動作確認済み） |
| `BOARD_LCD_SPI_MODE` | `3` | CSなしST7789向けSPI Mode 3（表示されない場合のみ確認） |
| `BOARD_LCD_INVERT_COLORS` | `1` | IPS向け色反転 (`INVON 0x21`)。色が反転している場合は `0` |
| `BOARD_LCD_MADCTL` / `BOARD_LCD_Y_OFFSET` | `0x00` / `0` | 180度回転したい場合は `MADCTL=0xC0`, `Y_OFFSET=80` |

---

## ビルド・書き込み手順（Windows PowerShell / VS Code + PlatformIO）

### 1. サブモジュール初期化

```powershell
git submodule update --init --recursive
```

### 2. ファームウェアのビルドと書き込み（PlatformIO / COM6）

1. VS Code で本フォルダを開きます（PlatformIO拡張が `platformio.ini` を自動認識します）。
2. シリアルポートが `COM6` 以外の場合は [`platformio.ini`](platformio.ini) の `upload_port` / `monitor_port` を変更してください。
3. PlatformIO の **Build** → **Upload**（または PowerShell で以下を実行）:

```powershell
pio run -t upload
pio device monitor
```

> **ネイティブ ESP-IDF (`idf.py`) でビルドする場合**:
> ```powershell
> idf.py reconfigure
> idf.py build
> idf.py -p COM6 flash monitor
> ```

### 3. 体験版WADの生成とFlash書き込み（Windows PowerShell）

WADは既存の専用Flashパーティション（[`partitions.csv`](partitions.csv) の `wad`、オフセット **`0x118000`**、サイズ `0x2e8000`）に書き込む方式を維持しています。WADファイル自体はリポジトリに含めません（`.gitignore` 対象）。

#### (a) 体験版WAD (`doom1_cyd.wad`) の生成

`third_party/gbadoom` 内のシェアウェアIWADからESP32用の縮小版WADを生成します（E1M1〜E1M5プレイ可能）。

```powershell
python tools/build_flash_wad.py
```

成功するとリポジトリ直下に `doom1_cyd.wad` が生成されます。

#### (b) `esptool` で `0x118000` に書き込み

> **書き込み時の注意（BOOTボタン手動操作・GPIO2）**:
> - ESP32開発ボードによっては自動リセットが効かず `Connecting........_____.....` のまま進まないことがあります。その場合は、**コマンド実行後に基板上の `BOOT` ボタンを押したまま**にし、`Writing at 0x00118000...` が始まったら離してください（うまくいかない場合は `BOOT` を押したまま `EN/RST` を1回押してから `BOOT` を離します）。
> - `GPIO2`（液晶 `RES`）は起動時ストラッピングピンですが、通常は高インピーダンス入力のため接続したままで書き込み可能です。万一書き込みに入れない場合のみ、一時的に `GPIO2` の配線を外してください。
> - シリアルモニタが開いていると `COM6` が占有されるため、書き込み前に必ず閉じてください。

Python環境に `esptool` が入っている場合:

```powershell
python -m esptool --chip esp32 --port COM6 --baud 460800 write_flash 0x118000 doom1_cyd.wad
```

PlatformIO同梱の `esptool.py` を使う場合（別途 `pip install esptool` 不要）:

```powershell
& "$env:USERPROFILE\.platformio\penv\Scripts\python.exe" `
  "$env:USERPROFILE\.platformio\packages\tool-esptoolpy\esptool.py" `
  --chip esp32 --port COM6 --baud 460800 write_flash 0x118000 doom1_cyd.wad
```

書き込み後、ESP32をリセット（`EN`ボタン）するとDOOMが直接起動します。

---

## Upstream README（元の CYD プロジェクト説明）

以下はフォーク元 [`schermaiolo/cyd_doom_idf_lvgl`](https://github.com/schermaiolo/cyd_doom_idf_lvgl) のオリジナルREADMEです。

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
