// net.h - the networks. Normally this board joins "Apex". With the live picture switched on it hosts "Apex" itself,
// because it also has to join the camera's network and can join only one; the GPS board then joins here.
#pragma once
#include <Arduino.h>
namespace Net {
void begin();
void poll(void (*onLine)(char*));
void send(const char* s, size_t n);                    // to the app, through the GPS board
void setHost(bool on);
bool host();
bool linked();                                         // the GPS board is heard
void camera(const char* ssid, const char* pass);       // join the camera's network; nullptr: leave it
bool cameraUp();
}
