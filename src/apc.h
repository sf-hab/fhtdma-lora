#pragma once
#include <Arduino.h>

// Adaptive TX power ("ADR" within the fixed SF7 / 120 ms slot plan: a slower
// spreading factor would not fit a 48-byte packet in a slot, so only power
// adapts). Nodes tell the power they send with in ALIVE, POS, TEST, ACK and
// manager beacons. From that and the received signal each node estimates the
// path loss to every node of its net, and sends with just enough power for
// the farthest one to receive it at sensitivity + `set apcmargin` dB, never
// more than `set power`. Up at once, down slowly (2 dB per 30 s). With no
// recent reports it uses `set power`.
namespace apc {

// Encoded power byte in packets: dBm + 64, 0 = unknown (older nodes).
inline uint8_t enc(int8_t dbm) { return (uint8_t)(dbm + 64); }
inline bool dec(uint8_t v, int8_t& dbm) {
  if (!v) return false;
  dbm = (int8_t)(v - 64);
  return dbm >= -20 && dbm <= 30;
}

// A packet from src that carried its TX power (encoded byte).
void onHeard(uint8_t src, uint8_t powerByte, float rssi, float snr);
void loop();          // main loop, about once a second
int8_t nowDbm();      // power in use (what we advertise)
void printStatus(Print& out);

}  // namespace apc
