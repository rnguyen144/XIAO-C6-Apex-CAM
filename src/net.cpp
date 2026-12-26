#include "net.h"
#include <Preferences.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include <esp_wifi.h>
#include "config.h"

namespace Net {
static Preferences prefs;
static WiFiUDP udp;
static bool host_ = false, hosting = false, joined = false, camOn = false;
static uint32_t tryMs = 0, heardMs = 0, askMs = 0, scanMs = 0, asks = 0;
static uint8_t tries = 0;
static char buf[600], ser[200]; static size_t nSer = 0;
static const IPAddress GPS(APEX_IP), ME(CAM_IP), MASK(255, 255, 255, 0);

static void join() { tryMs = millis(); WiFi.disconnect(); if (++tries % 3) WiFi.begin(APEX_SSID, APEX_PASS, APEX_CHANNEL); else WiFi.begin(APEX_SSID, APEX_PASS); }
static void beGuest() {
  hosting = false; camOn = false; asks = 0;
  WiFi.softAPdisconnect(true); WiFi.mode(WIFI_STA); WiFi.setSleep(false);
  WiFi.config(ME, GPS, MASK);
  tries = 0; join();
}
static void beHost() {
  WiFi.disconnect(); joined = false; hosting = true; asks = 0;
  WiFi.mode(WIFI_AP_STA);
  WiFi.config(IPAddress((uint32_t)0), IPAddress((uint32_t)0), IPAddress((uint32_t)0));          // the camera gives an address
  WiFi.softAPConfig(ME, ME, MASK, IPAddress(192, 168, 77, 10));
  WiFi.softAP(APEX_SSID, APEX_PASS, APEX_CHANNEL, 0, 5);
  WiFi.setSleep(false);
  heardMs = scanMs = millis();
}
void begin() {
  prefs.begin("apexcam", false);
  host_ = prefs.getBool("host", false);
  WiFi.persistent(false);
  WiFi.setAutoReconnect(false);
  beGuest();                                         // also as a host: see first whether the GPS board has a network open
  udp.begin(CAM_PORT);
}
bool host() { return host_; }
bool linked() { return heardMs && millis() - heardMs < 4000; }
void setHost(bool on) { if (on == host_) return; host_ = on; prefs.putBool("host", on); if (!on && hosting) beGuest(); }

void poll(void (*onLine)(char*)) {
  const uint32_t now = millis();
  if (!hosting) {
    joined = WiFi.status() == WL_CONNECTED;
    if (host_) {
      // On the GPS board's network: ask it to come over to ours. It answers "yield", closes its network and joins this one.
      if (joined && now - askMs > 400) { askMs = now; if (++asks > 8) beHost(); else send("# cam yield\n", 12); }
      else if (!joined && now - tryMs > 5000) beHost();               // nobody has it open
    } else if (!joined && now - tryMs > 7000) join();
  } else if (!camOn && !linked() && now - heardMs > 9000 && now - scanMs > 20000) {
    // It may have started a network of its own meanwhile: two of the same name. Look.
    scanMs = now;
    if (WiFi.scanComplete() != WIFI_SCAN_RUNNING) WiFi.scanNetworks(true, false, false, 120, 0, APEX_SSID);
  }
  if (hosting) { const int n = WiFi.scanComplete(); if (n >= 0) { WiFi.scanDelete(); if (n > 0 && !linked() && !camOn) beGuest(); } }
  while (udp.parsePacket() > 0) {
    const int n = udp.read(buf, sizeof(buf) - 1);
    if (n <= 0 || udp.remoteIP() != GPS) continue;
    buf[n] = 0; heardMs = now;
    if (!strncmp(buf, "yield", 5)) { if (host_ && !hosting) { delay(150); beHost(); } continue; }
    if (buf[0] != 'p') onLine(buf);
  }
  while (Serial.available()) { const char c = Serial.read(); if (c == '\n' || c == '\r') { if (nSer) { ser[nSer] = 0; nSer = 0; onLine(ser); } } else if (nSer < sizeof(ser) - 1) ser[nSer++] = c; }
}
void send(const char* s, size_t n) {
  if (Serial && (size_t)Serial.availableForWrite() >= n) Serial.write((const uint8_t*)s, n);
  if (hosting ? !linked() : !joined) return;
  if (udp.beginPacket(GPS, CAM_PORT)) { udp.write((const uint8_t*)s, n); udp.endPacket(); }
}
void camera(const char* ssid, const char* pass) {
  if (!hosting) return;
  if (!ssid) { if (camOn) { WiFi.disconnect(); camOn = false; } return; }
  camOn = true; WiFi.begin(ssid, pass);
}
bool cameraUp() { return hosting && camOn && WiFi.status() == WL_CONNECTED; }
}  // namespace Net
