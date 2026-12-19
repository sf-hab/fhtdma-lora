#pragma once
#include <Arduino.h>

// Time source selection for time mode auto (the default).
//
// Every node in auto ranks time sources as (kind, permanent ID), lower wins:
// kind 0 = GPS (a node using its own PPS: UTC), kind 1 = free-running (a node's
// own crystal). A node
//   - with a GPS fix and steady PPS uses its own GPS (state Gps), and sends time
//     beacons in the sync slots unless a better GPS source is heard;
//   - otherwise follows the best source whose beacons it hears (Follow);
//   - hearing none for `set listen` seconds after start, becomes the source
//     itself (Free), keeping whatever time it has;
//   - following one that goes quiet for 25 s holds its time and, after a random
//     wait of up to 15 s, takes over as the free-running source, so the net
//     keeps the same time.
// A free-running source that hears a better source gives way. The net moves
// from free-running time to UTC by a GPS handover (one time step and rejoin
// for the whole net):
//   - a follower that gets its own GPS announces UTC in two beacons in its own
//     slots; the free-running source passes that on in its next 3 time beacons,
//     so nodes out of range of the GPS node step too;
//   - the free-running source itself announces UTC in its next 4 time beacons
//     when its own GPS locks, then switches;
//   - a node with a GPS fix at start still listens for `set listen` seconds,
//     so it joins a running free-running net and hands it over instead of
//     starting a separate one.
// Two nets on the same call but on different time never hear each other on
// the slot schedule. So while a net runs on free-running time, its members
// (or a manager on its own) now and then leave the schedule for one epoch
// (about 17 s) and listen on the acquisition channel, where every source sends
// a beacon once per epoch. A better source found there is announced like a
// handover (3 beacons in the finder's own slots, passed on by our source), and
// the whole net steps to that net's time and joins it.
//
// Beacon payload: int64 time stamp (filled in at TX), kind, permanent ID (4),
// int64 offset to add to the stamp (UTC minus net time in a GPS handover, else 0).
namespace timesrc {

static const size_t PAYLOAD_LEN = 21;

void begin();
void loop();
// Drop this node's time and net and listen again, longer than at boot, so it
// joins the net it hears (its own GPS only takes over if it agrees). `rejoin`.
void rejoin();
// Scout the acquisition channel for other nets now (one epoch). `scout`.
bool scoutNow();
// A PKT_BEACON payload heard; rxLocalUs is the RX-done local time stamp.
void onBeacon(uint8_t srcAddr, const uint8_t* p, size_t plen, int64_t rxLocalUs);
// A PKT_BEACON heard while scouting (radio::startScout): another net's source.
void onScoutBeacon(uint8_t srcAddr, const uint8_t* p, size_t plen, int64_t rxLocalUs);
// Fill a beacon payload (stamp at offset 0, filled in at transmit time).
// handover: the GPS handover beacon sent in our own slot.
size_t buildPayload(uint8_t* p, bool handover);
bool beaconing();    // send time beacons in the sync slots
bool handoverDue();  // our own slot should carry a GPS handover beacon
void printStatus(Print& out);
const char* stateName();

}  // namespace timesrc
