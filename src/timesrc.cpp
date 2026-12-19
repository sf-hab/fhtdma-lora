#include "timesrc.h"
#include "timebase.h"
#include "settings.h"
#include "packet.h"
#include "net.h"
#include "terminal.h"
#include "radio.h"
#include "config.h"
#include <string.h>

namespace timesrc {

enum class St : uint8_t { Listen, Follow, Gps, Free };
static const uint8_t KIND_GPS = 0, KIND_FREE = 1;
static const uint32_t LOST_MS = 25000;        // source not heard this long: lost
static const uint32_t TAKEOVER_MAX_MS = 15000; // random wait before taking over
// A lost GPS source: hold its time this long (a crystal drifts ~1 ms in 15 min)
// and take over only a GPS source meanwhile. Another GPS node in the net starts
// beaconing within LOST_MS; a free-running takeover would split the net.
static const uint32_t GPS_HOLD_MS = 10u * 60u * 1000u;
// Smallest whole-second gap taken for a missing leap-second count: a u-blox's
// built-in count is at least 2 s old (NEO-6M: 3 s). A 1 s gap is a pairing slip.
static const int64_t LEAP_MIN_S = 2;
static const int64_t STEP_US = 5000;          // bigger time changes: rejoin the net

static St s_st = St::Listen;
static uint32_t s_startMs = 0;
static uint32_t s_jitterMs = 0;
static bool s_longListen = false;  // `rejoin`: GPS waits as long as no-GPS before taking over  // random extra listen before going free-running, picked once
// Without GPS, listen `set listen` plus 5 epochs before starting free-running.
// A node listening on the acquisition channel hears a running net there only
// once an epoch (127 slots, 15.24 s); GPS boards booted at the same time only
// start beaconing after `set listen`, and their first beacons may collide until
// all but one stop. Starting a net of its own costs a merge minutes later.
static const uint32_t FREE_LISTEN_EXTRA_MS = 5u * 127u * (SLOT_US / 1000u);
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
// Moving the net to a better source's time: a GPS handover from another node,
// or another net's source found by scouting. The free-running source passes it
// on in its time beacons (relay); a follower that found it by scouting
// announces it in its own slots (ann). Then the node follows that source.
static volatile int s_relayLeft = 0;
static volatile bool s_relayDone = false;
static volatile int s_annLeft = 0;
static volatile bool s_annDone = false;
static uint8_t s_relayKind = KIND_GPS;
static uint32_t s_relayId = 0;
static uint8_t s_relayAddr = 0xFF;
static int64_t s_relayDelta = 0;      // the better source's time minus our net time
static const int ANNOUNCE_OWN = 3;    // follower: announcements in its own slots
// Scouting (free-running nets only): now and then a node leaves the slot schedule
// for one epoch and listens on the acquisition channel for another net's source.
static const uint32_t SCOUT_MS = (uint32_t)(127LL * SLOT_US / 1000) + 1500;
static uint32_t s_nextScoutMs = 0;
// GPS nets scout too for a while after getting GPS time: a GPS that hasn't got
// the leap-second count yet runs whole seconds ahead, on another schedule.
static const uint32_t GPS_SCOUT_MS = 25u * 60u * 1000u;
static uint32_t s_gpsScoutUntilMs = 0;
static uint32_t s_secsCheckMs = 0;
static uint32_t s_scouts = 0, s_merges = 0;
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
  s_jitterMs = (uint32_t)random(0, 3000);
  s_kind = 0xFF;
  s_id = 0;
  s_heardMs = 0;
  s_takeoverAt = 0;
  s_betterGpsMs = 0;
  s_handoverLeft = 0;
  s_handoverDone = false;
  s_relayLeft = 0;
  s_relayDone = false;
  s_annLeft = 0;
  s_annDone = false;
  s_nextScoutMs = 0;
  timebase::setSource(timebase::Src::None);
  s_longListen = false;
}

void rejoin() {
  begin();
  s_longListen = true;
  timebase::reset();
  net::restart();
  terminal::printAsync("* Rejoin: dropped this node's time and net, listening for up to %lu s",
                       (unsigned long)(((uint32_t)g_settings.listenSec * 1000u + FREE_LISTEN_EXTRA_MS) / 1000u));
}

// A time step the net's slot schedule can't absorb: start over with the new time.
static uint32_t s_scoutHeard[4];  // time source IDs this scout has reported
static void gpsTimeStarted() { s_gpsScoutUntilMs = (millis() + GPS_SCOUT_MS) | 1; }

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
  gpsTimeStarted();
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
  s_annLeft = 0;
  s_annDone = false;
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
  s_annLeft = 0;
  s_annDone = false;
  if (kind == KIND_GPS && step) gpsTimeStarted();
  if (addr == 0xFF)  // passed on from another net: no address here, the ID names it
    terminal::printAsync("* Time from ID %08lX (%s)%s", (unsigned long)id, kindName(kind), why);
  else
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
  gpsTimeStarted();
  terminal::printAsync("* Net moved to this node's GPS time (UTC)");
  stepped("handover to GPS time");
}

// We run on our own GPS and hear another GPS source's time. Both are UTC, so a
// difference of whole seconds means one GPS hasn't got the leap-second count
// yet; that one is ahead. If it's us, take the seconds off and rejoin.
static void gpsSecondsCheck(int64_t remote, int64_t rxLocal, uint8_t addr) {
  int64_t err = remote - timebase::toNetwork(rxLocal);  // their time minus ours
  int64_t a = err < 0 ? -err : err;
  if (a < 500000) return;
  int64_t k = (a + 500000) / 1000000;
  int64_t resid = a - k * 1000000;
  if (k < 1 || k > 30 || resid > 20000 || resid < -20000) return;  // not a leap-second difference
  uint32_t now = millis();
  if (k < LEAP_MIN_S) {
    // 1 s: more likely a GPS time pairing slip on one board than a missing
    // leap-second count (2 s or more on any u-blox). Neither side corrects.
    static uint32_t saidMs = 0;
    if (!saidMs || (int32_t)(now - saidMs) > 300000) {
      saidMs = now ? now : 1;
      terminal::printAsync("* %s's GPS time is %c1 s from ours: not corrected (check `gps` UTC on both boards)",
                           net::nodeLabel(addr), err < 0 ? '-' : '+');
    }
    return;
  }
  if (s_secsCheckMs && (int32_t)(now - s_secsCheckMs) < 20000) return;
  s_secsCheckMs = now ? now : 1;
  if (err < 0) {
    timebase::addGpsSecondsFix((int)k);
    timebase::reset();
    terminal::printAsync("* GPS time here is %d s ahead of %s's: this GPS hasn't got the leap-second count yet, correcting",
                         (int)k, net::nodeLabel(addr));
    stepped("GPS seconds corrected");
  } else {
    terminal::printAsync("* %s's GPS time is %d s ahead of ours (no leap-second count yet): it corrects itself when it hears us",
                         net::nodeLabel(addr), (int)k);
  }
}

// We follow a GPS-timed net and our own GPS now has time too. Take it over only
// if it agrees with the net's: stepping away from a working net leaves this
// node on a net of its own. Our GPS whole seconds ahead (no leap-second count
// yet): take those seconds off, and the next PPS edge agrees. Any other
// difference: stay on the net's time; its source corrects itself in time.
static bool gpsAgreesWithNet(uint32_t now) {
  int64_t local = timebase::localUs();
  int64_t err = timebase::ppsUtcAt(local) - timebase::toNetwork(local);  // ours minus the net's
  if (err <= STEP_US && err >= -STEP_US) return true;
  static uint32_t saidMs = 0, fixedMs = 0;
  int64_t a = err < 0 ? -err : err;
  int64_t k = (a + 500000) / 1000000, resid = a - k * 1000000;
  bool whole = k >= LEAP_MIN_S && k <= 30 && resid <= 20000 && resid >= -20000;
  if (whole && err > 0 && (!fixedMs || (int32_t)(now - fixedMs) > 5000)) {
    fixedMs = now ? now : 1;
    timebase::addGpsSecondsFix((int)k);
    terminal::printAsync("* GPS time here is %d s ahead of the net's: this GPS hasn't got the leap-second count yet, correcting",
                         (int)k);
    return false;
  }
  if (!saidMs || (int32_t)(now - saidMs) > 300000) {
    saidMs = now ? now : 1;
    terminal::printAsync("* This node's GPS time is %c%lld.%03lld s from the net's: staying on the net's time",
                         err < 0 ? '-' : '+', (long long)(a / 1000000), (long long)(a / 1000 % 1000));
  }
  return false;
}

static bool moving() { return s_relayLeft || s_relayDone || s_annLeft || s_annDone || s_handoverLeft || s_handoverDone; }

// Follow the better source we passed on or announced, on its time.
static void followRelayed(const char* why) {
  int64_t local = timebase::localUs();
  s_relayDone = false;
  s_annDone = false;
  s_merges++;
  follow(s_relayKind, s_relayId, s_relayAddr, timebase::toNetwork(local) + s_relayDelta, local, why);
}

bool scoutNow() {
  if (g_settings.timeMode != TimeMode::Auto || !g_settings.hop || !timebase::synced() || radio::scouting() || moving())
    return false;
  s_scouts++;
  memset(s_scoutHeard, 0, sizeof s_scoutHeard);
  radio::startScout(SCOUT_MS);
  return true;
}

// Scout now and then: members of a free-running net every 2-5 min, members of
// a GPS net every 2-5 min for its first 25 min and every 10-20 min after, and
// a manager with nobody else on its net every 2-5 min whatever its time.
static void maybeScout(uint32_t now) {
  bool source = beaconing();  // the net's time source: away 17 s, its followers lose it
  bool freeNet = (s_st == St::Follow && s_kind == KIND_FREE) || s_st == St::Free ||
                 (s_gpsScoutUntilMs && (int32_t)(now - s_gpsScoutUntilMs) < 0);
  net::Role r = net::role();
  // A manager scouts only after a minute with nobody on its net: right after
  // a restart its directory is empty while members are rejoining, and a
  // manager away for 17 s makes a deputy take over.
  static uint32_t loneSinceMs = 0;
  if (r == net::Role::Manager && net::memberCount() == 0) {
    if (!loneSinceMs) loneSinceMs = now ? now : 1;
  } else {
    loneSinceMs = 0;
  }
  bool lone = loneSinceMs && (int32_t)(now - loneSinceMs) > 60000;
  // A GPS net keeps scouting after its first 25 min, slowly: two GPS nets
  // whole seconds apart never meet on the slot schedule, and only a scout
  // finds the other one. A manager alone always scouts: it has nobody to lose.
  bool gpsNet = !freeNet && (s_st == St::Gps || (s_st == St::Follow && s_kind == KIND_GPS));
  bool may = (freeNet || gpsNet || lone) && (!source || lone) && g_settings.hop && timebase::synced() && !moving() &&
             (r == net::Role::Member || lone);
  if (!may) return;
  if (!s_nextScoutMs) { s_nextScoutMs = now + 30000 + (uint32_t)random(0, 90000); return; }
  if ((int32_t)(now - s_nextScoutMs) < 0 || radio::scouting()) return;
  bool slow = !freeNet && !lone;
  s_nextScoutMs = slow ? now + 600000 + (uint32_t)random(0, 600000)   // 10-20 min
                       : now + 120000 + (uint32_t)random(0, 180000);  // 2-5 min
  s_scouts++;
  memset(s_scoutHeard, 0, sizeof s_scoutHeard);
  radio::startScout(SCOUT_MS);
}

void loop() {
  if (g_settings.timeMode != TimeMode::Auto) return;
  uint32_t now = millis();
  bool havePps = pps();
  // A handover under way is called off only when the PPS has been gone 10 s:
  // a noisy GPS line can drop a reading or two.
  static uint32_t ppsSeenMs = 0;
  if (havePps) ppsSeenMs = now ? now : 1;
  bool ppsGone = !ppsSeenMs || (int32_t)(now - ppsSeenMs) > 10000;
  static uint32_t announcedMs = 0;
  bool sayIt = !announcedMs || (int32_t)(now - announcedMs) > 60000;
  maybeScout(now);
  switch (s_st) {
    case St::Listen:
      // Even with a GPS fix, listen first: a net already running on free-running
      // time is joined and then handed over to GPS time, not split off.
      {
        uint32_t listenMs = (uint32_t)g_settings.listenSec * 1000u;
        if (havePps) {
          if (now - s_startMs >= listenMs + (s_longListen ? FREE_LISTEN_EXTRA_MS : 0u)) goGps();
        } else {
          if (now - s_startMs >= listenMs + FREE_LISTEN_EXTRA_MS + s_jitterMs) goFree("No time source heard");
        }
      }
      break;
    case St::Follow:
      if (s_handoverDone) {
        finishHandover();
        break;
      }
      if (s_annDone) {
        followRelayed(", joining the other net");
        break;
      }
      if (havePps && !s_annLeft) {
        if (s_kind == KIND_GPS) {
          if (gpsAgreesWithNet(now)) goGps();  // same UTC: no step
          break;
        }
        if (!s_handoverLeft) {
          s_handoverLeft = HANDOVER_OWN;
          if (sayIt) terminal::printAsync("* GPS locked while the net runs on free-running time: announcing UTC in my next slots");
          announcedMs = now ? now : 1;
        }
      } else if (ppsGone || s_annLeft) {
        s_handoverLeft = 0;
      }
      if (now - s_heardMs > LOST_MS) {
        if (!s_takeoverAt) {
          uint32_t hold = s_kind == KIND_GPS ? GPS_HOLD_MS : 0;
          s_takeoverAt = now + hold + (uint32_t)random(0, TAKEOVER_MAX_MS) + 1;
          terminal::printAsync("* Time source %s not heard for %lu s, holding time%s", net::nodeLabel(s_addr),
                               (unsigned long)(LOST_MS / 1000), hold ? " (up to 10 min for another GPS source)" : "");
        } else if ((int32_t)(now - s_takeoverAt) >= 0) {
          goFree("Time source lost");
        }
      }
      break;
    case St::Gps:
      if (!havePps && !timebase::synced()) goFree("GPS time lost");
      break;
    case St::Free:
      if (s_relayDone) {  // passed on: follow that source, on its time
        followRelayed(", handover passed on");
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
        if (sayIt) terminal::printAsync("* GPS locked on the net's time source: announcing UTC in the next %d time beacons", HANDOVER_SOURCE);
        announcedMs = now ? now : 1;
      } else if (ppsGone && s_handoverLeft && !s_handoverDone) {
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
      if (kind == KIND_GPS) {
        int64_t err = remote - timebase::toNetwork(rxLocal);
        if (err > STEP_US || err < -STEP_US) gpsSecondsCheck(remote, rxLocal, srcAddr);
        else if (better(kind, id, KIND_GPS, myId())) s_betterGpsMs = now;
      }
      break;  // a free-running source gives way to us
    case St::Free:
      if (moving()) break;  // a handover is under way
      if (plen >= PAYLOAD_LEN && getI64(p + 13) != 0 && better(kind, id, KIND_FREE, myId())) {
        // A handover to a better source (a GPS node, or another net found by
        // scouting). Nodes that can't hear it still follow us, so pass it on in
        // our next time beacons before stepping ourselves.
        s_relayKind = kind;
        s_relayId = id;
        s_relayAddr = 0xFF;  // srcAddr is whoever passed it on; the source is named by ID
        s_relayDelta = remote - timebase::toNetwork(rxLocal);
        s_relayLeft = HANDOVER_RELAY;
        terminal::printAsync("* Handover to %s time from %s: passing it on in the next %d time beacons", kindName(kind),
                             net::nodeLabel(srcAddr), HANDOVER_RELAY);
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
      } else if (better(kind, id, s_kind, s_id) ||
                 (now - s_heardMs > LOST_MS && (kind == KIND_GPS || s_kind != KIND_GPS || now - s_heardMs > GPS_HOLD_MS))) {
        follow(kind, id, srcAddr, remote, rxLocal, better(kind, id, s_kind, s_id) ? ", a better source" : ", the last one went quiet");
      }
      break;
  }
}

size_t buildPayload(uint8_t* p, bool handover) {
  memset(p, 0, PAYLOAD_LEN);
  // The free-running source carries handovers in its ordinary time beacons.
  bool free = s_st == St::Free;
  bool relay = !handover && free && s_relayLeft > 0;
  // A follower's own-slot handover beacon: another net's source it found, or its GPS.
  bool ann = handover && s_st == St::Follow && s_annLeft > 0;
  if (ann) { relay = true; handover = false; }
  if (!handover && !relay && free && s_handoverLeft > 0) handover = true;
  uint32_t id = relay ? s_relayId : myId();
  p[8] = handover ? KIND_GPS : relay ? s_relayKind : myKind();
  p[9] = (uint8_t)id;
  p[10] = (uint8_t)(id >> 8);
  p[11] = (uint8_t)(id >> 16);
  p[12] = (uint8_t)(id >> 24);
  if (handover) {
    int64_t local = timebase::localUs();
    putI64(p + 13, timebase::ppsUtcAt(local) - timebase::toNetwork(local));
    if (s_handoverLeft > 0 && --s_handoverLeft == 0) s_handoverDone = true;
  } else if (ann) {
    putI64(p + 13, s_relayDelta);
    if (--s_annLeft == 0) s_annDone = true;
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
  return g_settings.timeMode == TimeMode::Auto && s_st == St::Follow &&
         ((s_handoverLeft > 0 && !s_handoverDone) || (s_annLeft > 0 && !s_annDone));
}

// Report each other time source a scout hears once, with how far its time is
// from ours, so a split net shows why it doesn't merge.
static void scoutReport(uint32_t id, uint8_t kind, int64_t d) {
  for (auto& x : s_scoutHeard) {
    if (x == id) return;
    if (!x) {
      x = id;
      int64_t a = d < 0 ? -d : d;
      terminal::printAsync("* Scout heard time source ID %08lX (%s), %c%lld.%03lld s from this net's time%s",
                           (unsigned long)id, kindName(kind), d < 0 ? '-' : '+', (long long)(a / 1000000),
                           (long long)(a / 1000 % 1000),
                           a <= STEP_US ? " (same time: the nets should meet)" : "");
      return;
    }
  }
}

void onScoutBeacon(uint8_t srcAddr, const uint8_t* p, size_t plen, int64_t rxLocal) {
  if (g_settings.timeMode != TimeMode::Auto || plen < 13 || moving()) return;
  uint8_t kind = p[8] == KIND_GPS ? KIND_GPS : KIND_FREE;
  uint32_t id = (uint32_t)p[9] | (uint32_t)p[10] << 8 | (uint32_t)p[11] << 16 | (uint32_t)p[12] << 24;
  int64_t remote = getI64(p) + (plen >= PAYLOAD_LEN ? getI64(p + 13) : 0);
  int64_t d = remote - timebase::toNetwork(rxLocal);
  if (id != myId()) scoutReport(id, kind, d);
  if (id == myId() || (d <= STEP_US && d >= -STEP_US)) return;  // same time: the nets meet on the slot schedule anyway
  if (s_st == St::Gps) {
    if (kind == KIND_GPS) gpsSecondsCheck(remote, rxLocal, srcAddr);
    return;
  }
  uint8_t ourKind;
  uint32_t ourId;
  if (s_st == St::Follow) { ourKind = s_kind; ourId = s_id; }
  else if (s_st == St::Free) { ourKind = KIND_FREE; ourId = myId(); }
  else return;
  if (id == ourId) return;
  if (ourKind == KIND_GPS) {
    // Our net is on GPS time: only another GPS whole seconds earlier counts
    // (our source has no leap-second count yet). Announce it; our source corrects.
    int64_t a = -d;
    int64_t k = (a + 500000) / 1000000, resid = a - k * 1000000;
    if (kind != KIND_GPS || d > 0 || k < LEAP_MIN_S || k > 30 || resid > 20000 || resid < -20000) return;
  } else if (!better(kind, id, ourKind, ourId)) {
    return;
  }
  s_relayKind = kind;
  s_relayId = id;
  s_relayAddr = 0xFF;  // an address on the other net means nothing here
  s_relayDelta = d;
  if (s_st == St::Follow) s_annLeft = ANNOUNCE_OWN;
  else s_relayLeft = HANDOVER_RELAY;
  // Its address belongs to the other net, so name it by ID only.
  terminal::printAsync("* Found another net on this call (time source ID %08lX, %s): moving this net to it",
                       (unsigned long)id, kindName(kind));
}

const char* stateName() {
  if (g_settings.timeMode != TimeMode::Auto) return "-";
  switch (s_st) {
    case St::Listen: return "listening for a time source";
    case St::Follow: return "following";
    case St::Gps: return beaconing() ? "own GPS, time source" : "own GPS (a better GPS source sends the beacons)";
    case St::Free:
      if (s_relayLeft || s_relayDone) return "time source (free-running), moving the net to a better source";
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
  out.printf("; GPS PPS %s; time steps %lu; scouts %lu, nets joined %lu%s\r\n",
             timebase::ppsFresh() ? (g_settings.powerSave ? "steady (not used: power save)" : "steady") : "none",
             (unsigned long)s_steps, (unsigned long)s_scouts, (unsigned long)s_merges,
             (s_annLeft || s_annDone) ? "; announcing another net's time" : "");
}

}  // namespace timesrc
