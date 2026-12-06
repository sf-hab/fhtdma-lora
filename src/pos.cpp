#include "pos.h"
#include "bridge.h"
#include "config.h"
#include "gps.h"
#include "net.h"
#include "settings.h"
#include "terminal.h"
#include <math.h>

namespace pos {

static const uint32_t MIN_GAP_MS = 15000;
static const float MOVE_M = 250.0f;
static const float CLIMB_M = 150.0f;
static const float TURN_DEG = 30.0f;
static const float TURN_MIN_MPS = 3.0f;

struct Report {
  int32_t latE7, lonE7, altCm;
  uint32_t time;
  uint16_t speedCms, courseCdeg;
  int16_t climbCms;
  uint8_t sats, hdop10, flags;
  uint16_t battMv;
  int16_t tempDc;
  char call[9];
};

// Our side ------------------------------------------------------------------

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static uint8_t s_ready[PAYLOAD_LEN];
static volatile bool s_haveReady = false;
static volatile uint32_t s_sentCount = 0;

static Report s_me = {};       // latest own position
static Report s_readyRep = {}; // what s_ready holds
static bool s_meValid = false;
static Report s_lastSent = {};
static bool s_sentOnce = false;
static uint32_t s_lastSentMs = 0;
static uint32_t s_seenSent = 0;

// climb rate from altitude samples
static float s_climb = 0.0f;
static float s_prevAlt = 0.0f;
static uint32_t s_prevAltMs = 0;

static void put16(uint8_t* p, uint16_t v) { p[0] = v; p[1] = v >> 8; }
static void put32(uint8_t* p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = v >> (8 * i); }
static uint16_t get16(const uint8_t* p) { return p[0] | (p[1] << 8); }
static uint32_t get32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

static double distanceM(int32_t lat1, int32_t lon1, int32_t lat2, int32_t lon2) {
  const double R = 6371000.0, D = M_PI / 180.0 / 1e7;
  double p1 = lat1 * D, p2 = lat2 * D, dp = (lat2 - lat1) * D, dl = (double)(lon2 - lon1) * D;
  double a = sin(dp / 2) * sin(dp / 2) + cos(p1) * cos(p2) * sin(dl / 2) * sin(dl / 2);
  return 2 * R * atan2(sqrt(a), sqrt(1 - a));
}

static double bearingDeg(int32_t lat1, int32_t lon1, int32_t lat2, int32_t lon2) {
  const double D = M_PI / 180.0 / 1e7;
  double p1 = lat1 * D, p2 = lat2 * D, dl = (double)(lon2 - lon1) * D;
  double y = sin(dl) * cos(p2), x = cos(p1) * sin(p2) - sin(p1) * cos(p2) * cos(dl);
  double b = atan2(y, x) * 180.0 / M_PI;
  return b < 0 ? b + 360 : b;
}

static int16_t chipTempDc() {
#if defined(CONFIG_IDF_TARGET_ESP32S3)
  float t = temperatureRead();  // die temperature: a few degrees above ambient
  if (t > -50 && t < 150) return (int16_t)lroundf(t * 10);
#endif
  return INT16_MIN;
}

static void encode(const Report& r, uint8_t* p) {
  put32(p + 0, (uint32_t)r.latE7);
  put32(p + 4, (uint32_t)r.lonE7);
  put32(p + 8, (uint32_t)r.altCm);
  put32(p + 12, r.time);
  put16(p + 16, r.speedCms);
  put16(p + 18, r.courseCdeg);
  put16(p + 20, (uint16_t)r.climbCms);
  p[22] = r.sats;
  p[23] = r.hdop10;
  p[24] = r.flags;
  put16(p + 25, r.battMv);
  put16(p + 27, (uint16_t)r.tempDc);
  memset(p + 29, 0, 8);
  memcpy(p + 29, r.call, strnlen(r.call, 8));
}

static void decode(const uint8_t* p, Report& r) {
  r.latE7 = (int32_t)get32(p + 0);
  r.lonE7 = (int32_t)get32(p + 4);
  r.altCm = (int32_t)get32(p + 8);
  r.time = get32(p + 12);
  r.speedCms = get16(p + 16);
  r.courseCdeg = get16(p + 18);
  r.climbCms = (int16_t)get16(p + 20);
  r.sats = p[22];
  r.hdop10 = p[23];
  r.flags = p[24];
  r.battMv = get16(p + 25);
  r.tempDc = (int16_t)get16(p + 27);
  memcpy(r.call, p + 29, 8);
  r.call[8] = 0;
  for (int i = 0; r.call[i]; i++)
    if (r.call[i] < 33 || r.call[i] > 126) r.call[i] = '?';
}

// Refresh s_me from the GPS or the fixed position. Once a second is plenty.
static void updateMe() {
  uint32_t now = millis();
  s_meValid = false;
  if (g_settings.posFixed) {
    s_me = {};
    s_me.latE7 = g_settings.posLatE7;
    s_me.lonE7 = g_settings.posLonE7;
    s_me.altCm = g_settings.posAltCm;
    s_me.flags = 0x02;
    s_meValid = true;
  } else {
    gps::Fix f = gps::fix();
    if (f.valid) {
      s_me.latE7 = (int32_t)lround(f.lat * 1e7);
      s_me.lonE7 = (int32_t)lround(f.lon * 1e7);
      s_me.altCm = (int32_t)lroundf(f.altM * 100);
      s_me.time = f.unixTime;
      s_me.speedCms = (uint16_t)constrain(lroundf(f.speedMps * 100), 0L, 65535L);
      s_me.courseCdeg = (uint16_t)constrain(lroundf(f.courseDeg * 100), 0L, 35999L);
      s_me.sats = f.sats;
      s_me.hdop10 = (uint8_t)constrain(lroundf(f.hdop * 10), 0L, 255L);
      s_me.flags = 0x01;
      // Climb rate: smoothed over samples at least 5 s apart.
      if (!s_prevAltMs) {
        s_prevAlt = f.altM;
        s_prevAltMs = now;
      } else if (now - s_prevAltMs >= 5000) {
        float rate = (f.altM - s_prevAlt) * 1000.0f / (now - s_prevAltMs);
        s_climb += (rate - s_climb) * 0.5f;
        s_prevAlt = f.altM;
        s_prevAltMs = now;
      }
      s_me.climbCms = (int16_t)constrain(lroundf(s_climb * 100), -32000L, 32000L);
      s_meValid = true;
    }
  }
  s_me.battMv = 0;
  s_me.tempDc = chipTempDc();
  strlcpy(s_me.call, g_settings.name, sizeof(s_me.call));
}

static bool due(uint32_t now) {
  if (!g_settings.posIntervalSec || !s_meValid) return false;
  if (!s_sentOnce) return true;
  uint32_t since = now - s_lastSentMs;
  if (since >= (uint32_t)g_settings.posIntervalSec * 1000) return true;
  if (since < MIN_GAP_MS) return false;
  if (distanceM(s_lastSent.latE7, s_lastSent.lonE7, s_me.latE7, s_me.lonE7) >= MOVE_M) return true;
  if (fabsf((s_me.altCm - s_lastSent.altCm) / 100.0f) >= CLIMB_M) return true;
  if (s_me.speedCms >= TURN_MIN_MPS * 100) {
    float d = fabsf(s_me.courseCdeg / 100.0f - s_lastSent.courseCdeg / 100.0f);
    if (d > 180) d = 360 - d;
    if (d >= TURN_DEG) return true;
  }
  return false;
}

void loop() {
  static uint32_t lastUpdate = 0;
  uint32_t now = millis();
  // A report the radio task sent: remember what went out.
  if (s_sentCount != s_seenSent) {
    s_seenSent = s_sentCount;
    portENTER_CRITICAL(&s_mux);
    s_lastSent = s_readyRep;
    portEXIT_CRITICAL(&s_mux);
    s_lastSentMs = now;
    s_sentOnce = true;
  }
  if (now - lastUpdate < 1000) return;
  lastUpdate = now;
  updateMe();
  bool d = due(now);
  portENTER_CRITICAL(&s_mux);
  if (d) {
    encode(s_me, s_ready);
    s_readyRep = s_me;
  }
  s_haveReady = d;
  portEXIT_CRITICAL(&s_mux);
}

size_t takeReady(uint8_t* buf, size_t max) {
  if (!s_haveReady || max < PAYLOAD_LEN) return 0;
  portENTER_CRITICAL(&s_mux);
  bool have = s_haveReady;
  if (have) memcpy(buf, s_ready, PAYLOAD_LEN);
  s_haveReady = false;
  portEXIT_CRITICAL(&s_mux);
  if (!have) return 0;
  s_sentCount = s_sentCount + 1;
  return PAYLOAD_LEN;
}

// Heard positions -------------------------------------------------------------

struct Heard {
  Report r;
  uint32_t rxMs;
  float rssi, snr;
  bool valid;
};
static Heard s_heard[256];

void forget() { memset(s_heard, 0, sizeof(s_heard)); }

static void fmtDist(char* b, size_t n, double m) {
  if (m < 1000) snprintf(b, n, "%.0f m", m);
  else if (m < 100000) snprintf(b, n, "%.1f km", m / 1000);
  else snprintf(b, n, "%.0f km", m / 1000);
}

void onPacket(uint8_t src, const uint8_t* p, size_t plen, float rssi, float snr) {
  if (plen < PAYLOAD_LEN || src == 0xFF) return;
  Heard& h = s_heard[src];
  decode(p, h.r);
  h.rxMs = millis();
  h.rssi = rssi;
  h.snr = snr;
  h.valid = true;
  net::noteCall(src, p + 29);
  bridge::onPos(h.r.call, h.r.latE7 / 1e7, h.r.lonE7 / 1e7, h.r.altCm / 100.0, rssi, snr);
  if (!g_settings.posEcho) return;
  const Report& r = h.r;
  double dist = -1, brg = 0;
  if (s_meValid) {
    dist = distanceM(s_me.latE7, s_me.lonE7, r.latE7, r.lonE7);
    brg = bearingDeg(s_me.latE7, s_me.lonE7, r.latE7, r.lonE7);
  }
  if (g_settings.posEcho == 2) {
    terminal::printAsync("$POS,%s,%u,%lu,%.6f,%.6f,%.1f,%.1f,%.1f,%.1f,%u,%.1f,%u,%.1f,%.1f,%.1f,%.2f,%.0f", r.call, src,
                         (unsigned long)r.time, r.latE7 / 1e7, r.lonE7 / 1e7, r.altCm / 100.0, r.speedCms * 0.036,
                         r.courseCdeg / 100.0, r.climbCms / 100.0, r.sats, r.hdop10 / 10.0, r.battMv,
                         r.tempDc == INT16_MIN ? 0.0 : r.tempDc / 10.0, rssi, snr, dist < 0 ? -1.0 : dist / 1000, brg);
    return;
  }
  char where[40] = "";
  if (dist >= 0) {
    char d[16];
    fmtDist(d, sizeof(d), dist);
    snprintf(where, sizeof(where), ", %s at %03.0f deg", d, brg);
  }
  terminal::printAsync("[POS %s] %.5f %.5f alt %.0f m%s, %.0f km/h %03.0f, climb %+.1f m/s%s", r.call, r.latE7 / 1e7,
                       r.lonE7 / 1e7, r.altCm / 100.0, r.flags & 0x02 ? " (fixed)" : "", r.speedCms * 0.036,
                       r.courseCdeg / 100.0, r.climbCms / 100.0, where);
}

const char* distanceLabel(uint8_t addr) {
  static char b[16];
  b[0] = 0;
  const Heard& h = s_heard[addr];
  if (!h.valid || !s_meValid) return b;
  fmtDist(b, sizeof(b), distanceM(s_me.latE7, s_me.lonE7, h.r.latE7, h.r.lonE7));
  return b;
}

void printPos(Print& out) {
  if (s_meValid)
    out.printf("Me (%s): %.5f %.5f alt %.0f m, %.0f km/h %03.0f, climb %+.1f m/s, %u sats%s\r\n", g_settings.name,
               s_me.latE7 / 1e7, s_me.lonE7 / 1e7, s_me.altCm / 100.0, s_me.speedCms * 0.036, s_me.courseCdeg / 100.0,
               s_me.climbCms / 100.0, s_me.sats, g_settings.posFixed ? " (fixed position)" : "");
  else
    out.printf("Me (%s): no position (no GPS fix; set pos <lat> <lon> [alt] for a fixed station)\r\n", g_settings.name);
  if (g_settings.posIntervalSec)
    out.printf("Reports: every %u s at most, sooner on 250 m / 150 m climb / 30 deg turn; %lu sent%s\r\n",
               g_settings.posIntervalSec, (unsigned long)s_sentCount, s_sentOnce ? "" : " (none yet)");
  else
    out.print("Reports: off (set posint <s> to send)\r\n");
  out.print("call      addr  lat        lon         alt(m)  km/h  crs  climb   dist      brg  age(s)  rssi\r\n");
  int shown = 0;
  uint32_t now = millis();
  for (int a = 0; a < 256; a++) {
    const Heard& h = s_heard[a];
    if (!h.valid) continue;
    char d[16] = "-", b[8] = "-";
    if (s_meValid) {
      fmtDist(d, sizeof(d), distanceM(s_me.latE7, s_me.lonE7, h.r.latE7, h.r.lonE7));
      snprintf(b, sizeof(b), "%03.0f", bearingDeg(s_me.latE7, s_me.lonE7, h.r.latE7, h.r.lonE7));
    }
    out.printf("%-8s  %4d  %9.5f  %10.5f  %6.0f  %4.0f  %03.0f  %+5.1f  %-8s  %3s  %6lu  %5.0f\r\n", h.r.call, a,
               h.r.latE7 / 1e7, h.r.lonE7 / 1e7, h.r.altCm / 100.0, h.r.speedCms * 0.036, h.r.courseCdeg / 100.0,
               h.r.climbCms / 100.0, d, b, (unsigned long)((now - h.rxMs) / 1000), h.rssi);
    shown++;
  }
  if (!shown) out.print("(no positions heard yet)\r\n");
}

}  // namespace pos
