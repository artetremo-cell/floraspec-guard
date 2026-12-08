<p align="center"><picture><source media="(prefers-color-scheme: dark)" srcset="marke/floraspec-logo-quer-hell.svg"><img src="marke/floraspec-logo-quer.svg" alt="FloraSpec" width="420"></picture></p>

<h3 align="center">FloraSpec Guard</h3>

<p align="center"><b>A small, self-contained guard for one plant spot: touch display, climate and soil sensor, camera.<br>Its own WiFi, no cloud, no PC needed.</b></p>

<p align="center"><a href="README.de.md">🇩🇪 Deutsch</a> · <a href="docs/TECHNIK.md">🔧 Technical details (German)</a> · <a href="https://github.com/artetremo-cell/floraspec-guard/releases">⬇ Download</a> · <a href="https://github.com/artetremo-cell/floraspec-guard/issues">🐞 Report a problem</a> · <a href="https://github.com/artetremo-cell/floraspec">🌱 FloraSpec</a></p>

> [!WARNING]
> **Beta – work in progress.** FloraSpec Guard is a hobby project under active development. It runs at my own plant spot every day, but it is **not finished**: expect bugs and changes between versions. The display and the web page are in **German** for now.

## What is FloraSpec Guard?

Three cheap ESP32 boards that together watch one plant spot – a grow tent, a greenhouse corner, a shelf of seedlings:

| Device | Board | Job |
|---|---|---|
| **Head** (display) | ESP32-2432S028R ("Cheap Yellow Display", 2.8″ touch) | Shows everything, opens its own WiFi, stores all readings on SD, web page, sends updates to the others |
| **Sensor** | ESP32 DevKit + 2× DHT22 + capacitive soil moisture sensor v1.2 | Measures temperature, humidity and soil moisture every 10 minutes, sleeps in between |
| **Camera** | ESP32-S3 N16R8 + OV5640 + SD card | Takes a photo every 10 minutes and keeps them on its own SD card, sends a preview to the display |

It works **completely on its own** – no PC, no server, no internet. Later it can be connected to [FloraSpec](https://github.com/artetremo-cell/floraspec), the full plant monitoring software (the head already has a JSON API for that).

## Features

- **Overview on the display**: two climate sensors with temperature, humidity and **VPD traffic light**, soil moisture in %, status of sensor and camera, warning (red bar + LED) if a device is silent for more than 20 minutes or the camera's SD card is full.
- **Names for the sensors** – "top", "pot left" … so you know what each one measures.
- **VPD profiles**: general plus target ranges for the growth phases (seedling → late flower).
- **Calibration**: climate sensors against a reference device (offset or fitted line), **soil sensor wizard** (dry in the air → wet in water), asked after start until it is calibrated.
- **Unplugged soil sensor is detected** ("soil sensor missing" instead of random values).
- **History** per day on the display and the web page, **CSV download**.
- **Own WiFi "FloraSpec-XXXX"** (WPA2, random password, QR code on the display). Devices never join your home network. The head only joins it once a day for the time (optional).
- **Change the WiFi password from the display** – sensor and camera receive it beforehand and follow automatically.
- **Survives outages**: if the head is gone, the sensor keeps measuring and delivers the readings later (up to 50 hours); the camera keeps taking photos.
- **Camera**: photos sorted by day on its SD card, together with a copy of the readings; web page with live picture, single photos and **ZIP per day**; image settings (brightness, white balance, resolution …) from the display.
- **Updates over WiFi**: after the first USB flash, the head distributes new firmware to sensor and camera.
- **Web page** in the style of the display (overview, history, camera, sensors, network) with login.
- **Low power**: sensor and camera sleep between measurements (deep sleep).

## Hardware

| Part | Notes |
|---|---|
| ESP32-2432S028R (CYD) | ILI9341 320×240, XPT2046 touch, micro SD slot, RGB LED |
| ESP32 DevKit (classic ESP32, CH340) | some boards with GigaDevice flash need `FlashMode=dio` |
| 2× DHT22 | GPIO 4 and 5 (on cables, so they can sit at different heights) |
| Capacitive soil moisture sensor v1.2 | GPIO 34 |
| ESP32-S3 N16R8 camera board with OV5640 | pin map ESP32S3_EYE, SD via SD_MMC 1-bit (GPIO 39/38/40); an external WiFi antenna helps a lot |
| 2× micro SD card | one FAT32 partition each (tested with 64 GB) |
| USB power supplies | sensor and camera need a real power supply – power banks switch off during deep sleep |

## Getting started

1. **Build** with [arduino-cli](https://arduino.github.io/arduino-cli/) or the Arduino IDE. Board package **esp32 by Espressif 4.0.0**, libraries: LovyanGFX 1.3.1, ArduinoJson 7.4.3, DHT sensor library 1.4.7 (+ Adafruit Unified Sensor), OV5640 Auto Focus for ESP32 Camera 0.1.1.

   | Firmware | FQBN |
   |---|---|
   | `firmware/kopf` (head) | `esp32:esp32:esp32:PartitionScheme=min_spiffs` |
   | `firmware/sensor` | `esp32:esp32:esp32:PartitionScheme=min_spiffs` (add `,FlashMode=dio` for GigaDevice flash) |
   | `firmware/kamera` (camera) | `esp32:esp32:esp32s3:PSRAM=opi,FlashSize=16M,PartitionScheme=app3M_fat9M_16MB` |

   Or take the ready-made `*-komplett.bin` files from the [release](https://github.com/artetremo-cell/floraspec-guard/releases) and flash them to address `0x0`, e.g. `esptool.py write_flash 0x0 kopf-komplett.bin`.
2. **Head**: flash it, put an SD card in. On first start it creates the WiFi `FloraSpec-XXXX` with a random password and a web login – see display → menu → *Netz*.
3. **Sensor and camera**: flash via USB, then type into the serial console (115200 baud): `wlan FloraSpec-XXXX|<password>`. They find the head on their own.
4. Optional: display → menu → *Netz* → *Heimnetz* to let the head fetch the time from your home WiFi once a day. Otherwise the time comes from your phone as soon as you open the web page.
5. Calibrate: menu → *Boden* (soil sensor), menu → *Fühler* (climate sensors against a reference device), menu → *Namen*.

Further updates go over WiFi – see [technical details](docs/TECHNIK.md#updates).

## Security

Everything stays inside the FloraSpec WiFi. Web pages need a login, device interfaces only accept requests from the FloraSpec WiFi, firmware files contain no passwords, and there is protection against CSRF and DNS rebinding. Known limits: no HTTPS, unsigned firmware, and anybody who knows the WiFi password can pretend to be a sensor. Details in the [technical documentation](docs/TECHNIK.md#sicherheit).

## Made with Claude

FloraSpec Guard was built together with **Claude** (Anthropic's AI assistant) in [Claude Code](https://claude.com/claude-code): I described what I needed and tested everything on the real hardware; Claude wrote the firmware, measured, debugged and documented.

## License

**[PolyForm Noncommercial 1.0.0](LICENSE.md)**: use, modification and distribution are free for **non-commercial** purposes. When passing it on, include the license text (or its URL) and the `Required Notice` line.

**Commercial use** requires a separate license. Contact: **artetremo@gmail.com**

© 2026 yingasamo
