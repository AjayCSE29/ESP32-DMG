# Legacy scripts

These scripts are kept for reference only. The current firmware does not use
them.

- `send_rom.py` — uploaded a ROM to an older serial-receiver sketch protocol.
- `rom_to_header.py` — embedded a ROM as a C header (`game_rom.h`), which is
  not how the current memory-mapped ROM partition works.

Use `tools/flash_rom.py` to flash a ROM into the `game` partition.
