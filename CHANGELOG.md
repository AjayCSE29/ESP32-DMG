# Changelog

All notable changes to ESP32-DMG are documented here.

## [1.0.0] - 2026-12-06

First stable release. This is a stabilization and release-engineering pass, not
a new feature phase.

### Fixed

- **Save commit data-loss window.** The previous commit removed the valid save
  before renaming the temporary file. Saves now use a
  `*.tmp -> *.bak -> *.sav` transaction: the old save is renamed, never
  deleted, until a complete replacement is in place.
- **Interrupted save recovery.** A complete temporary file finishes the
  interrupted commit on boot; a missing/corrupt active save is restored from
  `*.bak`; partial files are discarded.
- **Save validation.** Loads now require the correct magic, version, ROM
  signature, expected payload size, and exact file length.
- **Silent cartridge RAM truncation.** ROMs needing more than the 32 KiB buffer
  are detected before persistence is enabled and rejected with a clear
  diagnostic instead of storing a partial save.
- **Unsafe SPIFFS compaction.** Automatic format-and-restore compaction is
  disabled. SPIFFS is formatted only when genuinely blank, and a non-blank
  partition is never auto-formatted after a mount failure.
- **ROM flashing order.** `tools/flash_rom.py` now erases the game partition,
  writes the ROM, verifies it, and writes metadata last as the validity marker.
- **Hardcoded partition fallback.** The flashing tool now parses the actual
  partition CSV and fails closed if it is missing or lacks `game`.
- **Published universal Wi-Fi password.** The open AP and the old hardcoded
  default password are gone. WPA2 is the default with a generated per-device
  password persisted in NVS and printed on the serial console.
- **WebSocket hardening.** Added handshake validation (method, Upgrade,
  Connection, version, key, Origin), reserved-bit/opcode/control-frame checks,
  oversized-handshake rejection, and stricter frame bounds.
- **ROM bounds checks.** Metadata size, signature range, bank count, and
  partition erase/write ranges are validated before mapping or copying.

### Added

- Recoverable per-ROM save backup (`.bak`) and temporary (`.tmp`) files.
- Save transaction and recovery simulation tests.
- Python unit tests for partition parsing, ROM validation, metadata generation,
  and data-before-metadata flash ordering.
- `tools/verify_build.py` to prove a build used 4 MB flash and the custom
  `partitions.csv`.
- `tools/verify_release.py` to verify merged-image size, segment contents, and
  erased ROM/SPIFFS regions.
- `tools/make_release_manifest.py` for a release manifest and firmware README.
- Tag-triggered release workflow producing application-only and merged 4 MB
  firmware, `SHA256SUMS`, license/notice files, README, and manifest.
- Pinned ESP32 core and Adafruit library versions in CI.
- Release checklist, flashing guide, and v1.0.0 release notes.

### Changed

- CI now compiles with the ESP32 Dev Module FQBN, explicit 4 MB flash, a clean
  build path, warning output, and artifact/log upload.
- README rewritten to match the actual v1.0.0 implementation and limits.

### Limitations retained

- No audio/APU, physical buttons, Game Boy Color, RTC persistence, save states,
  link cable/IR/rumble/printer, OTA updates, or multiple controllers.
- Display crop, below-native frame rate, ~1.19 MiB ROM limit, 32 KiB cart RAM
  persistence limit, and Peanut-GB accuracy limits.

## [0.1.1] - 2026-11-22

- Reduced save-induced stutter and SPIFFS garbage-collection pauses.
- Memory-mapped raw ROM partition and SPIFFS save persistence.
- Wi-Fi SoftAP HTTP/WebSocket controller.
