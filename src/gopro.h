// gopro.h - the Bluetooth side: one GoPro, in a task of its own because connecting takes seconds.
#pragma once
#include <Arduino.h>
namespace GoPro {
struct Status {
  const char* state = "off";       // off, search, link (connecting), ready, unpaired
  bool rec = false, busy = false, hot = false, apOn = false;
  int battery = -1, band = -1, sd = -1, group = -1;
  uint32_t leftS = 0, recS = 0;    // recording time left on the card, and of the running recording
  char name[24] = "", fw[24] = "", err[40] = "";
};
void begin();
Status status();
void want(bool on);                          // be connected (this wakes a sleeping camera) or leave it alone
void pair();                                 // take the nearest camera in pairing mode instead of the known one
void record(bool on);
void sleep();
void setTime(const uint8_t local[10]);       // year(2) month day hour minute second offset_min(2) dst, sent when connected
void needAp(bool on);                        // the camera's own Wi-Fi, for the live picture
bool apReady(char ssid[33], char pass[64]);  // it is on, and this is how to join
void band24();                               // ask the camera for 2.4 GHz, the only band this board has
bool known();
}
