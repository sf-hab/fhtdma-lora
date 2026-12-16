#include "timesrc.h"
#include "timebase.h"
#include "settings.h"
#include "packet.h"
#include "net.h"
#include "terminal.h"

namespace timesrc {

enum class St : uint8_t { Listen, Follow, Gps, Free };
static const uint8_t KIND_GPS = 0, KIND_FREE = 1;
static const uint32_t LOST_MS = 25000;        // source not heard this long: lost
static const uint32_t TAKEOVER_MAX_MS = 15000; // random wait before taking over
static const int64_t STEP_US = 5000;          // bigger time changes: rejoin the net

static St s_st = St::Listen;
static uint32_t s_startMs = 0;
static uint8_t s_kind = 0xFF;        // followed source
static uint32_t s_id = 0;
static uint8_t s_addr = 0xFF;
static uint32_t s_heardMs = 0;
static uint32_t s_takeoverAt = 0;    // follower: become the source at this time (0 = not planned)
static uint32_t s_betterGpsMs = 0;   // Gps: a better GPS source heard (we stay quiet)
static volatile int s_handoverLeft = 0;   // own GPS handover: beacons still to send
static volatile bool s_handoverDone = false;
static const int HANDOVER_OWN = 2;     // follower: handover beacons in its own slots
static const int HANDOVER_SOURCE = 4;  // free-running source: in its time beacons (sync slots)
static const int HANDOVER_RELAY = 3;   // free-running source passing on another node's handover
// Free-running source relaying another node's GPS handover to everyone that follows it.
static volatile int s_relayLeft = 0;
static volatile bool s_relayDone = false;
static uint32_t s_relayId = 0;
static uint8_t s_relayAddr = 0xFF;
static int64_t s_relayDelta = 0;      // UTC minus our net time
static uint32_t s_steps = 0;

static uint32_t myId() { return net::permId(); }
static uint8_t myKind() { return s_st == St::Gps ? KIND_GPS : KIND_FREE; }
static bool better(uint8_t k1, uint32_t i1, uint8_t k2, uint32_t i2) { return k1 < k2 || (k1 == k2 && i1 < i2); }
static bool pps() { return timebase::ppsFresh() && !g_settings.powerSave; }  // power save: GPS too irregular for time
static const char* kindName(uint8_t k) { return k == KIND_GPS ? "GPS" : "free-running"; }
static bool ago(uint32_t t, uint32_t ms) { return t && millis() - t < ms; }

void begin() {
  s_st = St::Listen;
  s_startMs = millis();
  s_kind = 0xFF;
  s_id = 0;
  s_heardMs = 0;
  s_takeoverAt = 0;
  s_betterGpsMs = 0;
  s_handoverLeft = 0;
  s_handoverDone = false;
  s_relayLeft = 0;
  s_relayDone = false;
  timebase::setSource(timebase::Src::None);
}

// A time step the net's slot schedule can't absorb: start over with the new time.
static void stepped(const char* why) {
  s_steps++;
  terminal::printAsync("* Time step (%s): rejoining the net", why);
  net::restart();
}

static void goGps() {
  int64_t local = timebase::localUs();
  bool had = timebase::synced();
  int64_t err = timebase::ppsUtcAt(local) - timebase::toNetwork(local);
  bool step = !had || err > STEP_US || err < -STEP_US;
  if (step) timebase::reset();
  timebase::setSource(timebase::Src::Pps);
  s_st = St::Gps;
  s_takeoverAt = 0;
  s_handoverLeft = 0;
  s_handoverDone = false;
  terminal::printAsync("* Time from this node's GPS (UTC)%s", beaconing() ? ", sending time beacons" : "");
  if (step && had) stepped("now on GPS time");
}

static void goFree(const char* why) {
  timebase::setSource(timebase::Src::Self);  // keeps the time we have
  s_st = St::Free;
  s_takeoverAt = 0;
  s_handoverLeft = 0;
  s_handoverDone = false;
  s_relayLeft = 0;
  s_relayDone = false;
  terminal::printAsync("* %s: this node is the net's time source (free-running), sending time beacons", why);
}

static void follow(uint8_t kind, uint32_t id, uint8_t addr, int64_t remote, int64_t rxLocal, const char* why) {
  bool had = timebase::synced();
  int64_t err = remote - timebase::toNetwork(rxLocal);
  bool step = !had || err > STEP_US || err < -STEP_US;
  if (step) timebase::reset();
  timebase::setSource(timebase::Src::Beacon);
  timebase::syncFromBeacon(remote, rxLocal);
  s_st = St::Follow;
  s_kind = kind;
  s_id = id;
  s_addr = addr;
  s_heardMs = millis() ? millis() : 1;
  s_takeoverAt = 0;
  s_handoverLeft = 0;
  s_handoverDone = false;
  s_relayLeft = 0;
  s_relayDone = false;
  terminal::printAsync("* Time from %s (%s, ID %08lX)%s", net::nodeLabel(addr), kindName(kind), (unsigned long)id, why);
  if (step && had) stepped("new time source");
}

// Our own handover beacons are out: move to our GPS time (UTC). The net has
// stepped to it already on our beacons, so this is one step for everyone.
static void finishHandover() {
  timebase::reset();
  timebase::setSource(timebase::Src::Pps);
  s_st = St::Gps;
  s_handoverLeft = 0;
  s_handoverDone = false;
  s_takeoverAt = 0;
  terminal::printAsync("* Net moved to this node's GPS time (UTC)");
  stepped("handover to GPS time");
}

void loop() {
  if (g_settings.timeMode != TimeMode::Auto) return;
  uint32_t now = millis();
  bool havePps = pps();
  switch (s_st) {
    case St::Listen:
      // Even with a GPS fix, listen first: a net already running on free-running
      // time is joined and then handed over to GPS time, not split off.
      if (now - s_startMs >= (uint32_t)g_settings.listenSec * 1000u + (havePps ? 0u : (uint32_t)random(0, 3000))) {
        if (havePps) goGps();
        else goFree("No time source heard");
      }
      break;
    case St::Follow:
      if (s_handoverDone) {
        finishHandover();
        break;
      }
      if (havePps) {
        if (s_kind == KIND_GPS) { goGps(); break; }  // same UTC: no step
        if (!s_handoverLeft) {
          s_handoverLeft = HANDOVER_OWN;
          terminal::printAsync("* GPS locked while the net runs on free-running time: announcing UTC in my next slots");
        }
      } else {
        s_handoverLeft = 0;
      }
      if (now - s_heardMs > LOST_MS) {
        if (!s_takeoverAt) {
          s_takeoverAt = now + (uint32_t)random(0, TAKEOVER_MAX_MS) + 1;
          terminal::printAsync("* Time source %s not heard for %lu s, holding time", net::nodeLabel(s_addr), (unsigned long)(LOST_MS / 1000));
        } else if ((int32_t)(now - s_takeoverAt) >= 0) {
          goFree("Time source lost");
        }
      }
      break;
    case St::Gps:
      if (!havePps && !timebase::synced()) goFree("GPS time lost");
      break;
    case St::Free:
      if (s_relayDone) {  // passed on another node's handover: follow it, on its time
        int64_t local = timebase::localUs();
        s_relayDone = false;
        follow(KIND_GPS, s_relayId, s_relayAddr, timebase::toNetwork(local) + s_relayDelta, local, ", handover passed on");
        break;
      }
      if (s_handoverDone) {
        finishHandover();
        break;
      }
      // Our own GPS locked while we are the net's source: announce UTC in our
      // next time beacons so the whole net steps with us, then switch.
      if (havePps && !s_relayLeft && !s_handoverLeft) {
        s_handoverLeft = HANDOVER_SOURCE;
        terminal::printAsync("* GPS locked on the net's time source: announcing UTC in the next %d time beacons", HANDOVER_SOURCE);
      } else if (!havePps && s_handoverLeft && !s_handoverDone) {
        s_handoverLeft = 0;  // GPS went again: stay free-running
      }
      break;
  }
}

void onBeacon(uint8_t srcAddr, const uint8_t* p, size_t plen, int64_t rxLocal) {
  if (g_settings.timeMode != TimeMode::Auto || plen < 13) return;
  uint8_t kind = p[8] == KIND_GPS ? KIND_GPS : KIND_FREE;
  uint32_t id = (uint32_t)p[9] | (uint32_t)p[10] << 8 | (uint32_t)p[11] << 16 | (uint32_t)p[12] << 24;
  if (id == myId()) return;
  int64_t remote = getI64(p) + (plen >= PAYLOAD_LEN ? getI64(p + 13) : 0);
  uint32_t now = millis() ? millis() : 1;
  switch (s_st) {
    case St::Listen:
      follow(kind, id, srcAddr, remote, rxLocal, "");
      break;
    case St::Gps:
      if (kind == KIND_GPS && better(kind, id, KIND_GPS, myId())) s_betterGpsMs = now;
      break;  // a free-running source gives way to us
    case St::Free:
      if (s_relayLeft || s_relayDone || s_handoverLeft || s_handoverDone) break;  // a handover is under way
      if (kind == KIND_GPS && plen >= PAYLOAD_LEN && getI64(p + 13) != 0) {
        // Another node's GPS handover. Nodes that can't hear it still follow us,
        // so pass it on in our next time beacons before stepping ourselves.
        s_relayId = id;
        s_relayAddr = srcAddr;
        s_relayDelta = remote - timebase::toNetwork(rxLocal);
        s_relayLeft = HANDOVER_RELAY;
        terminal::printAsync("* GPS handover from %s: passing it on in the next %d time beacons", net::nodeLabel(srcAddr), HANDOVER_RELAY);
        break;
      }
      if (better(kind, id, KIND_FREE, myId())) follow(kind, id, srcAddr, remote, rxLocal, ", giving way");
      break;
    case St::Follow:
      if (id == s_id) {
        int64_t err = remote - timebase::toNetwork(rxLocal);
        s_kind = kind;
        s_addr = srcAddr;
        s_heardMs = now;
        s_takeoverAt = 0;
        if (err > STEP_US || err < -STEP_US) {
          timebase::reset();
          timebase::syncFromBeacon(remote, rxLocal);
          stepped("the time source stepped");
        } else {
          timebase::syncFromBeacon(remote, rxLocal);
        }
      } else if (better(kind, id, s_kind, s_id) || now - s_heardMs > LOST_MS) {
        follow(kind, id, srcAddr, remote, rxLocal, ", a better source");
      }
      break;
  }
}

size_t buildPayload(uint8_t* p, bool handover) {
  memset(p, 0, PAYLOAD_LEN);
  // The free-running source carries handovers in its ordinary time beacons.
  bool free = s_st == St::Free;
  bool relay = !handover && free && s_relayLeft > 0;
  if (!handover && !relay && free && s_handoverLeft > 0) handover = true;
  uint32_t id = relay ? s_relayId : myId();
  p[8] = (handover || relay) ? KIND_GPS : myKind();
  p[9] = (uint8_t)id;
  p[10] = (uint8_t)(id >> 8);
  p[11] = (uint8_t)(id >> 16);
  p[12] = (uint8_t)(id >> 24);
  if (handover) {
    int64_t local = timebase::localUs();
    putI64(p + 13, timebase::ppsUtcAt(local) - timebase::toNetwork(local));
    if (s_handoverLeft > 0 && --s_handoverLeft == 0) s_handoverDone = true;
  } else if (relay) {
    putI64(p + 13, s_relayDelta);
    if (--s_relayLeft == 0) s_relayDone = true;
  }
  return PAYLOAD_LEN;
}

bool beaconing() {
  if (g_settings.timeMode != TimeMode::Auto) return false;
  if (s_st == St::Free) return true;
  return s_st == St::Gps && !ago(s_betterGpsMs, LOST_MS);
}

bool handoverDue() {
  return g_settings.timeMode == TimeMode::Auto && s_st == St::Follow && s_handoverLeft > 0 && !s_handoverDone;
}

const char* stateName() {
  if (g_settings.timeMode != TimeMode::Auto) return "-";
  switch (s_st) {
    case St::Listen: return "listening for a time source";
    case St::Follow: return "following";
    case St::Gps: return beaconing() ? "own GPS, time source" : "own GPS (a better GPS source sends the beacons)";
    case St::Free:
      if (s_relayLeft || s_relayDone) return "time source (free-running), passing on a GPS handover";
      if (s_handoverLeft || s_handoverDone) return "time source (free-running), handing the net over to its GPS time";
      return "time source (free-running)";
  }
  return "?";
}

void printStatus(Print& out) {
  if (g_settings.timeMode != TimeMode::Auto) return;
  out.printf("Time src:  %s", stateName());
  if (s_st == St::Follow)
    out.printf(" %s (%s, ID %08lX), heard %lu s ago%s", net::nodeLabel(s_addr), kindName(s_kind), (unsigned long)s_id,
               (unsigned long)((millis() - s_heardMs) / 1000), s_takeoverAt ? ", holding time" : "");
  out.printf("; GPS PPS %s; time steps %lu\r\n", timebase::ppsFresh() ? (g_settings.powerSave ? "steady (not used: power save)" : "steady") : "none",
             (unsigned long)s_steps);
}

}  // namespace timesrc
