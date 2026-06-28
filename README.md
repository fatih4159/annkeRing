# XiaoZhi Doorbell

Custom-Firmware + HTML-Companion-App, die den **DeepSeek XiaoZhi AI Voice Chat
Robot BOX** (ESP32-S3 N16R8, 1.28" Round LCD, Touch, ES8311) in eine
**Netzwerk-Türklingel** verwandelt:

* **BLE-Companion-App** (reines HTML/Web-Bluetooth, responsive) konfiguriert
  WLAN-Daten, optional Hostname und optional eine statische IP.
* Die App **generiert einen lokalen Webhook** und zeigt die fertige URL für den
  Annke-DVR.
* Bei einer Notification vom DVR ertönt am Gerät ein **harmonisches
  Klingelgeräusch** (additiv synthetisiertes „Ding-Dong" mit Glocken-Obertönen).
* Die **letzten Notification-Trigger** werden in der App angezeigt
  (über BLE und zusätzlich unter `/api/triggers`).

---

## Pin-Status (zentral in `firmware/src/board_config.h`)

Stand nach Abgleich mit deiner eigenen Projekt-`config.h` + SpotPear-Forum:

**Bestätigt** – Display (GC9A01: DC 47, CS 5, SCLK 4, MOSI 2, RST 38, BL 42),
gemeinsamer I2C-Bus (SDA 11 / SCL 7), BOOT GPIO0, sowie für Audio:
**DOUT 10, PA-Enable 46, ES8311 @ 0x18** (am selben I2C-Bus).

**Noch offen – nur 3 Pins:** I2S **MCLK / BCLK / WS**. Diese sind öffentlich
nicht dokumentiert; das „Knistern"-Problem im SpotPear-Forum kam genau daher.
Bitte aus dem **SpotPear-Schaltplan** dieses Boards oder der mitgelieferten
**`audio_out` / `es8311`-Arduino-Demo** übernehmen und in `board_config.h` bei
`[VERIFY]` eintragen. Die aktuell gesetzten Werte (16/15/8) sind Platzhalter.

Falls du doch ein MAX98357A-Board hast: `#define USE_ES8311 0`.

> **Kein MCLK gefunden?** Manche Boards routen MCLK nicht. Dann ES8311 ohne
> MCLK takten (BCLK-abgeleitet) – sag Bescheid, dann liefere ich die
> `use_mclk=false`-Registervariante.

---

## Firmware bauen & flashen (PlatformIO)

```bash
cd firmware
pio run                 # bauen
pio run -t upload       # flashen (Board per USB-C)
pio device monitor      # serielle Logs (115200)
```

Board ist **N16R8** → in `platformio.ini` bereits gesetzt:
`memory_type = qio_opi`, `flash_size = 16MB`, eigene `partitions.csv`.

> Bei Boot-Problemen: BOOT-Taster gedrückt halten + einstecken → Download-Modus.
> **BOOT 5 s halten** im Betrieb = Werkseinstellungen (löscht WLAN/Token).

---

## Companion-App benutzen

`companion/index.html` ist eine **einzelne Datei**. Web Bluetooth braucht
**HTTPS oder localhost** und **Chrome/Edge** (Android, Windows, macOS, Linux;
iOS nur über die *Bluefy*-App).

Optionen:
* Lokal: per kleinem HTTPS-Server ausliefern, oder
* auf eine HTTPS-Seite legen (z. B. EasyPanel/Netlify), oder
* `chrome://flags` → *Insecure origins treated as secure* für `http://<lan-ip>`.

Ablauf:
1. **Verbinden** → Gerät „Klingel-XXXX" wählen.
2. **WLAN** eintragen (nur 2.4 GHz!), optional Hostname + statische IP.
3. **Speichern & verbinden** → Gerät reconnected, Status/IP erscheinen.
4. **Webhook-URL kopieren** und im DVR / in der Bridge hinterlegen.
5. **Klingel testen** prüft Audio sofort.

---

## Annke-DVR → Webhook

Webhook-Format:

```
http://<geraet-ip-oder-host>/trigger?token=<token>
# optional Labels:
http://<geraet-ip>/trigger?token=<token>&source=Eingang&event=Bewegung
```

* `GET` **und** `POST` werden akzeptiert; Token via Query `?token=` oder Header
  `X-Token`.
* Annke/Hikvision-OEM-Rekorder können HTTP-Linkage oft nur eingeschränkt. Drei
  Wege:
  1. **Direkt** – falls der DVR „HTTP / Alarm-Server / Notify Surveillance
     Center" mit frei wählbarer URL bietet → URL eintragen.
  2. **Bridge (empfohlen, am robustesten)** – Home Assistant / Blue Iris /
     **n8n** abonniert das DVR-Event und ruft bei Auslösung die obige URL per
     `GET` auf. Für dich naheliegend: ein n8n-Webhook/HTTP-Request-Node.
  3. **Test** – URL einfach im Browser öffnen → Gerät klingelt.

---

## BLE-Protokoll (für eigene Integrationen)

Service `f1d0e000-…`. Eine **RX**-Characteristic (write, JSON) für Befehle,
**STATUS** und **LOG** (read + notify, JSON).

| Befehl (an RX, JSON)                                                   | Wirkung                    |
|------------------------------------------------------------------------|----------------------------|
| `{"cmd":"wifi","ssid":"…","pass":"…"}`                                  | WLAN-Daten setzen          |
| `{"cmd":"net","host":"klingel","dhcp":true}`                           | Hostname + DHCP            |
| `{"cmd":"net","host":"klingel","dhcp":false,"ip":"…","gw":"…","mask":"…","dns":"…"}` | statische IP   |
| `{"cmd":"vol","v":80}`                                                  | Lautstärke 0–100           |
| `{"cmd":"save"}`                                                        | speichern + reconnect      |
| `{"cmd":"testchime"}` / `{"cmd":"reboot"}` / `{"cmd":"clearlog"}` / `{"cmd":"newtoken"}` | Aktionen |

STATUS liefert `{state,ssid,ip,host,mdns,port,token,hook,rssi,vol,dhcp}`,
LOG ein Array der letzten Trigger `[{t,src,ev}, …]` (neueste zuerst).

---

## HTTP-Endpunkte

| Pfad             | Methode  | Zweck                              |
|------------------|----------|------------------------------------|
| `/trigger`       | GET/POST | Webhook → Klingel + Log-Eintrag    |
| `/api/status`    | GET      | Status als JSON                    |
| `/api/triggers`  | GET      | letzte Trigger als JSON            |
| `/`              | GET      | Mini-Statusseite                   |

---

## Troubleshooting

* **Kein Ton** → fast immer ES8311-Init/Pins. `board_config.h` gegen Schaltplan
  prüfen; die Register-Sequenz in `audio.cpp` ggf. an das ES8311-Beispiel deines
  Boards angleichen (`PA_PIN`, `MCLK`, I2C-Adresse `0x18`/`0x19`).
* **Display schwarz/gespiegelt** → `DISP_*`-Pins bzw. `DISP_ROTATION` /
  `DISP_RST_PIN` (manche Boards `-1`).
* **WLAN verbindet nicht** → 2.4-GHz-SSID nötig; bei statischer IP Gateway/Maske
  prüfen.
* **App findet Gerät nicht** → Seite über HTTPS/localhost öffnen, Chrome/Edge,
  Bluetooth aktiv.

---

## Nicht hardware-getestet

Der Code ist sauber strukturiert und folgt den aktuellen Arduino-ESP32-3.x-APIs
(NimBLE 2.x, `i2s_std.h`, ESPAsyncWebServer-Fork), wurde aber **nicht auf deinem
Board kompiliert/geflasht**. Erwartbare Anpassungen: die mit `[VERIFY]`
markierten Pins und ggf. die ES8311-Register.
