#include <Arduino.h>
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <Update.h>
#include <WiFiClientSecure.h>
#include <assert.h>
#include "ota.h"
#include "coreiot_ca.h"
#include "secrets.h"

// shortcut: no rollback if a new firmware boots but misbehaves; reflash by USB, add rollback if the board is out of reach
static PubSubClient *client;
static String title, version, checksum, algorithm;
static bool pending = false;

static bool needsUpdate(const String &t, const String &v) {
  return t == FW_TITLE && v.length() > 0 && v != FW_VERSION;
}

static void report(const char *state, const char *error = "") {
  char json[160];
  snprintf(json, sizeof json, "{\"fw_state\":\"%s\",\"fw_error\":\"%s\"}", state, error);
  client->publish("v1/devices/me/telemetry", json);
  Serial.printf("[OTA] %s %s\n", state, error);
}

// CoreIOT sends the firmware info either flat (a change) or under "shared" (our request)
static void onMessage(char *topic, byte *payload, unsigned int length) {
  JsonDocument doc;
  if (deserializeJson(doc, (const char *)payload, length)) return;
  JsonVariant info = doc.as<JsonVariant>();
  if (doc["shared"].is<JsonObject>()) info = doc["shared"].as<JsonVariant>();
  if (!info["fw_title"].is<const char *>() || !info["fw_version"].is<const char *>()) return;
  title     = info["fw_title"].as<String>();
  version   = info["fw_version"].as<String>();
  checksum  = info["fw_checksum"] | "";
  algorithm = info["fw_checksum_algorithm"] | "";
  pending = true;  // download from loop(), not from inside the MQTT callback
}

// Returns nullptr on success, otherwise the reason
static const char *install() {
  WiFiClientSecure tls;
  tls.setCACert(COREIOT_CA);  // checks the server, so the token and firmware are protected
  HTTPClient http;
  String url = String("https://app.coreiot.io/api/v1/") + COREIOT_TOKEN +
               "/firmware?title=" + title + "&version=" + version;
  if (!http.begin(tls, url)) return "bad URL";
  if (http.GET() != HTTP_CODE_OK) return "download request failed";
  int size = http.getSize();
  if (size <= 0) return "unknown size";
  if (!Update.begin(size)) return "does not fit in the spare slot";
  const char *error = nullptr;
  if (!Update.setMD5(checksum.c_str())) error = "bad MD5 value";
  else if (Update.writeStream(*http.getStreamPtr()) != (size_t)size) error = "download incomplete";
  else if (!Update.end()) error = "checksum or image check failed";
  if (error) Update.abort();  // the running firmware stays active
  return error;
}

void otaBegin(PubSubClient &mqtt) {
  // Self-check of the update decision
  assert(needsUpdate(FW_TITLE, "other") && !needsUpdate(FW_TITLE, FW_VERSION) && !needsUpdate("node", "other"));
  client = &mqtt;
  mqtt.setBufferSize(512);
  mqtt.setCallback(onMessage);
}

void otaOnConnect() {
  client->subscribe("v1/devices/me/attributes");
  client->subscribe("v1/devices/me/attributes/response/+");
  client->publish("v1/devices/me/telemetry",
                  "{\"current_fw_title\":\"" FW_TITLE "\",\"current_fw_version\":\"" FW_VERSION "\"}");
  // Ask for an update assigned while we were offline
  client->publish("v1/devices/me/attributes/request/1",
                  "{\"sharedKeys\":\"fw_title,fw_version,fw_checksum,fw_checksum_algorithm\"}");
}

void otaLoop() {
  if (!pending) return;
  pending = false;
  Preferences prefs;
  prefs.begin("ota");
  if (title == FW_TITLE && version == FW_VERSION) {
    prefs.remove("md5");
    report("UPDATED");
  } else if (needsUpdate(title, version)) {
    algorithm.toUpperCase();
    if (algorithm != "MD5") report("FAILED", "choose MD5 as checksum algorithm");
    // Same file already installed but version unchanged: do not flash it forever
    else if (prefs.getString("md5") == checksum) report("FAILED", "FW_VERSION in this file was not bumped");
    else {
      report("DOWNLOADING");
      const char *error = install();
      if (error) report("FAILED", error);
      else {
        prefs.putString("md5", checksum);
        report("UPDATING");
        delay(1000);
        ESP.restart();
      }
    }
  }
  prefs.end();
}
