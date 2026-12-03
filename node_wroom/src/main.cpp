#include <Arduino.h>
#include <WiFi.h>

#define LED_PIN 2  // onboard LED on most WROOM dev boards

void setup() {
  Serial.begin(115200);
  pinMode(LED_PIN, OUTPUT);
  WiFi.mode(WIFI_STA);
}

void loop() {
  digitalWrite(LED_PIN, !digitalRead(LED_PIN));
  Serial.print("node alive | MAC ");
  Serial.println(WiFi.macAddress());  // note this down for ESP-NOW
  delay(1000);
}
