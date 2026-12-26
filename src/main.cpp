// =============================================================================
// Apex camera board: lets the Apex timer start and stop a GoPro, and see its picture.
//
// Bluetooth to the camera (gopro.cpp), text lines to the app through the GPS board (net.cpp), and the picture
// straight to the app over a WebSocket (video.cpp). Lines in, as the app writes them ("V" is taken off by the GPS board):
//   <n>,on | off | rec1 | rec0 | sleep | pair | host1 | host0 | view1 | view0 | time,yyyy,mo,d,h,mi,s,offset_min,dst
// n counts up; every status line repeats the last n that was taken, so the app can send again what got lost:
//   # cam fw= ack= state= rec= busy= batt= left= dur= sd= hot= band= host= view= kbps= drop= miss= name="" err=""
// =============================================================================
#include "config.h"
#include "gopro.h"
#include "net.h"
#include "video.h"
#include "gp_proto.h"
#include "ts_filter.h"
#include <WiFi.h>

static uint32_t ack = 0, statMs = 0, onMs = 0;
static bool want = false, viewWant = false;
enum View { OFF, AP, JOIN, START, PLAY, PAUSE };
static View view = OFF;
static const char* VIEW[] = {"off", "wifi", "join", "start", "play", "pause"};
static uint32_t viewMs = 0;
static int viewFails = 0;
static bool again = false;

static void statusLine() {
  static char l[420];
  const GoPro::Status s = GoPro::status();
  const Video::Stat v = Video::take();
  static uint32_t last = 0; const uint32_t now = millis(), dt = max(1UL, (unsigned long)(now - last)); last = now;
  const int n = snprintf(l, sizeof(l), "# cam fw=" CAM_FW " ack=%lu state=%s rec=%d busy=%d batt=%d left=%lu dur=%lu sd=%d hot=%d band=%d host=%d view=%s kbps=%lu drop=%lu miss=%lu name=\"%s\" err=\"%s\"\n", (unsigned long)ack, s.state, s.rec, s.busy, s.battery,
                         (unsigned long)s.leftS, (unsigned long)s.recS, s.sd, s.hot, s.band, Net::host(), VIEW[view], (unsigned long)((uint64_t)v.kbps * 1000 / dt), (unsigned long)v.dropKB, (unsigned long)v.missed, s.name, s.err);
  Net::send(l, min(n, (int)sizeof(l) - 1));
  statMs = now;
}

static void onLine(char* s) {
  if (*s == 'V') s++;
  s[strcspn(s, "\r\n")] = 0;
  char* c; const uint32_t n = strtoul(s, &c, 10);
  if (*c++ != ',') return;
  if (n == ack && n) { statusLine(); return; }                 // heard before: only the answer got lost
  ack = n;
  if (!strcmp(c, "on")) { want = true; onMs = millis(); GoPro::want(true); }
  else if (!strcmp(c, "off")) { want = viewWant = false; GoPro::want(false); }
  else if (!strcmp(c, "rec1")) { want = true; onMs = millis(); GoPro::record(true); }
  else if (!strcmp(c, "rec0")) GoPro::record(false);
  else if (!strcmp(c, "sleep")) { want = viewWant = false; GoPro::sleep(); }
  else if (!strcmp(c, "pair")) { want = true; onMs = millis(); GoPro::pair(); }
  else if (!strncmp(c, "host", 4)) { statusLine(); if (c[4] != '1') viewWant = false; Net::setHost(c[4] == '1'); }
  else if (!strncmp(c, "view", 4)) { viewWant = c[4] == '1'; viewFails = 0; if (viewWant) { want = true; onMs = millis(); GoPro::want(true); } }
  else if (!strncmp(c, "time,", 5)) {
    int y, mo, d, h, mi, se, off, dst;
    if (sscanf(c + 5, "%d,%d,%d,%d,%d,%d,%d,%d", &y, &mo, &d, &h, &mi, &se, &off, &dst) == 8 && y > 2020 && y < 2100 && mo > 0 && mo < 13 && d > 0 && d < 32) {
      const uint8_t t[10] = {(uint8_t)(y >> 8), (uint8_t)y, (uint8_t)mo, (uint8_t)d, (uint8_t)h, (uint8_t)mi, (uint8_t)se, (uint8_t)(off >> 8), (uint8_t)off, (uint8_t)dst};
      GoPro::setTime(t);
    }
  }
  statusLine();
}

// ---------------------------------------------------------------- the live picture
static bool http(const char* path) {                           // true: the camera said 200
  WiFiClient c;
  c.setTimeout(3000);
  if (!c.connect(IPAddress(GOPRO_IP), GOPRO_HTTP, 2500)) return false;
  c.printf("GET %s HTTP/1.1\r\nHost: 10.5.5.9:8080\r\nConnection: close\r\n\r\n", path);
  const String l = c.readStringUntil('\n');
  c.stop();
  return l.indexOf(" 200") > 0;
}
static void go(View v) { view = v; viewMs = millis(); }
static void runView() {
#ifdef APEX_LAB
  Video::run(viewWant); view = viewWant ? PLAY : OFF; return;
#endif
  const GoPro::Status s = GoPro::status();
  const bool ready = !strcmp(s.state, "ready"), may = viewWant && ready && Net::host();
  const uint32_t in = millis() - viewMs;
  static char ssid[33], pass[64];
  if (view != OFF && !may) {
    if (Net::cameraUp()) http("/gopro/camera/stream/stop");
    Video::run(false); Net::camera(nullptr, nullptr); GoPro::needAp(false); go(OFF); return;
  }
  // a HERO11 or older can't send a picture while it records; tried again when it stops
  if (view == PLAY && s.rec) { go(PAUSE); return; }
  switch (view) {
    case OFF: if (may && !s.rec && viewFails < 5) { GoPro::needAp(true); go(AP); } break;
    case AP:
      if (GoPro::apReady(ssid, pass)) {
        if (s.band == 1) { if (!again) { again = true; GoPro::band24(); } else if (in > 12000) { viewFails = 9; again = false; GoPro::needAp(false); go(OFF); } break; }
        again = false; Net::camera(ssid, pass); go(JOIN);
      } else if (in > 25000) { viewFails++; GoPro::needAp(false); go(OFF); }
      break;
    case JOIN: if (Net::cameraUp()) go(START); else if (in > 9000) { if (++viewFails % 3) Net::camera(ssid, pass); else { Net::camera(nullptr, nullptr); GoPro::needAp(false); go(OFF); break; } go(JOIN); } break;
    case START:
      if (s.rec) { go(PAUSE); break; }
      if (s.busy) break;
      Video::run(true); http("/gopro/camera/stream/stop");
      if (http("/gopro/camera/stream/start")) go(PLAY); else if (in > 15000) { viewFails++; Net::camera(nullptr, nullptr); go(AP); } else delay(300);
      break;
    case PLAY: if (!Net::cameraUp()) { Net::camera(ssid, pass); go(JOIN); } else if (in > 5000 && millis() - Video::heard() > 4000) go(START); break;          // gone quiet: ask again
    case PAUSE: if (!s.rec && !s.busy) go(START); break;
  }
}

#ifdef APEX_LAB
static void selfTest() {
  int bad = 0;
  auto check = [&](bool ok, const char* what) { if (!ok) { bad++; Serial.printf("# lab FAIL %s\n", what); } };
  for (size_t n : {1, 3, 19, 20, 38, 100, 400}) {
    uint8_t m[400]; for (size_t i = 0; i < n; i++) m[i] = i * 7 + n;
    static Gp::Rx r; r = Gp::Rx(); bool done = false; size_t packets = 0, over = 0;
    Gp::pack(m, n, [&](const uint8_t* p, size_t k) { packets++; if (k > 20) over++; done = r.feed(p, k); });
    check(done && r.n == n && !memcmp(r.b, m, n) && !over, "pack and unpack");
  }
  { uint8_t p[20]; size_t k = 0; const uint8_t m[] = {1, 1, 1}; Gp::pack(m, 3, [&](const uint8_t* q, size_t j) { memcpy(p, q, j); k = j; }); const uint8_t want[] = {3, 1, 1, 1}; check(k == 4 && !memcmp(p, want, 4), "shutter bytes"); }
  { const uint8_t a[] = {0x53, 0, 10, 1, 1, 70, 1, 87, 35, 4, 0, 0, 0x1C, 0x20, 30, 0}; int rec = -1, batt = -1, left = -1, seen = 0; check(Gp::values(a, sizeof(a), [&](uint8_t id, uint32_t v) { seen++; if (id == 10) rec = v; if (id == 70) batt = v; if (id == 35) left = v; }) && rec == 1 && batt == 87 && left == 7200 && seen == 3, "status values"); check(!Gp::values(a, sizeof(a) - 5, [](uint8_t, uint32_t) {}), "cut-off answer"); }
  { static Gp::Rx r; const uint8_t lost[] = {0x81, 1, 2}; check(!r.feed(lost, 3), "stray continuation"); }
  Serial.printf("# lab self test: %s\n", bad ? "FAILED" : "all good");
}
#endif

void setup() {
  Serial.setTxBufferSize(2048);
  Serial.begin(115200);
  Serial.setTxTimeoutMs(1);
  pinMode(PIN_LED, OUTPUT);
  digitalWrite(PIN_LED, HIGH);
  Net::begin();                                                // first: the others need the network code running
  Video::begin();
  GoPro::begin();
#ifdef APEX_LAB
  delay(1500);
  selfTest();
#endif
}
void loop() {
  const uint32_t now = millis();
  Net::poll(onLine);
  runView();
  const GoPro::Status s = GoPro::status();
  // the app says "on" again every few seconds; when it is gone for two minutes the camera may go to sleep, but never in mid recording
  if (want && now - onMs > 120000 && !s.rec) { want = viewWant = false; GoPro::want(false); }
  static bool rec = false; static const char* state = "";
  if (s.rec != rec || s.state != state || now - statMs >= 1000) { rec = s.rec; state = s.state; statusLine(); }
  // Lit: recording. Fast: looking for the camera. Slow: connected. A blip: nothing to do.
  const bool ready = !strcmp(s.state, "ready");
  digitalWrite(PIN_LED, (s.rec ? true : ready ? (now / 700) % 2 : want ? (now / 120) % 2 : now % 2500 < 40) ? LOW : HIGH);
#ifdef APEX_LAB
  static uint32_t m = 0; if (now - m > 3000) { m = now; char l[90]; Net::send(l, snprintf(l, sizeof(l), "# lab heap=%lu low=%lu\n", (unsigned long)ESP.getFreeHeap(), (unsigned long)ESP.getMinFreeHeap())); }
#endif
  delay(2);
}
