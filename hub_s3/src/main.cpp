#include <Arduino.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <DHT.h>
#include "ota.h"
#include "node_link.h"
#include "actuators.h"
#include "web.h"
#include "secrets.h"  // COREIOT_TOKEN (not in Git)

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
  WiFi.mode(WIFI_AP_STA);  // our own network for the web page, plus the router for CoreIOT
  nodeLinkBegin();
  webBegin();
  mqtt.setServer("app.coreiot.io", 1883);
  mqtt.setSocketTimeout(2);  // without internet, a long connect would freeze the local web page
  otaBegin(mqtt);
  actuatorsBegin(mqtt);
  mqtt.setCallback(onMqtt);
}

void loop() {
  static uint32_t last = 0;
  mqtt.loop();
  otaLoop();
  nodeLinkLoop(mqtt);
  webLoop(mqtt.connected());
  if (millis() - last < 5000) return;
  last = millis();

  // The sensor is read with or without a router: the local page needs it
  if (WiFi.status() != WL_CONNECTED) Serial.printf("No router, status=%d (choose one on the SmartGarden page)\n", WiFi.status());
  else if (!mqtt.connected()) connectMqtt();

  float t = dht.readTemperature();
  float h = dht.readHumidity();
  webSetAir(t, h);
  static IPAddress shown;  // print the page's address once, and again only if it changes
  if (WiFi.status() == WL_CONNECTED && WiFi.localIP() != shown) {
    shown = WiFi.localIP();
    Serial.printf("web page: http://%s (BOOT button opens the SmartGarden network)\n", shown.toString().c_str());
  }
  if (isnan(t) || isnan(h)) {  // never send a fake reading to the cloud
    Serial.println("DHT11 read failed, check wiring");
    return;
  }
  char json[64];
  snprintf(json, sizeof json, "{\"temperature\":%.1f,\"humidity\":%.0f}", t, h);
  bool sent = mqtt.connected() && mqtt.publish("v1/devices/me/telemetry", json);
  Serial.printf("v" FW_VERSION " %s %s\n", json, sent ? "sent" : "NOT sent");
}
