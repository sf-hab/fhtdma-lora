// Host test for the time source choice (timesrc.cpp, time mode auto) on one node:
// start with nothing heard, give way to a better source, take over when it goes
// quiet, GPS lock and the GPS handover. Build and run from this folder:
//   g++ -std=gnu++17 -I tb -I sim -I ../../include -I ../../src test_timesrc.cpp ../../src/timesrc.cpp ../../src/timebase.cpp ../../src/packet.cpp -o tst && ./tst
#include "Arduino.h"
#include "../../src/settings.h"
#include "../../src/timebase.h"
#include "../../src/timesrc.h"
#include "../../src/packet.h"
#include <cstdio>
#include <cstdlib>

int64_t g_localUs = 0;
Settings g_settings;
uint32_t millis() { return (uint32_t)(g_localUs / 1000); }
long random(long a, long b) { return a + rand() % (b - a); }
static int restarts = 0;
namespace net {
uint32_t permId() { return 0x50000000; }
void restart() { restarts++; }
const char* nodeLabel(uint8_t) { return "node"; }
}
namespace terminal {
void printAsync(const char* fmt, ...) {
  va_list a; va_start(a, fmt); vprintf(fmt, a); va_end(a); printf("\n");
}
}

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

static void run(int64_t us) {  // advance time, calling loop every 10 ms
  for (int64_t t = 0; t < us; t += 10000) { g_localUs += 10000; timesrc::loop(); }
}
// A beacon from source (kind, id) whose clock reads `remote` at our local time now.
static void beacon(uint8_t kind, uint32_t id, int64_t remote, int64_t delta = 0) {
  uint8_t p[timesrc::PAYLOAD_LEN] = {0};
  putI64(p, remote);
  p[8] = kind;
  p[9] = (uint8_t)id; p[10] = (uint8_t)(id >> 8); p[11] = (uint8_t)(id >> 16); p[12] = (uint8_t)(id >> 24);
  putI64(p + 13, delta);
  timesrc::onBeacon(7, p, sizeof(p), g_localUs);
}
static void pps(int64_t utc) { timebase::syncFromPps(utc, g_localUs); }

int main() {
  srand(5);
  g_settings.timeMode = TimeMode::Auto;
  g_settings.listenSec = 20;
  g_localUs = 1000000;
  timebase::reset();
  timesrc::begin();

  printf("1. nothing heard: becomes the free-running source\n");
  run(10000000);
  CHECK(!timebase::synced(), "synced before the listen time");
  run(15000000);
  CHECK(timesrc::beaconing() && timebase::synced(), "not the source after 25 s");
  CHECK(timebase::quality() == timebase::Quality::Reference, "quality not reference");

  printf("2. a free-running source with a lower ID: gives way and follows it\n");
  const int64_t OTHER = 777000000;  // the other source's clock minus ours
  beacon(1, 0x10000000, g_localUs + OTHER);
  CHECK(!timesrc::beaconing(), "still beaconing after a better source");
  CHECK(timebase::source() == timebase::Src::Beacon, "not following");
  CHECK(restarts == 1, "no rejoin after the time step (%d)", restarts);
  for (int i = 0; i < 20; i++) { run(3840000); beacon(1, 0x10000000, g_localUs + OTHER); }
  int64_t err = timebase::nowUs() - (g_localUs + OTHER);
  CHECK(err < 100 && err > -100, "following error %lld us", (long long)err);
  CHECK(timebase::quality() == timebase::Quality::Locked, "not locked: %s", timebase::qualityName(timebase::quality()));

  printf("3. a worse source is ignored\n");
  beacon(1, 0x60000000, g_localUs + 5);
  CHECK(timebase::source() == timebase::Src::Beacon && restarts == 1, "switched to a worse source");

  printf("4. the source goes quiet: holds time, then takes over with the same time\n");
  run(30000000);
  CHECK(timebase::synced(), "lost sync during holdover");
  run(15000000);
  CHECK(timesrc::beaconing(), "didn't take over after 45 s");
  err = timebase::nowUs() - (g_localUs + OTHER);
  CHECK(err < 1000 && err > -1000, "time changed at takeover: %lld us", (long long)err);
  CHECK(restarts == 1, "rejoined at takeover");

  printf("5. back to following, then own GPS locks: GPS handover in two own-slot beacons\n");
  beacon(1, 0x10000000, timebase::nowUs());
  CHECK(timebase::source() == timebase::Src::Beacon, "not following again");
  const int64_t UTC = 1765000000LL * 1000000LL - g_localUs;  // UTC minus local
  for (int i = 0; i < 4; i++) { run(1000000); pps(g_localUs + UTC); beacon(1, 0x10000000, timebase::nowUs()); }
  CHECK(timesrc::handoverDue(), "no handover due after GPS lock");
  uint8_t p[timesrc::PAYLOAD_LEN];
  timesrc::buildPayload(p, true);
  CHECK(p[8] == 0, "handover beacon not GPS kind");
  int64_t delta = getI64(p + 13);
  int64_t want = (g_localUs + UTC) - timebase::nowUs();
  CHECK(delta - want < 1000 && delta - want > -1000, "handover offset %lld, want %lld", (long long)delta, (long long)want);
  timesrc::buildPayload(p, true);
  run(20000);
  CHECK(timebase::source() == timebase::Src::Pps, "not on GPS after the handover");
  CHECK(restarts == 2, "no rejoin after the handover (%d)", restarts);
  for (int i = 0; i < 10; i++) { run(1000000); pps(g_localUs + UTC); }
  err = timebase::nowUs() - (g_localUs + UTC);
  CHECK(err < 100 && err > -100, "GPS time error %lld us", (long long)err);
  CHECK(timesrc::beaconing(), "GPS node not beaconing");

  printf("6. a GPS source with a lower ID: stays on own GPS, stops beaconing\n");
  beacon(0, 0x10000000, timebase::nowUs());
  CHECK(!timesrc::beaconing() && timebase::source() == timebase::Src::Pps, "GPS ranking wrong");
  beacon(1, 0x00000001, timebase::nowUs() + 99999);  // a free-running one never wins over GPS
  CHECK(timebase::source() == timebase::Src::Pps && restarts == 2, "followed a free-running source");

  printf("7. GPS gone for good: keeps its time as the free-running source\n");
  run(130000000);
  CHECK(timesrc::beaconing() && timebase::source() == timebase::Src::Self, "not a free-running source after GPS loss");

  printf("8. the free-running source gets its own GPS: hands the net over in its time beacons\n");
  // Back to free-running: no PPS for a while, then a fresh fix.
  CHECK(timebase::source() == timebase::Src::Self, "not free-running before scenario 8");
  {
    int r0 = restarts;
    const int64_t UTC2 = UTC + 123456789;  // UTC minus local, far from our net time
    for (int i = 0; i < 4; i++) { run(1000000); pps(g_localUs + UTC2); }
    CHECK(timebase::source() == timebase::Src::Self, "switched to GPS without a handover");
    CHECK(timesrc::beaconing(), "source stopped beaconing during the handover");
    int hb = 0;
    for (int i = 0; i < 6 && timebase::source() != timebase::Src::Pps; i++) {
      timesrc::buildPayload(p, false);  // a sync-slot time beacon
      if (p[8] == 0 && getI64(p + 13) != 0) {
        hb++;
        int64_t d = getI64(p + 13), w = (g_localUs + UTC2) - timebase::nowUs();
        CHECK(d - w < 1000 && d - w > -1000, "source handover offset %lld, want %lld", (long long)d, (long long)w);
      }
      run(1000000); pps(g_localUs + UTC2);
    }
    CHECK(hb == 4, "source sent %d handover beacons, want 4", hb);
    CHECK(timebase::source() == timebase::Src::Pps && restarts == r0 + 1, "source not on GPS after its handover");
    for (int i = 0; i < 5; i++) { run(1000000); pps(g_localUs + UTC2); }
    int64_t e = timebase::nowUs() - (g_localUs + UTC2);
    CHECK(e < 100 && e > -100, "GPS time error after source handover %lld us", (long long)e);
  }

  printf("9. free-running source hears another node's handover: passes it on, then follows\n");
  timebase::reset();
  timesrc::begin();
  g_settings.powerSave = true;  // PPS ignored from here on: no own GPS
  run(25000000);
  CHECK(timebase::source() == timebase::Src::Self, "not free-running before scenario 9");
  {
    int r0 = restarts;
    const int64_t D = 55500000;  // the other node's UTC minus our net time
    beacon(0, 0x70000000, timebase::nowUs(), D);  // its handover beacon (worse ID, still GPS)
    CHECK(timebase::source() == timebase::Src::Self && restarts == r0, "stepped before passing the handover on");
    int rb = 0;
    for (int i = 0; i < 5 && timebase::source() == timebase::Src::Self; i++) {
      timesrc::buildPayload(p, false);
      uint32_t id = p[9] | p[10] << 8 | p[11] << 16 | (uint32_t)p[12] << 24;
      if (p[8] == 0 && id == 0x70000000) {
        rb++;
        int64_t d = getI64(p + 13);
        CHECK(d - D < 1000 && d - D > -1000, "relayed offset %lld, want %lld", (long long)d, (long long)D);
      }
      run(20000);
    }
    CHECK(rb == 3, "relayed %d handover beacons, want 3", rb);
    CHECK(timebase::source() == timebase::Src::Beacon && restarts == r0 + 1, "not following the GPS node after the relay");
  }
  g_settings.powerSave = false;

  printf("10. GPS fix at start: listens first, joins a free-running net and hands it over\n");
  timebase::reset();
  timesrc::begin();
  {
    const int64_t UTC3 = UTC + 987654321;
    for (int i = 0; i < 5; i++) { run(1000000); pps(g_localUs + UTC3); }
    CHECK(timebase::source() == timebase::Src::None, "went on GPS before the listen time");
    beacon(1, 0x10000000, g_localUs + 4242424242LL);  // a free-running net is running
    CHECK(timebase::source() == timebase::Src::Beacon, "didn't join the running net");
    for (int i = 0; i < 3; i++) { run(1000000); pps(g_localUs + UTC3); beacon(1, 0x10000000, timebase::nowUs()); }
    CHECK(timesrc::handoverDue(), "no handover after joining with a GPS fix");
  }
  timebase::reset();
  timesrc::begin();
  {
    const int64_t UTC4 = UTC + 31415926;
    for (int i = 0; i < 25; i++) { run(1000000); pps(g_localUs + UTC4); }
    CHECK(timebase::source() == timebase::Src::Pps, "no GPS time after the listen time with nothing heard");
  }

  printf("%s\n", fails ? "FAILED" : "ALL PASSED");
  return fails ? 1 : 0;
}
