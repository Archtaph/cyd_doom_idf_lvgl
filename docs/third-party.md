<!--
File   : third-party.md
Author : Daniel Fridman (Schermaiolo)
-->

# Third-Party Code and Data

## GBADoom

GBADoom is included as the submodule:

```text
https://github.com/doomhack/GBADoom.git
```

The project pins the submodule to:

```text
89097b3ff31ac1e1b2cdce9854e49726cfa462bf
```

The ESP-IDF integration is kept outside the upstream source tree. `components/doom_port/CMakeLists.txt` builds the upstream C files, excludes platform files replaced by the ESP-IDF port, selects GNU C11 for the legacy source, and redirects the upstream renderer's `clock()` use to the ESP timer-backed compatibility function.

## License boundary

GBADoom contains PrBoom-derived source files whose notices grant redistribution/modification under GNU GPL version 2 or, at the recipient's option, any later version.

The project-specific source in this repository is distributed under GPL-2.0-or-later so it is compatible with those upstream terms. The root [`LICENSE`](../LICENSE) contains GPL version 2.

Third-party files keep their existing notices. The root license does not replace those notices.

## Doom game data

Doom WAD/game data is separate from the program source and is not relicensed by this repository's GPL declaration.

`tools/build_flash_wad.py` operates on the shareware IWAD byte array present in the pinned GBADoom source and creates a local `doom1_cyd.wad` development artifact. That generated file is ignored by Git and should not be treated as project source code.

---

## Author

Daniel Fridman (Schermaiolo)
Embedded Software Engineer

## License

Project-specific code is licensed under GPL-2.0-or-later. See the root [`LICENSE`](../LICENSE). Third-party code and game data retain their own terms.
