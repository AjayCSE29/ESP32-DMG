# ESP32-DMG

A Game Boy (DMG) emulator for the ESP32 with a 1.8" ST7735 TFT and a
phone/laptop Wi-Fi controller. Flash the firmware once, add your own legally
dumped ROM, and play.

> **No ROMs or Nintendo assets are included.** Bring your own legally dumped
> Game Boy ROM. Do not commit ROMs or save files to this repository.

Current release: **v1.0.0**. Previous release: v0.1.1.

## 1. Overview

ESP32-DMG runs the Peanut-GB DMG core on an ESP32-WROOM-32 at 240 MHz. The ROM
lives in a raw flash partition that is memory-mapped into the ESP32 address
space, so bank switches are ordinary cached flash reads. Cartridge SRAM is
mirrored to SPIFFS with a recoverable transaction so the game's own in-game
SAVE survives a power cycle. Input comes from a small HTML controller served
over Wi-Fi and a WebSocket connection.

The project targets the classic 160x144 DMG resolution. The ST7735 panel is
160x128, so eight lines are cropped from the top and eight from the bottom.

## 2. Hardware requirements

- ESP32 Dev Module / ESP32-WROOM-32 with **4 MB flash**
- ST7735 1.8" 160x128 SPI TFT
- 3.3 V logic and a data-capable USB cable for flashing
- A phone or laptop with a modern browser for the controller

The ESP32-WROOM-32 has no PSRAM. That is why cartridge RAM support is limited
to 32 KiB and why the display is streamed one scanline at a time.

### Wiring

| TFT | ESP32 |
|---|---|
| VCC | 3.3 V |
| GND | GND |
| CS | GPIO 27 |
| DC | GPIO 26 |
| RST | GPIO 25 |
| SCLK | GPIO 18 |
| MOSI | GPIO 23 |
| LED/BL | 3.3 V |
| MISO | not used |

Pins are defined at the top of `ESP32_DMG/ESP32_DMG.ino`.

## 3. Architecture

```
ROM partition (raw flash, memory-mapped) ---> Peanut-GB CPU/LCD core
                                                   |
                                                   v
                                       160x128 RGB565 scanline stream
                                                   |
                                                   v
                                              ST7735 over SPI

Cartridge SRAM (32 KiB DRAM) <--- game reads/writes
             |
             v
   debounced transactional writer ---> SPIFFS save_<hash>.sav

HTTP port 80: controller page (PROGMEM, no CDN)
WebSocket port 81: one controller, one-byte button mask
Wi-Fi: SoftAP, WPA2 by default, per-device password in NVS
```

The firmware is deliberately bounded and non-blocking:

- The HTTP/WebSocket servers are serviced once per emulated frame.
- A WebSocket read budget prevents networking from starving the emulator.
- Save writes are split into 2 KiB chunks across frames.
- Wi-Fi is skipped if free heap is too low; the emulator still runs.

## 4. Emulator details

- Peanut-GB DMG core, DMG mode only (`PEANUT_GB_12_COLOUR 0`).
- 160x144 output reduced to the middle 128 scanlines.
- Four-shade grayscale palette converted to RGB565.
- One full-screen GRAM address window per frame, then one row append per
  visible scanline. There is no per-line SPI transaction.
- No frame limiter: the emulator runs as fast as the ESP32 can render. Game
  speed therefore follows measured FPS.
- `gb_get_save_size_s()` reports the cartridge RAM requirement before the
  save layer is enabled.
- Peanut-GB is not cycle-accurate. Some titles may glitch or fail to run.

## 5. ROM storage

`ESP32_DMG/partitions.csv` defines the layout:

| Name | Type | Offset | Size | Purpose |
|---|---|---|---|---|
| nvs | data | 0x9000 | 0x5000 | Wi-Fi password / preferences |
| otadata | data | 0xE000 | 0x2000 | OTA metadata (unused) |
| app0 | app | 0x10000 | 0x140000 | Firmware |
| game | data | 0x150000 | 0x140000 | Raw ROM storage |
| spiffs | data | 0x290000 | 0x160000 | Save files |
| coredump | data | 0x3F0000 | 0x10000 | Crash dump |

The `game` partition starts with a 44-byte `RomMeta` record:

```c
struct RomMeta {
  uint32_t magic;       // 'GBRM' (0x4D524247)
  uint32_t romSize;
  uint8_t  signature[32]; // ROM bytes 0x130..0x14F
  uint32_t reserved;
};
```

ROM bytes begin at `game + 0x10000`. At boot the firmware accepts the ROM only
when the metadata magic, size, bounds, and signature all match. The ROM is then
mapped with `esp_partition_mmap()`.

**ROM capacity:** `0x140000 - 0x10000 = 0x130000` bytes = **1,245,184 bytes**
(about 1.19 MiB). Standard 1 MiB DMG ROMs fit; larger ROMs are rejected by the
flashing tool.

A legacy SPIFFS fallback remains: `tools/legacy` workflow can place `game.gb` in
SPIFFS and the firmware copies it into the raw partition on boot. The raw
partition tool is faster and does not require a filesystem image.

## 6. ROM flashing

Install esptool:

```bash
python3 -m pip install "esptool==5.3.1"
```

Flash a ROM:

```bash
python3 tools/flash_rom.py --port /dev/ttyUSB0 /path/to/game.gb
```

On Windows use `--port COM5`. The tool parses the actual partition CSV, fails
closed if the `game` partition is missing, validates the ROM header/size, and
performs this sequence:

1. Erase the entire `game` partition.
2. Write ROM bytes at `partition + 0x10000`.
3. Verify the written ROM bytes.
4. Write the metadata marker **last**.

If power is lost before step 4, the partition has no valid metadata and the
firmware will not treat a partially written ROM as valid. The old ROM is
intentionally destroyed by step 1; re-flash the ROM to recover.

Useful options:

```bash
# Show the exact ordered esptool commands without touching the device
python3 tools/flash_rom.py --dry-run game.gb

# Custom partition table (still fails closed if 'game' is absent)
python3 tools/flash_rom.py --partitions path/to/partitions.csv game.gb

# Homebrew or ROM hacks with a non-standard logo/checksum
python3 tools/flash_rom.py --allow-invalid-header game.gb
```

Supported MBC types are those Peanut-GB supports: MBC1, MBC2, MBC3, MBC5 and
related variants. MBC6/MBC7, HuC3/HuC1, camera, and other exotic mappers are
not supported.

## 7. Wi-Fi setup

The firmware starts a SoftAP named `ESP32-DMG` at `192.168.4.1`.

Security defaults in v1.0.0:

- **WPA2-PSK is the default.** There is no universal password in the repository.
- On first boot a 12-character per-device password is generated and stored in
  NVS. It is printed on the serial console at **115200 baud** on every boot:

  ```
  [WiFi] Security: WPA2-PSK
  [WiFi] AP password: Xx7k...
  ```

- If the password cannot be loaded or persisted, the firmware disables Wi-Fi
  rather than silently starting an open access point.
- If SoftAP startup fails, there is no fallback to open mode.

Changing credentials:

- To use a compile-time password, build with a private define that is **not
  committed**, for example:

  ```bash
  arduino-cli compile \
    --fqbn esp32:esp32:esp32:FlashSize=4M \
    --build-property "compiler.cpp.extra_flags=-DESP32_DMG_AP_PASSWORD=\"your-own-password\"" \
    ESP32_DMG
  ```

  The password must be 8-32 characters.

- To regenerate the per-device password, erase the NVS region (`0x9000`,
  `0x5000`) or perform a full-chip erase, then reboot. This also clears other
  preferences.

Open AP mode is retained only as an explicit, insecure opt-in:

```bash
arduino-cli compile ... \
  --build-property "compiler.cpp.extra_flags=-DWIFI_AP_OPEN=1" ESP32_DMG
```

`WIFI_AP_OPEN=1` is documented as **insecure**: anyone nearby can connect and
control the device. Never use it on an untrusted network or shared space.

## 8. WebSocket controller

1. Join the `ESP32-DMG` AP.
2. Open `http://192.168.4.1`.
3. Wait for **CONNECTED**, then hold the on-screen buttons.

The page is embedded in the firmware (`controller_page.h`) as PROGMEM. There is
no SPIFFS dependency, CDN, or external font/image.

Protocol details:

- WebSocket on port 81, one client at a time.
- Binary (opcode 0x02) or two-hex-digit text (opcode 0x01) control packet.
- One byte is a pressed-button mask:
  `A=0x01, B=0x02, SELECT=0x04, START=0x08, RIGHT=0x10, LEFT=0x20, UP=0x40, DOWN=0x80`.
- Multiple simultaneous buttons are supported by OR-ing bits.
- Client frames must be masked and must not use fragmentation or reserved bits.
- Maximum data frame is 128 bytes; control frames are limited to 125 bytes.
- The server sends ping frames every 15 seconds and disconnects after a 45
  second heartbeat timeout.
- Input is released on disconnect, TCP close, handshake failure, or page hide.
- The handshake validates `GET`, `Upgrade`, `Connection`, WebSocket version 13,
  key length, and (when present) `Origin`. Only the AP's own origin is accepted.
- Buffer sizes are fixed; handshake and frame overflows are rejected.

## 9. Save persistence and recovery

Cartridge SRAM is mirrored to SPIFFS with a transactional writer.

Files for a ROM (keyed by the ROM signature hash):

- `/save_<HASH>.sav` - active validated save.
- `/save_<HASH>.tmp` - in-progress or interrupted replacement.
- `/save_<HASH>.bak` - previous valid save during a commit.

Save header (`CartSaveHeader`):

```c
uint32_t magic;       // 'GBSV' (0x56534247)
uint32_t version;     // 1
uint8_t  romSignature[32];
uint32_t dataSize;
uint32_t reserved;
```

A file is accepted only when the magic, version, ROM signature, expected
payload length, and exact file length all match. Temporary and backup names are
never loaded as active saves. Legacy global files such as `/save.sav` and
`/save.tmp` are ignored and left untouched.

Write sequence:

1. The game writes SRAM; the firmware marks it dirty.
2. After **1.5 seconds** without further SRAM writes, chunked writing begins.
3. Data is written in **2 KiB chunks**, one chunk per frame, to `*.tmp`.
4. The temp file is re-read and validated (header + exact length).
5. The old active file is renamed to `*.bak`; the temp file is renamed to
   `*.sav`.
6. The backup is removed only after the new active file is in place.
7. On write/rename failure the old save is preserved and the writer retries
   after **5 seconds**.

Boot recovery:

- A complete, valid `*.tmp` finishes the interrupted commit.
- A valid active file is kept.
- If the active file is missing/corrupt and a valid `*.bak` exists, the backup
  is restored.
- Invalid/truncated files are discarded safely.
- Saves are isolated per ROM signature; a save for another ROM is ignored.

**SPIFFS maintenance:** v1.0.0 disables the old automatic compaction routine.
That routine formatted SPIFFS and restored only the active save from RAM, so a
power loss during formatting or restoration could destroy every save. The
firmware now:

- formats SPIFFS only when the partition is genuinely blank (fresh install);
- refuses to format a non-blank partition if mounting fails;
- logs fragmentation but never runs destructive automatic maintenance.

Performance implication: after a large `/game.gb` file is removed from SPIFFS,
free-page garbage collection can cause occasional write pauses. This is
preferred over a maintenance path that can lose saves. A full-chip erase and
fresh firmware install restores the cleanest SPIFFS state.

Wait about two seconds after an in-game "Save complete" before powering off, so
the 1.5-second debounce and flush can finish. The serial log prints
`[SAVE] wrote ...` when a commit completes.

## 10. Supported cartridge RAM limits

| Reported cartridge RAM | Persistence |
|---|---|
| 0 (no battery RAM) | Not needed |
| 2 KiB | Supported |
| 8 KiB | Supported |
| 32 KiB | Supported (Pokémon Red/Blue/Yellow class) |
| 64 KiB | **Rejected**: persistence disabled with diagnostic |
| 128 KiB | **Rejected**: persistence disabled with diagnostic |
| MBC2 (512 half-bytes) | Supported as a 512-byte save |

The firmware never clamps a larger cartridge RAM to the 32 KiB buffer and never
reports a partial save as complete. If a ROM needs more than 32 KiB, the serial
log says:

```
[SAVE] ERROR: cartridge RAM is 65536 bytes; firmware capacity is 32768 bytes
[SAVE] persistence disabled: refusing to store a partial save
```

The game may still run, but saves are not persisted for that title.

## 11. Performance measurements

Measured in the stated configuration (ESP32-WROOM-32, 240 MHz, ST7735 SPI,
Pokémon Red, historical build): **35-49 FPS**. The DMG runs at about 59.7 FPS,
so this is below native speed.

These are observations from that specific configuration, not a guarantee or a
benchmark of every ROM. Wi-Fi activity, flash writes, and the game's rendering
load change frame time. The serial diagnostics report FPS, average frame time,
render time, heap, ROM reads, save state, and network state every three seconds.

## 12. Build instructions

Pinned, tested dependency versions:

- arduino-cli **1.6.0**
- ESP32 Arduino core **3.3.12**
- Adafruit GFX Library **1.13.0**
- Adafruit ST7735 and ST7789 Library **1.12.0**
- Adafruit BusIO **1.17.4** (dependency of the display libraries)
- esptool **5.3.1** (host tool for flashing and release merging)

### Arduino CLI

```bash
arduino-cli config init
arduino-cli config add board_manager.additional_urls \
  https://espressif.github.io/arduino-esp32/package_esp32_index.json
arduino-cli core update-index
arduino-cli core install esp32:esp32@3.3.12

arduino-cli lib install --no-deps "Adafruit BusIO@1.17.4"
arduino-cli lib install --no-deps "Adafruit GFX Library@1.13.0"
arduino-cli lib install --no-deps "Adafruit ST7735 and ST7789 Library@1.12.0"

# --no-deps is intentional: ST7735 1.12.0 declares an unversioned GFX
# dependency, and without it Arduino CLI can silently install GFX 2.x.

rm -rf build
arduino-cli compile \
  --fqbn esp32:esp32:esp32:FlashSize=4M \
  --build-path "$PWD/build" \
  --warnings all \
  ESP32_DMG

python3 tools/verify_build.py build
```

`tools/verify_build.py` checks that flash is 4 MB, that the generated
`partitions.csv` equals `ESP32_DMG/partitions.csv`, that `game` is present, and
that the application is at `0x10000`.

### Arduino IDE

1. Install Arduino IDE 2.x.
2. Install **esp32 by Espressif 3.3.12**.
3. Install the three pinned Adafruit libraries above.
4. Open `ESP32_DMG/ESP32_DMG.ino`.
5. Select **ESP32 Dev Module**, 4 MB flash, 240 MHz.
6. The sketch-local `partitions.csv` is used automatically.
7. Upload.

## 13. Fresh installation

Download the release files and verify checksums:

```bash
sha256sum -c SHA256SUMS
```

Erase and flash the merged 4 MB image, then add a ROM:

```bash
esptool --chip esp32 --port /dev/ttyUSB0 erase-flash
esptool --chip esp32 --port /dev/ttyUSB0 write-flash 0x0 \
  ESP32_DMG-v1.0.0-merged.bin
python3 tools/flash_rom.py --port /dev/ttyUSB0 /path/to/game.gb
```

On esptool v4 use `write_flash` instead of `write-flash`. The merged image
contains only bootloader, partition table, boot_app0, and application; the ROM
and SPIFFS regions are erased 0xFF and contain no ROM or save data.

## 14. Upgrade from v0.1.1

The v0.1.1 and v1.0.0 partition layouts are identical: `app0` at `0x10000`,
`game` at `0x150000`, and `spiffs` at `0x290000`. The save header magic
(`GBSV`), version (`1`), ROM signature, and size fields are unchanged. Saves
from v0.1.1 are therefore compatible and are validated on first boot.

Back up saves first if you want an extra safety margin. Then flash only the
application image, leaving the ROM and save partitions untouched:

```bash
esptool --chip esp32 --port /dev/ttyUSB0 write-flash 0x10000 \
  ESP32_DMG-v1.0.0-app.bin
```

Do **not** use `erase-flash` or the merged image for an in-place upgrade unless
you intend to erase the ROM and all saves.

## 15. Troubleshooting

- **No `ESP32-DMG` network:** check USB power and the serial log for
  `[WiFi] AP start FAILED`. The firmware does not fall back to open mode.
- **Do not know the AP password:** open the serial monitor at 115200 baud and
  read `[WiFi] AP password`. It is also stored in NVS.
- **Cannot join the AP:** forget the network and retry; ESP32 Wi-Fi is 2.4 GHz
  only.
- **Page does not load:** connect to the AP and open `http://192.168.4.1`
  (not HTTPS).
- **`ROM partition 'game' not found`:** the custom partition table is not
  flashed. Use the merged release image or rebuild with `partitions.csv`.
- **`ROM not found`:** flash a ROM with `tools/flash_rom.py`.
- **`invalid Game Boy ROM header`:** use a valid dump, or
  `--allow-invalid-header` only for homebrew/hacks you trust.
- **Save not persisting:** look for `[SAVE] wrote ...` in the serial log and
  wait about two seconds after the in-game save before powering off.
- **`[SAVE] persistence disabled`:** the cartridge needs more than 32 KiB of
  RAM; see section 10.
- **`[SAVE] save file invalid ... ignored`:** the save is truncated, corrupt, or
  belongs to a different ROM signature.
- **Occasional save write pause:** SPIFFS garbage collection; automatic
  compaction is intentionally disabled for save safety.

## 16. Known limitations

- **No audio/APU.** Peanut-GB needs an external APU and audio output path.
- **No physical buttons.** Input is Wi-Fi only.
- **No Game Boy Color.** DMG only; CGB-exclusive games do not run.
- **No RTC persistence.** MBC3 RTC games do not keep time across reboots.
- **No save states, rewind, or fast-forward.**
- **No link cable, IR, rumble, or Game Boy Printer.**
- **One WebSocket controller at a time.**
- **Display crop.** Eight lines are hidden at the top and eight at the bottom.
- **Below-native frame rate.** Measured 35-49 FPS in the stated configuration.
- **ROM capacity.** About 1.19 MiB (`0x130000` bytes) in the `game` partition.
- **Cartridge RAM capacity.** 32 KiB maximum; 64/128 KiB titles lose
  persistence with a diagnostic.
- **Save flush window.** A power loss inside the 1.5-second debounce can lose
  the newest SRAM changes (the previous valid save remains).
- **No OTA updates.** Flash over USB.
- **No automatic SPIFFS compaction.** Chosen deliberately to protect saves.
- **Peanut-GB accuracy limitations.** Some titles may glitch or fail.

## 17. Legal notices

- This project contains no ROMs, no Nintendo code, and no Nintendo assets.
- You must own and legally dump any ROM you use.
- Do not commit ROMs, BIOS files, or save files to Git or release assets.
- Not affiliated with or endorsed by Nintendo.
- Peanut-GB is MIT-licensed; see `THIRD_PARTY_NOTICES.md`.

## 18. Third-party credits

- [Peanut-GB](https://github.com/deltabeard/Peanut-GB) by Mahyar Koshkouei
  (MIT), including portions from SameBoy.
- Adafruit GFX Library and Adafruit ST7735/ST7789 Library (BSD).
- Adafruit BusIO (BSD).
- ESP32 Arduino core, `base64`, `SHA1Builder`, and `Preferences` helpers from
  Espressif (LGPL-2.1 and related licenses).

See `THIRD_PARTY_NOTICES.md` for details.

## 19. Repository layout

```
ESP32-DMG/
├── README.md
├── CHANGELOG.md
├── LICENSE
├── THIRD_PARTY_NOTICES.md
├── .github/workflows/
│   ├── compile.yml
│   └── release.yml
├── docs/
│   ├── FLASHING.md
│   ├── RELEASE_CHECKLIST.md
│   └── releases/v1.0.0.md
├── tools/
│   ├── flash_rom.py
│   ├── verify_build.py
│   ├── verify_release.py
│   ├── make_merged_image.py
│   ├── make_release_manifest.py
│   ├── tests/
│   └── legacy/
└── ESP32_DMG/
    ├── ESP32_DMG.ino
    ├── controller_page.h
    ├── peanut_gb.h
    └── partitions.csv
```

## License

MIT — see [LICENSE](LICENSE).
