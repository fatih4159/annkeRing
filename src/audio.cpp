// =============================================================================
//  audio.cpp  -  I2S Ausgabe + ES8311-Codec + harmonische Klingel
// =============================================================================
//
//  Audio-Pfad:  loop() -> playChime() -> PCM-Synthese -> i2s_channel_write()
//               -> (ES8311 DAC | MAX98357A) -> Lautsprecher
//
//  Die Klingel ist ein additiv synthetisiertes "Ding-Dong" mit Glocken-
//  Obertoenen (Partials) und exponentiellem Decay -> weich/harmonisch.
//
//  ES8311-HINWEIS: Die Register-Sequenz unten ist eine generische ES8311-
//  Inbetriebnahme (MCLK = 256*fs, 16 bit, nur DAC). Wenn KEIN Ton kommt,
//  bitte gegen das ES8311-Arduino-Beispiel deines Boards abgleichen
//  (Reihenfolge/Clock-Divider sind die ueblichen Stolpersteine).
// =============================================================================
#include "audio.h"
#include "board_config.h"
#include <math.h>
#include <driver/i2s_std.h>

#if USE_ES8311
  #include <Wire.h>
#endif

static i2s_chan_handle_t s_tx = nullptr;
static volatile uint8_t  s_volume = 80;     // 0..100
static bool              s_audio_ok = false; // true wenn I2S + ES8311 bereit

// -----------------------------------------------------------------------------
//  ES8311 Minimal-Treiber (nur was fuer DAC-Ausgabe noetig ist)
// -----------------------------------------------------------------------------
#if USE_ES8311
static bool es8311_w(uint8_t reg, uint8_t val) {
  Wire.beginTransmission(ES8311_I2C_ADDR);
  Wire.write(reg);
  Wire.write(val);
  return Wire.endTransmission() == 0;
}

static bool es8311_init() {
  Wire.begin(ES8311_I2C_SDA, ES8311_I2C_SCL, 400000);
  delay(10);

  bool ok = true;
  // --- Reset ---
  ok &= es8311_w(0x00, 0x1F); delay(20);
  ok &= es8311_w(0x00, 0x00);
  ok &= es8311_w(0x45, 0x00);

  // --- Clock Manager: MCLK von Pin, 256*fs, interne Teiler fuer 16 kHz ---
  ok &= es8311_w(0x01, 0x30);   // clkmgr: MCLK on, BCLK on
  ok &= es8311_w(0x02, 0x10);   // pre/post div (256fs Standard)
  ok &= es8311_w(0x03, 0x10);   // ADC FsMode/OSR
  ok &= es8311_w(0x16, 0x24);   // ADC OSR
  ok &= es8311_w(0x04, 0x10);   // DAC OSR
  ok &= es8311_w(0x05, 0x00);   // clk divider

  // --- System Power / Bias ---
  ok &= es8311_w(0x0B, 0x00);
  ok &= es8311_w(0x0C, 0x00);
  ok &= es8311_w(0x10, 0x1F);   // PGA/analog bias
  ok &= es8311_w(0x11, 0x7F);   // DAC analog
  ok &= es8311_w(0x00, 0x80);   // power up, slave mode

  // --- Format: I2S, 16 bit ---
  ok &= es8311_w(0x09, 0x0C);   // SDP IN  - I2S, 16 bit
  ok &= es8311_w(0x0A, 0x0C);   // SDP OUT - I2S, 16 bit

  // --- DAC einschalten ---
  ok &= es8311_w(0x37, 0x08);   // DAC ramprate
  ok &= es8311_w(0x32, 0x00);   // DAC volume (wird in setVolume gesetzt)
  ok &= es8311_w(0x12, 0x00);   // DAC power up
  ok &= es8311_w(0x13, 0x10);   // enable output to HP/SPK driver
  ok &= es8311_w(0x0E, 0x02);   // system power
  ok &= es8311_w(0x0F, 0x44);   // analog/PGA on
  ok &= es8311_w(0x00, 0x80);   // run

  if (!ok) {
    Serial.println("[audio] ES8311: I2C-Schreibfehler -> Codec/Adresse/Pins pruefen");
  }
  return ok;
}

static void es8311_set_dac_volume(uint8_t vol /*0..100*/) {
  // ES8311 Reg 0x32: 0x00 = mute ... 0xFF ~ 0 dB (logisch linear genug fuer Klingel)
  uint8_t reg = (uint8_t)map(constrain((int)vol, 0, 100), 0, 100, 0x00, 0xFF);
  es8311_w(0x32, reg);
}
#endif // USE_ES8311

// -----------------------------------------------------------------------------
//  I2S Standard-Mode (TX, mono, 16 bit)
// -----------------------------------------------------------------------------
static bool i2s_setup() {
  i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
  esp_err_t err;

  err = i2s_new_channel(&chan_cfg, &s_tx, nullptr);
  if (err != ESP_OK) { Serial.printf("[audio] i2s_new_channel: %d\n", err); return false; }

  i2s_std_config_t std_cfg = {
    .clk_cfg  = {
        .sample_rate_hz = AUDIO_SAMPLE_RATE,
        .clk_src = I2S_CLK_SRC_DEFAULT,
        .ext_clk_freq_hz = 0,
        .mclk_multiple = I2S_MCLK_MULTIPLE_256,
    },
    .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,
                                                    I2S_SLOT_MODE_MONO),
    .gpio_cfg = {
#if USE_ES8311
      .mclk = (gpio_num_t)I2S_MCLK_PIN,
#else
      .mclk = I2S_GPIO_UNUSED,
#endif
      .bclk = (gpio_num_t)I2S_BCLK_PIN,
      .ws   = (gpio_num_t)I2S_WS_PIN,
      .dout = (gpio_num_t)I2S_DOUT_PIN,
      .din  = I2S_GPIO_UNUSED,
      .invert_flags = { .mclk_inv = false, .bclk_inv = false, .ws_inv = false },
    },
  };

  err = i2s_channel_init_std_mode(s_tx, &std_cfg);
  if (err != ESP_OK) { Serial.printf("[audio] i2s init std: %d\n", err); return false; }
  err = i2s_channel_enable(s_tx);
  if (err != ESP_OK) { Serial.printf("[audio] i2s enable: %d\n", err); return false; }
  return true;
}

// -----------------------------------------------------------------------------
//  Public API
// -----------------------------------------------------------------------------
bool Audio::begin() {
  pinMode(AUDIO_PA_PIN, OUTPUT);
  digitalWrite(AUDIO_PA_PIN, !AUDIO_PA_ACTIVE);

  if (!i2s_setup()) {
    Serial.println("[audio] I2S init fehlgeschlagen");
    return false;
  }
  s_audio_ok = true;
#if USE_ES8311
  if (!es8311_init()) {
    Serial.println("[audio] ES8311 init fehlgeschlagen (laeuft evtl. trotzdem)");
  }
  es8311_set_dac_volume(s_volume);
#endif
  Serial.println("[audio] bereit");
  return true;
}

void Audio::setVolume(uint8_t vol) {
  s_volume = constrain((int)vol, 0, 100);
#if USE_ES8311
  if (s_audio_ok) es8311_set_dac_volume(s_volume);
#endif
}

// --- harmonische Glockennote: Grundton + Obertoene mit Decay -------------------
static inline float bell_sample(float t, float freq) {
  // Partials (Verhaeltnis, Amplitude, Decay 1/s) -> glockig & harmonisch
  static const float ratio[] = { 1.00f, 2.00f, 3.01f, 4.17f, 5.43f };
  static const float amp[]   = { 1.00f, 0.55f, 0.33f, 0.18f, 0.10f };
  static const float dec[]   = { 2.2f,  3.0f,  4.2f,  5.5f,  7.0f  };
  float s = 0.0f;
  for (int i = 0; i < 5; i++) {
    s += amp[i] * sinf(2.0f * (float)PI * freq * ratio[i] * t) * expf(-dec[i] * t);
  }
  // weicher Attack (5 ms)
  float attack = t < 0.005f ? (t / 0.005f) : 1.0f;
  return s * attack;
}

void Audio::playChime() {
  if (!s_tx) return;

  const int   sr       = AUDIO_SAMPLE_RATE;
  const float gain     = 0.28f * (s_volume / 100.0f);  // Headroom gegen Clipping
  // "Ding" (hoeher) dann "Dong" (tiefer) - klassische, angenehme Tuerklingel
  struct Note { float freq; float start; float len; } notes[] = {
    { 659.25f, 0.00f, 0.90f },   // E5
    { 523.25f, 0.45f, 1.05f },   // C5  (ueberlappend)
  };
  const float total = 1.55f;
  const int   N     = (int)(total * sr);

  // Lautsprecher an
  digitalWrite(AUDIO_PA_PIN, AUDIO_PA_ACTIVE);
  delay(2);

  const int CHUNK = 256;
  int16_t buf[CHUNK];
  size_t written;

  for (int i = 0; i < N; i += CHUNK) {
    int n = min(CHUNK, N - i);
    for (int k = 0; k < n; k++) {
      float t = (i + k) / (float)sr;
      float mix = 0.0f;
      for (auto &nt : notes) {
        if (t >= nt.start && t < nt.start + nt.len) {
          mix += bell_sample(t - nt.start, nt.freq);
        }
      }
      mix *= gain;
      if (mix >  1.0f) mix =  1.0f;
      if (mix < -1.0f) mix = -1.0f;
      buf[k] = (int16_t)(mix * 32767.0f);
    }
    i2s_channel_write(s_tx, buf, n * sizeof(int16_t), &written, portMAX_DELAY);
  }

  // kurze Stille ausschieben, dann PA aus (vermeidet Knacken)
  memset(buf, 0, sizeof(buf));
  for (int i = 0; i < 4; i++)
    i2s_channel_write(s_tx, buf, sizeof(buf), &written, portMAX_DELAY);

  digitalWrite(AUDIO_PA_PIN, !AUDIO_PA_ACTIVE);
}
