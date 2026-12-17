#pragma once
#include <Arduino.h>

// Network time in microseconds: UTC (Unix epoch) when it comes from GPS, else the
// clock of the free-running node that is the net's time source (time mode auto,
// timesrc.h). Hopping and slot timing are computed from nowUs().
namespace timebase {

void begin();

int64_t localUs();                 // raw ESP32 clock
int64_t nowUs();                   // network time
int64_t toNetwork(int64_t local);  // convert a local timestamp

bool synced();
uint32_t syncAgeMs();
int64_t lastCorrectionUs();        // last sync error against the predicted time
int32_t ratePpb();                 // learned crystal rate error (ppb), used between syncs

// Where this node's time comes from (time mode auto; set by timesrc).
enum class Src : uint8_t { None, Pps, Beacon, Self };
void setSource(Src s);
Src source();

// Called by the time beacon receiver: remoteUs is the source's time at the
// moment the packet finished, localUs is our RX-done timestamp. Used when the
// source is Beacon.
void syncFromBeacon(int64_t remoteUs, int64_t localUs);

// Called by the GPS code: utcUs is the UTC time of the PPS edge that was
// captured at localUs. Used in time mode gps, and in auto when the source is Pps;
// always remembered for ppsFresh / ppsUtcAt.
void syncFromPps(int64_t utcUs, int64_t localUs);
bool ppsFresh();                   // 3+ PPS edges whole seconds apart, the last one under 3.5 s ago
int64_t ppsUtcAt(int64_t local);   // UTC at a local time, from the last PPS edge
// Whole seconds taken off the GPS's UTC: a u-blox that hasn't yet received the
// leap-second count from the satellites (up to 12.5 min after a cold start)
// reports UTC a few seconds ahead (it uses an older built-in count).
// Set when another GPS source is heard that many seconds earlier; when our own
// GPS then jumps back by itself, the fix shrinks by the same amount.
void addGpsSecondsFix(int secs);
int gpsSecondsFix();

void reset();
// Sync quality: Acquiring until the crystal rate is learned (8 syncs), Locked,
// Holdover when syncs stop but time is still trusted, Lost after that.
// Reference: this node is the time source (free-running source in auto, or local).
enum class Quality { None, Acquiring, Locked, Holdover, Lost, Reference };
Quality quality();
const char* qualityName(Quality q);
uint32_t stepCount();  // clock steps (errors over 1 ms) since boot

}  // namespace timebase
