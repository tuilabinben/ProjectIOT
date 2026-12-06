#pragma once
#include <PubSubClient.h>

void nodeLinkBegin();                  // call after WiFi.mode()
void nodeLinkLoop(PubSubClient &mqtt); // forwards new node readings to CoreIOT
void nodeLinkSetValve(bool open);      // the valve is on the node: tell it, and keep telling it until it matches
