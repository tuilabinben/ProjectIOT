#include <Arduino.h>

#define RGB_PIN 48  // onboard RGB; some S3 boards use 38

void setup() {
  Serial.begin(115200);
}

void loop() {
  static bool on = false;
  on = !on;
  neopixelWrite(RGB_PIN, 0, on ? 20 : 0, 0);
  // PSRAM about 8 MB and flash 16 MB confirms the N16R8 settings
  Serial.printf("hub alive | flash=%u PSRAM=%u\n", ESP.getFlashChipSize(), ESP.getPsramSize());
  delay(1000);
}
