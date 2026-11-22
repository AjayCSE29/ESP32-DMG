# ESP32-DMG

A Game Boy (DMG) emulator for the ESP32 with a 1.8" ST7735 TFT and a
phone/laptop Wi-Fi controller. Flash it once, add your own legally dumped ROM,
and play.

> **No ROMs or Nintendo assets are included.** Bring your own legally dumped
> Game Boy ROM.

## Features

- Peanut-GB DMG emulation on ESP32 @ 240 MHz
- 160x128 ST7735 SPI TFT output (4-shade grayscale)
- ROM is memory-mapped from a dedicated flash partition: no SD card and no
  per-bank filesystem seeks
- Phone/laptop controller over Wi-Fi (D-pad, A, B, Select, Start) via WebSocket
- The game's own in-game **SAVE** is persisted to flash and survives power-off
- Open AP by default; optional WPA2
- One save file per ROM signature, so switching games keeps separate saves
- SPIFFS is formatted automatically on first boot

## Current limitations

Not implemented yet:

- **No sound/audio.** Peanut-GB requires an external APU and an audio output
  path (DAC/I2S). Neither is wired up.
- **No physical buttons.** Input is Wi-Fi only — there is no GPIO button
  matrix, so you need a phone or laptop connected to the AP to play.
- **No Game Boy Color.** DMG only (`PEANUT_GB_12_COLOUR 0`); CGB-exclusive
  games will not run and DMG games are not colorized.
- **No RTC persistence.** Pokemon Gold/Silver time events and other MBC3 RTC
  games will not keep time across reboots.
- **No save states.** Only the game's battery SRAM is persisted; there is no
  save/load state, rewind, or fast-forward.
- **No link cable, IR, rumble, or Game Boy Printer.**
- **Single controller.** One WebSocket client at a time.
- **Screen is cropped.** The Game Boy screen is 160x144; the TFT is 160x128,
  so 8 lines are hidden at the top and 8 at the bottom.
- **Below real-time.** Measured roughly 35-41 FPS on an ESP32 @ 240 MHz (the
  DMG runs at ~59.7 FPS). Frame pacing also depends on Wi-Fi activity.
- **ROM size limit:** about 1.19 MiB (`0x130000` bytes) in the `game`
  partition. Standard 1 MiB DMG ROMs fit; 2 MiB+ GBC ROMs do not.
- **One save per ROM.** Saves are keyed by the ROM signature, but each ROM
  still has only one save slot.
- **Save flush window.** SRAM is written to flash about 1.5 seconds after the
  game stops writing it. Powering off inside that window can lose the latest
  save.
- **Open AP by default.** Anyone nearby can connect and control the device
  until you enable WPA2.
- **No OTA updates.** Flash over USB.
- **Peanut-GB is not cycle-accurate.** Some titles may glitch or fail to run.

## Hardware

- ESP32 Dev Module with **4 MB flash** (tested on ESP32-WROOM)
- ST7735 1.8" 160x128 SPI TFT
- USB cable (data-capable) and 3.3 V logic

### Wiring (default pins)

| ST7735 | ESP32 |
|---|---|
| VCC | 3.3 V |
| GND | GND |
| CS | GPIO 27 |
| DC | GPIO 26 |
| RST | GPIO 25 |
| SCLK | GPIO 18 |
| MOSI | GPIO 23 |
| LED/BL | 3.3 V (or a transistor/PWM) |
| MISO | not used |

Pins are defined near the top of `ESP32_DMG/ESP32_DMG.ino`.

## Repository layout

```
ESP32-DMG/
├── README.md
├── LICENSE
├── THIRD_PARTY_NOTICES.md
├── .gitignore
├── .github/workflows/compile.yml
├── tools/
│   ├── flash_rom.py
│   └── legacy/              # historical scripts, not used by the firmware
└── ESP32_DMG/
    ├── ESP32_DMG.ino
    ├── controller_page.h
    ├── peanut_gb.h
    └── partitions.csv
```

## Quick start (prebuilt release)

1. Install esptool:

   ```bash
   pip install esptool
   ```

2. Download `ESP32_DMG-vX.Y.Z-merged.bin` from the Releases page.

3. Flash the firmware. This erases the whole 4 MB flash (including any old
   saves):

   ```bash
   esptool --chip esp32 --port /dev/ttyUSB0 write-flash 0x0 ESP32_DMG-vX.Y.Z-merged.bin
   ```

   On Windows use `--port COM5`. On esptool v4 the command is `write_flash`.

4. Flash your ROM:

   ```bash
   python tools/flash_rom.py --port /dev/ttyUSB0 /path/to/game.gb
   ```

5. Reboot the ESP32. Join the Wi-Fi network `ESP32-DMG` (open by default) and
   open <http://192.168.4.1>.

The save filesystem is formatted automatically on the first boot.

## Build from source

1. Install **Arduino IDE 2.x**.
2. In Boards Manager, install **esp32 by Espressif** (tested with 3.3.12).
3. In Library Manager, install:
   - **Adafruit GFX Library**
   - **Adafruit ST7735 and ST7789 Library**
4. Open `ESP32_DMG/ESP32_DMG.ino`.
5. Select **ESP32 Dev Module** with 4 MB flash. The bundled `partitions.csv` is
   picked up automatically and replaces the default OTA layout.
6. Upload.
7. Flash a ROM with `tools/flash_rom.py`.

If you prefer the SPIFFS workflow, put `game.gb` in the ESP32 SPIFFS partition
and the firmware copies it into the `game` partition on boot. The raw-partition
tool is faster and does not require building a filesystem image.

## Controller

1. Connect your phone/laptop to `ESP32-DMG`.
2. Open <http://192.168.4.1>.
3. Wait for the status dot to show **CONNECTED**, then hold the on-screen
   buttons to play.

Only one WebSocket client is accepted at a time.

### Security

The AP is **open by default**. To enable WPA2, set:

```c
#define WIFI_AP_OPEN 0
```

and change `WIFI_AP_PASSWORD` (default `dmgpokemon`) before flashing.

## Saves

- The game's own in-game SAVE writes to cartridge SRAM.
- The firmware mirrors that SRAM to SPIFFS about 1.5 seconds after the game
  stops writing it.
- The file is `/save_<ROMHASH>.sav`; different ROMs get different save files.
- Saves are validated against the ROM signature before loading.
- Wait about 2 seconds after "Save complete" before powering off.
- This is battery-SRAM persistence, not emulator save-states. RTC data is not
  persisted.

## Compatible games (top 20)

Peanut-GB supports DMG titles using MBC1/MBC2/MBC3/MBC5. The list below is a
popular starting point, not a guarantee. Only Pokemon Red has been explicitly
tested in this repository. Battery-save titles persist with this firmware.

| # | Game | Save | Notes |
|---|------|------|-------|
| 1 | Pokemon Red | SRAM | Tested here; in-game SAVE persists |
| 2 | Pokemon Blue | SRAM | Same engine as Red |
| 3 | Pokemon Yellow | SRAM | Same engine; Pikachu edition |
| 4 | Tetris | None | Fast and stable |
| 5 | Super Mario Land | None | |
| 6 | Super Mario Land 2: 6 Golden Coins | SRAM | |
| 7 | Wario Land: Super Mario Land 3 | SRAM | |
| 8 | The Legend of Zelda: Link's Awakening | SRAM | |
| 9 | Metroid II: Return of Samus | SRAM | |
| 10 | Kirby's Dream Land | None | |
| 11 | Kirby's Dream Land 2 | SRAM | |
| 12 | Donkey Kong (1994) | SRAM | |
| 13 | Donkey Kong Land | SRAM | |
| 14 | Mega Man II | Password | |
| 15 | Mega Man V | Password | |
| 16 | Castlevania: The Adventure | None | |
| 17 | Castlevania II: Belmont's Revenge | Password | |
| 18 | Final Fantasy Legend II | SRAM | |
| 19 | Dragon Warrior III | SRAM | |
| 20 | Gargoyle's Quest | Password | |

If a game misbehaves, check the Peanut-GB issue tracker first; the emulator
trades accuracy for speed.

## Performance

- Roughly 35-41 FPS on an ESP32 Dev Module @ 240 MHz with Pokemon Red.
- Game speed follows emulation FPS; this build does not frame-limit to 59.7 Hz.
- Wi-Fi activity and flash writes can cause short frame hitches.

## Troubleshooting

- **No `ESP32-DMG` network:** check the USB cable/power and the serial monitor
  for `[WiFi] AP start FAILED`.
- **Cannot join the AP:** forget the network on your phone and retry; the ESP32
  is 2.4 GHz only.
- **Page does not load:** make sure you are connected to the AP, then open
  `http://192.168.4.1` (not HTTPS).
- **`ROM partition 'game' not found`:** the partition table was not flashed;
  flash the release merged bin or rebuild with `partitions.csv`.
- **`ROM not found`:** run
  `python tools/flash_rom.py --port <PORT> game.gb`.
- **Save not persisting:** watch the serial log for `[SAVE] wrote ...`; wait
  about 2 seconds after the in-game save before powering off.
- **`[SAVE] ... for another ROM; ignored`:** the save belongs to a different
  ROM signature; that is expected after swapping ROMs.

## Legal

- This project contains no ROMs, no Nintendo code, and no Nintendo assets.
- You must own and legally dump any ROM you use.
- Not affiliated with or endorsed by Nintendo.
- Peanut-GB is MIT-licensed; see `THIRD_PARTY_NOTICES.md`.

## Credits

- [Peanut-GB](https://github.com/deltabeard/Peanut-GB) by Mahyar Koshkouei
  (MIT), including portions from SameBoy.
- Adafruit GFX and ST7735/ST7789 libraries.
- ESP32 Arduino core, `base64` and `SHA1Builder` libraries.

## License

MIT — see [LICENSE](LICENSE).
