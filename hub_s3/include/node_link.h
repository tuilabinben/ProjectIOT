#pragma once
#include <PubSubClient.h>

void nodeLinkBegin();                  // call after WiFi.mode()
void nodeLinkLoop(PubSubClient &mqtt); // forwards new node readings to CoreIOT
