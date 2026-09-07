<!--
File   : wad-management.md
Author : Daniel Fridman (Schermaiolo)
-->

# WAD Storage and Installation

The port does not copy an IWAD into RAM. It stores the file in a dedicated raw flash partition and memory-maps that partition for GBADoom.

## microSD WAD installation

Place compatible `.wad` files under:

```text
/cyd-doom/wads/
```

on the microSD card. The launcher scans that directory, validates the selected IWAD before erasing flash, writes it into the `wad` partition, and verifies the completed installation with CRC32.


## Flash layout

| Offset | Partition | Size | Purpose |
|---:|---|---:|---|
| `0x009000` | `nvs` | 20 KiB | ESP-IDF NVS |
| `0x00E000` | `phy_init` | 4 KiB | PHY init data |
| `0x010000` | `factory` | 1 MiB | application |
| `0x110000` | `sram` | 32 KiB | reserved for future persistent saves |
| `0x118000` | `wad` | 2976 KiB | raw IWAD storage |
| `0x400000` | — | — | end of 4 MiB flash |

---

## Flash partition

`partitions.csv` defines:

```text
wad, data, 0x41, 0x118000, 0x2e8000
```

That is 0x2e8000 bytes (2976 KiB) starting at offset `0x118000`.

## Runtime mapping

`doom_wad.c` finds the `wad` partition, maps it with `esp_partition_mmap()`, then validates:

- the `IWAD` identification
- the directory offset and lump count
- every lump's bounds inside the partition

The mapping stays alive for the lifetime of the engine because GBADoom keeps direct pointers into WAD data.

## microSD directory

The launcher scans:

```text
/sdcard/cyd-doom/wads
```

Only `.wad` candidates are exposed by the WAD manager.

<p align="center">
  <img src="https://raw.githubusercontent.com/schermaiolo/cyd_doom_idf_lvgl/main/media/wad_menu.jpg" alt="wad menu">
</p>

## Installation safety checks

Before replacing the current flash WAD, `wad_manager` validates the source file. The current validation checks include:

- valid IWAD header and directory bounds
- file size not exceeding the WAD partition
- required lumps used by this port, including `PLAYPAL`, `COLORMAP`, `PNAMES`, `TEXTURE1`, `TITLEPIC` and `E1M1`

Only after source validation succeeds does installation erase the flash WAD partition.

The writer uses:

- 64 KiB erase chunks
- 4 KiB copy chunks
- CRC32 of the source and flash copy for final verification

A CRC mismatch is treated as an installation failure.

## Development WAD tool

`tools/build_flash_wad.py` reconstructs the shareware IWAD embedded in the pinned GBADoom source and emits a reduced development artifact named:

```text
doom1_cyd.wad
```

The script removes audio payloads that have no backend in this project, removes the payloads of later shareware maps while retaining markers expected by GBADoom, and substitutes valid black patches for several large full-screen resources. It then rebuilds and validates the WAD directory and checks the result against the 0x2e8000 partition limit.

The result is a project-specific development artifact, not a general WAD conversion format.

## Direct flashing

When using the generated development WAD instead of the launcher installer:

```bash
python -m esptool --chip esp32 -p /dev/ttyUSB0 -b 921600 \
    write-flash 0x118000 doom1_cyd.wad
```

The generated file is ignored by Git.

---

## Author

Daniel Fridman (Schermaiolo)
Embedded Software Engineer

## License

Project-specific code is licensed under GPL-2.0-or-later. See the root [`LICENSE`](../LICENSE). Third-party code and game data retain their own terms.

---