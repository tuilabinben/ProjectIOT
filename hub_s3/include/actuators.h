#pragma once
#include <PubSubClient.h>

void actuatorsBegin(PubSubClient &mqtt);   // call once in setup(): both outputs start OFF
void actuatorsOnConnect();                 // call after every MQTT connect
void actuatorsOnMessage(char *topic, byte *payload, unsigned int length);  // CoreIOT remote commands
