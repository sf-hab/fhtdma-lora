#pragma once
// Bridge frames on the USB serial line (set bridge on), shared by the node
// firmware and the host test. One frame per line:
//
//   $FHB,<TYPE>[,<field>...]*HH
//
// HH = XOR of every character between '$' and '*', two upper-case hex digits
// (as in NMEA). Fields are separated by commas; the last field of TXT and SEND
// is the text and may itself contain commas. No other escaping: texts are
// printable ASCII only (the radio side already replaces anything else by '?').
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>

namespace bridgeframe {

static const size_t MAX_LINE = 300;

inline uint8_t checksum(const char* body, size_t n) {
  uint8_t c = 0;
  for (size_t i = 0; i < n; i++) c ^= (uint8_t)body[i];
  return c;
}

// body = "FHB,TXT,..." (without '$' and '*'). Writes "$body*HH" to out.
// Returns the length, or 0 if it doesn't fit.
inline size_t build(const char* body, char* out, size_t outMax) {
  size_t n = strlen(body);
  if (n + 5 > outMax) return 0;
  out[0] = '$';
  memcpy(out + 1, body, n);
  snprintf(out + 1 + n, outMax - 1 - n, "*%02X", checksum(body, n));
  return n + 4;
}

// Checks a received line (trailing CR/LF allowed, text before the '$' ignored).
// On success, copies the body (between '$' and '*') to body and returns true.
inline bool parse(const char* line, char* body, size_t bodyMax) {
  const char* d = strstr(line, "$FHB,");
  if (!d) return false;
  const char* star = strrchr(d, '*');
  if (!star || star < d + 5) return false;
  size_t n = (size_t)(star - d - 1);
  if (n + 1 > bodyMax) return false;
  auto hex = [](char ch) -> int {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    return -1;
  };
  int h1 = hex(star[1]), h2 = star[1] ? hex(star[2]) : -1;
  if (h1 < 0 || h2 < 0) return false;
  if (checksum(d + 1, n) != (uint8_t)(h1 * 16 + h2)) return false;
  memcpy(body, d + 1, n);
  body[n] = 0;
  return true;
}

// Splits body in place at the first maxFields-1 commas; the last field keeps
// the rest (texts with commas). Returns the number of fields.
inline int split(char* body, char** f, int maxFields) {
  int n = 0;
  char* p = body;
  while (n < maxFields) {
    f[n++] = p;
    if (n == maxFields) break;
    char* c = strchr(p, ',');
    if (!c) break;
    *c = 0;
    p = c + 1;
  }
  return n;
}

}  // namespace bridgeframe
