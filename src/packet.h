#pragma once
#include <Arduino.h>
#include "config.h"

// 6-byte header, then up to 42 bytes of text or 51 bytes of voice or beacon (57 bytes on air max).
//   [0] version (2 bits) | type (6 bits)
//   [1] net tag (first byte of SHA-256 of the net call sign)
//   [2] source node id
//   [3] flags (voice: Codec2 mode << 4 | frame count; otherwise 0)
//   [4..5] sequence number, little endian

#define PKT_VERSION 1

enum PktType : uint8_t {
  PKT_TEXT = 1,    // text message ("@CALL ..." = directed), acknowledged with PKT_ACK
  PKT_TEST = 2,    // test-mode ping: int64 time stamp + filler to 48 bytes
  PKT_BEACON = 3,  // time beacon (time mode auto): stamp, source kind and ID (timesrc.h)
  PKT_NET = 4,     // net manager beacon in slot 0: N, S0, slot map chunk, deputies, join ack
  PKT_JOIN = 5,    // join request in a free slot: permanent ID, name (src = 0xFF)
  PKT_DIR = 6,     // directory: up to 3 x (permanent ID, short address, name)
  PKT_ALIVE = 7,   // keepalive / station ID: payload = 8-byte call sign
  PKT_VOICE = 8,   // Codec2 voice: header flags = mode<<4 | frames, payload = frames (floor mode)
  PKT_POS = 9,     // position report: 29 bytes of position + 8-byte call sign (pos.h)
  PKT_ACK = 10,    // text acknowledgements: 1-13 x (source, seq LE) (msg.h)
  PKT_CHRPT = 11,  // fixed frequency: channel report, up to 32 x (channel, busy %) (net.cpp)
};
#define PKT_TYPE_COUNT 16  // counters are kept for types 0..15
inline uint8_t pktTypeIndex(uint8_t t) { return t < PKT_TYPE_COUNT ? t : 0; }

#define ADDR_NONE 0xFF

struct PktHeader {
  uint8_t type;
  uint8_t net;
  uint8_t src;
  uint8_t flags;
  uint16_t seq;
};

size_t pktEncode(const PktHeader& h, const uint8_t* payload, size_t plen, uint8_t* out, size_t outMax);
bool pktDecode(const uint8_t* in, size_t len, PktHeader& h, const uint8_t*& payload, size_t& plen);

void putI64(uint8_t* p, int64_t v);
int64_t getI64(const uint8_t* p);
