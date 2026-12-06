# ESP32-DMG Release Checklist

Use this checklist for each tagged release. Automated checks can run on CI;
hardware checks require a physical ESP32-WROOM-32 and a legally obtained ROM
(do not commit it).

## Automated / host-side checks

- [ ] Working tree reviewed; no ROM, save, `.tmp`, or `.bak` files staged.
- [ ] `ESP32_DMG/partitions.csv` matches the intended layout.
- [ ] For a save-preserving upgrade, confirm the previous release used the same
      `app0`/`game`/`spiffs` offsets and the same save magic/version. v1.0.0
      was checked against v0.1.1: both use `app0=0x10000`, `game=0x150000`,
      `spiffs=0x290000`, and `GBSV` save version 1.
- [ ] Python unit tests pass:

  ```bash
  python3 -m unittest discover -s tools/tests -v
  ```

- [ ] ROM flashing dry run shows erase -> ROM write -> ROM verify -> metadata
      last:

  ```bash
  python3 tools/flash_rom.py --dry-run /path/to/game.gb
  ```

- [ ] Clean Arduino CLI compile with pinned dependencies:

  ```bash
  rm -rf build
  arduino-cli compile \
    --fqbn esp32:esp32:esp32:FlashSize=4M \
    --build-path "$PWD/build" \
    --warnings all \
    ESP32_DMG
  ```

- [ ] Build uses 4 MB flash and the project partition CSV:

  ```bash
  python3 tools/verify_build.py build
  ```

- [ ] Tag packaging workflow produces:
  - `ESP32_DMG-vX.Y.Z-app.bin`
  - `ESP32_DMG-vX.Y.Z-merged.bin` (4,194,304 bytes)
  - `SHA256SUMS`
  - `LICENSE`
  - `THIRD_PARTY_NOTICES.md`
  - `README.md`
  - `manifest.json`

- [ ] Merged image verification passes:

  ```bash
  python3 tools/verify_release.py \
    --merged release/ESP32_DMG-vX.Y.Z-merged.bin \
    --build-dir build \
    --release-dir release
  ```

- [ ] SHA256 checksums verify:

  ```bash
  cd release && sha256sum -c SHA256SUMS
  ```

- [ ] No ROM/save files in the release directory.
- [ ] GitHub workflow YAML parses.
- [ ] `git diff --check` is clean.

## Physical hardware validation (required before calling a release tested)

Record the board, flash size, ESP32 core, library versions, and result for each
item. Use Pokémon Red as the primary known test title unless another title is
explicitly documented.

- [ ] Fresh 4 MB install using the merged firmware.
- [ ] Boot and read serial diagnostics at 115200 baud.
- [ ] ROM flash through `tools/flash_rom.py`.
- [ ] ROM memory mapping reported by the firmware.
- [ ] TFT initialization and visible cropped image.
- [ ] Wi-Fi AP starts with WPA2 and the printed per-device password.
- [ ] Phone/laptop controller page loads at `http://192.168.4.1`.
- [ ] Single controller connection is enforced.
- [ ] Simultaneous D-pad and button presses work.
- [ ] Disconnect/reconnect releases inputs and reconnects cleanly.
- [ ] Sustained gameplay for at least 30 minutes.
- [ ] In-game SAVE succeeds.
- [ ] Wait for `[SAVE] wrote ...` in the serial log.
- [ ] Power cycle the board.
- [ ] Save is restored and the game continues.
- [ ] Per-ROM save isolation: a second ROM does not load the first save.
- [ ] Fresh install path tested.
- [ ] v0.1.1 -> v1.0.0 application-only upgrade tested (saves preserved), if a
      v0.1.1 image is available.

## Release publication (manual, after all checks)

- [ ] Update `CHANGELOG.md`.
- [ ] Update documentation and release notes.
- [ ] Commit changes.
- [ ] Push to `master`.
- [ ] Create and push the annotated tag.
- [ ] Wait for the tag workflow to finish and download artifacts.
- [ ] Create the GitHub Release and attach the verified artifacts and
      `SHA256SUMS`.
- [ ] Do not upload ROMs, saves, or private credentials.

## Evidence policy

Do not claim a hardware test was performed unless it was actually performed and
the result was recorded. Host-side compile, test, checksum, and packaging results
may be reported as automated evidence.
