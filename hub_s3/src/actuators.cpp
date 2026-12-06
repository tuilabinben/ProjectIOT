#include <Arduino.h>
#include <ArduinoJson.h>
#include "actuators.h"
#include "node_link.h"

#define BUZZER_PIN 6

#define RPC_REQUEST_TOPIC "v1/devices/me/rpc/request/"

static PubSubClient *client;
static bool buzzerOn = false, valveOpen = false;

static void setValve(bool open) {
  valveOpen = open;
  nodeLinkSetValve(open);  // the valve sits on the node, next to the plant
}

static void setBuzzer(bool on) {
  buzzerOn = on;
  digitalWrite(BUZZER_PIN, on);
}

static void publishState() {
  char json[64];
  snprintf(json, sizeof json, "{\"buzzer\":%d,\"valve\":%d}", buzzerOn, valveOpen);
  client->publish("v1/devices/me/telemetry", json);
}

void actuatorsBegin(PubSubClient &mqtt) {
  client = &mqtt;
  pinMode(BUZZER_PIN, OUTPUT);
  // safe state after every reboot
  setBuzzer(false);
  setValve(false);
}

void actuatorsOnConnect() {
  client->subscribe("v1/devices/me/rpc/request/+");
  publishState();
}

// Commands look like {"method":"setValve","params":true}; the answer goes back to the same request id
void actuatorsOnMessage(char *topic, byte *payload, unsigned int length) {
  const char *id = topic + strlen(RPC_REQUEST_TOPIC);
  if (strlen(id) == 0 || strlen(id) > 16) return;
  JsonDocument doc;
  if (deserializeJson(doc, (const char *)payload, length)) return;
  const char *method = doc["method"] | "";
  bool value = doc["params"].as<bool>();

  const char *answer = "{\"error\":\"unknown method\"}";
  if (!strcmp(method, "setBuzzer"))      { setBuzzer(value); answer = buzzerOn ? "true" : "false"; }
  else if (!strcmp(method, "setValve"))  { setValve(value);  answer = valveOpen ? "true" : "false"; }
  else if (!strcmp(method, "getBuzzer")) answer = buzzerOn ? "true" : "false";
  else if (!strcmp(method, "getValve"))  answer = valveOpen ? "true" : "false";

  char reply[48];
  snprintf(reply, sizeof reply, "v1/devices/me/rpc/response/%s", id);
  client->publish(reply, answer);
  publishState();
  Serial.printf("[RPC] %s -> buzzer=%d valve=%d\n", method, buzzerOn, valveOpen);
}
