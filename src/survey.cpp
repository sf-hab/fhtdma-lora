#include "survey.h"
#include "terminal.h"
#include "gps.h"
#include "radio.h"
#include "settings.h"
#include <time.h>

namespace survey {

static bool s_on = false;
static bool s_perChannel = false;
static uint32_t s_intervalMs = 5000;
static uint32_t s_lastMs = 0;
static uint32_t s_rows = 0;
static radio::SweepStat s_buf[radio::SURVEY_MAX];

static float busyThreshold() { return g_settings.lbtDbm != 0 ? g_settings.lbtDbm : -90.0f; }

// Leading columns of every row: time and place.
static void printWhereWhen(uint32_t sweeps) {
  gps::Fix f = gps::fix();
  terminal::out().printf("%lu,", (unsigned long)(millis() / 1000));
  if (f.unixTime) {
    time_t t = (time_t)f.unixTime;
    struct tm tm;
    gmtime_r(&t, &tm);
    terminal::out().printf("%04d-%02d-%02dT%02d:%02d:%02dZ,", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour,
                  tm.tm_min, tm.tm_sec);
  } else {
    terminal::out().print(",");
  }
  if (f.valid) terminal::out().printf("%.6f,%.6f,%.0f,%.0f,", f.lat, f.lon, f.altM, f.speedMps * 3.6f);
  else terminal::out().print(",,,,");
  terminal::out().printf("%u,%lu,", (unsigned)f.sats, (unsigned long)sweeps);
}

static float dbm(int32_t tenths) { return tenths / 10.0f; }
static float avgOf(const radio::SweepStat& s) { return s.samples ? (float)s.sum / s.samples / 10.0f : 0; }
static float busyPct(const radio::SweepStat& s) { return s.samples ? 100.0f * s.busy / s.samples : 0; }

static void printHeader() {
  int nch = radio::surveyChannels(), np = radio::surveyProbes();
  terminal::out().printf("# drive survey: %d channels %.1f-%.1f MHz%s, a row every %lu s, busy above %.0f dBm.\r\n", nch,
                radio::channelMHz(0), radio::channelMHz((uint8_t)(nch - 1)),
                np ? " + out-of-band probes (cell 871-892, paging 929-932 MHz)" : "",
                (unsigned long)(s_intervalMs / 1000), busyThreshold());
  terminal::out().print("# Not transmitting meanwhile (this node is off the net). survey off to stop.\r\n");
  if (s_perChannel)
    terminal::out().print("uptime_s,utc,lat,lon,alt_m,speed_kmh,sats,sweeps,mhz,floor_dbm,avg_dbm,peak_dbm,busy_pct\r\n");
  else
    terminal::out().print("uptime_s,utc,lat,lon,alt_m,speed_kmh,sats,sweeps,floor_dbm,floor_min_dbm,floor_max_dbm,avg_dbm,"
                 "peak_dbm,busy_ch,channels,busy_pct,worst_mhz,worst_avg_dbm,cell_dbm,paging_dbm\r\n");
}

static void printPerChannel(uint32_t sweeps) {
  int nch = radio::surveyChannels(), np = radio::surveyProbes();
  for (int k = 0; k < nch + np; k++) {
    const radio::SweepStat& s = s_buf[k < nch ? k : 127 + (k - nch)];
    if (!s.samples) continue;
    float mhz = k < nch ? radio::channelMHz((uint8_t)k) : radio::surveyProbeMHz(k - nch);
    printWhereWhen(sweeps);
    terminal::out().printf("%.3f,%.1f,%.1f,%.1f,%.1f\r\n", mhz, dbm(s.floor), avgOf(s), dbm(s.peak), busyPct(s));
  }
}

static void printSummary(uint32_t sweeps) {
  int nch = radio::surveyChannels(), np = radio::surveyProbes();
  int32_t floors[127];
  int n = 0, busyCh = 0, worst = -1;
  uint64_t samples = 0, busy = 0;
  float avgSum = 0, worstAvg = -999;
  int32_t peak = INT32_MIN;
  for (int i = 0; i < nch; i++) {
    const radio::SweepStat& s = s_buf[i];
    if (!s.samples) continue;
    float a = avgOf(s);
    // Insertion sort as we go: floors[] stays in order for the median.
    int j = n++;
    for (; j > 0 && floors[j - 1] > s.floor; j--) floors[j] = floors[j - 1];
    floors[j] = s.floor;
    avgSum += a;
    samples += s.samples;
    busy += s.busy;
    if (busyPct(s) >= 50) busyCh++;
    if (s.peak > peak) peak = s.peak;
    if (a > worstAvg) {
      worstAvg = a;
      worst = i;
    }
  }
  printWhereWhen(sweeps);
  if (!n) {
    terminal::out().print(",,,,,,,,,,,\r\n");
    return;
  }
  int32_t med = (n % 2) ? floors[n / 2] : (floors[n / 2 - 1] + floors[n / 2]) / 2;
  terminal::out().printf("%.1f,%.1f,%.1f,%.1f,%.1f,%d,%d,%.1f,%.3f,%.1f,", dbm(med), dbm(floors[0]), dbm(floors[n - 1]),
                avgSum / n, dbm(peak), busyCh, n, 100.0 * busy / samples, radio::channelMHz((uint8_t)worst), worstAvg);
  // Out-of-band probes: the strongest reading in each group.
  for (int g = 0; g < 2; g++) {
    int32_t p = INT32_MIN;
    for (int k = g * 3; k < g * 3 + 3 && k < np; k++)
      if (s_buf[127 + k].samples && s_buf[127 + k].peak > p) p = s_buf[127 + k].peak;
    if (p != INT32_MIN) terminal::out().printf("%.1f", dbm(p));
    terminal::out().print(g == 0 ? "," : "\r\n");
  }
}

void start(uint32_t intervalS, bool perChannel) {
  s_intervalMs = intervalS * 1000;
  s_perChannel = perChannel;
  s_on = true;
  s_rows = 0;
  radio::setSurvey(true);
  radio::takeSurvey(s_buf);  // start counting from now
  s_lastMs = millis();
  printHeader();
}

void stop() {
  if (!s_on) return;
  s_on = false;
  radio::setSurvey(false);
  terminal::out().printf("# drive survey off after %lu rows; back on the net.\r\n", (unsigned long)s_rows);
}

bool active() { return s_on; }

void printStatus(Print& out) {
  if (!s_on) {
    out.print("Drive survey off. usage: survey on [seconds] [chan]  |  survey off\r\n");
    return;
  }
  out.printf("Drive survey on: a %s row every %lu s, %lu rows so far, radio %s.\r\n",
             s_perChannel ? "per-channel" : "summary", (unsigned long)(s_intervalMs / 1000), (unsigned long)s_rows,
             radio::surveyRunning() ? "sweeping" : "starting");
}

void loop() {
  if (!s_on || millis() - s_lastMs < s_intervalMs) return;
  s_lastMs += s_intervalMs;
  if (millis() - s_lastMs > s_intervalMs) s_lastMs = millis();  // fell behind: don't burst
  uint32_t sweeps = radio::takeSurvey(s_buf);
  if (s_perChannel) printPerChannel(sweeps);
  else printSummary(sweeps);
  s_rows++;
}

}  // namespace survey
