// Kameratest: ESP32-S3 N16R8 + OV5640 AF – Pinbelegung finden, SD (SD_MMC 1-Bit), Testfoto, Autofokus
#include "esp_camera.h"
#include <WiFi.h>
#include <WebServer.h>
#include <SD_MMC.h>
#include "ESP32_OV5640_AF.h"
#include "wlan_daten.h"

struct Pins { const char* name; int pwdn, reset, xclk, siod, sioc, y9, y8, y7, y6, y5, y4, y3, y2, vsync, href, pclk; };
const Pins KARTEN[] = {
  { "ESP32S3_EYE/Freenove", -1, -1, 15, 4, 5, 16, 17, 18, 12, 10, 8, 9, 11, 6, 7, 13 },
  { "XIAO_ESP32S3",         -1, -1, 10, 40, 39, 48, 11, 12, 14, 16, 18, 17, 15, 38, 47, 13 },
};
WebServer server(80);
OV5640 ov5640;
bool sdOk = false, afOk = false;
int fotoNr = 0;

int xclkMhz = 20;
bool kameraStart(const Pins& p) {
  camera_config_t c = {};
  c.ledc_channel = LEDC_CHANNEL_0; c.ledc_timer = LEDC_TIMER_0;
  c.pin_d0 = p.y2; c.pin_d1 = p.y3; c.pin_d2 = p.y4; c.pin_d3 = p.y5; c.pin_d4 = p.y6; c.pin_d5 = p.y7; c.pin_d6 = p.y8; c.pin_d7 = p.y9;
  c.pin_xclk = p.xclk; c.pin_pclk = p.pclk; c.pin_vsync = p.vsync; c.pin_href = p.href;
  c.pin_sccb_sda = p.siod; c.pin_sccb_scl = p.sioc; c.pin_pwdn = p.pwdn; c.pin_reset = p.reset;
  c.xclk_freq_hz = xclkMhz * 1000000; c.pixel_format = PIXFORMAT_JPEG;
  c.frame_size = FRAMESIZE_QSXGA; c.jpeg_quality = 10; c.fb_count = 1;
  c.fb_location = CAMERA_FB_IN_PSRAM; c.grab_mode = CAMERA_GRAB_LATEST;
  esp_err_t e = esp_camera_init(&c);
  Serial.printf("Pinbelegung %s: %s\n", p.name, e == ESP_OK ? "OK" : esp_err_to_name(e));
  return e == ESP_OK;
}

// ---- Versuch: Fokusposition merken und nach Reset zurückschreiben ----
sensor_t* sen() { return esp_camera_sensor_get(); }
String regs() {
  char b[80]; sensor_t* s = sen();
  snprintf(b, sizeof b, "3602=%02X 3603=%02X 3604=%02X 3605=%02X 3606=%02X fw=%02X",
    s->get_reg(s, 0x3602, 0xff), s->get_reg(s, 0x3603, 0xff), s->get_reg(s, 0x3604, 0xff),
    s->get_reg(s, 0x3605, 0xff), s->get_reg(s, 0x3606, 0xff), s->get_reg(s, 0x3029, 0xff));
  return b;
}
void fotoSpeichern(const char* n) {
  for (int i = 0; i < 3; i++) { camera_fb_t* f = esp_camera_fb_get(); if (f) esp_camera_fb_return(f); }
  camera_fb_t* fb = esp_camera_fb_get();
  if (!fb) return;
  File f = SD_MMC.open(n, FILE_WRITE); if (f) { f.write(fb->buf, fb->len); f.close(); }
  esp_camera_fb_return(fb);
}
String versuch() {
  String log;
  sensor_t* s = sen();
  // A: Einzel-Autofokus, warten bis scharf, dann halten
  s->set_reg(s, 0x3023, 0xff, 0x01); s->set_reg(s, 0x3022, 0xff, 0x03);
  uint32_t t0 = millis(); while (s->get_reg(s, 0x3029, 0xff) != 0x10 && millis() - t0 < 6000) delay(50);
  log += "AF-Dauer " + String(millis() - t0) + " ms\n";
  s->set_reg(s, 0x3023, 0xff, 0x01); s->set_reg(s, 0x3022, 0xff, 0x06); delay(100);   // Pause = Position halten
  log += "A scharf:   " + regs() + "\n";
  int lo = s->get_reg(s, 0x3602, 0xff), hi = s->get_reg(s, 0x3603, 0xff);
  fotoSpeichern("/versuch-A.jpg");
  // B: Reset ohne Korrektur
  esp_camera_deinit(); delay(100); kameraStart(KARTEN[0]); s = sen();
  log += "B Reset:    " + regs() + "\n";
  fotoSpeichern("/versuch-B.jpg");
  // C: Position direkt zurückschreiben (ohne AF-Firmware)
  s->set_reg(s, 0x3603, 0xff, hi); s->set_reg(s, 0x3602, 0xff, lo); delay(300);
  log += "C zurück:   " + regs() + "\n";
  fotoSpeichern("/versuch-C.jpg");
  // D: Reset, AF-Firmware laden (ohne Suchen), dann Position schreiben
  esp_camera_deinit(); delay(100); kameraStart(KARTEN[0]); s = sen();
  ov5640.start(s); ov5640.focusInit();
  s->set_reg(s, 0x3603, 0xff, hi); s->set_reg(s, 0x3602, 0xff, lo); delay(300);
  log += "D FW+zur.:  " + regs() + "\n";
  fotoSpeichern("/versuch-D.jpg");
  return log;
}

String sweep() {   // Fokusmotor direkt in Schritten fahren, je ein Foto
  String log; sensor_t* s = sen();
  s->set_reg(s, 0x3023, 0xff, 0x01); s->set_reg(s, 0x3022, 0xff, 0x08);   // Autofokus freigeben/stoppen
  uint32_t t0 = millis(); while (s->get_reg(s, 0x3023, 0xff) != 0 && millis() - t0 < 2000) delay(20);
  log += "AF gestoppt, fw=" + String(s->get_reg(s, 0x3029, 0xff), HEX) + "\n";
  for (int v = 0; v <= 1000; v += 100) {
    s->set_reg(s, 0x3603, 0xff, (v >> 4) & 0x3f); s->set_reg(s, 0x3602, 0xff, ((v & 0x0f) << 4) | 0x02); delay(400);
    char n[32]; snprintf(n, sizeof n, "/sweep-%04d.jpg", v); fotoSpeichern(n);
    log += String(n) + " " + regs() + "\n";
  }
  return log;
}

void setup() {
  Serial.begin(115200); delay(500);
  Serial.printf("\nKAMERATEST  PSRAM: %u KB frei von %u KB\n", ESP.getFreePsram() / 1024, ESP.getPsramSize() / 1024);
  bool ok = false;
  for (auto& p : KARTEN) { if ((ok = kameraStart(p))) break; esp_camera_deinit(); delay(200); }
  if (ok) {
    sensor_t* s = esp_camera_sensor_get();
    Serial.printf("Sensor PID=0x%04X (OV5640=0x5640)\n", s->id.PID);
    ov5640.start(s);
    afOk = ov5640.focusInit() == 0 && ov5640.autoFocusMode() == 0;
    Serial.printf("Autofokus: %s\n", afOk ? "Firmware geladen, Dauerfokus an" : "FEHLER");
  }
  SD_MMC.setPins(39, 38, 40);
  sdOk = SD_MMC.begin("/sdcard", true);
  if (sdOk) Serial.printf("SD: %llu MB, belegt %llu MB\n", SD_MMC.totalBytes() >> 20, SD_MMC.usedBytes() >> 20);
  else Serial.println("SD: nicht gefunden (Pins 39/38/40)");

  WiFi.mode(WIFI_STA); WiFi.setHostname("floraspec-kamera"); WiFi.begin(WLAN_NAME, WLAN_PASSWORT);
  uint32_t t0 = millis(); while (WiFi.status() != WL_CONNECTED && millis() - t0 < 20000) delay(100);
  Serial.println("WLAN: " + WiFi.localIP().toString());

  server.on("/foto", [] {
    camera_fb_t* fb = esp_camera_fb_get();   // altes Bild verwerfen
    if (fb) esp_camera_fb_return(fb);
    uint32_t t0 = millis();
    fb = esp_camera_fb_get();
    if (!fb) { server.send(500, "text/plain", "kein Bild"); return; }
    Serial.printf("Foto %ux%u, %u KB in %lu ms, Fokus-Status 0x%02X\n", fb->width, fb->height, fb->len / 1024, millis() - t0, afOk ? ov5640.getFWStatus() : 0xFF);
    if (sdOk && server.hasArg("speichern")) {
      char n[32]; snprintf(n, sizeof n, "/test-%03d.jpg", ++fotoNr);
      File f = SD_MMC.open(n, FILE_WRITE); if (f) { f.write(fb->buf, fb->len); f.close(); Serial.printf("gespeichert %s\n", n); }
    }
    server.setContentLength(fb->len); server.send(200, "image/jpeg", "");
    server.client().write(fb->buf, fb->len);
    esp_camera_fb_return(fb);
  });
  server.on("/fokus", [] { server.send(200, "text/plain", afOk ? String("FW-Status 0x") + String(ov5640.getFWStatus(), HEX) + " (0x10 = scharf)" : "kein AF"); });
  server.on("/xclk", [] {   // Kamera mit anderem Takt neu starten
    xclkMhz = server.arg("mhz").toInt(); esp_camera_deinit(); delay(200);
    bool ok = kameraStart(KARTEN[0]);
    server.send(200, "text/plain", String("XCLK ") + xclkMhz + " MHz: " + (ok ? "ok" : "Fehler"));
  });
  server.on("/klein", [] {   // Diagnose: Bildgroesse fs (Zahl aus framesize_t) setzen und Bild holen
    sensor_t* s = sen(); int fs = server.hasArg("fs") ? server.arg("fs").toInt() : (int)FRAMESIZE_VGA;
    int r = s->set_framesize(s, (framesize_t)fs); delay(300);
    camera_fb_t* fb = nullptr;
    for (int i = 0; i < 4 && !fb; i++) fb = esp_camera_fb_get();
    if (!fb) { server.send(500, "text/plain", "kein Bild bei fs=" + String(fs) + " set=" + String(r)); return; }
    server.setContentLength(fb->len); server.send(200, "image/jpeg", ""); server.client().write(fb->buf, fb->len); esp_camera_fb_return(fb);
  });
  server.on("/linse", [] {   // AF stoppen, Linse direkt auf Wert v (0..1023)
    sensor_t* s = sen(); int v = server.arg("v").toInt();
    s->set_reg(s, 0x3023, 0xff, 0x01); s->set_reg(s, 0x3022, 0xff, 0x08); delay(300);
    s->set_reg(s, 0x3603, 0xff, (v >> 4) & 0x3f); s->set_reg(s, 0x3602, 0xff, ((v & 0x0f) << 4) | 0x02); delay(400);
    server.send(200, "text/plain", regs());
  });
  server.on("/af", [] {   // Einzel-Autofokus
    sensor_t* s = sen();
    s->set_reg(s, 0x3023, 0xff, 0x01); s->set_reg(s, 0x3022, 0xff, 0x03);
    uint32_t t0 = millis(); while (s->get_reg(s, 0x3029, 0xff) != 0x10 && millis() - t0 < 6000) delay(50);
    s->set_reg(s, 0x3023, 0xff, 0x01); s->set_reg(s, 0x3022, 0xff, 0x06); delay(100);
    server.send(200, "text/plain", "AF " + String(millis() - t0) + " ms, " + regs());
  });
  server.on("/sweep", [] { String l = sweep(); server.send(200, "text/plain", l); });
  server.on("/versuch", [] { String l = versuch(); Serial.print(l); server.send(200, "text/plain", l); });
  server.on("/datei", [] {
    File f = SD_MMC.open(server.arg("n"));
    if (!f) { server.send(404, "text/plain", "fehlt"); return; }
    server.streamFile(f, "image/jpeg"); f.close();
  });
  server.begin();
}
void loop() { server.handleClient(); delay(2); }
