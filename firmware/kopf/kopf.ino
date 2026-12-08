// FloraSpec ESP – Kopf-Firmware v0.12.0 (Bodensensor-Assistent + Startfrage, Namen für die Fühler, Netz-Passwort ändern, flackerfreie Übersicht; Sicherheit: Geräte-Zugang nur aus dem FloraSpec-Netz, kein Login-Bypass, CSRF-/Rebinding-Schutz; VPD-Profile, Fühler-Kalibrierung mit Referenzgerät; Kamera-Bildeinstellungen, Webseite im Display-Stil; eigenes FloraSpec-Netz, Nachträge vom Sensor, Anzeige-Knopf, Firmware-Ablage)
// BOOT-Knopf (GPIO0): Anzeige aus/an – der Kopf läuft im Hintergrund weiter. Bei dunkler Anzeige weckt auch Antippen.
// Firmware-Ablage: POST /api/firmware/sensor.bin (Login, Datei im Body) -> SD /firmware/, Geräte laden GET /firmware/<name>.
// USB-Konsole 115200 Baud: "hilfe".
// Hardware: ESP32-2432S028R („Cheap Yellow Display“, ILI9341 320x240, XPT2046-Touch, SD, RGB-LED)
//
// - empfängt Messwerte der Sensoren: POST /api/melden  (Antwort: {"befehle":[...]} aus der Warteschlange)
// - zeigt sie an (Kachel je DHT22 mit VPD-Ampel, Bodenfeuchte, Sensorstatus)
// - warnt, wenn sich ein Sensor länger als 20 min nicht meldet (rote Statuszeile + rote LED)
// - speichert jede Meldung als CSV-Zeile auf der SD: /daten/JJJJ-MM-TT.csv
// - Lese-API: GET /api/status, GET /api/verlauf?tag=JJJJ-MM-TT; Befehl einreihen: POST /api/befehl?id=<sensor-id>
// Netz (ab 0.6.0): der Kopf spannt das WLAN „FloraSpec-xxxx“ auf (192.168.4.1), Sensor und Kamera sind nur dort.
//   Handy/PC wählen sich dort ein: Webseite http://192.168.4.1 (Login am Display unter Menü > Netz).
//   Heimnetz (optional): Modus „nur Uhrzeit“ = einmal am Tag kurz verbinden und Uhrzeit holen, „dauerhaft“ = bleibt verbunden.
//   Uhrzeit außerdem vom Browser (jede geöffnete Webseite) und notfalls von der Kamera (deren Uhr läuft im Tiefschlaf weiter).
//   Geräte, die sich noch über das Heimnetz melden, bekommen automatisch den Umzugsbefehl ins FloraSpec-Netz.
#define LGFX_USE_V1
#include <LovyanGFX.hpp>
#include <SPI.h>
#include <SD.h>
#include <WiFi.h>
#include <ESPmDNS.h>
#include <WebServer.h>
#include <uri/UriRegex.h>
#include <ArduinoJson.h>
#include <time.h>
#include <Preferences.h>
#include <HTTPUpdate.h>
#include <esp_sntp.h>
#include <esp_rom_crc.h>
#include <sys/time.h>
#include <vector>
#include <algorithm>
#include "schriften.h"
#include "seite.h"
// Kein Heim-WLAN in der Firmware – es steht in den Preferences (Display: Menü > Netz > Heimnetz > Wählen).
#define WLAN_NAME ""
#define WLAN_PASSWORT ""

#define VERSION "0.12.1"
#define GUARD_VERSION "0.1.1"   // Version des Gesamtsystems FloraSpec Guard (Repo-Release)
const char* HOSTNAME = "floraspec-kopf";
const uint32_t WARN_NACH_MS = 20 * 60000UL;
struct Roh { int a, b; };
// (Aufzählungen hier oben, weil die Arduino-IDE Funktionsköpfe an den Dateianfang setzt)
enum TastZweck { T_WLAN, T_NAME, T_NETZPASS };
enum BodenSchritt { BK_START, BK_WECKEN, BK_TROCKEN, BK_TROCKEN_MISST, BK_NASS, BK_NASS_MISST, BK_FERTIG };
bool neuZeichnen = true;
bool bodenOk = false;   // Bodensensor laut letzter Meldung kalibriert (Preferences "boden_ok") -> keine Startfrage
bool vorschauNeu = false;
Preferences prefs;
String wlanSsid, wlanPass;                 // Heimnetz (Preferences, sonst wlan_daten.h)
String neuSsid, neuPass;                   // Heimnetz in Prüfung
String apSsid, apPass, webUser, webPass;   // FloraSpec-Netz und Login der Webseiten
int heimModus = 1;                         // 0 = kein Heimnetz, 1 = nur Uhrzeit (täglich), 2 = dauerhaft
bool umzug = false;                        // Geräte werden noch aus dem Heimnetz ins FloraSpec-Netz geholt
int apKanal = 1;
const IPAddress AP_IP(192, 168, 4, 1);
String zeitQuelle; time_t zeitGestellt = 0;
volatile bool ntpNeu = false; bool ntpGemacht = false;
enum HeimZustand { HEIM_AUS, HEIM_VERBINDE, HEIM_VERBUNDEN };
HeimZustand heimZ = HEIM_AUS; uint32_t heimSeit = 0, naechsterHeimVersuch = 0;
String updateUrl;
const int MAX_GERAETE = 4;
struct Geraet {
  String id;
  JsonDocument daten;        // letzte Meldung
  uint32_t empfangenMs = 0;  // millis() der letzten Meldung
  time_t empfangenZeit = 0;
  JsonDocument befehle;      // Warteschlange (Array)
  bool live = false;         // seit dem Neustart selbst gemeldet (nicht nur von SD geladen)
  bool imNetz = false;       // zuletzt über das FloraSpec-Netz gemeldet
  uint32_t wachBisMs = 0;    // Kamera im Wartungsmodus: wach bis (millis), 0 = schläft
  IPAddress quelle;          // tatsächliche Absender-IP der letzten Meldung (nicht das selbst gemeldete "ip")
};


// ---------- Display ----------
class LGFX : public lgfx::LGFX_Device {
  lgfx::Panel_ILI9341 panel; lgfx::Bus_SPI bus; lgfx::Light_PWM light;
public:
  LGFX() {
    { auto c = bus.config(); c.spi_host = SPI2_HOST; c.spi_mode = 0; c.freq_write = 40000000; c.freq_read = 16000000;
      c.pin_sclk = 14; c.pin_mosi = 13; c.pin_miso = 12; c.pin_dc = 2; bus.config(c); panel.setBus(&bus); }
    { auto c = panel.config(); c.pin_cs = 15; c.pin_rst = -1; c.pin_busy = -1; c.panel_width = 240; c.panel_height = 320;
      c.readable = true; c.invert = false; c.rgb_order = false; c.bus_shared = false; panel.config(c); }
    { auto c = light.config(); c.pin_bl = 21; c.invert = false; c.freq = 44100; c.pwm_channel = 7; light.config(c); panel.setLight(&light); }
    setPanel(&panel);
  }
};
LGFX lcd;
LGFX_Sprite kachel(&lcd);
// Flackerfrei: Kopfzeile, Bodenkachel, Statuszeile usw. erst in einen Speicher zeichnen, dann in einem Rutsch aufs Display.
// (Vorher: Fläche löschen, dann neu beschriften – das sah man als kurzes Aufblitzen, alle 15 s und bei jeder Meldung.)
// Der Streifen nutzt den Speicher der Fühler-Kachel mit (156 x 108 Pixel) – es wird ja immer nur eins nach dem anderen gezeichnet.
LGFX_Sprite streifen(&lcd);
const int KACHEL_PX = 156 * 108;
LGFX_Sprite* flaeche(int w, int h) {
  if (!kachel.getBuffer() || w * h > KACHEL_PX) return nullptr;
  streifen.setBuffer(kachel.getBuffer(), w, h, 16);
  return &streifen;
}
String kuerzen(LovyanGFX& d, String t, int px) {   // Text auf px Breite kürzen (aktuelle Schrift), mit "…"
  if (d.textWidth(t) <= px) return t;
  while (t.length() && d.textWidth(t + "…") > px) { int l = t.length() - 1; while (l > 0 && (t[l] & 0xC0) == 0x80) l--; t.remove(l); }
  return t + "…";
}

// Farben
const uint16_t HINTERGRUND = 0x0841, KACHEL = 0x18E3, TEXT = TFT_WHITE, GEDIMMT = 0x8410;
const uint16_t GRUEN = 0x2E89, GELB = 0xFE60, ROT = 0xE8E4, BLAU = 0x3D9F;

// ---------- Touch (XPT2046 per Bit-Bang, siehe PLAN.md) ----------
const int T_CLK = 25, T_MOSI = 32, T_MISO = 39, T_CS = 33;
int tauschen = 0; float kx = -0.0896, dx = 331.5, ky = -0.0671, dy = 256.7;   // Standard = Messung vom 07.12.
uint16_t xptRaw(uint8_t cmd) {
  for (int i = 7; i >= 0; i--) { digitalWrite(T_MOSI, (cmd >> i) & 1); digitalWrite(T_CLK, LOW); delayMicroseconds(5); digitalWrite(T_CLK, HIGH); delayMicroseconds(5); }
  digitalWrite(T_MOSI, LOW); digitalWrite(T_CLK, LOW);
  uint16_t v = 0;
  for (int i = 15; i >= 0; i--) { digitalWrite(T_CLK, HIGH); delayMicroseconds(5); digitalWrite(T_CLK, LOW); delayMicroseconds(5); v |= digitalRead(T_MISO) << i; }
  return v >> 4;
}
int median5(uint8_t cmd, int &spanne) {
  int v[5]; for (int i = 0; i < 5; i++) v[i] = xptRaw(cmd);
  for (int i = 1; i < 5; i++) for (int j = i; j > 0 && v[j] < v[j - 1]; j--) { int t = v[j]; v[j] = v[j - 1]; v[j - 1] = t; }
  spanne = v[3] - v[1]; return v[2];
}
bool beruehrt(int &sx, int &sy) {
  digitalWrite(T_CS, LOW);
  int z = xptRaw(0xB1) + 4095 - xptRaw(0xC1);
  bool ok = z >= 600;
  if (ok) {
    int sa, sb; Roh q;
    q.a = median5(0x91, sa); q.b = median5(0xD1, sb);
    int z2 = xptRaw(0xB1) + 4095 - xptRaw(0xC0);
    if (z2 < 600 || sa > 40 || sb > 40) ok = false;
    else {
      int rx = tauschen ? q.b : q.a, ry = tauschen ? q.a : q.b;
      sx = constrain((int)(kx * rx + dx), 0, 319); sy = constrain((int)(ky * ry + dy), 0, 239);
    }
  } else xptRaw(0xD0);
  digitalWrite(T_CS, HIGH);
  return ok;
}

// ---------- SD ----------
SPIClass sdspi(VSPI);
bool sdOk = false;

// ---------- Sensoren ----------
// ---------- Kamera-Bildeinstellungen (Kopf ist die Quelle, Kamera bekommt sie per Befehl "einstellungen") ----------
struct KamFeld { const char* key; const char* name; int min, max, schritt, standard; const char* texte; };   // texte: "|"-getrennt
const KamFeld KAM_FELDER[] = {
  { "helligkeit", "Helligkeit", -3, 3, 1, 0, nullptr },
  { "kontrast", "Kontrast", -3, 3, 1, 0, nullptr },
  { "saettigung", "Sättigung", -4, 4, 1, 0, nullptr },
  { "schaerfe", "Schärfe", -3, 3, 1, 0, nullptr },
  { "entrauschen", "Entrauschen", 0, 8, 1, 0, nullptr },
  { "auto_belichtung", "Belichtung auto", 0, 1, 1, 1, "aus|an" },
  { "belichtung", "Belichtung +/-", -5, 5, 1, 0, nullptr },
  { "belichtungszeit", "Belichtungszeit fest", 0, 1200, 50, 300, nullptr },
  { "auto_verstaerkung", "Verstärkung auto", 0, 1, 1, 1, "aus|an" },
  { "verstaerkung_max", "Verstärkung max", 0, 6, 1, 2, "2x|4x|8x|16x|32x|64x|128x" },
  { "verstaerkung", "Verstärkung fest", 0, 30, 1, 0, nullptr },
  { "auto_weiss", "Weißabgleich auto", 0, 1, 1, 1, "aus|an" },
  { "weiss_modus", "Weißabgleich", 0, 4, 1, 0, "Auto|Sonne|Wolken|Büro|Zuhause" },
  { "effekt", "Effekt", 0, 6, 1, 0, "keiner|Negativ|Grau|Rot|Grün|Blau|Sepia" },
  { "objektivkorrektur", "Objektivkorrektur", 0, 1, 1, 1, "aus|an" },
  { "spiegeln", "Spiegeln", 0, 1, 1, 0, "aus|an" },
  { "kopfueber", "Kopfüber", 0, 1, 1, 0, "aus|an" },
  { "aufloesung", "Auflösung", 0, 6, 1, 0, "2560x1920|2048x1536|1600x1200|1280x1024|1024x768|800x600|640x480" },
  { "qualitaet", "JPEG-Qualität", 4, 40, 2, 10, nullptr },
  { "autofokus", "Autofokus", 0, 1, 1, 0, "aus|an" },
};
const int KAM_ANZAHL = sizeof(KAM_FELDER) / sizeof(KAM_FELDER[0]);
int kamWert[KAM_ANZAHL]; bool kamGesetzt = false;
String kamText(int i) {
  const KamFeld& f = KAM_FELDER[i]; int v = kamWert[i];
  if (!f.texte) return (v > 0 && f.min < 0 ? "+" : "") + String(v);
  String t = f.texte; int k = v - f.min, a = 0;
  for (int n = 0; n < k; n++) { a = t.indexOf('|', a); if (a < 0) return String(v); a++; }
  int e = t.indexOf('|', a); return t.substring(a, e < 0 ? t.length() : e);
}
String kamJson() { JsonDocument d; for (int i = 0; i < KAM_ANZAHL; i++) d[KAM_FELDER[i].key] = kamWert[i]; String t; serializeJson(d, t); return t; }
String kamPruef() { String t = kamJson(); return String(esp_rom_crc32_le(0, (const uint8_t*)t.c_str(), t.length()), HEX); }

Geraet geraete[MAX_GERAETE];
int anzahlGeraete = 0;
Geraet* geraetFinden(const String& id, bool anlegen) {
  for (int i = 0; i < anzahlGeraete; i++) if (geraete[i].id == id) return &geraete[i];
  if (!anlegen || anzahlGeraete >= MAX_GERAETE) return nullptr;
  geraete[anzahlGeraete].id = id; geraete[anzahlGeraete].befehle.to<JsonArray>();
  return &geraete[anzahlGeraete++];
}
Geraet* geraetVomTyp(const char* typ) {
  for (int i = 0; i < anzahlGeraete; i++) if (geraete[i].daten["geraet"] == typ) return &geraete[i];
  return nullptr;
}
Geraet* hauptSensor() {   // der Sensor, der sich zuletzt gemeldet hat
  Geraet* best = nullptr;
  for (int i = 0; i < anzahlGeraete; i++)
    if (geraete[i].daten["geraet"] == "sensor" && (!best || millis() - geraete[i].empfangenMs < millis() - best->empfangenMs)) best = &geraete[i];
  return best;
}
void geraetVergessen(int i) {
  if (sdOk) SD.remove("/geraete/" + geraete[i].id + ".json");
  for (int k = i; k < anzahlGeraete - 1; k++) {
    geraete[k].id = geraete[k + 1].id; geraete[k].daten = geraete[k + 1].daten;
    geraete[k].empfangenMs = geraete[k + 1].empfangenMs; geraete[k].empfangenZeit = geraete[k + 1].empfangenZeit;
    geraete[k].befehle = geraete[k + 1].befehle;
    geraete[k].live = geraete[k + 1].live; geraete[k].imNetz = geraete[k + 1].imNetz; geraete[k].wachBisMs = geraete[k + 1].wachBisMs;
    geraete[k].quelle = geraete[k + 1].quelle;
  }
  anzahlGeraete--;
  geraete[anzahlGeraete].id = ""; geraete[anzahlGeraete].daten.clear(); geraete[anzahlGeraete].empfangenMs = 0;
  geraete[anzahlGeraete].live = geraete[anzahlGeraete].imNetz = false; geraete[anzahlGeraete].wachBisMs = 0;
  geraete[anzahlGeraete].quelle = IPAddress(); geraete[anzahlGeraete].empfangenZeit = 0; geraete[anzahlGeraete].befehle.clear();
}
bool idOk(const String& id) {   // Geräte-IDs: nur a-z, 0-9, '-', 1..24 Zeichen (landen in Dateinamen, CSV und Webseite)
  if (!id.length() || id.length() > 24) return false;
  for (char c : id) if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
  return true;
}
bool befehlWartet(Geraet* g, const char* typ) {
  for (JsonVariantConst b : g->befehle.as<JsonArrayConst>()) if (b["typ"] == typ) return true;
  return false;
}
void befehlEinreihen(Geraet* g, JsonDocument& b) {   // gleichen Typ ersetzen statt doppelt einreihen
  JsonArray a = g->befehle.as<JsonArray>();
  for (int k = a.size() - 1; k >= 0; k--) if (a[k]["typ"] == b["typ"]) a.remove(k);
  a.add(b);
}
void kamSenden(Geraet* k) {
  if (!k) return;
  JsonDocument b; b["typ"] = "einstellungen";
  JsonDocument w; deserializeJson(w, kamJson()); b["werte"] = w;
  befehlEinreihen(k, b);
}
void kamLaden() {
  for (int i = 0; i < KAM_ANZAHL; i++) kamWert[i] = KAM_FELDER[i].standard;
  if (!prefs.isKey("kam_einst")) return;
  JsonDocument d; deserializeJson(d, prefs.getString("kam_einst", "{}"));
  for (int i = 0; i < KAM_ANZAHL; i++) if (d[KAM_FELDER[i].key].is<int>()) kamWert[i] = constrain((int)d[KAM_FELDER[i].key], KAM_FELDER[i].min, KAM_FELDER[i].max);
  kamGesetzt = true;
}
void kamSpeichern() {   // speichern und der Kamera schicken (wartet sie schon, wird der Befehl ersetzt)
  prefs.putString("kam_einst", kamJson()); kamGesetzt = true;
  kamSenden(geraetVomTyp("kamera"));
}
bool kamUebernommen() { Geraet* k = geraetVomTyp("kamera"); return k && String((const char*)(k->daten["einst_pruef"] | "")) == kamPruef(); }

// ---------- Hilfen ----------
bool zeitOk() { return time(nullptr) > 1700000000; }
String komma(float v, int stellen) { String s = String(v, stellen); s.replace('.', ','); return s; }
String dauerText(uint32_t s) {
  if (s < 60) return "gerade eben";
  if (s < 3600) return "vor " + String(s / 60) + " min";
  if (s < 86400) return "vor " + String(s / 3600) + " h " + String((s % 3600) / 60) + " min";
  return "vor " + String(s / 86400) + " Tagen";
}
// ---------- VPD-Profile (Ampel der VPD-Anzeige, Blatt-VPD in kPa) ----------
// Cannabis-Richtwerte aus gängigen VPD-Tabellen (Züchter-/Händlerseiten, 12/2026): Keimling 0,4–0,8, Wachstum 0,8–1,2,
// frühe Blüte 1,0–1,3, Blüte 1,2–1,5, späte Blüte 1,3–1,6 kPa. Gelb = bis 0,2 kPa daneben, darüber hinaus rot.
struct VpdProfil { const char* name; float gruenMin, gruenMax, gelbMin, gelbMax; int tMin, tMax, rfMin, rfMax; };
const VpdProfil VPD_PROFILE[] = {
  { "Allgemein",   0.8, 1.2, 0.4, 1.6,  0,  0,  0,  0 },
  { "Keimung",     0.4, 0.8, 0.3, 1.0, 22, 26, 65, 80 },
  { "Wachstum",    0.8, 1.2, 0.6, 1.4, 22, 28, 55, 70 },
  { "Frühe Blüte", 1.0, 1.3, 0.8, 1.5, 21, 27, 50, 60 },
  { "Blüte",       1.2, 1.5, 1.0, 1.7, 20, 26, 45, 55 },
  { "Späte Blüte", 1.3, 1.6, 1.1, 1.8, 18, 24, 40, 50 },
};
const int VPD_ANZAHL = sizeof(VPD_PROFILE) / sizeof(VPD_PROFILE[0]);
int vpdProfil = 0;
uint16_t vpdFarbe(float v) {
  const VpdProfil& p = VPD_PROFILE[vpdProfil];
  if (v < p.gelbMin || v > p.gelbMax) return ROT;
  if (v < p.gruenMin || v > p.gruenMax) return GELB;
  return GRUEN;
}
// ---------- Namen der Fühler (Preferences "namen": ["…","…","…"], leer = Standard) ----------
const char* NAME_STANDARD[3] = { "Fühler 1", "Fühler 2", "Boden" };
const int NAME_MAX_BYTES = 32;
String namen[3];
String nameVon(int i) { return namen[i].length() ? namen[i] : String(NAME_STANDARD[i]); }
String nameSauber(String t) {   // Steuerzeichen und ; (CSV) raus, Länge begrenzen, UTF-8 nicht mitten im Zeichen abschneiden
  String r; for (unsigned i = 0; i < t.length(); i++) { uint8_t c = t[i]; if (c >= 0x20 && c != ';' && c != 0x7F) r += (char)c; }
  r.trim();
  if (r.length() > NAME_MAX_BYTES) { int l = NAME_MAX_BYTES; while (l > 0 && (r[l] & 0xC0) == 0x80) l--; r = r.substring(0, l); r.trim(); }
  return r;
}
void namenLaden() { JsonDocument d; deserializeJson(d, prefs.getString("namen", "[]")); for (int i = 0; i < 3; i++) namen[i] = nameSauber(d[i] | ""); }
void namenSpeichern() { JsonDocument d; JsonArray a = d.to<JsonArray>(); for (int i = 0; i < 3; i++) a.add(namen[i]); String t; serializeJson(d, t); prefs.putString("namen", t); neuZeichnen = true; }

String bereich(float a, float b, int stellen) { return komma(a, stellen) + "-" + komma(b, stellen); }
void led(bool r, bool g, bool b) { digitalWrite(4, !r); digitalWrite(16, !g); digitalWrite(17, !b); }
String zufallsWort(int n) {   // ohne verwechselbare Zeichen (0/O, 1/l/I)
  const char* z = "abcdefghjkmnpqrstuvwxyz23456789"; String s;
  for (int i = 0; i < n; i++) s += z[esp_random() % strlen(z)];
  return s;
}
String loginPruef() { String t = webUser + ":" + webPass; return String(esp_rom_crc32_le(0, (const uint8_t*)t.c_str(), t.length()), HEX); }
bool imApNetz(IPAddress ip) { return ip[0] == AP_IP[0] && ip[1] == AP_IP[1] && ip[2] == AP_IP[2]; }
String zeitText(time_t t, const char* format) { char s[32] = ""; struct tm tt; localtime_r(&t, &tt); strftime(s, sizeof s, format, &tt); return s; }

// ---------- Uhrzeit ----------
void zeitSetzen(time_t t, long usek, const String& quelle) {
  if (t < 1700000000) return;
  long abw = (long)(t - time(nullptr));
  if (abw > 1 || abw < -1 || quelle != "Kamera") { timeval tv = { t, usek }; settimeofday(&tv, nullptr); }
  if (abw > 1 || abw < -1) Serial.printf("Uhrzeit von %s (Abweichung %ld s)\n", quelle.c_str(), abw);
  zeitQuelle = quelle; zeitGestellt = t; neuZeichnen = true;
}
void ntpRueckruf(struct timeval* tv) { ntpNeu = true; }   // läuft im lwIP-Task – nur Merker setzen
void ntpStarten() { configTzTime("CET-1CEST,M3.5.0,M10.5.0/3", "fritz.box", "pool.ntp.org"); }   // startet sofort einen Abgleich

// ---------- Heimnetz (nur für Uhrzeit bzw. später den FloraSpec-Server) ----------
void apKanalMerken() {   // der Access Point läuft immer auf dem Kanal des Heimnetzes
  int k = WiFi.channel();
  if (k > 0 && k != apKanal) { apKanal = k; prefs.putInt("kanal", k); }
}
void heimTrennen() { WiFi.disconnect(false, false); heimZ = HEIM_AUS; }
void heimStarten() {
  WiFi.begin(wlanSsid.c_str(), wlanPass.c_str());
  heimZ = HEIM_VERBINDE; heimSeit = millis();
}
bool heimDauerhaft() { return heimModus == 2 || umzug; }
void heimSchritt() {   // aus loop(), blockiert nie
  bool verbunden = WiFi.status() == WL_CONNECTED;
  if (!wlanSsid.length() || heimModus == 0) { if (heimZ != HEIM_AUS || verbunden) heimTrennen(); return; }
  switch (heimZ) {
    case HEIM_AUS:
      if ((int32_t)(millis() - naechsterHeimVersuch) >= 0) heimStarten();
      break;
    case HEIM_VERBINDE:
      if (verbunden) { heimZ = HEIM_VERBUNDEN; heimSeit = millis(); apKanalMerken(); ntpGemacht = false; ntpStarten();
        Serial.println("Heimnetz verbunden: " + WiFi.localIP().toString()); neuZeichnen = true; }
      else if (millis() - heimSeit > 15000) {   // Heimnetz nicht da – später wieder (Suche stört kurz den eigenen Funk)
        heimTrennen(); naechsterHeimVersuch = millis() + (heimDauerhaft() ? 5 * 60000UL : 60 * 60000UL); }
      break;
    case HEIM_VERBUNDEN:
      if (!verbunden) { heimTrennen(); naechsterHeimVersuch = millis() + 30000; neuZeichnen = true; break; }
      if (!heimDauerhaft() && (ntpGemacht || millis() - heimSeit > 30000)) {   // nur Uhrzeit: wieder raus
        heimTrennen(); naechsterHeimVersuch = millis() + (ntpGemacht ? 24 * 3600000UL : 60 * 60000UL);
        Serial.println(ntpGemacht ? "Uhrzeit geholt, Heimnetz getrennt" : "keine Uhrzeit bekommen, Heimnetz getrennt");
        neuZeichnen = true;
      }
      break;
  }
}

// ---------- VPD (für nachgelieferte Messungen) ----------
float svp(float t) { return 0.61078f * expf(17.27f * t / (t + 237.3f)); }
float vpdLuft(float t, float rf) { return svp(t) * (1 - rf / 100); }
float vpdBlatt(float t, float rf, float offset) { return svp(t + offset) - svp(t) * rf / 100; }
float runden(float v, int stellen) { float m = stellen == 1 ? 10 : 100; return roundf(v * m) / m; }

// ---------- Fühler-Kalibrierung mit Referenzgerät ----------
// Einträge (Preferences "kalib"), ältester zuerst:
//   [{"z":unixzeit,"t":Referenz °C|null,"r":Referenz %|null,"f":[[t_roh,rf_roh]|null, [..]|null]}, …]
// Korrektur je Fühler und Größe: 1 Punkt = Versatz; ab 2 Punkten Ausgleichsgerade (kleinste Quadrate, Steigung 0,8–1,2),
// liegen die Rohwerte zu dicht beieinander (< 1 °C bzw. < 3 % rF), bleibt es beim mittleren Versatz.
// Der Sensor schickt weiter Rohwerte; der Kopf korrigiert (Anzeige, Webseite, CSV) und behält die Rohwerte.
const int KAL_MAX = 12;
JsonDocument kalib;
struct Gerade { float a = 1, b = 0; int n = 0; };
Gerade kal[2][2];   // [Fühler][0 = Temperatur, 1 = Luftfeuchte]
void kalibRechnen() {
  for (int i = 0; i < 2; i++) for (int g = 0; g < 2; g++) {
    float xs[KAL_MAX], ys[KAL_MAX]; int n = 0;
    for (JsonObjectConst e : kalib.as<JsonArrayConst>()) {
      JsonVariantConst ref = e[g ? "r" : "t"], roh = e["f"][i];
      if (n < KAL_MAX && ref.is<float>() && roh.is<JsonArrayConst>()) { xs[n] = roh[g]; ys[n] = ref; n++; }
    }
    Gerade k; k.n = n;
    if (n) {
      float mx = 0, my = 0, lo = xs[0], hi = xs[0];
      for (int j = 0; j < n; j++) { mx += xs[j]; my += ys[j]; lo = min(lo, xs[j]); hi = max(hi, xs[j]); }
      mx /= n; my /= n;
      if (n >= 2 && hi - lo >= (g ? 3.0f : 1.0f)) {
        float sxx = 0, sxy = 0;
        for (int j = 0; j < n; j++) { sxx += (xs[j] - mx) * (xs[j] - mx); sxy += (xs[j] - mx) * (ys[j] - my); }
        k.a = constrain(sxy / sxx, 0.8f, 1.2f);
      }
      k.b = my - k.a * mx;
    }
    kal[i][g] = k;
  }
}
void kalAnwenden(int i, float tr, float rr, float& t, float& r) {
  t = kal[i][0].a * tr + kal[i][0].b;
  r = constrain(kal[i][1].a * rr + kal[i][1].b, 0.0f, 100.0f);
}
String kalText(int i, int g) {   // z. B. "+0,4 °C (1)" oder "×1,03 -0,6 (3)"
  const Gerade& k = kal[i][g];
  if (!k.n) return "keine";
  String b = (k.b >= 0 ? "+" : "") + komma(k.b, 1);
  return (k.a == 1.0f ? b + (g ? " %" : " °C") : "×" + komma(k.a, 3) + " " + b) + " (" + String(k.n) + ")";
}
void korrigieren(JsonDocument& d) {   // idempotent: Rohwerte bleiben in temp_roh / rf_roh
  if (d["geraet"] != "sensor") return;
  float off = d["blatt_offset_c"] | -2.0f;
  for (int i = 0; i < 2; i++) {
    JsonObject o = d["dht"][i];
    if (o.isNull() || !(o["ok"] | false)) continue;
    if (!o["temp_roh"].is<float>()) { o["temp_roh"] = (float)o["temp_c"]; o["rf_roh"] = (float)o["rf_prozent"]; }
    float t, r; kalAnwenden(i, o["temp_roh"], o["rf_roh"], t, r);
    o["temp_c"] = runden(t, 1); o["rf_prozent"] = runden(r, 1);
    o["vpd_luft_kpa"] = runden(vpdLuft(t, r), 2); o["vpd_blatt_kpa"] = runden(vpdBlatt(t, r, off), 2);
    o["kalibriert"] = kal[i][0].n > 0 || kal[i][1].n > 0;
  }
}
void kalibLaden() {
  if (deserializeJson(kalib, prefs.getString("kalib", "[]")) || !kalib.is<JsonArray>()) kalib.to<JsonArray>();
  kalibRechnen();
}
void alleKorrigieren() { for (int i = 0; i < anzahlGeraete; i++) korrigieren(geraete[i].daten); }
uint32_t alterS(Geraet* g) { return (millis() - g->empfangenMs) / 1000; }
void kalibSpeichern() {
  String t; serializeJson(kalib, t); prefs.putString("kalib", t);
  kalibRechnen(); alleKorrigieren(); neuZeichnen = true;
}
String kalibHinzu(float t, float r, const bool nutzen[2]) {   // "" = gespeichert, sonst Fehlertext
  Geraet* g = hauptSensor();
  if (!g) return "noch keine Messwerte vom Sensor";
  if (isnan(t) && isnan(r)) return "Temperatur oder Feuchte eingeben";
  if (!isnan(t) && (t < -10 || t > 60)) return "Temperatur unplausibel";
  if (!isnan(r) && (r < 1 || r > 100)) return "Feuchte unplausibel (1-100)";
  if (alterS(g) > 30 * 60) return "Messwert älter als 30 min";
  JsonDocument e; e["z"] = zeitOk() ? (uint32_t)time(nullptr) : 0;
  if (isnan(t)) e["t"] = nullptr; else e["t"] = runden(t, 1);
  if (isnan(r)) e["r"] = nullptr; else e["r"] = runden(r, 1);
  JsonArray f = e["f"].to<JsonArray>(); int n = 0;
  for (int i = 0; i < 2; i++) {
    JsonObject o = g->daten["dht"][i];
    if (nutzen[i] && !o.isNull() && (o["ok"] | false) && o["temp_roh"].is<float>()) {
      JsonArray p = f.add<JsonArray>(); p.add((float)o["temp_roh"]); p.add((float)o["rf_roh"]); n++;
    } else f.add(nullptr);
  }
  if (!n) return "kein Fühler mit gültigem Messwert gewählt";
  JsonArray a = kalib.as<JsonArray>();
  while (a.size() >= KAL_MAX) a.remove(0);   // ältester Punkt fällt raus
  a.add(e);
  kalibSpeichern();
  Serial.println("Kalibrierpunkt gespeichert: " + String(e["t"].isNull() ? "-" : komma(e["t"], 1)) + " °C, " + String(e["r"].isNull() ? "-" : komma(e["r"], 1)) + " %");
  return "";
}
bool kalibLoeschen(int nr) {
  JsonArray a = kalib.as<JsonArray>();
  if (nr < 0 || nr >= (int)a.size()) return false;
  a.remove(nr); kalibSpeichern(); return true;
}


// ---------- CSV ----------
// Spalten 0-12 wie bisher (korrigierte Werte), 13 = Herkunft ("nachtrag" oder leer), 14-17 = Rohwerte der Fühler
const char* CSV_KOPF = "zeit;geraet;t1_c;rf1;vpd1_luft;vpd1_blatt;t2_c;rf2;vpd2_luft;vpd2_blatt;boden_mv;boden_prozent;rssi;herkunft;t1_roh;rf1_roh;t2_roh;rf2_roh";
void kameraCsv(Geraet& g) {
  if (!sdOk) return;
  char datei[40], zeit[24];
  if (zeitOk()) {
    struct tm t; time_t n = time(nullptr); localtime_r(&n, &t);
    strftime(datei, sizeof datei, "/daten/kamera-%Y-%m-%d.csv", &t);
    strftime(zeit, sizeof zeit, "%Y-%m-%d %H:%M:%S", &t);
  } else { strcpy(datei, "/daten/kamera-ohne-zeit.csv"); snprintf(zeit, sizeof zeit, "laufzeit %lus", millis() / 1000); }
  bool neu = !SD.exists(datei);
  File f = SD.open(datei, FILE_APPEND); if (!f) return;
  if (neu) f.println("zeit;geraet;fotos;foto_fehler;letztes_foto;sd_prozent;fokus_status;rssi");
  JsonDocument& d = g.daten;
  f.printf("%s;%s;%u;%u;%s;%.1f;%d;%d\n", zeit, g.id.c_str(), (unsigned)(d["fotos"] | 0), (unsigned)(d["foto_fehler"] | 0),
           (const char*)(d["letztes_foto"] | ""), (float)(d["sd_prozent"] | 0.0f), (int)(d["fokus_status"] | -1), (int)(d["rssi"] | 0));
  f.close();
}
void csvSchreiben(Geraet& g) {
  if (!sdOk) return;
  if (g.daten["geraet"] == "kamera") { kameraCsv(g); return; }
  if (g.daten["geraet"] != "sensor") return;
  char datei[32], zeit[24];
  if (zeitOk()) {
    struct tm t; time_t n = time(nullptr); localtime_r(&n, &t);
    strftime(datei, sizeof datei, "/daten/%Y-%m-%d.csv", &t);
    strftime(zeit, sizeof zeit, "%Y-%m-%d %H:%M:%S", &t);
  } else { strcpy(datei, "/daten/ohne-zeit.csv"); snprintf(zeit, sizeof zeit, "laufzeit %lus", millis() / 1000); }
  bool neu = !SD.exists(datei);
  File f = SD.open(datei, FILE_APPEND);
  if (!f) return;
  if (neu) f.println(CSV_KOPF);
  JsonDocument& d = g.daten;
  f.printf("%s;%s", zeit, g.id.c_str());
  for (int i = 0; i < 2; i++) {
    JsonObject o = d["dht"][i];
    if (o["ok"] | false) f.printf(";%.1f;%.1f;%.2f;%.2f", (float)o["temp_c"], (float)o["rf_prozent"], (float)o["vpd_luft_kpa"], (float)o["vpd_blatt_kpa"]);
    else f.print(";;;;");
  }
  if (d["boden"]["mv"].is<int>() && (int)d["boden"]["mv"] >= 0) f.printf(";%d;", (int)d["boden"]["mv"]);
  else f.print(";;");   // Bodensensor abgezogen (Sensor ab 0.7.0) -> Spalten leer
  if (d["boden"]["prozent"].is<float>()) f.printf("%.1f", (float)d["boden"]["prozent"]);
  f.printf(";%d;", (int)(d["rssi"] | 0));
  for (int i = 0; i < 2; i++) {
    JsonObject o = d["dht"][i];
    if ((o["ok"] | false) && o["temp_roh"].is<float>()) f.printf(";%.1f;%.1f", (float)o["temp_roh"], (float)o["rf_roh"]);
    else f.print(";;");
  }
  f.print("\n");
  f.close();
}

// ---------- Letzte Meldung je Gerät auf SD (übersteht Neustarts) ----------
void letzteSichern(Geraet& g) {
  if (!sdOk || !zeitOk()) return;
  JsonDocument d; d["zeit"] = (uint32_t)g.empfangenZeit; d["daten"] = g.daten;
  File f = SD.open("/geraete/" + g.id + ".json", FILE_WRITE);
  if (f) { serializeJson(d, f); f.close(); }
}
bool letzteGeladen = false;
void letzteLaden() {   // erst wenn die Uhrzeit stimmt, sonst ist das Alter unbekannt
  letzteGeladen = true;
  if (!sdOk) return;
  File dir = SD.open("/geraete");
  if (!dir) return;
  time_t jetzt = time(nullptr);
  for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
    JsonDocument d;
    if (deserializeJson(d, f)) { f.close(); continue; }
    f.close();
    String id = d["daten"]["id"] | "";
    uint32_t zeit = d["zeit"] | 0;
    if (!id.length() || !zeit || zeit > (uint32_t)jetzt) continue;
    Geraet* g = geraetFinden(id, true);
    if (!g || g->empfangenMs) continue;   // inzwischen schon live gemeldet
    g->daten = d["daten"]; korrigieren(g->daten); g->empfangenZeit = zeit;
    g->empfangenMs = (millis() - (uint32_t)(jetzt - zeit) * 1000UL) | 1;   // Alter rückrechnen
    Serial.printf("Letzte Meldung von %s geladen (vor %lu s)\n", id.c_str(), (unsigned long)(jetzt - zeit));
  }
  dir.close();
  neuZeichnen = true;
}

// ---------- Web ----------
WebServer server(80);
// Vorschaubild der Kamera (rohes JPEG im Body) -> erst Zwischendatei, umbenannt im Abschluss-Handler
const uint32_t VORSCHAU_MAX = 300 * 1024, FIRMWARE_MAX = 3 * 1024 * 1024;
bool uploadZuGross = false;
void vorschauFertig(String idAusPfad) {
    if (!geraeteZugang()) { SD.remove("/vorschau/eingang.tmp"); return; }
    if (uploadZuGross) { SD.remove("/vorschau/eingang.tmp"); server.send(413, "text/plain", "Bild zu groß"); return; }
    String id = idAusPfad;
    if (!id.length()) {   // ältere Kamera-Firmware: an der Absender-IP erkennen (Kamera vor Sensor, IPs werden neu vergeben)
      String ip = server.client().remoteIP().toString();
      for (int i = 0; i < anzahlGeraete; i++) if (geraete[i].daten["ip"] == ip && (!id.length() || geraete[i].daten["geraet"] == "kamera")) id = geraete[i].id;
    }
    Geraet* absender = geraetVonIp();
    if (!sdOk || !idOk(id) || !absender || absender->id != id || !SD.exists("/vorschau/eingang.tmp")) {
      SD.remove("/vorschau/eingang.tmp");
      server.send(400, "text/plain", "id fehlt, unbekanntes Gerät oder kein Bild"); return; }
    SD.remove("/vorschau/" + id + ".jpg");
    SD.rename("/vorschau/eingang.tmp", "/vorschau/" + id + ".jpg");
    server.send(200, "text/plain", "ok");
    vorschauNeu = true;
}
void vorschauDaten() {
    static File f;
    HTTPRaw& r = server.raw();
    if (r.status == RAW_START) { uploadZuGross = false; if (sdOk && imApNetz(server.client().remoteIP()) && geraetVonIp()) { SD.mkdir("/vorschau"); f = SD.open("/vorschau/eingang.tmp", FILE_WRITE); } }
    else if (r.status == RAW_WRITE) { if (r.totalSize > VORSCHAU_MAX) { uploadZuGross = true; if (f) f.close(); } else if (f) f.write(r.buf, r.currentSize); }
    else if (r.status == RAW_END) { if (f) f.close(); }
    else if (r.status == RAW_ABORTED) { if (f) f.close(); SD.remove("/vorschau/eingang.tmp"); }
}

// ---------- Zugriffsschutz ----------
// Geräte-Schnittstellen (melden, nachtrag, vorschau) nur aus dem FloraSpec-Netz – aus dem Heimnetz nur während des Umzugs.
bool geraeteZugang() {
  if (imApNetz(server.client().remoteIP()) || umzug) return true;
  server.send(403, "text/plain", "nur im FloraSpec-Netz"); return false;
}
Geraet* geraetVonIp() {   // bekanntes Gerät, das sich seit dem Start von genau dieser Adresse gemeldet hat
  IPAddress ip = server.client().remoteIP();
  for (int i = 0; i < anzahlGeraete; i++) if (geraete[i].live && geraete[i].quelle == ip && (uint32_t)ip) return &geraete[i];
  return nullptr;
}
// Browser-Schutz: fremde Webseiten (CSRF) und DNS-Rebinding abweisen. curl/Geräte schicken keinen Origin.
bool herkunftOk() {
  String host = server.hostHeader(); int p = host.indexOf(':'); if (p >= 0) host = host.substring(0, p);
  host.toLowerCase();
  bool hostOk = !host.length() || host == HOSTNAME || host == String(HOSTNAME) + ".local" || IPAddress().fromString(host);
  String o = server.header("Origin");
  bool originOk = !o.length() || o == "http://" + server.hostHeader();
  if (hostOk && originOk) return true;
  server.send(403, "text/plain", "fremde Herkunft"); return false;
}
// Login nötig. geraetDarf = Sensor/Kamera dürfen ohne Login (nur Lesen: Messwerte, Firmware), erkannt an der echten Absender-IP.
bool erlaubt(bool geraetDarf = false) {
  if (!herkunftOk()) return false;
  if (geraetDarf && imApNetz(server.client().remoteIP()) && geraetVonIp()) return true;
  if (server.authenticate(webUser.c_str(), webPass.c_str())) return true;
  server.requestAuthentication(BASIC_AUTH, "FloraSpec", "Login steht am Display unter Menü > Netz");
  return false;
}
bool tagOk(const String& t) { return t.length() == 10 && t[4] == '-' && t[7] == '-' && t.indexOf('/') < 0 && t.indexOf('.') < 0; }
uint32_t wachNochS(Geraet& g) { return g.wachBisMs && (int32_t)(g.wachBisMs - millis()) > 0 ? (g.wachBisMs - millis()) / 1000 : 0; }
String kameraWecken(Geraet* k) {
  if (!k) return "keine Kamera bekannt";
  if (wachNochS(*k) > 60) return "Kamera ist wach";
  JsonDocument b; b["typ"] = "wach_bleiben"; b["minuten"] = 30; befehlEinreihen(k, b);
  int naechste = (int)(k->daten["naechste_meldung_s"] | 600) - (int)alterS(k);
  return naechste > 0 ? "wird geweckt – in spätestens " + String((naechste + 59) / 60) + " min" : "wird bei der nächsten Meldung geweckt";
}
// ---------- Netz-Passwort ändern ----------
// 1. Kopf merkt sich das neue Passwort (Preferences "ap_pass_neu") und schickt es allen bekannten Geräten (Befehl netz_neu).
// 2. Sensor/Kamera (ab 0.8.0) merken es sich vor, melden die Prüfsumme (netz_neu_pruef) zurück und bleiben beim alten.
// 3. Haben alle bestätigt (oder „Jetzt umstellen“), startet der Kopf sein Netz mit dem neuen Passwort neu. Die Geräte kommen
//    mit dem alten nicht mehr rein, probieren das vorgemerkte und übernehmen es.
String apPassNeu;
String netzNeuPruef() { String t = apSsid + ":" + apPassNeu; return String(esp_rom_crc32_le(0, (const uint8_t*)t.c_str(), t.length()), HEX); }
bool netzNeuBereit(Geraet& g) { return apPassNeu.length() && String((const char*)(g.daten["netz_neu_pruef"] | "")) == netzNeuPruef(); }
int netzNeuAnzahlBereit() { int n = 0; for (int i = 0; i < anzahlGeraete; i++) if (netzNeuBereit(geraete[i])) n++; return n; }
void netzNeuBefehl(Geraet* g, bool verwerfen) {
  JsonDocument b; b["typ"] = "netz_neu";
  if (verwerfen) b["verwerfen"] = true; else { b["ssid"] = apSsid; b["passwort"] = apPassNeu; }
  befehlEinreihen(g, b);
}
String passwortPruefen(const String& p) {   // WPA2: 8–63 druckbare ASCII-Zeichen
  if (p.length() < 8 || p.length() > 63) return "8 bis 63 Zeichen nötig";
  for (char c : p) if (c < 0x20 || c > 0x7E) return "keine Umlaute/ß/€/°";
  if (p == apPass) return "das ist schon das aktuelle Passwort";
  return "";
}
void netzNeuStarten(const String& p) {
  apPassNeu = p; prefs.putString("ap_pass_neu", p);
  for (int i = 0; i < anzahlGeraete; i++) netzNeuBefehl(&geraete[i], false);
  Serial.printf("Neues Netz-Passwort vorgemerkt (%s) – geht an %d Geräte\n", p.c_str(), anzahlGeraete);
  neuZeichnen = true;
}
void netzNeuAbbrechen() {
  for (int i = 0; i < anzahlGeraete; i++) netzNeuBefehl(&geraete[i], true);   // ersetzt einen noch wartenden netz_neu
  apPassNeu = ""; prefs.remove("ap_pass_neu");
  Serial.println("Netz-Passwort-Wechsel abgebrochen");
  neuZeichnen = true;
}
uint32_t netzUmgestelltMs = 0;
void netzUmstellen() {
  if (!apPassNeu.length()) return;
  apPass = apPassNeu; prefs.putString("ap_pass", apPass);
  apPassNeu = ""; prefs.remove("ap_pass_neu");
  for (int i = 0; i < anzahlGeraete; i++) {   // wer noch auf netz_neu wartet, kommt jetzt eh nicht mehr rein
    JsonArray a = geraete[i].befehle.as<JsonArray>();
    for (int k = a.size() - 1; k >= 0; k--) if (a[k]["typ"] == "netz_neu") a.remove(k);
  }
  bool ok = WiFi.softAP(apSsid.c_str(), apPass.c_str(), apKanal, 0, 8);   // neue Einstellung -> Netz startet neu
  Serial.printf("Netz-Passwort umgestellt (%s): NETZ ssid=%s pass=%s\n", ok ? "ok" : "FEHLER", apSsid.c_str(), apPass.c_str());
  netzUmgestelltMs = millis() | 1; neuZeichnen = true;
}

// ---------- Bodensensor kalibrieren (Assistent für Display und Webseite) ----------
// Der Sensor kann das selbst (Befehl kalibrieren trocken|nass|loeschen). Der Kopf weckt ihn (wach_bleiben 15 min, dann meldet er
// alle 10 s), führt durch die Schritte und liest das Ergebnis aus der ersten Meldung nach dem Abholen des Befehls
// (boden.trocken_mv / nass_mv; ab Sensor 0.8.0 zusätzlich befehl_antwort). Am Ende/Abbruch: schlafen.
const char* BK_NAMEN[] = { "start", "wecken", "trocken", "trocken_misst", "nass", "nass_misst", "fertig" };
BodenSchritt bk = BK_START;
uint32_t bkAbgeholtMs = 0, bkBefohlenMs = 0;
String bkFehler, bkSensorId, bkMeldung; int bkTrocken = -1, bkNass = -1;
bool bkNeu = false;   // Schritt gewechselt -> Display-Seite neu aufbauen
Geraet* bkSensor() { return bkSensorId.length() ? geraetFinden(bkSensorId, false) : hauptSensor(); }
bool sensorWach(Geraet* g) { return g && g->live && g->daten["modus"] == "wartung" && alterS(g) < 40; }
void bkSchritt(BodenSchritt s) { bk = s; bkNeu = true; }
void bkWecken(Geraet* g) { JsonDocument b; b["typ"] = "wach_bleiben"; b["minuten"] = 15; befehlEinreihen(g, b); }
bool bkUeberfaellig(Geraet* g) { return g && (int)alterS(g) > (int)(g->daten["naechste_meldung_s"] | 600) + 120; }   // Meldung bleibt aus
int bkNaechsteMeldungS(Geraet* g) { return g ? max(0, (int)(g->daten["naechste_meldung_s"] | 600) - (int)alterS(g)) : 0; }
String bkStarten() {
  Geraet* g = hauptSensor();
  if (!g) { bkFehler = "noch kein Sensor gemeldet"; bkNeu = true; return bkFehler; }
  bkSensorId = g->id; bkFehler = ""; bkMeldung = ""; bkTrocken = bkNass = -1; bkAbgeholtMs = 0;
  bkWecken(g);   // auch wenn er gerade wach ist: auf 15 min verlängern
  bkSchritt(sensorWach(g) ? BK_TROCKEN : BK_WECKEN);
  return "";
}
String bkMessen(bool nass) {
  Geraet* g = bkSensor();
  if (!g || bk == BK_START) return "erst starten";
  if (bk != (nass ? BK_NASS : BK_TROCKEN)) return nass ? "erst trocken messen" : "trocken ist schon gemessen";   // nur im passenden Schritt
  if (!sensorWach(g)) return "Sensor schläft – wird geweckt";
  if (!(g->daten["boden"]["angeschlossen"] | true)) { bkFehler = "Bodensensor nicht angeschlossen"; bkNeu = true; return bkFehler; }
  JsonDocument b; b["typ"] = "kalibrieren"; b["schritt"] = nass ? "nass" : "trocken"; befehlEinreihen(g, b);
  bkAbgeholtMs = 0; bkBefohlenMs = millis(); bkFehler = "";
  bkSchritt(nass ? BK_NASS_MISST : BK_TROCKEN_MISST);
  return "";
}
void bkEnde() {   // fertig oder abgebrochen: Sensor wieder schlafen lassen
  Geraet* g = bkSensor();
  if (g && bk != BK_START) {
    JsonArray a = g->befehle.as<JsonArray>();
    for (int k = a.size() - 1; k >= 0; k--) if (a[k]["typ"] == "kalibrieren" || a[k]["typ"] == "wach_bleiben") a.remove(k);
    JsonDocument b; b["typ"] = "schlafen"; befehlEinreihen(g, b);
  }
  bkSensorId = ""; bkFehler = ""; bkSchritt(BK_START);
}
String bkLoeschen() {
  Geraet* g = hauptSensor();
  if (!g) return "noch kein Sensor gemeldet";
  JsonDocument b; b["typ"] = "kalibrieren"; b["schritt"] = "loeschen"; befehlEinreihen(g, b);
  bkMeldung = sensorWach(g) ? "wird in ein paar Sekunden gelöscht" : "wird bei der nächsten Meldung gelöscht (spätestens in " + String((bkNaechsteMeldungS(g) + 59) / 60) + " min)";
  bkNeu = true;
  return bkMeldung;
}
void bkPruefen() {   // jede Sekunde aus loop()
  if (bk == BK_START || bk == BK_FERTIG) return;
  Geraet* g = bkSensor();
  if (!g) { bkFehler = "Sensor nicht mehr bekannt"; bkSchritt(BK_START); return; }
  if (bk == BK_WECKEN) { if (sensorWach(g)) bkSchritt(BK_TROCKEN); return; }
  if (bk == BK_TROCKEN || bk == BK_NASS) {   // Wachzeit abgelaufen? wieder wecken
    if (!sensorWach(g) && !befehlWartet(g, "wach_bleiben")) bkWecken(g);
    return;
  }
  bool nass = bk == BK_NASS_MISST;
  BodenSchritt zurueck = nass ? BK_NASS : BK_TROCKEN;
  if (!bkAbgeholtMs) {
    if (millis() - bkBefohlenMs > 60000) {
      JsonArray a = g->befehle.as<JsonArray>(); for (int k = a.size() - 1; k >= 0; k--) if (a[k]["typ"] == "kalibrieren") a.remove(k);
      bkFehler = "Sensor hat sich nicht gemeldet – nochmal messen"; bkSchritt(zurueck);
    }
    return;
  }
  if ((int32_t)(g->empfangenMs - bkAbgeholtMs) <= 0) {   // noch keine Meldung nach dem Abholen
    if (millis() - bkAbgeholtMs > 60000) { bkFehler = "keine Rückmeldung vom Sensor – nochmal messen"; bkSchritt(zurueck); }
    return;
  }
  JsonObject b = g->daten["boden"];
  String antwort = g->daten["befehl_antwort"] | "";
  int mv = b[nass ? "nass_mv" : "trocken_mv"] | -1;
  if (antwort.indexOf("abgebrochen") >= 0 || !(b["angeschlossen"] | true)) { bkFehler = "Bodensensor nicht angeschlossen – Stecker prüfen"; bkSchritt(zurueck); return; }
  if (mv <= 0) { bkFehler = "Messung kam nicht an – nochmal messen"; bkSchritt(zurueck); return; }
  if (nass) { bkNass = mv; bkSchritt(BK_FERTIG); } else { bkTrocken = mv; bkSchritt(BK_NASS); }
}
String bkBewertung() {   // nach beiden Messungen
  int sp = bkTrocken - bkNass;
  if (bkTrocken < 0 || bkNass < 0) return "";
  if (sp <= 100) return "Spanne zu klein (" + String(sp) + " mV) – war der Sensor wirklich im Wasser? Nochmal!";
  if (sp < 500) return "Spanne " + String(sp) + " mV – etwas klein, geht aber";
  return "Spanne " + String(sp) + " mV – gut";
}
void bodenJson(JsonDocument& d) {
  Geraet* g = bkSensor();
  d["schritt"] = BK_NAMEN[bk]; d["fehler"] = bkFehler; d["meldung"] = bkMeldung;
  if (bkTrocken > 0) d["neu_trocken_mv"] = bkTrocken;
  if (bkNass > 0) d["neu_nass_mv"] = bkNass;
  if (bk == BK_FERTIG) d["bewertung"] = bkBewertung();
  if (!g) return;
  JsonObject b = g->daten["boden"];
  d["sensor"] = g->id; d["wach"] = sensorWach(g); d["naechste_meldung_s"] = bkNaechsteMeldungS(g); d["alter_s"] = alterS(g);
  d["angeschlossen"] = b["angeschlossen"] | true;
  if (b["mv"].is<int>()) d["mv"] = (int)b["mv"];
  d["kalibriert"] = b["kalibriert"] | false;
  if (b["trocken_mv"].is<int>()) d["trocken_mv"] = (int)b["trocken_mv"];
  if (b["nass_mv"].is<int>()) d["nass_mv"] = (int)b["nass_mv"];
  d["wird_geweckt"] = befehlWartet(g, "wach_bleiben");
  d["ueberfaellig"] = bkUeberfaellig(g);
}

void webEinrichten() {
  server.on("/", HTTP_GET, [] { if (erlaubt()) server.send_P(200, "text/html; charset=utf-8", SEITE); });
  server.on("/api/zeit", HTTP_GET, [] {   // für Geräte (ohne Login)
    JsonDocument d; d["ok"] = zeitOk(); if (zeitOk()) d["zeit"] = (uint32_t)time(nullptr);
    String t; serializeJson(d, t); server.send(200, "application/json", t);
  });
  server.on("/api/zeit", HTTP_POST, [] {   // Browserzeit: {"ms": Date.now()}
    if (!erlaubt()) return;
    JsonDocument d;
    if (deserializeJson(d, server.arg("plain")) || !d["ms"].is<double>()) { server.send(400, "text/plain", "ms fehlt"); return; }
    double ms = d["ms"];
    zeitSetzen((time_t)(ms / 1000), (long)fmod(ms, 1000.0) * 1000, "Browser");
    server.send(200, "text/plain", "Uhrzeit übernommen");
  });
  server.on("/api/tage", HTTP_GET, [] {   // Tage mit Messwerten, neueste zuerst (Kamera kopiert sie)
    if (!erlaubt(true)) return;
    std::vector<std::pair<String, uint32_t>> tl;
    File dir = SD.open("/daten");
    if (dir) for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
      String name = f.name(); uint32_t gr = f.size(); f.close();
      int p = name.lastIndexOf('/'); if (p >= 0) name = name.substring(p + 1);
      if (name.length() == 14 && name.endsWith(".csv") && tagOk(name.substring(0, 10))) tl.push_back({ name.substring(0, 10), gr });
    }
    if (dir) dir.close();
    std::sort(tl.begin(), tl.end(), [](const std::pair<String, uint32_t>& a, const std::pair<String, uint32_t>& b) { return a.first > b.first; });
    JsonDocument d; JsonArray a = d.to<JsonArray>();
    for (auto& t : tl) { JsonObject o = a.add<JsonObject>(); o["tag"] = t.first; o["bytes"] = t.second; }
    String t; serializeJson(d, t); server.send(200, "application/json", t);
  });
  server.on("/api/kamera-einstellungen", HTTP_GET, [] {
    if (!erlaubt()) return;
    JsonDocument d;
    JsonDocument w; deserializeJson(w, kamJson()); d["werte"] = w;
    d["uebernommen"] = kamUebernommen(); d["wartet"] = geraetVomTyp("kamera") && befehlWartet(geraetVomTyp("kamera"), "einstellungen");
    JsonArray a = d["felder"].to<JsonArray>();
    for (int i = 0; i < KAM_ANZAHL; i++) {
      const KamFeld& f = KAM_FELDER[i]; JsonObject o = a.add<JsonObject>();
      o["key"] = f.key; o["name"] = f.name; o["min"] = f.min; o["max"] = f.max; o["schritt"] = f.schritt; o["standard"] = f.standard;
      if (f.texte) { JsonArray t = o["texte"].to<JsonArray>(); String s = f.texte; int x = 0; while (x <= (int)s.length()) { int e = s.indexOf('|', x); if (e < 0) e = s.length(); t.add(s.substring(x, e)); x = e + 1; } }
    }
    String t; serializeJson(d, t); server.send(200, "application/json", t);
  });
  server.on("/api/kamera-einstellungen", HTTP_POST, [] {   // {"helligkeit":1,...} oder {"standard":true}
    if (!erlaubt()) return;
    JsonDocument d;
    if (deserializeJson(d, server.arg("plain"))) { server.send(400, "text/plain", "kein JSON"); return; }
    for (int i = 0; i < KAM_ANZAHL; i++) {
      if (d["standard"] | false) kamWert[i] = KAM_FELDER[i].standard;
      else if (d[KAM_FELDER[i].key].is<int>()) kamWert[i] = constrain((int)d[KAM_FELDER[i].key], KAM_FELDER[i].min, KAM_FELDER[i].max);
    }
    kamSpeichern(); neuZeichnen = true;
    Geraet* k = geraetVomTyp("kamera");
    server.send(200, "text/plain", k && wachNochS(*k) ? "gespeichert – Kamera übernimmt in ≤ 30 s" : "gespeichert – Kamera übernimmt bei der nächsten Meldung");
  });
  server.on("/api/vpd-profil", HTTP_POST, [] {   // ?nr=0..5
    if (!erlaubt()) return;
    int nr = server.arg("nr").toInt();
    if (!server.hasArg("nr") || nr < 0 || nr >= VPD_ANZAHL) { server.send(400, "text/plain", "nr=0.." + String(VPD_ANZAHL - 1)); return; }
    vpdProfil = nr; prefs.putInt("vpd_profil", nr); neuZeichnen = true;
    server.send(200, "text/plain", String("VPD-Profil: ") + VPD_PROFILE[nr].name);
  });
  server.on("/api/kalibrierung", HTTP_GET, [] {
    if (!erlaubt()) return;
    JsonDocument d;
    d["punkte"] = kalib;
    JsonArray k = d["korrektur"].to<JsonArray>(), tx = d["text"].to<JsonArray>(), roh = d["roh"].to<JsonArray>();
    Geraet* g = hauptSensor();
    for (int i = 0; i < 2; i++) {
      JsonArray ki = k.add<JsonArray>(), ti = tx.add<JsonArray>();
      for (int j = 0; j < 2; j++) { JsonObject o = ki.add<JsonObject>(); o["a"] = kal[i][j].a; o["b"] = kal[i][j].b; o["n"] = kal[i][j].n; ti.add(kalText(i, j)); }
      JsonObject o = g ? g->daten["dht"][i].as<JsonObject>() : JsonObject();
      if (!o.isNull() && (o["ok"] | false) && o["temp_roh"].is<float>()) { JsonArray r = roh.add<JsonArray>(); r.add(o["temp_roh"]); r.add(o["rf_roh"]); }
      else roh.add(nullptr);
    }
    if (g) d["alter_s"] = alterS(g);
    d["profil"] = vpdProfil;
    JsonArray pl = d["profile"].to<JsonArray>();
    for (int i = 0; i < VPD_ANZAHL; i++) {
      const VpdProfil& p = VPD_PROFILE[i]; JsonObject o = pl.add<JsonObject>(); o["name"] = p.name;
      JsonArray gr = o["gruen"].to<JsonArray>(); gr.add(p.gruenMin); gr.add(p.gruenMax);
      JsonArray ge = o["gelb"].to<JsonArray>(); ge.add(p.gelbMin); ge.add(p.gelbMax);
      if (p.tMax) { JsonArray t = o["t"].to<JsonArray>(); t.add(p.tMin); t.add(p.tMax); JsonArray r = o["rf"].to<JsonArray>(); r.add(p.rfMin); r.add(p.rfMax); }
    }
    String t; serializeJson(d, t); server.send(200, "application/json", t);
  });
  server.on("/api/kalibrierung", HTTP_POST, [] {   // {"t":23.0|null,"r":58.0|null,"f":[true,true]}
    if (!erlaubt()) return;
    JsonDocument d;
    if (deserializeJson(d, server.arg("plain"))) { server.send(400, "text/plain", "kein JSON"); return; }
    bool nutzen[2] = { d["f"][0] | true, d["f"][1] | true };
    String fehler = kalibHinzu(d["t"].is<float>() ? (float)d["t"] : NAN, d["r"].is<float>() ? (float)d["r"] : NAN, nutzen);
    if (fehler.length()) server.send(400, "text/plain", fehler); else server.send(200, "text/plain", "Punkt gespeichert");
  });
  server.on("/api/kalibrierung/loeschen", HTTP_POST, [] {   // ?nr= (Index in punkte)
    if (!erlaubt()) return;
    if (server.hasArg("nr") && kalibLoeschen(server.arg("nr").toInt())) server.send(200, "text/plain", "gelöscht");
    else server.send(404, "text/plain", "Punkt unbekannt");
  });
  server.on("/api/heimnetz", HTTP_POST, [] {   // {"ssid":"…","passwort":"…"} – Heimnetz setzen (Uhrzeit); leere ssid = keins
    if (!erlaubt()) return;
    JsonDocument d;
    if (deserializeJson(d, server.arg("plain")) || !d["ssid"].is<const char*>()) { server.send(400, "text/plain", "ssid fehlt"); return; }
    wlanSsid = (const char*)d["ssid"]; wlanPass = d["passwort"] | "";
    prefs.putString("ssid", wlanSsid); prefs.putString("pass", wlanPass);
    heimTrennen(); naechsterHeimVersuch = millis(); neuZeichnen = true;
    server.send(200, "text/plain", "Heimnetz: " + (wlanSsid.length() ? wlanSsid : String("keins")));
  });
  server.on("/api/wecken", HTTP_POST, [] {
    if (!erlaubt()) return;
    Geraet* k = server.hasArg("id") ? geraetFinden(server.arg("id"), false) : geraetVomTyp("kamera");
    server.send(200, "text/plain", kameraWecken(k)); neuZeichnen = true;
  });
  server.on("/api/update", HTTP_POST, [] {   // Kopf selbst aktualisieren: ?url=http://…/kopf.ino.bin
    if (!erlaubt()) return;
    String u = server.arg("url");
    if (!u.startsWith("http://")) { server.send(400, "text/plain", "url=http://…"); return; }
    updateUrl = u; server.send(200, "text/plain", "Update startet");
  });
  server.on("/api/nachtrag", HTTP_POST, [] {   // gespeicherte Messungen vom Sensor (Kopf war nicht erreichbar)
    if (!geraeteZugang()) return;
    JsonDocument d;
    if (deserializeJson(d, server.arg("plain"))) { server.send(400, "text/plain", "kein JSON"); return; }
    String id = d["id"] | "";
    Geraet* absender = geraetVonIp();   // der Sensor meldet sich direkt davor normal – nur er darf nachliefern
    if (!idOk(id) || !absender || absender->id != id || absender->daten["geraet"] != "sensor") { server.send(400, "text/plain", "id fehlt oder unbekanntes Gerät"); return; }
    if (d["eintraege"].size() > 60) { server.send(413, "text/plain", "höchstens 60 Einträge je Paket"); return; }
    float offset = d["blatt_offset_c"] | -2.0f; int trocken = d["trocken_mv"] | -1, nass = d["nass_mv"] | -1;
    time_t jetzt = time(nullptr); int n = 0;
    for (JsonArrayConst z : d["eintraege"].as<JsonArrayConst>()) {
      if (!sdOk) break;
      time_t t = jetzt - (time_t)(z[0] | 0UL);
      char datei[40], zeit[24];
      if (zeitOk()) { struct tm tt; localtime_r(&t, &tt); strftime(datei, sizeof datei, "/daten/%Y-%m-%d.csv", &tt); strftime(zeit, sizeof zeit, "%Y-%m-%d %H:%M:%S", &tt); }
      else { strcpy(datei, "/daten/ohne-zeit.csv"); snprintf(zeit, sizeof zeit, "vor %lus", (unsigned long)(z[0] | 0UL)); }
      bool neu = !SD.exists(datei);
      File f = SD.open(datei, FILE_APPEND); if (!f) continue;
      if (neu) f.println(CSV_KOPF);
      f.printf("%s;%s", zeit, id.c_str());
      for (int i = 0; i < 2; i++) {
        if (z[1 + 2 * i].isNull() || z[2 + 2 * i].isNull()) { f.print(";;;;"); continue; }
        float tc, rf; kalAnwenden(i, z[1 + 2 * i], z[2 + 2 * i], tc, rf);
        f.printf(";%.1f;%.1f;%.2f;%.2f", tc, rf, vpdLuft(tc, rf), vpdBlatt(tc, rf, offset));
      }
      if (z[5].isNull()) f.print(";;");
      else { int mv = z[5]; f.printf(";%d;", mv); if (trocken > 0 && nass > 0 && trocken - nass > 100) f.printf("%.1f", constrain(100.0f * (trocken - mv) / (trocken - nass), 0.0f, 100.0f)); }
      f.print(";;nachtrag");   // rssi leer, Herkunft
      for (int i = 0; i < 2; i++) {
        if (z[1 + 2 * i].isNull() || z[2 + 2 * i].isNull()) f.print(";;");
        else f.printf(";%.1f;%.1f", (float)z[1 + 2 * i], (float)z[2 + 2 * i]);
      }
      f.print("\n"); f.close(); n++;
    }
    Serial.printf("Nachtrag von %s: %d Messungen\n", id.c_str(), n);
    server.send(200, "text/plain", "ok " + String(n));
  });
  // Firmware-Ablage auf der SD: hochladen (Login) und für die Geräte ausliefern (ohne Login, nur im FloraSpec-Netz sinnvoll)
  server.on(UriRegex("^/api/firmware/([a-z0-9_.-]+\\.bin)$"), HTTP_POST, [] {   // Name im Pfad (rohe Bodies: keine URL-Argumente)
    if (!erlaubt()) { SD.remove("/firmware/eingang.tmp"); return; }
    if (uploadZuGross) { SD.remove("/firmware/eingang.tmp"); server.send(413, "text/plain", "Datei zu groß"); return; }
    String n = server.pathArg(0);
    if (!n.endsWith(".bin") || n.indexOf('/') >= 0 || n.indexOf("..") >= 0 || !SD.exists("/firmware/eingang.tmp")) { server.send(400, "text/plain", "Datei fehlt im Body"); return; }
    SD.remove("/firmware/" + n); SD.rename("/firmware/eingang.tmp", "/firmware/" + n);
    File f = SD.open("/firmware/" + n); uint32_t gr = f ? f.size() : 0; if (f) f.close();
    Serial.printf("Firmware abgelegt: %s (%u Bytes)\n", n.c_str(), gr);
    server.send(200, "text/plain", "abgelegt: /firmware/" + n + " (" + String(gr) + " Bytes) -> Geräte: http://" + AP_IP.toString() + "/firmware/" + n);
  }, [] {
    static File f;
    HTTPRaw& r = server.raw();
    if (r.status == RAW_START) {   // erst schreiben, wenn das Login stimmt
      uploadZuGross = false;
      if (sdOk && server.authenticate(webUser.c_str(), webPass.c_str())) { SD.mkdir("/firmware"); f = SD.open("/firmware/eingang.tmp", FILE_WRITE); }
    }
    else if (r.status == RAW_WRITE) { if (r.totalSize > FIRMWARE_MAX) { uploadZuGross = true; if (f) f.close(); } else if (f) f.write(r.buf, r.currentSize); }
    else if (r.status == RAW_END) { if (f) f.close(); }
    else if (r.status == RAW_ABORTED) { if (f) f.close(); SD.remove("/firmware/eingang.tmp"); }
  });
  server.on(UriRegex("^/firmware/([a-z0-9_.-]+\\.bin)$"), HTTP_GET, [] {   // nur Geräte oder mit Login (Firmware enthält Netzdaten)
    if (!erlaubt(true)) return;
    if (server.pathArg(0).indexOf("..") >= 0) { server.send(400, "text/plain", "Name?"); return; }
    File f = SD.open("/firmware/" + server.pathArg(0));
    if (!f) { server.send(404, "text/plain", "fehlt"); return; }
    Serial.printf("Firmware %s wird geladen von %s\n", server.pathArg(0).c_str(), server.client().remoteIP().toString().c_str());
    server.streamFile(f, "application/octet-stream"); f.close();
  });
  server.on("/api/melden", HTTP_POST, [] {
    if (!geraeteZugang()) return;
    JsonDocument d;
    if (deserializeJson(d, server.arg("plain"))) { server.send(400, "text/plain", "kein JSON"); return; }
    String id = d["id"] | "";
    String typ = d["geraet"] | "";
    if (!idOk(id) || (typ != "sensor" && typ != "kamera") || !id.startsWith(typ + "-")) { server.send(400, "text/plain", "id/geraet ungültig"); return; }
    Geraet* g = geraetFinden(id, true);
    if (!g) { server.send(400, "text/plain", "zu viele Geräte – am Display/Konsole eins vergessen"); return; }
    if (!zeitOk()) zeitSetzen(d["zeit"] | 0, 0, "Kamera");   // Notlösung, falls der Kopf neu gestartet ist
    bool viaNetz = imApNetz(server.client().remoteIP());
    Serial.printf("Meldung %s v%s über %s (%s), %d gespeichert\n", id.c_str(), (const char*)(d["version"] | "?"), viaNetz ? "FloraSpec-Netz" : "Heimnetz",
                  server.client().remoteIP().toString().c_str(), (int)(d["gespeichert"] | 0));
    g->daten = d; g->empfangenMs = millis() | 1; g->empfangenZeit = time(nullptr);
    korrigieren(g->daten);   // Fühler-Kalibrierung (Rohwerte bleiben erhalten)
    if (typ == "sensor" && d["boden"].is<JsonObject>()) {   // Startfrage nur, solange der Bodensensor nicht kalibriert ist
      bool k = d["boden"]["kalibriert"] | false;
      if (k != bodenOk) { bodenOk = k; prefs.putBool("boden_ok", k); }
    }
    g->live = true; g->imNetz = viaNetz; g->quelle = server.client().remoteIP();
    uint32_t wach = d["wach_noch_s"] | 0; g->wachBisMs = wach ? (millis() + wach * 1000UL) | 1 : 0;
    csvSchreiben(*g);
    letzteSichern(*g);
    if (!viaNetz && umzug && !befehlWartet(g, "wlan")) {   // meldet sich noch übers Heimnetz -> ins FloraSpec-Netz holen
      JsonDocument b; b["typ"] = "wlan"; b["ssid"] = apSsid; b["passwort"] = apPass; befehlEinreihen(g, b);
      Serial.println(id + " meldet sich übers Heimnetz – Umzugsbefehl eingereiht");
    }
    if (kamGesetzt && d["einst_pruef"].is<const char*>() && String((const char*)d["einst_pruef"]) != kamPruef() && !befehlWartet(g, "einstellungen")) kamSenden(g);
    // Login nur an die (erste, bekannte) Kamera – sie braucht es für ihre Webseite – und nur im FloraSpec-Netz
    if (typ == "kamera" && viaNetz && geraetVomTyp("kamera") == g && d["login_pruef"].is<const char*>() && String((const char*)d["login_pruef"]) != loginPruef() && !befehlWartet(g, "login")) {
      JsonDocument b; b["typ"] = "login"; b["benutzer"] = webUser; b["passwort"] = webPass; befehlEinreihen(g, b);
    }
    // Neues Netz-Passwort: Geräte, die es noch nicht bestätigt haben, bekommen es (nur im FloraSpec-Netz)
    if (apPassNeu.length() && viaNetz && !netzNeuBereit(*g) && !befehlWartet(g, "netz_neu")) netzNeuBefehl(g, false);
    // Boden-Assistent: merken, wann der Kalibrierbefehl ausgeliefert wurde (Ergebnis kommt mit der nächsten Meldung)
    if ((bk == BK_TROCKEN_MISST || bk == BK_NASS_MISST) && g->id == bkSensorId && befehlWartet(g, "kalibrieren")) bkAbgeholtMs = millis() | 1;
    if (g->befehle.size()) { String b; serializeJson(g->befehle, b); b.replace(apPassNeu.length() ? apPassNeu : String("\x01"), "***"); Serial.println("  Befehle an " + id + ": " + b.substring(0, 300)); }
    JsonDocument antwort; antwort["befehle"] = g->befehle;
    if (zeitOk()) antwort["zeit"] = (uint32_t)time(nullptr);
    g->befehle.clear(); g->befehle.to<JsonArray>();
    String t; serializeJson(antwort, t);
    server.send(200, "application/json", t);
    neuZeichnen = true;
  });
  // Vorschaubild der Kamera (rohes JPEG im Body) -> /vorschau/<id>.jpg
  // Vorschaubild der Kamera (rohes JPEG im Body). Beim Empfang sind die URL-Argumente noch nicht gelesen,
  // deshalb erst in eine Zwischendatei, umbenannt wird im Abschluss-Handler.
  server.on(UriRegex("^/api/vorschau/([a-z0-9-]+)$"), HTTP_POST, [] { vorschauFertig(server.pathArg(0)); }, vorschauDaten);
  server.on("/api/vorschau", HTTP_POST, [] { vorschauFertig(server.arg("id")); }, vorschauDaten);
  server.on("/api/vergessen", HTTP_POST, [] {   // Gerät aus der Liste entfernen (z. B. ersetzter Sensor)
    if (!erlaubt()) return;
    String id = server.arg("id");
    for (int i = 0; i < anzahlGeraete; i++) if (geraete[i].id == id) { geraetVergessen(i); neuZeichnen = true; server.send(200, "text/plain", "vergessen: " + id); return; }
    server.send(404, "text/plain", "unbekannt");
  });
  server.on("/api/vorschau", HTTP_GET, [] {
    if (!erlaubt()) return;
    String id = server.arg("id");
    if (!idOk(id)) { server.send(400, "text/plain", "id?"); return; }
    File f = SD.open("/vorschau/" + id + ".jpg");
    if (!f) { server.send(404, "text/plain", "kein Vorschaubild"); return; }
    server.streamFile(f, "image/jpeg"); f.close();
  });
  server.on("/api/befehl", HTTP_POST, [] {
    if (!erlaubt()) return;
    Geraet* g = geraetFinden(server.arg("id"), false);
    if (!g) { server.send(404, "text/plain", "Gerät unbekannt"); return; }
    JsonDocument b;
    if (deserializeJson(b, server.arg("plain")) || !b["typ"].is<const char*>()) { server.send(400, "text/plain", "kein Befehl"); return; }
    g->befehle.as<JsonArray>().add(b);
    server.send(200, "text/plain", "eingereiht – wird bei der nächsten Meldung abgeholt");
  });
  server.on("/api/boden", HTTP_GET, [] {   // Zustand des Boden-Assistenten
    if (!erlaubt()) return;
    JsonDocument d; bodenJson(d); String t; serializeJson(d, t); server.send(200, "application/json", t);
  });
  server.on("/api/boden", HTTP_POST, [] {   // ?aktion=starten|trocken|nass|fertig|abbrechen|loeschen
    if (!erlaubt()) return;
    String a = server.arg("aktion"), f;
    if (a == "starten") f = bkStarten();
    else if (a == "trocken" || a == "nass") f = bkMessen(a == "nass");
    else if (a == "fertig" || a == "abbrechen") bkEnde();
    else if (a == "loeschen") { bkLoeschen(); }
    else { server.send(400, "text/plain", "aktion=starten|trocken|nass|fertig|abbrechen|loeschen"); return; }
    neuZeichnen = true;
    if (f.length()) server.send(409, "text/plain", f);
    else { JsonDocument d; bodenJson(d); String t; serializeJson(d, t); server.send(200, "application/json", t); }
  });
  server.on("/api/namen", HTTP_POST, [] {   // {"namen":["…","…","…"]} – leer = Standard
    if (!erlaubt()) return;
    JsonDocument d;
    if (deserializeJson(d, server.arg("plain")) || !d["namen"].is<JsonArray>()) { server.send(400, "text/plain", "namen fehlt"); return; }
    for (int i = 0; i < 3; i++) if (d["namen"][i].is<const char*>()) namen[i] = nameSauber(d["namen"][i].as<const char*>());
    namenSpeichern();
    server.send(200, "text/plain", "Namen gespeichert");
  });
  server.on("/api/netz-passwort", HTTP_POST, [] {   // {"passwort":"…"} | {"abbrechen":true} | {"jetzt":true}
    if (!erlaubt()) return;
    JsonDocument d;
    if (deserializeJson(d, server.arg("plain"))) { server.send(400, "text/plain", "kein JSON"); return; }
    if (d["abbrechen"] | false) { if (apPassNeu.length()) netzNeuAbbrechen(); server.send(200, "text/plain", "abgebrochen"); return; }
    if (d["jetzt"] | false) {
      if (!apPassNeu.length()) { server.send(409, "text/plain", "kein neues Passwort vorgemerkt"); return; }
      server.send(200, "text/plain", "Netz startet mit dem neuen Passwort neu – Handy/PC neu einwählen");
      delay(300); netzUmstellen(); return;
    }
    String p = d["passwort"] | "", f = passwortPruefen(p);
    if (f.length()) { server.send(400, "text/plain", f); return; }
    netzNeuStarten(p);
    server.send(200, "text/plain", "vorgemerkt – der Kopf stellt um, sobald alle Geräte es haben");
  });
  server.on("/api/status", HTTP_GET, [] {
    if (!erlaubt()) return;
    JsonDocument d;
    d["kopf"]["version"] = VERSION; d["guard_version"] = GUARD_VERSION; d["kopf"]["ip"] = WiFi.localIP().toString(); d["kopf"]["rssi"] = WiFi.RSSI();
    JsonObject n = d["netz"].to<JsonObject>();
    n["ssid"] = apSsid; n["ip"] = AP_IP.toString(); n["kanal"] = apKanal; n["teilnehmer"] = WiFi.softAPgetStationNum();
    n["heim_ssid"] = wlanSsid; n["heim_modus"] = heimModus == 2 ? "dauerhaft" : heimModus == 1 ? "uhrzeit" : "aus";
    n["heim_verbunden"] = WiFi.status() == WL_CONNECTED; n["umzug"] = umzug;
    n["passwort_wechsel"] = apPassNeu.length() > 0;
    { JsonArray na = d["namen"].to<JsonArray>(); for (int i = 0; i < 3; i++) na.add(nameVon(i)); }
    d["kopf"]["heap_frei"] = ESP.getFreeHeap(); d["kopf"]["heap_block"] = ESP.getMaxAllocHeap();
    d["kopf"]["zeit_ok"] = zeitOk(); d["kopf"]["zeit_quelle"] = zeitQuelle; d["kopf"]["zeit_gestellt"] = (uint32_t)zeitGestellt;
    d["kopf"]["laufzeit_s"] = millis() / 1000; d["kopf"]["zeit"] = (uint32_t)time(nullptr);
    { const VpdProfil& p = VPD_PROFILE[vpdProfil]; JsonObject v = d["vpd_profil"].to<JsonObject>(); v["nr"] = vpdProfil; v["name"] = p.name;
      JsonArray gr = v["gruen"].to<JsonArray>(); gr.add(p.gruenMin); gr.add(p.gruenMax);
      JsonArray ge = v["gelb"].to<JsonArray>(); ge.add(p.gelbMin); ge.add(p.gelbMax); }
    if (sdOk) { d["kopf"]["sd_mb"] = (uint32_t)(SD.totalBytes() >> 20); d["kopf"]["sd_belegt_mb"] = (uint32_t)(SD.usedBytes() >> 20); }
    JsonArray a = d["geraete"].to<JsonArray>();
    for (int i = 0; i < anzahlGeraete; i++) {
      JsonObject o = a.add<JsonObject>();
      o["id"] = geraete[i].id;
      uint32_t alter = (millis() - geraete[i].empfangenMs) / 1000;
      o["gemeldet_vor_s"] = alter; o["zeit"] = (uint32_t)geraete[i].empfangenZeit;
      o["warnung"] = alter * 1000UL > WARN_NACH_MS;
      o["wartende_befehle"] = geraete[i].befehle.size();
      o["im_netz"] = geraete[i].imNetz; o["wach_noch_s"] = wachNochS(geraete[i]);
      o["naechste_in_s"] = (int)(geraete[i].daten["naechste_meldung_s"] | 600) - (int)alter;
      if (apPassNeu.length()) o["netz_neu_bereit"] = netzNeuBereit(geraete[i]);
      o["daten"] = geraete[i].daten;
    }
    String t; serializeJsonPretty(d, t); server.send(200, "application/json", t);
  });
  server.on("/api/verlauf", HTTP_GET, [] {
    if (!erlaubt(true)) return;
    String tag = server.arg("tag");
    if (!tagOk(tag)) { server.send(400, "text/plain", "tag=JJJJ-MM-TT"); return; }
    File f = SD.open("/daten/" + tag + ".csv");
    if (!f) { server.send(404, "text/plain", "keine Daten für " + tag); return; }
    if (server.hasArg("dl")) server.sendHeader("Content-Disposition", "attachment; filename=\"messwerte-" + tag + ".csv\"");
    server.streamFile(f, "text/csv"); f.close();
  });
  server.onNotFound([] { server.send(404, "text/plain", "FloraSpec Kopf " VERSION " – /api/status"); });
  static const char* KOPFZEILEN[] = { "Origin" };
  server.collectHeaders(KOPFZEILEN, 1);
  server.begin();
}

// ---------- Oberfläche ----------
enum Seite { UEBERSICHT, MENUE, INFO, KAMERA_INFO, VORSCHAU, VERLAUF, WLAN_LISTE, TASTATUR, WLAN_WARTEN, NETZ, HEIM, KAMERA_EINST, VPD_SEITE, KALIB, KALIB_EINGABE,
             NAMEN, BODEN, STARTFRAGE, NETZ_WECHSEL };
Seite seite = UEBERSICHT;
const int ZAHNRAD_X = 276, ZAHNRAD_Y = 198;

void kopfzeile() {   // flackerfrei über den Streifen
  LGFX_Sprite* k = flaeche(320, 24); if (!k) return;
  LGFX_Sprite& d = *k;
  d.fillScreen(HINTERGRUND);
  d.setFont(&Fett16); d.setTextColor(GRUEN); d.setTextDatum(textdatum_t::middle_left);
  d.drawString("FloraSpec", 6, 12);
  d.setFont(&Schrift12);
  if (!zeitOk()) { d.setTextColor(GELB); d.drawString("Uhrzeit fehlt", 100, 12); }
  else if (umzug) { d.setTextColor(GELB); d.drawString("Umzug ins Netz läuft", 100, 12); }
  else if (apPassNeu.length()) { d.setTextColor(GELB); d.drawString("Netz-Passwort wechselt", 100, 12); }
  else { d.setTextColor(GEDIMMT); d.drawString(WiFi.status() == WL_CONNECTED ? "Netz + Heimnetz" : "FloraSpec-Netz", 100, 12); }
  if (zeitOk()) {
    struct tm t; time_t n = time(nullptr); localtime_r(&n, &t);
    char z[24]; strftime(z, sizeof z, "%d.%m.  %H:%M", &t);
    d.setFont(&Fett16); d.setTextColor(TEXT); d.setTextDatum(textdatum_t::middle_right);
    d.drawString(z, 314, 12);
  }
  d.pushSprite(0, 0);
}

void dhtKachel(int nr, int x, JsonObject o) {
  kachel.fillScreen(HINTERGRUND);
  kachel.fillRoundRect(0, 0, 156, 108, 8, KACHEL);
  kachel.setTextDatum(textdatum_t::top_left);
  kachel.setFont(&Fett16); kachel.setTextColor(GEDIMMT);
  String name = kuerzen(kachel, nameVon(nr - 1), 140);
  kachel.drawString(name, 8, 6);
  int nameBreite = kachel.textWidth(name);
  if (vpdProfil) {   // Profilname nur, wenn er neben den Namen passt
    kachel.setFont(&Schrift12);
    if (8 + nameBreite + 8 + kachel.textWidth(VPD_PROFILE[vpdProfil].name) <= 150) {
      kachel.setTextDatum(textdatum_t::top_right); kachel.drawString(VPD_PROFILE[vpdProfil].name, 150, 8); kachel.setTextDatum(textdatum_t::top_left); }
  }
  if (o.isNull() || !(o["ok"] | false)) {
    kachel.setFont(&Fett22); kachel.setTextColor(o.isNull() ? GEDIMMT : ROT);
    kachel.drawString(o.isNull() ? "–" : "Fehler", 8, 40);
  } else {
    kachel.setFont(&Fett34); kachel.setTextColor(TEXT);
    kachel.drawString(komma(o["temp_c"], 1) + "°", 8, 26);
    kachel.setFont(&Schrift16); kachel.setTextColor(BLAU);
    kachel.drawString(komma(o["rf_prozent"], 1) + " % rF", 8, 62);
    float vpd = o["vpd_blatt_kpa"];
    uint16_t f = vpdFarbe(vpd);
    kachel.fillRoundRect(6, 84, 144, 20, 10, f);
    kachel.setFont(&Fett16); kachel.setTextColor(TFT_BLACK); kachel.setTextDatum(textdatum_t::middle_center);
    kachel.drawString("VPD " + komma(vpd, 2) + " kPa", 78, 95);
  }
  kachel.pushSprite(x, 28);
}

void bodenKachel(JsonObject b) {   // flackerfrei: Fläche 316 x 52 bei (2, 140)
  LGFX_Sprite* k = flaeche(316, 52); if (!k) return;
  LGFX_Sprite& d = *k;
  d.fillScreen(HINTERGRUND);
  d.fillRoundRect(0, 0, 316, 52, 8, KACHEL);
  d.setTextDatum(textdatum_t::middle_left);
  d.setFont(&Fett16); d.setTextColor(GEDIMMT);
  String name = kuerzen(d, nameVon(2), 92);
  d.drawString(name, 8, 26);
  int x = max(76, 8 + (int)d.textWidth(name) + 12);
  if (b.isNull()) d.drawString("–", x, 26);
  else if (!(b["angeschlossen"] | true)) { d.setTextColor(GELB); d.drawString("Bodensensor fehlt", x, 26); }   // Sensor ab 0.7.0
  else if (b["kalibriert"] | false) {
    float p = b["prozent"];
    d.setFont(&Fett22); d.setTextColor(TEXT); d.drawString(komma(p, 0) + " %", x, 26);
    d.drawRoundRect(158, 14, 148, 24, 6, GEDIMMT);
    d.fillRoundRect(160, 16, (int)(144 * p / 100), 20, 5, p < 25 ? GELB : BLAU);
  } else {
    d.setFont(&Schrift16); d.setTextColor(TEXT);
    d.drawString(String((int)(b["mv"] | 0)) + " mV", x, 26);
    d.setFont(&Schrift12); d.setTextColor(GELB);
    d.drawString("noch nicht kalibriert", max(168, x + 70), 26);
  }
  d.pushSprite(2, 140);
}

bool warnung = false;
void statuszeile() {   // flackerfrei: Statusfeld + Zahnrad als eine Fläche 316 x 40 bei (2, 198)
  Geraet* g = hauptSensor();
  Geraet* k = geraetVomTyp("kamera");
  String z1, z2; bool w1 = false, w2 = false;
  if (!g) { w1 = letzteGeladen && millis() > WARN_NACH_MS; z1 = w1 ? "Sensor: noch nie gemeldet!" : "Sensor: warte …"; }
  else { uint32_t a = alterS(g); w1 = a * 1000UL > WARN_NACH_MS; z1 = w1 ? "Sensor: seit " + String(a / 60) + " min still!" : "Sensor: " + dauerText(a); }
  if (!k) { z2 = "Kamera: noch keine Meldung"; }
  else {
    uint32_t a = alterS(k); float sd = k->daten["sd_prozent"] | 0.0f;
    bool still = a * 1000UL > WARN_NACH_MS, voll = sd >= 90.0f, fehlt = !(k->daten["sd_ok"] | true);
    w2 = still || voll || fehlt;
    if (still) z2 = "Kamera: seit " + String(a / 60) + " min still!";
    else if (fehlt) z2 = "Kamera: SD-Karte fehlt!";
    else if (voll) z2 = "Kamera: SD " + komma(sd, 0) + " % voll!";
    else z2 = "Kamera: " + dauerText(a) + ", SD " + komma(sd, 0) + " %";
  }
  warnung = w1 || w2;
  LGFX_Sprite* f = flaeche(316, 40); if (!f) return;
  LGFX_Sprite& d = *f;
  d.fillScreen(HINTERGRUND);
  d.fillRoundRect(0, 0, 270, 40, 8, warnung ? ROT : KACHEL);
  d.setTextDatum(textdatum_t::middle_left); d.setFont(&Fett16);
  d.setTextColor(w1 ? TFT_WHITE : (warnung ? 0xFE18 : TEXT)); d.drawString(z1, 8, 11);
  d.setTextColor(w2 ? TFT_WHITE : (warnung ? 0xFE18 : TEXT)); d.drawString(z2, 8, 30);
  // Zahnrad
  int zx = ZAHNRAD_X - 2;
  d.fillRoundRect(zx, 0, 42, 40, 8, KACHEL);
  int cx = zx + 21, cy = 20;
  for (int i = 0; i < 8; i++) { float w = i * PI / 4; d.fillCircle(cx + cosf(w) * 11, cy + sinf(w) * 11, 3, GEDIMMT); }
  d.fillCircle(cx, cy, 10, GEDIMMT); d.fillCircle(cx, cy, 4, KACHEL);
  d.pushSprite(2, ZAHNRAD_Y);
}

void uebersicht(bool alles) {
  if (alles) lcd.fillScreen(HINTERGRUND);
  kopfzeile();
  Geraet* g = hauptSensor();
  JsonObject leer;
  dhtKachel(1, 2, g ? g->daten["dht"][0].as<JsonObject>() : leer);
  dhtKachel(2, 162, g ? g->daten["dht"][1].as<JsonObject>() : leer);
  bodenKachel(g ? g->daten["boden"].as<JsonObject>() : leer);
  statuszeile();
}

void knopf(int x, int y, int w, int h, const String& t, uint16_t f = KACHEL, uint16_t tf = TEXT) {
  lcd.fillRoundRect(x, y, w, h, 8, f);
  lcd.setFont(&Fett16); lcd.setTextColor(tf); lcd.setTextDatum(textdatum_t::middle_center);
  lcd.drawString(t, x + w / 2, y + h / 2);
}
bool in(int x, int y, int bx, int by, int bw, int bh) { return x >= bx && x < bx + bw && y >= by && y < by + bh; }

void infoZeile(int& y, const String& a, const String& b) {
  lcd.setFont(&Schrift12); lcd.setTextDatum(textdatum_t::top_left);
  lcd.setTextColor(GEDIMMT); lcd.drawString(a, 8, y);
  lcd.setTextColor(TEXT); lcd.drawString(b, 110, y);
  y += 15;
}
void infoSeite() {
  lcd.fillScreen(HINTERGRUND);
  lcd.setFont(&Fett16); lcd.setTextColor(GRUEN); lcd.setTextDatum(textdatum_t::top_left);
  lcd.drawString("Info", 8, 6);
  int y = 30;
  infoZeile(y, "System", "FloraSpec Guard " GUARD_VERSION);
  infoZeile(y, "Kopf", "Version " VERSION ", " + AP_IP.toString() + " (" + HOSTNAME + ".local)");
  infoZeile(y, "Netz", apSsid + ", Kanal " + String(apKanal) + ", " + String(WiFi.softAPgetStationNum()) + " verbunden");
  infoZeile(y, "Heimnetz", WiFi.status() == WL_CONNECTED ? WiFi.SSID() + ", " + WiFi.localIP().toString() + ", " + String(WiFi.RSSI()) + " dBm" : String("nicht verbunden"));
  infoZeile(y, "SD-Karte", sdOk ? String((uint32_t)(SD.usedBytes() >> 20)) + " von " + String((uint32_t)(SD.totalBytes() >> 20)) + " MB belegt" : "nicht gefunden");
  infoZeile(y, "Laufzeit", dauerText(millis() / 1000).substring(4));
  Geraet* g = hauptSensor();
  y += 6;
  if (!g) infoZeile(y, "Sensor", "noch keine Meldung");
  else {
    JsonDocument& d = g->daten;
    infoZeile(y, "Sensor", g->id + ", Version " + String((const char*)(d["version"] | "?")));
    infoZeile(y, "Adresse", String((const char*)(d["ip"] | "?")) + ", " + String((int)(d["rssi"] | 0)) + " dBm");
    infoZeile(y, "Meldet", "alle " + String((int)(d["intervall_min"] | 0)) + " min, Runde " + String((int)(d["runde"] | 0)) + ", " + String((const char*)(d["modus"] | "")));
    infoZeile(y, "Letzte Meldung", dauerText((millis() - g->empfangenMs) / 1000));
    infoZeile(y, "DHT-Lesefehler", String((int)(d["dht"][0]["fehler"] | 0)) + " / " + String((int)(d["dht"][1]["fehler"] | 0)));
    infoZeile(y, "Boden", d["boden"]["kalibriert"] | false ? "trocken " + String((int)d["boden"]["trocken_mv"]) + " mV, nass " + String((int)d["boden"]["nass_mv"]) + " mV" : String("nicht kalibriert"));
    infoZeile(y, "Blatt-Offset", komma(d["blatt_offset_c"] | -2.0f, 1) + " °C");
  }
  knopf(220, 198, 96, 38, "Zurück");
}

// ---------- Menü (3 x 3) ----------
const char* MENUE_KNOEPFE[9] = { "Verlauf", "Netz", "Info", "Kamera", "VPD-Profil", "Fühler", "Boden", "Namen", "Zurück" };
void menueSeite() {
  lcd.fillScreen(HINTERGRUND);
  lcd.setFont(&Fett16); lcd.setTextColor(GRUEN); lcd.setTextDatum(textdatum_t::top_left);
  lcd.drawString("Menü", 8, 6);
  for (int i = 0; i < 9; i++) if (MENUE_KNOEPFE[i][0]) knopf(4 + (i % 3) * 106, 30 + (i / 3) * 70, 100, 64, MENUE_KNOEPFE[i]);
}

void kameraSeite() {
  lcd.fillScreen(HINTERGRUND);
  lcd.setFont(&Fett16); lcd.setTextColor(GRUEN); lcd.setTextDatum(textdatum_t::top_left);
  lcd.drawString("Kamera", 8, 6);
  int y = 30;
  Geraet* k = geraetVomTyp("kamera");
  if (!k) infoZeile(y, "Kamera", "noch keine Meldung");
  else {
    JsonDocument& d = k->daten;
    infoZeile(y, "Kamera", k->id + ", Version " + String((const char*)(d["version"] | "?")));
    infoZeile(y, "Adresse", String((const char*)(d["ip"] | "?")) + ", " + String((int)(d["rssi"] | 0)) + " dBm");
    infoZeile(y, "Meldet", "alle " + String((int)(d["intervall_min"] | 0)) + " min, Runde " + String((int)(d["runde"] | 0)) + ", " + String((const char*)(d["modus"] | "")));
    infoZeile(y, "Letzte Meldung", dauerText(alterS(k)));
    infoZeile(y, "Fotos", String((unsigned)(d["fotos"] | 0)) + " seit Start, Fehler " + String((unsigned)(d["foto_fehler"] | 0)));
    String lf = d["letztes_foto"] | ""; lf.replace("/fotos/", "");
    infoZeile(y, "Letztes Foto", lf.length() ? lf : String("–"));
    if (d["sd_ok"] | false) infoZeile(y, "SD-Karte", String((unsigned)(d["sd_belegt_mb"] | 0)) + " von " + String((unsigned)(d["sd_mb"] | 0)) + " MB (" + komma(d["sd_prozent"] | 0.0f, 1) + " %)");
    else infoZeile(y, "SD-Karte", "fehlt!");
    int fs = d["fokus_status"] | -1;
    infoZeile(y, "Autofokus", (d["autofokus_ok"] | false) ? (fs == 0x10 ? "meldet scharf" : "Status " + String(fs)) + String(", ") + String((int)(d["fokus_ms"] | 0)) + " ms" : String("nicht verfügbar"));
    infoZeile(y, "Kamerachip", (d["kamera_ok"] | false) ? "ok" : "FEHLER");
  }
  if (k) {
    uint32_t w = wachNochS(*k);
    lcd.setFont(&Schrift12); lcd.setTextDatum(textdatum_t::top_left);
    lcd.setTextColor(w ? GRUEN : (befehlWartet(k, "wach_bleiben") ? GELB : GEDIMMT));
    lcd.drawString(w ? "wach noch " + String((w + 59) / 60) + " min, Webseite: http://" + String((const char*)(k->daten["ip"] | "?"))
                     : befehlWartet(k, "wach_bleiben") ? String("wird bei der nächsten Meldung geweckt") : String("schläft zwischen den Fotos"), 8, y + 4);
  }
  knopf(4, 198, 74, 38, "Bild");
  knopf(82, 198, 74, 38, "Wecken", k && !wachNochS(*k) ? KACHEL : HINTERGRUND, k && !wachNochS(*k) ? TEXT : 0x4208);
  knopf(160, 198, 74, 38, "Einst.");
  knopf(238, 198, 78, 38, "Zurück");
}

// ---------- Kamera-Bildeinstellungen am Display ----------
const int EINST_JE_SEITE = 5;
int einstSeite = 0;
void kamEinstSeite() {
  lcd.fillScreen(HINTERGRUND);
  int seiten = (KAM_ANZAHL + EINST_JE_SEITE - 1) / EINST_JE_SEITE;
  lcd.setFont(&Fett16); lcd.setTextColor(GRUEN); lcd.setTextDatum(textdatum_t::middle_left);
  lcd.drawString("Kamera-Bild " + String(einstSeite + 1) + "/" + String(seiten), 6, 13);
  Geraet* k = geraetVomTyp("kamera");
  bool ok = kamUebernommen();
  lcd.setFont(&Schrift12); lcd.setTextDatum(textdatum_t::middle_right);
  lcd.setTextColor(ok ? GRUEN : GELB);
  lcd.drawString(ok ? "übernommen" : (k && wachNochS(*k) ? "kommt in 30 s" : "kommt bei nächster Meldung"), 314, 13);
  for (int r = 0; r < EINST_JE_SEITE; r++) {
    int i = einstSeite * EINST_JE_SEITE + r; if (i >= KAM_ANZAHL) break;
    int y = 28 + r * 33;
    lcd.fillRoundRect(2, y, 316, 30, 6, KACHEL);
    lcd.setFont(&Schrift12); lcd.setTextColor(GEDIMMT); lcd.setTextDatum(textdatum_t::middle_left);
    lcd.drawString(KAM_FELDER[i].name, 8, y + 15);
    lcd.setFont(&Fett16); lcd.setTextColor(kamWert[i] == KAM_FELDER[i].standard ? TEXT : GELB); lcd.setTextDatum(textdatum_t::middle_center);
    lcd.drawString(kamText(i), 168, y + 15);
    knopf(222, y + 1, 44, 28, "-"); knopf(270, y + 1, 46, 28, "+");
  }
  knopf(4, 198, 50, 38, "<", einstSeite > 0 ? KACHEL : HINTERGRUND, einstSeite > 0 ? TEXT : 0x4208);
  knopf(58, 198, 50, 38, ">", einstSeite + 1 < seiten ? KACHEL : HINTERGRUND, einstSeite + 1 < seiten ? TEXT : 0x4208);
  knopf(112, 198, 104, 38, "Standard");
  knopf(220, 198, 96, 38, "Zurück");
}


// ---------- VPD-Profil wählen ----------
void vpdSeite() {
  lcd.fillScreen(HINTERGRUND);
  lcd.setFont(&Fett16); lcd.setTextColor(GRUEN); lcd.setTextDatum(textdatum_t::middle_left);
  lcd.drawString("VPD-Profil", 6, 13);
  lcd.setFont(&Schrift12); lcd.setTextColor(GEDIMMT); lcd.setTextDatum(textdatum_t::middle_right);
  lcd.drawString("grün = Zielbereich (Blatt-VPD)", 314, 13);
  for (int i = 0; i < VPD_ANZAHL; i++) {
    const VpdProfil& p = VPD_PROFILE[i]; int y = 26 + i * 28;
    lcd.fillRoundRect(2, y, 316, 26, 6, i == vpdProfil ? 0x2A69 : KACHEL);
    lcd.setTextDatum(textdatum_t::middle_left);
    lcd.setFont(&Fett16); lcd.setTextColor(TEXT); lcd.drawString(p.name, 8, y + 13);
    lcd.setFont(&Schrift12); lcd.setTextColor(GRUEN); lcd.drawString(bereich(p.gruenMin, p.gruenMax, 1) + " kPa", 112, y + 13);
    lcd.setTextColor(GEDIMMT);
    lcd.drawString(p.tMax ? String(p.tMin) + "-" + String(p.tMax) + " °C   " + String(p.rfMin) + "-" + String(p.rfMax) + " % rF" : String("für alle Pflanzen"), 196, y + 13);
  }
  lcd.setFont(&Schrift12); lcd.setTextColor(GEDIMMT); lcd.setTextDatum(textdatum_t::middle_left);
  lcd.drawString("Keimung bis Späte Blüte: Cannabis-Richtwerte.", 6, 206);
  lcd.drawString("Gelb = bis 0,2 kPa daneben, sonst rot.", 6, 224);
  knopf(238, 198, 78, 38, "Zurück");
}

// ---------- Fühler-Kalibrierung ----------
const int KAL_JE_SEITE = 4, KAL_Y0 = 96;
int kalStart = 0, kalWeg = -1;   // kalWeg: Punkt, dessen Löschen gerade bestätigt werden soll
void kalibSeite() {
  lcd.fillScreen(HINTERGRUND);
  lcd.setFont(&Fett16); lcd.setTextColor(GRUEN); lcd.setTextDatum(textdatum_t::middle_left);
  lcd.drawString("Fühler kalibrieren", 6, 13);
  lcd.setFont(&Schrift12); lcd.setTextColor(GEDIMMT);
  lcd.drawString("Temperatur", 76, 34); lcd.drawString("Luftfeuchte", 200, 34);
  for (int i = 0; i < 2; i++) {
    int y = 52 + i * 18;
    lcd.setFont(&Schrift12); lcd.setTextColor(GEDIMMT); lcd.drawString(kuerzen(lcd, nameVon(i), 66), 6, y);
    lcd.setFont(&Fett16);
    for (int g = 0; g < 2; g++) { lcd.setTextColor(kal[i][g].n ? TEXT : GEDIMMT); lcd.drawString(kalText(i, g), g ? 200 : 76, y); }
  }
  int n = kalib.size();
  lcd.setFont(&Schrift12); lcd.setTextColor(GEDIMMT);
  lcd.drawString(n ? "Zeit" : "Noch keine Punkte - mit \"+ Punkt\" Referenzwerte eingeben.", 6, 87);
  if (n) { lcd.drawString("Referenz", 76, 87); lcd.drawString("roh Fühler 1 | 2", 150, 87); }
  for (int r = 0; r < KAL_JE_SEITE; r++) {
    int idx = n - 1 - (kalStart + r); if (idx < 0) break;
    JsonObject e = kalib[idx]; int y = KAL_Y0 + r * 24;
    lcd.fillRoundRect(2, y, 262, 22, 5, KACHEL);
    lcd.setTextDatum(textdatum_t::middle_left); lcd.setFont(&Schrift12);
    uint32_t z = e["z"] | 0;
    lcd.setTextColor(GEDIMMT); lcd.drawString(z ? zeitText(z, "%d.%m. %H:%M") : String("ohne Zeit"), 6, y + 11);
    lcd.setTextColor(TEXT);
    lcd.drawString((e["t"].isNull() ? String("-") : komma(e["t"], 1) + "°") + " " + (e["r"].isNull() ? String("-") : komma(e["r"], 0) + "%"), 76, y + 11);
    String roh;
    for (int i = 0; i < 2; i++) { JsonArray f = e["f"][i]; roh += (i ? " | " : "") + (f.isNull() ? String("-") : komma(f[0], 1) + "/" + komma(f[1], 0)); }
    lcd.setTextColor(BLAU); lcd.drawString(roh, 150, y + 11);
    knopf(268, y, 48, 22, kalWeg == idx ? "weg?" : "X", kalWeg == idx ? ROT : 0x4208);
  }
  bool zurueck = kalStart > 0, vor = kalStart + KAL_JE_SEITE < n;
  knopf(4, 198, 104, 38, "+ Punkt", GRUEN, TFT_BLACK);
  knopf(112, 198, 50, 38, "<", zurueck ? KACHEL : HINTERGRUND, zurueck ? TEXT : 0x4208);
  knopf(166, 198, 50, 38, ">", vor ? KACHEL : HINTERGRUND, vor ? TEXT : 0x4208);
  knopf(220, 198, 96, 38, "Zurück");
}

// Eingabe der Referenzwerte (Ziffernblock rechts, Felder links)
const char ZIFFERN[] = "789456123,0<";
String einT, einR, einFehler; int einFeld = 0; bool einF[2] = { true, true };
void kalEingabeSeite(bool alles = true) {   // alles=false: nur übermalen (Ziffern tippen ohne Aufblitzen)
  if (alles) lcd.fillScreen(HINTERGRUND);
  lcd.fillRect(0, 180, 156, 17, HINTERGRUND);
  lcd.setFont(&Fett16); lcd.setTextColor(GRUEN); lcd.setTextDatum(textdatum_t::middle_left);
  lcd.drawString("Referenzwerte", 6, 11);
  for (int f = 0; f < 2; f++) {
    int y = 24 + f * 48;
    lcd.fillRoundRect(4, y, 148, 44, 6, KACHEL);
    if (einFeld == f) { lcd.drawRoundRect(4, y, 148, 44, 6, GRUEN); lcd.drawRoundRect(5, y + 1, 146, 42, 5, GRUEN); }
    lcd.setFont(&Schrift12); lcd.setTextColor(GEDIMMT); lcd.setTextDatum(textdatum_t::top_left);
    lcd.drawString(f ? "Luftfeuchte % rF" : "Temperatur °C", 10, y + 4);
    String w = f ? einR : einT;
    lcd.setFont(&Fett22); lcd.setTextColor(w.length() ? TEXT : GEDIMMT);
    lcd.drawString((w.length() ? w : String("leer")) + (einFeld == f ? "_" : ""), 10, y + 19);
  }
  Geraet* g = hauptSensor();
  for (int i = 0; i < 2; i++) {
    int y = 120 + i * 32;
    JsonObject o = g ? g->daten["dht"][i].as<JsonObject>() : JsonObject();
    bool ok = !o.isNull() && (o["ok"] | false) && o["temp_roh"].is<float>();
    lcd.fillRoundRect(4, y, 148, 28, 6, ok && einF[i] ? 0x2A69 : KACHEL);
    lcd.setFont(&Schrift12); lcd.setTextDatum(textdatum_t::middle_left);
    lcd.setTextColor(ok && einF[i] ? TEXT : GEDIMMT);
    lcd.drawString("F" + String(i + 1) + (ok ? ": " + komma(o["temp_roh"], 1) + "° " + komma(o["rf_roh"], 1) + "%" : String(": kein Wert")), 10, y + 14);
    if (ok && !einF[i]) { lcd.setTextDatum(textdatum_t::middle_right); lcd.drawString("aus", 146, y + 14); }
  }
  lcd.setFont(&Schrift12); lcd.setTextDatum(textdatum_t::middle_left);
  if (einFehler.length()) { lcd.setTextColor(ROT); lcd.drawString(einFehler, 6, 189); }
  else { lcd.setTextColor(GEDIMMT); lcd.drawString(g ? "Fühlerwerte " + dauerText(alterS(g)) : String("noch keine Fühlerwerte"), 6, 189); }
  knopf(4, 198, 72, 38, "Zurück");
  knopf(80, 198, 72, 38, "OK", GRUEN, TFT_BLACK);
  for (int k = 0; k < 12; k++) {
    char z = ZIFFERN[k];
    knopf(158 + (k % 3) * 54, 3 + (k / 3) * 59, 50, 55, String(z), z == '<' ? ROT : KACHEL);
  }
}

// ---------- Netz (FloraSpec-WLAN, Login, QR-Code zum Einwählen) ----------
void netzSeite() {
  lcd.fillScreen(HINTERGRUND);
  lcd.setFont(&Fett16); lcd.setTextColor(GRUEN); lcd.setTextDatum(textdatum_t::top_left);
  lcd.drawString("FloraSpec-Netz", 8, 6);
  auto zeile = [](int y, const String& a, const String& b) {
    lcd.setFont(&Schrift12); lcd.setTextDatum(textdatum_t::top_left); lcd.setTextColor(GEDIMMT); lcd.drawString(a, 8, y);
    lcd.setFont(&Fett16); lcd.setTextColor(TEXT); lcd.drawString(b, 8, y + 13);
  };
  zeile(28, "WLAN-Name", apSsid);
  zeile(62, "WLAN-Passwort", apPass);
  zeile(96, "Webseite", "http://" + AP_IP.toString());
  zeile(130, "Login (Webseiten)", webUser + " / " + webPass);
  lcd.setFont(&Schrift12); lcd.setTextColor(umzug ? GELB : GEDIMMT);
  int imNetz = 0; for (int i = 0; i < anzahlGeraete; i++) if (geraete[i].live && geraete[i].imNetz) imNetz++;
  if (apPassNeu.length()) lcd.setTextColor(GELB);
  lcd.drawString(umzug ? "Umzug: " + String(imNetz) + " von " + String(anzahlGeraete) + " Geräten im Netz"
                 : apPassNeu.length() ? "Neues Passwort: " + String(netzNeuAnzahlBereit()) + " von " + String(anzahlGeraete) + " Geräten bereit"
                 : netzUmgestelltMs && millis() - netzUmgestelltMs < 600000UL ? String("Passwort geändert – Handy/PC neu einwählen")
                 : String(WiFi.softAPgetStationNum()) + " gerade verbunden", 8, 168);
  lcd.fillRect(200, 28, 116, 116, TFT_WHITE);
  lcd.qrcode(("WIFI:T:WPA;S:" + apSsid + ";P:" + apPass + ";;").c_str(), 203, 31, 110);
  lcd.setTextColor(GEDIMMT); lcd.setTextDatum(textdatum_t::top_center); lcd.drawString("scannen = einwählen", 258, 150);
  knopf(4, 198, 74, 38, "Heimnetz");
  knopf(82, 198, 74, 38, "Login neu");
  knopf(160, 198, 74, 38, "Passwort", apPassNeu.length() ? GELB : KACHEL, apPassNeu.length() ? TFT_BLACK : TEXT);
  knopf(238, 198, 78, 38, "Zurück");
}

// ---------- Netz-Passwort-Wechsel: Stand je Gerät ----------
bool umstellenFrage = false, abbrechenFrage = false;
void netzWechselSeite() {
  lcd.fillScreen(HINTERGRUND);
  lcd.setFont(&Fett16); lcd.setTextColor(GRUEN); lcd.setTextDatum(textdatum_t::top_left);
  lcd.drawString("Netz-Passwort ändern", 8, 6);
  int y = 30;
  infoZeile(y, "Netz", apSsid);
  infoZeile(y, "jetzt", apPass);
  infoZeile(y, "neu", apPassNeu);
  y += 4;
  for (int i = 0; i < anzahlGeraete && i < 4; i++) {
    Geraet& g = geraete[i];
    bool bereit = netzNeuBereit(g), alt = g.live && !g.daten["netz_neu_pruef"].is<const char*>();
    lcd.fillRoundRect(2, y, 316, 22, 5, KACHEL);
    lcd.setFont(&Schrift12); lcd.setTextDatum(textdatum_t::middle_left); lcd.setTextColor(TEXT);
    lcd.drawString(g.id, 8, y + 11);
    lcd.setTextColor(bereit ? GRUEN : alt ? ROT : GELB);
    int n = max(0, (int)(g.daten["naechste_meldung_s"] | 600) - (int)alterS(&g));
    lcd.drawString(bereit ? String("bereit") : alt ? String("Firmware zu alt – erst Update") : "wartet auf Meldung (bis " + String((n + 59) / 60) + " min)", 120, y + 11);
    y += 25;
  }
  lcd.setFont(&Schrift12); lcd.setTextColor(GEDIMMT); lcd.setTextDatum(textdatum_t::top_left);
  lcd.drawString("Sind alle bereit, stellt der Kopf von selbst um.", 8, y + 2);
  lcd.drawString("Danach Handy/PC neu einwählen (QR unter Netz).", 8, y + 16);
  knopf(4, 198, 104, 38, abbrechenFrage ? "wirklich?" : "Abbrechen", abbrechenFrage ? ROT : KACHEL);
  knopf(112, 198, 104, 38, umstellenFrage ? "sicher?" : "Umstellen", umstellenFrage ? ROT : KACHEL);
  knopf(220, 198, 96, 38, "Zurück");
}

// ---------- Namen der Fühler ----------
void namenSeite() {
  lcd.fillScreen(HINTERGRUND);
  lcd.setFont(&Fett16); lcd.setTextColor(GRUEN); lcd.setTextDatum(textdatum_t::middle_left);
  lcd.drawString("Namen der Fühler", 6, 13);
  lcd.setFont(&Schrift12); lcd.setTextColor(GEDIMMT); lcd.setTextDatum(textdatum_t::middle_right);
  lcd.drawString("antippen = ändern", 314, 13);
  const char* ART[3] = { "Luftfühler 1 (Temperatur + Feuchte)", "Luftfühler 2 (Temperatur + Feuchte)", "Bodenfeuchte" };
  for (int i = 0; i < 3; i++) {
    int y = 30 + i * 48;
    lcd.fillRoundRect(2, y, 316, 44, 6, KACHEL);
    lcd.setTextDatum(textdatum_t::top_left);
    lcd.setFont(&Schrift12); lcd.setTextColor(GEDIMMT); lcd.drawString(ART[i], 8, y + 4);
    lcd.setFont(&Fett16); lcd.setTextColor(namen[i].length() ? TEXT : GEDIMMT); lcd.drawString(kuerzen(lcd, nameVon(i), 230), 8, y + 21);
    if (!namen[i].length()) { lcd.setFont(&Schrift12); lcd.setTextDatum(textdatum_t::top_right); lcd.drawString("Standard", 310, y + 24); }
  }
  lcd.setFont(&Schrift12); lcd.setTextColor(GEDIMMT); lcd.setTextDatum(textdatum_t::top_left);
  lcd.drawString("z. B. \"oben\", \"Topf links\" - leer = Standard", 6, 178);
  knopf(220, 198, 96, 38, "Zurück");
}

// ---------- Bodensensor kalibrieren ----------
bool bkLoeschenFrage = false;
void bodenLive() {   // Feld mit dem aktuellen Sensorwert (flackerfrei, wird bei jeder Meldung erneuert)
  LGFX_Sprite* f = flaeche(316, 52); if (!f) return;
  LGFX_Sprite& d = *f;
  d.fillScreen(HINTERGRUND); d.fillRoundRect(0, 0, 316, 52, 8, KACHEL);
  Geraet* g = bkSensor();
  d.setTextDatum(textdatum_t::middle_left);
  d.setFont(&Schrift12); d.setTextColor(GEDIMMT); d.drawString("Sensor jetzt", 8, 15);
  JsonObject b = g ? g->daten["boden"].as<JsonObject>() : JsonObject();
  d.setFont(&Fett22);
  if (!g || b.isNull()) { d.setTextColor(GEDIMMT); d.drawString("–", 100, 15); }
  else if (!(b["angeschlossen"] | true)) { d.setFont(&Fett16); d.setTextColor(GELB); d.drawString("Bodensensor fehlt!", 100, 15); }
  else { d.setTextColor(TEXT); d.drawString(String((int)(b["mv"] | 0)) + " mV", 100, 15); }
  d.setFont(&Schrift12);
  if (bkFehler.length()) { d.setTextColor(ROT); d.drawString(bkFehler, 8, 39); }
  else if (!g) { d.setTextColor(GEDIMMT); d.drawString("noch kein Sensor gemeldet", 8, 39); }
  else if (sensorWach(g)) { d.setTextColor(GRUEN); d.drawString("wach, meldet alle 10 s (" + dauerText(alterS(g)) + ")", 8, 39); }
  else if (bkUeberfaellig(g)) { d.setTextColor(ROT); d.drawString("meldet sich nicht (seit " + String(alterS(g) / 60) + " min) – Strom/WLAN?", 8, 39); }
  else {
    d.setTextColor(befehlWartet(g, "wach_bleiben") ? GELB : GEDIMMT);
    int n = bkNaechsteMeldungS(g);
    d.drawString(befehlWartet(g, "wach_bleiben") ? "schläft – wird geweckt, spätestens in " + String((n + 59) / 60) + " min"
                                                : "schläft (Messwert " + dauerText(alterS(g)) + ")", 8, 39);
  }
  d.pushSprite(2, 140);
}
void bodenSeite() {
  lcd.fillScreen(HINTERGRUND);
  lcd.setFont(&Fett16); lcd.setTextColor(GRUEN); lcd.setTextDatum(textdatum_t::middle_left);
  lcd.drawString("Bodensensor kalibrieren", 6, 13);
  const char* SCHRITT[] = { "", "", "1 von 2", "1 von 2", "2 von 2", "2 von 2", "fertig" };
  if (SCHRITT[bk][0]) { lcd.setFont(&Schrift12); lcd.setTextColor(GEDIMMT); lcd.setTextDatum(textdatum_t::middle_right); lcd.drawString(SCHRITT[bk], 314, 13); }
  String z[5]; uint16_t farbe[5] = { TEXT, TEXT, TEXT, TEXT, TEXT };
  Geraet* g = bkSensor();
  JsonObject b = g ? g->daten["boden"].as<JsonObject>() : JsonObject();
  switch (bk) {
    case BK_START:
      z[0] = !b.isNull() && (b["kalibriert"] | false) ? "Jetzt: trocken " + String((int)b["trocken_mv"]) + " mV, nass " + String((int)b["nass_mv"]) + " mV"
             : String("Noch nicht kalibriert.");
      z[1] = "Du brauchst ein Glas Wasser und ein Tuch.";
      z[2] = "Der Sensor wird dafür geweckt (bis 10 min).";
      z[3] = bkMeldung; farbe[3] = GELB;
      break;
    case BK_WECKEN:
      z[0] = "Sensor wird geweckt …";
      z[1] = "Er hört den Weckruf erst bei seiner nächsten";
      z[2] = "Meldung (alle 10 min). Danach geht es los.";
      break;
    case BK_TROCKEN: case BK_TROCKEN_MISST:
      z[0] = "Trocken messen:"; farbe[0] = GRUEN;
      z[1] = "1. Sensor aus der Erde ziehen";
      z[2] = "2. sauber und trocken abwischen";
      z[3] = bk == BK_TROCKEN_MISST ? "Messe … bitte ruhig halten (bis 20 s)" : "3. frei in die Luft halten, dann messen";
      if (bk == BK_TROCKEN_MISST) farbe[3] = GELB;
      break;
    case BK_NASS: case BK_NASS_MISST:
      z[0] = "Trocken: " + String(bkTrocken) + " mV gespeichert. Jetzt nass:"; farbe[0] = GRUEN;
      z[1] = "1. Sensor bis zur Linie ins Wasser stellen";
      z[2] = "2. Elektronik oben bleibt trocken!";
      z[3] = bk == BK_NASS_MISST ? "Messe … bitte ruhig halten (bis 20 s)" : "3. Wert ruhig? Dann messen";
      if (bk == BK_NASS_MISST) farbe[3] = GELB;
      break;
    case BK_FERTIG: {
      z[0] = "Fertig: trocken " + String(bkTrocken) + " mV, nass " + String(bkNass) + " mV"; farbe[0] = GRUEN;
      z[1] = bkBewertung(); farbe[1] = bkTrocken - bkNass > 100 ? (bkTrocken - bkNass >= 500 ? TEXT : GELB) : ROT;
      z[2] = "Sensor wieder in die Erde stecken.";
      z[3] = "Ab jetzt zeigt die Übersicht Prozent.";
      break;
    }
  }
  lcd.setFont(&Schrift16); lcd.setTextDatum(textdatum_t::top_left);
  for (int i = 0; i < 5; i++) if (z[i].length()) { lcd.setTextColor(farbe[i]); lcd.drawString(kuerzen(lcd, z[i], 308), 8, 32 + i * 22); }
  bodenLive();
  switch (bk) {
    case BK_START:
      knopf(4, 198, 104, 38, bkLoeschenFrage ? "wirklich?" : "Löschen", bkLoeschenFrage ? ROT : KACHEL);
      knopf(112, 198, 104, 38, "Starten", GRUEN, TFT_BLACK);
      knopf(220, 198, 96, 38, "Zurück");
      break;
    case BK_WECKEN: case BK_TROCKEN_MISST: case BK_NASS_MISST:
      knopf(4, 198, 104, 38, "Abbrechen");
      break;
    case BK_TROCKEN: case BK_NASS:
      knopf(4, 198, 104, 38, "Abbrechen");
      knopf(112, 198, 204, 38, bk == BK_TROCKEN ? "Trocken messen" : "Nass messen", GRUEN, TFT_BLACK);
      break;
    case BK_FERTIG:
      knopf(4, 198, 104, 38, "Nochmal");
      knopf(112, 198, 204, 38, "Fertig", GRUEN, TFT_BLACK);
      break;
  }
}

// ---------- Startfrage nach dem Einschalten ----------
uint32_t startFrageBis = 0;
void startFrageKnopf() {
  LGFX_Sprite* f = flaeche(180, 56); if (!f) return;
  LGFX_Sprite& d = *f;
  d.fillScreen(HINTERGRUND); d.fillRoundRect(0, 0, 180, 56, 8, KACHEL);
  d.setFont(&Fett16); d.setTextColor(TEXT); d.setTextDatum(textdatum_t::middle_center);
  int rest = max((int32_t)0, (int32_t)(startFrageBis - millis()) + 999) / 1000;
  d.drawString("Überspringen (" + String(rest) + ")", 90, 28);
  d.pushSprite(132, 150);
}
void startFrageSeite() {
  lcd.fillScreen(HINTERGRUND);
  lcd.setFont(&Fett16); lcd.setTextColor(GRUEN); lcd.setTextDatum(textdatum_t::middle_left);
  lcd.drawString("FloraSpec", 6, 13);
  lcd.setFont(&Fett22); lcd.setTextColor(TEXT); lcd.setTextDatum(textdatum_t::middle_center);
  lcd.drawString("Bodensensor kalibrieren?", 160, 78);
  lcd.setFont(&Schrift12); lcd.setTextColor(GEDIMMT);
  lcd.drawString("Sonst bleibt die bisherige Kalibrierung.", 160, 110);
  lcd.drawString("Geht auch später: Menü > Boden", 160, 126);
  knopf(8, 150, 116, 56, "Ja", GRUEN, TFT_BLACK);
  startFrageKnopf();
}

void heimSeite() {
  lcd.fillScreen(HINTERGRUND);
  lcd.setFont(&Fett16); lcd.setTextColor(GRUEN); lcd.setTextDatum(textdatum_t::top_left);
  lcd.drawString("Heimnetz", 8, 6);
  int y = 32;
  infoZeile(y, "WLAN", wlanSsid.length() ? wlanSsid : String("keins gewählt"));
  infoZeile(y, "Modus", heimModus == 0 ? "aus" : heimModus == 1 ? "nur Uhrzeit (1x am Tag kurz)" : "dauerhaft verbunden");
  infoZeile(y, "Verbindung", WiFi.status() == WL_CONNECTED ? "verbunden, " + WiFi.localIP().toString() : heimZ == HEIM_VERBINDE ? String("verbinde …") : String("getrennt"));
  infoZeile(y, "Uhrzeit", zeitOk() ? zeitText(time(nullptr), "%d.%m.%Y %H:%M") : String("fehlt"));
  infoZeile(y, "gestellt", zeitGestellt ? zeitQuelle + ", " + zeitText(zeitGestellt, "%d.%m. %H:%M") : String("noch nie"));
  if (heimModus == 1 && heimZ == HEIM_AUS && wlanSsid.length())
    infoZeile(y, "nächster Abgleich", "in " + String(max((int32_t)0, (int32_t)(naechsterHeimVersuch - millis())) / 60000) + " min");
  y += 6;
  lcd.setFont(&Schrift12); lcd.setTextColor(GEDIMMT);
  lcd.drawString("Sensor und Kamera bleiben immer im FloraSpec-Netz.", 8, y);
  lcd.drawString("Uhrzeit kommt auch vom Handy/PC (Webseite öffnen).", 8, y + 15);
  if (umzug) { lcd.setTextColor(GELB); lcd.drawString("Während des Umzugs bleibt der Kopf im Heimnetz.", 8, y + 30); }
  knopf(4, 198, 74, 38, "Wählen");
  knopf(82, 198, 74, 38, "Modus");
  knopf(160, 198, 74, 38, umzug ? "Umzug ok" : "Zeit");
  knopf(238, 198, 78, 38, "Zurück");
}


void vorschauSeite() {
  lcd.fillScreen(TFT_BLACK);
  Geraet* k = geraetVomTyp("kamera");
  String pfad = k ? "/vorschau/" + k->id + ".jpg" : "";
  File f = k && sdOk ? SD.open(pfad) : File();
  if (!f) {
    lcd.setFont(&Fett16); lcd.setTextColor(TEXT); lcd.setTextDatum(textdatum_t::middle_center);
    lcd.drawString("Noch kein Bild von der Kamera", 160, 110);
    lcd.setFont(&Schrift12); lcd.setTextColor(GEDIMMT);
    lcd.drawString("kommt mit der nächsten Meldung", 160, 135);
    return;
  }
  size_t n = f.size(); time_t zeit = f.getLastWrite();
  uint8_t* buf = (uint8_t*)malloc(n);
  if (buf) { f.read(buf, n); lcd.drawJpg(buf, n, 0, 0, 320, 240, 0, 0, 0.0f, 0.0f, datum_t::middle_center); free(buf); }
  f.close();
  lcd.fillRect(0, 222, 320, 18, TFT_BLACK);
  lcd.setFont(&Schrift12); lcd.setTextColor(TEXT); lcd.setTextDatum(textdatum_t::middle_left);
  char t[32] = "";
  if (zeit > 1700000000) { struct tm tt; localtime_r(&zeit, &tt); strftime(t, sizeof t, "%d.%m. %H:%M", &tt); }
  lcd.drawString(String("Kamera  ") + t, 6, 231);
  lcd.setTextDatum(textdatum_t::middle_right); lcd.setTextColor(GEDIMMT);
  lcd.drawString("antippen = zurück", 314, 231);
}

// ---------- Verlauf (Tagesdateien /daten/JJJJ-MM-TT.csv) ----------
const int MAX_TAGE = 120, MAX_ZEILEN = 2500, ZEILEN_JE_SEITE = 8;
String tage[MAX_TAGE]; int anzahlTage = 0, tagNr = 0;
uint32_t zeilenOffset[MAX_ZEILEN]; int anzahlZeilen = 0, zeilenStart = 0;

void tageLaden() {
  anzahlTage = 0;
  File dir = SD.open("/daten");
  if (!dir) return;
  for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
    String n = f.name(); f.close();
    int p = n.lastIndexOf('/'); if (p >= 0) n = n.substring(p + 1);
    if (n.length() == 14 && n.endsWith(".csv") && n[4] == '-' && anzahlTage < MAX_TAGE) tage[anzahlTage++] = n.substring(0, 10);
  }
  dir.close();
  for (int i = 1; i < anzahlTage; i++) for (int j = i; j > 0 && tage[j] > tage[j - 1]; j--) { String t = tage[j]; tage[j] = tage[j - 1]; tage[j - 1] = t; }  // neueste zuerst
}
void tagOeffnen() {
  anzahlZeilen = 0; zeilenStart = 0;
  if (!anzahlTage) return;
  File f = SD.open("/daten/" + tage[tagNr] + ".csv");
  if (!f) return;
  static uint8_t puffer[512];
  char zeile[48]; int zl = 0; uint32_t zeilenAnfang = 0, pos = 0; bool kopfzeile = true;
  while (f.available()) {
    int n = f.read(puffer, sizeof puffer);
    for (int i = 0; i < n; i++) {
      char c = puffer[i];
      if (c != '\n') { if (zl < 47) zeile[zl++] = c; continue; }
      zeile[zl] = 0;
      if (kopfzeile) kopfzeile = false;
      else if (strstr(zeile, ";sensor") && anzahlZeilen < MAX_ZEILEN) zeilenOffset[anzahlZeilen++] = zeilenAnfang;
      zl = 0; zeilenAnfang = pos + i + 1;
    }
    pos += n;
  }
  f.close();
  // zeilenOffset[k] = Beginn der Datenzeile k (k = 0 .. anzahlZeilen-1); jede vollständige Zeile endet mit \n
}
String feld(const String& z, int nr) {
  int a = 0;
  for (int i = 0; i < nr; i++) { a = z.indexOf(';', a); if (a < 0) return ""; a++; }
  int e = z.indexOf(';', a); return z.substring(a, e < 0 ? z.length() : e);
}
String kommaText(String t) { t.trim(); t.replace('.', ','); return t.length() ? t : "–"; }
void verlaufSeite() {
  lcd.fillScreen(HINTERGRUND);
  knopf(4, 2, 44, 30, "<", tagNr + 1 < anzahlTage ? KACHEL : HINTERGRUND, tagNr + 1 < anzahlTage ? TEXT : 0x4208);
  knopf(272, 2, 44, 30, ">", tagNr > 0 ? KACHEL : HINTERGRUND, tagNr > 0 ? TEXT : 0x4208);
  lcd.setFont(&Fett16); lcd.setTextColor(TEXT); lcd.setTextDatum(textdatum_t::middle_center);
  if (!anzahlTage) { lcd.drawString("Noch keine Daten", 160, 17); knopf(220, 198, 96, 38, "Zurück"); return; }
  String t = tage[tagNr];
  lcd.drawString(t.substring(8, 10) + "." + t.substring(5, 7) + "." + t.substring(0, 4), 160, 17);
  // Tabellenkopf
  const int sx[6] = { 4, 52, 104, 154, 206, 258 };
  const char* kopf[6] = { "Zeit", "F1 °C", "F1 %", "F2 °C", "F2 %", "Boden" };
  lcd.setFont(&Schrift12); lcd.setTextColor(GEDIMMT); lcd.setTextDatum(textdatum_t::middle_left);
  for (int i = 0; i < 6; i++) lcd.drawString(kopf[i], sx[i], 44);
  lcd.drawFastHLine(0, 53, 320, 0x4208);
  File f = SD.open("/daten/" + t + ".csv");
  lcd.setFont(&Schrift16);
  for (int k = 0; k < ZEILEN_JE_SEITE && f; k++) {
    int idx = anzahlZeilen - 1 - (zeilenStart + k);   // neueste zuerst
    if (idx < 0) break;
    f.seek(zeilenOffset[idx]);
    String z = f.readStringUntil('\n');
    int y = 66 + k * 17;
    if (k % 2) lcd.fillRect(0, y - 8, 320, 17, 0x10A2);
    lcd.setTextColor(GEDIMMT); lcd.drawString(feld(z, 0).substring(11, 16), sx[0], y);
    lcd.setTextColor(TEXT);
    lcd.drawString(kommaText(feld(z, 2)), sx[1], y); lcd.setTextColor(BLAU); lcd.drawString(kommaText(feld(z, 3)), sx[2], y);
    lcd.setTextColor(TEXT);
    lcd.drawString(kommaText(feld(z, 6)), sx[3], y); lcd.setTextColor(BLAU); lcd.drawString(kommaText(feld(z, 7)), sx[4], y);
    String bp = feld(z, 11), bm = feld(z, 10); bp.trim(); bm.trim();
    lcd.setTextColor(TEXT); lcd.drawString(bp.length() ? kommaText(bp) + " %" : bm.length() && bm != "-1" ? bm + " mV" : String("–"), sx[5], y);
  }
  if (f) f.close();
  lcd.setFont(&Schrift12); lcd.setTextColor(GEDIMMT); lcd.setTextDatum(textdatum_t::middle_left);
  int bis = min(zeilenStart + ZEILEN_JE_SEITE, anzahlZeilen);
  lcd.drawString(anzahlZeilen ? String(zeilenStart + 1) + "–" + String(bis) + " von " + String(anzahlZeilen) : String("keine Einträge"), 4, 202);
  bool neuer = zeilenStart > 0, aelter = zeilenStart + ZEILEN_JE_SEITE < anzahlZeilen;
  knopf(4, 212, 70, 27, "neuer", neuer ? KACHEL : HINTERGRUND, neuer ? TEXT : 0x4208);
  knopf(78, 212, 70, 27, "älter", aelter ? KACHEL : HINTERGRUND, aelter ? TEXT : 0x4208);
  knopf(220, 205, 96, 34, "Zurück");
}

// ---------- WLAN-Menü ----------
struct Netz { String ssid; int rssi; bool offen; };
Netz netze[20]; int anzahlNetze = 0, netzStart = 0;
String eingabe; int tastenModus = 0;   // 0 klein, 1 groß, 2 Zeichen, 3 mehr Zeichen
TastZweck tastZweck = T_WLAN; int tastNr = 0; String tastFehler;
String wartenText;

void wlanSuchen() {
  lcd.fillScreen(HINTERGRUND);
  lcd.setFont(&Fett16); lcd.setTextColor(TEXT); lcd.setTextDatum(textdatum_t::middle_center);
  lcd.drawString("Suche WLAN-Netze …", 160, 120);
  int n = WiFi.scanNetworks();
  anzahlNetze = 0; netzStart = 0;
  for (int i = 0; i < n && anzahlNetze < 20; i++) {   // nach Signal sortiert, doppelte Namen nur einmal
    String s = WiFi.SSID(i); if (!s.length()) continue;
    bool doppelt = false; for (int j = 0; j < anzahlNetze; j++) if (netze[j].ssid == s) doppelt = true;
    if (!doppelt) netze[anzahlNetze++] = { s, WiFi.RSSI(i), WiFi.encryptionType(i) == WIFI_AUTH_OPEN };
  }
  WiFi.scanDelete();
}

void wlanListe() {
  lcd.fillScreen(HINTERGRUND);
  lcd.setFont(&Fett16); lcd.setTextColor(GRUEN); lcd.setTextDatum(textdatum_t::middle_left);
  lcd.drawString("WLAN wählen", 8, 14);
  lcd.setFont(&Schrift12); lcd.setTextColor(GEDIMMT); lcd.setTextDatum(textdatum_t::middle_right);
  lcd.drawString("jetzt: " + wlanSsid, 314, 14);
  for (int i = 0; i < 5; i++) {
    int k = netzStart + i, y = 30 + i * 32;
    if (k >= anzahlNetze) break;
    lcd.fillRoundRect(4, y, 312, 29, 6, netze[k].ssid == wlanSsid ? 0x2A69 : KACHEL);
    lcd.setFont(&Fett16); lcd.setTextColor(TEXT); lcd.setTextDatum(textdatum_t::middle_left);
    lcd.drawString(netze[k].ssid.substring(0, 24), 12, y + 15);
    int balken = netze[k].rssi > -55 ? 4 : netze[k].rssi > -67 ? 3 : netze[k].rssi > -78 ? 2 : 1;
    for (int b = 0; b < 4; b++) lcd.fillRect(282 + b * 7, y + 22 - b * 5, 5, 4 + b * 5, b < balken ? TEXT : 0x4208);
    if (!netze[k].offen) { lcd.setFont(&Schrift12); lcd.setTextColor(GEDIMMT); lcd.setTextDatum(textdatum_t::middle_right); lcd.drawString("Passwort", 276, y + 15); }
  }
  if (!anzahlNetze) { lcd.setFont(&Schrift16); lcd.setTextColor(GEDIMMT); lcd.setTextDatum(textdatum_t::middle_center); lcd.drawString("Keine Netze gefunden", 160, 100); }
  knopf(4, 198, 60, 38, "hoch", netzStart > 0 ? KACHEL : HINTERGRUND, netzStart > 0 ? TEXT : 0x4208);
  knopf(68, 198, 70, 38, "runter", netzStart + 5 < anzahlNetze ? KACHEL : HINTERGRUND, netzStart + 5 < anzahlNetze ? TEXT : 0x4208);
  knopf(142, 198, 80, 38, "Suchen");
  knopf(226, 198, 90, 38, "Zurück");
}

const char* TASTEN[4][3] = {
  { "qwertzuiop", "asdfghjkl-", "yxcvbnm." },
  { "QWERTZUIOP", "ASDFGHJKL_", "YXCVBNM," },
  { "1234567890", "!\"#$%&/()=", "?+*@:;'<" },
  { "[]{}\\|~^`>", "äöüÄÖÜß§€°", "_-.,!?#=" },
};
void tastEingabe() {   // Titelzeile + Eingabefeld (flackerfrei), ohne die Tasten neu zu zeichnen
  LGFX_Sprite* f = flaeche(316, 52); if (!f) return;
  LGFX_Sprite& d = *f;
  d.fillScreen(HINTERGRUND);
  d.setFont(&Schrift12); d.setTextDatum(textdatum_t::middle_left);
  String titel = tastZweck == T_WLAN ? "Passwort für " + neuSsid
               : tastZweck == T_NAME ? "Name für " + String(NAME_STANDARD[tastNr]) + " (leer = Standard)"
               : String("Neues Netz-Passwort (8-63 Zeichen, ohne Umlaute)");
  d.setTextColor(tastFehler.length() ? ROT : GEDIMMT); d.drawString(tastFehler.length() ? tastFehler : titel, 4, 9);
  d.fillRoundRect(2, 20, 312, 30, 6, KACHEL);
  d.setFont(&Fett16); d.setTextColor(TEXT);
  String zeigen = eingabe; while (d.textWidth(zeigen + "_") > 300) { int l = 1; while (l < (int)zeigen.length() && (zeigen[l] & 0xC0) == 0x80) l++; zeigen = zeigen.substring(l); }
  d.drawString(zeigen + "_", 8, 35);
  d.pushSprite(2, 0);
}
void tastatur(bool alles = true) {   // alles=false: Tasten nur übermalen (Umschalten ohne Aufblitzen)
  if (alles) lcd.fillScreen(HINTERGRUND);
  tastEingabe();
  for (int r = 0; r < 3; r++) {
    const char* reihe = TASTEN[tastenModus][r];
    int n = 0; for (const char* p = reihe; *p; ) { uint8_t c = *p; p += (c < 0x80) ? 1 : (c < 0xE0) ? 2 : 3; n++; }
    int x0 = r == 2 ? 36 : 0, y = 56 + r * 36;
    const char* p = reihe;
    for (int i = 0; i < n; i++) {
      uint8_t c = *p; int len = (c < 0x80) ? 1 : (c < 0xE0) ? 2 : 3;
      String z = String(p).substring(0, len); p += len;
      knopf(x0 + i * 32 + 1, y, 30, 33, z);
    }
  }
  knopf(1, 128, 34, 33, tastenModus == 1 ? "abc" : "ABC", tastenModus == 1 ? BLAU : KACHEL);
  knopf(292, 128, 27, 33, "<", ROT);
  knopf(1, 164, 70, 34, tastenModus >= 2 ? "abc" : "?123");
  knopf(74, 164, 124, 34, "Leerzeichen");
  knopf(201, 164, 118, 34, tastenModus >= 2 ? (tastenModus == 2 ? "mehr" : "zurück") : "");
  knopf(1, 202, 150, 36, "Abbrechen");
  knopf(156, 202, 163, 36, tastZweck == T_WLAN ? "Verbinden" : tastZweck == T_NAME ? "Speichern" : "Weiter", GRUEN, TFT_BLACK);
}
void tastaturOeffnen(TastZweck z, int nr, const String& vorgabe) {
  tastZweck = z; tastNr = nr; eingabe = vorgabe; tastenModus = 0; tastFehler = ""; seite = TASTATUR; tastatur();
}
String tasteBei(int x, int y) {   // Zeichen der Taste an (x,y) oder ""
  for (int r = 0; r < 3; r++) {
    int x0 = r == 2 ? 36 : 0, yy = 56 + r * 36;
    if (y < yy || y >= yy + 34) continue;
    int i = (x - x0) / 32; if (x < x0 || i < 0) return "";
    const char* p = TASTEN[tastenModus][r];
    for (int k = 0; *p; k++) {
      uint8_t c = *p; int len = (c < 0x80) ? 1 : (c < 0xE0) ? 2 : 3;
      if (k == i) return String(p).substring(0, len);
      p += len;
    }
  }
  return "";
}

void wartenSeite() {
  lcd.fillScreen(HINTERGRUND);
  lcd.setFont(&Fett16); lcd.setTextColor(GRUEN); lcd.setTextDatum(textdatum_t::top_left);
  lcd.drawString("WLAN-Wechsel", 8, 6);
  lcd.setFont(&Schrift16); lcd.setTextColor(TEXT);
  int y = 40, a = 0;
  while (a < (int)wartenText.length()) {   // Zeilen an \n trennen
    int e = wartenText.indexOf('\n', a); if (e < 0) e = wartenText.length();
    lcd.drawString(wartenText.substring(a, e), 8, y); y += 22; a = e + 1;
  }
  knopf(220, 198, 96, 38, "OK");
}

bool verbinden(const String& s, const String& p, uint32_t ms) {
  WiFi.disconnect(); delay(100);
  WiFi.begin(s.c_str(), p.c_str());
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < ms) { delay(100); }
  return WiFi.status() == WL_CONNECTED;
}

void wlanTesten() {   // neues Heimnetz ausprobieren; Sensor und Kamera betrifft das nicht
  wartenText = "Teste " + neuSsid + " …"; wartenSeite();
  heimTrennen(); delay(100);
  if (verbinden(neuSsid, neuPass, 20000)) {
    wlanSsid = neuSsid; wlanPass = neuPass;
    prefs.putString("ssid", wlanSsid); prefs.putString("pass", wlanPass);
    if (heimModus == 0) { heimModus = 1; prefs.putInt("heimmodus", 1); }
    heimZ = HEIM_VERBUNDEN; heimSeit = millis(); apKanalMerken(); ntpGemacht = false; ntpStarten();
    wartenText = "Heimnetz " + wlanSsid + " ok.\nUhrzeit wird geholt.";
  } else {
    heimTrennen(); naechsterHeimVersuch = millis() + 60000;
    wartenText = "Verbindung mit " + neuSsid + "\nfehlgeschlagen (Passwort falsch?).\nHeimnetz bleibt " + (wlanSsid.length() ? wlanSsid : String("leer")) + ".";
  }
  wartenSeite();
}

void tippen(int x, int y) {
  switch (seite) {
    case UEBERSICHT:
      if (x >= ZAHNRAD_X - 6 && y >= ZAHNRAD_Y - 6) { seite = MENUE; menueSeite(); }
      else if (y >= 194) { seite = VORSCHAU; vorschauSeite(); }
      break;
    case MENUE:
      if (y >= 27) {
        int nr = constrain(x / 107, 0, 2) + 3 * constrain((y - 27) / 70, 0, 2);
        if (nr == 0) { seite = VERLAUF; tageLaden(); tagNr = 0; tagOeffnen(); verlaufSeite(); }
        else if (nr == 1) { seite = NETZ; netzSeite(); }
        else if (nr == 2) { seite = INFO; infoSeite(); }
        else if (nr == 3) { seite = KAMERA_INFO; kameraSeite(); }
        else if (nr == 4) { seite = VPD_SEITE; vpdSeite(); }
        else if (nr == 5) { seite = KALIB; kalStart = 0; kalWeg = -1; kalibSeite(); }
        else if (nr == 6) { seite = BODEN; bkLoeschenFrage = false; bkNeu = false; bodenSeite(); }
        else if (nr == 7) { seite = NAMEN; namenSeite(); }
        else if (nr == 8) { seite = UEBERSICHT; uebersicht(true); }
      }
      break;
    case VPD_SEITE:
      if (y >= 26 && y < 194) { int i = (y - 26) / 28; if (i < VPD_ANZAHL) { vpdProfil = i; prefs.putInt("vpd_profil", i); vpdSeite(); } }
      else if (in(x, y, 214, 192, 106, 48)) { seite = MENUE; menueSeite(); }
      break;
    case KALIB: {
      int n = kalib.size();
      if (y >= 192) {
        kalWeg = -1;
        if (x < 108) { einT = ""; einR = ""; einFeld = 0; einF[0] = einF[1] = true; einFehler = ""; seite = KALIB_EINGABE; kalEingabeSeite(); break; }
        else if (x < 164) { if (kalStart > 0) kalStart -= KAL_JE_SEITE; }
        else if (x < 218) { if (kalStart + KAL_JE_SEITE < n) kalStart += KAL_JE_SEITE; }
        else { seite = MENUE; menueSeite(); break; }
      } else if (y >= KAL_Y0 && y < KAL_Y0 + KAL_JE_SEITE * 24 && x >= 268) {
        int idx = n - 1 - (kalStart + (y - KAL_Y0) / 24);
        if (idx >= 0) { if (kalWeg == idx) { kalibLoeschen(idx); kalWeg = -1; if (kalStart >= (int)kalib.size() && kalStart) kalStart -= KAL_JE_SEITE; } else kalWeg = idx; }
      } else kalWeg = -1;
      kalibSeite();
      break;
    }
    case KALIB_EINGABE: {
      einFehler = "";
      if (x >= 156) {   // Ziffernblock
        char z = ZIFFERN[constrain(y / 59, 0, 3) * 3 + constrain((x - 156) / 54, 0, 2)];
        String& e = einFeld ? einR : einT;
        int kpos = e.indexOf(',');
        if (z == '<') { if (e.length()) e.remove(e.length() - 1); }
        else if (z == ',') { if (kpos < 0 && e.length() && e.length() < 4) e += ','; }
        else if (kpos >= 0 ? (int)e.length() - kpos < 2 : e.length() < 3) { if (!(e == "0")) e += z; else e = String(z); }
        kalEingabeSeite(false); break;
      } else if (y >= 20 && y < 70) einFeld = 0;
      else if (y >= 70 && y < 118) einFeld = 1;
      else if (y >= 118 && y < 184) einF[(y - 118) / 32 ? 1 : 0] = !einF[(y - 118) / 32 ? 1 : 0];
      else if (y >= 192 && x < 78) { seite = KALIB; kalibSeite(); break; }
      else if (y >= 192) {
        auto zahl = [](String t) -> float { if (!t.length()) return NAN; t.replace(',', '.'); return t.toFloat(); };
        einFehler = kalibHinzu(zahl(einT), zahl(einR), einF);
        if (!einFehler.length()) { seite = KALIB; kalStart = 0; kalWeg = -1; kalibSeite(); break; }
      }
      kalEingabeSeite(false);
      break;
    }
    case KAMERA_INFO:
      if (in(x, y, 216, 192, 104, 48)) { seite = MENUE; menueSeite(); }
      else if (in(x, y, 0, 192, 80, 48)) { seite = VORSCHAU; vorschauSeite(); }
      else if (in(x, y, 80, 192, 78, 48)) { Geraet* k = geraetVomTyp("kamera"); if (k && !wachNochS(*k)) { kameraWecken(k); kameraSeite(); } }
      else if (in(x, y, 158, 192, 78, 48)) { seite = KAMERA_EINST; einstSeite = 0; kamEinstSeite(); }
      break;
    case KAMERA_EINST: {
      int seiten = (KAM_ANZAHL + EINST_JE_SEITE - 1) / EINST_JE_SEITE;
      if (y >= 192) {
        if (x < 56 && einstSeite > 0) { einstSeite--; kamEinstSeite(); }
        else if (x >= 56 && x < 110 && einstSeite + 1 < seiten) { einstSeite++; kamEinstSeite(); }
        else if (x >= 110 && x < 218) { for (int i = 0; i < KAM_ANZAHL; i++) kamWert[i] = KAM_FELDER[i].standard; kamSpeichern(); kamEinstSeite(); }
        else if (x >= 218) { seite = KAMERA_INFO; kameraSeite(); }
      } else if (y >= 28 && x >= 218) {
        int r = (y - 28) / 33, i = einstSeite * EINST_JE_SEITE + r;
        if (r < EINST_JE_SEITE && i < KAM_ANZAHL) {
          const KamFeld& f = KAM_FELDER[i];
          kamWert[i] = constrain(kamWert[i] + (x < 268 ? -f.schritt : f.schritt), f.min, f.max);
          kamSpeichern(); kamEinstSeite();
        }
      }
      break;
    }
    case NETZ:
      if (in(x, y, 0, 192, 80, 48)) { seite = HEIM; heimSeite(); }
      else if (in(x, y, 80, 192, 78, 48)) { webPass = zufallsWort(8); prefs.putString("web_pass", webPass); netzSeite(); }   // Kamera holt es bei der nächsten Meldung
      else if (in(x, y, 158, 192, 78, 48)) {
        umstellenFrage = abbrechenFrage = false;
        if (apPassNeu.length()) { seite = NETZ_WECHSEL; netzWechselSeite(); }
        else tastaturOeffnen(T_NETZPASS, 0, zufallsWort(10));   // Vorschlag – kann gelöscht und selbst getippt werden
      }
      else if (in(x, y, 236, 192, 84, 48)) { seite = MENUE; menueSeite(); }
      break;
    case HEIM:
      if (in(x, y, 0, 192, 80, 48)) { seite = WLAN_LISTE; wlanSuchen(); wlanListe(); }
      else if (in(x, y, 80, 192, 78, 48)) { heimModus = (heimModus + 1) % 3; prefs.putInt("heimmodus", heimModus); naechsterHeimVersuch = millis(); heimSeite(); }
      else if (in(x, y, 158, 192, 78, 48)) {
        if (umzug) { umzug = false; prefs.putBool("umzug", false); }
        else { naechsterHeimVersuch = millis(); if (heimZ == HEIM_VERBUNDEN) { ntpGemacht = false; ntpStarten(); } }
        heimSeite();
      }
      else if (in(x, y, 236, 192, 84, 48)) { seite = NETZ; netzSeite(); }
      break;
    case VORSCHAU:
      seite = UEBERSICHT; uebersicht(true);
      break;
    case INFO:
      if (in(x, y, 214, 192, 106, 48)) { seite = MENUE; menueSeite(); }
      break;
    case VERLAUF:
      if (in(x, y, 0, 0, 60, 40) && tagNr + 1 < anzahlTage) { tagNr++; tagOeffnen(); verlaufSeite(); }
      else if (in(x, y, 260, 0, 60, 40) && tagNr > 0) { tagNr--; tagOeffnen(); verlaufSeite(); }
      else if (in(x, y, 0, 208, 76, 32) && zeilenStart > 0) { zeilenStart = max(0, zeilenStart - ZEILEN_JE_SEITE); verlaufSeite(); }
      else if (in(x, y, 76, 208, 76, 32) && zeilenStart + ZEILEN_JE_SEITE < anzahlZeilen) { zeilenStart += ZEILEN_JE_SEITE; verlaufSeite(); }
      else if (in(x, y, 214, 200, 106, 40)) { seite = MENUE; menueSeite(); }
      break;
    case WLAN_LISTE:
      if (y >= 196) {
        if (x < 66 && netzStart > 0) { netzStart -= 5; wlanListe(); }
        else if (x >= 66 && x < 140 && netzStart + 5 < anzahlNetze) { netzStart += 5; wlanListe(); }
        else if (x >= 140 && x < 224) { wlanSuchen(); wlanListe(); }
        else if (x >= 224) { seite = HEIM; heimSeite(); }
      } else if (y >= 30) {
        int k = netzStart + (y - 30) / 32;
        if (k < anzahlNetze) {
          neuSsid = netze[k].ssid;
          if (netze[k].offen) { neuPass = ""; seite = WLAN_WARTEN; wlanTesten(); }
          else tastaturOeffnen(T_WLAN, 0, "");
        }
      }
      break;
    case TASTATUR: {
      int maxBytes = tastZweck == T_NAME ? NAME_MAX_BYTES : 63;
      String z = tasteBei(x, y);
      tastFehler = "";
      if (z.length()) { if ((int)(eingabe.length() + z.length()) <= maxBytes) eingabe += z; if (tastenModus == 1) { tastenModus = 0; tastatur(false); } else tastEingabe(); }
      else if (in(x, y, 0, 126, 36, 36)) { tastenModus = tastenModus == 1 ? 0 : 1; tastatur(false); }
      else if (in(x, y, 290, 126, 30, 36)) { if (eingabe.length()) { int l = eingabe.length() - 1; while (l > 0 && (eingabe[l] & 0xC0) == 0x80) l--; eingabe.remove(l); } tastEingabe(); }
      else if (in(x, y, 0, 162, 72, 38)) { tastenModus = tastenModus >= 2 ? 0 : 2; tastatur(false); }
      else if (in(x, y, 72, 162, 128, 38)) { if ((int)eingabe.length() < maxBytes) eingabe += " "; tastEingabe(); }
      else if (in(x, y, 200, 162, 120, 38) && tastenModus >= 2) { tastenModus = tastenModus == 2 ? 3 : 2; tastatur(false); }
      else if (in(x, y, 0, 200, 154, 40)) {   // Abbrechen
        if (tastZweck == T_WLAN) { seite = WLAN_LISTE; wlanListe(); }
        else if (tastZweck == T_NAME) { seite = NAMEN; namenSeite(); }
        else { seite = NETZ; netzSeite(); }
      }
      else if (in(x, y, 154, 200, 166, 40)) {   // Verbinden / Speichern / Weiter
        if (tastZweck == T_WLAN) { neuPass = eingabe; seite = WLAN_WARTEN; wlanTesten(); }
        else if (tastZweck == T_NAME) { namen[tastNr] = nameSauber(eingabe); namenSpeichern(); seite = NAMEN; namenSeite(); }
        else {
          tastFehler = passwortPruefen(eingabe);
          if (tastFehler.length()) tastEingabe();
          else { netzNeuStarten(eingabe); umstellenFrage = abbrechenFrage = false; seite = NETZ_WECHSEL; netzWechselSeite(); }
        }
      }
      break;
    }
    case NAMEN:
      if (y >= 30 && y < 30 + 3 * 48) { int i = (y - 30) / 48; tastaturOeffnen(T_NAME, i, namen[i]); }
      else if (in(x, y, 214, 192, 106, 48)) { seite = MENUE; menueSeite(); }
      break;
    case NETZ_WECHSEL:
      if (in(x, y, 0, 192, 110, 48)) {
        if (abbrechenFrage) { netzNeuAbbrechen(); abbrechenFrage = false; seite = NETZ; netzSeite(); break; }
        abbrechenFrage = true; umstellenFrage = false; netzWechselSeite();
      } else if (in(x, y, 110, 192, 108, 48)) {
        if (umstellenFrage) { umstellenFrage = false; netzUmstellen(); seite = NETZ; netzSeite(); break; }
        umstellenFrage = true; abbrechenFrage = false; netzWechselSeite();
      } else if (in(x, y, 218, 192, 102, 48)) { umstellenFrage = abbrechenFrage = false; seite = NETZ; netzSeite(); }
      else if (umstellenFrage || abbrechenFrage) { umstellenFrage = abbrechenFrage = false; netzWechselSeite(); }
      break;
    case BODEN:
      if (y < 192) { if (bkLoeschenFrage) { bkLoeschenFrage = false; bodenSeite(); } break; }
      if (bk == BK_START) {
        if (x < 110) { if (bkLoeschenFrage) { bkLoeschenFrage = false; bkLoeschen(); } else bkLoeschenFrage = true; bodenSeite(); }
        else if (x < 218) { bkLoeschenFrage = false; bkMeldung = ""; bkStarten(); bodenSeite(); }
        else { bkLoeschenFrage = false; bkMeldung = ""; bkFehler = ""; seite = MENUE; menueSeite(); }
      } else if (bk == BK_FERTIG) {
        if (x < 110) { bkStarten(); bodenSeite(); }
        else { bkEnde(); seite = UEBERSICHT; uebersicht(true); }
      } else if (x < 110) { bkEnde(); bodenSeite(); }   // Abbrechen
      else if ((bk == BK_TROCKEN || bk == BK_NASS) && x >= 112) { bkMessen(bk == BK_NASS); bodenSeite(); }
      break;
    case STARTFRAGE:
      if (in(x, y, 0, 140, 128, 76)) { startFrageBis = 0; seite = BODEN; bkLoeschenFrage = false; bkStarten(); bodenSeite(); }
      else if (in(x, y, 128, 140, 192, 76)) { startFrageBis = 0; seite = UEBERSICHT; uebersicht(true); }
      break;
    case WLAN_WARTEN:
      if (y >= 192 && x >= 214) { seite = HEIM; heimSeite(); }
      break;
  }
}

// ---------- Anzeige aus/an (BOOT-Knopf GPIO0) ----------
bool anzeigeAn = true;
void anzeigeSchalten(bool an) {
  if (an == anzeigeAn) return;
  anzeigeAn = an;
  if (an) { lcd.wakeup(); lcd.setBrightness(255); seite = UEBERSICHT; uebersicht(true); }
  else { lcd.setBrightness(0); lcd.sleep(); }
  Serial.println(an ? "Anzeige an" : "Anzeige aus");
}

// ---------- USB-Konsole ----------
void konsole() {
  if (!Serial.available()) return;
  String z = Serial.readStringUntil('\n'); z.trim();
  if (!z.length()) return;
  if (z == "hilfe") { Serial.println("Befehle: status | heimnetz <ssid>|<passwort> | heim 0|1|2 (aus/uhrzeit/dauerhaft) | umzug 0|1 | befehl <id> <json> | vergessen <id> | anzeige 0|1 | netzpass <neu>|abbrechen|jetzt | neustart"); return; }
  if (z == "status") {
    Serial.printf("Kopf %s, Netz %s Kanal %d, %d verbunden | Heimnetz %s Modus %d %s | Umzug %d | Zeit %s (%s)\n", VERSION, apSsid.c_str(), apKanal,
                  WiFi.softAPgetStationNum(), wlanSsid.c_str(), heimModus, WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString().c_str() : "getrennt",
                  umzug, zeitOk() ? zeitText(time(nullptr), "%d.%m. %H:%M:%S").c_str() : "fehlt", zeitQuelle.c_str());
    for (int i = 0; i < anzahlGeraete; i++) {
      Geraet& g = geraete[i];
      Serial.printf("  %s v%s ip %s, vor %lu s, %s%s, %d Befehle wartend\n", g.id.c_str(), (const char*)(g.daten["version"] | "?"), (const char*)(g.daten["ip"] | "?"),
                    (unsigned long)alterS(&g), g.live ? "" : "(von SD) ", g.imNetz ? "FloraSpec-Netz" : "Heimnetz", (int)g.befehle.size());
    }
    return;
  }
  if (z.startsWith("heimnetz ")) {   // heimnetz <ssid>|<passwort>
    int p = z.indexOf('|'); wlanSsid = z.substring(9, p < 0 ? z.length() : p); wlanPass = p < 0 ? "" : z.substring(p + 1);
    prefs.putString("ssid", wlanSsid); prefs.putString("pass", wlanPass); heimTrennen(); naechsterHeimVersuch = millis();
    Serial.println("Heimnetz: " + wlanSsid); return;
  }
  if (z.startsWith("heim ")) { heimModus = constrain(z.substring(5).toInt(), 0, 2); prefs.putInt("heimmodus", heimModus); naechsterHeimVersuch = millis(); Serial.printf("Heimnetz-Modus %d\n", heimModus); return; }
  if (z.startsWith("umzug ")) { umzug = z.substring(6).toInt() == 1; prefs.putBool("umzug", umzug); naechsterHeimVersuch = millis(); Serial.printf("Umzug %d\n", umzug); return; }
  if (z.startsWith("anzeige ")) { anzeigeSchalten(z.substring(8).toInt() == 1); return; }
  if (z.startsWith("vergessen ")) { String id = z.substring(10); for (int i = 0; i < anzahlGeraete; i++) if (geraete[i].id == id) { geraetVergessen(i); Serial.println("vergessen"); return; } Serial.println("unbekannt"); return; }
  if (z.startsWith("befehl ")) {
    int p = z.indexOf(' ', 7); Geraet* g = p > 0 ? geraetFinden(z.substring(7, p), false) : nullptr;
    JsonDocument b;
    if (!g || deserializeJson(b, z.substring(p + 1)) || !b["typ"].is<const char*>()) { Serial.println("befehl <id> {\"typ\":…}"); return; }
    befehlEinreihen(g, b); Serial.println("eingereiht für " + g->id); return;
  }
  if (z.startsWith("netzpass ")) {   // netzpass <neues passwort> | netzpass abbrechen | netzpass jetzt
    String a = z.substring(9);
    if (a == "abbrechen") { netzNeuAbbrechen(); return; }
    if (a == "jetzt") { netzUmstellen(); return; }
    String f = passwortPruefen(a); if (f.length()) { Serial.println(f); return; }
    netzNeuStarten(a); return;
  }
  if (z == "neustart") ESP.restart();
  Serial.println("unbekannt – 'hilfe'");
}

// ---------- Start ----------
void meldung(const String& s) {
  lcd.fillRect(0, 200, 320, 24, HINTERGRUND);
  lcd.setFont(&Schrift16); lcd.setTextColor(TEXT); lcd.setTextDatum(textdatum_t::middle_center);
  lcd.drawString(s, 160, 212);
  Serial.println(s);
}

void setup() {
  Serial.begin(115200); delay(100);
  Serial.println("\nFloraSpec Kopf " VERSION);
  pinMode(4, OUTPUT); pinMode(16, OUTPUT); pinMode(17, OUTPUT); led(0, 0, 0);
  pinMode(0, INPUT_PULLUP);   // BOOT-Knopf
  pinMode(T_CLK, OUTPUT); pinMode(T_MOSI, OUTPUT); pinMode(T_CS, OUTPUT); pinMode(T_MISO, INPUT);
  digitalWrite(T_CS, HIGH); digitalWrite(T_CLK, LOW);

  lcd.init(); lcd.setRotation(1); lcd.setBrightness(255);
  kachel.setColorDepth(16); kachel.createSprite(156, 108);
  lcd.fillScreen(HINTERGRUND);
  lcd.setFont(&Fett34); lcd.setTextColor(GRUEN); lcd.setTextDatum(textdatum_t::middle_center);
  lcd.drawString("FloraSpec", 160, 100);
  lcd.setFont(&Schrift12); lcd.setTextColor(GEDIMMT); lcd.drawString("Guard " GUARD_VERSION "  ·  Kopf " VERSION, 160, 135);

  sdspi.begin(18, 19, 23, 5);
  sdOk = SD.begin(5, sdspi, 20000000);
  if (sdOk) {
    SD.mkdir("/daten"); SD.mkdir("/geraete");
    File kf = SD.open("/touch-kalib.txt");
    if (kf) { String t = kf.readString(); kf.close();
      sscanf(t.c_str(), "tauschen=%d\nkx=%f\ndx=%f\nky=%f\ndy=%f", &tauschen, &kx, &dx, &ky, &dy); }
  }
  meldung(sdOk ? "SD-Karte ok" : "SD-Karte fehlt!");

  WiFi.setHostname(HOSTNAME);
  WiFi.mode(WIFI_AP_STA); WiFi.setAutoReconnect(false);
  prefs.begin("floraspec", false);
  wlanSsid = prefs.getString("ssid", WLAN_NAME); wlanPass = prefs.getString("pass", WLAN_PASSWORT);
  // FloraSpec-Netz: Name und Passwörter beim ersten Start erzeugen (Funk ist an -> echter Zufall)
  uint64_t mac = ESP.getEfuseMac();
  char standardName[24]; snprintf(standardName, sizeof standardName, "FloraSpec-%02X%02X", (uint8_t)(mac >> 32), (uint8_t)(mac >> 40));
  apSsid = prefs.getString("ap_ssid", standardName);
  apPass = prefs.getString("ap_pass", ""); if (apPass.length() < 8) { apPass = zufallsWort(10); prefs.putString("ap_pass", apPass); }
  webUser = prefs.getString("web_user", "floraspec");
  webPass = prefs.getString("web_pass", ""); if (webPass.length() < 4) { webPass = zufallsWort(8); prefs.putString("web_pass", webPass); }
  heimModus = prefs.getInt("heimmodus", 1);
  apKanal = prefs.getInt("kanal", 1);
  kamLaden();
  kalibLaden();
  namenLaden();
  apPassNeu = prefs.getString("ap_pass_neu", "");
  vpdProfil = constrain(prefs.getInt("vpd_profil", 0), 0, VPD_ANZAHL - 1);
  if (prefs.isKey("umzug")) umzug = prefs.getBool("umzug", false);
  else { umzug = wlanSsid.length() > 0; prefs.putBool("umzug", umzug); }   // erster Start mit 0.6.0: Geräte sind noch im Heimnetz
  WiFi.softAPConfig(AP_IP, AP_IP, IPAddress(255, 255, 255, 0));
  bool apOk = WiFi.softAP(apSsid.c_str(), apPass.c_str(), apKanal, 0, 8);
  meldung(apOk ? "Netz " + apSsid + " läuft" : "Netz konnte nicht starten!");
  Serial.printf("NETZ ssid=%s pass=%s kanal=%d | LOGIN %s / %s | heimmodus=%d umzug=%d\n", apSsid.c_str(), apPass.c_str(), apKanal, webUser.c_str(), webPass.c_str(), heimModus, umzug);
  sntp_set_time_sync_notification_cb(ntpRueckruf);
  if (wlanSsid.length() && heimModus > 0) {   // beim Start gleich ins Heimnetz (Uhrzeit), blockierend bis 15 s
    meldung("Heimnetz " + wlanSsid + " …");
    heimStarten();
    uint32_t t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < 15000) delay(100);
    meldung(WiFi.status() == WL_CONNECTED ? "Heimnetz: " + WiFi.localIP().toString() : "Heimnetz nicht erreichbar");
  }
  MDNS.begin(HOSTNAME); MDNS.addService("http", "tcp", 80); MDNS.addServiceTxt("http", "tcp", "geraet", "floraspec-kopf");
  webEinrichten();
  delay(800);
  // Startfrage nur, wenn der Bodensensor noch nicht kalibriert ist (überspringt sich nach 10 s). Neu kalibrieren: Menü > Boden.
  bodenOk = prefs.getBool("boden_ok", false);
  if (bodenOk) uebersicht(true);
  else { seite = STARTFRAGE; startFrageBis = millis() + 10000; startFrageSeite(); }
}

uint32_t letzteSekunde = 0, letzteBeruehrung = 0, letzteMinute = 0;
bool war_gedrueckt = false;
void loop() {
  server.handleClient();

  konsole();
  static bool knopfWar = false; static uint32_t knopfZeit = 0;
  bool bootKnopf = digitalRead(0) == LOW;
  if (bootKnopf && !knopfWar && millis() - knopfZeit > 300) { knopfZeit = millis(); anzeigeSchalten(!anzeigeAn); }
  knopfWar = bootKnopf;

  int x, y;
  bool gedrueckt = beruehrt(x, y);
  if (gedrueckt && !war_gedrueckt && millis() - letzteBeruehrung > 250) {
    letzteBeruehrung = millis();
    if (anzeigeAn) tippen(x, y); else anzeigeSchalten(true);   // dunkle Anzeige: Antippen weckt nur
  }
  war_gedrueckt = gedrueckt;

  if (millis() - letzteSekunde >= 1000) {
    if (!letzteGeladen && zeitOk()) letzteLaden();
    letzteSekunde = millis();
    if (ntpNeu) { ntpNeu = false; ntpGemacht = true; zeitQuelle = "Internet"; zeitGestellt = time(nullptr); neuZeichnen = true; Serial.println("Uhrzeit aus dem Internet"); }
    if (umzug) {   // fertig, wenn sich alle bekannten Geräte seit dem Start übers FloraSpec-Netz gemeldet haben
      bool alle = anzahlGeraete > 0;
      for (int i = 0; i < anzahlGeraete; i++) if (!geraete[i].live || !geraete[i].imNetz) alle = false;
      if (alle) { umzug = false; prefs.putBool("umzug", false); neuZeichnen = true; Serial.println("Umzug fertig – alle Geräte im FloraSpec-Netz"); }
    }
    // Netz-Passwort: sind alle bekannten Geräte bereit, von selbst umstellen
    if (apPassNeu.length() && anzahlGeraete && netzNeuAnzahlBereit() == anzahlGeraete) { netzUmstellen(); if (seite == NETZ_WECHSEL) { seite = NETZ; netzSeite(); } }
    bkPruefen();
    if (seite == BODEN) {
      static uint32_t bodenLiveMs = 0;
      if (bkNeu) { bkNeu = false; neuZeichnen = false; bodenSeite(); bodenLiveMs = millis(); }
      else if (neuZeichnen || millis() - bodenLiveMs > 15000) { neuZeichnen = false; bodenLive(); bodenLiveMs = millis(); }
    } else bkNeu = false;
    if (seite == STARTFRAGE) {
      if ((int32_t)(millis() - startFrageBis) >= 0) { seite = UEBERSICHT; uebersicht(true); }
      else startFrageKnopf();
    }
    if ((seite == NETZ || seite == HEIM || seite == KAMERA_INFO || seite == KAMERA_EINST || seite == KALIB || seite == KALIB_EINGABE || seite == VPD_SEITE || seite == NETZ_WECHSEL) && neuZeichnen) {
      neuZeichnen = false;
      if (seite == NETZ) netzSeite(); else if (seite == HEIM) heimSeite(); else if (seite == KAMERA_EINST) kamEinstSeite();
      else if (seite == KALIB) kalibSeite(); else if (seite == KALIB_EINGABE) kalEingabeSeite(false); else if (seite == VPD_SEITE) vpdSeite();
      else if (seite == NETZ_WECHSEL) netzWechselSeite(); else kameraSeite(); }
    if (seite == VORSCHAU && vorschauNeu) { vorschauNeu = false; vorschauSeite(); }
    if (seite == UEBERSICHT) {
      if (neuZeichnen) { neuZeichnen = false; uebersicht(false); }
      else if (millis() - letzteMinute >= 15000) { letzteMinute = millis(); kopfzeile(); statuszeile(); }
    }
    led(warnung && (millis() / 1000) % 2, 0, 0);   // rot blinken bei Warnung
  }
  heimSchritt();
  if (updateUrl.length()) {
    String u = updateUrl; updateUrl = "";
    lcd.fillScreen(HINTERGRUND); meldung("Update wird geladen …");
    WiFiClient c; httpUpdate.rebootOnUpdate(true);
    t_httpUpdate_return r = httpUpdate.update(c, u);
    meldung(r == HTTP_UPDATE_NO_UPDATES ? "kein Update" : "Update fehlgeschlagen: " + httpUpdate.getLastErrorString());
    delay(3000); seite = UEBERSICHT; uebersicht(true);
  }
  delay(5);
}
