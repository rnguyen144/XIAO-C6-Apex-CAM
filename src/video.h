// video.h - from the camera's UDP stream to one WebSocket client, in a task of its own.
#pragma once
#include <Arduino.h>
namespace Video {
void begin();
void run(bool on);                                  // listen for the camera's stream
struct Stat { bool client; uint32_t kbps, dropKB, missed; };
Stat take();                                        // missed: packets of the picture that never arrived here; since the last call
uint32_t heard();                                   // millis() of the last packet from the camera
}
