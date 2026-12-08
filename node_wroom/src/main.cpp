#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <assert.h>
#include "packet.h"

// Copy the "hub MAC" line that the hub prints at startup
uint8_t HUB_MAC[6] = {0x7C, 0xE8, 0xB1, 0xA3, 0x04, 0x78};

#define LED_PIN   2
#define SOIL_PIN  34  // both are ADC1: ADC2 does not work with the radio on
#define WATER_PIN 32
#define WATER_POWER_PIN 33  // water sensor "+" goes here, not 3V3: powered only while reading, so it does not polarise and drift down
#define SERVO_PIN 13  // the watering valve, on the same side as 5V; power the servo from this board's 5V and share GND
#define VALVE_CLOSED_US 600    // SG90 pulse widths: about 500 us = 0 deg, 2400 us = 180 deg
#define VALVE_OPEN_US   1500   // about 90 deg
#define SWEEP_MS        600    // while open the servo swings closed <-> open every 0.6 s, so watering is visible
#define HUB_LOST_MS 60000      // shortcut: closes only on silence; add a maximum open time if the pump can run dry

// Calibration: put your own raw values here (the serial log prints them)
#define SOIL_DRY    2524   // probe in air
#define SOIL_WET    968    // probe in water, up to the printed line
#define WATER_FULL  1800   // water sensor fully dipped

volatile int sendResult = -1;  // -1 waiting, 0 failed, 1 acknowledged
volatile bool valveOpen = false;

void setValve(bool open) {
  valveOpen = open;  // servoTask moves the servo
  Serial.printf("valve %s\n", open ? "open" : "closed");
}

// Own task because loop() blocks for seconds: swings while open, rests closed otherwise.
// 50 Hz signal whose pulse width sets the angle: 14-bit duty = us * 16384 / 20000
void servoTask(void *) {
  bool atOpen = false;
  for (;;) {
    atOpen = valveOpen && !atOpen;
    ledcWrite(SERVO_PIN, (atOpen ? VALVE_OPEN_US : VALVE_CLOSED_US) * 16384UL / 20000UL);
    vTaskDelay(pdMS_TO_TICKS(SWEEP_MS));
  }
}

// Runs in the Wi-Fi task: only the hub's command is accepted
void onReceive(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
  if (memcmp(info->src_addr, HUB_MAC, 6) != 0 || len != sizeof(HubCommand)) return;
  HubCommand c;
  memcpy(&c, data, sizeof c);
  if (c.magic == COMMAND_MAGIC) setValve(c.valveOpen);
}

void onSent(const esp_now_send_info_t *, esp_now_send_status_t status) {
  sendResult = status == ESP_NOW_SEND_SUCCESS;
}

int readRaw(int pin) {
  uint32_t sum = 0;
  for (int i = 0; i < 16; i++) sum += analogRead(pin);
  return sum / 16;
}

int8_t percent(int raw, int zero, int full) {
  return constrain(map(raw, zero, full, 0, 100), 0, 100);
}

// The hub sits on the hotspot's channel, which we do not know: try until it acknowledges
bool sendToHub(const NodePacket &p) {
  static uint8_t channel = 1;
  for (int attempt = 0; attempt < 13; attempt++) {
    esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE);
    sendResult = -1;
    if (esp_now_send(HUB_MAC, (const uint8_t *)&p, sizeof p) == ESP_OK) {
      uint32_t start = millis();
      while (sendResult < 0 && millis() - start < 100) delay(1);
      if (sendResult == 1) {
        Serial.printf("delivered on channel %u\n", channel);
        return true;
      }
    }
    channel = channel % 13 + 1;
  }
  return false;
}

void setup() {
  Serial.begin(115200);
  pinMode(LED_PIN, OUTPUT);
  pinMode(WATER_POWER_PIN, OUTPUT);
  // Self-check of the conversion
  assert(percent(SOIL_DRY, SOIL_DRY, SOIL_WET) == 0 && percent(SOIL_WET, SOIL_DRY, SOIL_WET) == 100);
  WiFi.mode(WIFI_STA);
  if (esp_now_init() != ESP_OK) {
    Serial.println("ESP-NOW init failed");
    ESP.restart();
  }
  esp_now_register_send_cb(onSent);
  esp_now_register_recv_cb(onReceive);
  ledcAttach(SERVO_PIN, 50, 14);
  setValve(false);  // safe state after every reboot
  xTaskCreate(servoTask, "servo", 2048, nullptr, 1, nullptr);
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, HUB_MAC, 6);
  if (esp_now_add_peer(&peer) != ESP_OK) Serial.println("add peer failed: set HUB_MAC");
}

void loop() {
  static uint32_t seq = 0;
  int soilRaw = readRaw(SOIL_PIN);
  digitalWrite(WATER_POWER_PIN, HIGH);
  delay(10);  // let the sensor settle
  int waterRaw = readRaw(WATER_PIN);
  digitalWrite(WATER_POWER_PIN, LOW);
  NodePacket p = {};
  p.magic = PACKET_MAGIC;
  p.seq = ++seq;
  p.soil = (soilRaw < 300 || soilRaw > 3900) ? -1 : percent(soilRaw, SOIL_DRY, SOIL_WET);
  p.water = percent(waterRaw, 0, WATER_FULL);
  p.valve = valveOpen;
  Serial.printf("#%lu soil=%d%% (raw %d) water=%d%% (raw %d)\n",
                p.seq, p.soil, soilRaw, p.water, waterRaw);
  bool ok = sendToHub(p);
  static uint32_t lastHubOk = 0;
  if (ok) lastHubOk = millis();
  else if (valveOpen && millis() - lastHubOk > HUB_LOST_MS) setValve(false);  // never leave the valve open with nobody in control
  if (!ok)
    Serial.printf("hub did not answer on any channel | sending to %02X:%02X:%02X:%02X:%02X:%02X\n",
                  HUB_MAC[0], HUB_MAC[1], HUB_MAC[2], HUB_MAC[3], HUB_MAC[4], HUB_MAC[5]);
  digitalWrite(LED_PIN, ok);  // LED on = last reading reached the hub
  delay(5000);
}
