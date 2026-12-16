#include <Arduino.h>
#include <ArduinoJson.h>
#include "actuators.h"
#include "node_link.h"

#define BUZZER_PIN 6
#define BUZZER_DUTY 100  // volume, 0-255 (255 = full); if still too loud, add a 100-220 ohm resistor in series

#define RPC_REQUEST_TOPIC "v1/devices/me/rpc/request/"

static PubSubClient *client;
static bool buzzerOn = false, valveOpen = false;

static void setValve(bool open) {
  valveOpen = open;
  nodeLinkSetValve(open);  // the valve sits on the node, next to the plant
}

static void setBuzzer(bool on) {
  buzzerOn = on;
  ledcWrite(BUZZER_PIN, on ? BUZZER_DUTY : 0);
}

static void publishState() {
  char json[64];
  snprintf(json, sizeof json, "{\"buzzer\":%d,\"valve\":%d}", buzzerOn, valveOpen);
  client->publish("v1/devices/me/telemetry", json);
}

bool actuatorsValve() { return valveOpen; }
bool actuatorsBuzzer() { return buzzerOn; }

void actuatorsSet(bool isValve, bool on) {
  if (isValve) setValve(on);
  else setBuzzer(on);
  publishState();  // so CoreIOT sees local changes too (does nothing while offline)
  Serial.printf("[WEB] buzzer=%d valve=%d\n", buzzerOn, valveOpen);
}

void actuatorsBegin(PubSubClient &mqtt) {
  client = &mqtt;
  ledcAttach(BUZZER_PIN, 2000, 8);  // 2 kHz PWM: a short duty gives a quieter beep
  // safe state after every reboot
  setBuzzer(false);
  setValve(false);
}

void actuatorsOnConnect() {
  client->subscribe("v1/devices/me/rpc/request/+");
  // The dashboard switch panel keeps its state in shared attributes: get it after every reconnect
  client->publish("v1/devices/me/attributes/request/2", "{\"sharedKeys\":\"van_a,bom\"}");
  publishState();
}

static bool truthy(JsonVariant v) { return v.is<bool>() ? v.as<bool>() : v == "true"; }

// Switch panel: van_a = valve, bom ("pump") = buzzer standing in for the pump; arrives flat or under "shared"
void actuatorsOnAttributes(byte *payload, unsigned int length) {
  JsonDocument doc;
  if (deserializeJson(doc, (const char *)payload, length)) return;
  JsonVariant a = doc["shared"].is<JsonObject>() ? doc["shared"].as<JsonVariant>() : doc.as<JsonVariant>();
  if (a["van_a"].isNull() && a["bom"].isNull()) return;
  if (!a["van_a"].isNull()) setValve(truthy(a["van_a"]));
  if (!a["bom"].isNull()) setBuzzer(truthy(a["bom"]));
  publishState();
  Serial.printf("[ATTR] buzzer=%d valve=%d\n", buzzerOn, valveOpen);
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
