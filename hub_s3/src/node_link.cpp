#include <Arduino.h>
#include <WiFi.h>
#include <esp_mac.h>
#include <esp_now.h>
#include "node_link.h"
#include "packet.h"

static const uint8_t NODE_MAC[6] = {0x8C, 0x94, 0xDF, 0x47, 0x74, 0x90};

static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
static NodePacket latest;
static bool fresh = false;
static bool valveWanted = false;  // closed after every hub reboot; the next node reading corrects the node
static int lastSoil = -1, lastWater = -1;
static uint32_t lastNodeAt = 0;

void nodeLinkReadings(int &soil, int &water) {
  bool alive = lastNodeAt && millis() - lastNodeAt < 30000;  // do not show a silent node's old values
  soil = alive ? lastSoil : -1;
  water = alive ? lastWater : -1;
}

static void sendValve() {
  HubCommand c = {COMMAND_MAGIC, valveWanted};
  esp_now_send(NODE_MAC, (const uint8_t *)&c, sizeof c);
}

void nodeLinkSetValve(bool open) {
  valveWanted = open;
  sendValve();
}

// Runs in the Wi-Fi task: only check and copy here
static void onReceive(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
  if (memcmp(info->src_addr, NODE_MAC, 6) != 0 || len != sizeof(NodePacket)) return;
  NodePacket p;
  memcpy(&p, data, sizeof p);
  if (p.magic != PACKET_MAGIC) return;
  portENTER_CRITICAL(&mux);
  latest = p;
  fresh = true;
  portEXIT_CRITICAL(&mux);
}

void nodeLinkBegin() {
  WiFi.setSleep(false);  // with power saving on, the hub misses ESP-NOW messages
  uint8_t mac[6];
  esp_read_mac(mac, ESP_MAC_WIFI_STA);  // WiFi.macAddress() printed all zeros here
  Serial.printf("hub MAC " MACSTR "\n", MAC2STR(mac));
  if (esp_now_init() != ESP_OK) {
    Serial.println("ESP-NOW init failed");
    return;
  }
  esp_now_register_recv_cb(onReceive);
  esp_now_peer_info_t peer = {};  // channel 0 = whatever channel the hub's Wi-Fi is on
  memcpy(peer.peer_addr, NODE_MAC, 6);
  if (esp_now_add_peer(&peer) != ESP_OK) Serial.println("add node peer failed");
}

void nodeLinkLoop(PubSubClient &mqtt) {
  static uint32_t lastSeq = 0, received = 0, lost = 0;
  portENTER_CRITICAL(&mux);
  NodePacket p = latest;
  bool isNew = fresh;
  fresh = false;
  portEXIT_CRITICAL(&mux);
  if (!isNew || p.seq == lastSeq) return;  // same seq = a retry we already have

  if (p.seq > lastSeq && lastSeq) lost += p.seq - lastSeq - 1;  // a smaller seq means the node rebooted
  lastSeq = p.seq;
  received++;
  lastSoil = p.soil;
  lastWater = p.water;
  lastNodeAt = millis();
  if ((p.valve == 1) != valveWanted) sendValve();  // the first command was lost, or the hub rebooted

  // Leave invalid sensors out instead of sending fake values
  char json[128];
  int n = snprintf(json, sizeof json, "{\"water_level\":%d", p.water);
  if (p.soil >= 0) n += snprintf(json + n, sizeof json - n, ",\"soil_moisture\":%d", p.soil);
  snprintf(json + n, sizeof json - n, ",\"node_received\":%lu,\"node_lost\":%lu}", received, lost);
  bool sent = mqtt.connected() && mqtt.publish("v1/devices/me/telemetry", json);
  Serial.printf("node #%lu %s %s\n", p.seq, json, sent ? "sent" : "NOT sent");
}
