// Host simulation of the net manager: several nodes share a perfect channel
// (one transmitter per slot is heard by everyone else, two or more collide; half duplex).
// Build and run from this folder:
//   for f in node_*.cpp sim_main.cpp ../../../src/packet.cpp; do g++ -std=gnu++17 -I. -I../../../include -c $f; done
//   g++ *.o -o sim && ./sim        (SIM_QUIET=1 for results only, SIM_SEED=n for other random runs)
#include "Arduino.h"
#include "simapi.h"
#include "../../../src/packet.h"
#include "../../../src/settings.h"
#include "../../../src/timebase.h"
#include <vector>
#include <set>
#include <map>

#include "../../../src/radio.h"
namespace radio { extern ChanStat s_noStats[127]; }

int64_t g_simTimeUs = 0;
bool g_simVerbose = true;
uint32_t millis() { return (uint32_t)(g_simTimeUs / 1000); }
long random(long a, long b) { return a + rand() % (b - a); }

// Shared stand-ins for modules not under test.
uint8_t netTag() { return 0x5A; }
const char* timeModeName(TimeMode) { return "gps"; }
namespace timebase {
int64_t localUs() { return g_simTimeUs; }
int64_t nowUs() { return g_simTimeUs; }
int64_t toNetwork(int64_t l) { return l; }
bool synced() { return true; }
}  // namespace timebase

#define X(n) extern NodeApi api_##n;
X(A) X(B) X(C) X(D) X(E) X(F) X(G) X(H) X(I) X(J) X(K) X(L)
#undef X
static NodeApi* apis[] = {&api_A, &api_B, &api_C, &api_D, &api_E, &api_F,
                          &api_G, &api_H, &api_I, &api_J, &api_K, &api_L};
static const char* names[] = {"Alpha", "Bravo", "Charlie", "Delta", "Echo", "Fox",
                              "Golf", "Hotel", "India", "Juliet", "Kilo", "Bravo"};
static const int NN = 12;
static bool alive[NN];
static int group[NN];  // nodes only hear others in the same group
static const int64_t T = SLOT_US;
static int fails = 0;
static uint32_t collisions = 0;
static int lossPct = 0;  // random packet loss per receiver
// Long-text model (app.cpp/msg.cpp): fragments left to send per node.
static int fragsLeft[NN], fragsTotal[NN];
static uint32_t borrowedTx[NN], borrowedWrong = 0;

#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)
enum { OFF, STATIC, LISTEN, JOINING, MEMBER, MANAGER };

// Scenario times are written for 120 ms slots; scale them so each phase gets the same
// number of slots whatever SLOT_US is.
static void runUntil(double sec) {
  int64_t end = (int64_t)(sec * 1e6 * (T / 120000.0));
  while (g_simTimeUs < end) {
    int64_t s = g_simTimeUs / T;
    // slot start (+1 ms): every node runs its main loop, then plans the slot
    g_simTimeUs = s * T + 1000;
    for (int i = 0; i < NN; i++) if (alive[i]) apis[i]->loop();
    uint8_t buf[NN][PKT_MAX_LEN];
    size_t len[NN];
    int ch[NN];
    std::vector<int> tx;
    for (int i = 0; i < NN; i++) {
      if (!alive[i]) continue;
      ch[i] = apis[i]->chan(s);
      int use = apis[i]->plan(s, buf[i], len[i]);
      if (use == 4 && !fragsLeft[i]) { borrowedWrong++; use = 0; }  // granted but nothing to send
      if ((use == 1 || use == 4) && fragsLeft[i]) {  // next text fragment (own or granted slot)
        int idx = fragsTotal[i] - fragsLeft[i]--;
        PktHeader h = {PKT_TEXT, 0x5A, apis[i]->addr(), (uint8_t)((idx << 4) | fragsTotal[i]), 77};
        uint8_t txt[PKT_TEXT_MAX];
        memset(txt, 'a' + idx, sizeof(txt));
        len[i] = pktEncode(h, txt, sizeof(txt), buf[i], PKT_MAX_LEN);
        if (use == 4) borrowedTx[i]++;
        use = 1;
      } else if (use == 1) {  // own slot: manager's beacon copy (app.cpp), else a keepalive-sized packet
        len[i] = apis[i]->ownBeacon(s, buf[i]);
        if (!len[i]) {
          PktHeader h = {PKT_ALIVE, 0x5A, apis[i]->addr(), 0, 0};
          len[i] = pktEncode(h, nullptr, 0, buf[i], PKT_MAX_LEN);
        }
      }
      if (use != 0 && len[i] > 0) tx.push_back(i);
    }
    // delivery at ~100 ms into the slot
    g_simTimeUs = s * T + 100000;
    for (int r = 0; r < NN; r++) {
      if (!alive[r]) continue;
      bool txing = false;  // half duplex: a transmitter hears nothing in its own slot
      for (int t : tx) if (t == r) txing = true;
      if (txing) continue;
      int heard = -1, count = 0;
      for (int t : tx) if (t != r && group[t] == group[r] && ch[t] == ch[r]) { heard = t; count++; }
      if (count > 1) { collisions++; continue; }
      if (count == 1 && lossPct && rand() % 100 < lossPct) continue;
      if (count == 1) {
        PktHeader h; const uint8_t* p; size_t pl;
        if (pktDecode(buf[heard], len[heard], h, p, pl)) {
          apis[r]->rx(h.type, h.src, p, pl, s);
          uint8_t cnt = h.flags & 0x0F, idx = h.flags >> 4;  // app.cpp: grant request
          if (h.type == PKT_TEXT && cnt > 1) apis[r]->more(h.src, cnt - 1 - idx);
        }
      }
    }
    for (int i = 0; i < NN; i++) if (alive[i]) apis[i]->loop();
    g_simTimeUs = (s + 1) * T;
  }
}

// expectMgr = -1: any one node may be manager, but exactly one.
static int checkNet(const char* when, std::vector<int> expectMembers, int expectMgr) {
  int64_t s = g_simTimeUs / T;
  std::set<int> addrs, poss;
  int mgrs = 0, mgr = -1;
  for (int i : expectMembers) if (apis[i]->role() == MANAGER) { mgrs++; mgr = i; }
  CHECK(mgrs == 1, "%s: %d managers", when, mgrs);
  if (expectMgr >= 0) CHECK(mgr == expectMgr, "%s: manager is %s, expected %s", when, mgr >= 0 ? names[mgr] : "none", names[expectMgr]);
  for (int i : expectMembers) {
    int role = apis[i]->role();
    if (i != mgr) CHECK(role == MEMBER, "%s: %s should be member, role %d", when, names[i], role);
    uint8_t a = apis[i]->addr();
    CHECK(a != 0xFF && !addrs.count(a), "%s: %s bad/duplicate address %u", when, names[i], a);
    addrs.insert(a);
  }
  printf("  %-16s t=%6.1fs mgr=%s N=%u, addresses:", when, g_simTimeUs / 1e6, mgr >= 0 ? names[mgr] : "-",
         mgr >= 0 ? apis[mgr]->n() : 0);
  for (int i : expectMembers) printf(" %s=%u", names[i], apis[i]->addr());
  printf("\n");
  (void)s; (void)poss;
  return mgr;
}

int main() {
  srand(getenv("SIM_SEED") ? atoi(getenv("SIM_SEED")) : 7);
  for (int i = 0; i < NN; i++) {
    apis[i]->init(0x10000000ULL * (i + 1) + 0x1234, names[i], 8);
    alive[i] = false;
    group[i] = 0;
  }
  g_simVerbose = getenv("SIM_QUIET") == nullptr;

  printf("== 1. Four nodes power up, first one starts the net\n");
  alive[0] = true; runUntil(5);
  alive[1] = true; runUntil(10);
  alive[2] = true; alive[3] = true; runUntil(70);
  checkNet("4 nodes", {0, 1, 2, 3}, 0);

  printf("== 2. Seven more join: N must grow from 8 to 16\n");
  for (int i = 4; i < 11; i++) alive[i] = true;
  runUntil(150);
  checkNet("11 nodes", {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10}, 0);
  CHECK(apis[0]->n() >= 16, "N did not grow (N=%u)", apis[0]->n());

  printf("== 3. Duplicate name is refused\n");
  alive[11] = true;  // second "Bravo"
  runUntil(175);
  CHECK(apis[11]->role() == JOINING, "duplicate-name node should stay joining, role %d", apis[11]->role());
  apis[11]->rename("Lima");
  names[11] = "Lima";
  runUntil(205);
  CHECK(apis[11]->role() == MEMBER, "renamed node should join, role %d", apis[11]->role());

  printf("== 4. Manager dies: deputy 1 takes over, nobody rejoins\n");
  uint8_t before[NN];
  for (int i = 0; i < NN; i++) before[i] = apis[i]->addr();
  alive[0] = false;
  runUntil(215);
  int m4 = checkNet("after failover", {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11}, -1);
  for (int i = 1; i < NN; i++) CHECK(apis[i]->addr() == before[i], "%s changed address %u -> %u", names[i], before[i], apis[i]->addr());
  runUntil(260);  // old manager's slot reclaimed after 30 silent frames
  checkNet("after reclaim", {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11}, m4);

  printf("== 5. Two separate nets meet: lower ID manager keeps the role\n");
  // Split off five nodes that don't include the manager.
  std::vector<int> side;
  for (int i = 1; i < NN && side.size() < 5; i++) if (i != m4) side.push_back(i);
  for (int i : side) group[i] = 1;
  runUntil(300);
  int mgr1 = -1;
  for (int i : side) if (apis[i]->role() == MANAGER) mgr1 = i;
  CHECK(mgr1 >= 0, "split group has no manager");
  printf("  split group manager: %s, main manager: %s\n", mgr1 >= 0 ? names[mgr1] : "none", names[m4]);
  int winner = (mgr1 >= 0 && apis[mgr1]->id() < apis[m4]->id()) ? mgr1 : m4;
  for (int i : side) group[i] = 0;  // groups meet again
  runUntil(400);
  checkNet("after merge", {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11}, winner);

  printf("== 6. Deputy misses beacons while the manager is still alive\n");
  {
    std::vector<int> all;
    for (int i = 1; i < NN; i++) all.push_back(i);
    int mgr = checkNet("before", all, -1);
    // The node that joined first after the manager is deputy 1; make every non-manager deaf
    // in turn would be slow, so deafen all members except one listener for ~7 frames.
    for (int i : all) if (i != mgr) group[i] = 3 + i;  // each alone: hears nobody
    runUntil(g_simTimeUs / 1e6 / (T / 120000.0) + 7 * apis[mgr]->n() * 0.12);
    for (int i : all) group[i] = 0;
    runUntil(g_simTimeUs / 1e6 / (T / 120000.0) + 120);
    checkNet("after deaf spell", all, -1);
  }

  printf("== 7. Fresh nodes power up in the same slot (20 trials)\n");
  for (int i = 0; i < NN; i++) alive[i] = false;
  for (int trial = 0; trial < 20; trial++) {
    std::vector<int> grp = {0, 1, 2};
    for (int i : grp) {
      apis[i]->init(0x10000000ULL * (i + 1) + 0x1234 + trial, names[i], 8);
      apis[i]->rename(names[i]);  // back to role Off
      group[i] = 100 + trial;
      alive[i] = true;
    }
    runUntil(g_simTimeUs / 1e6 / (T / 120000.0) + 90);
    char lbl[32];
    snprintf(lbl, sizeof(lbl), "trial %d", trial);
    bool quiet = g_simVerbose;
    checkNet(lbl, grp, -1);
    (void)quiet;
    for (int i : grp) alive[i] = false;
  }

  auto now = [] { return g_simTimeUs / 1e6 / (T / 120000.0); };  // runUntil's time scale
  auto freshNet = [&](std::vector<int> nodes, uint16_t n, int grp) {
    for (int i = 0; i < NN; i++) alive[i] = false;
    for (int i : nodes) {
      apis[i]->init(0x10000000ULL * (i + 1) + 0x9000 + grp, names[i], n);
      apis[i]->rename(names[i]);
      group[i] = grp;
    }
  };

  printf("== 8. Lossy channel (20%% of packets lost at each receiver)\n");
  {
    std::vector<int> nodes = {0, 1, 2, 3, 4, 5, 6, 7};
    freshNet(nodes, 8, 200);
    lossPct = 20;
    alive[0] = true; runUntil(now() + 30);
    for (int i : nodes) alive[i] = true;
    runUntil(now() + 150);
    checkNet("lossy 8 nodes", nodes, -1);
    lossPct = 0;
  }

  printf("== 9. Manager lost while N is growing\n");
  {
    freshNet({0, 1, 2, 3}, 4, 300);
    alive[0] = true; runUntil(now() + 30);
    alive[1] = true; runUntil(now() + 30);
    int mgr = checkNet("N=4 net", {0, 1}, -1);
    // The third node fills the last free slot, so the manager announces N=8;
    // it dies before the change takes effect.
    alive[2] = true;
    for (int k = 0; k < 600 && apis[2]->role() != MEMBER; k++) runUntil(now() + 0.1);
    CHECK(apis[2]->role() == MEMBER, "third node didn't join");
    runUntil(now() + 0.5);
    alive[mgr] = false;
    alive[3] = true;
    std::vector<int> rest;
    for (int i : {0, 1, 2, 3}) if (i != mgr) rest.push_back(i);
    runUntil(now() + 120);
    checkNet("after manager lost", rest, -1);
  }

  printf("== 10. Member returns after its slot was reclaimed\n");
  {
    std::vector<int> nodes = {0, 1, 2, 3, 4};
    freshNet(nodes, 8, 400);
    alive[0] = true; runUntil(now() + 30);
    for (int i : nodes) alive[i] = true;
    runUntil(now() + 60);
    int mgr = checkNet("5 nodes", nodes, -1);
    int gone = mgr == 3 ? 4 : 3;
    alive[gone] = false;
    runUntil(now() + 60);  // > 30 silent frames: slot freed
    alive[gone] = true;
    runUntil(now() + 60);
    checkNet("after return", nodes, -1);
  }

  printf("== 11. Long texts: the manager grants free positions to the sender\n");
  {
    std::vector<int> nodes = {0, 1, 2, 3, 4};
    freshNet(nodes, 16, 500);
    alive[0] = true; runUntil(now() + 30);
    for (int i : nodes) alive[i] = true;
    runUntil(now() + 60);
    int mgr = checkNet("5 nodes N=16", nodes, -1);
    std::vector<int> mem;
    for (int i : nodes) if (i != mgr) mem.push_back(i);
    int snd = mem[0];
    uint32_t col0 = collisions;
    double frame = apis[mgr]->n() * 0.12;
    // A member's 5-fragment text: fragment 1 in its own slot, the rest in granted slots
    // (a frame later when the manager skips that beacon, 1 frame in 8).
    fragsTotal[snd] = fragsLeft[snd] = 5;
    double t0 = now();
    while (fragsLeft[snd] && now() < t0 + 10 * frame) runUntil(now() + 0.12);
    double took = (now() - t0) / frame;
    printf("  member: 5 fragments in %.1f frames, %u in granted slots\n", took, borrowedTx[snd]);
    CHECK(!fragsLeft[snd] && took <= 3.6, "member long text took %.1f frames", took);
    CHECK(borrowedTx[snd] >= 2, "member used only %u granted slots", borrowedTx[snd]);
    // The manager's own long text: it grants itself (msg.cpp asks via noteMoreToSend).
    fragsTotal[mgr] = fragsLeft[mgr] = 5;
    apis[mgr]->more(apis[mgr]->addr(), 4);
    t0 = now();
    while (fragsLeft[mgr] && now() < t0 + 10 * frame) runUntil(now() + 0.12);
    took = (now() - t0) / frame;
    printf("  manager: 5 fragments in %.1f frames, %u in granted slots\n", took, borrowedTx[mgr]);
    CHECK(!fragsLeft[mgr] && took <= 3.6, "manager long text took %.1f frames", took);
    // Two members at once share the grants round robin.
    int a = mem[1], b = mem[2];
    fragsTotal[a] = fragsLeft[a] = 5;
    fragsTotal[b] = fragsLeft[b] = 5;
    t0 = now();
    while ((fragsLeft[a] || fragsLeft[b]) && now() < t0 + 12 * frame) runUntil(now() + 0.12);
    took = (now() - t0) / frame;
    printf("  two members: 10 fragments in %.1f frames\n", took);
    CHECK(!fragsLeft[a] && !fragsLeft[b], "two long texts not finished");
    CHECK(collisions == col0, "%u collisions during long texts", collisions - col0);
    runUntil(now() + 30);
    checkNet("after long texts", nodes, mgr);
  }

  printf("== 12. Fixed frequency: the manager moves a busy net, latecomer and deputy follow\n");
  {
    std::vector<int> nodes = {0, 1, 2, 3, 4};
    freshNet(nodes, 8, 600);
    for (int i : nodes) apis[i]->fixed(3);  // home 433.7 MHz
    for (int c = 0; c < 10; c++) radio::s_noStats[c] = radio::ChanStat{100, c == 7 ? 15u : 0u, 0, -110, -100};
    alive[0] = true; runUntil(now() + 30);
    for (int i = 1; i < 4; i++) alive[i] = true;  // node 4 stays off for now
    runUntil(now() + 60);
    int mgr = checkNet("fixed 4 nodes", {0, 1, 2, 3}, -1);
    for (int i : {0, 1, 2, 3}) CHECK(apis[i]->curCh() == 3, "%s on channel %u before the move", names[i], apis[i]->curCh());
    // 433.7 gets busy: the manager should move everyone to the quietest channel (not 7, 15% busy).
    radio::s_noStats[3].busy = 60;
    runUntil(now() + 90);
    uint8_t to = apis[mgr]->curCh();
    printf("  net moved to channel %u\n", to);
    CHECK(to != 3 && to != 7, "manager on channel %u after 433.7 got busy", to);
    for (int i : {0, 1, 2, 3}) CHECK(apis[i]->curCh() == to, "%s on channel %u, net on %u", names[i], apis[i]->curCh(), to);
    checkNet("after the move", {0, 1, 2, 3}, mgr);
    // A node that starts now only knows the home channel: it must find the net through the home beacon.
    alive[4] = true;
    runUntil(now() + 60);
    checkNet("latecomer joined", nodes, mgr);
    CHECK(apis[4]->curCh() == to, "latecomer on channel %u, net on %u", apis[4]->curCh(), to);
    // The manager dies: a deputy takes over on the new channel, no second net on the home channel.
    alive[mgr] = false;
    std::vector<int> rest;
    for (int i : nodes) if (i != mgr) rest.push_back(i);
    runUntil(now() + 60);
    int m2 = checkNet("deputy took over", rest, -1);
    CHECK(m2 >= 0 && apis[m2]->curCh() == to, "new manager on channel %u", m2 >= 0 ? apis[m2]->curCh() : 255);
    // A member that missed the move (deaf the whole time) gets lost, goes home and comes back.
    int deaf = rest[0] == m2 ? rest[1] : rest[0];
    group[deaf] = 999;
    radio::s_noStats[to].busy = 60;  // force a second move (after the 10 min hold)
    runUntil(now() + 700);
    uint8_t to2 = apis[m2]->curCh();
    printf("  second move to channel %u\n", to2);
    CHECK(to2 != to, "no second move");
    group[deaf] = 600;
    runUntil(now() + 90);
    // The lost member may have started its own net and moved it too (it sees the same
    // busy home channel). Then the two nets merge like any other two nets (lower ID
    // wins), so only ask for one net, everyone on the same channel.
    int m3 = checkNet("lost member back", rest, -1);
    uint8_t to3 = m3 >= 0 ? apis[m3]->curCh() : 255;
    for (int i : rest) CHECK(apis[i]->curCh() == to3, "%s on channel %u, net on %u", names[i], apis[i]->curCh(), to3);
    for (int c = 0; c < 10; c++) radio::s_noStats[c] = radio::ChanStat{};
  }
  printf("granted slots with nothing to send: %u\n", borrowedWrong);

  printf("collisions (two senders in one slot): %u\n", collisions);
  printf("%s\n", fails ? "FAILED" : "ALL PASSED");
  return fails ? 1 : 0;
}

// net.cpp asks whether voice is active (it freezes slot reclaim); no voice in the sim.
namespace voice { bool activeRecently() { return false; } }
// No station ID in the sim (915 band).
namespace radio { bool rfIdWanted() { return false; } }
namespace pos { const char* distanceLabel(uint8_t) { return ""; } }
namespace apc { int8_t nowDbm() { return 2; } }
// Adaptive hop set: channels aren't modelled in the sim, so the survey is empty
// and the mask stays clear.
#include "../../../src/hopseq.h"
#include "../../../src/radio.h"
namespace hopseq {
bool setSkip(const uint8_t*, int64_t, int64_t, bool) { return true; }
int skipCount(const uint8_t m[16]) { int n = 0; for (int c = 0; c < 127; c++) n += (m[c >> 3] >> (c & 7)) & 1; return n; }
}
namespace radio {
ChanStat s_noStats[127];  // scenario 12 fills it in: one survey shared by every node
const ChanStat* channelStats() { return s_noStats; }
void resetChannelStat(uint8_t) {}
bool scouting() { return false; }  // no scouting in the sim (one time base)
float channelMHz(uint8_t c) { return 433.1f + 0.2f * (c % 10); }
}
bool orthMode() { return false; }
