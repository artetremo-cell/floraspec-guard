# FloraSpec Guard – Technik

Aufbau, Schnittstellen und Abläufe für alle, die mitbauen oder das System anbinden wollen.
Versionen in diesem Stand: **Guard 0.1.1** = Kopf 0.12.1, Sensor 0.8.0, Kamera 0.8.0.

## Inhalt
- [Aufbau](#aufbau)
- [Pinbelegung](#pinbelegung)
- [FloraSpec-Netz](#floraspec-netz)
- [Ablauf Sensor und Kamera](#ablauf-sensor-und-kamera)
- [Daten auf den SD-Karten](#daten-auf-den-sd-karten)
- [Kalibrierung](#kalibrierung)
- [Netz-Passwort ändern](#netz-passwort-ändern)
- [Updates](#updates)
- [Schnittstellen (HTTP/JSON)](#schnittstellen-httpjson)
- [USB-Konsolen](#usb-konsolen)
- [Sicherheit](#sicherheit)
- [Bekannte Eigenheiten der Hardware](#bekannte-eigenheiten-der-hardware)

## Aufbau

```
          FloraSpec-XXXX (WPA2, 192.168.4.0/24)
 ┌────────────┐   POST /api/melden   ┌──────────────────────┐
 │  Sensor    │ ───────────────────▶ │ Kopf 192.168.4.1     │ ◀── Handy/PC: Webseite + Login
 │ .150–.199  │ ◀── Befehle ──────── │ Display, SD, Web, AP │
 └────────────┘                      └──────────────────────┘
 ┌────────────┐   melden + Vorschau        ▲   │ einmal am Tag (optional):
 │  Kamera    │ ───────────────────────────┘   └──▶ Heim-WLAN, nur Uhrzeit (NTP)
 │ .200–.249  │ ◀── Befehle, Uhrzeit, Messwerte-Kopie
 └────────────┘
```

- Der **Kopf** spannt das WLAN auf (max. 8 Teilnehmer) und ist die einzige feste Stelle: Anzeige, Speicher, Webseite, Befehls-Warteschlange je Gerät, Firmware-Ablage.
- **Sensor und Kamera** wachen auf, melden sich per `POST /api/melden` (JSON), führen die Befehle aus der Antwort aus und schlafen weiter. Der Kopf ist für sie das Gateway, sie brauchen kein mDNS.
- Feste Adressen aus der MAC (Sensoren .150–.199, Kameras .200–.249), weil der DHCP-Server des Kopfes nach einem Neustart seine Vergaben vergisst.
- **Uhrzeit**: NTP über das Heim-WLAN (Modus „nur Uhrzeit“: beim Start und alle 24 h kurz verbinden) · jede geöffnete Webseite schickt die Browserzeit · Notlösung: Zeit der Kamera (deren RTC läuft im Tiefschlaf). Der Kopf gibt die Zeit in jeder Antwort weiter.

## Pinbelegung

**Kopf (ESP32-2432S028R)**
| Teil | Pins |
|---|---|
| Display ILI9341 (HSPI) | SCK 14, MOSI 13, MISO 12, DC 2, CS 15, Licht 21 |
| Touch XPT2046 (Bit-Bang) | CLK 25, MOSI 32, MISO 39, CS 33 (IRQ 36 unzuverlässig, nicht benutzt) |
| SD (VSPI, 20 MHz) | SCK 18, MISO 19, MOSI 23, CS 5 |
| RGB-LED (aktiv LOW) | R 4, G 16, B 17 |
| BOOT-Knopf | GPIO 0 = Anzeige aus/an |

Touch-Kalibrierung liegt auf der Kopf-SD in `/touch-kalib.txt` (`tauschen`, `kx`, `dx`, `ky`, `dy`), sonst gelten Standardwerte.
Schriften mit Umlauten: `werkzeug/schrift.py` erzeugt `firmware/kopf/schriften.h` aus DejaVu Sans.

**Sensor (ESP32 DevKit)**: DHT22 an GPIO 4 und 5, Bodenfeuchte v1.2 an GPIO 34 (ADC1, 11 dB), blaue LED GPIO 2 bleibt immer aus.

**Kamera (ESP32-S3 N16R8)**: Kamera nach ESP32S3_EYE, SD_MMC 1-Bit CLK 39 / CMD 38 / D0 40, LEDs (WS2812 GPIO 48, blau GPIO 2) immer aus.

## FloraSpec-Netz

- Name `FloraSpec-` + 4 Hex-Zeichen der MAC, Passwort (10 Zeichen) und Web-Login (`floraspec` / 8 Zeichen) werden beim ersten Start zufällig erzeugt und in den Preferences gespeichert. Display → Menü → *Netz* zeigt alles plus QR-Code zum Einwählen. „Login neu“ erzeugt ein neues Web-Login (die Kamera bekommt es automatisch).
- Das WLAN läuft auf dem Kanal des Heim-WLANs (sonst müsste der Funk beim Uhrzeit-Holen den Kanal wechseln).
- Heim-WLAN-Modi: *aus* · *nur Uhrzeit* (Standard) · *dauerhaft* (für eine spätere Anbindung an den FloraSpec-Server).
- Rückfall: Finden Sensor/Kamera drei Runden lang kein Netz, probieren sie einmal ihr vorheriges WLAN.

## Ablauf Sensor und Kamera

**Sensor**: aufwachen → DHT22 lesen (bis 3 Versuche) → Boden 256 Proben → melden → Befehle → Tiefschlaf (Standard 10 min, 1–60 einstellbar).
Nach dem Einschalten 5 min **Wartungsmodus** (wach, meldet alle 10 s, `GET /api/messwerte`, serielle Konsole), ebenso auf Befehl `wach_bleiben`.
Ist der Kopf nicht erreichbar, kommen die Messungen in einen Ringpuffer im RTC-Speicher (300 Einträge ≈ 50 h) und werden später per `POST /api/nachtrag` nachgeliefert; der Kopf rechnet die Zeit zurück und markiert die Zeilen als „nachtrag“.
Abgezogener Bodensensor: GPIO 34 hängt dann offen und streut stark → angeschlossen nur bei Streuung ≤ 60 mV und Mittel ≥ 500 mV, sonst `boden.angeschlossen = false` und leere CSV-Spalten.

**Kamera**: aufwachen → Foto (Standard 2560×1920) nach `/fotos/JJJJ-MM-TT/HH-MM-SS.jpg` → melden → Messwerte-Tagesdateien vom Kopf auf die eigene SD kopieren → 320×240-Vorschau an den Kopf → schlafen. Ohne Uhrzeit landen Fotos in `/fotos/ohne-zeit/` und werden später einsortiert. Fotos werden nie gelöscht; der Kopf warnt ab 90 % SD-Belegung. Wach (Wartungsmodus) hat sie eine eigene Webseite mit Live-Bild, Einzelfotos, CSV und ZIP je Tag.

Der Kopf warnt, wenn ein Gerät länger als 20 min nichts von sich hören lässt.

## Daten auf den SD-Karten

**Kopf**
| Pfad | Inhalt |
|---|---|
| `/daten/JJJJ-MM-TT.csv` | Messwerte, eine Zeile je Sensormeldung |
| `/daten/kamera-JJJJ-MM-TT.csv` | Kamerastatus je Meldung |
| `/geraete/<id>.json` | letzte Meldung je Gerät (übersteht Neustarts) |
| `/vorschau/<id>.jpg` | letztes Vorschaubild der Kamera |
| `/firmware/*.bin` | Firmware-Ablage für Updates |

CSV-Spalten (Trenner `;`): `zeit;geraet;t1_c;rf1;vpd1_luft;vpd1_blatt;t2_c;rf2;vpd2_luft;vpd2_blatt;boden_mv;boden_prozent;rssi;herkunft;t1_roh;rf1_roh;t2_roh;rf2_roh`
– Temperatur/Feuchte sind kalibriert, die Rohwerte stehen hinten. VPD: Luft-VPD und Blatt-VPD (Blatt = Luft + Offset, Standard −2 °C).

**Kamera**: `/fotos/…`, `/daten/` (Kopie der Messwerte).

## Kalibrierung

**Klimafühler** (Menü → *Fühler* → „+ Punkt“, oder Webseite): Referenzwerte (°C und/oder % rF) eingeben, der Kopf nimmt die aktuellen Rohwerte dazu (Messung höchstens 30 min alt). Bis 12 Punkte. 1 Punkt = Versatz, ab 2 Punkten Ausgleichsgerade (Steigung 0,8–1,2); liegen die Rohwerte zu dicht (< 1 °C bzw. < 3 % rF), bleibt es beim mittleren Versatz. Der Sensor schickt immer Rohwerte, der Kopf korrigiert (auch Nachträge).

**Bodensensor** (Menü → *Boden*, Webseite, `POST /api/boden?aktion=…`): Der Kopf weckt den Sensor (`wach_bleiben` 15 min – er hört es bei seiner nächsten Meldung), dann
1. trocken: Sensor aus der Erde, abwischen, in die Luft halten → `kalibrieren/trocken`
2. nass: bis zur Linie ins Wasser → `kalibrieren/nass`

Das Ergebnis liest der Kopf aus der ersten Meldung nach dem Abholen des Befehls (`boden.trocken_mv` / `nass_mv`, `befehl_antwort`). Spanne ≤ 100 mV gilt als ungültig. Fertig/Abbrechen schickt den Sensor wieder schlafen. Prozent = 100 × (trocken − mV) / (trocken − nass).
Solange der Bodensensor nicht kalibriert ist, fragt das Display nach jedem Einschalten „Bodensensor kalibrieren?“ (überspringt sich nach 10 s).

**VPD-Profile** (Ampel, Blatt-VPD in kPa): Allgemein 0,8–1,2 · Keimung 0,4–0,8 · Wachstum 0,8–1,2 · Frühe Blüte 1,0–1,3 · Blüte 1,2–1,5 · Späte Blüte 1,3–1,6. Gelb = bis 0,2 kPa daneben, sonst rot.

## Netz-Passwort ändern

Menü → *Netz* → *Passwort* (Tastatur mit Zufallsvorschlag), Webseite → *Netz*, `POST /api/netz-passwort` oder Konsole `netzpass`.
1. Der Kopf merkt sich das neue Passwort und schickt allen bekannten Geräten `netz_neu {ssid, passwort}`.
2. Sensor/Kamera (ab 0.8.0) speichern es als Kandidat, melden die Prüfsumme `netz_neu_pruef` (CRC32 von `ssid:passwort`) und bleiben beim alten.
3. Sind alle bereit, startet der Kopf sein WLAN mit dem neuen Passwort neu (oder per „Umstellen“). Die Geräte kommen mit dem alten nicht mehr rein, probieren den Kandidaten und übernehmen ihn.

Danach Handy/PC neu einwählen (QR-Code). Geräte mit älterer Firmware erscheinen als „Firmware zu alt“ und müssten per USB neu eingerichtet werden.

## Updates

Erstes Flashen per USB. Danach:
- **Kopf selbst**: `curl -u floraspec:<pw> -X POST "http://192.168.4.1/api/update?url=http://<pc-ip>:<port>/kopf.ino.bin"` – die Datei per `python3 -m http.server` im FloraSpec-Netz bereitstellen.
- **Sensor/Kamera**: Firmware auf die Kopf-SD legen (`POST /api/firmware/sensor.bin`, Datei im Body, Login) oder von einem Rechner im FloraSpec-Netz anbieten, dann den Befehl einreihen:
  `curl -u floraspec:<pw> -H "Content-Type: application/json" -X POST "http://192.168.4.1/api/befehl?id=sensor-xxxx" -d '{"typ":"update","url":"http://192.168.4.1/firmware/sensor.bin"}'`
  Das Gerät holt den Befehl bei der nächsten Meldung ab. Update-Adressen müssen mit `http://192.168.4.` beginnen.

## Schnittstellen (HTTP/JSON)

Alle Seiten mit Basic-Auth (`floraspec` / Passwort vom Display), außer den Geräte-Schnittstellen. JSON-POSTs brauchen `Content-Type: application/json`.

| Methode + Pfad | Zweck |
|---|---|
| `GET /` | Webseite |
| `GET /api/status` | alles: Kopf, Netz, Namen, VPD-Profil, Geräte mit letzter Meldung |
| `GET /api/tage` · `GET /api/verlauf?tag=JJJJ-MM-TT[&dl=1]` | Tage mit Messwerten · CSV eines Tages |
| `GET/POST /api/kalibrierung` · `POST /api/kalibrierung/loeschen?nr=` | Fühler-Kalibrierung |
| `GET /api/boden` · `POST /api/boden?aktion=starten\|trocken\|nass\|fertig\|abbrechen\|loeschen` | Boden-Assistent |
| `POST /api/namen` `{"namen":["…","…","…"]}` | Namen (leer = Standard) |
| `POST /api/vpd-profil?nr=0..5` | VPD-Profil |
| `GET/POST /api/kamera-einstellungen` | Bildeinstellungen der Kamera |
| `POST /api/wecken[?id=]` | Kamera wecken (30 min) |
| `POST /api/netz-passwort` | `{"passwort"}` · `{"abbrechen":true}` · `{"jetzt":true}` |
| `POST /api/heimnetz` `{"ssid","passwort"}` | Heim-WLAN für die Uhrzeit |
| `POST /api/zeit` `{"ms":…}` · `GET /api/zeit` | Uhrzeit setzen/abfragen |
| `POST /api/befehl?id=<gerät>` | Befehl einreihen |
| `POST /api/vergessen?id=` | Gerät aus der Liste nehmen |
| `GET /api/vorschau?id=` | Vorschaubild |
| `POST /api/update?url=` | Kopf aktualisieren |
| `POST /api/firmware/<name>.bin` · `GET /firmware/<name>.bin` | Firmware-Ablage |
| `POST /api/melden` · `/api/nachtrag` · `/api/vorschau/<id>` | nur Geräte, nur aus dem FloraSpec-Netz |

**Befehle an Geräte** (`{"typ":…}`): `kalibrieren` (`schritt`: trocken/nass/loeschen), `blatt_offset` (`wert`), `intervall` (`minuten`), `wach_bleiben` (`minuten`), `schlafen`, `wlan` (`ssid`, `passwort`), `netz_neu`, `update` (`url`), `neustart`; Kamera zusätzlich `einstellungen`, `login`, `foto`, `autofokus`.

## USB-Konsolen

115200 Baud, `hilfe` listet alles.
- **Kopf**: `status` · `heimnetz <ssid>|<pw>` · `heim 0|1|2` · `umzug 0|1` · `befehl <id> <json>` · `vergessen <id>` · `anzeige 0|1` · `netzpass <neu>|abbrechen|jetzt` · `neustart`. Achtung: Öffnen des Ports setzt das CYD meist zurück.
- **Sensor**: `status` · `trocken` · `nass` · `kalib loeschen` · `offset <°C>` · `intervall <min>` · `wach <min>` · `schlafen` · `wlan <ssid>|<pw>` · `neustart`.

## Sicherheit

- Geräte-Schnittstellen (`melden`, `nachtrag`, `vorschau`) nur aus dem FloraSpec-Netz; Geräte-IDs nur `sensor-…`/`kamera-…` aus `a-z0-9-`.
- „Gerät darf ohne Login“ nur zum Lesen (Tage, Verlauf, Firmware) und nur für die echte Absender-IP seiner letzten Meldung.
- Login wird vor dem Schreiben von Uploads geprüft, Größen sind begrenzt (Vorschau 300 KB, Firmware 3 MB, Nachtrag 60 Einträge).
- CSRF-Schutz (fremder `Origin` → 403), DNS-Rebinding-Schutz (Host muss IP oder `floraspec-kopf[.local]` sein), alle Gerätewerte werden auf der Webseite escaped.
- Sensor/Kamera nehmen `update`, `login`, `netz_neu` und WLAN-Wechsel in fremde Netze nur im FloraSpec-Netz an (SSID `FloraSpec-…` **und** Gateway 192.168.4.1). Die Sensor-Webseite ist nur lesend.
- Keine Zugangsdaten in der Firmware (Heim-WLAN nur in den Preferences des Kopfes).

Bewusste Grenzen: kein HTTPS, Firmware nicht signiert, kein Geräteschlüssel – wer das WLAN-Passwort hat, kann sich als Sensor/Kamera ausgeben. Der Webserver des Kopfes ist einfädig (langsame Anfragen blockieren ihn kurz). Die USB-Konsole des Kopfes zeigt beim Start WLAN- und Login-Daten.

## Bekannte Eigenheiten der Hardware

- **WLAN-Reichweite**: Ein ESP32 DevKit mit Platinenantenne hatte über einige Meter und Wände zwar −70 dBm, aber 60–100 % Paketverlust – Meldungen kamen nicht an. Display nah an den Pflanzenplatz hängen oder Platinen mit externer Antenne nehmen.
- **Powerbanks** schalten bei Tiefschlaf-Strömen ab → Netzteil verwenden.
- **GigaDevice-Flash** auf manchen ESP32-DevKits: ohne `FlashMode=dio` Boot-Schleife („Failed to set QIE bit“).
- **OV5640 mit Autofokus**: Bei unseren Platinen bewegte sich der Fokusmotor nie (vermutlich fehlt die Motorversorgung am Stecker) → Autofokus ist standardmäßig aus; ein Modul ohne AF, von Hand scharf gestellt, tut es genauso.
- **CYD**: Öffnen der seriellen Schnittstelle setzt die Platine zurück (RTS/DTR).
