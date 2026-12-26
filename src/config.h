#pragma once
#include <Arduino.h>
#ifdef APEX_LAB
#define CAM_FW "cam-1.0.0-lab"
#else
#define CAM_FW "cam-1.0.0"
#endif
// the Apex network (XIAO-C6-Apex, src/config.h)
#define APEX_SSID     "Apex"
#define APEX_PASS     "apextimer1"
#define APEX_CHANNEL  11
#define APEX_IP       192, 168, 77, 1     // the GPS board, whoever hosts the network
#define CAM_IP        192, 168, 77, 2     // this board
#define CAM_PORT      4211                // UDP to and from the GPS board
#define VIDEO_WS_PORT 82                  // the live picture: ws://192.168.77.2:82/

#define GOPRO_IP      10, 5, 5, 9
#define GOPRO_HTTP    8080
#define GOPRO_UDP     8554

#define PIN_LED       LED_BUILTIN         // active low
