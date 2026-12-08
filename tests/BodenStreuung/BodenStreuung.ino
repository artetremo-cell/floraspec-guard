// Test: Streuung der Bodenfeuchte-Einzelproben an GPIO 34 (angeschlossen vs. abgezogen)
const int PIN_BODEN = 34;
void setup() {
  Serial.begin(115200);
  pinMode(2, OUTPUT); digitalWrite(2, LOW);
  analogSetPinAttenuation(PIN_BODEN, ADC_11db);
}
void stat(const char *name, int n, int pauseUs) {
  static int w[256];
  long s = 0; int mn = 99999, mx = -1;
  for (int i = 0; i < n; i++) { w[i] = analogReadMilliVolts(PIN_BODEN); s += w[i]; if (w[i] < mn) mn = w[i]; if (w[i] > mx) mx = w[i]; if (pauseUs) delayMicroseconds(pauseUs); }
  float m = s / (float)n, q = 0; for (int i = 0; i < n; i++) q += (w[i] - m) * (w[i] - m);
  Serial.printf("%s mittel=%.0f min=%d max=%d spanne=%d sd=%.1f  ", name, m, mn, mx, mx - mn, sqrt(q / n));
}
void loop() {
  Serial.printf("[%lu] ", millis() / 1000);
  stat("A256/500us", 256, 500);
  stat("B64/0us", 64, 0);
  Serial.println();
  delay(1000);
}
