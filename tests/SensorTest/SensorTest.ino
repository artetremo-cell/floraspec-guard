// Sensortest: 2x DHT22 an GPIO 4/5, kapazitiver Bodenfeuchtesensor an GPIO 34
#include <DHT.h>
DHT dhtA(4, DHT22);
DHT dhtB(5, DHT22);
void setup() {
  Serial.begin(115200);
  analogSetPinAttenuation(34, ADC_11db);
  dhtA.begin(); dhtB.begin();
  delay(2000);
  Serial.println("SENSORTEST START");
}
void loop() {
  float tA = dhtA.readTemperature(), hA = dhtA.readHumidity();
  float tB = dhtB.readTemperature(), hB = dhtB.readHumidity();
  int roh = analogRead(34);
  int mv = analogReadMilliVolts(34);
  Serial.printf("DHT@4: %.1f C %.1f %% | DHT@5: %.1f C %.1f %% | Boden@34: roh=%d %d mV\n", tA, hA, tB, hB, roh, mv);
  delay(2500);
}
