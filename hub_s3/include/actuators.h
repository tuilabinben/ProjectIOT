#pragma once
#include <PubSubClient.h>

void actuatorsBegin(PubSubClient &mqtt);   // call once in setup(): both outputs start OFF
void actuatorsOnConnect();                 // call after every MQTT connect
void actuatorsOnMessage(char *topic, byte *payload, unsigned int length);  // CoreIOT remote commands
void actuatorsOnAttributes(byte *payload, unsigned int length);            // dashboard switch panel (van_a, bom)
void actuatorsSet(bool isValve, bool on);  // local web page: valve, or else the pump buzzer
bool actuatorsValve();
bool actuatorsBuzzer();
