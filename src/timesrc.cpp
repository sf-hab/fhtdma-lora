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
static volatile int s_handoverLeft = 0;
static volatile bool s_handoverDone = false;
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
  terminal::printAsync("* Time from %s (%s, ID %08lX)%s", net::nodeLabel(addr), kindName(kind), (unsigned long)id, why);
  if (step && had) stepped("new time source");
}

void loop() {
  if (g_settings.timeMode != TimeMode::Auto) return;
  uint32_t now = millis();
  bool havePps = pps();
  switch (s_st) {
    case St::Listen:
      if (havePps) goGps();
      else if (now - s_startMs >= (uint32_t)g_settings.listenSec * 1000u + (uint32_t)random(0, 3000)) goFree("No time source heard");
      break;
    case St::Follow:
      if (s_handoverDone) {
        timebase::reset();
        timebase::setSource(timebase::Src::Pps);
        s_st = St::Gps;
        s_handoverDone = false;
        terminal::printAsync("* Net moved to this node's GPS time (UTC)");
        stepped("handover to GPS time");
        break;
      }
      if (havePps) {
        if (s_kind == KIND_GPS) { goGps(); break; }  // same UTC: no step
        if (!s_handoverLeft) {
          s_handoverLeft = 2;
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
      if (havePps) goGps();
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
  uint32_t id = myId();
  p[8] = handover ? KIND_GPS : myKind();
  p[9] = (uint8_t)id;
  p[10] = (uint8_t)(id >> 8);
  p[11] = (uint8_t)(id >> 16);
  p[12] = (uint8_t)(id >> 24);
  if (handover) {
    int64_t local = timebase::localUs();
    putI64(p + 13, timebase::ppsUtcAt(local) - timebase::toNetwork(local));
    if (s_handoverLeft > 0 && --s_handoverLeft == 0) s_handoverDone = true;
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
    case St::Free: return "time source (free-running)";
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
