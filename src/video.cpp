#include "video.h"
#include <errno.h>
#include <fcntl.h>
#include <lwip/sockets.h>
#include <lwip/tcpip.h>
#include <lwip/udp.h>
#include <mbedtls/base64.h>
#include <mbedtls/sha1.h>
#include <unistd.h>
#include "config.h"
#include "ts_filter.h"

namespace Video {
static const size_t CHUNK = 188 * 21, RING = 22;       // about 87 kB: a quarter of a second at 2.5 Mbit/s
static const size_t HDR = 4;
static uint8_t ring[RING * (HDR + CHUNK)];                                 // chunks, each with room for the frame header in front
static volatile size_t fill[RING], head = 0, tail = 0; static size_t sent = 0;          // head: being filled, tail: being sent
static int listenFd = -1, fd = -1;
static udp_pcb* pcb = nullptr;
static SemaphoreHandle_t lock;                        // the ring is filled by the network task and emptied by ours
static int cc = -1;
static volatile bool open_ = false;
static volatile bool on_ = false;
static char req[1024]; static size_t reqN = 0; static uint32_t accMs = 0;
static volatile uint32_t bytes = 0, dropped = 0, missed = 0, lastMs = 0;
static TsFilter ts;

static uint8_t* at(size_t i) { return ring + i * (HDR + CHUNK); }
static void clear() { xSemaphoreTake(lock, portMAX_DELAY); head = 0; tail = 0; sent = 0; fill[0] = 0; xSemaphoreGive(lock); }
static bool next() { const size_t n = (head + 1) % RING; if (n == tail) return false; fill[n] = 0; head = n; return true; }          // false: full
static void closeClient() { if (fd >= 0) close(fd); fd = -1; open_ = false; reqN = 0; clear(); }
static void nonblock(int f) { fcntl(f, F_SETFL, fcntl(f, F_GETFL, 0) | O_NONBLOCK); }

static void hello() {
  char* key = strcasestr(req, "sec-websocket-key:");
  if (!key) { closeClient(); return; }
  key += 18; while (*key == ' ') key++;
  char cat[128]; const int n = snprintf(cat, sizeof(cat), "%.*s258EAFA5-E914-47DA-95CA-C5AB0DC85B11", (int)strcspn(key, "\r\n "), key);
  unsigned char sha[20], acc[32]; size_t al = 0;
  mbedtls_sha1((const unsigned char*)cat, n, sha); mbedtls_base64_encode(acc, sizeof(acc), &al, sha, 20);
  char out[180]; const int k = snprintf(out, sizeof(out), "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: %.*s\r\n\r\n", (int)al, acc);
  if (::send(fd, out, k, MSG_DONTWAIT) != k) { closeClient(); return; }
  open_ = true; clear();
}
static void serve() {
  const int c = accept(listenFd, nullptr, nullptr);
  if (c >= 0) { closeClient(); fd = c; nonblock(fd); int one = 1; setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one)); accMs = millis(); }
  if (fd < 0) return;
  char junk[64];
  const int n = open_ ? recv(fd, junk, sizeof(junk), MSG_DONTWAIT) : recv(fd, req + reqN, sizeof(req) - 1 - reqN, MSG_DONTWAIT);
  if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) { closeClient(); return; }
  if (open_) { if (n > 0 && (junk[0] & 15) == 8) closeClient(); return; }
  if (n > 0) { reqN += n; req[reqN] = 0; if (strstr(req, "\r\n\r\n")) { hello(); return; } }
  if (millis() - accMs > 3000 || reqN >= sizeof(req) - 1) closeClient();
}
static bool push() {                                  // true: something went out
  bool any = false;
  while (open_ && tail != head) {
    uint8_t* b = at(tail); const size_t n = fill[tail], total = n + HDR;
    if (!sent) { b[0] = 0x82; b[1] = 126; b[2] = n >> 8; b[3] = n; }
    const int k = ::send(fd, b + sent, total - sent, MSG_DONTWAIT);
    if (k < 0) { if (errno != EAGAIN && errno != EWOULDBLOCK) closeClient(); return any; }
    any = true; bytes += k; sent += k;
    if (sent < total) return any;
    sent = 0; tail = (tail + 1) % RING;
  }
  return any;
}
// Packets are taken straight from the network code, not from a socket: a socket here holds only 6 of them, and a
// camera sends every full picture as one burst of 50 or more.
static void onPacket(void*, udp_pcb*, pbuf* p, const ip_addr_t*, u16_t) {
  static uint8_t in[1500];
  const size_t n = pbuf_copy_partial(p, in, sizeof(in), 0);
  pbuf_free(p);
  lastMs = millis();
  xSemaphoreTake(lock, portMAX_DELAY);
  for (const uint8_t* q = in; q + 188 <= in + n; q += 188) {
    if (!ts.keep(q)) continue;
    if ((((q[1] & 31) << 8) | q[2]) == ts.video && (q[3] & 0x10)) { const int c = q[3] & 15; if (cc >= 0 && c != ((cc + 1) & 15)) missed += (c - cc - 1) & 15; cc = c; }
    if (!open_) continue;
    if (fill[head] + 188 > CHUNK && !next()) { dropped += 188; continue; }
    memcpy(at(head) + HDR + fill[head], q, 188);
    fill[head] += 188;
  }
  xSemaphoreGive(lock);
}
static void listenUdp(bool on) {
  LOCK_TCPIP_CORE();
  if (on) { ts.reset(); cc = -1; pcb = udp_new(); if (pcb) { if (udp_bind(pcb, IP_ADDR_ANY, GOPRO_UDP) == ERR_OK) udp_recv(pcb, onPacket, nullptr); else { udp_remove(pcb); pcb = nullptr; } } }
  else if (pcb) { udp_remove(pcb); pcb = nullptr; }
  UNLOCK_TCPIP_CORE();
}
static void task(void*) {
  uint32_t flushMs = 0;
  for (;;) {
    serve();
    if (on_ != (pcb != nullptr)) listenUdp(on_);
    // a part-filled chunk doesn't wait longer than 15 ms
    if (open_ && fill[head] && millis() - flushMs > 15) { flushMs = millis(); xSemaphoreTake(lock, portMAX_DELAY); next(); xSemaphoreGive(lock); }
    if (!push()) vTaskDelay(pdMS_TO_TICKS(on_ ? 2 : 30)); else vTaskDelay(1);
  }
}
void begin() {
  lock = xSemaphoreCreateMutex();
  listenFd = socket(AF_INET, SOCK_STREAM, 0);
  int one = 1; setsockopt(listenFd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
  sockaddr_in a = {}; a.sin_family = AF_INET; a.sin_port = htons(VIDEO_WS_PORT); a.sin_addr.s_addr = htonl(INADDR_ANY);
  if (bind(listenFd, (sockaddr*)&a, sizeof(a)) < 0 || listen(listenFd, 1) < 0) return;
  nonblock(listenFd);
  xTaskCreate(task, "video", 5000, nullptr, 3, nullptr);
}
uint32_t heard() { return lastMs; }
void run(bool on) { if (on && !on_) lastMs = millis(); on_ = on; }
Stat take() { Stat s = {open_, bytes * 8 / 1000, dropped / 1024, missed}; bytes = 0; dropped = 0; missed = 0; return s; }
}  // namespace Video
