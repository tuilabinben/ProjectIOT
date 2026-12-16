#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include "actuators.h"
#include "node_link.h"
#include "web.h"
#include "page.h"
#include "logo.h"
#include "secrets.h"  // AP_PASS; the router is chosen on the page, never written in the code

#define AP_SSID "SmartGarden"
#define RETRY_MS 30000
#define AP_WINDOW_MS 15000  // once the router is joined, our own network closes this long after nobody is on it
// BOOT_PIN (GPIO 0, the BOOT button) comes from the Arduino core; pressing it opens the network again

static WebServer server(80);
static DNSServer dns;
static Preferences prefs;
static String ssid, pass;
static bool unsaved = false, pending = false, cloud = false;
static uint32_t lastTry = 0, pendingAt = 0;
static float airT = NAN, airH = NAN;
static bool apOn = false;
static uint32_t apSince = 0;
static volatile bool bootPressed = false;

static void IRAM_ATTR onBoot() { bootPressed = true; }  // an interrupt, so a press during a slow connect is not missed

static void startAp() {
  apSince = millis();
  if (apOn) return;
  WiFi.softAP(AP_SSID, AP_PASS);
  dns.start(53, "*", WiFi.softAPIP());  // every name leads here, so phones pop the page up
  apOn = true;
  Serial.println("SmartGarden network ON");
}

static void stopAp() {
  dns.stop();
  WiFi.softAPdisconnect(true);  // ESP-NOW and the page on the router side keep working
  apOn = false;
  Serial.println("SmartGarden network OFF (press BOOT to turn it on)");
}

// Open while there is no router, so one can be chosen. Once connected it closes after AP_WINDOW_MS.
static void apLoop() {
  if (bootPressed) {
    bootPressed = false;
    startAp();
  }
  if (WiFi.status() != WL_CONNECTED) startAp();
  else if (apOn && WiFi.softAPgetStationNum() > 0) apSince = millis();  // never cut off someone using the page
  else if (apOn && millis() - apSince >= AP_WINDOW_MS) stopAp();
}

static void connectWifi() {
  lastTry = millis();
  if (ssid.isEmpty()) return;  // no network chosen on the page yet
  WiFi.disconnect();
  WiFi.begin(ssid.c_str(), pass.c_str());
}

// Searching for a network makes the radio hop channels, which drops our own network:
// so retry rarely, and never while someone is connected to the hub
static void keepWifi() {
  if (pending) {
    if (millis() - pendingAt < 500) return;  // let the HTTP reply leave first
    pending = false;
    connectWifi();
  }
  if (WiFi.status() == WL_CONNECTED) {
    if (unsaved && WiFi.SSID() == ssid) {  // saved only once it works, so a typo cannot replace a good one
      prefs.putString("ssid", ssid);
      prefs.putString("pass", pass);
      unsaved = false;
    }
    lastTry = millis();
  } else if (millis() - lastTry >= RETRY_MS) {
    if (WiFi.softAPgetStationNum() == 0) connectWifi();
    else {
      WiFi.disconnect();
      lastTry = millis();
    }
  }
}

// True when the visitor came in through the hub's own network
static bool fromAp() { return server.client().localIP() == WiFi.softAPIP(); }

static void sendJson(const JsonDocument &doc) {
  String out;
  serializeJson(doc, out);
  server.send(200, "application/json", out);
}

static void sendData() {
  int soil, water;
  nodeLinkReadings(soil, water);
  JsonDocument doc;
  doc["t"] = airT;  // NaN is sent as null
  doc["h"] = airH;
  if (soil >= 0) doc["soil"] = soil;  // a missing reading is left out, never made up
  if (water >= 0) doc["water"] = water;
  doc["valve"] = actuatorsValve();
  doc["pump"] = actuatorsBuzzer();
  if (WiFi.status() == WL_CONNECTED) {
    doc["ssid"] = WiFi.SSID();
    doc["ip"] = WiFi.localIP().toString();
  }
  doc["cloud"] = cloud;
  doc["ap"] = fromAp();
  sendJson(doc);
}

// shortcut: no login, anyone on the same network can switch the outputs; add server.authenticate() outside a demo
static void handleSet() {
  String what = server.arg("what"), on = server.arg("on");
  if ((what != "valve" && what != "pump") || (on != "0" && on != "1")) {
    server.send(400, "text/plain", "bad request");
    return;
  }
  actuatorsSet(what == "valve", on == "1");
  server.send(204);
}

// 202 while the scan runs, then 200 with the network names
static void handleScan() {
  int n = WiFi.scanComplete();
  if (n < 0) {
    if (n != WIFI_SCAN_RUNNING) {
      if (WiFi.status() != WL_CONNECTED) WiFi.disconnect();  // a scan fails during a connection attempt
      WiFi.scanNetworks(true);
    }
    server.send(202, "application/json", "[]");
    return;
  }
  JsonDocument doc;
  JsonArray names = doc.to<JsonArray>();
  for (int i = 0; i < n; i++)
    if (WiFi.SSID(i).length()) names.add(WiFi.SSID(i));
  WiFi.scanDelete();
  sendJson(doc);
}

static void handleWifi() {
  if (!fromAp()) {  // only someone who knows the hub's own password may move it to another network
    server.send(403, "text/plain", "Connect to the SmartGarden network to change Wi-Fi");
    return;
  }
  String s = server.arg("ssid"), p = server.arg("pass");
  if (s.length() < 1 || s.length() > 32 || (p.length() && (p.length() < 8 || p.length() > 63))) {
    server.send(400, "text/plain", "Name: 1-32 characters. Password: 8-63, or empty");
    return;
  }
  ssid = s;
  pass = p;
  unsaved = pending = true;
  pendingAt = millis();
  server.send(204);
}

void webBegin() {
  prefs.begin("wifi");
  ssid = prefs.getString("ssid", "");
  pass = prefs.getString("pass", "");
  WiFi.persistent(false);
  WiFi.setAutoReconnect(false);  // keepWifi() decides when to retry
  startAp();
  pinMode(BOOT_PIN, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(BOOT_PIN), onBoot, FALLING);
  connectWifi();

  server.on("/", HTTP_GET, [] { server.send_P(200, "text/html", PAGE); });
  server.on("/logo.png", HTTP_GET, [] { server.send_P(200, "image/png", (PGM_P)LOGO_PNG, sizeof LOGO_PNG); });
  server.on("/data", HTTP_GET, sendData);
  server.on("/set", HTTP_POST, handleSet);
  server.on("/scan", HTTP_GET, handleScan);
  server.on("/wifi", HTTP_POST, handleWifi);
  server.onNotFound([] {  // the phone's "is there internet?" check lands here and gets sent to the page
    server.sendHeader("Location", "http://" + server.client().localIP().toString() + "/");
    server.send(302);
  });
  server.begin();
}

void webLoop(bool cloudOnline) {
  cloud = cloudOnline;
  dns.processNextRequest();
  server.handleClient();
  keepWifi();
  apLoop();
}

void webSetAir(float t, float h) {
  airT = t;
  airH = h;
}
