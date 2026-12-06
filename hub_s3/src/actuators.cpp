#include <Arduino.h>
#include <ArduinoJson.h>
#include "actuators.h"

#define RELAY_PIN  5
#define BUZZER_PIN 6
// 1 if the relay switches ON when the pin is HIGH. Many modules are the opposite: set 0 then
#define RELAY_ACTIVE_HIGH 1

#define RPC_REQUEST_TOPIC "v1/devices/me/rpc/request/"

static PubSubClient *client;
static bool relayOn = false, buzzerOn = false;

static void setRelay(bool on) {
  relayOn = on;
  digitalWrite(RELAY_PIN, on == RELAY_ACTIVE_HIGH);
}

static void setBuzzer(bool on) {
  buzzerOn = on;
  digitalWrite(BUZZER_PIN, on);
}

static void publishState() {
  char json[48];
  snprintf(json, sizeof json, "{\"relay\":%d,\"buzzer\":%d}", relayOn, buzzerOn);
  client->publish("v1/devices/me/telemetry", json);
}

void actuatorsBegin(PubSubClient &mqtt) {
  client = &mqtt;
  pinMode(RELAY_PIN, OUTPUT);
  pinMode(BUZZER_PIN, OUTPUT);
  setRelay(false);   // safe state after every reboot
  setBuzzer(false);
}

void actuatorsOnConnect() {
  client->subscribe("v1/devices/me/rpc/request/+");
  publishState();
}

// Commands look like {"method":"setRelay","params":true}; the answer goes back to the same request id
void actuatorsOnMessage(char *topic, byte *payload, unsigned int length) {
  const char *id = topic + strlen(RPC_REQUEST_TOPIC);
  if (strlen(id) == 0 || strlen(id) > 16) return;
  JsonDocument doc;
  if (deserializeJson(doc, (const char *)payload, length)) return;
  const char *method = doc["method"] | "";
  bool value = doc["params"].as<bool>();

  const char *answer = "{\"error\":\"unknown method\"}";
  if (!strcmp(method, "setRelay"))       { setRelay(value);  answer = relayOn  ? "true" : "false"; }
  else if (!strcmp(method, "setBuzzer")) { setBuzzer(value); answer = buzzerOn ? "true" : "false"; }
  else if (!strcmp(method, "getRelay"))  answer = relayOn  ? "true" : "false";
  else if (!strcmp(method, "getBuzzer")) answer = buzzerOn ? "true" : "false";

  char reply[48];
  snprintf(reply, sizeof reply, "v1/devices/me/rpc/response/%s", id);
  client->publish(reply, answer);
  publishState();
  Serial.printf("[RPC] %s -> relay=%d buzzer=%d\n", method, relayOn, buzzerOn);
}
