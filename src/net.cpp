#include "net.h"
#include "voice.h"
#include "config.h"
#include "packet.h"
#include "pos.h"
#include "apc.h"
#include "hopseq.h"
#include "radio.h"
#include "settings.h"
#include "terminal.h"
#include "timebase.h"

namespace net {

// ---------------------------------------------------------------------------
// Constants

static const uint8_t OWNER_FREE = 0xFF;
static const int MAX_DIR = 256;  // one entry per possible slot owner (N can reach 256)
static const int ENTRIES_PER_CHUNK = 4;
static const uint32_t SILENT_FRAMES = 30;      // manager frees a node after this
static const uint32_t SILENT_MIN_MS = 25000;   // ... and at least this long (a member scouting is away ~17 s)
static const uint32_t ALIVE_FRAMES = 10;       // idle member keepalive period
static const uint32_t MISSED_PER_DEPUTY = 3;   // deputy k takes over after 3k missed beacons
static const uint32_t MISSED_GIVE_UP = 12;     // non-deputy goes back to listening
static const uint32_t N_CHANGE_LEAD = 3;       // frames of notice before N changes
static const uint16_t N_MIN = 4;
static const uint16_t N_MAX = 256;
static const uint8_t FLAG_ID_PAUSE = 0x01;
static const uint8_t FLAG_HS_PART = 0x06;  // bits 1-2: which quarter of the hop set mask this beacon carries
static const uint32_t ID_PAUSE_MS = 15000;  // CW + RTTY ID takes up to about 10 s

// Beacon payload layout (max 42 bytes)
enum : int {
  B_MGRID = 0,    // 4  manager permanent ID
  B_N = 4,        // 2  current N
  B_S0 = 6,       // 4  current S0, low 32 bits
  B_NEXTN = 10,   // 2  next N (0 = no change pending)
  B_NEXTS0 = 12,  // 4  slot where next N starts, low 32 bits
  B_VER = 16,     // 1  slot map version
  B_CHUNK = 17,   // 1  chunk index
  B_CHUNKS = 18,  // 1  chunk count
  B_DEP = 19,     // 3  deputy short addresses
  B_FLAGS = 22,   // 1  bit 0: manager sends its CW/RTTY station ID next (off the air ~10 s)
  B_ACKID = 23,   // 4  join ack: permanent ID
  B_ACKADDR = 27, // 1  join ack: short address (ADDR_NONE = no ack, 0 = name taken)
  B_ENTRIES = 28, // 4 x 3: short address, first position, count
  B_LEN = 40,     // shortest beacon accepted (0.15 and older send 40 bytes)
  B_GRANT = 40,   // 1  0.16+: address that may use this frame's free positions (ADDR_NONE = none)
  B_TXPWR = 41,   // 1  0.18+: manager's TX power, dBm + 64 (0 = unknown)
  B_LEN2 = 42,
  B_HSVER = 42,   // 1  0.19+, only when a hop set was ever set: hop set version (1-255)
  B_HSFROM = 43,  // 4  slot (low 32 bits) from which it is in effect (next epoch boundary)
  B_HSMASK = 47,  // 4  one quarter of the skipped-channel mask (bit c of byte c/8),
                  //    quarter in B_FLAGS bits 1-2; four beacons carry the whole mask
  B_LEN3 = 51,
  // Fixed-frequency nets (0.26+) send these instead of the hop set:
  B_FXMAGIC = 42, // 1  FX_MAGIC
  B_FXCUR = 43,   // 1  channel the net is on
  B_FXNEXT = 44,  // 1  channel it moves to (0xFF = no move pending)
  B_FXAT = 45,    // 4  slot (low 32 bits) from which the net is on the new channel
  B_LEN4 = 49,
};
static const uint8_t FX_MAGIC = 0xFC;
static const uint8_t FX_NONE = 0xFF;

// ---------------------------------------------------------------------------
// Shared schedule (read by the radio task, written by the main loop)

struct Schedule {
  bool active;      // we know N and S0
  bool manager;
  bool staticMode;
  uint16_t n;
  int64_t s0;
  uint16_t nextN;   // 0 = none
  int64_t nextS0;
  uint8_t myAddr;
  uint8_t owner[256];  // owner short address per frame position
  uint8_t beacon[PKT_MAX_LEN];
  uint8_t beaconLen;
  bool skipBeacon;     // manager listens instead of beaconing this frame
  int64_t schedSlot;   // one-shot packet (JOIN or DIRECTORY) for this slot
  uint8_t sched[PKT_MAX_LEN];
  uint8_t schedLen;
  int64_t grantFrame;  // frame (absolute slot of position 0) whose beacon carried a grant
  uint8_t grantAddr;   // who may use that frame's free positions
};

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static Schedule s_sch;

// ---------------------------------------------------------------------------
// Main-loop state

struct DirEntry {
  uint32_t permId;
  uint8_t addr;
  char name[9];
  uint32_t lastHeardMs;
  uint32_t lastHeardFrame;  // manager only
  uint32_t dirMs;           // member: last time our manager's directory listed it
  uint32_t joinOrder;
  bool active;
};

static Role s_role = Role::Off;
static uint32_t s_permId = 0;
static uint16_t s_seq = 0;
static DirEntry s_dir[MAX_DIR];
static uint32_t s_joinCounter = 0;

// timing
static int64_t s_lastFrame = -1;
static uint32_t s_frameCount = 0;
static uint32_t s_listenUntilMs = 0;
static uint32_t s_claimAtMs = 0;
static uint32_t s_missedBeacons = 0;
static bool s_beaconThisFrame = false;
static uint32_t s_idPauseUntilMs = 0;  // manager announced a station ID pause

// member
static uint32_t s_mgrId = 0;
static uint32_t s_takeoverFrom = 0;  // manager we replaced as deputy (0 = started the net)
static uint8_t s_mgrAddr = ADDR_NONE;
static uint8_t s_deputies[3] = {ADDR_NONE, ADDR_NONE, ADDR_NONE};
static uint8_t s_mapVer = 0;
static bool s_haveMap = false;
static uint8_t s_pendVer = 0;
static uint8_t s_pendChunks = 0;
static uint8_t s_pendGot[32];  // bitmap of chunks received for s_pendVer
static uint8_t s_pendOwner[256];
static uint32_t s_joinNextFrame = 0;
static bool s_nameRejected = false;

// manager
static uint8_t s_chunkIdx = 0;
struct Ack {
  uint32_t permId;
  uint8_t addr;
  uint8_t repeats;
};
static Ack s_acks[8];
static int s_ackCount = 0;
// Extra-slot requests: nodes sending a long text (more fragments queued).
struct SlotReq {
  uint8_t addr;
  uint32_t untilFrame;
};
static SlotReq s_reqs[4];
static int s_reqNext = 0;

// Adaptive hop set (manager decides, everyone follows; hopseq.h).
static uint8_t s_hsVer = 0;       // 0 = never set: full set, no beacon bytes
static uint8_t s_hsMask[16];
static int64_t s_hsFrom = 0;
static uint8_t s_hsPart = 0;      // manager: quarter of the mask in the next beacon
// Member: quarters of a new hop set collected so far (applied once all four are in).
static uint8_t s_hsRxVer = 0, s_hsRxGot = 0;
static uint32_t s_hsRxFrom = 0;
static uint8_t s_hsRxMask[16];
static uint32_t s_hsSkipMs[127];  // manager: when each channel was skipped (0 = not)
static uint32_t s_hsLastEvalMs = 0;
static const uint32_t HS_EVAL_MS = 60000;            // look at the survey every minute
static const uint32_t HS_REPROBE_MS = 30UL * 60 * 1000;  // skipped channels get a new chance after 30 min
static const uint32_t HS_MIN_SLOTS = 30;            // survey slots needed before judging a channel

// Fixed-frequency net (fixedFreqMode): the channel the net is on, and a move
// the manager announced. Read by the radio task under s_mux.
struct FixedState {
  uint8_t cur;
  uint8_t next;  // FX_NONE = no move pending
  int64_t at;    // first slot on next
};
static FixedState s_fx = {0, FX_NONE, 0};
static uint32_t s_fxLastMoveMs = 0;   // manager: last move (hold-down)
static uint32_t s_fxLastEvalMs = 0;
static uint32_t s_fxReportMs = 0;     // member: last channel report sent
static uint32_t s_fxMoves = 0;
struct ChanReport {
  uint8_t pct;    // worst busy % any member reported
  uint32_t ms;    // when (0 = none)
};
static ChanReport s_fxRpt[127];       // manager: from members' PKT_CHRPT
static const uint32_t FX_EVAL_MS = 60000;               // look for a quieter channel every minute
static const uint32_t FX_HOLD_MS = 10UL * 60 * 1000;    // at least 10 min between moves
static const uint32_t FX_REPORT_MS = 60000;             // members report every minute
static const uint32_t FX_REPORT_KEEP_MS = 5UL * 60 * 1000;
static const uint32_t FX_MIN_SLOTS = 30;                // samples before judging a channel

// Back to the home channel (start, or a node that lost the net).
static void fxReset() {
  portENTER_CRITICAL(&s_mux);
  s_fx.cur = fixedHome();
  s_fx.next = FX_NONE;
  s_fx.at = 0;
  portEXIT_CRITICAL(&s_mux);
}

static int64_t nowSlot();
static void hopSetClear() {
  uint8_t none[16] = {0};
  s_hsVer = 0;
  s_hsLastEvalMs = 0;  // a new manager builds its set (blocks) right away
  memset(s_hsMask, 0, sizeof(s_hsMask));
  memset(s_hsSkipMs, 0, sizeof(s_hsSkipMs));
  s_hsFrom = 0;
  s_hsRxVer = 0;
  s_hsRxGot = 0;
  hopseq::setSkip(none, 0, nowSlot());
}
static int s_dirCursor = 0;

// ---------------------------------------------------------------------------
// Helpers

static void put16(uint8_t* p, uint16_t v) { p[0] = v; p[1] = v >> 8; }
static void put32(uint8_t* p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = v >> (8 * i); }
static uint16_t get16(const uint8_t* p) { return p[0] | (p[1] << 8); }
static uint32_t get32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

static int64_t fromLow32(uint32_t low, int64_t near) {
  int64_t v = (near & ~(int64_t)0xFFFFFFFFLL) | low;
  if (v > near + 0x80000000LL) v -= 0x100000000LL;
  else if (v < near - 0x80000000LL) v += 0x100000000LL;
  return v;
}

static int64_t nowSlot() { return timebase::nowUs() / SLOT_US; }

static int positionLocked(int64_t s) {
  if (!s_sch.active || s_sch.n == 0) return -1;
  uint16_t n = s_sch.n;
  int64_t s0 = s_sch.s0;
  if (s_sch.nextN && s >= s_sch.nextS0) {
    n = s_sch.nextN;
    s0 = s_sch.nextS0;
  }
  int64_t d = (s - s0) % n;
  if (d < 0) d += n;
  return (int)d;
}

static size_t buildPkt(uint8_t type, uint8_t src, const uint8_t* payload, size_t plen, uint8_t* out) {
  PktHeader h = {type, netTag(), src, 0, s_seq++};
  return pktEncode(h, payload, plen, out, PKT_MAX_LEN);
}

static DirEntry* dirFind(uint32_t permId) {
  for (auto& e : s_dir)
    if (e.permId == permId && e.permId) return &e;
  return nullptr;
}

static DirEntry* dirByAddr(uint8_t addr) {
  for (auto& e : s_dir)
    if (e.permId && e.addr == addr && e.active) return &e;
  return nullptr;
}

static DirEntry* dirUpsert(uint32_t permId, uint8_t addr, const char* name) {
  DirEntry* e = dirFind(permId);
  if (!e) {
    for (auto& x : s_dir)
      if (!x.permId) { e = &x; break; }
    if (!e) {  // full: reuse the oldest inactive entry
      for (auto& x : s_dir)
        if (!x.active) { e = &x; break; }
    }
    if (!e) return nullptr;
    memset(e, 0, sizeof(*e));
    e->permId = permId;
    e->joinOrder = ++s_joinCounter;
  }
  // Another entry may still claim this address from an earlier assignment.
  for (auto& x : s_dir)
    if (&x != e && x.addr == addr && x.active) x.active = false;
  e->addr = addr;
  e->active = true;
  if (name && name[0]) strlcpy(e->name, name, sizeof(e->name));
  e->lastHeardMs = millis();
  e->lastHeardFrame = s_frameCount;
  return e;
}

static bool addrInMap(uint8_t addr) {
  bool used = false;
  portENTER_CRITICAL(&s_mux);
  for (int p = 1; p < 256; p++)
    if (s_sch.owner[p] == addr) used = true;
  portEXIT_CRITICAL(&s_mux);
  return used;
}

static void setRole(Role r) {
  if (r == s_role) return;
  s_role = r;
  terminal::printAsync("* Net: %s", roleName(r));
}

static void resetSchedule() {
  portENTER_CRITICAL(&s_mux);
  s_sch.active = false;
  s_sch.manager = false;
  s_sch.myAddr = ADDR_NONE;
  s_sch.nextN = 0;
  s_sch.beaconLen = 0;
  s_sch.schedLen = 0;
  s_sch.skipBeacon = false;
  s_sch.grantFrame = -1;
  s_sch.grantAddr = ADDR_NONE;
  memset(s_sch.owner, OWNER_FREE, sizeof(s_sch.owner));
  portEXIT_CRITICAL(&s_mux);
  for (auto& r : s_reqs) r = {ADDR_NONE, 0};
  hopSetClear();
  s_haveMap = false;
  s_pendChunks = 0;
}

static void startListening() {
  resetSchedule();
  s_missedBeacons = 0;
  s_mgrId = 0;
  s_lastFrame = -1;
  s_listenUntilMs = millis() + (uint32_t)g_settings.listenSec * 1000;
  s_claimAtMs = 0;
  fxReset();
  setRole(Role::Listen);
}

// Pick a random free position in the next frame and schedule pkt there.
static bool scheduleInFreeSlot(const uint8_t* pkt, size_t len) {
  int64_t s = nowSlot();
  portENTER_CRITICAL(&s_mux);
  uint16_t n = s_sch.n;
  static int freePos[256];
  int nf = 0;
  for (int p = 1; p < n; p++)
    if (s_sch.owner[p] == OWNER_FREE) freePos[nf++] = p;
  portEXIT_CRITICAL(&s_mux);
  if (!nf || !n) return false;
  int p = freePos[random(0, nf)];
  // First absolute slot after s+1 with position p.
  portENTER_CRITICAL(&s_mux);
  int cur = positionLocked(s + 2);
  int64_t target = s + 2 + ((p - cur) % n + n) % n;
  s_sch.schedSlot = target;
  memcpy(s_sch.sched, pkt, len);
  s_sch.schedLen = (uint8_t)len;
  portEXIT_CRITICAL(&s_mux);
  return true;
}

// ---------------------------------------------------------------------------
// Manager

static void becomeManager(bool keepMap) {
  s_takeoverFrom = 0;
  int64_t s = nowSlot();
  portENTER_CRITICAL(&s_mux);
  if (!keepMap || !s_sch.active) {
    s_sch.n = g_settings.slots < N_MIN ? N_MIN : g_settings.slots;
    // Random start, so two nodes that claim the net in the same slot still put
    // their beacons (position 0) in different slots and hear each other.
    // S0 odd keeps the time sync slot (every 32nd) off position 0 for even N.
    int64_t s0 = s + 2 + random(0, s_sch.n);
    if ((s0 & 1) == 0) s0++;
    s_sch.s0 = s0;
    s_sch.nextN = 0;
    memset(s_sch.owner, OWNER_FREE, sizeof(s_sch.owner));
  }
  s_sch.active = true;
  s_sch.manager = true;
  uint8_t me = s_sch.myAddr;
  portEXIT_CRITICAL(&s_mux);

  if (!keepMap) {
    for (auto& e : s_dir) e.active = false;
    hopSetClear();
  } else {
    // Taking over: make sure every slot owner has a directory entry, so
    // silent ones can be reclaimed later. Unknown names get a placeholder.
    for (int p = 1; p < 256; p++) {
      uint8_t a = s_sch.owner[p];
      if (a == OWNER_FREE || dirByAddr(a)) continue;
      char nm[9];
      snprintf(nm, sizeof(nm), "addr%u", a);
      dirUpsert(0xFF000000u | a, a, nm);
    }
    for (auto& e : s_dir) e.lastHeardFrame = s_frameCount;
  }
  if (me == ADDR_NONE) {
    // Take address 1 if free, and a random free position: two nodes that start
    // a net together then send their own-slot beacon copies in different slots.
    me = 1;
    while (dirByAddr(me) && me < 254) me++;
    portENTER_CRITICAL(&s_mux);
    s_sch.myAddr = me;
    int start = s_sch.n > 1 ? (int)random(1, s_sch.n) : 1;
    for (int k = 0; k < s_sch.n - 1; k++) {
      int p = 1 + (start - 1 + k) % (s_sch.n - 1);
      if (s_sch.owner[p] == OWNER_FREE) { s_sch.owner[p] = me; break; }
    }
    portEXIT_CRITICAL(&s_mux);
  }
  dirUpsert(s_permId, me, g_settings.name);
  s_mapVer++;
  s_missedBeacons = 0;
  s_ackCount = 0;
  setRole(Role::Manager);
}

// Grow N (doubling) at a frame boundary N_CHANGE_LEAD frames ahead.
static void managerGrow() {
  portENTER_CRITICAL(&s_mux);
  if (!s_sch.nextN && s_sch.n < N_MAX) {
    int64_t s = nowSlot();
    int64_t frames = (s - s_sch.s0) / s_sch.n + 1 + N_CHANGE_LEAD;
    s_sch.nextS0 = s_sch.s0 + frames * s_sch.n;
    s_sch.nextN = (uint16_t)(s_sch.n * 2 > N_MAX ? N_MAX : s_sch.n * 2);
  }
  portEXIT_CRITICAL(&s_mux);
}

static void managerAllocate(uint32_t permId, const char* name) {
  // Name must be unique among active nodes.
  for (auto& e : s_dir) {
    if (e.active && e.permId != permId && name[0] && !strncasecmp(e.name, name, 8)) {
      if (s_ackCount < 8) s_acks[s_ackCount++] = {permId, 0, 3};
      return;
    }
  }
  DirEntry* existing = dirFind(permId);
  uint8_t addr = (existing && existing->active) ? existing->addr : ADDR_NONE;
  portENTER_CRITICAL(&s_mux);
  bool hasSlot = false;
  if (addr != ADDR_NONE)
    for (int p = 1; p < s_sch.n; p++)
      if (s_sch.owner[p] == addr) hasSlot = true;
  int freeP = -1;
  if (!hasSlot)
    for (int p = 1; p < s_sch.n; p++)
      if (s_sch.owner[p] == OWNER_FREE) { freeP = p; break; }
  portEXIT_CRITICAL(&s_mux);

  if (!hasSlot && freeP < 0) {
    managerGrow();
    terminal::printAsync("* Net full, growing N at the next change (node will retry)");
    return;
  }
  if (addr == ADDR_NONE) {
    addr = 2;
    while ((dirByAddr(addr) || addr == s_sch.myAddr || addrInMap(addr)) && addr < 254) addr++;
  }
  if (!hasSlot) {
    portENTER_CRITICAL(&s_mux);
    s_sch.owner[freeP] = addr;
    portEXIT_CRITICAL(&s_mux);
  }
  DirEntry* e = dirUpsert(permId, addr, name);
  if (!e) {  // directory full: don't hand out a slot that could never be reclaimed
    if (!hasSlot) {
      portENTER_CRITICAL(&s_mux);
      s_sch.owner[freeP] = OWNER_FREE;
      portEXIT_CRITICAL(&s_mux);
    }
    terminal::printAsync("* Directory full, %s not admitted", name[0] ? name : "node");
    return;
  }
  e->lastHeardFrame = s_frameCount;
  s_mapVer++;
  bool queued = false;
  for (int i = 0; i < s_ackCount; i++)
    if (s_acks[i].permId == permId) { s_acks[i] = {permId, addr, 3}; queued = true; }
  if (!queued && s_ackCount < 8) s_acks[s_ackCount++] = {permId, addr, 3};
  terminal::printAsync("* %s joined as %s", name[0] ? name : "node", nodeLabel(addr));
}

static void managerReclaim() {
  bool changed = false;
  // Nodes stay quiet while someone talks, so voice doesn't count as silence.
  if (voice::activeRecently())
    for (auto& e : s_dir) e.lastHeardFrame = s_frameCount;
  for (auto& e : s_dir) {
    if (!e.active || e.addr == s_sch.myAddr) continue;
    if (s_frameCount - e.lastHeardFrame > SILENT_FRAMES && millis() - e.lastHeardMs > SILENT_MIN_MS) {
      e.active = false;
      portENTER_CRITICAL(&s_mux);
      for (int p = 1; p < 256; p++)
        if (s_sch.owner[p] == e.addr) s_sch.owner[p] = OWNER_FREE;
      portEXIT_CRITICAL(&s_mux);
      changed = true;
      terminal::printAsync("* %s (%s) silent for %lu frames, slot freed", e.name, nodeLabel(e.addr),
                           (unsigned long)SILENT_FRAMES);
    }
  }
  if (changed) s_mapVer++;
}

static void managerPickDeputies() {
  uint8_t best[3] = {ADDR_NONE, ADDR_NONE, ADDR_NONE};
  uint32_t order[3] = {UINT32_MAX, UINT32_MAX, UINT32_MAX};
  for (auto& e : s_dir) {
    if (!e.active || e.addr == s_sch.myAddr) continue;
    for (int k = 0; k < 3; k++) {
      if (e.joinOrder < order[k]) {
        for (int j = 2; j > k; j--) { order[j] = order[j - 1]; best[j] = best[j - 1]; }
        order[k] = e.joinOrder;
        best[k] = e.addr;
        break;
      }
    }
  }
  memcpy(s_deputies, best, 3);
}

static void managerBuildBeacon() {
  uint8_t pl[B_LEN3];
  memset(pl, 0, sizeof(pl));
  put32(pl + B_MGRID, s_permId);
  // Free positions of the frame this beacon opens go to one node with a long
  // text waiting (round robin when several ask).
  pl[B_GRANT] = ADDR_NONE;
  pl[B_TXPWR] = apc::enc(apc::nowDbm());
  for (int k = 0; k < 4; k++) {
    SlotReq& r = s_reqs[(s_reqNext + k) % 4];
    if (r.addr != ADDR_NONE && r.untilFrame && (int32_t)(r.untilFrame - s_frameCount) >= 0) {
      pl[B_GRANT] = r.addr;
      s_reqNext = (s_reqNext + k + 1) % 4;
      break;
    }
  }

  // Collect allocations (address, position, count=1) for the map chunks.
  uint8_t entries[256][3];
  int ne = 0;
  portENTER_CRITICAL(&s_mux);
  uint16_t n = s_sch.n;
  put16(pl + B_N, n);
  put32(pl + B_S0, (uint32_t)s_sch.s0);
  put16(pl + B_NEXTN, s_sch.nextN);
  put32(pl + B_NEXTS0, (uint32_t)s_sch.nextS0);
  for (int p = 1; p < 256; p++) {
    if (s_sch.owner[p] != OWNER_FREE) {
      entries[ne][0] = s_sch.owner[p];
      entries[ne][1] = (uint8_t)p;
      entries[ne][2] = 1;
      ne++;
    }
  }
  portEXIT_CRITICAL(&s_mux);

  int chunks = (ne + ENTRIES_PER_CHUNK - 1) / ENTRIES_PER_CHUNK;
  if (chunks == 0) chunks = 1;
  if (s_chunkIdx >= chunks) s_chunkIdx = 0;
  pl[B_VER] = s_mapVer;
  pl[B_CHUNK] = s_chunkIdx;
  pl[B_CHUNKS] = (uint8_t)chunks;
  memcpy(pl + B_DEP, s_deputies, 3);
  pl[B_FLAGS] = radio::rfIdWanted() ? FLAG_ID_PAUSE : 0;
  pl[B_ACKADDR] = ADDR_NONE;
  if (s_ackCount) {
    Ack& a = s_acks[0];
    put32(pl + B_ACKID, a.permId);
    pl[B_ACKADDR] = a.addr;
    if (--a.repeats == 0) {
      memmove(&s_acks[0], &s_acks[1], sizeof(Ack) * (s_ackCount - 1));
      s_ackCount--;
    } else if (s_ackCount > 1) {  // rotate so every pending ack gets airtime
      Ack t = s_acks[0];
      memmove(&s_acks[0], &s_acks[1], sizeof(Ack) * (s_ackCount - 1));
      s_acks[s_ackCount - 1] = t;
    }
  }
  memset(pl + B_ENTRIES, 0xFF, 12);
  for (int i = 0; i < ENTRIES_PER_CHUNK; i++) {
    int k = s_chunkIdx * ENTRIES_PER_CHUNK + i;
    if (k < ne) memcpy(pl + B_ENTRIES + 3 * i, entries[k], 3);
  }
  s_chunkIdx = (uint8_t)((s_chunkIdx + 1) % chunks);

  uint8_t pkt[PKT_MAX_LEN];
  size_t plen = B_LEN2;
  if (fixedFreqMode()) {
    portENTER_CRITICAL(&s_mux);
    pl[B_FXMAGIC] = FX_MAGIC;
    pl[B_FXCUR] = s_fx.cur;
    pl[B_FXNEXT] = s_fx.next;
    put32(pl + B_FXAT, (uint32_t)s_fx.at);
    portEXIT_CRITICAL(&s_mux);
    plen = B_LEN4;
  } else if (s_hsVer) {  // hop set: a quarter of the mask in each beacon, round and round
    pl[B_HSVER] = s_hsVer;
    put32(pl + B_HSFROM, (uint32_t)s_hsFrom);
    pl[B_FLAGS] |= (uint8_t)(s_hsPart << 1);
    memcpy(pl + B_HSMASK, s_hsMask + 4 * s_hsPart, 4);
    s_hsPart = (uint8_t)((s_hsPart + 1) & 3);
    plen = B_LEN3;
  }
  size_t len = buildPkt(PKT_NET, s_sch.myAddr, pl, plen, pkt);
  portENTER_CRITICAL(&s_mux);
  memcpy(s_sch.beacon, pkt, len);
  s_sch.beaconLen = (uint8_t)len;
  portEXIT_CRITICAL(&s_mux);
}

static void managerSendDirectory() {
  int active = 0;
  for (auto& e : s_dir) if (e.active) active++;
  if (!active) return;
  uint8_t pl[39];
  int k = 0;
  for (int tries = 0; tries < MAX_DIR && k < 3; tries++) {
    DirEntry& e = s_dir[s_dirCursor];
    s_dirCursor = (s_dirCursor + 1) % MAX_DIR;
    if (!e.active) continue;
    put32(pl + 13 * k, e.permId);
    pl[13 * k + 4] = e.addr;
    memset(pl + 13 * k + 5, 0, 8);
    memcpy(pl + 13 * k + 5, e.name, strnlen(e.name, 8));
    k++;
  }
  uint8_t pkt[PKT_MAX_LEN];
  size_t len = buildPkt(PKT_DIR, s_sch.myAddr, pl, 13 * k, pkt);
  scheduleInFreeSlot(pkt, len);
}

// Manager: skip channels the survey finds busy (radio.cpp), so the whole net
// hops around them. Changes take effect a few frames later, at an epoch
// boundary, so every member has heard the new set in a beacon first.
static inline bool mbit(const uint8_t* m, int c) { return (m[c >> 3] >> (c & 7)) & 1; }

// Hand-blocked channels (`set block`) as hop-code channels. In orthogonal mode
// net k's channel is the hop code's plus 12 k, so shift back.
static int blockedBase(uint8_t* want) {
  int n = 0;
  int shift = orthMode() ? hopseq::NET_SPACING * g_settings.netNum : 0;
  for (int c = 0; c < 127; c++) {
    if (!mbit(g_settings.blockMask, c) || c == g_settings.channel) continue;  // acquisition channel stays
    int b = ((c - shift) % 127 + 127) % 127;
    if (!mbit(want, b)) { want[b >> 3] |= (uint8_t)(1 << (b & 7)); n++; }
  }
  return n;
}

static bool hopSetChanged = false;
void blockChanged() { s_hsLastEvalMs = 0; hopSetChanged = true; }

// The mask this node would use: blocks first, then (manager, 915/33cm,
// independent mode) busy channels. Returns the skipped count.
static int wantedMask(uint8_t* want, bool withBusy) {
  memset(want, 0, 16);
  uint32_t now = millis();
  int nb = blockedBase(want);
  bool subst = !orthMode();
  // Busy channels: not in orthogonal mode (a substitute could land on another net's channel).
  if (withBusy && g_settings.hopAdapt && g_settings.band != Band::Ham70 && subst) {
    const radio::ChanStat* cs = radio::channelStats();
    int cand[127], nc = 0;
    for (int c = 0; c < 127; c++) {
      if (c == g_settings.channel || mbit(want, c)) continue;
      if (s_hsSkipMs[c]) {
        if (now - s_hsSkipMs[c] < HS_REPROBE_MS) { cand[nc++] = c; continue; }
        s_hsSkipMs[c] = 0;
        radio::resetChannelStat((uint8_t)c);
        continue;
      }
      if (cs[c].slots >= HS_MIN_SLOTS && 100u * cs[c].busy >= (uint32_t)g_settings.hopBusyPct * cs[c].slots) cand[nc++] = c;
    }
    auto pct = [&](int c) { return cs[c].slots ? (float)cs[c].busy / cs[c].slots : 1.0f; };
    for (int i = 1; i < nc; i++)
      for (int j = i; j > 0 && pct(cand[j]) > pct(cand[j - 1]); j--) {
        int t = cand[j]; cand[j] = cand[j - 1]; cand[j - 1] = t;
      }
    if (nc > hopseq::MAX_SKIP - nb) nc = hopseq::MAX_SKIP - nb;
    while (nc > 0 && (127 - nb - nc) % 3) nc--;
    for (int i = 0; i < nc; i++) want[cand[i] >> 3] |= (uint8_t)(1 << (cand[i] & 7));
    nb += nc;
  }
  // Substitutes need 1, 4, 7 ... skipped (equal lanes): pad with the next channels.
  for (int c = 0; subst && nb && (127 - nb) % 3 && c < 127; c++)
    if (!mbit(want, c) && c != g_settings.channel) { want[c >> 3] |= (uint8_t)(1 << (c & 7)); nb++; }
  return nb;
}

// Static mode has no manager: every node applies its own blocks (all nodes of
// the net must set the same ones).
static void staticApplyBlocks() {
  if (!hopSetChanged && s_hsVer) return;
  hopSetChanged = false;
  uint8_t want[16];
  wantedMask(want, false);
  if (!memcmp(want, s_hsMask, 16) && s_hsVer) return;
  if (hopseq::setSkip(want, 0, nowSlot(), !orthMode())) {
    memcpy(s_hsMask, want, 16);
    s_hsVer = 1;
  }
}

static void managerUpdateHopSet() {
  uint32_t now = millis();
  if (s_hsLastEvalMs && now - s_hsLastEvalMs < HS_EVAL_MS) return;
  s_hsLastEvalMs = now ? now : 1;
  hopSetChanged = false;
  uint8_t want[16];
  wantedMask(want, true);
  if (!memcmp(want, s_hsMask, 16)) return;
  int64_t s = nowSlot();
  // Six frames ahead: members need four beacons for the four quarters of the mask.
  int64_t from = s + 6 * (int64_t)s_sch.n + 8;
  if (!hopseq::setSkip(want, from, s, !orthMode())) return;
  uint8_t blocked[16] = {0};
  blockedBase(blocked);
  for (int c = 0; c < 127; c++) {
    bool sk = mbit(want, c) && !mbit(blocked, c);  // busy-skip timer only for channels not blocked by hand
    if (sk && !s_hsSkipMs[c]) s_hsSkipMs[c] = now ? now : 1;
    if (!sk) s_hsSkipMs[c] = 0;
  }
  memcpy(s_hsMask, want, 16);
  s_hsFrom = from;
  s_hsVer = (uint8_t)(s_hsVer == 255 ? 1 : s_hsVer + 1);
  terminal::printAsync("* Hop set v%u: skipping %d channel%s (blocked or busy) from slot %lld (scan for details)", s_hsVer,
                       hopseq::skipCount(want), hopseq::skipCount(want) == 1 ? "" : "s", (long long)from);
}

// ---------------------------------------------------------------------------
// Fixed frequency: monitoring and net moves

static bool fxBlocked(int c) {
  if (g_settings.band != Band::Ham70) return mbit(g_settings.blockMask, c);
  for (int k = c; k < 127; k += 10)
    if (mbit(g_settings.blockMask, k)) return true;
  return false;
}

// Busy % of channel c: the worse of this node's own survey and members' reports.
// -1 = not enough samples yet.
static int fxBusyPct(int c) {
  const radio::ChanStat* cs = radio::channelStats();
  int pct = -1;
  if (cs[c].slots >= FX_MIN_SLOTS) pct = (int)(100u * cs[c].busy / cs[c].slots);
  const ChanReport& r = s_fxRpt[c];
  if (r.ms && millis() - r.ms < FX_REPORT_KEEP_MS && r.pct > pct) pct = r.pct;
  return pct;
}

static void managerFixedMove() {
  uint32_t now = millis();
  if (s_fxLastEvalMs && now - s_fxLastEvalMs < FX_EVAL_MS) return;
  s_fxLastEvalMs = now ? now : 1;
  if (!g_settings.netMove) return;
  portENTER_CRITICAL(&s_mux);
  uint8_t cur = s_fx.cur;
  bool pending = s_fx.next != FX_NONE;
  portEXIT_CRITICAL(&s_mux);
  if (pending) return;
  bool blocked = fxBlocked(cur);
  int curPct = fxBusyPct(cur);
  bool bad = blocked || (curPct >= 0 && curPct >= g_settings.hopBusyPct);
  if (!bad) return;
  if (!blocked && s_fxLastMoveMs && now - s_fxLastMoveMs < FX_HOLD_MS) return;
  int best = -1, bestPct = 101;
  int limit = g_settings.hopBusyPct / 2;
  for (int c = 0; c < fixedChannelCount(); c++) {
    if (c == cur || fxBlocked(c)) continue;
    int pct = fxBusyPct(c);
    if (pct < 0 || pct > limit) continue;
    if (pct < bestPct || (pct == bestPct && c == fixedHome())) { best = c; bestPct = pct; }
  }
  if (best < 0 && blocked) {  // current channel blocked by hand: take any unblocked one
    for (int c = 0; c < fixedChannelCount() && best < 0; c++)
      if (c != cur && !fxBlocked(c)) best = c;
  }
  if (best < 0) return;
  int64_t at = nowSlot() + 4 * (int64_t)s_sch.n + 8;  // 4 frames of notice in the beacon
  portENTER_CRITICAL(&s_mux);
  s_fx.next = (uint8_t)best;
  s_fx.at = at;
  portEXIT_CRITICAL(&s_mux);
  s_fxLastMoveMs = now ? now : 1;
  terminal::printAsync("* %.3f MHz is %s: moving the net to %.3f MHz (busy %d%%) at slot %lld", radio::channelMHz(cur),
                       blocked ? "blocked" : "busy", radio::channelMHz((uint8_t)best), bestPct < 0 ? 0 : bestPct,
                       (long long)at);
}

// Every node, main loop: a pending move takes effect at its slot.
static void fxCommit() {
  int64_t s = nowSlot();
  portENTER_CRITICAL(&s_mux);
  bool done = s_fx.next != FX_NONE && s >= s_fx.at;
  uint8_t to = s_fx.next;
  if (done) {
    s_fx.cur = s_fx.next;
    s_fx.next = FX_NONE;
  }
  portEXIT_CRITICAL(&s_mux);
  if (done) {
    s_fxMoves++;
    radio::resetChannelStat(to);  // judge the new channel afresh
    terminal::printAsync("* Net now on %.3f MHz", radio::channelMHz(to));
  }
}

static void managerOnFrame() {
  // Apply a pending N change once it has taken effect.
  int64_t s = nowSlot();
  portENTER_CRITICAL(&s_mux);
  if (s_sch.nextN && s >= s_sch.nextS0) {
    s_sch.n = s_sch.nextN;
    s_sch.s0 = s_sch.nextS0;
    s_sch.nextN = 0;
  }
  portEXIT_CRITICAL(&s_mux);
  DirEntry* me = dirFind(s_permId);
  if (me) { me->lastHeardFrame = s_frameCount; me->lastHeardMs = millis(); }
  managerReclaim();
  // JOIN requests go out in free slots, so a net with none left can't hear new
  // nodes asking in. Grow before that happens.
  int freeCount = 0;
  portENTER_CRITICAL(&s_mux);
  for (int p = 1; p < s_sch.n; p++)
    if (s_sch.owner[p] == OWNER_FREE) freeCount++;
  portEXIT_CRITICAL(&s_mux);
  if (freeCount == 0) managerGrow();
  managerPickDeputies();
  if (fixedFreqMode()) managerFixedMove();
  else managerUpdateHopSet();
  managerBuildBeacon();
  // Two managers whose beacons land in the same slot can never hear each other
  // (half duplex). Listen instead of beaconing in about 1 frame in 8, never two
  // in a row (deputies take over after 3 missed beacons), so the lower-ID rule
  // in onBeacon gets a chance to run.
  static bool skippedLast = false;
  bool skip = !skippedLast && random(0, 8) == 0;
  skippedLast = skip;
  portENTER_CRITICAL(&s_mux);
  s_sch.skipBeacon = skip;
  portEXIT_CRITICAL(&s_mux);
  if (s_frameCount % 2 == 0) managerSendDirectory();
}

// ---------------------------------------------------------------------------
// Member / joining

static void sendJoin() {
  uint8_t pl[12];
  put32(pl, s_permId);
  memset(pl + 4, 0, 8);
  memcpy(pl + 4, g_settings.name, strnlen(g_settings.name, 8));
  uint8_t pkt[PKT_MAX_LEN];
  size_t len = buildPkt(PKT_JOIN, ADDR_NONE, pl, sizeof(pl), pkt);
  scheduleInFreeSlot(pkt, len);
}

static int myDeputyRank() {
  uint8_t me = s_sch.myAddr;
  if (me == ADDR_NONE) return 0;
  for (int k = 0; k < 3; k++)
    if (s_deputies[k] == me) return k + 1;
  return 0;
}

// Member: drop entries our manager's directory no longer lists (freed by the
// manager, or left over from an earlier net). The manager sends 3 entries
// every 2 frames, so every entry comes round at least once in this time.
static void memberExpireDirectory() {
  if (s_role != Role::Member) return;
  int active = 0;
  for (auto& e : s_dir) if (e.active) active++;
  uint32_t cycleMs = (uint32_t)(2 * ((active + 2) / 3) * (int64_t)currentN() * SLOT_US / 1000);
  uint32_t limit = 4 * cycleMs < 90000 ? 90000 : 4 * cycleMs;
  uint32_t now = millis();
  for (auto& e : s_dir) {
    if (!e.active || e.permId == s_permId) continue;
    if (!e.dirMs) { e.dirMs = now; continue; }  // not seen in this net's directory yet: start the clock
    if (now - e.dirMs > limit) e.active = false;
  }
}

static void memberOnFrame() {
  // Pending N change.
  int64_t s = nowSlot();
  portENTER_CRITICAL(&s_mux);
  if (s_sch.nextN && s >= s_sch.nextS0) {
    s_sch.n = s_sch.nextN;
    s_sch.s0 = s_sch.nextS0;
    s_sch.nextN = 0;
  }
  portEXIT_CRITICAL(&s_mux);

  if (s_beaconThisFrame || radio::scouting()) s_missedBeacons = 0;  // scouting: away, the manager isn't gone
  else s_missedBeacons++;
  s_beaconThisFrame = false;
  memberExpireDirectory();

  int rank = myDeputyRank();
  if (s_idPauseUntilMs && (int32_t)(millis() - s_idPauseUntilMs) < 0) {
    s_missedBeacons = 0;  // the manager is sending its station ID, not gone
    return;
  }
  s_idPauseUntilMs = 0;
  if (s_role == Role::Member && rank && s_missedBeacons >= MISSED_PER_DEPUTY * rank) {
    terminal::printAsync("* No beacon for %lu frames, deputy %d taking over as manager",
                         (unsigned long)s_missedBeacons, rank);
    uint32_t prev = s_mgrId;
    becomeManager(true);
    s_takeoverFrom = prev;
    return;
  }
  if (s_missedBeacons >= MISSED_GIVE_UP) {
    terminal::printAsync("* Lost the net manager, listening again");
    startListening();
    return;
  }
  if (s_role == Role::Joining && s_haveMap && !s_nameRejected && s_frameCount >= s_joinNextFrame) {
    sendJoin();
    s_joinNextFrame = s_frameCount + 2 + random(0, 4);  // wait for ack, then random backoff
  }
}

static void onBeacon(uint8_t src, const uint8_t* p, size_t plen, int64_t slot) {
  if (plen < B_LEN) return;
  uint32_t mgrId = get32(p + B_MGRID);

  if (s_role == Role::Manager) {
    if (mgrId == s_permId) return;
    // Fixed frequency: a manager whose beacon says the net has moved off the home
    // channel runs the real net. A manager still on the home channel (a node that
    // missed a move and started over) yields to it whatever the IDs, and the moved
    // manager ignores the home one: otherwise the net could split in two.
    if (fixedFreqMode() && plen >= B_LEN4 && p[B_FXMAGIC] == FX_MAGIC) {
      uint8_t home = fixedHome();
      bool theyMoved = p[B_FXCUR] != home;
      bool weMoved = s_fx.cur != home && s_fx.cur != FX_NONE;
      if (theyMoved && !weMoved) {
        terminal::printAsync("* Heard manager %08lX on a moved net, joining it", (unsigned long)mgrId);
        startListening();
        return;
      }
      if (weMoved && !theyMoved) return;  // the home-channel manager will yield
    }
    if (mgrId < s_permId) {
      if (mgrId == s_takeoverFrom) {
        // The manager we replaced was only out of earshot (fading, a lossy link):
        // hand the net back and stay a member with our address.
        terminal::printAsync("* Manager %08lX is back, returning to member", (unsigned long)mgrId);
        portENTER_CRITICAL(&s_mux);
        s_sch.manager = false;
        s_sch.skipBeacon = false;
        portEXIT_CRITICAL(&s_mux);
        s_mgrId = mgrId;
        s_mgrAddr = src;
        s_takeoverFrom = 0;
        s_missedBeacons = 0;
        setRole(Role::Member);
        // fall through: take this beacon's schedule and map as a member
      } else {
        // Step down only after a second beacon from it within 30 s, a whole number
        // of its frames after the first. A manager on other time (another
        // schedule) is heard only now and then, by chance, at random slots, and
        // stepping down for it would only leave us without a net.
        struct Heard { uint32_t id, ms; int64_t slot; };
        static Heard heard[4] = {};
        uint32_t now = millis();
        uint16_t ln = get16(p + B_N);
        Heard* h = nullptr;
        for (auto& x : heard)
          if (x.id == mgrId) h = &x;
        bool again = h && h->ms && (int32_t)(now - h->ms) < 30000 && slot >= 0 && h->slot >= 0 && ln >= 2 &&
                     (slot - h->slot) % ln == 0;
        if (!again) {
          if (!h) {  // the oldest entry
            h = &heard[0];
            for (auto& x : heard)
              if (!x.ms || (int32_t)(x.ms - h->ms) < 0) h = &x;
          }
          bool fresh = !h->ms || h->id != mgrId || (int32_t)(now - h->ms) >= 30000;
          *h = {mgrId, now ? now : 1, slot};
          if (fresh)
            terminal::printAsync("* Heard manager %08lX (lower ID) once, stepping down if heard again in step", (unsigned long)mgrId);
          return;
        }
        for (auto& x : heard) x = {};
        terminal::printAsync("* Heard manager %08lX with a lower ID, stepping down", (unsigned long)mgrId);
        startListening();
        return;
      }
    } else {
      return;  // the other manager steps down
    }
  }

  int64_t ref = slot >= 0 ? slot : nowSlot();
  uint16_t n = get16(p + B_N);
  uint16_t nextN = get16(p + B_NEXTN);
  // The slot map and its users index owner[256] by position: never accept more.
  if (n < 2 || n > N_MAX || (nextN && (nextN < 2 || nextN > N_MAX))) return;

  // Once we follow a manager, ignore other managers while ours is still heard,
  // unless the other one has a lower ID (it wins, and ours will step down).
  bool newMgr = s_mgrId && mgrId != s_mgrId && (s_role == Role::Member || s_role == Role::Joining);
  if (newMgr && mgrId > s_mgrId && s_missedBeacons < MISSED_PER_DEPUTY) return;
  if (newMgr) {
    bool deputy = false;  // a deputy taking over keeps the old map: no rejoin
    for (int k = 0; k < 3; k++)
      if (s_deputies[k] == src && src != ADDR_NONE) deputy = true;
    if (!deputy) {
      terminal::printAsync("* Following net manager %08lX now, rejoining", (unsigned long)mgrId);
      portENTER_CRITICAL(&s_mux);
      s_sch.myAddr = ADDR_NONE;
      memset(s_sch.owner, OWNER_FREE, sizeof(s_sch.owner));
      portEXIT_CRITICAL(&s_mux);
      s_haveMap = false;
      s_pendChunks = 0;
      s_mapVer = 0;
      setRole(Role::Joining);
      s_joinNextFrame = s_frameCount;
      s_nameRejected = false;
    }
  }
  portENTER_CRITICAL(&s_mux);
  s_sch.active = true;
  s_sch.manager = false;
  s_sch.n = n;
  s_sch.s0 = fromLow32(get32(p + B_S0), ref);
  s_sch.nextN = nextN;
  s_sch.nextS0 = fromLow32(get32(p + B_NEXTS0), ref);
  portEXIT_CRITICAL(&s_mux);

  s_mgrId = mgrId;
  s_mgrAddr = src;
  memcpy(s_deputies, p + B_DEP, 3);
  if (p[B_FLAGS] & FLAG_ID_PAUSE) s_idPauseUntilMs = (millis() + ID_PAUSE_MS) | 1;
  // Fixed frequency: the net's channel and any move announced.
  if (fixedFreqMode()) {
    if (plen >= B_LEN4 && p[B_FXMAGIC] == FX_MAGIC && p[B_FXCUR] < fixedChannelCount()) {
      uint8_t nx = p[B_FXNEXT] < fixedChannelCount() ? p[B_FXNEXT] : FX_NONE;
      int64_t at = fromLow32(get32(p + B_FXAT), ref);
      portENTER_CRITICAL(&s_mux);
      bool already = s_fx.next == FX_NONE && nx != FX_NONE && s_fx.cur == nx;  // switched already
      bool news = nx != FX_NONE && s_fx.next != nx;
      if (!already) {
        s_fx.cur = p[B_FXCUR];
        s_fx.next = nx;
        s_fx.at = at;
      }
      portEXIT_CRITICAL(&s_mux);
      if (news && !already)
        terminal::printAsync("* Manager moves the net to %.3f MHz at slot %lld", radio::channelMHz(nx), (long long)at);
    }
  } else if (plen >= B_LEN3 && p[B_HSVER]) {
    if (p[B_HSVER] != s_hsVer) {
      uint32_t from32 = get32(p + B_HSFROM);
      if (p[B_HSVER] != s_hsRxVer || from32 != s_hsRxFrom) {  // a new set: start collecting
        s_hsRxVer = p[B_HSVER];
        s_hsRxFrom = from32;
        s_hsRxGot = 0;
      }
      int part = (p[B_FLAGS] & FLAG_HS_PART) >> 1;
      memcpy(s_hsRxMask + 4 * part, p + B_HSMASK, 4);
      s_hsRxGot |= (uint8_t)(1 << part);
      int64_t from = fromLow32(from32, ref);
      if (s_hsRxGot == 0x0F && hopseq::setSkip(s_hsRxMask, from, nowSlot(), !orthMode())) {
        s_hsVer = p[B_HSVER];
        memcpy(s_hsMask, s_hsRxMask, 16);
        s_hsFrom = from;
        int k = hopseq::skipCount(s_hsMask);
        terminal::printAsync("* Hop set v%u from the manager: %d channel%s skipped", s_hsVer, k, k == 1 ? "" : "s");
      }
    }
  } else if (s_hsVer) {
    hopSetClear();  // manager without a hop set (older firmware, or a new manager)
  }
  // Grant of this frame's free positions (only when we know which frame it is).
  if (plen >= B_LEN2 && slot >= 0 && p[B_GRANT] != ADDR_NONE) {
    portENTER_CRITICAL(&s_mux);
    if (positionLocked(slot) == 0) {
      s_sch.grantFrame = slot;
      s_sch.grantAddr = p[B_GRANT];
    }
    portEXIT_CRITICAL(&s_mux);
  }
  s_beaconThisFrame = true;
  s_missedBeacons = 0;

  // Slot map chunks.
  uint8_t ver = p[B_VER], idx = p[B_CHUNK], cnt = p[B_CHUNKS];
  if (cnt == 0 || idx >= cnt) cnt = 1, idx = 0;
  if (ver != s_pendVer || cnt != s_pendChunks) {
    s_pendVer = ver;
    s_pendChunks = cnt;
    memset(s_pendGot, 0, sizeof(s_pendGot));
    memset(s_pendOwner, OWNER_FREE, sizeof(s_pendOwner));
  }
  for (int i = 0; i < ENTRIES_PER_CHUNK; i++) {
    const uint8_t* e = p + B_ENTRIES + 3 * i;
    if (e[0] == OWNER_FREE) continue;
    for (int k = 0; k < e[2] && e[1] + k < 256; k++) s_pendOwner[e[1] + k] = e[0];
  }
  s_pendGot[idx / 8] |= 1 << (idx % 8);
  bool complete = true;
  for (int i = 0; i < cnt; i++)
    if (!(s_pendGot[i / 8] & (1 << (i % 8)))) complete = false;
  if (complete && (!s_haveMap || s_mapVer != ver)) {
    portENTER_CRITICAL(&s_mux);
    memcpy(s_sch.owner, s_pendOwner, sizeof(s_sch.owner));
    portEXIT_CRITICAL(&s_mux);
    s_mapVer = ver;
    s_haveMap = true;
    // Dropped from the map while we thought we were a member?
    if (s_role == Role::Member) {
      bool mine = false;
      for (int q = 1; q < 256; q++)
        if (s_pendOwner[q] == s_sch.myAddr) mine = true;
      if (!mine) {
        terminal::printAsync("* My slot was taken back by the manager, rejoining");
        portENTER_CRITICAL(&s_mux);
        s_sch.myAddr = ADDR_NONE;
        portEXIT_CRITICAL(&s_mux);
        setRole(Role::Joining);
        s_joinNextFrame = s_frameCount;
      }
    }
  }

  // Join ack.
  uint8_t ackAddr = p[B_ACKADDR];
  if (ackAddr != ADDR_NONE && get32(p + B_ACKID) == s_permId && s_role == Role::Joining) {
    if (ackAddr == 0) {
      if (!s_nameRejected)
        terminal::printAsync("! The name %s is already used on this net. Pick another with: set name <name>",
                             g_settings.name);
      s_nameRejected = true;
    } else {
      portENTER_CRITICAL(&s_mux);
      s_sch.myAddr = ackAddr;
      portEXIT_CRITICAL(&s_mux);
      dirUpsert(s_permId, ackAddr, g_settings.name);
      setRole(Role::Member);
    }
  }

  if (s_role == Role::Listen) {
    setRole(Role::Joining);
    s_joinNextFrame = s_frameCount;
    s_nameRejected = false;
  }
}

// ---------------------------------------------------------------------------
// Public

void begin() {
  uint64_t mac = ESP.getEfuseMac();
  s_permId = (uint32_t)(mac >> 16) ^ (uint32_t)mac;  // fold all 48 bits into 32
  if (!s_permId) s_permId = 1;
  if (!g_settings.name[0]) snprintf(g_settings.name, sizeof(g_settings.name), "N-%04X", (unsigned)(s_permId & 0xFFFF));
  memset(&s_sch, 0, sizeof(s_sch));
  memset(s_sch.owner, OWNER_FREE, sizeof(s_sch.owner));
  memset(s_dir, 0, sizeof(s_dir));
  s_role = Role::Off;
  s_mgrId = 0;
  s_sch.myAddr = ADDR_NONE;
  s_sch.schedSlot = -1;
  s_sch.grantFrame = -1;
  s_sch.grantAddr = ADDR_NONE;
  for (auto& r : s_reqs) r = {ADDR_NONE, 0};
}

void nameChanged() {
  if (s_role == Role::Manager) {
    // Rename in place: the directory goes out with the new name, nobody rejoins.
    dirUpsert(s_permId, s_sch.myAddr, g_settings.name);
  } else if (s_role == Role::Member || s_role == Role::Joining) {
    restart();  // rejoin so the manager checks the new name for duplicates
  }
  s_nameRejected = false;
}

void restart() {
  s_role = Role::Off;  // loop() picks the right state again
  resetSchedule();
}

void loop() {
  bool slotted = g_settings.hop && g_settings.timeMode != TimeMode::Local && timebase::synced();
  bool fixed = fixedFreqMode();
  // Fixed frequency: no hop set; outside a managed net the channel is the home one.
  if (fixed && s_hsVer) hopSetClear();
  if (fixed && (!slotted || g_settings.netMode == NetMode::Static) && (s_fx.cur != fixedHome() || s_fx.next != FX_NONE))
    fxReset();
  if (!slotted) {
    if (s_role != Role::Off) {
      resetSchedule();
      setRole(Role::Off);
    }
    return;
  }
  if (fixed) fxCommit();
  if (g_settings.netMode == NetMode::Static) {
    if (s_role != Role::Static) {
      portENTER_CRITICAL(&s_mux);
      s_sch.staticMode = true;
      s_sch.active = true;
      s_sch.n = g_settings.slots;
      s_sch.s0 = 0;
      s_sch.nextN = 0;
      s_sch.myAddr = g_settings.nodeId;
      portEXIT_CRITICAL(&s_mux);
      setRole(Role::Static);
    }
    if (!fixed) staticApplyBlocks();
    return;
  }
  if (s_role == Role::Static || s_role == Role::Off) {
    portENTER_CRITICAL(&s_mux);
    s_sch.staticMode = false;
    portEXIT_CRITICAL(&s_mux);
    startListening();
  }

  if (s_role == Role::Listen) {
    uint32_t now = millis();
    if ((int32_t)(now - s_listenUntilMs) >= 0) {
      if (!s_claimAtMs) {
        // Random 1-5 frames (of 8 slots) so two nodes starting together don't both claim.
        s_claimAtMs = now + (uint32_t)random(1, 6) * 8 * (SLOT_US / 1000);
      } else if ((int32_t)(now - s_claimAtMs) >= 0) {
        terminal::printAsync("* No net manager heard, starting the net as manager");
        becomeManager(false);
      }
    }
    return;
  }

  // Frame boundaries.
  int64_t s = nowSlot();
  portENTER_CRITICAL(&s_mux);
  int pos = positionLocked(s);
  portEXIT_CRITICAL(&s_mux);
  if (pos < 0) return;
  int64_t frame = s - pos;  // absolute slot where this frame started
  if (frame != s_lastFrame) {
    s_lastFrame = frame;
    s_frameCount++;
    if (s_role == Role::Manager) managerOnFrame();
    else memberOnFrame();
  }
}

void onPacket(uint8_t type, uint8_t src, const uint8_t* p, size_t plen, int64_t slot, float rssi) {
  (void)rssi;
  if (s_role == Role::Static || s_role == Role::Off) return;
  switch (type) {
    case PKT_CHRPT:  // a member's channel survey (fixed frequency)
      if (s_role == Role::Manager && fixedFreqMode()) {
        uint32_t now = millis();
        for (size_t k = 0; k + 2 <= plen; k += 2) {
          uint8_t c = p[k], pct = p[k + 1] > 100 ? 100 : p[k + 1];
          if (c >= fixedChannelCount()) continue;
          ChanReport& r = s_fxRpt[c];
          if (!r.ms || now - r.ms >= FX_REPORT_KEEP_MS) {  // new window: worst report in the next 5 min
            r.pct = pct;
            r.ms = now ? now : 1;
          } else if (pct > r.pct) {
            r.pct = pct;
          }
        }
      }
      break;
    case PKT_NET:
      onBeacon(src, p, plen, slot);
      break;
    case PKT_JOIN:
      if (s_role == Role::Manager && plen >= 12) {
        char name[9];
        memcpy(name, p + 4, 8);
        name[8] = 0;
        managerAllocate(get32(p), name);
      }
      break;
    case PKT_DIR:
      // Only our own manager's directory counts. A manager ignores other
      // managers' directories (their addresses would clash with ours).
      if (s_role == Role::Manager || src != s_mgrAddr) break;
      for (size_t k = 0; k + 13 <= plen; k += 13) {
        char name[9];
        memcpy(name, p + k + 5, 8);
        name[8] = 0;
        if (get32(p + k) == s_permId) continue;
        DirEntry* e = dirUpsert(get32(p + k), p[k + 4], name);
        if (e) e->dirMs = millis() ? millis() : 1;
      }
      break;
    default:
      break;
  }
  if (src != ADDR_NONE) {
    DirEntry* e = dirByAddr(src);
    if (e) {
      e->lastHeardMs = millis();
      e->lastHeardFrame = s_frameCount;
    }
  }
}

void noteMoreToSend(uint8_t addr, int fragmentsLeft) {
  if (s_role != Role::Manager || addr == ADDR_NONE) return;
  if (fragmentsLeft <= 0) {  // last fragment heard: free positions go back to JOIN/DIRECTORY
    for (auto& r : s_reqs)
      if (r.addr == addr) r = {ADDR_NONE, 0};
    return;
  }
  // Grant for the next frames; every fragment heard with more to come renews it.
  uint32_t until = s_frameCount + 1 + (uint32_t)(addr == s_sch.myAddr ? fragmentsLeft : 1);
  int slot = -1;
  for (int k = 0; k < 4; k++)
    if (s_reqs[k].addr == addr) slot = k;
  for (int k = 0; k < 4 && slot < 0; k++)
    if (s_reqs[k].addr == ADDR_NONE || !s_reqs[k].untilFrame || (int32_t)(s_reqs[k].untilFrame - s_frameCount) < 0) slot = k;
  if (slot < 0) return;  // four long texts at once: this one waits for its own slots
  s_reqs[slot].addr = addr;
  s_reqs[slot].untilFrame = until;
}

SlotUse planSlot(int64_t s, uint8_t* buf, size_t max, size_t& len) {
  SlotUse use = SlotUse::None;
  len = 0;
  portENTER_CRITICAL(&s_mux);
  if (s_sch.active) {
    if (s_sch.staticMode) {
      if (s % s_sch.n == s_sch.myAddr) use = SlotUse::Own;
    } else {
      int pos = positionLocked(s);
      if (pos == 0) {
        if (s_sch.manager && !s_sch.skipBeacon && s_sch.beaconLen && s_sch.beaconLen <= max) {
          memcpy(buf, s_sch.beacon, s_sch.beaconLen);
          len = s_sch.beaconLen;
          use = SlotUse::Beacon;
          // The grant in the beacon actually sent is the one that counts.
          if (len >= (size_t)(PKT_HEADER_LEN + B_LEN2) && buf[PKT_HEADER_LEN + B_GRANT] != ADDR_NONE) {
            s_sch.grantFrame = s;
            s_sch.grantAddr = buf[PKT_HEADER_LEN + B_GRANT];
          }
        }
      } else if (pos > 0 && s_sch.myAddr != ADDR_NONE && s_sch.owner[pos] == s_sch.myAddr) {
        use = SlotUse::Own;
      } else if (pos > 0 && s_sch.owner[pos] == OWNER_FREE && s_sch.grantFrame == s - pos) {
        // A free position in a granted frame: ours if we hold the grant;
        // nobody else uses it (JOIN and DIRECTORY wait for another frame).
        if (s_sch.myAddr != ADDR_NONE && s_sch.grantAddr == s_sch.myAddr) use = SlotUse::Borrowed;
        if (s_sch.schedLen && s_sch.schedSlot == s) s_sch.schedLen = 0;
      }
    }
  }
  if (use == SlotUse::None && s_sch.schedLen && s_sch.schedSlot == s && s_sch.schedLen <= max) {
    memcpy(buf, s_sch.sched, s_sch.schedLen);
    len = s_sch.schedLen;
    s_sch.schedLen = 0;
    use = SlotUse::Scheduled;
  }
  portEXIT_CRITICAL(&s_mux);
  return use;
}

size_t managerOwnSlotBeacon(int64_t s, uint8_t* buf, size_t max) {
  size_t len = 0;
  portENTER_CRITICAL(&s_mux);
  if (s_sch.active && s_sch.manager && !s_sch.staticMode && s_sch.beaconLen && s_sch.beaconLen <= max && s_sch.n) {
    int pos = positionLocked(s);
    int64_t frame = s - pos;
    if (pos > 0 && ((frame / s_sch.n) & 1) == 0) {
      memcpy(buf, s_sch.beacon, s_sch.beaconLen);
      len = s_sch.beaconLen;
    }
  }
  portEXIT_CRITICAL(&s_mux);
  return len;
}

bool beaconAnnouncesId(const uint8_t* pkt, size_t len) {
  return len >= (size_t)(PKT_HEADER_LEN + B_LEN) && (pkt[0] & 0x3F) == PKT_NET &&
         (pkt[PKT_HEADER_LEN + B_FLAGS] & FLAG_ID_PAUSE);
}

Role role() { return s_role; }
int memberCount() {
  int n = 0;
  for (auto& e : s_dir)
    if (e.active && e.permId && e.permId != s_permId) n++;
  return n;
}

const char* roleName(Role r) {
  switch (r) {
    case Role::Off: return "off (not slotted)";
    case Role::Static: return "static slots";
    case Role::Listen: return "listening for a net manager";
    case Role::Joining: return "joining";
    case Role::Member: return "member";
    case Role::Manager: return "net manager";
  }
  return "?";
}

uint8_t myAddr() {
  if (g_settings.netMode == NetMode::Static || s_role == Role::Off) return g_settings.nodeId;
  return s_sch.myAddr;
}

// Fixed frequency, radio task: the channel for slot s. Newcomers and lost nodes
// wait on the home channel, so the manager's beacon goes there about every 6 s
// (every frame for N >= 42), and 1 time sync slot in 4 goes there too.
uint8_t slotChannel(int64_t s, bool syncSlot) {
  uint8_t home = fixedHome();
  portENTER_CRITICAL(&s_mux);
  uint8_t ch = (s_fx.next != FX_NONE && s >= s_fx.at) ? s_fx.next : s_fx.cur;
  bool active = s_sch.active && !s_sch.staticMode;
  int p = positionLocked(s);
  uint16_t n = s_sch.n ? s_sch.n : 1;
  int64_t s0 = s_sch.s0;
  portEXIT_CRITICAL(&s_mux);
  if (!active) return home;
  if (syncSlot && (s / SYNC_PERIOD) % 4 == 0) return home;
  if (p == 0) {
    int64_t frame = (s - s0) / n;
    int h = 42 / n;
    if (h < 1) h = 1;
    if (frame % h == 0) return home;
  }
  return ch;
}

// Fixed frequency, radio task: may this node listen to another channel in slot
// s? Only in free positions of a managed net (nobody of ours sends there), not
// in a granted frame or a slot we scheduled. A manager does it in 1 of 4 such
// slots so it still hears most JOIN requests.
bool monitorSlot(int64_t s) {
  if (!fixedFreqMode()) return false;
  Role r = s_role;
  if (r != Role::Member && r != Role::Manager) return false;
  if (r == Role::Manager && s % 4) return false;
  portENTER_CRITICAL(&s_mux);
  bool ok = s_sch.active && !s_sch.staticMode && s_sch.schedSlot != s;
  int p = positionLocked(s);
  if (ok) ok = p > 0 && s_sch.owner[p] == OWNER_FREE;
  if (ok && s_sch.grantAddr != ADDR_NONE && s_sch.n && s - p == s_sch.grantFrame) ok = false;
  portEXIT_CRITICAL(&s_mux);
  return ok;
}

uint8_t fixedChannel() {
  portENTER_CRITICAL(&s_mux);
  uint8_t c = s_fx.cur;
  portEXIT_CRITICAL(&s_mux);
  return c;
}

// Member, slot filler: its channel survey for the manager, once a minute.
size_t takeChanReport(uint8_t* buf, size_t max) {
  if (!fixedFreqMode() || s_role != Role::Member || !g_settings.netMove) return 0;
  uint32_t now = millis();
  if (s_fxReportMs && now - s_fxReportMs < FX_REPORT_MS) return 0;
  const radio::ChanStat* cs = radio::channelStats();
  static uint8_t start = 0;
  int cnt = fixedChannelCount();
  uint8_t cur = fixedChannel();
  size_t n = 0;
  auto add = [&](int c) {
    if (n + 2 > max || cs[c].slots < FX_MIN_SLOTS) return;
    buf[n++] = (uint8_t)c;
    buf[n++] = (uint8_t)(100u * cs[c].busy / cs[c].slots);
  };
  add(cur);
  for (int i = 0; i < cnt && n + 2 <= max; i++) {
    int c = (start + i) % cnt;
    if (c != cur) add(c);
  }
  start = (uint8_t)((start + 16) % cnt);
  s_fxReportMs = now ? now : 1;
  return n;
}

void printFixed(Print& out) {
  if (!fixedFreqMode()) return;
  portENTER_CRITICAL(&s_mux);
  FixedState f = s_fx;
  portEXIT_CRITICAL(&s_mux);
  out.printf("Fixed:     TDMA on %.3f MHz (home %.3f), net moves %s, %lu move%s", radio::channelMHz(f.cur),
             radio::channelMHz(fixedHome()), g_settings.netMove ? "on" : "off", (unsigned long)s_fxMoves,
             s_fxMoves == 1 ? "" : "s");
  if (f.next != FX_NONE) out.printf(", moving to %.3f MHz at slot %lld", radio::channelMHz(f.next), (long long)f.at);
  out.print("\r\n");
  if (s_role != Role::Manager) return;
  out.print("           busy %:");
  int shown = 0;
  for (int c = 0; c < fixedChannelCount() && shown < 16; c++) {
    int pct = fxBusyPct(c);
    if (pct < 0 && c != f.cur) continue;
    out.printf(" %.1f=%s%d%s", radio::channelMHz((uint8_t)c), c == f.cur ? "[" : "", pct, c == f.cur ? "]" : "");
    shown++;
  }
  out.print(shown ? "\r\n" : " (no samples yet)\r\n");
}

uint16_t currentN() { return s_sch.active ? s_sch.n : g_settings.slots; }
int64_t currentS0() { return s_sch.s0; }

int position(int64_t s) {
  portENTER_CRITICAL(&s_mux);
  int p = s_sch.staticMode ? (int)(s % s_sch.n) : positionLocked(s);
  portEXIT_CRITICAL(&s_mux);
  return p;
}

uint32_t permId() { return s_permId; }

// Call signs heard from other nodes in static mode (no directory there).
static char s_heardCall[256][9];

void noteCall(uint8_t addr, const uint8_t* call8) {
  if (addr == ADDR_NONE) return;
  char c[9];
  memcpy(c, call8, 8);
  c[8] = 0;
  for (int i = 0; c[i]; i++)
    if (c[i] < 33 || c[i] > 126) return;  // not a call sign (older firmware's filler)
  if (!c[0]) return;
  strlcpy(s_heardCall[addr], c, sizeof(s_heardCall[addr]));
}

const char* nameFor(uint8_t addr) {
  DirEntry* e = dirByAddr(addr);
  if (e && e->name[0]) return e->name;
  return s_heardCall[addr][0] ? s_heardCall[addr] : nullptr;
}

const char* nodeLabel(uint8_t addr) {
  static char buf[4][12];
  static uint8_t k = 0;
  char* b = buf[k++ & 3];
  uint8_t me = myAddr();
  const char* n = (addr != ADDR_NONE && addr == me) ? g_settings.name : nameFor(addr);
  if (n && n[0]) strlcpy(b, n, sizeof(buf[0]));
  else if (addr == ADDR_NONE) strlcpy(b, "id ?", sizeof(buf[0]));
  else snprintf(b, sizeof(buf[0]), "id %u", addr);
  return b;
}

void printHopSet(Print& out) {
  int k = hopseq::skipCount(s_hsMask);
  if (!s_hsVer || !k) {
    out.printf("Hop set:   all 127 channels%s\r\n",
               g_settings.hopAdapt ? (s_role == Role::Manager ? " (adaptive: none busy enough to skip)" : "") : " (adaptive off)");
    return;
  }
  out.printf("Hop set:   v%u, %d channels skipped from slot %lld%s:", s_hsVer, k, (long long)s_hsFrom,
             orthMode() ? " (hop-code numbers, before the net offset; those slots stay silent)" : "");
  for (int c = 0; c < 127; c++)
    if ((s_hsMask[c >> 3] >> (c & 7)) & 1) out.printf(" %d", c);
  out.print("\r\n");
  if (s_role == Role::Member || s_role == Role::Joining)
    out.print("           (set by the manager; this node's own set block applies only if it becomes manager)\r\n");
}

void printStatus(Print& out) {
  out.printf("Net role:  %s, mode %s, ID %08lX, call %s\r\n", roleName(s_role),
             g_settings.netMode == NetMode::Static ? "static" : "managed", (unsigned long)s_permId, g_settings.name);
  if (s_role == Role::Member || s_role == Role::Manager || s_role == Role::Joining) {
    out.printf("           address %u, N=%u, S0=%lld", s_sch.myAddr == ADDR_NONE ? 0 : s_sch.myAddr, s_sch.n,
               (long long)s_sch.s0);
    if (s_sch.nextN) out.printf(", N -> %u at slot %lld", s_sch.nextN, (long long)s_sch.nextS0);
    out.print("\r\n           my positions:");
    for (int p = 1; p < s_sch.n; p++)
      if (s_sch.owner[p] == s_sch.myAddr && s_sch.myAddr != ADDR_NONE) out.printf(" %d", p);
    out.printf("  map v%u", s_mapVer);
    out.print("  deputies:");
    for (int k = 0; k < 3; k++)
      if (s_deputies[k] != ADDR_NONE) out.printf(" %u", s_deputies[k]);
    if (s_role != Role::Manager) out.printf("  missed beacons %lu", (unsigned long)s_missedBeacons);
    out.print("\r\n");
    printHopSet(out);
  }
}

void forEachName(void (*fn)(const char* name, void* ctx), void* ctx) {
  fn(g_settings.name, ctx);
  for (auto& e : s_dir)
    if (e.permId && e.active && e.permId != s_permId && e.name[0]) fn(e.name, ctx);
  if (s_role == Role::Static)
    for (int a = 0; a < 256; a++)
      if (s_heardCall[a][0] && a != myAddr() && strcasecmp(s_heardCall[a], g_settings.name)) fn(s_heardCall[a], ctx);
}

void printWho(Print& out) {
  out.print("name      addr  slot  role      heard(s ago)  ID        distance\r\n");
  int shown = 0;
  for (auto& e : s_dir) {
    if (!e.permId || !e.active) continue;
    int slotPos = -1;
    for (int p = 1; p < s_sch.n; p++)
      if (s_sch.owner[p] == e.addr) { slotPos = p; break; }
    const char* role = "";
    if (e.permId == s_mgrId || (s_role == Role::Manager && e.permId == s_permId)) role = "manager";
    for (int k = 0; k < 3; k++)
      if (s_deputies[k] == e.addr) role = k == 0 ? "deputy1" : k == 1 ? "deputy2" : "deputy3";
    out.printf("%-8s  %4u  %4d  %-8s  %12lu  %08lX  %s\r\n", e.name, e.addr, slotPos, role,
               (unsigned long)((millis() - e.lastHeardMs) / 1000), (unsigned long)e.permId,
               e.permId == s_permId ? "(me)" : pos::distanceLabel(e.addr));
    shown++;
  }
  if (!shown) out.print("(directory empty)\r\n");
}

}  // namespace net
