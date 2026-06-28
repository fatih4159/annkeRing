// =============================================================================
//  board_config.h  -  ZENTRALE Hardware-Konfiguration
//  SpotPear / DeepSeek XiaoZhi 1.28" Round LCD BOX (ESP32-S3 N16R8)
// =============================================================================
//
//  Pin-Quellen / Konfidenz:
//   [OK]      bestaetigt aus deiner eigenen Projekt-config.h (dieses Board)
//   [OK-FORUM]bestaetigt im SpotPear-Forum fuer GENAU diese 1.28-Box
//   [OK-BUS]  starke Ableitung: ES8311 haengt am selben I2C-Bus wie der Touch
//   [VERIFY]  NUR diese 3 I2S-Clock-Pins sind oeffentlich nicht dokumentiert
//             -> aus dem SpotPear-Schaltplan bzw. der "audio_out"/"es8311"-Demo
//                dieses Boards uebernehmen.
// =============================================================================
#pragma once
#include <Arduino.h>

// -----------------------------------------------------------------------------
//  AUDIO-BACKEND  (Box = ES8311). 0 = MAX98357A-Variante (kein Codec ueber I2C)
// -----------------------------------------------------------------------------
#define USE_ES8311        1

// -----------------------------------------------------------------------------
//  DISPLAY  (GC9A01, 240x240, 4-wire SPI)                          [OK]
// -----------------------------------------------------------------------------
#define DISP_SCK_PIN      4      // PIN_TFT_SCLK
#define DISP_MOSI_PIN     2      // PIN_TFT_MOSI
#define DISP_DC_PIN       47     // PIN_TFT_DC
#define DISP_CS_PIN       5      // PIN_TFT_CS
#define DISP_RST_PIN      38     // PIN_TFT_RESET
#define DISP_BL_PIN       42     // PIN_TFT_BL
#define DISP_BL_ACTIVE    LOW     // Backlight ist invertiert (LOW = an, HIGH = aus)
#define DISP_WIDTH        240
#define DISP_HEIGHT       240
#define DISP_ROTATION     0      // bei spiegelverkehrt: 0..3 testen

// -----------------------------------------------------------------------------
//  I2C-BUS  (Touch CST816 + ES8311 + IMU teilen sich den Bus)      [OK]/[OK-BUS]
// -----------------------------------------------------------------------------
#define I2C_SDA_PIN       11     // PIN_TP_SDA  (= ES8311 SDA)
#define I2C_SCL_PIN       7      // PIN_TP_SCL  (= ES8311 SCL)
// (Touch INT=12, Touch RST=6 - fuer die Klingel nicht benoetigt)

// ES8311 am gemeinsamen I2C-Bus
#define ES8311_I2C_SDA    I2C_SDA_PIN
#define ES8311_I2C_SCL    I2C_SCL_PIN
#define ES8311_I2C_ADDR   0x18              // [OK-FORUM]

// -----------------------------------------------------------------------------
//  AUDIO I2S
// -----------------------------------------------------------------------------
#define I2S_DOUT_PIN      10     // Daten ESP32 -> ES8311 DSDIN           [OK-FORUM]
#define AUDIO_PA_PIN      46     // Lautsprecher-/PA-Enable (HIGH = an)   [OK-FORUM]
#define AUDIO_PA_ACTIVE   HIGH

// --- die letzten 3 Unbekannten: aus Schaltplan/Demo eintragen --- [VERIFY]
#define I2S_MCLK_PIN      16     // [VERIFY]  Master Clock  (ES8311 MCLK)
#define I2S_BCLK_PIN      15     // [VERIFY]  Bit Clock     (ES8311 SCLK)
#define I2S_WS_PIN        8      // [VERIFY]  Word Select   (ES8311 LRCK)
// Hinweis: Das Forum-"Knistern" kam genau von falschem WS/MCLK -> diese drei
//          Pins wirklich aus dem Schaltplan nehmen, sonst rauscht/knackt es.

// -----------------------------------------------------------------------------
//  TASTER / SONSTIGES                                              [OK]
// -----------------------------------------------------------------------------
#define BOOT_BUTTON_PIN   0      // PIN_BOOT (GPIO0, Boot-/Strapping-Pin)
#define BATTERY_ADC_PIN   1      // PIN_BATTERY_ADC (optional, ungenutzt)

// -----------------------------------------------------------------------------
//  AUDIO-Parameter
// -----------------------------------------------------------------------------
#define AUDIO_SAMPLE_RATE 16000
#define AUDIO_MCLK_MULT   256    // MCLK = 256 * fs

// -----------------------------------------------------------------------------
//  ALLGEMEIN
// -----------------------------------------------------------------------------
#define DEVICE_NAME_PREFIX "Klingel"
#define WEBHOOK_PORT       80
#define MAX_TRIGGERS       16
#define NTP_TZ             "CET-1CEST,M3.5.0,M10.5.0/3"   // Europe/Berlin
#define NTP_SERVER1        "pool.ntp.org"
#define NTP_SERVER2        "time.cloudflare.com"
