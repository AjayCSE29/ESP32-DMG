#!/usr/bin/env python3
"""Flash a Game Boy ROM into the ESP32-DMG 'game' flash partition.

The sketch maps this partition directly, so no SPIFFS image or data-upload
plugin is required. Requires esptool:  pip install esptool
"""

import argparse
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
PARTITIONS_CSV = REPO_ROOT / "ESP32_DMG" / "partitions.csv"

PARTITION_LABEL = "game"
ROM_DATA_OFFSET = 0x10000
ROM_META_MAGIC = 0x4D524247  # 'GBRM'
SIGNATURE_OFFSET = 0x130
SIGNATURE_LENGTH = 32

DEFAULT_PARTITION_OFFSET = 0x150000
DEFAULT_PARTITION_SIZE = 0x140000

NINTENDO_LOGO = bytes.fromhex(
    "CEED6666CC0D000B03730083000C000D"
    "0008111F8889000EDCCC6EE6DDDDD999"
    "BBBB67636E0EECCCDDDC999FBBB9333E"
)


def find_game_partition():
    offset = DEFAULT_PARTITION_OFFSET
    size = DEFAULT_PARTITION_SIZE

    try:
        lines = PARTITIONS_CSV.read_text().splitlines()
    except OSError:
        return offset, size

    for raw in lines:
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        fields = [field.strip() for field in line.split(",")]
        if len(fields) >= 5 and fields[0] == PARTITION_LABEL:
            offset = int(fields[3], 0)
            size = int(fields[4], 0)
            break

    return offset, size


def validate_rom(rom, max_size):
    if not rom:
        raise SystemExit("ROM file is empty")
    if len(rom) > max_size:
        raise SystemExit(
            f"ROM is too large: {len(rom):,} bytes "
            f"(max {max_size:,} bytes for this layout)"
        )
    if len(rom) < 0x150:
        raise SystemExit("File is too small to be a Game Boy ROM")

    if rom[0x104:0x104 + len(NINTENDO_LOGO)] != NINTENDO_LOGO:
        print("warning: Nintendo logo bytes do not match", file=sys.stderr)

    checksum = 0
    for byte in rom[0x134:0x14D]:
        checksum = (checksum - byte - 1) & 0xFF

    if checksum != rom[0x14D]:
        print("warning: ROM header checksum mismatch", file=sys.stderr)


def build_metadata(rom):
    signature = rom[SIGNATURE_OFFSET:SIGNATURE_OFFSET + SIGNATURE_LENGTH]
    # Matches struct RomMeta in ESP32_DMG.ino (44 bytes).
    return struct.pack("<II32sI", ROM_META_MAGIC, len(rom), signature, 0)


def find_esptool():
    for name in ("esptool", "esptool.py"):
        path = shutil.which(name)
        if path:
            return [path]

    # Reuse the copy bundled with the Arduino ESP32 core, if present.
    tools_dir = Path.home() / ".arduino15/packages/esp32/tools/esptool_py"
    for pattern, uses_python in (("*/esptool", False), ("*/esptool.py", True)):
        for candidate in sorted(tools_dir.glob(pattern), reverse=True):
            if not candidate.is_file():
                continue
            if uses_python:
                return [sys.executable, str(candidate)]
            return [str(candidate)]

    probe = subprocess.run(
        [sys.executable, "-m", "esptool", "version"],
        capture_output=True,
        text=True,
    )
    if probe.returncode == 0:
        return [sys.executable, "-m", "esptool"]

    raise SystemExit("esptool not found. Install it with: pip install esptool")


def esptool_major(base):
    result = subprocess.run(
        base + ["version"], capture_output=True, text=True
    )
    text = (result.stdout or "") + (result.stderr or "")
    match = re.search(r"v(\d+)\.", text)
    return int(match.group(1)) if match else 4


def main():
    parser = argparse.ArgumentParser(
        description="Flash a Game Boy ROM into the ESP32-DMG 'game' partition."
    )
    parser.add_argument("rom", type=Path, help="Path to a .gb ROM")
    parser.add_argument(
        "--port", default="/dev/ttyUSB0",
        help="Serial port (default: /dev/ttyUSB0; Windows: COM5)",
    )
    parser.add_argument(
        "--baud", type=int, default=921600,
        help="Flashing baud rate (default: 921600)",
    )
    parser.add_argument(
        "--dry-run", action="store_true",
        help="Print the esptool command without flashing",
    )
    args = parser.parse_args()

    part_offset, part_size = find_game_partition()
    max_rom_size = part_size - ROM_DATA_OFFSET

    if max_rom_size <= 0:
        raise SystemExit("Invalid 'game' partition layout")

    try:
        rom = args.rom.read_bytes()
    except OSError as exc:
        raise SystemExit(f"Cannot read ROM: {exc}")

    validate_rom(rom, max_rom_size)

    metadata = build_metadata(rom)
    meta_addr = part_offset
    rom_addr = part_offset + ROM_DATA_OFFSET

    base = find_esptool()
    major = esptool_major(base)

    if major >= 5:
        flash_args = [
            "--before", "default-reset",
            "--after", "hard-reset",
            "write-flash",
            "--flash-size", "4MB",
        ]
    else:
        flash_args = [
            "--before", "default_reset",
            "--after", "hard_reset",
            "write_flash",
            "--flash_size", "4MB",
        ]

    print(f"ROM:        {args.rom} ({len(rom):,} bytes)")
    print(f"Partition:  offset 0x{part_offset:X}, size 0x{part_size:X}")
    print(f"Metadata:   0x{meta_addr:X}")
    print(f"ROM data:   0x{rom_addr:X}")

    with tempfile.TemporaryDirectory() as temp_dir:
        meta_path = Path(temp_dir) / "rom_meta.bin"
        meta_path.write_bytes(metadata)

        cmd = base + [
            "--chip", "esp32",
            "--port", args.port,
            "--baud", str(args.baud),
        ] + flash_args + [
            hex(meta_addr), str(meta_path),
            hex(rom_addr), str(args.rom),
        ]

        print("Running:", " ".join(cmd))

        if args.dry_run:
            print("Dry run: not flashing.")
            return

        try:
            subprocess.run(cmd, check=True)
        except subprocess.CalledProcessError as exc:
            raise SystemExit(f"esptool failed with exit code {exc.returncode}")

    print("Done. Reboot the ESP32 and connect to the ESP32-DMG access point.")


if __name__ == "__main__":
    main()
