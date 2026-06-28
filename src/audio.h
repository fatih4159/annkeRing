// =============================================================================
//  audio.h  -  I2S Ausgabe + ES8311 Init + Klingel-Synthese
// =============================================================================
#pragma once
#include <Arduino.h>

namespace Audio {
  // Initialisiert I2S (und ES8311, falls aktiviert). true = ok.
  bool begin();

  // Lautstaerke 0..100
  void setVolume(uint8_t vol);

  // Spielt das harmonische Klingelgeraeusch (blockierend, ~1.5 s).
  // NICHT aus Async-/BLE-Callbacks aufrufen -> nur aus loop().
  void playChime();
}
