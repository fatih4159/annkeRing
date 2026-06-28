// =============================================================================
//  main.cpp  -  XiaoZhi Doorbell
//
//  Funktionen:
//   * BLE-GATT Konfig-Server (WiFi-Daten, Hostname, optional statische IP)
//   * WiFi STA (DHCP oder statisch) + Hostname + mDNS + NTP
//   * Lokaler HTTP-Webhook  ->  Annke-DVR/Bridge triggert /trigger?token=...
//   * Bei Trigger: harmonische Klingel (ES8311) + Eintrag im Ringpuffer
//   * Letzte Notifications: ueber BLE (LOG-Char) UND HTTP (/api/triggers)
//   * Statusanzeige auf dem runden GC9A01-Display
// =============================================================================
#include <Arduino.h>
#include <WiFi.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <NimBLEDevice.h>
#include <ESPAsyncWebServer.h>
#include <Arduino_GFX_Library.h>
#include <time.h>

#include "board_config.h"
#include "audio.h"

// -----------------------------------------------------------------------------
//  BLE UUIDs  (custom 128-bit)
// -----------------------------------------------------------------------------
#define SVC_UUID    "f1d0e000-9b5e-4c1a-9f7a-2b3c4d5e6f70"
#define RX_UUID     "f1d0e001-9b5e-4c1a-9f7a-2b3c4d5e6f70"  // App -> Geraet (write)
#define STATUS_UUID "f1d0e002-9b5e-4c1a-9f7a-2b3c4d5e6f70"  // read + notify
#define LOG_UUID    "f1d0e003-9b5e-4c1a-9f7a-2b3c4d5e6f70"  // read + notify

// -----------------------------------------------------------------------------
//  Globale Objekte
// -----------------------------------------------------------------------------
Preferences      prefs;
AsyncWebServer   server(WEBHOOK_PORT);

NimBLECharacteristic *chStatus = nullptr;
NimBLECharacteristic *chLog    = nullptr;

Arduino_DataBus *bus = new Arduino_ESP32SPI(DISP_DC_PIN, DISP_CS_PIN,
                                            DISP_SCK_PIN, DISP_MOSI_PIN, GFX_NOT_DEFINED);
Arduino_GFX *gfx = new Arduino_GC9A01(bus, DISP_RST_PIN, DISP_ROTATION, true /*IPS*/);

// -----------------------------------------------------------------------------
//  Settings (im NVS persistent)
// -----------------------------------------------------------------------------
struct Settings {
  String ssid, pass, host, token;
  bool   useStatic = false;
  String ip, gw, mask, dns;
  uint8_t volume = 80;
} cfg;

static String randomToken(uint8_t len = 12) {
  const char *al = "abcdefghijklmnopqrstuvwxyz0123456789";
  String s;
  for (uint8_t i = 0; i < len; i++) s += al[esp_random() % 36];
  return s;
}

void loadSettings() {
  prefs.begin("doorbell", true);
  cfg.ssid      = prefs.getString("ssid", "");
  cfg.pass      = prefs.getString("pass", "");
  cfg.host      = prefs.getString("host", String(DEVICE_NAME_PREFIX));
  cfg.token     = prefs.getString("token", "");
  cfg.useStatic = prefs.getBool("static", false);
  cfg.ip        = prefs.getString("ip", "");
  cfg.gw        = prefs.getString("gw", "");
  cfg.mask      = prefs.getString("mask", "255.255.255.0");
  cfg.dns       = prefs.getString("dns", "");
  cfg.volume    = prefs.getUChar("vol", 80);
  prefs.end();
  if (cfg.token.isEmpty()) cfg.token = randomToken();
}

void saveSettings() {
  prefs.begin("doorbell", false);
  prefs.putString("ssid", cfg.ssid);
  prefs.putString("pass", cfg.pass);
  prefs.putString("host", cfg.host);
  prefs.putString("token", cfg.token);
  prefs.putBool("static", cfg.useStatic);
  prefs.putString("ip", cfg.ip);
  prefs.putString("gw", cfg.gw);
  prefs.putString("mask", cfg.mask);
  prefs.putString("dns", cfg.dns);
  prefs.putUChar("vol", cfg.volume);
  prefs.end();
}

// -----------------------------------------------------------------------------
//  Trigger-Ringpuffer (letzte Notifications)
// -----------------------------------------------------------------------------
struct Trigger { char ts[12]; char src[24]; char ev[20]; };
static Trigger     trigBuf[MAX_TRIGGERS];
static volatile int trigCount = 0;     // gesamt
static portMUX_TYPE trigMux = portMUX_INITIALIZER_UNLOCKED;

static void nowStamp(char *out, size_t n) {
  time_t t = time(nullptr);
  struct tm tm;
  if (t > 100000 && localtime_r(&t, &tm)) {
    strftime(out, n, "%H:%M:%S", &tm);
  } else {
    snprintf(out, n, "+%lus", millis() / 1000);   // Fallback: Uptime
  }
}

void addTrigger(const String &src, const String &ev) {
  portENTER_CRITICAL(&trigMux);
  int idx = trigCount % MAX_TRIGGERS;
  nowStamp(trigBuf[idx].ts, sizeof(trigBuf[idx].ts));
  strlcpy(trigBuf[idx].src, src.c_str(), sizeof(trigBuf[idx].src));
  strlcpy(trigBuf[idx].ev,  ev.c_str(),  sizeof(trigBuf[idx].ev));
  trigCount++;
  portEXIT_CRITICAL(&trigMux);
}

// JSON-Array der letzten Trigger (neueste zuerst)
String triggersJson(int maxItems = MAX_TRIGGERS) {
  JsonDocument doc;
  JsonArray arr = doc.to<JsonArray>();
  portENTER_CRITICAL(&trigMux);
  int total = trigCount;
  int count = min(min(total, MAX_TRIGGERS), maxItems);
  for (int i = 0; i < count; i++) {
    int idx = (total - 1 - i + MAX_TRIGGERS * 1000) % MAX_TRIGGERS;
    JsonObject o = arr.add<JsonObject>();
    o["t"]   = trigBuf[idx].ts;
    o["src"] = trigBuf[idx].src;
    o["ev"]  = trigBuf[idx].ev;
  }
  portEXIT_CRITICAL(&trigMux);
  String out; serializeJson(doc, out); return out;
}

// -----------------------------------------------------------------------------
//  Aktions-Flags (von BLE/Web-Callbacks gesetzt, in loop() abgearbeitet)
// -----------------------------------------------------------------------------
volatile bool fChime  = false;   // Klingel abspielen
volatile bool fSave   = false;   // Settings speichern + WiFi neu verbinden
volatile bool fReboot = false;
volatile bool fClear  = false;   // Log leeren

// -----------------------------------------------------------------------------
//  Status / Webhook-URL
// -----------------------------------------------------------------------------
String webhookUrl() {
  String hostPart = (WiFi.status() == WL_CONNECTED) ? WiFi.localIP().toString()
                                                    : cfg.host + ".local";
  return "http://" + hostPart + "/trigger?token=" + cfg.token;
}

String statusJson() {
  JsonDocument d;
  bool up = (WiFi.status() == WL_CONNECTED);
  d["state"] = up ? "online" : "offline";
  d["ssid"]  = cfg.ssid;
  d["ip"]    = up ? WiFi.localIP().toString() : "";
  d["host"]  = cfg.host;
  d["mdns"]  = cfg.host + ".local";
  d["port"]  = WEBHOOK_PORT;
  d["token"] = cfg.token;
  d["hook"]  = webhookUrl();
  d["rssi"]  = up ? WiFi.RSSI() : 0;
  d["vol"]   = cfg.volume;
  d["dhcp"]  = !cfg.useStatic;
  String out; serializeJson(d, out); return out;
}

void pushStatusToBle() {
  if (!chStatus) return;
  String s = statusJson();
  chStatus->setValue((uint8_t*)s.c_str(), s.length());
  chStatus->notify();
}
void pushLogToBle() {
  if (!chLog) return;
  String s = triggersJson(MAX_TRIGGERS);
  chLog->setValue((uint8_t*)s.c_str(), s.length());
  chLog->notify();
}

// -----------------------------------------------------------------------------
//  BLE: eingehende Kommandos (JSON)
// -----------------------------------------------------------------------------
class RxCallbacks : public NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic *c, NimBLEConnInfo &info) override {
    String v = String(c->getValue().c_str());
    JsonDocument doc;
    if (deserializeJson(doc, v)) return;     // ungueltiges JSON -> ignorieren
    String cmd = doc["cmd"] | "";

    if (cmd == "wifi") {
      cfg.ssid = String((const char*)(doc["ssid"] | ""));
      cfg.pass = String((const char*)(doc["pass"] | ""));
    } else if (cmd == "net") {
      cfg.host      = String((const char*)(doc["host"] | cfg.host.c_str()));
      cfg.useStatic = !(doc["dhcp"] | true);
      if (cfg.useStatic) {
        cfg.ip   = String((const char*)(doc["ip"]   | ""));
        cfg.gw   = String((const char*)(doc["gw"]   | ""));
        cfg.mask = String((const char*)(doc["mask"] | "255.255.255.0"));
        cfg.dns  = String((const char*)(doc["dns"]  | ""));
      }
    } else if (cmd == "vol") {
      cfg.volume = (uint8_t)(doc["v"] | 80);
      Audio::setVolume(cfg.volume);
    } else if (cmd == "save") {
      fSave = true;
    } else if (cmd == "reboot") {
      fReboot = true;
    } else if (cmd == "testchime") {
      fChime = true;
    } else if (cmd == "clearlog") {
      fClear = true;
    } else if (cmd == "newtoken") {
      cfg.token = randomToken();
      saveSettings();
      pushStatusToBle();
    }
  }
};

void setupBle() {
  String nm = String(DEVICE_NAME_PREFIX) + "-" +
              String((uint32_t)(ESP.getEfuseMac() & 0xFFFF), HEX);
  NimBLEDevice::init(std::string(nm.c_str()));
  NimBLEDevice::setMTU(247);
  NimBLEServer *srv = NimBLEDevice::createServer();
  NimBLEService *svc = srv->createService(SVC_UUID);

  NimBLECharacteristic *rx = svc->createCharacteristic(
      RX_UUID, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR);
  rx->setCallbacks(new RxCallbacks());

  chStatus = svc->createCharacteristic(
      STATUS_UUID, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY);
  chLog = svc->createCharacteristic(
      LOG_UUID, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY);

  { String s = statusJson();   chStatus->setValue((uint8_t*)s.c_str(), s.length()); }
  { String s = triggersJson(); chLog->setValue((uint8_t*)s.c_str(), s.length()); }

  NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
  adv->addServiceUUID(SVC_UUID);
  adv->setName(DEVICE_NAME_PREFIX);
  adv->start();
  Serial.println("[ble] Advertising aktiv");
}

// -----------------------------------------------------------------------------
//  WiFi
// -----------------------------------------------------------------------------
void connectWifi() {
  if (cfg.ssid.isEmpty()) {
    Serial.println("[wifi] keine SSID konfiguriert (bitte per BLE einrichten)");
    return;
  }
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setHostname(cfg.host.c_str());

  if (cfg.useStatic) {
    IPAddress ip, gw, mask, dns;
    if (ip.fromString(cfg.ip) && gw.fromString(cfg.gw) && mask.fromString(cfg.mask)) {
      if (!dns.fromString(cfg.dns)) dns = gw;
      WiFi.config(ip, gw, mask, dns);
      Serial.printf("[wifi] statische IP %s\n", cfg.ip.c_str());
    }
  } else {
    WiFi.config(INADDR_NONE, INADDR_NONE, INADDR_NONE);  // DHCP erzwingen
  }

  Serial.printf("[wifi] verbinde mit '%s' ...\n", cfg.ssid.c_str());
  WiFi.begin(cfg.ssid.c_str(), cfg.pass.c_str());

  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 15000) {
    delay(250);
  }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.printf("[wifi] verbunden, IP %s\n", WiFi.localIP().toString().c_str());
    if (MDNS.begin(cfg.host.c_str())) {
      MDNS.addService("http", "tcp", WEBHOOK_PORT);
      Serial.printf("[mdns] http://%s.local\n", cfg.host.c_str());
    }
    configTzTime(NTP_TZ, NTP_SERVER1, NTP_SERVER2);
  } else {
    Serial.println("[wifi] Verbindung fehlgeschlagen");
  }
}

// -----------------------------------------------------------------------------
//  Webhook / HTTP-Server
// -----------------------------------------------------------------------------
bool checkToken(AsyncWebServerRequest *req) {
  if (cfg.token.isEmpty()) return true;          // kein Token gesetzt -> offen
  if (req->hasParam("token") &&
      req->getParam("token")->value() == cfg.token) return true;
  if (req->hasHeader("X-Token") &&
      req->getHeader("X-Token")->value() == cfg.token) return true;
  return false;
}

void handleTrigger(AsyncWebServerRequest *req) {
  if (!checkToken(req)) { req->send(401, "application/json", "{\"ok\":false,\"err\":\"token\"}"); return; }

  String src = req->client() ? req->client()->remoteIP().toString() : "?";
  if (req->hasParam("source")) src = req->getParam("source")->value();
  String ev = req->hasParam("event") ? req->getParam("event")->value() : "DVR";

  addTrigger(src, ev);
  fChime = true;                                  // Klingel in loop() abspielen
  req->send(200, "application/json", "{\"ok\":true}");
}

void setupWebServer() {
  // GET und POST erlaubt -> maximale Kompatibilitaet mit DVR/Bridge
  server.on("/trigger", HTTP_GET,  handleTrigger);
  server.on("/trigger", HTTP_POST, handleTrigger);

  server.on("/api/status", HTTP_GET, [](AsyncWebServerRequest *req) {
    req->send(200, "application/json", statusJson());
  });
  server.on("/api/triggers", HTTP_GET, [](AsyncWebServerRequest *req) {
    req->send(200, "application/json", triggersJson());
  });
  server.on("/", HTTP_GET, [](AsyncWebServerRequest *req) {
    String h = "<!doctype html><meta name=viewport content='width=device-width,initial-scale=1'>"
               "<h2>XiaoZhi Doorbell</h2><p>Webhook: <code>" + webhookUrl() + "</code></p>"
               "<p><a href='/api/triggers'>Letzte Trigger (JSON)</a></p>";
    req->send(200, "text/html", h);
  });
  server.begin();
  Serial.println("[http] Webserver laeuft");
}

// -----------------------------------------------------------------------------
//  Display
// -----------------------------------------------------------------------------
#define COL_BG    0x0000
#define COL_FG    0xFFFF
#define COL_ACC   0x05BF   // tuerkis
#define COL_DIM   0x7BEF
#define COL_RING  0xFB60   // orange (Klingel)

void drawCenter(const String &s, int y, uint16_t color, uint8_t size) {
  gfx->setTextColor(color);
  gfx->setTextSize(size);
  int16_t x1, y1; uint16_t w, h;
  gfx->getTextBounds(s.c_str(), 0, 0, &x1, &y1, &w, &h);
  gfx->setCursor((DISP_WIDTH - w) / 2, y);
  gfx->print(s);
}

void renderStatus() {
  gfx->fillScreen(COL_BG);
  gfx->fillCircle(120, 120, 119, 0x0841);
  gfx->fillCircle(120, 120, 116, COL_BG);

  bool up = (WiFi.status() == WL_CONNECTED);
  drawCenter("TUERKLINGEL", 56, COL_ACC, 2);
  drawCenter(up ? "WiFi verbunden" : "WiFi getrennt", 92, up ? COL_FG : COL_DIM, 1);
  drawCenter(up ? WiFi.localIP().toString() : cfg.host + ".local", 110, COL_FG, 1);

  // letzter Trigger
  String last = "—";
  if (trigCount > 0) {
    int idx = (trigCount - 1) % MAX_TRIGGERS;
    last = String(trigBuf[idx].ts) + "  " + String(trigBuf[idx].src);
  }
  drawCenter("Letzte: " + last, 140, COL_DIM, 1);
  drawCenter(String(trigCount) + " Trigger gesamt", 158, COL_DIM, 1);
  drawCenter("BLE: Klingel", 184, COL_ACC, 1);
}

void renderRing() {
  // kurze visuelle Rueckmeldung beim Klingeln
  for (int r = 30; r <= 110; r += 20) {
    gfx->drawCircle(120, 120, r, COL_RING);
    delay(40);
  }
  drawCenter("KLINGEL!", 112, COL_RING, 2);
}

// -----------------------------------------------------------------------------
//  setup / loop
// -----------------------------------------------------------------------------
static void halt(const char *msg) {
  Serial.printf("[FATAL] %s\n", msg);
  gfx->fillScreen(COL_BG);
  gfx->setTextColor(COL_RING);
  gfx->setTextSize(1);
  gfx->setCursor(10, 100);
  gfx->print("FEHLER:");
  gfx->setCursor(10, 116);
  gfx->print(msg);
  while (true) { delay(100); }  // niemals zurueck, watchdog wird gefuettert
}

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println("\n=== XiaoZhi Doorbell ===");

  pinMode(BOOT_BUTTON_PIN, INPUT_PULLUP);

  // Display + Backlight
  if (DISP_BL_PIN >= 0) { pinMode(DISP_BL_PIN, OUTPUT); digitalWrite(DISP_BL_PIN, DISP_BL_ACTIVE); }
  gfx->begin();
  gfx->fillScreen(COL_BG);
  drawCenter("Start...", 112, COL_FG, 2);

  loadSettings();
  if (!Audio::begin()) {
    halt("Audio I2S Init fehlgeschlagen");
  }
  Audio::setVolume(cfg.volume);

  setupBle();
  connectWifi();
  setupWebServer();

  renderStatus();
  pushStatusToBle();
  pushLogToBle();
}

uint32_t lastUi = 0;
void loop() {
  // --- Aktions-Flags abarbeiten (ausserhalb der Callbacks) ---
  if (fChime) {
    fChime = false;
    renderRing();
    Audio::playChime();
    renderStatus();
    pushLogToBle();
    pushStatusToBle();
  }
  if (fClear) {
    fClear = false;
    portENTER_CRITICAL(&trigMux);
    trigCount = 0;
    portEXIT_CRITICAL(&trigMux);
    pushLogToBle();
    renderStatus();
  }
  if (fSave) {
    fSave = false;
    saveSettings();
    WiFi.disconnect();
    delay(200);
    connectWifi();
    renderStatus();
    pushStatusToBle();
  }
  if (fReboot) { delay(300); ESP.restart(); }

  // BOOT-Taster 5 s halten -> Werkseinstellungen
  static uint32_t btnDown = 0;
  if (digitalRead(BOOT_BUTTON_PIN) == LOW) {
    if (btnDown == 0) btnDown = millis();
    else if (millis() - btnDown > 5000) {
      prefs.begin("doorbell", false); prefs.clear(); prefs.end();
      drawCenter("RESET", 112, COL_RING, 3);
      delay(800); ESP.restart();
    }
  } else btnDown = 0;

  // periodisches UI/Status-Update
  if (millis() - lastUi > 5000) {
    lastUi = millis();
    static bool wasUp = false;
    bool up = (WiFi.status() == WL_CONNECTED);
    if (up != wasUp) { wasUp = up; renderStatus(); pushStatusToBle(); }
  }
  delay(20);
}
