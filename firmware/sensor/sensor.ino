// FloraSpec ESP – Sensor-Firmware v0.8.0 (neues Netz-Passwort vormerken: Befehl netz_neu; Bodensensor abgezogen wird erkannt; Sicherheit: Updates nur aus dem FloraSpec-Netz, Befehle nur vom echten Kopf; Messwert-Speicher)
// Ist der Kopf weg, misst der Sensor weiter und hebt die Werte im RTC-Speicher auf (300 Einträge = 50 h bei 10 min).
// Sobald der Kopf wieder antwortet, schickt er sie nach (POST /api/nachtrag, je Eintrag Alter in Sekunden – der Kopf rechnet die Zeit zurück).
// Hardware: ESP32 (klassisch), 2x DHT22 an GPIO 4 und 5, kapazitiver Bodenfeuchtesensor v1.2 an GPIO 34
//
// Betrieb (Tiefschlaf-Zyklus):
//   aufwachen -> messen -> per HTTP POST an den Kopf melden (floraspec-kopf.local/api/melden)
//   -> Befehle aus der Antwort ausführen -> schlafen bis zur nächsten Runde (Standard alle 10 min)
// Wartungsmodus (bleibt wach, Web-API + serielle Konsole, meldet alle 10 s):
//   - nach dem Einschalten / Reset / Flashen für 5 Minuten
//   - auf Befehl des Kopfes {"typ":"wach_bleiben","minuten":N} (z. B. zum Kalibrieren)
//   Web-API im Wartungsmodus (nur lesen): GET http://<sensor-ip>/api/messwerte – Befehle über den Kopf (/api/befehl?id=, Login)
//   Serielle Konsole 115200 Baud, "hilfe" listet die Befehle
#include <WiFi.h>
#include <ESPmDNS.h>
#include <WebServer.h>
#include <HTTPClient.h>
#include <HTTPUpdate.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <DHT.h>
#include <esp_sleep.h>
#include <driver/rtc_io.h>
#include <esp_rom_crc.h>
// Kein Standard-WLAN mehr in der Firmware (sie liegt auf der Kopf-SD und darf keine Zugangsdaten enthalten).
// Erstes Einrichten: USB-Konsole "wlan <ssid>|<passwort>" mit den Daten vom Display (Menü > Netz).
#define WLAN_NAME ""
#define WLAN_PASSWORT ""

#define VERSION "0.8.0"
const char* HOSTNAME = "floraspec-sensor";
const char* KOPF_HOST = "floraspec-kopf";
const int PIN_BODEN = 34;
const uint32_t WARTUNG_START_MS = 5 * 60000UL;     // wach bleiben nach dem Einschalten
const uint32_t WARTUNG_MESS_MS = 2500, WARTUNG_MELDE_MS = 10000;

DHT dht[2] = { DHT(4, DHT22), DHT(5, DHT22) };
const int DHT_PINS[2] = { 4, 5 };
Preferences prefs;
WebServer server(80);

// ---------- über den Tiefschlaf hinweg (RTC-Speicher) ----------
RTC_DATA_ATTR uint32_t rtcKopfIp = 0;
RTC_DATA_ATTR uint32_t rtcRunde = 0, rtcMeldungFehlerSerie = 0;
RTC_DATA_ATTR uint32_t rtcDhtFehler[2] = { 0, 0 };
RTC_DATA_ATTR uint8_t rtcBssid[6]; RTC_DATA_ATTR int32_t rtcKanal = 0;
RTC_DATA_ATTR uint32_t rtcWlanFehlerSerie = 0;   // Runden hintereinander ohne WLAN
// Messwert-Speicher (Ringpuffer). t = Sensoruhr in s (läuft im Tiefschlaf weiter), Werte ×10, FEHLT = kein Wert
struct Eintrag { uint32_t t; int16_t t1, rf1, t2, rf2; int16_t mv; uint16_t frei; };
const int PUFFER_MAX = 300; const int16_t FEHLT = -32768;
RTC_DATA_ATTR Eintrag rtcPuffer[PUFFER_MAX];
RTC_DATA_ATTR uint16_t rtcPufferStart = 0, rtcPufferAnzahl = 0;

// ---------- Zustand ----------
struct DhtWert { float t = NAN, rf = NAN; uint32_t zeit = 0; };
DhtWert dhtWert[2];
int bodenMv = -1;                  // -1 = kein Wert (z. B. Bodensensor abgezogen)
bool bodenDran = true; float bodenSd = 0;
int trockenMv = -1, nassMv = -1;   // Kalibrierung, -1 = nicht gesetzt
float blattOffset = -2.0;          // Blatttemperatur = Lufttemperatur + Offset (°C)
uint32_t intervallMin = 10;        // Schlafrhythmus in Minuten
String geraeteId, ssid, passwort, ssidAlt, passwortAlt;   // Alt = Rückfall, falls das neue Netz verschwindet
String letzteMeldung = "noch keine";
String kandSsid, kandPass;          // vorgemerktes neues FloraSpec-Netz-Passwort (Befehl netz_neu)
String befehlAntwort;               // Ergebnis des letzten Befehls vom Kopf (geht mit der nächsten Meldung zurück)
bool wartung = false; uint32_t wartungBis = 0;

// ---------- Rechnen ----------
float svp(float t) { return 0.61078f * expf(17.27f * t / (t + 237.3f)); }   // Sättigungsdampfdruck kPa
bool dhtOk(int i) { return dhtWert[i].zeit && millis() - dhtWert[i].zeit < 10000 && !isnan(dhtWert[i].t); }
float vpdLuft(int i) { return svp(dhtWert[i].t) * (1 - dhtWert[i].rf / 100.0f); }
float vpdBlatt(int i) { return svp(dhtWert[i].t + blattOffset) - svp(dhtWert[i].t) * dhtWert[i].rf / 100.0f; }
bool bodenKalibriert() { return trockenMv > 0 && nassMv > 0 && trockenMv - nassMv > 100; }
float bodenProzent() { return constrain(100.0f * (trockenMv - bodenMv) / (float)(trockenMv - nassMv), 0.0f, 100.0f); }
float r2(float v) { return roundf(v * 100) / 100; }
float r1(float v) { return roundf(v * 10) / 10; }

// Abgezogener Bodensensor: GPIO 34 hängt offen und fängt Brummen ein -> Einzelproben streuen riesig
// (gemessen 2026-12-08 an sensor-e680: angesteckt sd ≈ 7 mV, abgezogen sd ≈ 1180 mV über 256 Proben)
// oder kleben am unteren Anschlag (~142 mV). Ein angesteckter Sensor v1.2 liefert nie unter ~900 mV.
const float BODEN_SD_MAX = 60; const int BODEN_MV_MIN = 500;
int bodenMessen(int proben = 64) {   // Mittelwert in mV; setzt bodenDran / bodenSd
  static int w[256]; proben = constrain(proben, 8, 256);
  long s = 0;
  for (int i = 0; i < proben; i++) { w[i] = analogReadMilliVolts(PIN_BODEN); s += w[i]; delayMicroseconds(500); }
  float m = s / (float)proben, q = 0;
  for (int i = 0; i < proben; i++) q += (w[i] - m) * (w[i] - m);
  bodenSd = sqrtf(q / proben);
  bodenDran = bodenSd <= BODEN_SD_MAX && m >= BODEN_MV_MIN;
  return lroundf(m);
}

void dhtLesen(int i) {
  float t = dht[i].readTemperature(false, true /*erzwingen*/), rf = dht[i].readHumidity();
  if (!isnan(t) && !isnan(rf)) { dhtWert[i].t = t; dhtWert[i].rf = rf; dhtWert[i].zeit = millis(); }
  else rtcDhtFehler[i]++;
}

void messen() {   // Wartungsmodus: laufend messen, Boden leicht glätten
  for (int i = 0; i < 2; i++) dhtLesen(i);
  int mv = bodenMessen();
  if (!bodenDran) bodenMv = -1;
  else bodenMv = bodenMv < 0 ? mv : (bodenMv * 3 + mv) / 4;
}

void einmalMessen() {   // Zyklus: DHT bis zu 3 Versuche (Abstand >= 2 s), Boden mit vielen Proben
  for (int v = 0; v < 3 && !(dhtOk(0) && dhtOk(1)); v++) {
    if (v) delay(2100);
    for (int i = 0; i < 2; i++) if (!dhtOk(i)) dhtLesen(i);
  }
  bodenMv = bodenMessen(256);
  if (!bodenDran) bodenMv = -1;
}

String kandPruef() {   // Prüfsumme des vorgemerkten Netzes – der Kopf sieht daran, dass es angekommen ist
  if (!kandSsid.length()) return "";
  String t = kandSsid + ":" + kandPass; return String(esp_rom_crc32_le(0, (const uint8_t*)t.c_str(), t.length()), HEX);
}
// ---------- JSON ----------
void messwerteJson(JsonDocument& d) {
  d["geraet"] = "sensor"; d["id"] = geraeteId; d["version"] = VERSION;
  d["runde"] = rtcRunde; d["intervall_min"] = intervallMin;
  d["modus"] = wartung ? "wartung" : "zyklus";
  d["naechste_meldung_s"] = wartung ? (int)(WARTUNG_MELDE_MS / 1000) : (int)(intervallMin * 60);
  d["ip"] = WiFi.localIP().toString(); d["rssi"] = WiFi.RSSI();
  JsonArray a = d["dht"].to<JsonArray>();
  for (int i = 0; i < 2; i++) {
    JsonObject o = a.add<JsonObject>();
    o["pin"] = DHT_PINS[i]; o["ok"] = dhtOk(i); o["fehler"] = rtcDhtFehler[i];
    if (dhtOk(i)) {
      o["temp_c"] = r1(dhtWert[i].t); o["rf_prozent"] = r1(dhtWert[i].rf);
      o["vpd_luft_kpa"] = r2(vpdLuft(i)); o["vpd_blatt_kpa"] = r2(vpdBlatt(i));
    }
  }
  JsonObject b = d["boden"].to<JsonObject>();
  b["angeschlossen"] = bodenMv >= 0; b["streuung_mv"] = r1(bodenSd);
  if (bodenMv >= 0) b["mv"] = bodenMv;
  b["kalibriert"] = bodenKalibriert();
  if (trockenMv > 0) b["trocken_mv"] = trockenMv;
  if (nassMv > 0) b["nass_mv"] = nassMv;
  if (bodenKalibriert() && bodenMv >= 0) b["prozent"] = r1(bodenProzent());
  d["blatt_offset_c"] = blattOffset;
  if (wartung) d["wach_noch_s"] = max((int32_t)0, (int32_t)(wartungBis - millis()) / 1000);
  d["netz_neu_pruef"] = kandPruef();
  if (befehlAntwort.length()) d["befehl_antwort"] = befehlAntwort;
}

// ---------- WLAN ----------
// Feste Adresse im FloraSpec-Netz (außerhalb des DHCP-Bereichs .2–.101 des Kopfes): Sensoren .150–.199, aus der MAC.
// Grund: nach einem Neustart vergisst der Kopf seine DHCP-Vergaben und gab Adressen doppelt aus (Sensor = PC, Kamera = Sensor).
void ipFestlegen(const String& s) {
  if (s.startsWith("FloraSpec-")) WiFi.config(IPAddress(192, 168, 4, 150 + (uint8_t)(ESP.getEfuseMac() >> 40) % 50), IPAddress(192, 168, 4, 1), IPAddress(255, 255, 255, 0));
  else WiFi.config(IPAddress((uint32_t)0), IPAddress((uint32_t)0), IPAddress((uint32_t)0));   // Heimnetz: DHCP
}
bool wlanVerbinden(const String& s, const String& pw, uint32_t timeoutMs, bool schnell = false) {
  WiFi.disconnect(); delay(50);
  ipFestlegen(s);
  if (schnell && rtcKanal > 0) WiFi.begin(s.c_str(), pw.c_str(), rtcKanal, rtcBssid);   // spart die Netzsuche
  else WiFi.begin(s.c_str(), pw.c_str());
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < timeoutMs) delay(50);
  if (WiFi.status() == WL_CONNECTED) { rtcKanal = WiFi.channel(); memcpy(rtcBssid, WiFi.BSSID(), 6); return true; }
  if (schnell && rtcKanal > 0) { rtcKanal = 0; return wlanVerbinden(s, pw, timeoutMs, false); }   // Router gewechselt?
  return false;
}

// Neues Netz-Passwort: der Kopf schickt es vorab (Befehl netz_neu), der Sensor merkt es sich und bleibt beim alten.
// Erst wenn das alte nicht mehr geht (Kopf hat umgestellt), probiert er das vorgemerkte und übernimmt es bei Erfolg.
bool kandidatProbieren() {
  if (!kandSsid.length()) return false;
  Serial.println("Probiere vorgemerktes Netz-Passwort für " + kandSsid);
  rtcKanal = 0;
  if (!wlanVerbinden(kandSsid, kandPass, 15000)) return false;
  ssid = kandSsid; passwort = kandPass; prefs.putString("ssid", ssid); prefs.putString("pass", passwort);
  kandSsid = kandPass = ""; prefs.remove("kand_ssid"); prefs.remove("kand_pass");
  rtcKopfIp = 0;
  Serial.println("Neues Netz-Passwort übernommen");
  return true;
}

// ---------- Befehle ----------
void wartungStarten(uint32_t ms);

String befehl(JsonVariantConst b) {
  String typ = b["typ"] | "";
  if (typ == "kalibrieren") {
    String schritt = b["schritt"] | "";
    if (schritt == "trocken" || schritt == "nass") {
      int mv = 0; for (int i = 0; i < 10; i++) { mv += bodenMessen(64); if (!bodenDran) return "Bodensensor nicht angeschlossen – Kalibrierung abgebrochen"; delay(100); } mv /= 10;
      if (schritt == "trocken") { trockenMv = mv; prefs.putInt("trocken", mv); }
      else { nassMv = mv; prefs.putInt("nass", mv); }
      return "kalibriert " + schritt + " = " + mv + " mV" + (bodenKalibriert() ? " (Kalibrierung vollständig)" : "");
    }
    if (schritt == "loeschen") { trockenMv = nassMv = -1; prefs.remove("trocken"); prefs.remove("nass"); return "Kalibrierung gelöscht"; }
    return "unbekannter Kalibrierschritt";
  }
  if (typ == "blatt_offset") {
    float w = b["wert"] | blattOffset;
    if (w < -10 || w > 10) return "Offset außerhalb -10..10";
    blattOffset = w; prefs.putFloat("blattoff", w); return "Blatt-Offset = " + String(w, 1);
  }
  if (typ == "intervall") {
    int m = b["minuten"] | 0;
    if (m < 1 || m > 60) return "Intervall 1..60 min";
    intervallMin = m; prefs.putUInt("intervall", m); return "Intervall = " + String(m) + " min";
  }
  if (typ == "wach_bleiben") {
    int m = b["minuten"] | 5;
    m = constrain(m, 1, 60); wartungStarten(m * 60000UL);
    return "bleibe " + String(m) + " min wach";
  }
  if (typ == "schlafen") { wartungBis = millis(); return "schlafe ab jetzt"; }
  if (typ == "wlan") {
    String s = b["ssid"] | "", pw = b["passwort"] | "";
    if (!s.length()) return "ssid fehlt";
    if (s == ssid && pw == passwort && WiFi.status() == WL_CONNECTED) return "schon in " + s;
    rtcKanal = 0;
    if (wlanVerbinden(s, pw, 30000)) {
      if (s != ssid) { ssidAlt = ssid; passwortAlt = passwort; prefs.putString("ssid_alt", ssid); prefs.putString("pass_alt", passwort); }
      ssid = s; passwort = pw; prefs.putString("ssid", s); prefs.putString("pass", pw);
      rtcKopfIp = 0;   // im neuen Netz neu suchen
      return "WLAN gewechselt: " + s;
    }
    wlanVerbinden(ssid, passwort, 30000);
    return "WLAN " + s + " nicht erreichbar – zurück zum alten";
  }
  if (typ == "update") {
    String url = b["url"] | "";
    if (!url.startsWith("http://192.168.4.")) return "Update nur aus dem FloraSpec-Netz (http://192.168.4.x/…)";
    Serial.println("Update von " + url);
    WiFiClient c; httpUpdate.rebootOnUpdate(true);
    t_httpUpdate_return r = httpUpdate.update(c, url);
    return r == HTTP_UPDATE_NO_UPDATES ? "kein Update" : "Update fehlgeschlagen: " + httpUpdate.getLastErrorString();
  }
  if (typ == "netz_neu") {   // {"ssid","passwort"} vormerken oder {"verwerfen":true}
    if (b["verwerfen"] | false) { kandSsid = kandPass = ""; prefs.remove("kand_ssid"); prefs.remove("kand_pass"); return "vorgemerktes Netz verworfen"; }
    String s = b["ssid"] | "", pw = b["passwort"] | "";
    if (!s.startsWith("FloraSpec-") || pw.length() < 8 || pw.length() > 63) return "netz_neu: ssid/passwort ungültig";
    kandSsid = s; kandPass = pw; prefs.putString("kand_ssid", s); prefs.putString("kand_pass", pw);
    return "neues Netz-Passwort vorgemerkt";
  }
  if (typ == "neustart") { Serial.println("Neustart ..."); Serial.flush(); ESP.restart(); }
  return "unbekannter Befehl: " + typ;
}

// ---------- Messwert-Speicher ----------
uint32_t sensorUhr() { return (uint32_t)time(nullptr); }
void puffern() {   // aktuelle Messung aufheben (älteste fliegt raus, wenn voll)
  Eintrag e; e.t = sensorUhr(); e.frei = 0;
  e.t1 = dhtOk(0) ? (int16_t)lroundf(dhtWert[0].t * 10) : FEHLT; e.rf1 = dhtOk(0) ? (int16_t)lroundf(dhtWert[0].rf * 10) : FEHLT;
  e.t2 = dhtOk(1) ? (int16_t)lroundf(dhtWert[1].t * 10) : FEHLT; e.rf2 = dhtOk(1) ? (int16_t)lroundf(dhtWert[1].rf * 10) : FEHLT;
  e.mv = bodenMv >= 0 ? bodenMv : FEHLT;
  if (rtcPufferAnzahl == PUFFER_MAX) { rtcPufferStart = (rtcPufferStart + 1) % PUFFER_MAX; rtcPufferAnzahl--; }
  rtcPuffer[(rtcPufferStart + rtcPufferAnzahl) % PUFFER_MAX] = e; rtcPufferAnzahl++;
  Serial.printf("Kopf nicht erreichbar – Messung gespeichert (%u im Speicher)\n", rtcPufferAnzahl);
}
void wertOderNull(JsonArray a, int16_t v) { if (v == FEHLT) a.add(nullptr); else a.add(v / 10.0f); }

// ---------- Kopf ----------
bool imFloraNetz() { return WiFi.SSID().startsWith("FloraSpec-") && WiFi.gatewayIP() == IPAddress(192, 168, 4, 1); }
// Befehle vom Kopf nur annehmen, wenn er wirklich unser Kopf sein kann: außerhalb des FloraSpec-Netzes (Rückfall ins Heimnetz,
// Kopf per mDNS gefunden = fälschbar) nur harmlose Befehle und den Umzug zurück ins FloraSpec-Netz.
bool befehlVomKopfOk(JsonVariantConst b) {
  if (imFloraNetz()) return true;
  String typ = b["typ"] | "";
  if (typ == "update" || typ == "login" || typ == "netz_neu") return false;
  if (typ == "wlan") return String((const char*)(b["ssid"] | "")).startsWith("FloraSpec-");
  return true;
}

bool kopfSuchen() {   // im FloraSpec-Netz ist der Kopf das Gateway, sonst per mDNS
  IPAddress ip = imFloraNetz() ? WiFi.gatewayIP() : MDNS.queryHost(KOPF_HOST, 2000);
  rtcKopfIp = (uint32_t)ip;
  if (!rtcKopfIp) { letzteMeldung = "Kopf nicht gefunden"; return false; }
  Serial.println("Kopf gefunden: " + ip.toString());
  return true;
}

int kopfPost(const String& text, String& antwort, const char* pfad = "/api/melden") {
  HTTPClient h; h.setTimeout(4000); h.setConnectTimeout(2000);
  h.begin("http://" + IPAddress(rtcKopfIp).toString() + pfad);
  h.addHeader("Content-Type", "application/json");
  int code = h.POST(text);
  if (code == 200) antwort = h.getString();
  h.end();
  return code;
}

bool anKopfMelden() {
  if (WiFi.status() != WL_CONNECTED) { letzteMeldung = "kein WLAN"; if (!wartung) puffern(); return false; }
  if (!rtcKopfIp && !kopfSuchen()) { if (!wartung) puffern(); return false; }
  JsonDocument d; messwerteJson(d);
  d["gespeichert"] = rtcPufferAnzahl;
  String text, antwort; serializeJson(d, text);
  int code = kopfPost(text, antwort);
  if (code < 0 && kopfSuchen()) code = kopfPost(text, antwort);   // Kopf hat evtl. neue IP
  if (code != 200) { letzteMeldung = "Fehler " + String(code); rtcMeldungFehlerSerie++; if (!wartung) puffern(); return false; }
  letzteMeldung = "ok"; rtcMeldungFehlerSerie = 0;
  nachtragSenden();
  JsonDocument a;
  if (!deserializeJson(a, antwort))
    for (JsonVariantConst b : a["befehle"].as<JsonArrayConst>())
    {
      String typ = b["typ"] | "?";
      String r = befehlVomKopfOk(b) ? befehl(b) : String("abgelehnt (nicht im FloraSpec-Netz)");
      befehlAntwort = typ + ": " + r;
      Serial.println("Befehl vom Kopf: " + befehlAntwort);
    }
  return true;
}

void nachtragSenden() {   // gespeicherte Messungen in Paketen zu 40 nachliefern
  for (int paket = 0; paket < 10 && rtcPufferAnzahl; paket++) {
    int n = min((int)rtcPufferAnzahl, 40);
    JsonDocument d; d["id"] = geraeteId; d["blatt_offset_c"] = blattOffset;
    if (trockenMv > 0) d["trocken_mv"] = trockenMv;
    if (nassMv > 0) d["nass_mv"] = nassMv;
    JsonArray ea = d["eintraege"].to<JsonArray>();   // [alter_s, t1, rf1, t2, rf2, boden_mv]
    uint32_t jetzt = sensorUhr();
    for (int i = 0; i < n; i++) {
      Eintrag& e = rtcPuffer[(rtcPufferStart + i) % PUFFER_MAX];
      JsonArray z = ea.add<JsonArray>();
      z.add(jetzt - e.t); wertOderNull(z, e.t1); wertOderNull(z, e.rf1); wertOderNull(z, e.t2); wertOderNull(z, e.rf2);
      if (e.mv == FEHLT) z.add(nullptr); else z.add(e.mv);
    }
    String text, antwort; serializeJson(d, text);
    int code = kopfPost(text, antwort, "/api/nachtrag");
    if (code != 200) { Serial.printf("Nachtrag fehlgeschlagen (%d)\n", code); return; }
    rtcPufferStart = (rtcPufferStart + n) % PUFFER_MAX; rtcPufferAnzahl -= n;
    Serial.printf("%d gespeicherte Messungen nachgeliefert, %u übrig\n", n, rtcPufferAnzahl);
  }
}

// ---------- Web (nur im Wartungsmodus) ----------
bool webLaeuft = false;
void webEinrichten() {
  if (webLaeuft) return;
  webLaeuft = true;
  MDNS.addService("http", "tcp", 80); MDNS.addServiceTxt("http", "tcp", "geraet", "floraspec-sensor");
  server.on("/api/messwerte", HTTP_GET, [] {
    JsonDocument d; messwerteJson(d);
    d["kopf"] = rtcKopfIp ? IPAddress(rtcKopfIp).toString() : ""; d["letzte_meldung"] = letzteMeldung;
    d["wach_noch_s"] = (int32_t)(wartungBis - millis()) / 1000;
    String t; serializeJsonPretty(d, t); server.send(200, "application/json", t);
  });
  // Befehle nicht mehr direkt (ohne Login) – sie gehen über den Kopf: POST http://192.168.4.1/api/befehl?id=<sensor-id> (mit Login)
  server.onNotFound([] { server.send(404, "text/plain", "FloraSpec Sensor " VERSION " – /api/messwerte"); });
  server.begin();
}

void wartungStarten(uint32_t ms) {
  wartung = true; wartungBis = millis() + ms;
  webEinrichten();
  Serial.printf("Wartungsmodus: wach für %u s ('hilfe' für Befehle)\n", ms / 1000);
}

// ---------- Serielle Konsole ----------
void statusAusgeben() {
  JsonDocument d; messwerteJson(d);
  d["kopf"] = rtcKopfIp ? IPAddress(rtcKopfIp).toString() : ""; d["letzte_meldung"] = letzteMeldung;
  d["wach_noch_s"] = (int32_t)(wartungBis - millis()) / 1000;
  serializeJsonPretty(d, Serial); Serial.println();
}
void konsole() {
  if (!Serial.available()) return;
  String z = Serial.readStringUntil('\n'); z.trim();
  if (!z.length()) return;
  JsonDocument b;
  if (z == "status") { statusAusgeben(); return; }
  if (z == "hilfe") { Serial.println("Befehle: status | trocken | nass | kalib loeschen | offset <°C> | intervall <min> | wach <min> | schlafen | wlan <ssid>|<passwort> | neustart"); return; }
  if (z == "trocken" || z == "nass") { b["typ"] = "kalibrieren"; b["schritt"] = z; }
  else if (z == "kalib loeschen") { b["typ"] = "kalibrieren"; b["schritt"] = "loeschen"; }
  else if (z.startsWith("offset ")) { b["typ"] = "blatt_offset"; b["wert"] = z.substring(7).toFloat(); }
  else if (z.startsWith("intervall ")) { b["typ"] = "intervall"; b["minuten"] = z.substring(10).toInt(); }
  else if (z.startsWith("wach ")) { b["typ"] = "wach_bleiben"; b["minuten"] = z.substring(5).toInt(); }
  else if (z == "schlafen") b["typ"] = "schlafen";
  else if (z.startsWith("wlan ")) { int p = z.indexOf('|'); b["typ"] = "wlan"; b["ssid"] = z.substring(5, p < 0 ? z.length() : p); b["passwort"] = p < 0 ? "" : z.substring(p + 1); }
  else if (z == "neustart") b["typ"] = "neustart";
  else { Serial.println("unbekannt – 'hilfe' tippen"); return; }
  Serial.println(befehl(b));
}

// ---------- LED (blau an GPIO2) – immer aus ----------
void ledAus() { rtc_gpio_hold_dis(GPIO_NUM_2); pinMode(2, OUTPUT); digitalWrite(2, LOW); }
void ledAusImSchlaf() { digitalWrite(2, LOW); rtc_gpio_hold_en(GPIO_NUM_2); }

// ---------- Schlafen ----------
void schlafen(uint32_t wachSeitMs) {
  uint64_t ziel = (uint64_t)intervallMin * 60000ULL;
  uint64_t schlafMs = ziel > wachSeitMs + 1000 ? ziel - wachSeitMs : 1000;
  Serial.printf("Runde %u fertig (%s) – schlafe %llu s\n", rtcRunde, letzteMeldung.c_str(), schlafMs / 1000);
  Serial.flush();
  WiFi.disconnect(true); WiFi.mode(WIFI_OFF);
  ledAusImSchlaf();
  esp_sleep_enable_timer_wakeup(schlafMs * 1000ULL);
  esp_deep_sleep_start();
}

void setup() {
  uint32_t start = millis();
  ledAus();
  Serial.begin(115200);
  bool timerWeck = esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_TIMER;
  if (!timerWeck) { rtcKopfIp = 0; rtcWlanFehlerSerie = 0; rtcPufferStart = rtcPufferAnzahl = 0; rtcRunde = 0; rtcMeldungFehlerSerie = 0; rtcKanal = 0; rtcDhtFehler[0] = rtcDhtFehler[1] = 0; }
  rtcRunde++;

  uint64_t mac = ESP.getEfuseMac();   // Byte 0 = erstes MAC-Byte
  char id[16]; snprintf(id, sizeof id, "sensor-%02x%02x", (uint8_t)(mac >> 32), (uint8_t)(mac >> 40)); geraeteId = id;
  Serial.printf("\nFloraSpec Sensor %s (%s) Runde %u, %s\n", VERSION, id, rtcRunde, timerWeck ? "Weckruf" : "Start");

  prefs.begin("floraspec", false);
  trockenMv = prefs.getInt("trocken", -1); nassMv = prefs.getInt("nass", -1);
  blattOffset = prefs.getFloat("blattoff", -2.0);
  intervallMin = prefs.getUInt("intervall", 10);
  ssid = prefs.getString("ssid", WLAN_NAME); passwort = prefs.getString("pass", WLAN_PASSWORT);
  ssidAlt = prefs.getString("ssid_alt", ""); passwortAlt = prefs.getString("pass_alt", "");
  kandSsid = prefs.getString("kand_ssid", ""); kandPass = prefs.getString("kand_pass", "");

  analogSetPinAttenuation(PIN_BODEN, ADC_11db);
  for (auto& s : dht) s.begin();

  WiFi.mode(WIFI_STA); WiFi.setHostname(HOSTNAME);
  bool wlan = false;
  if (ssid.length()) {
    wlan = wlanVerbinden(ssid, passwort, timerWeck ? 12000 : 20000, timerWeck);
    if (!wlan) wlan = kandidatProbieren();   // Kopf hat das Netz-Passwort gewechselt?
    // Rückfall: nach 3 Runden ohne Netz einmal das vorige WLAN probieren (wird nicht gespeichert)
    if (!wlan && ssidAlt.length() && rtcWlanFehlerSerie >= 3 && rtcWlanFehlerSerie % 3 == 0) {
      Serial.println("Versuche Rückfall-WLAN " + ssidAlt);
      rtcKanal = 0; rtcKopfIp = 0;
      wlan = wlanVerbinden(ssidAlt, passwortAlt, 15000);
      rtcKanal = 0;   // beim nächsten Mal wieder das eigentliche Netz von vorn suchen
    }
    rtcWlanFehlerSerie = wlan ? 0 : rtcWlanFehlerSerie + 1;
    Serial.println(wlan ? "WLAN " + WiFi.localIP().toString() : "WLAN nicht verbunden");
  } else Serial.println("Kein WLAN eingerichtet – 'wlan <ssid>|<passwort>' tippen");
  if (wlan) MDNS.begin(HOSTNAME);

  while (millis() - start < 2200) delay(20);   // DHT22 braucht ~2 s nach dem Einschalten
  einmalMessen();

  if (!timerWeck) wartungStarten(WARTUNG_START_MS);
  anKopfMelden();
  if (!wartung) schlafen(millis() - start);
}

uint32_t letzteMessung = 0, letzteMeldungZeit = 0;
void loop() {   // nur im Wartungsmodus
  server.handleClient();
  konsole();
  if (millis() - letzteMessung >= WARTUNG_MESS_MS) { letzteMessung = millis(); messen(); }
  if (millis() - letzteMeldungZeit >= WARTUNG_MELDE_MS) {
    letzteMeldungZeit = millis();
    if (WiFi.status() != WL_CONNECTED && ssid.length() && !wlanVerbinden(ssid, passwort, 10000)) kandidatProbieren();
    anKopfMelden();
  }
  if ((int32_t)(millis() - wartungBis) >= 0) {
    Serial.println("Wartungsmodus vorbei");
    wartung = false; schlafen(0);
  }
  delay(2);
}
