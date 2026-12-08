#include <Arduino.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <DHT.h>
#include "ota.h"
#include "node_link.h"
#include "actuators.h"
#include "secrets.h"  // WIFI_SSID, WIFI_PASS, COREIOT_TOKEN (not in Git)

#define DHT_PIN 4
#define RPC_PREFIX "v1/devices/me/rpc/request/"

DHT dht(DHT_PIN, DHT11);
WiFiClient net;
PubSubClient mqtt(net);

// One MQTT callback only: remote commands go to the outputs, everything else is firmware info
void onMqtt(char *topic, byte *payload, unsigned int length) {
  if (!strncmp(topic, RPC_PREFIX, strlen(RPC_PREFIX))) actuatorsOnMessage(topic, payload, length);
  else {  // shared attributes: firmware info and the switch panel
    otaOnMessage(topic, payload, length);
    actuatorsOnAttributes(payload, length);
  }
}

void connectMqtt() {
  Serial.print("Connecting to CoreIOT... ");
  // The device token is the MQTT user name; there is no password
  if (mqtt.connect("hub_s3", COREIOT_TOKEN, nullptr)) {
    Serial.println("ok");
    otaOnConnect();
    actuatorsOnConnect();
  } else Serial.printf("failed, state=%d\n", mqtt.state());
}

void setup() {
  Serial.begin(115200);
  dht.begin();
  WiFi.mode(WIFI_STA);
  nodeLinkBegin();
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  mqtt.setServer("app.coreiot.io", 1883);
  otaBegin(mqtt);
  actuatorsBegin(mqtt);
  mqtt.setCallback(onMqtt);
}

void loop() {
  static uint32_t last = 0;
  mqtt.loop();
  otaLoop();
  nodeLinkLoop(mqtt);
  if (millis() - last < 5000) return;
  last = millis();

  if (WiFi.status() != WL_CONNECTED) {
    Serial.printf("Waiting for Wi-Fi... status=%d\n", WiFi.status());
    return;
  }
  if (!mqtt.connected()) connectMqtt();

  float t = dht.readTemperature();
  float h = dht.readHumidity();
  if (isnan(t) || isnan(h)) {  // never send a fake reading to the cloud
    Serial.println("DHT11 read failed, check wiring");
    return;
  }
  char json[64];
  snprintf(json, sizeof json, "{\"temperature\":%.1f,\"humidity\":%.0f}", t, h);
  bool sent = mqtt.connected() && mqtt.publish("v1/devices/me/telemetry", json);
  Serial.printf("v" FW_VERSION " %s %s\n", json, sent ? "sent" : "NOT sent");
}
