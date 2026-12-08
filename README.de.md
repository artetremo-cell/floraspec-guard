<p align="center"><picture><source media="(prefers-color-scheme: dark)" srcset="marke/floraspec-logo-quer-hell.svg"><img src="marke/floraspec-logo-quer.svg" alt="FloraSpec" width="420"></picture></p>

<h3 align="center">FloraSpec Guard</h3>

<p align="center"><b>Ein kleiner, eigenständiger Wächter für einen Pflanzenplatz: Touch-Display, Klima- und Bodensensor, Kamera.<br>Eigenes WLAN, keine Cloud, kein PC nötig.</b></p>

<p align="center"><a href="README.md">🇬🇧 English</a> · <a href="docs/TECHNIK.md">🔧 Technik</a> · <a href="https://github.com/artetremo-cell/floraspec-guard/releases">⬇ Download</a> · <a href="https://github.com/artetremo-cell/floraspec-guard/issues">🐞 Problem melden</a> · <a href="https://github.com/artetremo-cell/floraspec">🌱 FloraSpec</a></p>

> [!WARNING]
> **Beta – in Arbeit.** FloraSpec Guard ist ein Hobbyprojekt in aktiver Entwicklung. Es läuft bei mir jeden Tag an meinem Pflanzenplatz, ist aber **nicht fertig**: Rechne mit Fehlern und Änderungen von Version zu Version.

## Was ist FloraSpec Guard?

Drei günstige ESP32-Platinen, die zusammen einen Pflanzenplatz überwachen – ein Growzelt, eine Ecke im Gewächshaus, ein Regal mit Anzuchten:

| Gerät | Platine | Aufgabe |
|---|---|---|
| **Kopf** (Display) | ESP32-2432S028R („Cheap Yellow Display“, 2,8″ Touch) | zeigt alles an, spannt ein eigenes WLAN auf, speichert alle Messwerte auf SD, Webseite, verteilt Updates |
| **Sensor** | ESP32 DevKit + 2× DHT22 + kapazitiver Bodenfeuchtesensor v1.2 | misst alle 10 Minuten Temperatur, Luftfeuchte und Bodenfeuchte, schläft dazwischen |
| **Kamera** | ESP32-S3 N16R8 + OV5640 + SD-Karte | macht alle 10 Minuten ein Foto, behält alle auf ihrer SD, schickt ein Vorschaubild ans Display |

Das System läuft **komplett allein** – ohne PC, Server oder Internet. Später lässt es sich an [FloraSpec](https://github.com/artetremo-cell/floraspec), die große Pflanzenüberwachung, anbinden (der Kopf hat dafür schon eine JSON-Schnittstelle).

## Was es kann

- **Übersicht am Display**: zwei Klimafühler mit Temperatur, Luftfeuchte und **VPD-Ampel**, Bodenfeuchte in %, Zustand von Sensor und Kamera, Warnung (rote Zeile + LED), wenn sich ein Gerät länger als 20 Minuten nicht meldet oder die SD-Karte der Kamera voll wird.
- **Namen für die Fühler** – „oben“, „Topf links“ … damit man weiß, was sie messen.
- **VPD-Profile**: Allgemein plus Zielbereiche für die Wachstumsphasen (Keimung → Späte Blüte).
- **Kalibrieren**: Klimafühler gegen ein Referenzgerät (Versatz oder Ausgleichsgerade), **Assistent für den Bodensensor** (trocken an der Luft → nass im Wasser), Frage danach beim Einschalten, bis er kalibriert ist.
- **Abgezogener Bodensensor wird erkannt** („Bodensensor fehlt“ statt Zufallswerten).
- **Verlauf** je Tag am Display und auf der Webseite, **CSV-Download**.
- **Eigenes WLAN „FloraSpec-XXXX“** (WPA2, Zufallspasswort, QR-Code am Display). Die Geräte betreten nie dein Heimnetz; der Kopf holt sich dort höchstens einmal am Tag die Uhrzeit (abschaltbar).
- **WLAN-Passwort am Display ändern** – Sensor und Kamera bekommen es vorher und ziehen von selbst mit.
- **Übersteht Ausfälle**: ist der Kopf weg, misst der Sensor weiter und liefert die Werte nach (bis 50 Stunden), die Kamera fotografiert weiter.
- **Kamera**: Fotos nach Tagen sortiert auf ihrer SD, dazu eine Kopie der Messwerte; Webseite mit Live-Bild, Einzelfotos und **ZIP je Tag**; Bildeinstellungen (Helligkeit, Weißabgleich, Auflösung …) am Display.
- **Updates per WLAN**: nach dem ersten Flashen per USB verteilt der Kopf neue Firmware an Sensor und Kamera.
- **Webseite** im Stil des Displays (Übersicht, Verlauf, Kamera, Fühler, Netz) mit Login.
- **Sparsam**: Sensor und Kamera schlafen zwischen den Messungen (Tiefschlaf).

## Hardware

| Teil | Hinweis |
|---|---|
| ESP32-2432S028R (CYD) | ILI9341 320×240, XPT2046-Touch, microSD, RGB-LED |
| ESP32 DevKit (klassischer ESP32, CH340) | manche Platinen mit GigaDevice-Flash brauchen `FlashMode=dio` |
| 2× DHT22 | GPIO 4 und 5 (an Kabeln, damit sie in verschiedenen Höhen sitzen können) |
| Kapazitiver Bodenfeuchtesensor v1.2 | GPIO 34 |
| ESP32-S3 N16R8 Kameraplatine mit OV5640 | Pinbelegung ESP32S3_EYE, SD über SD_MMC 1-Bit (GPIO 39/38/40); eine externe WLAN-Antenne hilft viel |
| 2× microSD | je eine FAT32-Partition (getestet mit 64 GB) |
| USB-Netzteile | Sensor und Kamera brauchen ein echtes Netzteil – Powerbanks schalten im Tiefschlaf ab |

**Tipp zum Platz:** Das Display sollte nicht zu weit vom Sensor weg hängen. Ein Sensor ohne externe Antenne hatte bei uns über ein paar Meter und Wände hinweg zwar noch −70 dBm, aber so viele Aussetzer, dass seine Meldungen nicht ankamen. Direkt am Growzelt: −35 dBm, alles pünktlich.

## Loslegen

1. **Bauen** mit [arduino-cli](https://arduino.github.io/arduino-cli/) oder der Arduino-IDE. Boardpaket **esp32 von Espressif 4.0.0**, Bibliotheken: LovyanGFX 1.3.1, ArduinoJson 7.4.3, DHT sensor library 1.4.7 (+ Adafruit Unified Sensor), OV5640 Auto Focus for ESP32 Camera 0.1.1.

   | Firmware | FQBN |
   |---|---|
   | `firmware/kopf` | `esp32:esp32:esp32:PartitionScheme=min_spiffs` |
   | `firmware/sensor` | `esp32:esp32:esp32:PartitionScheme=min_spiffs` (bei GigaDevice-Flash `,FlashMode=dio` anhängen) |
   | `firmware/kamera` | `esp32:esp32:esp32s3:PSRAM=opi,FlashSize=16M,PartitionScheme=app3M_fat9M_16MB` |

   Oder die fertigen `*-komplett.bin` aus dem [Release](https://github.com/artetremo-cell/floraspec-guard/releases) an Adresse `0x0` flashen, z. B. `esptool.py write_flash 0x0 kopf-komplett.bin`.
2. **Kopf**: flashen, SD-Karte rein. Beim ersten Start erzeugt er das WLAN `FloraSpec-XXXX` mit Zufallspasswort und ein Web-Login – steht am Display unter Menü → *Netz*.
3. **Sensor und Kamera**: per USB flashen, dann in der seriellen Konsole (115200 Baud) eingeben: `wlan FloraSpec-XXXX|<passwort>`. Den Kopf finden sie selbst.
4. Optional: Menü → *Netz* → *Heimnetz*, damit der Kopf einmal am Tag die Uhrzeit aus deinem Heim-WLAN holt. Sonst kommt die Uhrzeit vom Handy, sobald du die Webseite öffnest.
5. Kalibrieren: Menü → *Boden* (Bodensensor), Menü → *Fühler* (Klimafühler gegen Referenzgerät), Menü → *Namen*.

Weitere Updates gehen per WLAN – siehe [Technik → Updates](docs/TECHNIK.md#updates).

## Sicherheit

Alles bleibt im FloraSpec-WLAN. Webseiten brauchen ein Login, Geräte-Schnittstellen nehmen nur Anfragen aus dem FloraSpec-WLAN an, Firmware-Dateien enthalten keine Passwörter, Schutz gegen CSRF und DNS-Rebinding. Bekannte Grenzen: kein HTTPS, Firmware nicht signiert, wer das WLAN-Passwort kennt, kann sich als Sensor ausgeben. Einzelheiten in [Technik → Sicherheit](docs/TECHNIK.md#sicherheit).

## Mit Claude gebaut

FloraSpec Guard ist zusammen mit **Claude** (dem KI-Assistenten von Anthropic) in [Claude Code](https://claude.com/claude-code) entstanden: Ich habe beschrieben, was ich brauche, und alles an der echten Hardware getestet; Claude hat die Firmware geschrieben, gemessen, Fehler gesucht und dokumentiert.

## Lizenz

**[PolyForm Noncommercial 1.0.0](LICENSE.md)**: Nutzen, Ändern und Weitergeben ist für **nicht-kommerzielle** Zwecke frei. Beim Weitergeben den Lizenztext (oder seine URL) und die Zeile `Required Notice` mitgeben.

**Kommerzielle Nutzung** braucht eine eigene Lizenz. Kontakt: **artetremo@gmail.com**

© 2026 yingasamo
