#!/usr/bin/env python3
# File   : build_flash_wad.py
# Author : Daniel Fridman (Schermaiolo)
#
# Host-side helper used to build the reduced development IWAD.

"""Build the reduced development IWAD stored in the CYD flash partition.

GBADoom already contains the Doom shareware IWAD as a generated C array. This
utility reconstructs that byte stream, removes data that is not needed by the
current ESP32 build, validates the result and writes ``doom1_cyd.wad``.

The output is a generated development artifact and is ignored by Git. It is flashed separately at the offset of the ``wad`` partition.
"""

from pathlib import Path
import re
import struct
import sys

ROOT = Path(__file__).resolve().parents[1]
SOURCE_C = ROOT / "third_party" / "gbadoom" / "source" / "iwad" / "doom1.c"
OUTPUT = ROOT / "doom1_cyd.wad"

WAD_PARTITION_LIMIT = 0x2E8000

# E1M1-E1M5 remain playable. GBADoom uses E1M1..E1M9 markers when
# identifying the shareware IWAD, so later map markers are retained.
DROP_MAPS = {"E1M6", "E1M7", "E1M8", "E1M9"}

MAP_CHILDREN = {
    b"THINGS",
    b"LINEDEFS",
    b"SIDEDEFS",
    b"VERTEXES",
    b"SEGS",
    b"SSECTORS",
    b"NODES",
    b"SECTORS",
    b"REJECT",
    b"BLOCKMAP",
}

# Large full-screen patches are replaced by valid black placeholders.
STUB_BLACK = {"HELP1", "HELP2", "CREDIT", "WIMAP0"}


def is_map_marker(name: bytes) -> bool:
    """Return True for classic ExMy or MAPxx map-marker lump names."""
    text = name.decode("ascii", "replace")

    return (
        len(text) == 4
        and text[0] == "E"
        and text[2] == "M"
        and text[1].isdigit()
        and text[3].isdigit()
    ) or (
        len(text) == 5
        and text.startswith("MAP")
        and text[3:].isdigit()
    )


def black_patch() -> bytes:
    """Return a valid 320x200 solid-black Doom patch lump."""
    column_offset = 8 + (320 * 4)

    blob = struct.pack("<hhhh", 320, 200, 0, 0)
    blob += struct.pack("<I", column_offset) * 320

    # One encoded black column is shared by all column-offset entries.
    blob += (
        b"\x00"
        + bytes([200])
        + b"\x00"
        + (b"\x00" * 200)
        + b"\x00"
        + b"\xff"
    )

    return blob


def extract_generated_wad() -> bytes:
    """Reconstruct the IWAD bytes from GBADoom's generated ``doom1.c``."""
    if not SOURCE_C.exists():
        raise SystemExit(f"missing {SOURCE_C}")

    text = SOURCE_C.read_text(encoding="utf-8", errors="strict")

    raw = bytes(
        int(value, 16)
        for value in re.findall(r"0x([0-9A-Fa-f]{2})", text)
    )

    if len(raw) < 12:
        raise SystemExit("generated doom_iwad array is too small")

    if raw[:4] != b"IWAD":
        raise SystemExit("generated doom_iwad does not start with IWAD")

    return raw


def parse_wad(data: bytes):
    """Parse and bounds-check the WAD directory, returning ``(id, lumps)``."""
    ident, num_lumps, directory_offset = struct.unpack_from("<4sII", data, 0)

    if ident != b"IWAD":
        raise SystemExit(f"expected IWAD, got {ident!r}")

    directory_end = directory_offset + (num_lumps * 16)
    if directory_end > len(data):
        raise SystemExit("invalid WAD directory")

    lumps = []

    for index in range(num_lumps):
        file_pos, size, raw_name = struct.unpack_from(
            "<II8s",
            data,
            directory_offset + (index * 16),
        )

        end = file_pos + size
        if end > len(data):
            raise SystemExit(f"lump {index} lies outside input WAD")

        name = raw_name.rstrip(b"\0")
        lumps.append([name, data[file_pos:end]])

    return ident, lumps


def trim_lumps(lumps):
    """Remove or replace data that is not required by the current ESP32 build."""
    output = []
    dropping_map = False

    for name, data in lumps:
        text_name = name.decode("ascii", "replace")

        if is_map_marker(name):
            dropping_map = text_name in DROP_MAPS

            # Keep every map marker, but strip the dropped map's payload lumps.
            output.append([name, b""])
            continue

        if dropping_map and name in MAP_CHILDREN:
            continue

        dropping_map = False

        # There is no audio backend yet, so sound resources only consume flash.
        if (
            text_name.startswith("DS")
            or text_name.startswith("DP")
            or text_name in {"GENMIDI", "DMXGUS"}
        ):
            continue

        # Preserve music lump names while dropping their payloads.
        if text_name.startswith("D_"):
            output.append([name, b""])
            continue

        # Keep DEMO1/2/3 in the WAD even though the ESP32 port holds the title
        # screen instead of automatically entering attract-mode demo playback.

        if text_name in STUB_BLACK:
            output.append([name, black_patch()])
            continue

        output.append([name, data])

    return output


def build_wad(ident: bytes, lumps) -> bytes:
    """Serialize lump payloads and rebuild a valid WAD directory/header."""
    blob = bytearray(b"\0" * 12)
    directory_entries = []
    position = 12

    for name, data in lumps:
        directory_entries.append((position, len(data), name))
        blob += data

        padding = (-len(data)) % 4
        blob += b"\0" * padding
        position += len(data) + padding

    directory_offset = len(blob)

    for file_pos, size, name in directory_entries:
        blob += struct.pack(
            "<II8s",
            file_pos,
            size,
            name.ljust(8, b"\0"),
        )

    struct.pack_into(
        "<4sII",
        blob,
        0,
        ident,
        len(lumps),
        directory_offset,
    )

    return bytes(blob)


def verify_output(data: bytes) -> None:
    """Check the minimum lump set expected by the pinned GBADoom engine."""
    _, verify_lumps = parse_wad(data)
    names = {name.decode("ascii", "replace") for name, _ in verify_lumps}

    required = {
        "E1M1",
        "E1M2",
        "E1M3",
        "E1M4",
        "E1M5",
        "E1M6",
        "E1M7",
        "E1M8",
        "E1M9",
        "DEMO1",
        "DEMO2",
        "DEMO3",
        "TITLEPIC",
        "PLAYPAL",
    }

    missing = sorted(required - names)
    if missing:
        raise SystemExit(
            "required lumps missing: " + ", ".join(missing)
        )


def main() -> int:
    """Build, size-check, validate and write the flash-ready IWAD."""
    print(f"extracting GBADoom IWAD from:\n  {SOURCE_C}")

    source = extract_generated_wad()
    ident, lumps = parse_wad(source)
    print(f"input: {len(source):,} bytes, {len(lumps)} lumps")

    trimmed = trim_lumps(lumps)
    output = build_wad(ident, trimmed)
    print(f"output: {len(output):,} bytes, {len(trimmed)} lumps")
    print(f"WAD partition: {WAD_PARTITION_LIMIT:,} bytes")

    free = WAD_PARTITION_LIMIT - len(output)
    if free < 0:
        print(f"ERROR: WAD exceeds partition by {-free:,} bytes")
        return 1

    verify_output(output)
    OUTPUT.write_bytes(output)

    print(f"free in WAD partition: {free:,} bytes")
    print(f"written:\n  {OUTPUT}")
    print("WAD sanity check passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
