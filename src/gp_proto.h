// gp_proto.h - GoPro's Bluetooth messages, without any Bluetooth in it: cutting into packets, putting together, reading values.
// From gopro.github.io/OpenGoPro/docs/ble/protocol/data_protocol
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace Gp {
// Calls out(packet, length) for each packet of at most 20 bytes.
template <class F> void pack(const uint8_t* m, size_t n, F out) {
  uint8_t p[20];
  size_t at = 0, h, k;
  if (n < 20) { p[0] = n; h = 1; } else { p[0] = 0x20 | (n >> 8); p[1] = n; h = 2; }
  k = n < 20 - h ? n : 20 - h;
  memcpy(p + h, m, k); out(p, h + k); at = k;
  for (uint8_t c = 0; at < n; c = (c + 1) & 15) { k = n - at < 19 ? n - at : 19; p[0] = 0x80 | c; memcpy(p + 1, m + at, k); out(p, k + 1); at += k; }
}
// Puts the packets of one characteristic together.
struct Rx {
  uint8_t b[600];
  size_t n = 0, want = 0;
  bool feed(const uint8_t* p, size_t k) {        // true: b[0..n) is a whole message
    if (!k) return false;
    if (p[0] & 0x80) { if (!want) return false; p++; k--; }
    else {
      n = 0;
      const uint8_t t = p[0] & 0x60;
      if (t == 0) { want = p[0] & 31; p++; k--; }
      else if (t == 0x20 && k >= 2) { want = ((p[0] & 31) << 8) | p[1]; p += 2; k -= 2; }
      else if (t == 0x40 && k >= 3) { want = (p[1] << 8) | p[2]; p += 3; k -= 3; }
      else { want = 0; return false; }
    }
    if (want > sizeof(b) || n + k > want) { want = 0; return false; }
    memcpy(b + n, p, k); n += k;
    if (n < want) return false;
    want = 0;
    return n > 0;
  }
};
// Values of a query answer: id, status, then (id, length, value)... Numbers are big-endian.
template <class F> bool values(const uint8_t* b, size_t n, F each) {
  if (n < 2 || b[1]) return false;
  for (size_t i = 2; i + 2 <= n;) {
    const uint8_t id = b[i], len = b[i + 1];
    if (i + 2 + len > n) return false;
    uint32_t v = 0; for (uint8_t k = 0; k < len && k < 4; k++) v = (v << 8) | b[i + 2 + k];
    if (len) each(id, v);
    i += 2 + len;
  }
  return true;
}
}  // namespace Gp
