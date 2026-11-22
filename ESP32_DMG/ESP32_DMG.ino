
#include <SPI.h>
#include <SPIFFS.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7735.h>
#include <esp_heap_caps.h>
#include <esp_partition.h>
#include <WiFi.h>
#include <WebServer.h>
#include <SHA1Builder.h>
#include <base64.h>
#include <string.h>
#include <strings.h>

#include "controller_page.h"

// ================= PERFORMANCE SETTINGS =================

#define PEANUT_GB_HIGH_LCD_ACCURACY 0
#define PEANUT_GB_12_COLOUR 0
#define PEANUT_GB_USE_INTRINSICS 1

#include "peanut_gb.h"

// ================= TFT CONFIGURATION =================

#define TFT_CS   27
#define TFT_DC   26
#define TFT_RST  25
#define TFT_SCLK 18
#define TFT_MOSI 23

Adafruit_ST7735 tft(TFT_CS, TFT_DC, TFT_RST);

// ================= DISPLAY / RENDERING CONFIGURATION =================

#define GB_SCREEN_WIDTH    160
#define GB_SCREEN_HEIGHT   144

// The ST7735 is 160x128 in rotation 1. Crop 8 GB lines from the top and
// 8 from the bottom to keep the image centred.
#define TFT_WIDTH          160
#define TFT_HEIGHT         128
#define GB_CROP_TOP        8
#define GB_CROP_BOTTOM     8

static_assert(GB_SCREEN_WIDTH == TFT_WIDTH, "GB width must match TFT width");
static_assert(GB_SCREEN_HEIGHT == TFT_HEIGHT + GB_CROP_TOP + GB_CROP_BOTTOM,
              "Crop must exactly fit the TFT height");

// Four-level grayscale, already converted to RGB565.
static const uint16_t gbPalette[4] = {
  0xFFFF, // shade 0: white
  0xAD55, // shade 1: light grey (~#A8AAA8)
  0x52AA, // shade 2: dark grey  (~#525552)
  0x0000  // shade 3: black
};

// One scanline converted to RGB565. Static; never allocated in the callback.
static uint16_t scanlineBuffer[GB_SCREEN_WIDTH];

// ================= ROM STORAGE (MEMORY-MAPPED FLASH) =================
//
// ROM_BANK_SIZE is defined by peanut_gb.h (0x4000).
//
// The ROM is stored in a raw flash partition ("game") and memory-mapped into
// the ESP32 data address space. Every bank switch is then a normal cached
// flash read: no SPIFFS seek, no 16 KB heap cache, and no large DRAM buffer
// competing with the Wi-Fi stack. The one-time copy from /game.gb in SPIFFS
// into the raw partition happens automatically on first boot or whenever the
// ROM changes.

static_assert(ROM_BANK_SIZE == 0x4000, "Peanut-GB ROM bank size changed");

#define MAX_ROM_BANKS              512
#define GAME_PARTITION_LABEL       "game"
#define ROM_META_MAGIC             0x4D524247UL  // 'GBRM' little-endian
#define ROM_META_OFFSET            0x0
#define ROM_DATA_OFFSET            0x10000
#define ROM_COPY_CHUNK             4096
#define ROM_SIGNATURE_OFFSET       0x130
#define ROM_SIGNATURE_LENGTH       32

struct RomMeta {
  uint32_t magic;
  uint32_t romSize;
  uint8_t signature[ROM_SIGNATURE_LENGTH];
  uint32_t reserved;
};

static File romFile;
static uint32_t romBankCount = 0;
static uint32_t romSize = 0;
static const uint8_t *romMapped = nullptr;
static esp_partition_mmap_handle_t romMmapHandle = 0;

// ================= DIAGNOSTICS =================

struct RomStats {
  uint32_t romReads;
  uint64_t totalFrameUs;
  uint64_t renderTimeUs;
};

static RomStats stats;

static uint32_t reportStartMs = 0;
static uint32_t frameCount = 0;
static bool emulatorReady = false;

// ================= CARTRIDGE RAM =================

static uint8_t cartRAM[32768];

// ================= CART RAM PERSISTENCE =================
//
// Pokemon (and most battery-backed games) write their save data to cartridge
// SRAM. We keep that SRAM in cartRAM and mirror it to SPIFFS so the game's own
// in-game SAVE survives a power cycle.

#define CART_SAVE_PREFIX           "/save_"
#define CART_SAVE_SUFFIX           ".sav"
#define CART_SAVE_TEMP_PATH        "/save.tmp"
#define CART_SAVE_MAGIC            0x56534247UL  // 'GBSV' little-endian
#define CART_SAVE_VERSION          1
#define CART_SAVE_DEBOUNCE_MS      1500
#define CART_SAVE_CHUNK_BYTES      2048
#define CART_SAVE_RETRY_MS         5000

struct CartSaveHeader {
  uint32_t magic;
  uint32_t version;
  uint8_t romSignature[ROM_SIGNATURE_LENGTH];
  uint32_t dataSize;
  uint32_t reserved;
};

static uint8_t romSignature[ROM_SIGNATURE_LENGTH];
static bool cartDirty = false;
static uint32_t cartLastWriteMs = 0;
static uint32_t cartLastFlushMs = 0;
static uint32_t cartWriteSeq = 0;

enum CartSaveState : uint8_t {
  CART_SAVE_IDLE = 0,
  CART_SAVE_WRITING,
  CART_SAVE_COMMIT,
  CART_SAVE_BACKOFF
};

static CartSaveState cartSaveState = CART_SAVE_IDLE;
static File cartSaveFile;
static char cartSavePathBuf[32];
static uint32_t cartSaveSeq = 0;
static uint32_t cartSaveOffset = 0;
static uint32_t cartSaveTotal = 0;
static uint32_t cartSaveStartMs = 0;
static uint32_t cartRetryAfterMs = 0;

// ================= PEANUT-GB =================

static struct gb_s gb;

// ================= WI-FI CONTROLLER =================

#define WIFI_AP_SSID        "ESP32-DMG"
#define WIFI_AP_PASSWORD    "dmgpokemon"
#define WIFI_AP_OPEN        1
#define HTTP_SERVER_PORT    80
#define WEBSOCKET_PORT      81
#define WS_DEBUG_INPUT      0
#define WS_MAX_FRAME        128
#define WS_MAX_HEADER       768

// Peanut-GB button bits. Input is active-low inside gb.direct.joypad:
// a set bit in inputMask means "pressed", so joypad = ~inputMask.
//   A 0x01, B 0x02, SELECT 0x04, START 0x08,
//   RIGHT 0x10, LEFT 0x20, UP 0x40, DOWN 0x80
static const uint8_t WS_GUID[37] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

static WebServer httpServer(HTTP_SERVER_PORT);
static WiFiServer wsServer(WEBSOCKET_PORT);

enum WsState : uint8_t {
  WS_IDLE = 0,
  WS_HANDSHAKING,
  WS_CONNECTED
};

static WsState wsState = WS_IDLE;
static WiFiClient wsClient;
static char wsHandshakeBuf[WS_MAX_HEADER];
static size_t wsHandshakeLen = 0;
static uint32_t wsHandshakeStartMs = 0;
static uint8_t wsFrameBuf[256];
static size_t wsFrameLen = 0;
static uint32_t wsLastPingMs = 0;
static uint32_t wsLastPongMs = 0;
static uint32_t wsLastRejectLogMs = 0;

static bool networkReady = false;
static uint8_t inputMask = 0;

static void clearInputMask(const char *reason) {
  inputMask = 0;

  if (emulatorReady) {
    gb.direct.joypad = 0xFF;
  }

  if (reason != nullptr) {
    Serial.printf("[INPUT] cleared (%s)\n", reason);
  }
}

static void setInputMask(uint8_t mask) {
  if (mask == inputMask) {
    return;
  }

  inputMask = mask;

  if (emulatorReady) {
    gb.direct.joypad = (uint8_t)~inputMask;
  }

#if WS_DEBUG_INPUT
  Serial.printf("[INPUT] mask 0x%02X\n", inputMask);
#endif
}

static bool wsSendFrame(uint8_t opcode, const uint8_t *payload, size_t len) {
  if (wsState != WS_CONNECTED || !wsClient.connected() || len > 125) {
    return false;
  }

  uint8_t header[2];
  header[0] = (uint8_t)(0x80 | (opcode & 0x0F));
  header[1] = (uint8_t)len;

  if (wsClient.write(header, 2) != 2) {
    return false;
  }

  if (len && wsClient.write(payload, len) != len) {
    return false;
  }

  return true;
}

static bool wsExtractHeader(const char *request, const char *name,
                            char *out, size_t outSize) {
  out[0] = '\0';

  const size_t nameLen = strlen(name);
  const char *line = request;

  while (line && *line) {
    const char *lineEnd = strstr(line, "\r\n");
    if (lineEnd == nullptr) {
      lineEnd = line + strlen(line);
    }

    if ((size_t)(lineEnd - line) >= nameLen &&
        line[nameLen] == ':' &&
        strncasecmp(line, name, nameLen) == 0) {

      const char *value = line + nameLen + 1;
      while (value < lineEnd && (*value == ' ' || *value == '\t')) {
        value++;
      }

      size_t n = 0;
      while (value < lineEnd && *value != '\r' && *value != '\n' &&
             n + 1 < outSize) {
        out[n++] = *value++;
      }

      out[n] = '\0';
      return n > 0;
    }

    if (*lineEnd == '\0') {
      break;
    }

    line = lineEnd + 2;
  }

  return false;
}

static void wsDisconnect(const char *reason, bool sendClose) {
  if (sendClose && wsState == WS_CONNECTED) {
    const uint8_t normalClose[2] = {0x03, 0xE8};
    wsSendFrame(0x08, normalClose, sizeof(normalClose));
  }

  wsClient.stop();
  wsState = WS_IDLE;
  wsHandshakeLen = 0;
  wsFrameLen = 0;

  Serial.printf("[WS] client disconnected (%s)\n",
                reason ? reason : "unknown");

  clearInputMask(reason);
}

static void wsCompleteHandshake() {
  char key[64];

  if (!wsExtractHeader(wsHandshakeBuf, "Sec-WebSocket-Key", key, sizeof(key))) {
    wsDisconnect("missing websocket key", false);
    return;
  }

  SHA1Builder sha;
  sha.begin();
  sha.add((const uint8_t *)key, strlen(key));
  sha.add(WS_GUID, sizeof(WS_GUID) - 1);
  sha.calculate();

  uint8_t digest[20];
  sha.getBytes(digest);

  String accept = base64::encode(digest, sizeof(digest));

  wsClient.print(F("HTTP/1.1 101 Switching Protocols\r\n"
                   "Upgrade: websocket\r\n"
                   "Connection: Upgrade\r\n"
                   "Sec-WebSocket-Accept: "));
  wsClient.print(accept);
  wsClient.print(F("\r\n\r\n"));

  wsState = WS_CONNECTED;
  wsHandshakeLen = 0;
  wsFrameLen = 0;
  wsLastPingMs = millis();
  wsLastPongMs = millis();

  clearInputMask("new controller connected");

  Serial.print("[WS] client connected: ");
  Serial.println(wsClient.remoteIP());
}

static int wsHexNibble(uint8_t c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

static void wsHandleFrame(uint8_t opcode, const uint8_t *payload, size_t len) {
  switch (opcode) {
    case 0x02:  // Binary control packet: one byte pressed-button mask.
      if (len >= 1) {
        setInputMask(payload[0]);
      }
      break;

    case 0x01:  // Optional debug text packet: two hex digits.
      if (len == 2) {
        int hi = wsHexNibble(payload[0]);
        int lo = wsHexNibble(payload[1]);
        if (hi >= 0 && lo >= 0) {
          setInputMask((uint8_t)((hi << 4) | lo));
        }
      }
      break;

    case 0x08:  // Close
      wsDisconnect("client closed connection", true);
      break;

    case 0x09:  // Ping
      wsSendFrame(0x0A, payload, len);
      break;

    case 0x0A:  // Pong
      wsLastPongMs = millis();
      break;

    default:
      break;
  }
}

static bool wsParseOneFrame() {
  if (wsFrameLen < 2) {
    return false;
  }

  const uint8_t b0 = wsFrameBuf[0];
  const uint8_t b1 = wsFrameBuf[1];
  const bool fin = (b0 & 0x80) != 0;
  const uint8_t opcode = b0 & 0x0F;
  const bool masked = (b1 & 0x80) != 0;
  uint32_t len = b1 & 0x7F;
  size_t pos = 2;

  if (len == 126) {
    if (wsFrameLen < 4) {
      return false;
    }
    len = ((uint32_t)wsFrameBuf[2] << 8) | wsFrameBuf[3];
    pos = 4;
  } else if (len == 127) {
    wsDisconnect("64-bit websocket frame rejected", true);
    return false;
  }

  if (!masked) {
    wsDisconnect("unmasked client frame", true);
    return false;
  }

  if (wsFrameLen < pos + 4) {
    return false;
  }

  const uint8_t maskKey[4] = {
    wsFrameBuf[pos + 0],
    wsFrameBuf[pos + 1],
    wsFrameBuf[pos + 2],
    wsFrameBuf[pos + 3]
  };
  pos += 4;

  if (len > WS_MAX_FRAME) {
    wsDisconnect("websocket frame too large", true);
    return false;
  }

  if (wsFrameLen < pos + len) {
    return false;
  }

  uint8_t payload[WS_MAX_FRAME];
  for (uint32_t i = 0; i < len; i++) {
    payload[i] = wsFrameBuf[pos + i] ^ maskKey[i & 3];
  }

  const size_t consumed = pos + len;
  memmove(wsFrameBuf, wsFrameBuf + consumed, wsFrameLen - consumed);
  wsFrameLen -= consumed;

  if (!fin || opcode == 0x00) {
    wsDisconnect("fragmented websocket frames unsupported", true);
    return false;
  }

  wsHandleFrame(opcode, payload, len);

  return wsState == WS_CONNECTED && wsFrameLen >= 2;
}

static void serviceWebSocket() {
  if (!networkReady) {
    return;
  }

  if (wsServer.hasClient()) {
    WiFiClient incoming = wsServer.accept();

    if (incoming) {
      if (wsState != WS_IDLE) {
        incoming.stop();

        if (millis() - wsLastRejectLogMs >= 5000) {
          wsLastRejectLogMs = millis();
          Serial.println("[WS] extra client rejected (single controller policy)");
        }
      } else {
        incoming.setNoDelay(true);
        wsClient = incoming;
        wsState = WS_HANDSHAKING;
        wsHandshakeLen = 0;
        wsHandshakeStartMs = millis();
        Serial.println("[WS] client TCP connected, waiting for handshake");
      }
    }
  }

  if (wsState == WS_HANDSHAKING) {
    while (wsClient.available() > 0 &&
           wsHandshakeLen < sizeof(wsHandshakeBuf) - 1) {
      int ch = wsClient.read();
      if (ch < 0) {
        break;
      }

      wsHandshakeBuf[wsHandshakeLen++] = (char)ch;

      if (wsHandshakeLen >= 4 &&
          memcmp(wsHandshakeBuf + wsHandshakeLen - 4, "\r\n\r\n", 4) == 0) {
        break;
      }
    }

    wsHandshakeBuf[wsHandshakeLen] = '\0';

    if (wsHandshakeLen >= 4 &&
        memcmp(wsHandshakeBuf + wsHandshakeLen - 4, "\r\n\r\n", 4) == 0) {
      wsCompleteHandshake();
    } else if (!wsClient.connected() ||
               millis() - wsHandshakeStartMs > 3000) {
      wsDisconnect("websocket handshake timeout", false);
    }

    return;
  }

  if (wsState != WS_CONNECTED) {
    return;
  }

  if (!wsClient.connected()) {
    wsDisconnect("TCP connection closed", false);
    return;
  }

  const uint32_t now = millis();

  if (now - wsLastPingMs >= 15000) {
    wsSendFrame(0x09, nullptr, 0);
    wsLastPingMs = now;

    if (now - wsLastPongMs > 45000) {
      wsDisconnect("websocket heartbeat timeout", true);
      return;
    }
  }

  // Read a bounded amount per emulated frame so networking cannot starve
  // the emulator loop.
  int budget = 96;
  while (budget-- > 0 && wsClient.available() > 0) {
    int ch = wsClient.read();
    if (ch < 0) {
      break;
    }

    if (wsFrameLen >= sizeof(wsFrameBuf)) {
      wsDisconnect("websocket receive overflow", true);
      return;
    }

    wsFrameBuf[wsFrameLen++] = (uint8_t)ch;
  }

  while (wsState == WS_CONNECTED && wsParseOneFrame()) {
    // Consume all complete frames currently buffered.
  }
}

static void serviceNetwork() {
  if (!networkReady) {
    return;
  }

  httpServer.handleClient();
  serviceWebSocket();
}

static void logMac(const uint8_t *mac) {
  Serial.printf("%02X:%02X:%02X:%02X:%02X:%02X",
                mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

static void onWiFiEvent(WiFiEvent_t event, WiFiEventInfo_t info) {
  switch (event) {
    case ARDUINO_EVENT_WIFI_AP_START:
      Serial.println("[WiFi] event: AP started");
      break;

    case ARDUINO_EVENT_WIFI_AP_STOP:
      Serial.println("[WiFi] event: AP stopped");
      break;

    case ARDUINO_EVENT_WIFI_AP_STACONNECTED:
      Serial.print("[WiFi] event: station connected ");
      logMac(info.wifi_ap_staconnected.mac);
      Serial.println();
      break;

    case ARDUINO_EVENT_WIFI_AP_STADISCONNECTED:
      Serial.print("[WiFi] event: station disconnected ");
      logMac(info.wifi_ap_stadisconnected.mac);
      Serial.printf(" reason=%u\n",
                    (unsigned)info.wifi_ap_stadisconnected.reason);
      break;

    case ARDUINO_EVENT_WIFI_AP_STAIPASSIGNED:
      Serial.println("[WiFi] event: station got IP");
      break;

    default:
      break;
  }
}

static void setupNetwork() {
  const size_t freeBeforeWifi = ESP.getFreeHeap();
  const size_t internalBeforeWifi =
    heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  const size_t largestBeforeWifi =
    heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);

  Serial.printf("[WiFi] AP starting (free heap %lu, internal %lu, "
                "largest internal %lu)...\n",
                (unsigned long)freeBeforeWifi,
                (unsigned long)internalBeforeWifi,
                (unsigned long)largestBeforeWifi);

  // Never risk the emulator's heap for the optional controller link.
  if (freeBeforeWifi < 50000) {
    Serial.println("[WiFi] skipped: not enough free heap; emulator continues");
    return;
  }

  WiFi.persistent(false);
  WiFi.onEvent(onWiFiEvent);

  if (!WiFi.mode(WIFI_AP)) {
    Serial.println("[WiFi] mode(WIFI_AP) FAILED; emulator continues without controller");
    return;
  }

  IPAddress localIp(192, 168, 4, 1);
  IPAddress gateway(192, 168, 4, 1);
  IPAddress subnet(255, 255, 255, 0);

  if (!WiFi.softAPConfig(localIp, gateway, subnet)) {
    Serial.println("[WiFi] softAPConfig failed; using default AP settings");
  }

#if WIFI_AP_OPEN
  const bool apStarted = WiFi.softAP(WIFI_AP_SSID, (const char *)NULL, 1, 0, 4);
#else
  const bool apStarted = WiFi.softAP(WIFI_AP_SSID, WIFI_AP_PASSWORD, 1, 0, 4);
#endif

  if (!apStarted) {
    Serial.println("[WiFi] AP start FAILED; emulator continues without controller");
    return;
  }

  WiFi.setSleep(false);

  httpServer.on("/", HTTP_GET, []() {
    httpServer.sendHeader("Cache-Control",
                          "no-store, no-cache, must-revalidate, max-age=0");
    httpServer.sendHeader("Connection", "close");
    httpServer.send_P(200, "text/html", CONTROLLER_PAGE);
  });

  httpServer.onNotFound([]() {
    httpServer.send(404, "text/plain", "Not found");
  });

  httpServer.begin();
  wsServer.begin();
  wsServer.setNoDelay(true);

  networkReady = true;

  Serial.println("[WiFi] AP started");
  Serial.print("[WiFi] SSID: ");
  Serial.println(WIFI_AP_SSID);
#if WIFI_AP_OPEN
  Serial.println("[WiFi] Security: OPEN (no password)");
#else
  Serial.println("[WiFi] Security: WPA2-PSK");
#endif
  Serial.print("[WiFi] IP: ");
  Serial.println(WiFi.softAPIP());
  Serial.println("[WiFi] Controller URL: http://192.168.4.1");
  Serial.println("[WiFi] WebSocket URL: ws://192.168.4.1:81");
  Serial.println("[HTTP] server started on port 80");
  Serial.println("[WS] server started on port 81");
  Serial.printf("[WiFi] free heap after AP start: %lu (internal %lu, "
                "largest internal %lu)\n",
                (unsigned long)ESP.getFreeHeap(),
                (unsigned long)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
}

// ================= ROM STORAGE =================

static bool readRomSignature(uint8_t *signature) {
  if (!romFile.seek(ROM_SIGNATURE_OFFSET)) {
    return false;
  }

  return romFile.read(signature, ROM_SIGNATURE_LENGTH) ==
         ROM_SIGNATURE_LENGTH;
}

static bool romMetaMatches(const esp_partition_t *part,
                           const RomMeta &expected) {
  RomMeta current;

  if (esp_partition_read(part, ROM_META_OFFSET, &current,
                         sizeof(current)) != ESP_OK) {
    return false;
  }

  if (current.magic != expected.magic ||
      current.romSize != expected.romSize) {
    return false;
  }

  return memcmp(current.signature, expected.signature,
                ROM_SIGNATURE_LENGTH) == 0;
}

static bool copyRomToPartition(const esp_partition_t *part, uint32_t size) {
  const uint32_t eraseLength =
    (ROM_DATA_OFFSET + size + 0xFFFU) & ~0xFFFU;

  if (esp_partition_erase_range(part, 0, eraseLength) != ESP_OK) {
    Serial.println("ROM partition erase FAILED!");
    return false;
  }

  if (!romFile.seek(0)) {
    return false;
  }

  uint8_t buffer[ROM_COPY_CHUNK];
  uint32_t written = 0;

  while (written < size) {
    size_t want = size - written;

    if (want > sizeof(buffer)) {
      want = sizeof(buffer);
    }

    size_t got = romFile.read(buffer, want);

    if (got == 0) {
      Serial.println("ROM read FAILED during copy!");
      return false;
    }

    if (esp_partition_write(part, ROM_DATA_OFFSET + written,
                            buffer, got) != ESP_OK) {
      Serial.println("ROM partition write FAILED!");
      return false;
    }

    written += got;
  }

  return true;
}

bool initRomStorage() {
  const esp_partition_t *part = esp_partition_find_first(
    ESP_PARTITION_TYPE_DATA,
    ESP_PARTITION_SUBTYPE_ANY,
    GAME_PARTITION_LABEL
  );

  if (part == nullptr) {
    Serial.println("ROM partition 'game' not found! Check partitions.csv");
    return false;
  }

  RomMeta meta;
  bool haveFlashRom = false;

  // Preferred path: the ROM was written straight into the raw partition by
  // tools/flash_rom.py. Validate its metadata and signature before mapping.
  if (esp_partition_read(part, ROM_META_OFFSET, &meta,
                         sizeof(meta)) == ESP_OK &&
      meta.magic == ROM_META_MAGIC &&
      meta.romSize > 0 &&
      (uint64_t)ROM_DATA_OFFSET + meta.romSize <= part->size) {

    uint8_t flashSignature[ROM_SIGNATURE_LENGTH];

    if (esp_partition_read(part, ROM_DATA_OFFSET + ROM_SIGNATURE_OFFSET,
                           flashSignature, ROM_SIGNATURE_LENGTH) == ESP_OK &&
        memcmp(flashSignature, meta.signature,
               ROM_SIGNATURE_LENGTH) == 0) {
      haveFlashRom = true;
    }
  }

  if (haveFlashRom) {
    romSize = meta.romSize;
    romBankCount = (romSize + ROM_BANK_SIZE - 1) / ROM_BANK_SIZE;
    memcpy(romSignature, meta.signature, ROM_SIGNATURE_LENGTH);

    Serial.printf(
      "ROM found in flash: %lu bytes (%lu banks)\n",
      (unsigned long)romSize,
      (unsigned long)romBankCount
    );
  } else {
    // Fallback: copy /game.gb from SPIFFS into the raw partition.
    romFile = SPIFFS.open("/game.gb", "r");

    if (!romFile) {
      Serial.println("ROM not found.");
      Serial.println("Flash one with:");
      Serial.println("  python tools/flash_rom.py --port <PORT> game.gb");
      return false;
    }

    romSize = romFile.size();
    romBankCount = (romSize + ROM_BANK_SIZE - 1) / ROM_BANK_SIZE;

    Serial.printf(
      "ROM size: %lu bytes (%lu banks)\n",
      (unsigned long)romSize,
      (unsigned long)romBankCount
    );

    if (romBankCount == 0 ||
        romBankCount > MAX_ROM_BANKS ||
        (uint64_t)ROM_DATA_OFFSET + romSize > part->size) {
      Serial.println("ROM does not fit in the 'game' partition!");
      romFile.close();
      return false;
    }

    memset(&meta, 0, sizeof(meta));
    meta.magic = ROM_META_MAGIC;
    meta.romSize = romSize;

    if (!readRomSignature(meta.signature)) {
      Serial.println("ROM signature read FAILED!");
      romFile.close();
      return false;
    }

    memcpy(romSignature, meta.signature, ROM_SIGNATURE_LENGTH);

    if (!romMetaMatches(part, meta)) {
      Serial.println("Copying ROM to memory-mapped partition (one time)...");

      uint32_t startMs = millis();

      if (!copyRomToPartition(part, romSize)) {
        romFile.close();
        return false;
      }

      if (esp_partition_write(part, ROM_META_OFFSET, &meta,
                              sizeof(meta)) != ESP_OK) {
        Serial.println("ROM metadata write FAILED!");
        romFile.close();
        return false;
      }

      Serial.printf("ROM copied in %lu ms\n",
                    (unsigned long)(millis() - startMs));
    } else {
      Serial.println("ROM partition already up to date.");
    }

    romFile.close();
  }

  const void *mapped = nullptr;
  esp_err_t err = esp_partition_mmap(
    part,
    ROM_DATA_OFFSET,
    romSize,
    ESP_PARTITION_MMAP_DATA,
    &mapped,
    &romMmapHandle
  );

  if (err != ESP_OK || mapped == nullptr) {
    Serial.printf("ROM mmap FAILED: 0x%x\n", err);
    return false;
  }

  romMapped = (const uint8_t *)mapped;

  Serial.printf("ROM mapped at %p (%lu bytes)\n",
                romMapped, (unsigned long)romSize);

  return true;
}

// ================= ROM READ CALLBACK =================

uint8_t romRead(struct gb_s *gb,
                 const uint_fast32_t address) {

  stats.romReads++;

  // Peanut-GB passes a flattened physical ROM offset here.
  if (address >= romSize) {
    return 0xFF;
  }

  return romMapped[address];
}

// ================= CART RAM PERSISTENCE =================

static uint32_t cartSaveSize() {
  size_t size = 0;

  if (gb_get_save_size_s(&gb, &size) != 0) {
    return 0;
  }

  if (size > sizeof(cartRAM)) {
    size = sizeof(cartRAM);
  }

  return (uint32_t)size;
}

static void cartSavePath(char *buffer, size_t bufferSize) {
  uint32_t hash = 2166136261UL;  // FNV-1a over the ROM signature.

  for (size_t i = 0; i < ROM_SIGNATURE_LENGTH; i++) {
    hash ^= romSignature[i];
    hash *= 16777619UL;
  }

  snprintf(buffer, bufferSize, CART_SAVE_PREFIX "%08lX" CART_SAVE_SUFFIX,
           (unsigned long)hash);
}

static bool cartSaveLoaded = false;

static void loadCartRAM() {
  cartSaveLoaded = false;

  const uint32_t saveSize = cartSaveSize();

  if (saveSize == 0) {
    Serial.println("[SAVE] cartridge has no RAM; nothing to load");
    return;
  }

  char savePath[32];
  cartSavePath(savePath, sizeof(savePath));

  File file = SPIFFS.open(savePath, "r");

  if (!file) {
    Serial.printf("[SAVE] no save file for this ROM (%s); starting fresh\n",
                  savePath);
    return;
  }

  CartSaveHeader header;
  const size_t headerRead = file.read((uint8_t *)&header, sizeof(header));

  if (headerRead != sizeof(header) ||
      header.magic != CART_SAVE_MAGIC ||
      header.version != CART_SAVE_VERSION ||
      header.dataSize != saveSize ||
      memcmp(header.romSignature, romSignature,
             ROM_SIGNATURE_LENGTH) != 0) {
    Serial.println("[SAVE] save file invalid or for another ROM; ignored");
    file.close();
    return;
  }

  const size_t dataRead = file.read(cartRAM, saveSize);
  file.close();

  cartSaveLoaded = dataRead == saveSize;

  Serial.printf("[SAVE] loaded %u of %u bytes\n",
                (unsigned)dataRead,
                (unsigned)saveSize);
}

// SPIFFS does not reclaim deleted pages until free space runs low. Removing
// the old /game.gb can leave hundreds of KB of dead pages, making every save
// write trigger a long garbage-collection pause. Compact once when the
// allocated space is much larger than the files that actually exist, keeping
// the current ROM's save in RAM and restoring it afterwards.
static void compactSpiffsIfNeeded() {
  size_t fileBytes = 0;
  int otherSaves = 0;

  char currentPath[32];
  cartSavePath(currentPath, sizeof(currentPath));
  const char *currentName =
    currentPath[0] == '/' ? currentPath + 1 : currentPath;

  {
    File dir = SPIFFS.open("/");
    File entry = dir.openNextFile();

    while (entry) {
      const char *name = entry.name();
      const char *base = name[0] == '/' ? name + 1 : name;
      const size_t len = strlen(base);

      // Do not wipe saves that belong to other ROMs.
      if (len > 4 &&
          strcasecmp(base + len - 4, ".sav") == 0 &&
          strcmp(base, currentName) != 0 &&
          strcmp(base, "save.sav") != 0) {
        otherSaves++;
      }

      fileBytes += entry.size();
      entry = dir.openNextFile();
    }

    dir.close();
  }

  const size_t used = SPIFFS.usedBytes();

  if (used <= fileBytes + (128UL * 1024UL)) {
    return;
  }

  if (otherSaves > 0) {
    Serial.printf("[SPIFFS] compaction skipped: %d other save(s)\n",
                  otherSaves);
    return;
  }

  Serial.printf("[SPIFFS] compacting: used %lu, files %lu\n",
                (unsigned long)used,
                (unsigned long)fileBytes);

  SPIFFS.end();

  if (!SPIFFS.format()) {
    Serial.println("[SPIFFS] format FAILED");
    SPIFFS.begin(false);
    return;
  }

  if (!SPIFFS.begin(false)) {
    Serial.println("[SPIFFS] remount FAILED");
    return;
  }

  Serial.printf("[SPIFFS] compacted: used %lu / %lu\n",
                (unsigned long)SPIFFS.usedBytes(),
                (unsigned long)SPIFFS.totalBytes());

  if (!cartSaveLoaded) {
    return;
  }

  const uint32_t saveSize = cartSaveSize();

  if (saveSize == 0) {
    return;
  }

  CartSaveHeader header;
  memset(&header, 0, sizeof(header));
  header.magic = CART_SAVE_MAGIC;
  header.version = CART_SAVE_VERSION;
  memcpy(header.romSignature, romSignature, ROM_SIGNATURE_LENGTH);
  header.dataSize = saveSize;

  char savePath[32];
  cartSavePath(savePath, sizeof(savePath));

  File file = SPIFFS.open(savePath, "w");

  if (!file) {
    Serial.println("[SPIFFS] save restore FAILED (open)");
    return;
  }

  const size_t headerWritten =
    file.write((const uint8_t *)&header, sizeof(header));
  const size_t dataWritten = file.write(cartRAM, saveSize);
  file.close();

  Serial.printf("[SPIFFS] save restored: %u + %u bytes\n",
                (unsigned)headerWritten,
                (unsigned)dataWritten);
}

static void abortCartSave(const char *reason) {
  if (cartSaveFile) {
    cartSaveFile.close();
  }

  SPIFFS.remove(CART_SAVE_TEMP_PATH);

  cartSaveState = CART_SAVE_BACKOFF;
  cartRetryAfterMs = millis() + CART_SAVE_RETRY_MS;

  Serial.printf("[SAVE] %s failed; retry in %u s\n",
                reason,
                (unsigned)(CART_SAVE_RETRY_MS / 1000));
}

static bool beginCartSave() {
  const uint32_t saveSize = cartSaveSize();

  if (saveSize == 0) {
    cartDirty = false;
    return false;
  }

  CartSaveHeader header;
  memset(&header, 0, sizeof(header));
  header.magic = CART_SAVE_MAGIC;
  header.version = CART_SAVE_VERSION;
  memcpy(header.romSignature, romSignature, ROM_SIGNATURE_LENGTH);
  header.dataSize = saveSize;

  cartSavePath(cartSavePathBuf, sizeof(cartSavePathBuf));

  cartSaveFile = SPIFFS.open(CART_SAVE_TEMP_PATH, "w");

  if (!cartSaveFile) {
    abortCartSave("open");
    return false;
  }

  if (cartSaveFile.write((const uint8_t *)&header,
                         sizeof(header)) != sizeof(header)) {
    abortCartSave("header write");
    return false;
  }

  cartSaveOffset = 0;
  cartSaveTotal = saveSize;
  cartSaveSeq = cartWriteSeq;
  cartSaveStartMs = millis();
  cartSaveState = CART_SAVE_WRITING;

  return true;
}

// Write the save in small chunks across frames so a 32 KB save does not
// freeze the game. The previous save stays intact until the final commit.
static void serviceSave() {
  switch (cartSaveState) {
    case CART_SAVE_IDLE:
      if (!cartDirty) {
        return;
      }

      if ((uint32_t)(millis() - cartLastWriteMs) < CART_SAVE_DEBOUNCE_MS) {
        return;
      }

      if ((int32_t)(millis() - cartRetryAfterMs) < 0) {
        return;
      }

      beginCartSave();
      return;

    case CART_SAVE_WRITING: {
      const uint32_t remaining = cartSaveTotal - cartSaveOffset;
      const size_t chunk = remaining > CART_SAVE_CHUNK_BYTES
        ? CART_SAVE_CHUNK_BYTES
        : (size_t)remaining;

      if (cartSaveFile.write(cartRAM + cartSaveOffset, chunk) != chunk) {
        abortCartSave("data write");
        return;
      }

      cartSaveOffset += chunk;

      if (cartSaveOffset >= cartSaveTotal) {
        cartSaveFile.close();
        cartSaveState = CART_SAVE_COMMIT;
      }

      return;
    }

    case CART_SAVE_COMMIT:
      SPIFFS.remove(cartSavePathBuf);

      if (!SPIFFS.rename(CART_SAVE_TEMP_PATH, cartSavePathBuf)) {
        abortCartSave("rename");
        return;
      }

      cartSaveState = CART_SAVE_IDLE;
      cartLastFlushMs = millis();

      // Only clear dirty if the game has not written more SRAM meanwhile.
      if (cartWriteSeq == cartSaveSeq) {
        cartDirty = false;
      }

      Serial.printf("[SAVE] wrote %u bytes to %s in %lu ms\n",
                    (unsigned)cartSaveTotal,
                    cartSavePathBuf,
                    (unsigned long)(cartLastFlushMs - cartSaveStartMs));
      return;

    case CART_SAVE_BACKOFF:
      if ((int32_t)(millis() - cartRetryAfterMs) >= 0) {
        cartSaveState = CART_SAVE_IDLE;
      }
      return;
  }
}

// ================= CARTRIDGE RAM =================

uint8_t cartRAMRead(struct gb_s *gb,
                    const uint_fast32_t address) {

  if (address >= sizeof(cartRAM)) {
    return 0xFF;
  }

  return cartRAM[address];
}

void cartRAMWrite(struct gb_s *gb,
                  const uint_fast32_t address,
                  const uint8_t value) {

  if (address >= sizeof(cartRAM)) {
    return;
  }

  if (cartRAM[address] == value) {
    return;
  }

  cartRAM[address] = value;
  cartDirty = true;
  cartWriteSeq++;
  cartLastWriteMs = millis();
}

// ================= ERROR CALLBACK =================

void gbError(struct gb_s *gb,
             const enum gb_error_e error,
             const uint16_t address) {

  Serial.printf(
    "Peanut-GB ERROR: %d at address 0x%04X\n",
    error,
    address
  );
}

// ================= LCD CALLBACK =================

void drawGameBoyLine(struct gb_s *gb,
                     const uint8_t *pixels,
                     const uint_fast8_t line) {

  // Only the middle 128 of the 144 GB scanlines fit the display.
  if (line < GB_CROP_TOP ||
      line >= (GB_CROP_TOP + TFT_HEIGHT)) {
    return;
  }

  uint32_t renderStartUs = micros();

  // Peanut-GB stores the final 2-bit shade in bits 1:0.
  for (int i = 0; i < GB_SCREEN_WIDTH; i++) {
    scanlineBuffer[i] = gbPalette[pixels[i] & 0x03];
  }

  // The address window was opened once per frame in loop(). This appends
  // exactly one 160-pixel row to the ST7735 GRAM. The ESP32 SPI driver
  // performs the 16-bit little-to-big-endian swap internally.
  tft.writePixels(scanlineBuffer, GB_SCREEN_WIDTH);

  stats.renderTimeUs += micros() - renderStartUs;
}

// ================= REPORTING =================

void reportStats() {

  uint32_t now = millis();
  uint32_t elapsedMs = now - reportStartMs;

  if (elapsedMs == 0) {
    return;
  }

  double elapsedSeconds = elapsedMs / 1000.0;
  double fps = frameCount / elapsedSeconds;

  uint64_t avgFrameUs = frameCount
    ? stats.totalFrameUs / frameCount
    : 0;

  uint64_t avgRenderUs = frameCount
    ? stats.renderTimeUs / frameCount
    : 0;

  double renderPercent = stats.totalFrameUs
    ? 100.0 * (double)stats.renderTimeUs / (double)stats.totalFrameUs
    : 0.0;

  Serial.printf(
    "FPS %.2f | frames %lu | avg frame %llu us | render %llu us (%.1f%%) | "
    "heap %lu (min %lu, largest %lu)\n",
    fps,
    (unsigned long)frameCount,
    (unsigned long long)avgFrameUs,
    (unsigned long long)avgRenderUs,
    renderPercent,
    (unsigned long)ESP.getFreeHeap(),
    (unsigned long)ESP.getMinFreeHeap(),
    (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT)
  );

  Serial.printf(
    "  ROM: mmap %lu bytes | reads %lu\n",
    (unsigned long)romSize,
    (unsigned long)stats.romReads
  );

  const char *saveStateName =
    cartSaveState == CART_SAVE_WRITING ? "writing" :
    cartSaveState == CART_SAVE_COMMIT  ? "commit"  :
    cartSaveState == CART_SAVE_BACKOFF ? "retry"   : "idle";

  Serial.printf(
    "  SAVE: %u bytes | dirty %s | %s | last flush %lus ago\n",
    (unsigned)cartSaveSize(),
    cartDirty ? "yes" : "no",
    saveStateName,
    (unsigned long)((millis() - cartLastFlushMs) / 1000UL)
  );

  Serial.printf(
    "  NET: AP %s | stations %u | WS %s | input 0x%02X\n",
    networkReady ? "up" : "off",
    networkReady ? WiFi.softAPgetStationNum() : 0,
    wsState == WS_CONNECTED ? "connected" :
      (wsState == WS_HANDSHAKING ? "handshake" : "idle"),
    inputMask
  );

  // Reset diagnostics for the next interval
  frameCount = 0;
  memset(&stats, 0, sizeof(stats));
  reportStartMs = now;
}

// ================= SETUP =================

void setup() {

  Serial.begin(115200);
  delay(1000);

  Serial.println();
  Serial.println("==============================");
  Serial.println("ESP32-DMG ROM MMAP V4");
  Serial.println("==============================");

  // TFT initialization
  SPI.begin(TFT_SCLK, -1, TFT_MOSI, TFT_CS);

  tft.initR(INITR_BLACKTAB);
  tft.setRotation(1);
  tft.fillScreen(ST77XX_BLACK);

  Serial.println("TFT initialized.");

  // Mount SPIFFS; format only if it has never been initialized (first boot
  // after a full-chip flash). Existing saves are preserved on normal boots.
  if (!SPIFFS.begin(false)) {
    Serial.println("SPIFFS mount failed; formatting partition...");
    if (!SPIFFS.begin(true)) {
      Serial.println("SPIFFS format FAILED!");
      return;
    }
  }

  Serial.println("SPIFFS mounted.");
  Serial.printf("SPIFFS: %lu used / %lu total bytes\n",
                (unsigned long)SPIFFS.usedBytes(),
                (unsigned long)SPIFFS.totalBytes());

  if (!initRomStorage()) {
    Serial.println("ROM storage initialization FAILED!");
    return;
  }

  // The ROM is now memory-mapped from the raw 'game' partition. Reclaim the
  // ~1 MB SPIFFS copy so save writes are fast and do not trigger SPIFFS GC.
  if (SPIFFS.remove("/game.gb")) {
    Serial.println("[SAVE] removed /game.gb from SPIFFS to free space");
  }

  if (SPIFFS.remove("/save.sav")) {
    Serial.println("[SAVE] removed legacy /save.sav");
  }

  SPIFFS.remove(CART_SAVE_TEMP_PATH);

  // Initialize Peanut-GB
  Serial.println("Initializing Peanut-GB...");

  auto initResult = gb_init(
    &gb,
    romRead,
    cartRAMRead,
    cartRAMWrite,
    gbError,
    NULL
  );

  if (initResult != GB_INIT_NO_ERROR) {
    Serial.printf("GB initialization failed: %d\n", initResult);
    return;
  }

  Serial.println("Peanut-GB initialized successfully.");

  char romTitle[17];
  gb_get_rom_name(&gb, romTitle);
  Serial.printf("ROM title: %s\n", romTitle);

  loadCartRAM();
  compactSpiffsIfNeeded();
  cartLastFlushMs = millis();

  gb_init_lcd(&gb, drawGameBoyLine);

  Serial.println("LCD callback configured.");

  emulatorReady = true;

  // Wi-Fi failure is non-fatal: the emulator continues without a controller.
  setupNetwork();

  Serial.println("Benchmark starting...");

  memset(&stats, 0, sizeof(stats));

  reportStartMs = millis();
}

// ================= MAIN LOOP =================

void loop() {

  if (!emulatorReady) {
    delay(1000);
    return;
  }

  // Service HTTP and WebSocket without blocking; then apply the latest
  // controller state before the emulator samples JOYP for this frame.
  serviceNetwork();
  gb.direct.joypad = (uint8_t)~inputMask;

  uint32_t frameStartUs = micros();

  // Open the full-screen GRAM window once. The LCD callback then appends
  // exactly 128 rows (GB lines 8..135) in order, with no per-line window
  // commands and no per-line SPI transaction.
  tft.startWrite();
  tft.setAddrWindow(0, 0, TFT_WIDTH, TFT_HEIGHT);

  // Run one emulated Game Boy frame
  gb_run_frame(&gb);

  tft.endWrite();

  // Mirror the game's own SRAM save to flash once its writes settle.
  serviceSave();

  stats.totalFrameUs += micros() - frameStartUs;

  frameCount++;

  // Report every 3 seconds
  if (millis() - reportStartMs >= 3000) {
    reportStats();
  }
}
