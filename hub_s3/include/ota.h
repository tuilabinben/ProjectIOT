#pragma once
#include <PubSubClient.h>

#define FW_TITLE   "hub_s3"
#define FW_VERSION "1.2"   // bump this before building an update

void otaBegin(PubSubClient &mqtt);   // call once in setup()
void otaOnConnect();                 // call after every MQTT connect
void otaLoop();                      // call in loop(); downloads when an update is pending
