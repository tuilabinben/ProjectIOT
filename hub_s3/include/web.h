#pragma once

// The hub's own Wi-Fi network and web page
void webBegin();                   // call once, after WiFi.mode(WIFI_AP_STA); also joins the router
void webLoop(bool cloudOnline);    // call every loop()
void webSetAir(float t, float h);  // latest DHT reading, NaN if it failed
