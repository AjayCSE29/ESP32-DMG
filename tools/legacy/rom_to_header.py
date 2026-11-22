#!/usr/bin/env python3

import sys
from pathlib import Path

if len(sys.argv) != 2:
    print("Usage: python3 rom_to_header.py game.gb")
    sys.exit(1)

rom_path = Path(sys.argv[1])

if not rom_path.exists():
    print(f"ROM not found: {rom_path}")
    sys.exit(1)

data = rom_path.read_bytes()

output = Path("ESP32_DMG/game_rom.h")

with output.open("w") as f:
    f.write("#pragma once\n")
    f.write("#include <stdint.h>\n\n")
    f.write(f"const uint32_t ROM_SIZE = {len(data)};\n")
    f.write("const uint8_t game_rom[] = {\n")

    for i in range(0, len(data), 16):
        chunk = data[i:i + 16]
        f.write("  " + ", ".join(f"0x{b:02X}" for b in chunk) + ",\n")

    f.write("};\n")

print(f"ROM converted: {len(data):,} bytes")
print(f"Output: {output}")
