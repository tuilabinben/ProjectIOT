// The ESP-NOW messages between the node and the hub
#pragma once
#include <stdint.h>

#define PACKET_MAGIC  0x53474431  // "SGD1": node -> hub reading; rejects messages that are not ours
#define COMMAND_MAGIC 0x53474332  // "SGC2": hub -> node command

struct NodePacket {
  uint32_t magic;
  uint32_t seq;      // reading number, so the hub can count lost ones
  int8_t soil;       // soil moisture 0-100 %; -1 if invalid
  int8_t water;      // tank water level 0-100 %
  int8_t valve;      // 1 = valve open now; the hub resends the command if this is not what it wants
};

struct HubCommand {
  uint32_t magic;
  uint8_t valveOpen;
};
