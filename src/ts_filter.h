// ts_filter.h - keeps the picture of an MPEG transport stream and drops the rest (sound, filler), to spare the radio.
#pragma once
#include <stddef.h>
#include <stdint.h>
struct TsFilter {
  int pmt = -1, video = -1;
  void reset() { pmt = video = -1; }
  bool keep(const uint8_t* p) {                  // one packet of 188 bytes
    if (p[0] != 0x47) return false;
    const int pid = ((p[1] & 31) << 8) | p[2];
    if (pid == 0) { const uint8_t* s = table(p); if (s && s[0] == 0) for (int i = 8, e = end(p, s); i + 4 <= e; i += 4) if (s[i] | s[i + 1]) { pmt = ((s[i + 2] & 31) << 8) | s[i + 3]; break; } return true; }
    if (pid == pmt) {
      const uint8_t* s = table(p);
      if (s && s[0] == 2) for (int i = 12 + (((s[10] & 15) << 8) | s[11]), e = end(p, s); i + 5 <= e; i += 5 + (((s[i + 3] & 15) << 8) | s[i + 4])) if (s[i] == 0x1B) { video = ((s[i + 1] & 31) << 8) | s[i + 2]; break; }
      return true;
    }
    return pid == video;
  }
 private:
  static const uint8_t* table(const uint8_t* p) {
    if (!(p[1] & 0x40) || !(p[3] & 0x10)) return nullptr;
    int at = 4; if (p[3] & 0x20) at += 1 + p[4];
    if (at > 180) return nullptr;
    at += 1 + p[at];
    return at > 175 ? nullptr : p + at;
  }
  static int end(const uint8_t* p, const uint8_t* s) { const int e = 3 + (((s[1] & 15) << 8) | s[2]) - 4, room = 188 - (int)(s - p); return e < room ? e : room; }
};
