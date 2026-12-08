# Änderungen

## 0.1.0 – 2026-12-08 (erste Veröffentlichung)

Firmware-Stände: **Kopf 0.12.0 · Sensor 0.8.0 · Kamera 0.8.0**

- Touch-Display (Kopf) mit Übersicht, VPD-Ampel und Profilen, Bodenfeuchte, Gerätestatus, 20-Minuten-Warnung, Verlauf je Tag
- eigenes WLAN „FloraSpec-XXXX“ mit QR-Code, Web-Login, Heim-WLAN nur für die Uhrzeit
- Sensor mit Tiefschlaf, Messwert-Puffer bei Kopf-Ausfall (Nachtrag), Erkennung eines abgezogenen Bodensensors
- Kamera mit Fotos je Tag, Vorschau ans Display, Webseite mit ZIP je Tag, Bildeinstellungen vom Display
- Kalibrierung der Klimafühler (Referenzpunkte) und Assistent für den Bodensensor (trocken/nass), Startfrage
- Namen für die Fühler
- Netz-Passwort am Display ändern, Geräte ziehen automatisch mit
- Updates per WLAN über den Kopf
- flackerfreie Anzeige (Zeichnen über Sprite statt Löschen und Neuschreiben)
- Sicherheitsprüfung: Geräte-Schnittstellen nur im FloraSpec-Netz, CSRF-/Rebinding-Schutz, keine Zugangsdaten in der Firmware
