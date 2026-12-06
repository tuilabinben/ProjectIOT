// The ESP-NOW message, used by both the node and the hub
#pragma once
#include <stdint.h>

#define PACKET_MAGIC 0x53474431  // "SGD1": rejects messages that are not ours

struct NodePacket {
  uint32_t magic;
  uint32_t seq;      // reading number, so the hub can count lost ones
  int8_t soil;       // soil moisture 0-100 %; -1 if invalid
  int8_t water;      // tank water level 0-100 %
};
