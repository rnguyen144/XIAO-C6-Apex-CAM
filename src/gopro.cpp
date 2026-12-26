#include "gopro.h"
#include <NimBLEDevice.h>
#include <Preferences.h>
#include "gp_proto.h"

namespace GoPro {
static const char* U(int n) { static char s[4][40]; static int k = 0; k = (k + 1) & 3; snprintf(s[k], 40, "b5f9%04x-aa8d-11e3-9046-0002a5d5c51b", n); return s[k]; }
static const uint16_t FEA6 = 0xFEA6;
enum { CMD = 0, SET = 1, QRY = 2, NET = 3, CHANS = 4 };
static const int WR[CHANS] = {0x72, 0x74, 0x76, 0x91}, RD[CHANS] = {0x73, 0x75, 0x77, 0x92};

static SemaphoreHandle_t lock, answered;
struct Hold { Hold() { xSemaphoreTake(lock, portMAX_DELAY); } ~Hold() { xSemaphoreGive(lock); } };
static Status st;
static Preferences prefs;
static NimBLEClient* cl = nullptr;
static NimBLERemoteCharacteristic* wr[CHANS];
static Gp::Rx rx[CHANS];
static volatile bool wanted = false, pairing = false, wantSleep = false, needAp_ = false, want24 = false, haveTime = false, sendTime = false;
static volatile int recWant = -1;                 // -1 nothing asked, 0 stop, 1 start
static uint8_t timeB[10];
static uint32_t timeAt = 0;                       // millis() when that time was right
static char ssid[33], pass[64];
static volatile int waitCh = -1, waitId = -1;
static uint8_t ans[200]; static size_t ansN = 0;
static uint32_t recMs = 0;
static bool ready_ = false;

static void setState(const char* s, const char* err = nullptr) { Hold h; st.state = s; if (err) strlcpy(st.err, err, sizeof(st.err)); }
static void value(uint8_t id, uint32_t v) {       // with the lock held
  switch (id) {
    case 6: st.hot = v; break;
    case 8: st.busy = v; break;
    case 10: if (v && !st.rec) recMs = millis(); st.rec = v; break;
    case 13: st.recS = v; break;
    case 33: st.sd = (int8_t)v; break;
    case 35: st.leftS = v; break;
    case 69: st.apOn = v; break;
    case 70: st.battery = v; break;
    case 76: st.band = v; break;
    case 82: ready_ = v; break;
    case 96: st.group = v; break;
  }
}
static void onNotify(NimBLERemoteCharacteristic* c, uint8_t* p, size_t n, bool) {
  int ch = -1; for (int i = 0; i < CHANS; i++) if (c->getUUID() == NimBLEUUID(U(RD[i]))) ch = i;
  if (ch < 0 || !rx[ch].feed(p, n)) return;
  Gp::Rx& r = rx[ch];
  if (ch == QRY && (r.b[0] == 0x53 || r.b[0] == 0x93 || r.b[0] == 0x13)) { Hold h; Gp::values(r.b, r.n, value); }
  if (ch == waitCh && r.b[0] == waitId) { ansN = min(r.n, sizeof(ans)); memcpy(ans, r.b, ansN); waitCh = -1; xSemaphoreGive(answered); }
}
static bool sendRaw(int ch, const uint8_t* m, size_t n) {
  if (!cl || !cl->isConnected() || !wr[ch]) return false;
  bool ok = true;
  Gp::pack(m, n, [&](const uint8_t* p, size_t k) { ok = ok && wr[ch]->writeValue(p, k, true); });
  return ok;
}
// Send and wait for the answer. Returns the camera's result (0 = done), or -1 when it doesn't answer.
static int ask(int ch, const uint8_t* m, size_t n, uint32_t ms = 2500) {
  xSemaphoreTake(answered, 0);
  waitId = m[0]; waitCh = ch;
  if (!sendRaw(ch, m, n) || xSemaphoreTake(answered, pdMS_TO_TICKS(ms)) != pdTRUE) { waitCh = -1; return -1; }
  return ansN > 1 ? ans[1] : 0;
}
template <size_t N> static int ask(int ch, const uint8_t (&m)[N], uint32_t ms = 2500) { return ask(ch, m, N, ms); }

// ---- finding and connecting
static NimBLEAddress found; static bool isFound = false; static int foundRssi = -999;
class Seen : public NimBLEScanCallbacks {
  void onResult(const NimBLEAdvertisedDevice* d) override {
    if (!d->isAdvertisingService(NimBLEUUID(FEA6))) return;
    if (!pairing) { if (NimBLEDevice::isBonded(d->getAddress())) { found = d->getAddress(); isFound = true; NimBLEDevice::getScan()->stop(); } return; }
    if (d->getRSSI() > foundRssi) { foundRssi = d->getRSSI(); found = d->getAddress(); isFound = true; }
  }
} seen;
static bool look() {
  isFound = false; foundRssi = -999;
  NimBLEScan* s = NimBLEDevice::getScan();
  s->setScanCallbacks(&seen, false); s->setActiveScan(true);
  s->setInterval(160); s->setWindow(48);          // 30 % of the time: Wi-Fi uses the same radio
  s->start(4000, false); 
  while (s->isScanning()) vTaskDelay(pdMS_TO_TICKS(50));
  s->clearResults();
  return isFound;
}
static void drop() { if (cl) { if (cl->isConnected()) cl->disconnect(); NimBLEDevice::deleteClient(cl); cl = nullptr; } for (auto& w : wr) w = nullptr; ready_ = false; Hold h; st.rec = st.busy = st.apOn = false; st.battery = -1; st.sd = -1; st.group = -1; }

static bool open(bool fresh) {
  setState("link", "");
  cl = NimBLEDevice::createClient(found);
  if (!cl) return false;
  cl->setConnectTimeout(10000);
  cl->setConnectionParams(24, 40, 0, 600);        // 30 to 50 ms apart: leaves the radio to Wi-Fi
  if (!cl->connect(found)) { setState("search", "camera didn't answer"); return false; }
  if (!cl->secureConnection()) { setState("search", fresh ? "pairing refused: is it in pairing mode?" : "pair the camera again"); return false; }
  NimBLERemoteService *cq = cl->getService(NimBLEUUID(FEA6)), *nm = cl->getService(U(0x90)), *ap = cl->getService(U(1));
  if (!cq) { setState("search", "not a GoPro we know"); return false; }
  for (int i = 0; i < CHANS; i++) {
    NimBLERemoteService* s = i == NET ? nm : cq;
    if (!s) continue;
    rx[i] = Gp::Rx();
    wr[i] = s->getCharacteristic(U(WR[i]));
    NimBLERemoteCharacteristic* r = s->getCharacteristic(U(RD[i]));
    if (r) r->subscribe(true, onNotify);
  }
  if (!wr[CMD] || !wr[SET] || !wr[QRY]) { setState("search", "not a GoPro we know"); return false; }
  if (fresh) { static const uint8_t done[] = {0x03, 0x01, 0x08, 0x00, 0x12, 0x04, 'A', 'p', 'e', 'x'}; sendRaw(NET, done, sizeof(done)); }
  // Just woken it needs some seconds before it answers properly.
  int ok = -1;
  for (int k = 0; k < 15 && ok != 0 && cl->isConnected(); k++) { ok = ask(CMD, {0x3C}); if (ok) vTaskDelay(pdMS_TO_TICKS(700)); }
  if (ok) { setState("search", "camera connected but isn't ready"); return false; }
  { // model number, model name, board type, firmware, ... each with its length in front
    size_t i = 2; char f[2][24] = {"", ""}; int k = 0;
    for (int part = 0; part < 4 && i < ansN; part++) { const size_t n = ans[i++]; if (i + n > ansN) break; if (part & 1) { strlcpy(f[k], "", 24); memcpy(f[k], ans + i, min(n, (size_t)23)); f[k][min(n, (size_t)23)] = 0; k++; } i += n; }
    Hold h; strlcpy(st.name, f[0], 24); strlcpy(st.fw, f[1], 24);
  }
  if (ap) {
    NimBLERemoteCharacteristic *a = ap->getCharacteristic(U(2)), *b = ap->getCharacteristic(U(3));
    const std::string sa = a ? std::string(a->readValue()) : "", sb = b ? std::string(b->readValue()) : "";
    Hold h; strlcpy(ssid, sa.c_str(), sizeof(ssid)); strlcpy(pass, sb.c_str(), sizeof(pass));
  }
  ask(QRY, {0x53, 6, 8, 10, 13, 33, 35, 69, 70, 76, 82, 96}, 4000);
  setState("ready", "");
  sendTime = haveTime;
  return true;
}

// ---- what is wanted of it
static bool idle(uint32_t ms) {
  const uint32_t t = millis();
  while (millis() - t < ms && cl->isConnected()) { { Hold h; if (!st.busy && !st.rec) return true; } vTaskDelay(pdMS_TO_TICKS(40)); }
  return false;
}
static void fail(const char* what, int r) { Hold h; if (r < 0) snprintf(st.err, sizeof(st.err), "%s: no answer", what); else snprintf(st.err, sizeof(st.err), "%s refused (%d)", what, r); }
static void doRecord(bool on) {
  { Hold h; st.err[0] = 0; if (st.rec == on) return; }
  if (on) {
    if (!idle(4000)) { fail("camera is busy, start", 1); return; }
    int g; { Hold h; g = st.group; }
    if (g != 1000 && g >= 0) { if (!ask(CMD, {0x3E, 2, 0x03, 0xE8})) { vTaskDelay(pdMS_TO_TICKS(250)); idle(3000); } }          // it stood in photo or time lapse mode
  }
  int r = ask(CMD, {0x01, 1, (uint8_t)on});
  if (r) { vTaskDelay(pdMS_TO_TICKS(300)); { Hold h; if (st.rec == on) return; } r = ask(CMD, {0x01, 1, (uint8_t)on}); }
  if (r) fail(on ? "start" : "stop", r);
}
static void doTime() {
  // the time it was when the app sent it, plus what passed since
  uint8_t m[12] = {0x0F, 10}; memcpy(m + 2, timeB, 10);
  struct tm t = {}; t.tm_year = ((m[2] << 8) | m[3]) - 1900; t.tm_mon = m[4] - 1; t.tm_mday = m[5]; t.tm_hour = m[6]; t.tm_min = m[7]; t.tm_sec = m[8];
  const time_t x = mktime(&t) + (millis() - timeAt + 500) / 1000; gmtime_r(&x, &t);          // the board's own zone is UTC: no shifting
  const int y = t.tm_year + 1900; m[2] = y >> 8; m[3] = y; m[4] = t.tm_mon + 1; m[5] = t.tm_mday; m[6] = t.tm_hour; m[7] = t.tm_min; m[8] = t.tm_sec;
  if (ask(CMD, m, 12)) { m[0] = 0x0D; m[1] = 7; ask(CMD, m, 9); }          // older firmware: without the zone
}
static void task(void*) {
  uint32_t aliveMs = 0, apMs = 0, pairMs = 0;
  bool apAsked = false;
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(20));
    if (pairing && !pairMs) { pairMs = millis(); drop(); }
    if (pairing && millis() - pairMs > 60000) { pairing = false; pairMs = 0; setState("off", "no camera in pairing mode found"); }
    if (!wanted && !pairing) { if (cl && !wantSleep) { drop(); setState("off"); } if (!cl) { wantSleep = false; recWant = -1; { Hold h; st.state = "off"; } vTaskDelay(pdMS_TO_TICKS(100)); continue; } }
    if (!cl || !cl->isConnected()) {
      if (cl) drop();
      apAsked = false;
      if (!pairing && !NimBLEDevice::getNumBonds()) { setState("unpaired"); vTaskDelay(pdMS_TO_TICKS(200)); continue; }
      { Hold h; st.state = pairing ? "pairing" : "search"; }
      if (!look()) { vTaskDelay(pdMS_TO_TICKS(500)); continue; }
      const bool fresh = pairing;
      if (!open(fresh)) { drop(); vTaskDelay(pdMS_TO_TICKS(1000)); continue; }
      if (fresh) { // from now on only this one
        for (int i = NimBLEDevice::getNumBonds() - 1; i >= 0; i--) if (!(NimBLEDevice::getBondedAddress(i) == cl->getConnInfo().getIdAddress())) NimBLEDevice::deleteBond(NimBLEDevice::getBondedAddress(i));
        pairing = false; pairMs = 0; wanted = true;
      }
      aliveMs = 0;
    }
    if (!aliveMs || millis() - aliveMs > 3000) { aliveMs = millis(); ask(SET, {0x5B, 1, 0x42}, 1000); }
    if (sendTime && idle(10)) { sendTime = false; doTime(); }
    if (recWant >= 0) { const int r = recWant; recWant = -1; doRecord(r); }
    if (want24) { want24 = false; const int r = ask(SET, {0xB2, 1, 0}); if (r) { Hold h; strlcpy(st.err, "set the camera's Wi-Fi band to 2.4 GHz", sizeof(st.err)); } else { ask(CMD, {0x17, 1, 0}); apAsked = false; vTaskDelay(pdMS_TO_TICKS(500)); } }
    if (needAp_ != apAsked || (needAp_ && !st.apOn && millis() - apMs > 8000)) { apAsked = needAp_; apMs = millis(); const int r = ask(CMD, {0x17, 1, (uint8_t)needAp_}); if (r) fail("camera Wi-Fi", r); }
    if (wantSleep) { wantSleep = false; if (recWant < 0) { doRecord(false); idle(4000); ask(CMD, {0x05}); } drop(); setState("off"); wanted = false; }
  }
}

void begin() {
  lock = xSemaphoreCreateMutex(); answered = xSemaphoreCreateBinary();
  setenv("TZ", "UTC0", 1); tzset();
  NimBLEDevice::init("Apex");
  NimBLEDevice::setSecurityAuth(true, false, true);          // remember each other, no code to type
  NimBLEDevice::setSecurityIOCap(BLE_HS_IO_NO_INPUT_OUTPUT);
  xTaskCreate(task, "gopro", 7000, nullptr, 2, nullptr);
}
Status status() { Hold h; Status s = st; if (s.rec && !s.recS) s.recS = (millis() - recMs) / 1000; return s; }
void want(bool on) { wanted = on; if (!on) needAp_ = false; }
void pair() { pairing = true; }
void record(bool on) { recWant = on; if (on) wanted = true; }
void sleep() { needAp_ = false; wantSleep = true; wanted = false; }
void setTime(const uint8_t t[10]) { memcpy(timeB, t, 10); timeAt = millis(); haveTime = true; sendTime = true; }
void needAp(bool on) { needAp_ = on; }
bool apReady(char s[33], char p[64]) { Hold h; if (!st.apOn || !ssid[0]) return false; memcpy(s, ssid, 33); memcpy(p, pass, 64); return true; }
void band24() { want24 = true; }
bool known() { return NimBLEDevice::getNumBonds() > 0; }
}  // namespace GoPro
