// Hardwaretest Kopf: ESP32-2432S028R (ILI9341 320x240, XPT2046, SD, RGB-LED, LDR)
#define LGFX_USE_V1
#include <LovyanGFX.hpp>
#include <SPI.h>
#include <SD.h>
struct Roh { int a, b; };   // a = Kommando 0x91, b = Kommando 0xD0

class LGFX : public lgfx::LGFX_Device {
public: lgfx::Panel_ILI9341 panel; private: lgfx::Bus_SPI bus; lgfx::Light_PWM light;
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

// XPT2046 per Bit-Bang (eigene Pins am CYD), Protokoll wie Bibliothek XPT2046_Bitbang
const int T_CLK = 25, T_MOSI = 32, T_MISO = 39, T_CS = 33;
uint16_t xptRaw(uint8_t cmd) {           // CS muss schon LOW sein
  for (int i = 7; i >= 0; i--) {
    digitalWrite(T_MOSI, (cmd >> i) & 1);
    digitalWrite(T_CLK, LOW); delayMicroseconds(5);
    digitalWrite(T_CLK, HIGH); delayMicroseconds(5);
  }
  digitalWrite(T_MOSI, LOW); digitalWrite(T_CLK, LOW);
  uint16_t v = 0;
  for (int i = 15; i >= 0; i--) {
    digitalWrite(T_CLK, HIGH); delayMicroseconds(5);
    digitalWrite(T_CLK, LOW); delayMicroseconds(5);
    v |= digitalRead(T_MISO) << i;
  }
  return v >> 4;
}
// Median aus 5 Messungen; Streuung zu gross -> ungueltig
int median5(uint8_t cmd, int &spanne) {
  int v[5]; for (int i = 0; i < 5; i++) v[i] = xptRaw(cmd);
  for (int i = 1; i < 5; i++) for (int j = i; j > 0 && v[j] < v[j - 1]; j--) { int t = v[j]; v[j] = v[j - 1]; v[j - 1] = t; }
  spanne = v[3] - v[1];
  return v[2];
}
uint32_t verworfen = 0;
// Rohpunkt lesen, Druck = z1 + 4095 - z2; vorher und nachher Druck pruefen
bool rohPunkt(Roh &q, int &z) {
  digitalWrite(T_CS, LOW);
  z = xptRaw(0xB1) + 4095 - xptRaw(0xC1);
  bool ok = z >= 600;
  if (ok) {
    int sa, sb;
    q.a = median5(0x91, sa); q.b = median5(0xD1, sb);
    int z2 = xptRaw(0xB1) + 4095 - xptRaw(0xC0);   // letzter Befehl PD=00
    if (z2 < 600 || sa > 40 || sb > 40) { ok = false; verworfen++; }
  } else xptRaw(0xD0);
  digitalWrite(T_CS, HIGH);
  return ok;
}

SPIClass sdspi(VSPI);
String sdInfo = "SD: ?";
void led(int r, int g, int b) { digitalWrite(4, !r); digitalWrite(16, !g); digitalWrite(17, !b); }

void testSD() {
  sdspi.begin(18, 19, 23, 5);
  if (!SD.begin(5, sdspi, 20000000)) { Serial.println("SD: Init fehlgeschlagen"); sdInfo = "SD: FEHLER"; return; }
  uint8_t t = SD.cardType();
  Serial.printf("SD: Typ=%s Karte=%llu MB Volume=%llu MB belegt=%llu MB\n",
    t == CARD_SDHC ? "SDHC/SDXC" : t == CARD_SD ? "SD" : t == CARD_MMC ? "MMC" : "?",
    SD.cardSize() >> 20, SD.totalBytes() >> 20, SD.usedBytes() >> 20);
  static uint8_t buf[4096]; for (int i = 0; i < 4096; i++) buf[i] = i * 7;
  uint32_t t0 = millis();
  File f = SD.open("/hwtest.bin", FILE_WRITE); for (int i = 0; i < 256; i++) f.write(buf, 4096); f.close();
  uint32_t tw = millis() - t0; t0 = millis();
  f = SD.open("/hwtest.bin"); bool ok = true; static uint8_t rb[4096];
  for (int i = 0; i < 256; i++) { f.read(rb, 4096); if (memcmp(rb, buf, 4096)) ok = false; } f.close();
  uint32_t tr = millis() - t0;
  SD.remove("/hwtest.bin");
  Serial.printf("SD: 1 MB schreiben %u ms, lesen %u ms, Vergleich %s\n", tw, tr, ok ? "OK" : "FEHLER");
  sdInfo = String("SD: ") + (uint32_t)(SD.totalBytes() >> 20) + " MB, R/W " + (ok ? "OK" : "FEHLER");
}

// --- Touch-Kalibrierung: 4 Zielkreuze ---
int tauschen = 0; float kx, dx, ky, dy;   // Bildschirm = k * roh + d
void kreuz(int x, int y, uint16_t f) { lcd.drawLine(x - 10, y, x + 10, y, f); lcd.drawLine(x, y - 10, x, y + 10, f); lcd.drawCircle(x, y, 4, f); }

bool tippen(Roh &r) {       // wartet auf Druck, mittelt, wartet aufs Loslassen
  Roh q; int z; uint32_t hb = millis();
  while (!rohPunkt(q, z)) { delay(10);
    if (millis() - hb > 3000) { hb = millis(); Serial.printf("warte auf Tipp (z=%d)\n", z); } }
  delay(40); long sa = 0, sb = 0; int n = 0, los = 0;
  while (los < 5) { if (rohPunkt(q, z)) { sa += q.a; sb += q.b; n++; los = 0; } else los++; delay(10); }
  if (n < 5) return false;
  r.a = sa / n; r.b = sb / n; return true;
}

void kalibrieren() {
  const int zx[4] = { 20, 300, 20, 300 }, zy[4] = { 20, 20, 220, 220 };
  Roh r[4];
  for (int i = 0; i < 4; i++) {
    lcd.fillScreen(TFT_BLACK); lcd.setTextColor(TFT_WHITE); lcd.setTextSize(2);
    lcd.drawCenterString("Kreuz antippen", 160, 100); lcd.setTextSize(1);
    lcd.drawCenterString(String(i + 1) + " / 4", 160, 125);
    kreuz(zx[i], zy[i], TFT_RED);
    Serial.printf("Kalib: Kreuz %d gezeigt\n", i + 1);
    while (!tippen(r[i])) {}
    Serial.printf("Kalib Punkt %d (%d,%d): a=%d b=%d\n", i + 1, zx[i], zy[i], r[i].a, r[i].b);
    kreuz(zx[i], zy[i], TFT_GREEN); delay(400);
  }
  // Welche Rohachse aendert sich von links nach rechts?
  int da = abs((r[1].a + r[3].a) - (r[0].a + r[2].a)), db = abs((r[1].b + r[3].b) - (r[0].b + r[2].b));
  tauschen = db > da ? 1 : 0;
  auto X = [&](Roh q) { return tauschen ? q.b : q.a; };
  auto Y = [&](Roh q) { return tauschen ? q.a : q.b; };
  float xl = (X(r[0]) + X(r[2])) / 2.0, xr = (X(r[1]) + X(r[3])) / 2.0;
  float yo = (Y(r[0]) + Y(r[1])) / 2.0, yu = (Y(r[2]) + Y(r[3])) / 2.0;
  kx = 280.0 / (xr - xl); dx = 20 - kx * xl;
  ky = 200.0 / (yu - yo); dy = 20 - ky * yo;
  Serial.printf("KALIBRIERUNG: tauschen=%d kx=%.5f dx=%.2f ky=%.5f dy=%.2f\n", tauschen, kx, dx, ky, dy);
  File f = SD.open("/touch-kalib.txt", FILE_WRITE);
  if (f) { f.printf("tauschen=%d\nkx=%.6f\ndx=%.3f\nky=%.6f\ndy=%.3f\n", tauschen, kx, dx, ky, dy); f.close(); Serial.println("Kalibrierung auf SD gespeichert"); }
}

void setup() {
  Serial.begin(115200); delay(300);
  Serial.println("\nDISPLAYTEST START");
  pinMode(4, OUTPUT); pinMode(16, OUTPUT); pinMode(17, OUTPUT); led(0, 0, 0);
  pinMode(T_CLK, OUTPUT); pinMode(T_MOSI, OUTPUT); pinMode(T_CS, OUTPUT); pinMode(T_MISO, INPUT);
  digitalWrite(T_CS, HIGH); digitalWrite(T_CLK, LOW);
  analogSetPinAttenuation(34, ADC_0db);

  lcd.init(); lcd.setBrightness(255); lcd.setRotation(1);
  const uint16_t farben[] = { TFT_RED, TFT_GREEN, TFT_BLUE, TFT_WHITE, TFT_BLACK };
  const char* namen[] = { "ROT", "GRUEN", "BLAU", "WEISS", "SCHWARZ" };
  for (int i = 0; i < 5; i++) { lcd.fillScreen(farben[i]); led(i == 0, i == 1, i == 2); Serial.printf("Bild: %s\n", namen[i]); delay(500); }
  led(0, 0, 0);
  testSD();
  File kf = SD.open("/touch-kalib.txt");
  if (kf) {
    String t = kf.readString(); kf.close();
    sscanf(t.c_str(), "tauschen=%d\nkx=%f\ndx=%f\nky=%f\ndy=%f", (int*)&tauschen, &kx, &dx, &ky, &dy);
    Serial.printf("Kalibrierung von SD: tauschen=%d kx=%.5f dx=%.2f ky=%.5f dy=%.2f\n", tauschen, kx, dx, ky, dy);
  } else { Serial.println("starte Kalibrierung"); kalibrieren(); }
  lcd.fillScreen(TFT_BLACK);
  lcd.setTextColor(TFT_GREEN); lcd.setTextSize(2); lcd.drawString("FloraSpec Kopf-Test", 10, 5);
  lcd.setTextSize(1); lcd.setTextColor(TFT_WHITE); lcd.drawString(sdInfo, 10, 30);
  lcd.drawString("Tippen = Punkt malen (kalibriert)", 10, 42);
  kreuz(20, 20, TFT_DARKGREY); kreuz(300, 20, TFT_DARKGREY); kreuz(20, 220, TFT_DARKGREY); kreuz(300, 220, TFT_DARKGREY); kreuz(160, 120, TFT_DARKGREY);
  Serial.println("Jetzt aufs Display tippen ...");
}

uint32_t letzt = 0;
void loop() {
  Roh q; int z;
  if (rohPunkt(q, z)) {
    int rx = tauschen ? q.b : q.a, ry = tauschen ? q.a : q.b;
    int sx = kx * rx + dx, sy = ky * ry + dy;
    lcd.fillCircle(constrain(sx, 0, 319), constrain(sy, 0, 239), 2, TFT_YELLOW);
    if (millis() - letzt > 120) { letzt = millis(); Serial.printf("Touch a=%d b=%d z=%d -> %d,%d (verworfen bisher %u)\n", q.a, q.b, z, sx, sy, verworfen); }
  }
  static uint32_t tl = 0;
  if (millis() - tl > 2000) { tl = millis();
    int l = analogRead(34);
    lcd.fillRect(10, 225, 200, 10, TFT_BLACK); lcd.setTextColor(TFT_CYAN); lcd.drawString(String("Licht (LDR): ") + l, 10, 225);
    Serial.printf("LDR=%d\n", l);
  }
  delay(5);
}
