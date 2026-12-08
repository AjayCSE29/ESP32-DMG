# ESP32-DMG Release Checklist

This document is both a reusable checklist for future tagged releases and a
record of what was actually verified for **v1.0.0**. Automated evidence and
physical hardware evidence are kept separate: do not mark a hardware item as
passed without recording the board, firmware file, serial output, and date.

## Release identification

| Field | Value |
|---|---|
| Project | ESP32-DMG |
| Version | v1.0.0 |
| Tag | `v1.0.0` |
| Tag commit | `3b8b514e1449e2150cff75397f8f66c732b39c3b` |
| Release notes | `docs/releases/v1.0.0.md` |
| GitHub Release | <https://github.com/AjayCSE29/ESP32-DMG/releases/tag/v1.0.0> |
| Compile workflow | <https://github.com/AjayCSE29/ESP32-DMG/actions/runs/47612237801> (success) |
| Release workflow | <https://github.com/AjayCSE29/ESP32-DMG/actions/runs/47612237869> (success) |
| Release date | 2026-12-06 |
| Hardware validation | **NOT PERFORMED for v1.0.0** |

An earlier compile run on commit `01ff1ee` (run `47611456032`) failed in
`arduino/setup-arduino-cli@v1` with `unable to get latest version`. Commit
`3b8b514` updated the action, and both tag runs above completed successfully.

## Tested environment and prerequisites

Use these exact versions when reproducing the v1.0.0 build:

- arduino-cli **1.6.0**
- ESP32 Arduino core **3.3.12**
- Adafruit GFX Library **1.13.0**
- Adafruit ST7735 and ST7789 Library **1.12.0**
- Adafruit BusIO **1.17.4**
- esptool **5.3.1** (host tool only)
- FQBN: `esp32:esp32:esp32:FlashSize=4M`
- Flash: 4 MB, DIO, 80 MHz
- Application offset: `0x10000`
- Game partition: `0x150000` size `0x140000`
- SPIFFS partition: `0x290000` size `0x160000`

Install the pinned toolchain:

```bash
arduino-cli core install esp32:esp32@3.3.12

# --no-deps prevents ST7735's unversioned GFX dependency from upgrading GFX.
arduino-cli lib install --no-deps "Adafruit BusIO@1.17.4"
arduino-cli lib install --no-deps "Adafruit GFX Library@1.13.0"
arduino-cli lib install --no-deps "Adafruit ST7735 and ST7789 Library@1.12.0"

python3 -m venv /tmp/esptool-venv
/tmp/esptool-venv/bin/pip install "esptool==5.3.1"
```

## 1. Repository and documentation checks

- [ ] Working tree contains no generated build directories, ROMs, saves,
      `.tmp`, `.bak`, `.elf`, `.bin`, `.map`, or `.hex` files staged for commit.
- [ ] `git status --ignored` does not show a commercial ROM or save file staged
      for commit.
- [ ] `ESP32_DMG/partitions.csv` matches the intended layout:
      `nvs=0x9000/0x5000`, `otadata=0xE000/0x2000`, `app0=0x10000/0x140000`,
      `game=0x150000/0x140000`, `spiffs=0x290000/0x160000`,
      `coredump=0x3F0000/0x10000`.
- [ ] `README.md`, `CHANGELOG.md`, `THIRD_PARTY_NOTICES.md`,
      `docs/FLASHING.md`, `docs/releases/vX.Y.Z.md`, and this checklist match
      the implementation.
- [ ] `LICENSE` remains MIT and third-party notices remain intact.
- [ ] For a save-preserving upgrade, confirm the previous release used the same
      `app0`/`game`/`spiffs` offsets and the same save magic/version.
      v1.0.0 was checked against v0.1.1: both use `app0=0x10000`,
      `game=0x150000`, `spiffs=0x290000`, and `GBSV` save version 1.
- [ ] No commercial ROM, BIOS, save, or private credential is present in Git or
      release assets.

## 2. Automated / host-side checks

Run these in the repository root:

```bash
# Python unit tests
python3 -m unittest discover -s tools/tests -v

# Save-transaction and ROM-flashing safety tests are included above.
# ROM flashing dry run: erase -> ROM write -> ROM verify -> metadata last.
python3 tools/flash_rom.py --dry-run /path/to/game.gb

# Clean build with the pinned toolchain and custom partitions
rm -rf build
arduino-cli compile \
  --fqbn esp32:esp32:esp32:FlashSize=4M \
  --build-path "$PWD/build" \
  --warnings all \
  ESP32_DMG

# Prove the build used 4 MB flash and ESP32_DMG/partitions.csv
python3 tools/verify_build.py build

# Build and verify a merged image from the generated flash_args
python3 tools/make_merged_image.py \
  --build-dir build \
  --output release/ESP32_DMG-vX.Y.Z-merged.bin \
  --esptool "/tmp/esptool-venv/bin/python -m esptool"

python3 tools/verify_release.py \
  --merged release/ESP32_DMG-vX.Y.Z-merged.bin \
  --build-dir build \
  --release-dir release

# Validate workflow YAML and whitespace
python3 - <<'PY'
import yaml
for path in (".github/workflows/compile.yml",
             ".github/workflows/release.yml"):
    yaml.safe_load(open(path))
    print(path, "OK")
PY

git diff --check
```

Each item:

- [ ] Python unit tests pass.
- [ ] ROM flashing dry run shows erase -> ROM write -> ROM verify -> metadata
      last.
- [ ] Clean compile completes without errors or new warnings.
- [ ] `tools/verify_build.py` reports 4 MB flash, `app0=0x10000`,
      `game=0x150000`, and `spiffs=0x290000`.
- [ ] Generated `build/partitions.csv` equals `ESP32_DMG/partitions.csv`.
- [ ] `tools/make_merged_image.py` produces a 4,194,304-byte image.
- [ ] `tools/verify_release.py` confirms all build segments, erased `game` and
      `spiffs` regions, no ROM/save files, and an app image matching the build.
- [ ] Both workflow YAML files parse.
- [ ] `git diff --check` is clean.

### v1.0.0 automated execution record

| Check | Result | Evidence |
|---|---|---|
| Python unit tests | PASS | 26 tests passed (`Ran 26 tests ... OK`) |
| ROM dry-run order | PASS | 4 steps: erase, ROM write, ROM verify, metadata write last |
| Clean compile | PASS | Sketch 1,051,988 bytes (80%), globals 100,472 bytes (30%), no warnings |
| Build configuration | PASS | `verify_build.py`: 4 MB DIO 80 MHz, app `0x10000`, game `0x150000`, SPIFFS `0x290000` |
| Compile workflow | PASS | Run `47612237801` on `3b8b514` |
| Release workflow | PASS | Run `47612237869` on `3b8b514` |
| Downloaded `SHA256SUMS` | PASS | `sha256sum -c SHA256SUMS` reports OK for all assets |
| Manifest/tag consistency | PASS | `manifest.json` commit is `3b8b514e1449e2150cff75397f8f66c732b39c3b` |
| Merged image size | PASS | 4,194,304 bytes |
| Merged image layout | PASS | App at `0x10000`; `game` `0x150000+0x140000` and `spiffs` `0x290000+0x160000` are `0xFF` |
| ROM/save exclusion | PASS | No ROM/save files in release assets |
| Workflow YAML | PASS | Both workflow files parse |
| `git diff --check` | PASS | No whitespace errors |

## 3. Firmware artifact policy

- [ ] Application-only image is named `ESP32_DMG-vX.Y.Z-app.bin` and is flashed
      at **0x10000**.
- [ ] Full image is named `ESP32_DMG-vX.Y.Z-merged.bin`, is exactly
      4,194,304 bytes, and is flashed at **0x0**.
- [ ] The merged image contains bootloader (`0x1000`), partition table
      (`0x8000`), boot_app0 (`0xE000`), and application (`0x10000`).
- [ ] The merged image contains no ROM or save data; `game` and `spiffs`
      regions are erased `0xFF`.
- [ ] Release assets include `SHA256SUMS`, `LICENSE`,
      `THIRD_PARTY_NOTICES.md`, `README.md`, and `manifest.json`.
- [ ] The release workflow uploads artifacts only. It does not create a Git
      tag or GitHub Release automatically.
- [ ] The application-only image is only declared save-preserving after the
      partition layout and save format compatibility check in section 1.
- [ ] No ROMs, saves, BIOS files, or private credentials are attached.

### v1.0.0 artifact record

```text
02a5dde28cc5dd69fd1b55a8fa6aa35bc07af76d16f224ec86e72eece5ee0233  ESP32_DMG-v1.0.0-app.bin
7332e2222347f1c347b8251440d5f15c9a643ab44c5a5c3ade1e01af9d4f68c0  ESP32_DMG-v1.0.0-merged.bin
99f86ed84da24358c926b18b174c92443ce78fd331efa7b002d2a0a9a2a5dd76  manifest.json
0acf8fed298397abe851aaafb3137cbc5dd661f7cef7a286bf624da83b2dfc4f  README.md
d5f6eaf8e433baec226b900d91232835814766155bbb70218b7670e28b067f65  LICENSE
87b9f3a92e982e86b7983122303c281b0f9b7b9ea21ea635f7138368e223d422  THIRD_PARTY_NOTICES.md
```

| Asset | Size |
|---|---:|
| `ESP32_DMG-v1.0.0-app.bin` | 1,052,144 bytes |
| `ESP32_DMG-v1.0.0-merged.bin` | 4,194,304 bytes |
| `manifest.json` | 1,816 bytes |
| `README.md` | 1,734 bytes |
| `LICENSE` | 1,079 bytes |
| `THIRD_PARTY_NOTICES.md` | 1,539 bytes |
| `SHA256SUMS` | 504 bytes |

## 4. Release publication (manual)

- [ ] Final diff reviewed; only intended source and documentation changes are
      committed.
- [ ] `CHANGELOG.md`, README, release notes, and this checklist are updated.
- [ ] Commit changes and push to `master`.
- [ ] Create and push an annotated tag matching `v*`:

  ```bash
  git tag -a vX.Y.Z -m "ESP32-DMG vX.Y.Z"
  git push origin vX.Y.Z
  ```

- [ ] Confirm the tag points at the intended commit:

  ```bash
  git rev-parse vX.Y.Z
  ```

- [ ] Wait for the tag `release` workflow to finish successfully.
- [ ] Download the uploaded artifacts from the workflow run.
- [ ] Verify the downloaded files before publishing:

  ```bash
  cd esp32-dmg-release-vX.Y.Z
  sha256sum -c SHA256SUMS
  ```

- [ ] Confirm `manifest.json` version and commit match the tag.
- [ ] Confirm the downloaded app and merged image checksums match the GitHub
      asset digests.
- [ ] Create the GitHub Release and attach all seven assets, including
      `SHA256SUMS`.
- [ ] Publish release notes that state the ROM requirement, WPA2 default,
      hardware validation scope, and known limitations.
- [ ] Do not upload ROMs, saves, build directories, or private credentials.

### v1.0.0 publication record

| Item | Result |
|---|---|
| Tag pushed | `v1.0.0` at `3b8b514` |
| Release workflow | Success: `47612237869` |
| GitHub Release | Published at <https://github.com/AjayCSE29/ESP32-DMG/releases/tag/v1.0.0> |
| Assets attached | 7 of 7 |
| Download checksums | PASS |
| Asset digests | Match GitHub API `sha256:` digests |

## 5. Physical hardware validation

Record board, firmware filename, serial output, tester, and date for every
item. Use a legally obtained Pokémon Red ROM as the primary known test title
unless another title is explicitly documented. Do not commit the ROM.

Status for v1.0.0: **NOT PERFORMED.** The boxes below are intentionally
unchecked.

Record: Board ____________________  Flash size ______  Tester ____________
Date ____________  Firmware ______________________________

- [ ] Fresh 4 MB install using `ESP32_DMG-vX.Y.Z-merged.bin`.
- [ ] Boot and serial diagnostics at 115200 baud.
- [ ] Serial banner reports the expected version and heap values.
- [ ] ROM flash through `tools/flash_rom.py`.
- [ ] ROM memory mapping reported by the firmware.
- [ ] TFT initialization and visible cropped image.
- [ ] WPA2 AP starts with the expected SSID and printed per-device password.
- [ ] Open AP is not enabled during normal validation.
- [ ] Phone/laptop controller page loads at `http://192.168.4.1`.
- [ ] Single controller connection is enforced.
- [ ] Simultaneous D-pad and button presses work.
- [ ] Disconnect/reconnect releases inputs and reconnects cleanly.
- [ ] WebSocket heartbeat survives at least 60 seconds of idling.
- [ ] Sustained gameplay for at least 30 minutes.
- [ ] In-game SAVE succeeds.
- [ ] Wait for `[SAVE] wrote ...` in the serial log.
- [ ] Power cycle the board.
- [ ] Save is restored and the game continues.
- [ ] Per-ROM save isolation: a second ROM does not load the first save.
- [ ] A cartridge needing more than 32 KiB reports persistence disabled and
      does not create a partial save.
- [ ] Fresh install path tested.
- [ ] v0.1.1 -> v1.0.0 application-only upgrade tested with saves preserved,
      if a v0.1.1 image is available.

### v1.0.0 hardware result

| Item | Result |
|---|---|
| Board tested | None recorded |
| Firmware tested | None recorded |
| Serial diagnostics | Not captured |
| Gameplay test | Not performed |
| Save/power-cycle test | Not performed |
| Upgrade test | Not performed |
| Overall hardware status | **PENDING** |

## 6. Evidence policy

- Automated evidence may be reported only from actual command output or
  workflow runs, with the run ID or command included.
- Hardware evidence requires the board, firmware filename, serial output, and
  date. A successful compile is not hardware validation.
- Do not mark a hardware checkbox from a previous release, from another board,
  or from an emulator.
- If an automated check is skipped, record why; do not mark it passed.
- If a release ships with pending hardware validation, state that explicitly in
  the release notes and keep the hardware section unchecked.

## Open follow-ups

- v1.0.0 hardware validation remains pending; see section 5.
- Re-run the hardware section before claiming a hardware-validated release.
- Reset or re-scope the automated evidence section for the next version while
  keeping the v1.0.0 record above for traceability.
