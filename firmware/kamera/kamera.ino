// FloraSpec ESP – Kamera-Firmware v0.8.0 (neues Netz-Passwort vormerken: Befehl netz_neu; Sicherheit: Updates/Login nur aus dem FloraSpec-Netz, CSRF-Schutz; Bildeinstellungen vom Kopf; FloraSpec-Netz, Uhrzeit vom Kopf, Messwerte-Kopie, Webseite mit Login + ZIP je Tag)
// Ohne Uhrzeit (z. B. Kopf weg nach Stromausfall) fotografiert sie weiter: /fotos/ohne-zeit/<start>-<laufzeit_s>.jpg.
// Sobald sie wieder eine Uhrzeit bekommt, rechnet sie die Zeit dieser Fotos zurück und sortiert sie in die Tagesordner ein.
// Hardware: ESP32-S3 N16R8 + OV5640 mit Autofokus (Pinbelegung ESP32S3_EYE), SD-Karte über SD_MMC 1-Bit (39/38/40)
//
// Betrieb (Tiefschlaf-Zyklus, Standard alle 10 min):
//   aufwachen -> Kamera an, Autofokus einmal -> Foto (2560x1920) auf SD: /fotos/JJJJ-MM-TT/HH-MM-SS.jpg
//   -> beim Kopf melden (im FloraSpec-Netz = Gateway, sonst floraspec-kopf.local; Antwort enthält Uhrzeit + Befehle)
//   -> Messwerte-Tagesdateien vom Kopf auf die eigene SD kopieren (/daten/JJJJ-MM-TT.csv) -> Vorschau senden -> schlafen
// Wartungsmodus (wach, meldet alle 30 s): nach Einschalten/Reset 5 min, oder per Befehl {"typ":"wach_bleiben","minuten":N}
//   Webseite /  (Login vom Kopf), API: /api/status, /api/foto, /api/vorschau, /api/tage, /api/fotos?tag=, /datei?n=, /zip?tag=, /csv?tag=
//   Jeder Webzugriff verlängert die Wachzeit auf mindestens 5 min.
// Fotos werden nie gelöscht. Ist die SD voll (< 20 MB frei), wird nicht mehr gespeichert (Kopf warnt ab 90 %).
#include "esp_camera.h"
#include "ESP32_OV5640_AF.h"
#include <WiFi.h>
#include <ESPmDNS.h>
#include <WebServer.h>
#include <HTTPClient.h>
#include <HTTPUpdate.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <SD_MMC.h>
#include <esp_sleep.h>
#include <time.h>
#include <driver/gpio.h>
#include <sys/time.h>
#include <esp_rom_crc.h>
#include <vector>
#include <algorithm>
#include "seite.h"
// Kein Standard-WLAN in der Firmware (sie liegt auf der Kopf-SD). Ins FloraSpec-Netz kommt die Kamera über den Umzugsbefehl des Kopfes.
#define WLAN_NAME ""
#define WLAN_PASSWORT ""

#define VERSION "0.8.0"
const char* HOSTNAME = "floraspec-kamera";
const char* KOPF_HOST = "floraspec-kopf";
const uint32_t WARTUNG_START_MS = 5 * 60000UL, WARTUNG_MELDE_MS = 30000;
const uint64_t SD_RESERVE = 20ULL << 20;

// ---------- über den Tiefschlaf hinweg ----------
RTC_DATA_ATTR uint32_t rtcKopfIp = 0, rtcRunde = 0, rtcFotos = 0, rtcFotoFehler = 0;
RTC_DATA_ATTR uint8_t rtcBssid[6]; RTC_DATA_ATTR int32_t rtcKanal = 0;
RTC_DATA_ATTR uint32_t rtcWlanFehlerSerie = 0;
RTC_DATA_ATTR time_t rtcLetzteZeitsync = 0;
RTC_DATA_ATTR char rtcLetztesFoto[40] = "";

Preferences prefs;
WebServer server(80);
OV5640 ov5640;
String geraeteId, ssid, passwort, ssidAlt, passwortAlt, letzteMeldung = "noch keine";
String kandSsid, kandPass;   // vorgemerktes neues FloraSpec-Netz-Passwort (Befehl netz_neu)
String kandPruef() {
  if (!kandSsid.length()) return "";
  String t = kandSsid + ":" + kandPass; return String(esp_rom_crc32_le(0, (const uint8_t*)t.c_str(), t.length()), HEX);
}
String webBenutzer, webPasswort;   // Login der Webseite, kommt vom Kopf
uint32_t intervallMin = 10;
uint32_t startNr = 0;   // zählt jeden Kaltstart (Uhr beginnt dann wieder bei 0)
String einstText;   // Bildeinstellungen (JSON) – kommen vom Kopf, liegen in den Preferences
framesize_t fotoGroesse = FRAMESIZE_QSXGA; int fotoQualitaet = 10;
const framesize_t GROESSEN[] = { FRAMESIZE_QSXGA, FRAMESIZE_QXGA, FRAMESIZE_UXGA, FRAMESIZE_SXGA, FRAMESIZE_XGA, FRAMESIZE_SVGA, FRAMESIZE_VGA };
bool kameraOk = false, afOk = false, afAn = false, sdOk = false, wartung = false;
uint32_t wartungBis = 0;
int fokusStatus = -1; uint32_t fokusMs = 0;

// ---------- LEDs (RGB WS2812 an GPIO48, blaue LED an GPIO2) – immer aus ----------
void ledsAus() {
  gpio_hold_dis(GPIO_NUM_2);
  pinMode(2, OUTPUT); digitalWrite(2, LOW);
  rgbLedWrite(48, 0, 0, 0);
}
void ledsAusImSchlaf() {   // GPIO2 auch im Tiefschlaf auf LOW halten
  digitalWrite(2, LOW); gpio_hold_en(GPIO_NUM_2); gpio_deep_sleep_hold_en();
}

// ---------- Kamera ----------
bool kameraStart() {
  camera_config_t c = {};
  c.ledc_channel = LEDC_CHANNEL_0; c.ledc_timer = LEDC_TIMER_0;
  c.pin_d0 = 11; c.pin_d1 = 9; c.pin_d2 = 8; c.pin_d3 = 10; c.pin_d4 = 12; c.pin_d5 = 18; c.pin_d6 = 17; c.pin_d7 = 16;
  c.pin_xclk = 15; c.pin_pclk = 13; c.pin_vsync = 6; c.pin_href = 7;
  c.pin_sccb_sda = 4; c.pin_sccb_scl = 5; c.pin_pwdn = -1; c.pin_reset = -1;
  c.xclk_freq_hz = 20000000; c.pixel_format = PIXFORMAT_JPEG;
  c.frame_size = FRAMESIZE_QSXGA; c.jpeg_quality = 10; c.fb_count = 1;
  c.fb_location = CAMERA_FB_IN_PSRAM; c.grab_mode = CAMERA_GRAB_LATEST;
  esp_err_t e = esp_camera_init(&c);
  if (e != ESP_OK) { Serial.printf("Kamera-Start fehlgeschlagen: %s\n", esp_err_to_name(e)); return false; }
  sensor_t* s = esp_camera_sensor_get();
  ov5640.start(s);
  afOk = ov5640.focusInit() == 0;
  einstellungenAnwenden();
  return true;
}

void einstellungenAnwenden() {   // fehlende Werte = Standard des Treibers
  sensor_t* s = esp_camera_sensor_get();
  if (!s) return;
  JsonDocument e; deserializeJson(e, einstText.length() ? einstText : String("{}"));
  s->set_brightness(s, e["helligkeit"] | 0);
  s->set_contrast(s, e["kontrast"] | 0);
  s->set_saturation(s, e["saettigung"] | 0);
  s->set_sharpness(s, e["schaerfe"] | 0);
  s->set_denoise(s, e["entrauschen"] | 0);
  s->set_exposure_ctrl(s, e["auto_belichtung"] | 1);
  s->set_ae_level(s, e["belichtung"] | 0);
  if (!(e["auto_belichtung"] | 1)) s->set_aec_value(s, e["belichtungszeit"] | 300);
  s->set_gain_ctrl(s, e["auto_verstaerkung"] | 1);
  if (!(e["auto_verstaerkung"] | 1)) s->set_agc_gain(s, e["verstaerkung"] | 0);
  else s->set_gainceiling(s, (gainceiling_t)(int)(e["verstaerkung_max"] | 2));
  s->set_whitebal(s, e["auto_weiss"] | 1);
  s->set_wb_mode(s, e["weiss_modus"] | 0);
  s->set_special_effect(s, e["effekt"] | 0);
  s->set_lenc(s, e["objektivkorrektur"] | 1);
  s->set_hmirror(s, e["spiegeln"] | 0);
  s->set_vflip(s, e["kopfueber"] | 0);
  int g = constrain((int)(e["aufloesung"] | 0), 0, 6);
  fotoGroesse = GROESSEN[g]; fotoQualitaet = constrain((int)(e["qualitaet"] | 10), 4, 63);
  s->set_framesize(s, fotoGroesse); s->set_quality(s, fotoQualitaet);
  if (e["autofokus"].is<int>()) afAn = e["autofokus"] == 1;
}

void fokussieren() {   // Einzel-Autofokus, max. 3 s
  if (!afOk || !afAn) return;
  sensor_t* s = esp_camera_sensor_get();
  s->set_reg(s, 0x3023, 0xff, 0x01); s->set_reg(s, 0x3022, 0xff, 0x03);
  uint32_t t0 = millis();
  while ((fokusStatus = s->get_reg(s, 0x3029, 0xff)) != 0x10 && millis() - t0 < 3000) delay(50);
  fokusMs = millis() - t0;
  s->set_reg(s, 0x3023, 0xff, 0x01); s->set_reg(s, 0x3022, 0xff, 0x06);   // Position halten
}

camera_fb_t* bildHolen() {
  for (int i = 0; i < 2; i++) { camera_fb_t* f = esp_camera_fb_get(); if (f) esp_camera_fb_return(f); }   // Belichtung einschwingen
  return esp_camera_fb_get();
}

bool zeitOk() { return time(nullptr) > 1700000000; }
void fotosEinsortieren(long versatz);
void zeitSetzen(uint32_t t) {   // Uhrzeit vom Kopf übernehmen (die RTC driftet im Tiefschlaf)
  if (t < 1700000000) return;
  bool warOhne = !zeitOk();
  long abw = (long)t - (long)time(nullptr);
  if (abw > 1 || abw < -1) { timeval tv = { (time_t)t, 0 }; settimeofday(&tv, nullptr); Serial.printf("Uhrzeit vom Kopf (Abweichung %ld s)\n", abw); }
  rtcLetzteZeitsync = t;
  if (warOhne) fotosEinsortieren(abw);
}
// Fotos ohne Uhrzeit (Name <start>-<laufzeit_s>.jpg) mit dem jetzt bekannten Versatz in die Tagesordner verschieben.
// Nur Fotos seit dem jetzigen Kaltstart – bei älteren ist die Laufzeit-Uhr nicht mehr zuzuordnen, die bleiben liegen.
void fotosEinsortieren(long versatz) {
  if (!sdOk) return;
  File dir = SD_MMC.open("/fotos/ohne-zeit");
  if (!dir) return;
  std::vector<String> namen;
  for (File f = dir.openNextFile(); f; f = dir.openNextFile()) { String n = f.name(); f.close(); int p = n.lastIndexOf('/'); namen.push_back(p >= 0 ? n.substring(p + 1) : n); }
  dir.close();
  int verschoben = 0;
  for (auto& n : namen) {
    int strich = n.indexOf('-');
    if (strich < 1 || !n.endsWith(".jpg") || (uint32_t)n.substring(0, strich).toInt() != startNr) continue;
    time_t t = (time_t)(n.substring(strich + 1, n.length() - 4).toInt() + versatz);
    struct tm tt; localtime_r(&t, &tt);
    char ordner[24], datei[48];
    strftime(ordner, sizeof ordner, "/fotos/%Y-%m-%d", &tt);
    strftime(datei, sizeof datei, "/fotos/%Y-%m-%d/%H-%M-%S.jpg", &tt);
    SD_MMC.mkdir(ordner);
    if (SD_MMC.exists(datei)) { datei[strlen(datei) - 4] = 0; strcat(datei, "b.jpg"); }
    if (SD_MMC.rename("/fotos/ohne-zeit/" + n, datei)) verschoben++;
  }
  if (verschoben) Serial.printf("%d Fotos ohne Uhrzeit nachträglich einsortiert\n", verschoben);
}
String loginPruef() {   // Prüfsumme des Logins, damit der Kopf sieht, ob die Kamera aktuell ist
  if (!webPasswort.length()) return "";
  String t = webBenutzer + ":" + webPasswort;
  return String(esp_rom_crc32_le(0, (const uint8_t*)t.c_str(), t.length()), HEX);
}
uint64_t sdFrei() { return sdOk ? SD_MMC.totalBytes() - SD_MMC.usedBytes() : 0; }

bool fotoMachen() {
  if (!kameraOk) { rtcFotoFehler++; return false; }
  fokussieren();
  camera_fb_t* fb = bildHolen();
  if (!fb) { rtcFotoFehler++; Serial.println("Foto fehlgeschlagen"); return false; }
  bool ok = false;
  if (sdOk && sdFrei() > SD_RESERVE + fb->len) {
    char ordner[24], datei[40];
    if (zeitOk()) {
      struct tm t; time_t n = time(nullptr); localtime_r(&n, &t);
      strftime(ordner, sizeof ordner, "/fotos/%Y-%m-%d", &t);
      strftime(datei, sizeof datei, "/fotos/%Y-%m-%d/%H-%M-%S.jpg", &t);
    } else { strcpy(ordner, "/fotos/ohne-zeit"); snprintf(datei, sizeof datei, "/fotos/ohne-zeit/%u-%u.jpg", startNr, (unsigned)time(nullptr)); }
    SD_MMC.mkdir("/fotos"); SD_MMC.mkdir(ordner);
    File f = SD_MMC.open(datei, FILE_WRITE);
    if (f) { ok = f.write(fb->buf, fb->len) == fb->len; f.close(); }
    if (ok) { rtcFotos++; strncpy(rtcLetztesFoto, datei, sizeof rtcLetztesFoto - 1); }
    Serial.printf("Foto %ux%u %u KB, Fokus 0x%02X in %u ms -> %s %s\n", fb->width, fb->height, fb->len / 1024, fokusStatus, fokusMs, datei, ok ? "ok" : "FEHLER");
  } else Serial.println(sdOk ? "SD voll – Foto nicht gespeichert" : "keine SD – Foto nicht gespeichert");
  if (!ok) rtcFotoFehler++;
  esp_camera_fb_return(fb);
  return ok;
}

// ---------- JSON ----------
void statusJson(JsonDocument& d) {
  d["geraet"] = "kamera"; d["id"] = geraeteId; d["version"] = VERSION;
  d["runde"] = rtcRunde; d["intervall_min"] = intervallMin;
  d["modus"] = wartung ? "wartung" : "zyklus";
  d["naechste_meldung_s"] = wartung ? (int)(WARTUNG_MELDE_MS / 1000) : (int)(intervallMin * 60);
  d["ip"] = WiFi.localIP().toString(); d["rssi"] = WiFi.RSSI();
  d["kamera_ok"] = kameraOk; d["autofokus_ok"] = afOk; d["autofokus_an"] = afAn; d["fokus_status"] = fokusStatus; d["fokus_ms"] = fokusMs;
  d["fotos"] = rtcFotos; d["foto_fehler"] = rtcFotoFehler; d["letztes_foto"] = rtcLetztesFoto;
  d["sd_ok"] = sdOk;
  if (zeitOk()) d["zeit"] = (uint32_t)time(nullptr);
  if (wartung) d["wach_noch_s"] = max((int32_t)0, (int32_t)(wartungBis - millis()) / 1000);
  d["login_pruef"] = loginPruef();
  d["netz_neu_pruef"] = kandPruef();
  d["einst_pruef"] = einstText.length() ? String(esp_rom_crc32_le(0, (const uint8_t*)einstText.c_str(), einstText.length()), HEX) : String("");
  if (sdOk) {
    uint64_t gesamt = SD_MMC.totalBytes(), belegt = SD_MMC.usedBytes();
    d["sd_mb"] = (uint32_t)(gesamt >> 20); d["sd_belegt_mb"] = (uint32_t)(belegt >> 20);
    d["sd_prozent"] = roundf(1000.0f * belegt / gesamt) / 10;
  }
}

// ---------- WLAN / Kopf ----------
// Feste Adresse im FloraSpec-Netz (außerhalb des DHCP-Bereichs .2–.101 des Kopfes): Kameras .200–.249, aus der MAC.
// Grund: nach einem Neustart vergisst der Kopf seine DHCP-Vergaben und gab Adressen doppelt aus (Sensor = PC, Kamera = Sensor).
void ipFestlegen(const String& s) {
  if (s.startsWith("FloraSpec-")) WiFi.config(IPAddress(192, 168, 4, 200 + (uint8_t)(ESP.getEfuseMac() >> 40) % 50), IPAddress(192, 168, 4, 1), IPAddress(255, 255, 255, 0));
  else WiFi.config(IPAddress((uint32_t)0), IPAddress((uint32_t)0), IPAddress((uint32_t)0));   // Heimnetz: DHCP
}
bool wlanVerbinden(const String& s, const String& pw, uint32_t ms, bool schnell = false) {
  WiFi.disconnect(); delay(50);
  ipFestlegen(s);
  if (schnell && rtcKanal > 0) WiFi.begin(s.c_str(), pw.c_str(), rtcKanal, rtcBssid); else WiFi.begin(s.c_str(), pw.c_str());
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < ms) delay(50);
  if (WiFi.status() == WL_CONNECTED) { rtcKanal = WiFi.channel(); memcpy(rtcBssid, WiFi.BSSID(), 6); return true; }
  if (schnell && rtcKanal > 0) { rtcKanal = 0; return wlanVerbinden(s, pw, ms, false); }
  return false;
}
bool wlanWarten(uint32_t ms) {   // für den Zyklus: WLAN wurde schon früh gestartet
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < ms) delay(50);
  if (WiFi.status() == WL_CONNECTED) { rtcKanal = WiFi.channel(); memcpy(rtcBssid, WiFi.BSSID(), 6); return true; }
  rtcKanal = 0; return false;
}

// Neues Netz-Passwort: vorgemerkt per Befehl netz_neu, übernommen erst, wenn das alte nicht mehr geht (Kopf hat umgestellt).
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

void wartungStarten(uint32_t ms);
String befehl(JsonVariantConst b) {
  String typ = b["typ"] | "";
  if (typ == "intervall") {
    int m = b["minuten"] | 0; if (m < 1 || m > 240) return "Intervall 1..240 min";
    intervallMin = m; prefs.putUInt("intervall", m); return "Intervall = " + String(m) + " min";
  }
  if (typ == "wach_bleiben") { int m = constrain((int)(b["minuten"] | 5), 1, 60); wartungStarten(m * 60000UL); return "bleibe " + String(m) + " min wach"; }
  if (typ == "schlafen") { wartungBis = millis(); return "schlafe ab jetzt"; }
  if (typ == "autofokus") {
    afAn = b["an"] | false; prefs.putBool("af", afAn);
    return String("Autofokus ") + (afAn ? "an" : "aus") + (afOk ? "" : " (Kamera meldet keinen AF)");
  }
  if (typ == "fokus_frei") {   // Linse in Ruheposition (fern) – für Tests
    if (!afOk) return "kein Autofokus";
    sensor_t* se = esp_camera_sensor_get(); se->set_reg(se, 0x3023, 0xff, 0x01); se->set_reg(se, 0x3022, 0xff, 0x08); delay(500);
    return "Fokus freigegeben, Status 0x" + String(se->get_reg(se, 0x3029, 0xff), HEX);
  }
  if (typ == "foto") { bool ok = fotoMachen(); vorschauSenden(); return ok ? String("Foto ") + rtcLetztesFoto : String("Foto fehlgeschlagen"); }
  if (typ == "wlan") {
    String s = b["ssid"] | "", pw = b["passwort"] | "";
    if (!s.length()) return "ssid fehlt";
    if (s == ssid && pw == passwort && WiFi.status() == WL_CONNECTED) return "schon in " + s;
    rtcKanal = 0;
    if (wlanVerbinden(s, pw, 30000)) {
      if (s != ssid) { ssidAlt = ssid; passwortAlt = passwort; prefs.putString("ssid_alt", ssid); prefs.putString("pass_alt", passwort); }
      ssid = s; passwort = pw; prefs.putString("ssid", s); prefs.putString("pass", pw);
      rtcKopfIp = 0;
      return "WLAN gewechselt: " + s;
    }
    wlanVerbinden(ssid, passwort, 30000); return "WLAN " + s + " nicht erreichbar – zurück zum alten";
  }
  if (typ == "einstellungen") {
    String t; serializeJson(b["werte"], t);
    if (!b["werte"].is<JsonObjectConst>()) return "werte fehlen";
    einstText = t; prefs.putString("einst", t);
    if (kameraOk) { einstellungenAnwenden(); vorschauSenden(); }
    return "Bildeinstellungen übernommen";
  }
  if (typ == "login") {
    String u = b["benutzer"] | "", pw = b["passwort"] | "";
    if (!u.length() || pw.length() < 4) return "Benutzer/Passwort fehlt";
    webBenutzer = u; webPasswort = pw; prefs.putString("web_user", u); prefs.putString("web_pass", pw);
    return "Login gesetzt für " + u;
  }
  if (typ == "update") {
    String url = b["url"] | ""; if (!url.startsWith("http://192.168.4.")) return "Update nur aus dem FloraSpec-Netz (http://192.168.4.x/…)";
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
  if (typ == "neustart") { Serial.flush(); ESP.restart(); }
  return "unbekannter Befehl: " + typ;
}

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

String kopfUrl(const String& pfad) { return "http://" + IPAddress(rtcKopfIp).toString() + pfad; }
bool kopfSuchen() {   // im FloraSpec-Netz ist der Kopf das Gateway, sonst per mDNS
  IPAddress ip = imFloraNetz() ? WiFi.gatewayIP() : MDNS.queryHost(KOPF_HOST, 2000);
  rtcKopfIp = (uint32_t)ip;
  if (!rtcKopfIp) { letzteMeldung = "Kopf nicht gefunden"; return false; }
  return true;
}
int kopfPost(const String& text, String& antwort) {
  HTTPClient h; h.setTimeout(4000); h.setConnectTimeout(2000);
  h.begin("http://" + IPAddress(rtcKopfIp).toString() + "/api/melden");
  h.addHeader("Content-Type", "application/json");
  int code = h.POST(text); if (code == 200) antwort = h.getString(); h.end();
  return code;
}
bool anKopfMelden() {
  if (WiFi.status() != WL_CONNECTED) { letzteMeldung = "kein WLAN"; return false; }
  if (!rtcKopfIp && !kopfSuchen()) return false;
  JsonDocument d; statusJson(d);
  String text, antwort; serializeJson(d, text);
  int code = kopfPost(text, antwort);
  if (code < 0 && kopfSuchen()) code = kopfPost(text, antwort);
  if (code != 200) { letzteMeldung = "Fehler " + String(code); return false; }
  letzteMeldung = "ok";
  JsonDocument a;
  if (!deserializeJson(a, antwort) && imFloraNetz()) zeitSetzen(a["zeit"] | 0);
  if (!a.isNull()) for (JsonVariantConst b : a["befehle"].as<JsonArrayConst>())
    Serial.println("Befehl vom Kopf: " + (befehlVomKopfOk(b) ? befehl(b) : String("abgelehnt (nicht im FloraSpec-Netz): ") + (const char*)(b["typ"] | "?")));
  return true;
}

void zeitHolen() {   // nach dem Einschalten: Uhrzeit vor dem ersten Foto vom Kopf holen
  if (!rtcKopfIp && !kopfSuchen()) return;
  HTTPClient h; h.setTimeout(3000); h.setConnectTimeout(2000);
  h.begin(kopfUrl("/api/zeit"));
  if (h.GET() == 200) { JsonDocument d; if (!deserializeJson(d, h.getString())) zeitSetzen(d["zeit"] | 0); }
  h.end();
}

// ---------- Messwerte vom Kopf auf die eigene SD kopieren ----------
void datenAbgleich() {
  if (!sdOk || WiFi.status() != WL_CONNECTED || !rtcKopfIp) return;
  HTTPClient h; h.setTimeout(4000); h.setConnectTimeout(2000);
  h.begin(kopfUrl("/api/tage"));
  int code = h.GET();
  JsonDocument d;
  if (code == 200) deserializeJson(d, h.getString());
  h.end();
  if (code != 200) { Serial.printf("Datenabgleich: Kopf antwortet %d\n", code); return; }
  SD_MMC.mkdir("/daten");
  int geholt = 0;
  for (JsonObjectConst o : d.as<JsonArrayConst>()) {   // neueste zuerst, höchstens 3 Tage je Runde
    String tag = o["tag"] | ""; uint32_t groesse = o["bytes"] | 0;
    if (tag.length() != 10 || tag.indexOf('/') >= 0) continue;
    String pfad = "/daten/" + tag + ".csv";
    File f = SD_MMC.open(pfad); uint32_t lokal = f ? f.size() : 0; if (f) f.close();
    if (lokal == groesse) continue;
    if (geholt++ >= 3) break;
    HTTPClient g; g.setTimeout(8000); g.setConnectTimeout(2000);
    g.begin(kopfUrl("/api/verlauf?tag=" + tag));
    if (g.GET() == 200) {
      File t = SD_MMC.open("/daten/neu.tmp", FILE_WRITE);
      if (t) { int n = g.writeToStream(&t); t.close();
        if (n > 0) { SD_MMC.remove(pfad); SD_MMC.rename("/daten/neu.tmp", pfad); Serial.printf("Messwerte %s: %d Bytes\n", tag.c_str(), n); } }
    }
    g.end();
  }
}

// ---------- Vorschaubild ans Display (320x240) ----------
void vorschauSenden() {
  if (!kameraOk || WiFi.status() != WL_CONNECTED || !rtcKopfIp) return;
  sensor_t* s = esp_camera_sensor_get();
  s->set_framesize(s, FRAMESIZE_QVGA); s->set_quality(s, 12);
  camera_fb_t* fb = bildHolen();
  if (fb) {
    HTTPClient h; h.setTimeout(5000); h.setConnectTimeout(2000);
    h.begin(kopfUrl("/api/vorschau/" + geraeteId));   // Name im Pfad: bei rohem Body liest der Kopf keine URL-Argumente
    h.addHeader("Content-Type", "image/jpeg");
    int code = h.POST(fb->buf, fb->len); h.end();
    Serial.printf("Vorschau %u Bytes -> Kopf: %d\n", fb->len, code);
    esp_camera_fb_return(fb);
  }
  s->set_framesize(s, fotoGroesse); s->set_quality(s, fotoQualitaet);
}

// ---------- Web (nur Wartungsmodus) ----------
bool webLaeuft = false;
void wachHalten() {   // jeder Webzugriff hält die Kamera mindestens 5 min wach
  if (!wartung) return;
  uint32_t bis = millis() + 5 * 60000UL;
  if ((int32_t)(bis - wartungBis) > 0) wartungBis = bis;
}
bool herkunftOk() {   // fremde Webseiten (CSRF) und DNS-Rebinding abweisen; curl schickt keinen Origin
  String host = server.hostHeader(); int p = host.indexOf(':'); if (p >= 0) host = host.substring(0, p);
  String o = server.header("Origin");
  if ((!host.length() || IPAddress().fromString(host) || host.endsWith(".local")) && (!o.length() || o == "http://" + server.hostHeader())) return true;
  server.send(403, "text/plain", "fremde Herkunft"); return false;
}
bool erlaubt() {
  if (!herkunftOk()) return false;
  wachHalten();
  if (!webPasswort.length() || server.authenticate(webBenutzer.c_str(), webPasswort.c_str())) return true;
  server.requestAuthentication(BASIC_AUTH, "FloraSpec Kamera", "Login nötig (steht am Display unter Menü > Netz)");
  return false;
}
bool tagOk(const String& t) { return t.length() == 10 && t[4] == '-' && t[7] == '-' && t.indexOf('/') < 0 && t.indexOf("..") < 0; }

// ---------- ZIP eines Tages (Fotos + Messwerte, unkomprimiert, gestreamt) ----------
struct ZipEintrag { String name, pfad; uint32_t groesse, crc, offset; uint16_t zeit, datum; };
void le16(uint8_t*& p, uint16_t v) { *p++ = v; *p++ = v >> 8; }
void le32(uint8_t*& p, uint32_t v) { le16(p, v); le16(p, v >> 16); }
bool zipSenden(const String& tag) {
  std::vector<ZipEintrag> e;
  uint16_t datum = ((tag.substring(0, 4).toInt() - 1980) << 9) | (tag.substring(5, 7).toInt() << 5) | tag.substring(8, 10).toInt();
  File dir = SD_MMC.open("/fotos/" + tag);
  if (dir) {
    for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
      String n = f.name(); int p = n.lastIndexOf('/'); if (p >= 0) n = n.substring(p + 1);
      if (!f.isDirectory()) {
        uint16_t zeit = n.length() >= 8 ? (n.substring(0, 2).toInt() << 11) | (n.substring(3, 5).toInt() << 5) | (n.substring(6, 8).toInt() / 2) : 0;
        e.push_back({ tag + "/" + n, "/fotos/" + tag + "/" + n, (uint32_t)f.size(), 0, 0, zeit, datum });
      }
      f.close();
    }
    dir.close();
  }
  std::sort(e.begin(), e.end(), [](const ZipEintrag& a, const ZipEintrag& b) { return a.name < b.name; });
  File c = SD_MMC.open("/daten/" + tag + ".csv");
  if (c) { e.push_back({ tag + "/messwerte.csv", "/daten/" + tag + ".csv", (uint32_t)c.size(), 0, 0, 0, datum }); c.close(); }
  if (e.empty()) return false;
  uint32_t gesamt = 22;
  for (auto& z : e) gesamt += 30 + z.name.length() + z.groesse + 16 + 46 + z.name.length();
  server.sendHeader("Content-Disposition", "attachment; filename=\"floraspec-" + tag + ".zip\"");
  server.setContentLength(gesamt);
  server.send(200, "application/zip", "");
  WiFiClient cl = server.client();
  const size_t PUFFER = 32768;
  uint8_t* buf = (uint8_t*)ps_malloc(PUFFER);
  if (!buf) return true;
  uint32_t pos = 0; uint8_t kopf[64]; uint8_t* p;
  const uint16_t FLAGS = 0x0808;   // Datendeskriptor folgt + UTF-8-Namen
  bool ok = true;
  for (auto& z : e) {
    if (!ok) break;
    z.offset = pos;
    p = kopf; le32(p, 0x04034b50); le16(p, 20); le16(p, FLAGS); le16(p, 0); le16(p, z.zeit); le16(p, z.datum);
    le32(p, 0); le32(p, 0); le32(p, 0); le16(p, z.name.length()); le16(p, 0);
    cl.write(kopf, 30); cl.write((const uint8_t*)z.name.c_str(), z.name.length());
    pos += 30 + z.name.length();
    File f = SD_MMC.open(z.pfad);
    uint32_t crc = 0, rest = z.groesse;
    while (f && rest) {
      size_t n = f.read(buf, min((uint32_t)PUFFER, rest));
      if (!n) break;
      crc = esp_rom_crc32_le(crc, buf, n);
      if (cl.write(buf, n) != n) { ok = false; break; }
      rest -= n; pos += n;
    }
    if (f) f.close();
    if (rest && ok) { memset(buf, 0, min((uint32_t)PUFFER, rest)); while (rest) { size_t n = min((uint32_t)PUFFER, rest); crc = esp_rom_crc32_le(crc, buf, n); cl.write(buf, n); rest -= n; pos += n; } }
    z.crc = crc;
    p = kopf; le32(p, 0x08074b50); le32(p, crc); le32(p, z.groesse); le32(p, z.groesse);
    cl.write(kopf, 16); pos += 16;
    wachHalten();
  }
  uint32_t cdStart = pos, cdLaenge = 0;
  for (auto& z : e) {
    if (!ok) break;
    p = kopf; le32(p, 0x02014b50); le16(p, 20); le16(p, 20); le16(p, FLAGS); le16(p, 0); le16(p, z.zeit); le16(p, z.datum);
    le32(p, z.crc); le32(p, z.groesse); le32(p, z.groesse); le16(p, z.name.length()); le16(p, 0); le16(p, 0); le16(p, 0); le16(p, 0); le32(p, 0); le32(p, z.offset);
    cl.write(kopf, 46); cl.write((const uint8_t*)z.name.c_str(), z.name.length());
    cdLaenge += 46 + z.name.length();
  }
  p = kopf; le32(p, 0x06054b50); le16(p, 0); le16(p, 0); le16(p, e.size()); le16(p, e.size()); le32(p, cdLaenge); le32(p, cdStart); le16(p, 0);
  if (ok) cl.write(kopf, 22);
  free(buf);
  Serial.printf("ZIP %s: %u Dateien, %u MB %s\n", tag.c_str(), (unsigned)e.size(), gesamt >> 20, ok ? "gesendet" : "abgebrochen");
  return true;
}

void liveBild(framesize_t groesse) {
  sensor_t* s = esp_camera_sensor_get();
  if (groesse != fotoGroesse) s->set_framesize(s, groesse);
  camera_fb_t* fb = kameraOk ? bildHolen() : nullptr;
  if (!fb) { server.send(500, "text/plain", "kein Bild"); if (groesse != fotoGroesse) s->set_framesize(s, fotoGroesse); return; }
  server.setContentLength(fb->len); server.send(200, "image/jpeg", "");
  server.client().write(fb->buf, fb->len);
  esp_camera_fb_return(fb);
  if (groesse != fotoGroesse) s->set_framesize(s, fotoGroesse);
}
void webEinrichten() {
  if (webLaeuft) return;
  webLaeuft = true;
  MDNS.addService("http", "tcp", 80); MDNS.addServiceTxt("http", "tcp", "geraet", "floraspec-kamera");
  server.on("/", [] { if (erlaubt()) server.send_P(200, "text/html; charset=utf-8", SEITE); });
  server.on("/api/status", [] {
    if (!erlaubt()) return;
    JsonDocument d; statusJson(d); d["kopf"] = rtcKopfIp ? IPAddress(rtcKopfIp).toString() : ""; d["letzte_meldung"] = letzteMeldung;
    String t; serializeJsonPretty(d, t); server.send(200, "application/json", t);
  });
  server.on("/api/foto", [] { if (erlaubt()) { fokussieren(); liveBild(fotoGroesse); } });
  server.on("/api/vorschau", [] { if (erlaubt()) liveBild(FRAMESIZE_VGA); });
  server.on("/api/tage", [] {   // Tage mit Fotos oder Messwerten, neueste zuerst
    if (!erlaubt()) return;
    std::vector<String> tage;
    for (const char* ordner : { "/fotos", "/daten" }) {
      File dir = SD_MMC.open(ordner);
      if (!dir) continue;
      for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
        String n = f.name(); f.close();
        int p = n.lastIndexOf('/'); if (p >= 0) n = n.substring(p + 1);
        if (n.endsWith(".csv")) n = n.substring(0, n.length() - 4);
        if (tagOk(n) && std::find(tage.begin(), tage.end(), n) == tage.end()) tage.push_back(n);
      }
      dir.close();
    }
    std::sort(tage.begin(), tage.end(), [](const String& a, const String& b) { return a > b; });
    JsonDocument d; JsonArray a = d.to<JsonArray>();
    for (auto& t : tage) {
      JsonObject o = a.add<JsonObject>(); o["tag"] = t;
      o["messwerte"] = SD_MMC.exists("/daten/" + t + ".csv");
      o["fotos_ordner"] = SD_MMC.exists("/fotos/" + t);
    }
    String t; serializeJson(d, t); server.send(200, "application/json", t);
  });
  server.on("/api/fotos", [] {
    if (!erlaubt()) return;
    String tag = server.arg("tag");
    if (tag.indexOf("..") >= 0 || tag.indexOf('/') >= 0) { server.send(400, "text/plain", "tag?"); return; }
    File dir = SD_MMC.open(tag.length() ? "/fotos/" + tag : "/fotos");
    if (!dir) { server.send(404, "text/plain", "nichts da"); return; }
    JsonDocument d; JsonArray a = d.to<JsonArray>();
    for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
      String n = f.name(); int p = n.lastIndexOf('/'); if (p >= 0) n = n.substring(p + 1);
      JsonObject o = a.add<JsonObject>(); o["name"] = n; o["bytes"] = (uint32_t)f.size(); f.close();
    }
    dir.close();
    String t; serializeJson(d, t); server.send(200, "application/json", t);
  });
  server.on("/datei", [] {
    if (!erlaubt()) return;
    String n = server.arg("n");
    if (!n.startsWith("/fotos/") || n.indexOf("..") >= 0) { server.send(400, "text/plain", "nur /fotos/..."); return; }
    File f = SD_MMC.open(n); if (!f) { server.send(404, "text/plain", "fehlt"); return; }
    if (server.hasArg("dl")) server.sendHeader("Content-Disposition", "attachment; filename=\"" + n.substring(n.lastIndexOf('/') + 1) + "\"");
    server.streamFile(f, "image/jpeg"); f.close(); wachHalten();
  });
  server.on("/csv", [] {
    if (!erlaubt()) return;
    String tag = server.arg("tag");
    if (!tagOk(tag)) { server.send(400, "text/plain", "tag=JJJJ-MM-TT"); return; }
    File f = SD_MMC.open("/daten/" + tag + ".csv"); if (!f) { server.send(404, "text/plain", "keine Messwerte"); return; }
    server.sendHeader("Content-Disposition", "attachment; filename=\"messwerte-" + tag + ".csv\"");
    server.streamFile(f, "text/csv"); f.close();
  });
  server.on("/zip", [] {
    if (!erlaubt()) return;
    String tag = server.arg("tag");
    if (!tagOk(tag)) { server.send(400, "text/plain", "tag=JJJJ-MM-TT"); return; }
    if (!zipSenden(tag)) server.send(404, "text/plain", "nichts für " + tag);
  });
  static const char* KOPFZEILEN[] = { "Origin" };
  server.collectHeaders(KOPFZEILEN, 1);
  server.on("/api/befehl", HTTP_POST, [] {
    if (!erlaubt()) return;
    JsonDocument b;
    if (deserializeJson(b, server.arg("plain"))) { server.send(400, "text/plain", "kein JSON"); return; }
    String typ = b["typ"] | "";
    if (typ == "wlan" || typ == "update" || typ == "login" || typ == "netz_neu") { server.send(403, "text/plain", "nur über den Kopf"); return; }
    server.send(200, "text/plain", befehl(b));
  });
  server.begin();
}
void wartungStarten(uint32_t ms) {
  wartung = true; wartungBis = millis() + ms; webEinrichten();
  Serial.printf("Wartungsmodus: wach für %u s\n", ms / 1000);
}

// ---------- Schlafen ----------
void schlafen(uint32_t wachMs) {
  uint64_t ziel = (uint64_t)intervallMin * 60000ULL;
  uint64_t ms = ziel > wachMs + 1000 ? ziel - wachMs : 1000;
  Serial.printf("Runde %u fertig (%s) – schlafe %llu s\n", rtcRunde, letzteMeldung.c_str(), ms / 1000);
  Serial.flush();
  if (kameraOk) esp_camera_deinit();
  SD_MMC.end();
  WiFi.disconnect(true); WiFi.mode(WIFI_OFF);
  ledsAusImSchlaf();
  esp_sleep_enable_timer_wakeup(ms * 1000ULL);
  esp_deep_sleep_start();
}

void setup() {
  uint32_t start = millis();
  ledsAus();
  Serial.begin(115200);
  bool weck = esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_TIMER;
  if (!weck) { rtcKopfIp = 0; rtcWlanFehlerSerie = 0; rtcRunde = 0; rtcKanal = 0; rtcFotoFehler = 0; }
  rtcRunde++;
  uint64_t mac = ESP.getEfuseMac();
  char id[16]; snprintf(id, sizeof id, "kamera-%02x%02x", (uint8_t)(mac >> 32), (uint8_t)(mac >> 40)); geraeteId = id;
  Serial.printf("\nFloraSpec Kamera %s (%s) Runde %u, %s\n", VERSION, id, rtcRunde, weck ? "Weckruf" : "Start");
  setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1); tzset();

  prefs.begin("floraspec", false);
  intervallMin = prefs.getUInt("intervall", 10);
  afAn = prefs.getBool("af", false);
  startNr = prefs.getUInt("startnr", 0);
  einstText = prefs.getString("einst", "");
  if (!weck) { startNr++; prefs.putUInt("startnr", startNr); }
  ssid = prefs.getString("ssid", WLAN_NAME); passwort = prefs.getString("pass", WLAN_PASSWORT);
  ssidAlt = prefs.getString("ssid_alt", ""); passwortAlt = prefs.getString("pass_alt", "");
  kandSsid = prefs.getString("kand_ssid", ""); kandPass = prefs.getString("kand_pass", "");
  webBenutzer = prefs.getString("web_user", ""); webPasswort = prefs.getString("web_pass", "");

  // WLAN früh starten, läuft parallel zu Kamera und Autofokus
  WiFi.mode(WIFI_STA); WiFi.setHostname(HOSTNAME);
  if (ssid.length()) {
    ipFestlegen(ssid);
    if (weck && rtcKanal > 0) WiFi.begin(ssid.c_str(), passwort.c_str(), rtcKanal, rtcBssid);
    else WiFi.begin(ssid.c_str(), passwort.c_str());
  }
  SD_MMC.setPins(39, 38, 40);
  sdOk = SD_MMC.begin("/sdcard", true);
  kameraOk = kameraStart();
  Serial.printf("Kamera %s, Autofokus %s, SD %s\n", kameraOk ? "ok" : "FEHLER", afOk ? "ok" : "FEHLER", sdOk ? "ok" : "FEHLT");

  bool wlan = ssid.length() && wlanWarten(weck ? 10000 : 20000);
  if (!wlan && ssid.length() && weck) wlan = wlanVerbinden(ssid, passwort, 8000);   // Router gewechselt?
  if (!wlan) wlan = kandidatProbieren();   // Kopf hat das Netz-Passwort gewechselt?
  if (!wlan && ssidAlt.length() && rtcWlanFehlerSerie >= 3 && rtcWlanFehlerSerie % 3 == 0) {   // Rückfall ins vorige WLAN
    Serial.println("Versuche Rückfall-WLAN " + ssidAlt);
    rtcKanal = 0; rtcKopfIp = 0;
    wlan = wlanVerbinden(ssidAlt, passwortAlt, 15000);
    rtcKanal = 0;
  }
  rtcWlanFehlerSerie = wlan ? 0 : rtcWlanFehlerSerie + 1;
  Serial.println(wlan ? "WLAN " + WiFi.localIP().toString() : "WLAN nicht verbunden");
  if (wlan) {
    MDNS.begin(HOSTNAME);
    if (!zeitOk()) zeitHolen();   // sonst kommt die Uhrzeit mit der Antwort auf die Meldung
  }
  fotoMachen();
  if (!weck) wartungStarten(WARTUNG_START_MS);
  anKopfMelden();
  datenAbgleich();
  vorschauSenden();
  if (!wartung) schlafen(millis() - start);
}

uint32_t letzteMeldungZeit = 0, letzterAbgleich = 0;
void loop() {   // nur im Wartungsmodus
  server.handleClient();
  if (millis() - letzteMeldungZeit >= WARTUNG_MELDE_MS) {
    letzteMeldungZeit = millis();
    if (WiFi.status() != WL_CONNECTED && ssid.length() && !wlanVerbinden(ssid, passwort, 10000)) kandidatProbieren();
    anKopfMelden();
    if (millis() - letzterAbgleich > 10 * 60000UL || !letzterAbgleich) { letzterAbgleich = millis(); datenAbgleich(); }
  }
  if ((int32_t)(millis() - wartungBis) >= 0) { wartung = false; Serial.println("Wartungsmodus vorbei"); schlafen(0); }
  delay(2);
}
